/* ===========================================================================
 * conn.c -- one connection to somewhere, plain or secure, for apps.
 *
 * Everything an app needs to talk to a server without knowing how: look
 * the name up, open TCP, and for a secure connection agree on keys and
 * make the server prove who it is.  What comes back is a pipe to read
 * and write, and a note of what was checked.  browzer uses it for the
 * web; anything else that wants a server can use it the same way.
 *
 * One is open at a time; one more may be set aside, idle (below).
 *
 * While it works it reports progress through the app's note function,
 * and every failure leaves a whole sentence in conn_why() that an app can
 * show as it is.
 * ===========================================================================
 */
#include "flopos.h"
#include "../apps/sdk/app.h"

#pragma GCC optimize("Os")       /* small over fast: here the network is the wait, never this */

int  conn_open(const char *host, u16 port, int secure, void (*note)(const char *t));
void conn_close(void);

static char s_why[160];
static int  s_secure, s_open;
static void (*s_note)(const char *);

static void say(const char *t) { if (s_note) s_note(t); }

/* Esc, while an app is in here -- the network coming up, a server being
 * found, answering, agreeing on keys or proving itself, a read, a write,
 * the goodbye: every wait and every long sum on the way asks
 * net_stop_asked and gives up at once, the connection is closed, and the
 * app is told "Stopped.".  The Esc itself stays where it waits to be
 * read, on the keyboard's queue (kbd.c: g_esc_hit) or the wire's
 * (serial.c), so one pressed while the app was busy elsewhere stops the
 * next thing asked for here too.  The same while the clock is asked the
 * time (nts.c), by an app's first connection or the clock's own menu;
 * and that asking sets itself a time limit, which stops it as Esc does. */
static int s_dialing;
static u32 s_give_up;
void net_give_up_at(u32 at) { s_give_up = at; }
int net_stop_asked(void)
{
    if (!s_dialing && !s_give_up) return 0;
    return g_esc_hit || serial_esc() || (s_give_up && (s32)(ms_now() - s_give_up) >= 0);
}
static int dial(const char *host, u16 port, int secure);
static void hang_up(void);

/* Out of a call here with r -- or, if Esc ended it, with `stopped`, the
 * reason, and nothing left open that a later call could go on with. */
static __attribute__((noinline)) int out(int r, int stopped)
{
    if (net_stop_asked()) {
        hang_up();
        fmt_str(s_why, sizeof s_why, "Stopped.");
        r = stopped;
    }
    s_dialing = 0;
    return r;
}

int conn_busy(void) { return s_open; }    /* an app's connection is open */

int net_online(void)
{
    s_why[0] = 0;
    s_dialing = 1;
    return out(net_up() && (ip_addr() || ip_apply_saved() || ip_dhcp()), 0);
}

/* ---- one connection set aside ---------------------------------------------
 * A page and its pictures often live on two servers, and going from one
 * to the other and back meant a hang-up and a new call each time: a
 * handshake, the slowest thing there is here.  So the connection being
 * left may be set aside instead (secure | 4: the app says it is idle, its
 * answer read to its end) if its server proved itself, and asked for that
 * server again (secure | 8) the two change places: no call.  The open one,
 * idle and asked for again, is gone on with the same way.  The same peer that
 * proved itself, the same keys, and the same kind -- with cookies or
 * without -- so nothing is shared between two servers or two kinds.  One
 * idle for more than a quarter of a minute is first asked whether it is
 * still there (tcp_alive); one whose server has hung up says so itself
 * (tcp.c).  Two minutes idle at most; an app that leaves takes both. */
#define ASIDE_MS 120000
#define ALIVE_MS  15000
typedef struct { char host[64]; u16 port; u8 kind, secure, open; u32 at; } Line;
static Line s_line, s_aside;             /* the open one's; the set-aside one's */

static int is_line(const Line *l, const char *host, u16 port, int kind)
{
    int i;
    if (!l->open || l->port != port || l->kind != kind) return 0;
    for (i = 0; i < 63 && host[i] && host[i] == l->host[i]; i++) ;
    return !host[i] && !l->host[i];
}

/* The open one and the set-aside one change places (either may be none);
 * 0 if the open one is in the middle of something, and nothing changed. */
static int change_places(void)
{
    Line k;
    if (s_open && s_secure && !tls_checked()) return 0;   /* never one let through without its proof */
    if (!tls_swap()) return 0;
    if (!tcp_swap()) { tls_swap(); return 0; }
    s_line.secure = (u8)s_secure; s_line.open = (u8)s_open;
    k = s_line; s_line = s_aside; s_aside = k;
    s_secure = s_line.secure; s_open = s_line.open;
    return 1;
}

/* This server's own connection, open and idle or set aside: 1 if it is the
 * open one now, proved, and still there. */
static __attribute__((noinline)) int line_back(const char *host, u16 port, int kind, int idle)
{
    if (!(idle && s_open && is_line(&s_line, host, port, kind))) {
        if (!is_line(&s_aside, host, port, kind)) return 0;
        if (s_open && !idle) hang_up();
        if (!change_places()) { hang_up(); if (!change_places()) return 0; }
    }
    if (s_open && (!s_secure || tls_checked()) && ms_now() - s_line.at <= ASIDE_MS && tcp_open() && !tcp_done() &&
        (ms_now() - s_line.at <= ALIVE_MS || tcp_alive(1500))) {
        serial_printf("[conn] %s: still open, %u s idle\n", host, (ms_now() - s_line.at) >> 10);
        return 1;
    }
    hang_up();
    return 0;
}

/* The app has left: the open one and the set-aside one are hung up. */
void conn_end(void)
{
    conn_close();
    if (s_aside.open && change_places()) conn_close();
}

int conn_open(const char *host, u16 port, int secure, void (*note)(const char *t))
{
    int kind = secure & 3, keep = secure & 4, take = secure & 8;
    secure = kind;
    s_note = note;
    s_dialing = 1;
    if (take && line_back(host, port, kind, keep)) return out(2, 0);
    if (s_open) {
        /* set aside, the one set aside before hung up; or hung up */
        if (keep && !is_line(&s_line, host, port, kind) && change_places()) { if (s_open) hang_up(); }
        else hang_up();
    }
    s_dialing = 1;
    /* The clock first, owed since the address came (rtc.c): the
     * certificates about to be checked are dated.  It asks its servers
     * through here itself (nts.c), so what this call set is set again. */
    if (clock_owed() && !net_stop_asked()) {
        say("setting the clock from the network...");
        clock_from_network();
        s_note = note;
        s_dialing = 1;
    }
    s_why[0] = 0;
    return out(!net_stop_asked() && dial(host, port, secure), 0);
}

static int dial1(const char *host, u16 port, int secure);

/* A call, and once more if the connection did not last being set aside
 * while its certificate was asked about (revoke.c): what was found is
 * remembered, so the second call asks nobody. */
static int dial(const char *host, u16 port, int secure)
{
    int r = dial1(host, port, secure);
    if (r == 2) r = dial1(host, port, secure);
    if (r == 2) { fmt_str(s_why, sizeof s_why, "The secure handshake failed: the server hung up."); r = 0; }
    return r;
}

static int dial1(const char *host, u16 port, int secure)
{
    char line[96];
    u32 to;
    void (*note)(const char *t) = s_note;
    u32 t0 = ms_now(), t1, t2;           /* for the wire: where the time went */

    if (!ip_parse(host, &to)) {
        fmt_str(line, sizeof line, "looking up %s...", host);
        say(line);
        to = ip_lookup(host);
        if (!to) { fmt_str(s_why, sizeof s_why, "Nobody knows a %s.", host); return 0; }
    }
    fmt_str(line, sizeof line, "%s ...", host);
    say(line);
    t1 = ms_now();
    if (!tcp_connect(to, port, 6000)) {
        fmt_str(s_why, sizeof s_why, "Could not reach it: %s.", tcp_why());
        return 0;
    }

    s_secure = secure & 1;
    t2 = ms_now();
    if (s_secure) {
        tls_set_note(note);
        say("agreeing on a key...");
        if (!tls_connect(host, port | (u32)(secure & 2) << 15)) {
            /* A post-quantum handshake that the server chose and that then
             * failed is not tried again without it: whoever broke it on
             * the way would get exactly that, the older key agreement
             * alone.  It is said down the wire, where it can be read. */
            if (tls_pq_broke())
                serial_printf("[tls] post-quantum handshake with %s failed (%s); not tried again without it\n",
                              host, tls_why());
            if (tls_untrusted())
                fmt_str(s_why, sizeof s_why, "It could not prove it is %s: %s.", host, tls_why());
            else
                fmt_str(s_why, sizeof s_why, "The secure handshake failed: %s.", tls_why());
            tcp_close();
            return 0;
        }
        serial_printf("[tls] %s: %s, %s%s, %s; ms: name %u, reach %u, handshake %u\n", host, tls_cipher(),
                      tls_kex(), tls_resumed() ? ", resumed" : "",
                      tls_checked() ? tls_who() : "NOT CHECKED", t1 - t0, t2 - t1, ms_now() - t2);
        /* Proved in full just now: has its certificate, or one above
         * it, been withdrawn since it was made?  Before a byte of the
         * app's goes out.  Not for a connection that goes on from a
         * ticket, nor for one let through without its proof. */
        if (tls_checked() && !tls_resumed()) {
            char gone[112];
            int r = revoke_check(host, note, gone, (int)sizeof gone);
            if (r <= 0) {
                if (!net_stop_asked()) serial_printf("[tls] %s could not prove who it is: %s\n", host, gone);
                tls_refuse(gone, r < 0);
                fmt_str(s_why, sizeof s_why, "It could not prove it is %s: %s.", host, tls_why());
                tcp_close();
                return 0;
            }
            if (r == 2) { tls_close(); tcp_close(); return 2; }
        }
    } else
        serial_printf("[web] %s: ms: name %u, reach %u\n", host, t1 - t0, t2 - t1);
    s_open = 1;
    {
        int i;
        for (i = 0; i < 63 && host[i]; i++) s_line.host[i] = host[i];
        s_line.host[i] = 0;
        s_line.port = port; s_line.kind = (u8)(secure & 3); s_line.open = 1; s_line.at = ms_now();
    }
    return 1;
}

int conn_write(const u8 *d, int n)
{
    s_why[0] = 0;                        /* a new request: what the last one ended with is past */
    if (!s_open) return 0;
    s_line.at = ms_now();
    s_dialing = 1;
    return out(s_secure ? tls_write(d, n) : tcp_write(d, n), 0);
}

/* >0 bytes, 0 when the other end has finished, -1 when it went quiet for
 * wait_ms (or Esc stopped it: conn_why says so), -2 when the connection
 * broke.  Asked for no bytes, it only says whether an Esc waits: -1 and
 * "Stopped." as any stop, else 0, with or without a connection. */
int conn_read(u8 *b, int n, int wait_ms)
{
    int r;
    s_dialing = 1;
    r = !s_open || n <= 0 || net_stop_asked() ? 0 : s_secure ? tls_read(b, n, wait_ms) : tcp_read(b, n, wait_ms);
    if (r > 0) s_line.at = ms_now();
    return out(r, -1);
}

static __attribute__((noinline)) void hang_up(void)
{
    if (s_open && s_secure) tls_close();
    if (s_open) tcp_close();
    s_open = 0;
    s_line.open = 0;
}

void conn_close(void)
{
    s_dialing = 1;                       /* after an Esc: no long goodbye (tcp.c) */
    hang_up();
    s_dialing = 0;
}

const char *conn_why(void)
{
    if (s_why[0]) return s_why;
    return s_secure ? tls_why() : tcp_why();
}

/* How it is known that the open connection's certificate still stands,
 * as words to put after "Whether it still stands: " (and the STANDS_
 * number of it). */
int conn_standing(char *out, int cap)
{
    static const char *const how[] = { "not checked", "a stapled answer", "the authority's list", "the authority, asked",
                                       "remembered", "its authority gives nobody to ask" };
    int s = s_secure && tls_checked() ? x509_standing(-1) : 0;
    if (s < 0 || s > STANDS_NOBODY) s = 0;
    fmt_str(out, (usize)cap, "%s", how[s]);
    return s;
}

void conn_info(ConnInfo *ci)
{
    int i;
    const char *w = tls_who(), *c = tls_cipher();
    ci->secure = s_secure;
    ci->pq = s_secure && tls_post_quantum();
    ci->checked = s_secure && tls_checked();
    ci->untrusted = tls_untrusted() && !tls_final();   /* a withdrawn certificate: no "go there anyway" */
    ci->wanted_cert = s_secure ? tls_wanted_cert() : 0;
    for (i = 0; w[i] && i < (int)sizeof ci->who - 1; i++) ci->who[i] = w[i];
    ci->who[i] = 0;
    for (i = 0; c[i] && i < (int)sizeof ci->cipher - 1; i++) ci->cipher[i] = c[i];
    ci->cipher[i] = 0;
    ci->version = s_secure ? tls_version() : 0;
    c = s_secure ? tls_kex() : "";
    for (i = 0; c[i] && i < (int)sizeof ci->kex - 1; i++) ci->kex[i] = c[i];
    ci->kex[i] = 0;
    if (ci->checked) x509_detail(ci->site, ci->from, ci->until, ci->key);
    else ci->site[0] = ci->from[0] = ci->until[0] = ci->key[0] = 0;
}
