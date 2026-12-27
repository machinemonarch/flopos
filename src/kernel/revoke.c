/* ===========================================================================
 * revoke.c -- does the certificate still stand?
 *
 * A certificate proves who a site is until the day printed in it, unless
 * its authority takes it back first: the key was stolen, the name changed
 * hands, the authority made a mistake.  The chain of signatures cannot
 * show that (x509.c); only the authority can say, and it says so in three
 * ways.  They are taken here in the browsers' order, for the site's own
 * certificate and for every authority's certificate above it that is not
 * a root from ROOTS.DAT:
 *
 *   stapled     the site sends the authority's signed answer along in the
 *               handshake (tls.c asks for it).  No one else is asked.
 *   remembered  what was found earlier this session: 32 sites'
 *               certificates, each until its answer runs out, and 16
 *               authorities' certificates, so each of those is asked about
 *               once a session.
 *   asked       OCSP (RFC 6960, as RFC 9919 has clients ask it): a small
 *               question over plain http, a small signed answer.
 *   list        the authority's whole list of withdrawn certificates (a
 *               CRL, RFC 5280 5), over plain http.  It may be megabytes,
 *               so it is never held: it is hashed and searched as it
 *               streams through one small window, and its signature is
 *               checked at the end.
 *
 * Good: the connection goes to the app.  Withdrawn: refused.  Nobody
 * answered, or nothing usable came: refused as a proof that failed, and
 * the person may still say "go there anyway".  A certificate that names
 * nobody to ask is let in, and it is said so.
 *
 * It runs after a full handshake that proved the site and before a byte
 * of the app's is sent (conn.c); never for a connection that goes on from
 * a ticket, whose certificate was asked about when the ticket was earned.
 * While it asks over the network the proved connection steps aside
 * (tcp_park): no second pair of buffers is kept for it.
 *
 * Every signature is checked in x509.c (x509_signed, x509_answer_signed),
 * the one place; nothing signed with SHA-1 passes there.  All that arrives
 * is read as x509.c reads certificates: every length against what is left.
 * No memory is taken as it goes: the window, the tables and the copy of
 * the certificate asked about (x509_link) are all there is.
 * ===========================================================================
 */
#pragma GCC optimize("Os")       /* the network is the wait here: small */
#include "flopos.h"
#include "io.h"

/* ---- what a later decision may change, each in its one line ------------------ */
/* Which road first when a certificate names both: 1 the authority is asked
 * (quick, but it learns which site is being opened), then its list; 0 the
 * list first. */
#ifndef ROAD_OCSP_FIRST
#define ROAD_OCSP_FIRST 1
#endif
/* The question names the certificate by SHA-256 hashes (RFC 9919).  An
 * authority that answers that with an unsigned "unauthorized" is asked
 * once more with SHA-1 hashes, the only way some of them know.  0: no
 * second question; the list is the next road. */
#ifndef OCSP_SHA1_RETRY
#define OCSP_SHA1_RETRY 1
#endif
/* An answer, stapled or asked, that names the certificate by SHA-1 hashes
 * is read (the hash is a label there, not the signature).  0: it counts
 * as naming some other certificate. */
#ifndef OCSP_SHA1_LABEL
#define OCSP_SHA1_LABEL 1
#endif
/* A stapled answer that is malformed, badly signed, from the future, an
 * error, or says the certificate is unknown: 1 the site is refused at
 * once; 0 the next road is taken, as for one merely out of date. */
#ifndef STAPLE_BAD_REFUSES
#define STAPLE_BAD_REFUSES 1
#endif
/* 1: authorities' own certificates are asked about too. */
#ifndef ASK_AUTHORITIES
#define ASK_AUTHORITIES 1
#endif
/* While the clock is being set (the time servers' own connection) an
 * answer cannot be held against the clock: 1 it is judged by its own
 * dates, and the time that then comes back must fall inside them
 * (revoke_clock_ok); 0 it is held against the clock as it stands. */
#ifndef CLOCK_SELF_JUDGED
#define CLOCK_SELF_JUDGED 1
#endif

#define CRL_MAX    (2u << 20)            /* a list bigger than 2 MB is not read: of 14 real ones looked at, 12 were smaller */
#define QUIET_MS   10000                 /* a certificate's roads may be silent this long in all; bytes arriving start it anew */
#define SILENT_MS  300000                /* an authority that gave no answer is not asked again for five minutes */
#define SLACK_S    86400u                /* an answer's dates are taken with a day's give, for clocks that differ */
#define AGE_S      (10u * 86400u)        /* an answer about a site's certificate is believed ten days at most */
#define SETTLE_MS  300                   /* the proved connection gets this long to hand over its tickets */
#define PARK_MS    1000                  /* ... and this long to fall silent, before it is given up for a new call */

/* An asked answer, or the window a list streams through.  The biggest
 * answer among eight real authorities asked was 6,672 bytes. */
#define BUF_MAX 8192
static u8 s_buf[BUF_MAX];

enum { V_GONE = -1, V_NONE, V_GOOD };
enum { A_NONE, A_GOOD, A_GONE, A_OLD, A_LATER, A_MISSING, A_SIGNER, A_BAD };
enum { R_STAPLED, R_REMEMBERED, R_LIST, R_ASKED, R_NOBODY, R_MUST };
typedef struct { u32 until, date; } When;   /* good until (seconds since 2000); withdrawn on (YYYYMMDD) */

static void (*s_note)(const char *);
static u32  s_now;                       /* the clock, in seconds since 2000 */
static int  s_out;                       /* the proved connection: 0 open, 1 waiting aside, 2 gone */
static int  s_status;                    /* the last answer's own word: 0 an answer, 6 "unauthorized", ... */
static int  s_clock, s_wset;             /* the clock is being set; answers were judged by their own dates */
static u32  s_wfrom, s_wto;              /* ... and all of them hold between these */
#define NOCLOCK (CLOCK_SELF_JUDGED && s_clock)

static int eq(const u8 *a, const u8 *b, int n)
{
    while (n-- > 0) if (*a++ != *b++) return 0;
    return 1;
}
static int is(const DerSpan *s, const u8 *b, int n) { return s->len == n && eq(s->p, b, n); }

/* A date and a time of day as seconds since 2000 (the count rtc.c keeps). */
static u32 stamp(u32 d, u32 t)
{
    u32 y = d / 10000, m = d / 100 % 100, era, yoe;
    if (y < 2000) return 0;
    if (y > 2130) return 0xFFFFFFFFu;
    if (m < 1 || m > 12) m = 1;
    y -= m <= 2;
    era = y / 400;
    yoe = y - era * 400;
    return (era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d % 100 - 1 - 730425) * 86400u
           + t / 10000 * 3600 + t / 100 % 100 * 60 + t % 100;
}

/* ---- remembered ------------------------------------------------------------- */
#define SITES_KEPT  32                   /* a page and its pictures seldom need a dozen */
#define AUTHS_KEPT  16                   /* every site of an evening hangs under a handful */
#define SILENT_KEPT 8
typedef struct { u8 fp[32]; u32 until, date; s8 v; u8 how; } Known;
static Known s_known[SITES_KEPT + AUTHS_KEPT];
static u32   s_nknown[2];
static struct { u8 key[8]; u32 at; } s_silent[SILENT_KEPT];
static u32   s_nsilent;
static u8    s_memo[32];                 /* the chain last found good, for a call made again at once */
static u32   s_memo_at;

static Known *known(int auth, const u8 fp[32])
{
    Known *k = s_known + (auth ? SITES_KEPT : 0);
    int n = auth ? AUTHS_KEPT : SITES_KEPT;
    for (; n--; k++) if (k->v && eq(k->fp, fp, 32)) return k;
    return 0;
}

static void remember(int auth, const u8 fp[32], int v, const When *w, int how)
{
    Known *k = known(auth, fp);
    if (NOCLOCK) return;                 /* judged without a clock: not to be gone by later */
    if (!k) k = s_known + (auth ? SITES_KEPT + s_nknown[1]++ % AUTHS_KEPT : s_nknown[0]++ % SITES_KEPT);
    memcpy8(k->fp, fp, 32);
    k->v = (s8)v; k->until = w->until; k->date = w->date; k->how = (u8)how;
}

/* ---- the proved connection steps aside -------------------------------------- */
static void step_aside(void)
{
    u32 t0 = ms_now();
    if (s_out) return;
    do {
        if (tls_settle(SETTLE_MS) && tcp_park()) { s_out = 1; return; }
    } while (ms_now() - t0 < PARK_MS && !tcp_done() && !net_stop_asked() && (tcp_pending(20), 1));
    tls_close();                         /* it hung up or would not fall silent: a new call when the asking is done (conn.c) */
    tcp_close();
    s_out = 2;
}

/* ---- a file over plain http ---------------------------------------------------- */
static int  s_at, s_have;                /* the window: s_buf[s_at .. s_at + s_have) is not yet used */
static s32  s_left;                      /* of the file, still to come; -1: until the other end hangs up */
static u32  s_until;                     /* the silence allowed runs out at this ms_now() */

static int wait_ms(void) { s32 d = (s32)(s_until - ms_now()); return d > 0 ? d : 0; }

/* More of it into the window.  0 when it has ended, gone silent, or been stopped. */
static int more(void)
{
    int r, room;
    if (s_at) {
        for (r = 0; r < s_have; r++) s_buf[r] = s_buf[s_at + r];
        s_at = 0;
    }
    room = BUF_MAX - s_have;
    if (s_left >= 0 && room > s_left) room = (int)s_left;
    if (room <= 0 || !wait_ms()) return 0;
    busy_breathe();
    r = tcp_read(s_buf + s_have, room, wait_ms());
    if (r <= 0) return 0;
    s_have += r;
    if (s_left >= 0) s_left -= r;
    s_until = ms_now() + QUIET_MS;
    return 1;
}

static int need(int n)
{
    if (n > BUF_MAX) return 0;
    while (s_have < n) if (!more()) return 0;
    return 1;
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* A header's value, as a number: where it starts among the n bytes of head, or -1. */
static int header(int n, const char *name)
{
    int i, j;
    for (i = 0; i + 2 < n; i++) {
        if (s_buf[i] != '\n') continue;
        for (j = 0; name[j] && i + 1 + j < n && lower(s_buf[i + 1 + j]) == name[j]; j++) ;
        if (!name[j]) return i + 1 + j;
    }
    return -1;
}

/* Ask for url ("http://host[:port]/path"), with `get` after its path, or
 * `post` sent to it.  what: the note's words.  1 with the answer's body
 * beginning in the window.  Whatever the body of a question's answer is,
 * it is believed only for its signature (answer). */
static int http(const char *url, const char *what, const char *get, const u8 *post, int npost)
{
    static char req[640];
    char host[64], line[120];
    int i = 7, h = 0, n, port = 80, at;
    u32 to;

    while (url[i] && url[i] != '/' && url[i] != ':' && h < 63) host[h++] = url[i++];
    host[h] = 0;
    if (url[i] == ':')
        for (port = 0, i++; url[i] >= '0' && url[i] <= '9' && port < 65536; i++) port = port * 10 + (url[i] - '0');
    if (!h || (url[i] && url[i] != '/') || port < 1 || port > 65535) return 0;
    fmt_str(line, sizeof line, what, host);
    if (s_note) s_note(line);
    /* The name first, while the proved connection is still the open one
     * and takes what its server is sending it. */
    if (!ip_parse(host, &to) && !(to = ip_lookup(host))) return 0;
    step_aside();
    if (net_stop_asked() || !tcp_connect(to, (u16)port, wait_ms())) return 0;
    n = strlen8(url + i);
    fmt_str(req, sizeof req, "%s %s%s%s HTTP/1.0\r\nHost: %s", post ? "POST" : "GET", url[i] ? url + i : "/",
            get && n && url[i + n - 1] != '/' ? "/" : "", get ? get : "", host);
    n = strlen8(req);
    if (port != 80) { fmt_str(req + n, sizeof req - (usize)n, ":%u", (u32)port); n = strlen8(req); }
    if (post) fmt_str(req + n, sizeof req - (usize)n, "\r\nContent-Type: application/ocsp-request\r\nContent-Length: %u\r\n\r\n", (u32)npost);
    else fmt_str(req + n, sizeof req - (usize)n, "\r\n\r\n");
    n = strlen8(req);
    if (tcp_write((const u8 *)req, n) != n || (post && tcp_write(post, npost) != npost)) return 0;

    /* The answer's head, to its empty line: "200", and how long the body is. */
    s_at = s_have = 0;
    s_left = -1;
    for (at = 0; ; at++) {
        while (at + 4 > s_have) if (s_have >= 4096 || !more()) return 0;
        if (s_buf[at] == '\r' && s_buf[at + 1] == '\n' && s_buf[at + 2] == '\r' && s_buf[at + 3] == '\n') break;
    }
    at += 4;
#ifdef REVOKE_TRACE
    s_buf[at - 1] = 0;
    serial_printf("[revoke?] %s %s\n", post ? "POST" : "GET", url);
    serial_printf("%s", (const char *)s_buf);
    s_buf[at - 1] = '\n';
#endif
    /* 200; or, to a question, a refusal that still carries an answer (one
     * real authority sends its unsigned "unauthorized" under 400). */
    if (at < 16 || !eq(s_buf, (const u8 *)"HTTP/1.", 7) ||
        !(eq(s_buf + 8, (const u8 *)" 200", 4) || ((get || post) && eq(s_buf + 8, (const u8 *)" 4", 2)))) return 0;
    if (header(at, "transfer-encoding:") >= 0) return 0;     /* in pieces: not asked for, not read */
    if ((i = header(at, "content-length:")) >= 0) {
        u32 len = 0;
        while (i < at && s_buf[i] == ' ') i++;
        for (; i < at && s_buf[i] >= '0' && s_buf[i] <= '9' && len < 100000000u; i++) len = len * 10 + (u32)(s_buf[i] - '0');
        s_left = (s32)len;
    }
    s_at = at;
    s_have -= at;
    if (s_left >= 0) {
        if (s_have > s_left) s_have = (int)s_left;
        s_left -= s_have;
    }
    return 1;
}

/* ---- an authority's answer (OCSP, RFC 6960 4.2) ------------------------------- */
/* Extensions: does any say it must be understood?  None is, here. */
static int critical(const DerSpan *exts)
{
    const u8 *p = exts->p, *end = exts->p + exts->len, *q;
    DerSpan seq, one, x;
    if (!der_want(&p, end, 0x30, &seq, 0)) return 1;
    p = seq.p; end = seq.p + seq.len;
    while (p < end) {
        if (!der_want(&p, end, 0x30, &one, 0)) return 1;
        q = one.p;
        if (!der_want(&q, one.p + one.len, 0x06, &x, 0)) return 1;
        if (der_want(&q, one.p + one.len, 0x01, &x, 0) && x.len == 1 && x.p[0]) return 1;
    }
    return 0;
}

/* Answers judged while the clock is being set hold between these. */
static void window(u32 from, u32 to)
{
    if (from > s_wfrom) s_wfrom = from;
    if (to < s_wto) s_wto = to;
    s_wset = 1;
}

/* The n bytes at b as an answer about the certificate l: A_GOOD with how
 * long it holds, A_GONE with the day, or why it is neither.  site: a
 * site's own certificate, whose answer is believed ten days at most. */
static int answer(const u8 *b, int n, const X509Link *l, int site, When *w)
{
    static const u8 BASIC[] = { 0x2B,0x06,0x01,0x05,0x05,0x07,0x30,0x01,0x01 };
    static const u8 H1[] = { 0x2B,0x0E,0x03,0x02,0x1A };
    static const u8 H256[] = { 0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x01 };
    const u8 *p = b, *end = b + n, *q, *qe;
    DerSpan v, tbs, tbsw, alg, sig, certs, id, list, one, x, y;
    int idtag, status = -1, has_next = 0, r;
    u32 d, t, from = 0, until = 0, gone = 0, valid[4];

    s_status = -1;
    if (!l->nserial || !der_want(&p, end, 0x30, &v, 0) || p != end) return A_BAD;
    p = v.p; end = v.p + v.len;
    if (!der_want(&p, end, 0x0A, &x, 0) || x.len != 1) return A_BAD;
    s_status = x.p[0];
    if (s_status) return s_status == 3 ? A_LATER : A_BAD;    /* "try later"; any other error */
    if (!der_want(&p, end, 0xA0, &v, 0) || p != end) return A_BAD;
    p = v.p; end = v.p + v.len;
    if (!der_want(&p, end, 0x30, &v, 0)) return A_BAD;
    p = v.p; end = v.p + v.len;
    if (!der_want(&p, end, 0x06, &x, 0) || !is(&x, BASIC, sizeof BASIC) || !der_want(&p, end, 0x04, &v, 0)) return A_BAD;
    p = v.p; end = v.p + v.len;
    if (!der_want(&p, end, 0x30, &v, 0) || p != end) return A_BAD;
    p = v.p; end = v.p + v.len;
    if (!der_want(&p, end, 0x30, &tbs, &tbsw) || !der_want(&p, end, 0x30, &alg, 0) || !der_want(&p, end, 0x03, &sig, 0)) return A_BAD;
    certs.p = p; certs.len = 0;
    if (der_want(&p, end, 0xA0, &v, 0)) {
        q = v.p;
        if (!der_want(&q, v.p + v.len, 0x30, &certs, 0)) return A_BAD;
    }
    if (p != end) return A_BAD;

    /* What was signed: who answers, when, and about which certificates. */
    p = tbs.p; end = tbs.p + tbs.len;
    if (der_want(&p, end, 0xA0, &v, 0)) {
        q = v.p;
        if (!der_want(&q, v.p + v.len, 0x02, &x, 0) || x.len != 1 || x.p[0] != 0) return A_BAD;
    }
    if (!der_next(&p, end, &idtag, &id, 0)) return A_BAD;
    if (idtag == 0xA2) {
        q = id.p; qe = id.p + id.len;
        if (!der_want(&q, qe, 0x04, &id, 0) || id.len != 20) return A_BAD;
    } else if (idtag != 0xA1) return A_BAD;
    if (!der_want(&p, end, 0x18, &x, 0) || !der_time(&x, 0x18, &d, &t)) return A_BAD;
    if (!der_want(&p, end, 0x30, &list, 0)) return A_BAD;
    if (der_want(&p, end, 0xA1, &v, 0) && critical(&v)) return A_BAD;
    if (p != end) return A_BAD;

    p = list.p; end = list.p + list.len;
    while (p < end && status < 0) {
        DerSpan cid, ha, nh, kh, sn, st;
        const u8 *c, *ce;
        int stag, sha1, hl;
        if (!der_want(&p, end, 0x30, &one, 0)) return A_BAD;
        q = one.p; qe = one.p + one.len;
        if (!der_want(&q, qe, 0x30, &cid, 0)) return A_BAD;
        c = cid.p; ce = cid.p + cid.len;
        if (!der_want(&c, ce, 0x30, &ha, 0) || !der_want(&c, ce, 0x04, &nh, 0) || !der_want(&c, ce, 0x04, &kh, 0) ||
            !der_want(&c, ce, 0x02, &sn, 0)) return A_BAD;
        c = ha.p;
        if (!der_want(&c, ha.p + ha.len, 0x06, &x, 0)) return A_BAD;
        if (!der_next(&q, qe, &stag, &st, 0)) return A_BAD;
        if (!der_want(&q, qe, 0x18, &y, 0) || !der_time(&y, 0x18, &d, &t)) return A_BAD;
        sha1 = is(&x, H1, sizeof H1);
        if (!(sha1 ? OCSP_SHA1_LABEL : is(&x, H256, sizeof H256))) continue;
        hl = sha1 ? 20 : 32;
        if (!is(&nh, sha1 ? l->name1 : l->name256, hl) || !is(&kh, sha1 ? l->key1 : l->key256, hl) ||
            !is(&sn, l->serial, l->nserial)) continue;
        from = stamp(d, t);
        if (der_want(&q, qe, 0xA0, &v, 0)) {
            c = v.p;
            if (!der_want(&c, v.p + v.len, 0x18, &y, 0) || !der_time(&y, 0x18, &d, &t)) return A_BAD;
            until = stamp(d, t);
            has_next = 1;
        }
        if (der_want(&q, qe, 0xA1, &v, 0) && critical(&v)) return A_BAD;
        if (stag == 0x80) status = 0;
        else if (stag == 0xA1) {
            c = st.p;
            if (!der_want(&c, st.p + st.len, 0x18, &y, 0) || !der_time(&y, 0x18, &gone, &t)) return A_BAD;
            status = 1;
        } else status = 2;
    }
    if (status < 0) return A_MISSING;

    /* Signed by the authority, or by one it lets sign for it: the slow
     * sum, so only now that the answer is about our certificate. */
    r = x509_answer_signed(&alg, &tbsw, &sig, idtag, &id, &certs, valid);
    if (r <= 0) return r < 0 ? A_SIGNER : A_BAD;
    if (status == 1) { w->date = gone; return A_GONE; }      /* withdrawn stays withdrawn, however old the answer */
    if (status == 2) return A_BAD;                            /* "unknown": no answer at all */
    if (!has_next) return A_OLD;                              /* no date to hold until: not taken */
    if (until < from) return A_BAD;
    if (site && until - from > AGE_S) until = from + AGE_S;
    if (valid[0] | valid[2]) {                                /* the signer's own certificate's dates */
        u32 f = stamp(valid[0], valid[1]), u = stamp(valid[2], valid[3]);
        if (!NOCLOCK && (s_now < f || s_now > u)) return A_SIGNER;
        if (f > from) from = f;
        if (u < until) until = u;
    }
    w->until = until;
    if (NOCLOCK) { window(from, until); return A_GOOD; }
    if (from > s_now && from - s_now > SLACK_S) return A_BAD; /* from the future */
    if (s_now > until && s_now - until > SLACK_S) return A_OLD;
    return A_GOOD;
}

/* Ask l's authority about it (RFC 9919 3): its name and key hashed, and
 * its number.  A question that fits in an address is a GET, which a cache
 * on the way may answer; a longer one is posted. */
static int ask(const X509Link *l, int site, int sha1, When *w)
{
    static const u8 A256[] = { 0x30,0x0D,0x06,0x09,0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x01,0x05,0x00 };
    static const u8 A1[]   = { 0x30,0x09,0x06,0x05,0x2B,0x0E,0x03,0x02,0x1A,0x05,0x00 };
    static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    u8 q[160];
    char enc[256];
    int hl = sha1 ? 20 : 32, al = sha1 ? (int)sizeof A1 : (int)sizeof A256;
    int c = al + 2 * (2 + hl) + 2 + l->nserial, n = 0, i, e = 0, room;

    for (i = 0; i < 5; i++) { q[n++] = 0x30; q[n++] = (u8)(c + 8 - 2 * i); }
    memcpy8(q + n, sha1 ? A1 : A256, (usize)al); n += al;
    q[n++] = 0x04; q[n++] = (u8)hl; memcpy8(q + n, sha1 ? l->name1 : l->name256, (usize)hl); n += hl;
    q[n++] = 0x04; q[n++] = (u8)hl; memcpy8(q + n, sha1 ? l->key1 : l->key256, (usize)hl); n += hl;
    q[n++] = 0x02; q[n++] = (u8)l->nserial; memcpy8(q + n, l->serial, (usize)l->nserial); n += l->nserial;

    /* In base 64, its + / = written as an address must write them. */
    room = 255 - strlen8(l->ocsp) - 1;
    for (i = 0; i < n && e >= 0; i += 3) {
        u32 x = (u32)q[i] << 16 | (u32)(i + 1 < n ? q[i + 1] : 0) << 8 | (i + 2 < n ? q[i + 2] : 0);
        int k;
        for (k = 0; k < 4 && e >= 0; k++) {
            char ch = k > 1 && i + k - 1 >= n ? '=' : B64[x >> (18 - 6 * k) & 63];
            if (e + 3 > room) e = -1;
            else if (ch == '+' || ch == '/' || ch == '=') {      /* %2B, %2F, %3D */
                fmt_str(enc + e, 4, "%%%c%c", ch == '=' ? '3' : '2', ch == '+' ? 'B' : ch == '/' ? 'F' : 'D');
                e += 3;
            }
            else enc[e++] = ch;
        }
    }
    if (e >= 0) enc[e] = 0;
    if (!http(l->ocsp, "asking %s whether the certificate still stands...", e >= 0 ? enc : 0, e >= 0 ? 0 : q, n)) return A_NONE;
    while (more()) ;
    if (s_left > 0 || (s_left < 0 && s_have == BUF_MAX)) return A_NONE;   /* cut short, or bigger than any answer */
    return answer(s_buf + s_at, s_have, l, site, w);
}

/* ---- an authority's list (a CRL, RFC 5280 5), as it streams ---------------------- */
static u32    s_total, s_done, s_tbs_left;   /* the list's length; how much is used; of what is signed, still to hash */
static int    s_hash;
static Sha256 s_h2;
static Sha512 s_h5;

/* n bytes off the front of the window, hashed if they are part of what is signed. */
static void eat(int n)
{
    int k = (u32)n < s_tbs_left ? n : (int)s_tbs_left;
    if (k) {
        if (s_hash == HASH_SHA256) sha256_update(&s_h2, s_buf + s_at, (u32)k);
        else sha512_update(&s_h5, s_buf + s_at, (u32)k);
        s_tbs_left -= (u32)k;
    }
    s_at += n; s_have -= n; s_done += (u32)n;
}

/* The element at the front of the window: its tag, its header's length, its inside's. */
static int head(int *tag, int *hl, u32 *len)
{
    int k, i;
    if (!need(2)) return 0;
    *tag = s_buf[s_at];
    *hl = 2;
    *len = s_buf[s_at + 1];
    if (*len & 0x80) {
        k = (int)(*len & 0x7F);
        if (k < 1 || k > 3 || !need(2 + k)) return 0;
        for (*len = 0, i = 0; i < k; i++) *len = *len << 8 | s_buf[s_at + 2 + i];
        *hl = 2 + k;
    }
    return 1;
}

/* ... and all of it in the window: its tag (which must be `tag`, if given), or 0. */
static int whole(int tag, DerSpan *in, int *size)
{
    int t, hl;
    u32 len;
    if (!head(&t, &hl, &len) || (tag && t != tag) || len > BUF_MAX - 8 || !need(hl + (int)len)) return 0;
    in->p = s_buf + s_at + hl;
    in->len = (int)len;
    *size = hl + (int)len;
    return t;
}

/* Which certificates the list is for (its issuingDistributionPoint, RFC
 * 5280 5.2.5): ours must be among them.  An authority may cut its list
 * into parts, and a part that does not cover our certificate says nothing
 * about it: so a part must name the very address our certificate names. */
static int covers(const DerSpan *val, const X509Link *l)
{
    const u8 *p = val->p, *e = val->p + val->len, *q, *qe;
    DerSpan seq, x, nm;
    int tag, t2, named = 0, ours = 0, n = strlen8(l->list);
    if (!der_want(&p, e, 0x30, &seq, 0)) return 0;
    p = seq.p; e = seq.p + seq.len;
    while (p < e) {
        if (!der_next(&p, e, &tag, &x, 0)) return 0;
        if (tag == 0xA0) {
            named = 1;
            q = x.p; qe = x.p + x.len;
            if (!der_want(&q, qe, 0xA0, &x, 0)) return 0;
            q = x.p; qe = x.p + x.len;
            while (q < qe) {
                if (!der_next(&q, qe, &t2, &nm, 0)) return 0;
                if (t2 == 0x86 && nm.len == n && eq(nm.p, (const u8 *)l->list, n)) ours = 1;
            }
        } else if (tag == 0x83) return 0;            /* only some reasons for withdrawing */
        else if (x.len == 1 && x.p[0]) {             /* sites' only; authorities' only; another's list; something else's */
            if (tag == 0x81 ? l->ca : tag == 0x82 ? !l->ca : 1) return 0;
        }
    }
    return !named || ours;
}

/* How far a long list has come, on the status line. */
static void progress(const char *host, u32 percent)
{
    char line[120];
    fmt_str(line, sizeof line, "reading the list of withdrawn certificates from %s... %u%%", host, percent);
    if (s_note) s_note(line);
}

static int listed(const X509Link *l, int site, const char *url, When *w)
{
    static u8 inner[96];
    DerSpan in, x, alg, sig;
    const u8 *p, *e;
    u8 digest[64];
    char host[64];
    int tag, hl, size, ninner, gone = 0, n, shown = 0;
    u32 len, d, t, from, until, seq, tbs, said = ms_now();

    if (!http(url, "reading the list of withdrawn certificates from %s...", 0, 0, 0)) return A_NONE;
    for (n = 0; n < 63 && url[7 + n] && url[7 + n] != '/' && url[7 + n] != ':'; n++) host[n] = url[7 + n];
    host[n] = 0;
    s_done = s_tbs_left = 0;
    s_hash = 0;
    if (!head(&tag, &hl, &len) || tag != 0x30 || len > CRL_MAX) return A_NONE;
    s_total = (u32)hl + len;
    eat(hl);

    /* What is signed: its header, a version, and the way it is signed --
     * which says how to hash it as it comes. */
    if (!head(&tag, &hl, &len) || tag != 0x30 || (tbs = (u32)hl + len) > s_total - s_done) return A_NONE;
    n = hl + 3 + 92;
    if ((u32)n > s_total - s_done) n = (int)(s_total - s_done);
    if (!need(n)) return A_NONE;
    p = s_buf + s_at + hl; e = s_buf + s_at + n;
    if (der_want(&p, e, 0x02, &x, 0) && (x.len != 1 || x.p[0] != 1)) return A_NONE;
    if (!der_want(&p, e, 0x30, &alg, &x) || x.len > (int)sizeof inner) return A_NONE;
    memcpy8(inner, x.p, (usize)x.len);
    ninner = x.len;
    if (!(s_hash = x509_sig_hash(&alg))) return A_NONE;
    if (s_hash == HASH_SHA256) sha256_init(&s_h2); else sha512_init(&s_h5, s_hash == HASH_SHA384);
    s_tbs_left = tbs;
    eat((int)(p - (s_buf + s_at)));

    /* Whose list: the certificate's own authority's, and nobody else's. */
    if (!whole(0x30, &in, &size)) return A_NONE;
    hash_buf(HASH_SHA256, s_buf + s_at, (u32)size, digest);
    if (!eq(digest, l->name256, 32)) return A_NONE;
    eat(size);
    /* Made when, and good until when: both, or it is not taken. */
    if (!(tag = whole(0, &in, &size)) || !der_time(&in, tag, &d, &t)) return A_NONE;
    from = stamp(d, t);
    eat(size);
    if (!(tag = whole(0, &in, &size)) || !der_time(&in, tag, &d, &t)) return A_NONE;
    until = stamp(d, t);
    eat(size);

    /* The withdrawn ones: each its number and its day.  One that asks to
     * be understood in a way this does not know (another authority's
     * certificate, say) makes the whole list unusable. */
    if (s_tbs_left) {
        if (!head(&tag, &hl, &len)) return A_NONE;
        if (tag == 0x30) {
            if ((u32)hl + len > s_tbs_left) return A_NONE;
            eat(hl);
            for (seq = len; seq; seq -= (u32)size) {
                DerSpan tm;
                int tt;
                if (!whole(0x30, &in, &size) || (u32)size > seq) return A_NONE;
                p = in.p; e = in.p + in.len;
                if (!der_want(&p, e, 0x02, &x, 0) || !der_next(&p, e, &tt, &tm, 0)) return A_NONE;
                if (is(&x, l->serial, l->nserial)) {
                    if (!der_time(&tm, tt, &w->date, &t)) return A_NONE;
                    gone = 1;
                }
                if (p < e) {
                    x.p = p; x.len = (int)(e - p);
                    if (critical(&x)) return A_NONE;
                }
                eat(size);
                if (ms_now() - said >= 250) {
                    said = ms_now();
                    shown = 1;
                    progress(host, s_done / (s_total / 100 + 1));
                    busy_breathe();
                    if (net_stop_asked()) return A_NONE;
                }
            }
            if (shown) progress(host, 100);          /* all of them read: not left standing at 98 */
        }
    }
    /* The list's own extensions: which certificates it is for.  A list of
     * changes only (a delta), or any demand not understood: unusable. */
    if (s_tbs_left) {
        if (!whole(0xA0, &in, &size) || (u32)size != s_tbs_left) return A_NONE;
        p = in.p; e = in.p + in.len;
        if (!der_want(&p, e, 0x30, &x, 0) || p != e) return A_NONE;
        p = x.p; e = x.p + x.len;
        while (p < e) {
            DerSpan ext, oid, val;
            const u8 *q, *qe;
            int crit = 0;
            if (!der_want(&p, e, 0x30, &ext, 0)) return A_NONE;
            q = ext.p; qe = ext.p + ext.len;
            if (!der_want(&q, qe, 0x06, &oid, 0)) return A_NONE;
            if (der_want(&q, qe, 0x01, &val, 0)) crit = val.len == 1 && val.p[0];
            if (!der_want(&q, qe, 0x04, &val, 0)) return A_NONE;
            if (oid.len == 3 && oid.p[0] == 0x55 && oid.p[1] == 0x1D && oid.p[2] == 0x1C) { if (!covers(&val, l)) return A_NONE; }
            else if (crit || (oid.len == 3 && oid.p[0] == 0x55 && oid.p[1] == 0x1D && oid.p[2] == 0x1B)) return A_NONE;
        }
        eat(size);
    }
    if (s_tbs_left) return A_NONE;
    if (s_hash == HASH_SHA256) sha256_final(&s_h2, digest); else sha512_final(&s_h5, digest);

    /* How it says it is signed, the same as inside; then the signature,
     * the last thing in it, by the authority's own key. */
    if (!whole(0x30, &in, &size) || size != ninner || !eq(s_buf + s_at, inner, size)) return A_NONE;
    eat(size);
    if (!whole(0x03, &sig, &size) || s_done + (u32)size != s_total) return A_NONE;
    p = inner;
    if (!der_want(&p, inner + ninner, 0x30, &alg, 0) || !x509_signed(&alg, 0, 0, digest, &sig, 1)) return A_NONE;

    if (gone) return A_GONE;
    if (until < from) return A_NONE;
    w->until = until;
    if (NOCLOCK) {
        if (site && until - from > AGE_S) return A_NONE;
        window(from, until);
        return A_GOOD;
    }
    if ((from > s_now && from - s_now > SLACK_S) || (s_now > until && s_now - until > SLACK_S)) return A_NONE;
    return A_GOOD;
}

/* ---- one certificate's roads over the network -------------------------------- */
static int roads(const X509Link *l, int site, When *w, int *road)
{
    Sha256 h;
    u8 key[32];
    int k, a, i, slot = -1;

    *road = ROAD_OCSP_FIRST ? R_ASKED : R_LIST;
    /* Its authority, at these addresses, said nothing a moment ago? */
    sha256_init(&h);
    sha256_update(&h, l->name256, 32);
    sha256_update(&h, (const u8 *)l->ocsp, LINK_URL);
    sha256_update(&h, (const u8 *)l->list, LINK_URL);
    sha256_final(&h, key);
    for (i = 0; i < SILENT_KEPT; i++)
        if (s_silent[i].at && eq(s_silent[i].key, key, 8)) {
            if (ms_now() - s_silent[i].at < SILENT_MS) { *road = R_REMEMBERED; return V_NONE; }
            slot = i;
        }

    for (k = 0; k < 2 && l->nserial; k++) {
        int ocsp = !k == !!ROAD_OCSP_FIRST;
        const char *url = ocsp ? l->ocsp : l->list;
        if (!url[0]) continue;
        *road = ocsp ? R_ASKED : R_LIST;
        /* Ten seconds of silence in all: half for each road where there are two. */
        s_until = ms_now() + (l->ocsp[0] && l->list[0] ? QUIET_MS / 2 : QUIET_MS);
        if (ocsp) {
            a = ask(l, site, 0, w);
            if (OCSP_SHA1_RETRY && a == A_BAD && s_status == 6 && !net_stop_asked()) {
                tcp_close();
                a = ask(l, site, 1, w);
            }
        } else
            a = listed(l, site, url, w);
#ifdef REVOKE_TRACE                      /* a build for looking into it says how each road ended (the A_ numbers above) */
        serial_printf("[revoke?] %s: %s: %d, status %d, %u of %u bytes\n", l->who, url, a, s_status, s_done, s_total);
#endif
        if (s_out) tcp_close();          /* the asking's own conversation; never the proved one */
        if (a == A_GOOD) return V_GOOD;
        if (a == A_GONE) return V_GONE;
        if (net_stop_asked()) return V_NONE;
    }
    if (slot < 0) slot = (int)(s_nsilent++ % SILENT_KEPT);
    memcpy8(s_silent[slot].key, key, 8);
    s_silent[slot].at = ms_now() | 1;
    return V_NONE;
}

/* ---- the whole of it ------------------------------------------------------------ */
static void said(const char *host, const char *auth, int road, int v, u32 t0)
{
    static const char *const R[] = { "stapled", "remembered", "list", "asked", "no address", "must-staple" };
    /* "no address: no answer": nobody could be asked, and it is let in. */
    serial_printf("[revoke] %s: %s%s%s%s: %s; ms %u\n", host, auth ? "authority " : "", auth ? auth : "", auth ? ": " : "",
                  R[road], v == V_GONE ? "withdrawn" : v == V_GOOD && road != R_NOBODY ? "good" : "no answer", ms_now() - t0);
}

int revoke_check(const char *host, void (*note)(const char *), char *why, int whycap)
{
    const X509Link *l;
    const u8 *st;
    Known *k;
    When w;
    u8 fp[32];
    char day[12];
    u32 d, t, t0;
    int n = x509_path(), nst, i, v = V_NONE, road = R_NOBODY, a, pending = 0, how = STANDS_UNCHECKED;

    s_note = note;
    s_out = 0;
    why[0] = 0;
    w.until = w.date = 0;
    s_now = rtc_utc(&d, &t) ? stamp(d, t) : 0;
    if (n < 1 || !x509_link_fp(0, fp)) { fmt_str(why, (usize)whycap, "its authority did not answer whether the certificate still stands"); return V_NONE; }
    if (NOCLOCK && eq(fp, s_memo, 32) && ms_now() - s_memo_at < 30000) { x509_standing(STANDS_REMEMBERED); return V_GOOD; }

    /* The site's own certificate, first by what costs no asking. */
    t0 = ms_now();
    nst = tls_staple(&st);
    if (nst && (l = x509_link(0)) != 0) {
        a = answer(st, nst, l, 1, &w);
        road = R_STAPLED;
        if (a == A_GOOD) { v = V_GOOD; how = STANDS_STAPLED; }
        else if (a == A_GONE) v = V_GONE;
        else if (a == A_BAD && STAPLE_BAD_REFUSES) {
            said(host, 0, road, V_NONE, t0);
            fmt_str(why, (usize)whycap, "the proof it sent that its certificate still stands does not check out");
            return V_NONE;
        } else nst = 0;
    } else nst = 0;
    if (!nst && x509_must_staple()) {
        said(host, 0, R_MUST, V_NONE, t0);
        fmt_str(why, (usize)whycap, "its certificate promises proof that it still stands, and the site sent none");
        return V_NONE;
    }
    if (!nst) {
        k = NOCLOCK ? 0 : known(0, fp);
        if (k && (k->v == V_GONE || s_now <= k->until)) {
            v = k->v; w.date = k->date;
            road = k->how == STANDS_NOBODY ? R_NOBODY : R_REMEMBERED;
            how = k->how == STANDS_NOBODY ? STANDS_NOBODY : STANDS_REMEMBERED;
        } else pending = 1;
    }
    if (!pending) said(host, 0, road, v, t0);

    /* Then the authorities' certificates, the highest first: each from
     * what is remembered, else asked about. */
    for (i = n - 1; ASK_AUTHORITIES && i >= 1 && (pending || v == V_GOOD); i--) {
        int av, ar = R_REMEMBERED;
        u8 afp[32];
        When aw;
        u32 a0 = ms_now();
        aw.until = aw.date = 0;
        x509_link_fp(i, afp);
        k = NOCLOCK ? 0 : known(1, afp);
        if (k && (k->v == V_GONE || s_now <= k->until)) {
            if (k->v == V_GOOD) continue;
            av = V_GONE; aw.date = k->date;
            l = 0;
        } else if (!(l = x509_link(i))) av = V_NONE, ar = R_ASKED;
        else if (!l->named) { av = V_GOOD; ar = R_NOBODY; aw.until = 0xFFFFFFFFu; }
        else av = roads(l, 0, &aw, &ar);
        if (ar != R_REMEMBERED || av != V_GOOD) said(host, l ? l->who : "above it", ar, av, a0);
        if (net_stop_asked()) { v = V_NONE; pending = 0; break; }
        if (av != V_NONE && ar != R_REMEMBERED) remember(1, afp, av, &aw, 0);
        if (av != V_GOOD) {
            v = av; pending = 0;
            if (av == V_GONE) {
                fmt_str(day, sizeof day, "%u-%02u-%02u", aw.date / 10000, aw.date / 100 % 100, aw.date % 100);
                fmt_str(why, (usize)whycap, "an authority in its chain was withdrawn on %s", day);
            } else fmt_str(why, (usize)whycap, "nobody answered whether an authority in its chain still stands");
            break;
        }
    }

    /* And the site's own, asked about, if nothing said so far. */
    if (pending) {
        t0 = ms_now();
        if (!(l = x509_link(0))) v = V_NONE, road = R_ASKED;
        else if (!l->named) { v = V_GOOD; road = R_NOBODY; how = STANDS_NOBODY; w.until = 0xFFFFFFFFu; }
        else {
            v = roads(l, 1, &w, &road);
            how = road == R_LIST ? STANDS_LIST : STANDS_ASKED;
        }
        said(host, 0, road, v, t0);
        if (v != V_NONE && road != R_REMEMBERED && !net_stop_asked()) remember(0, fp, v, &w, how);
    }

    /* Back to the proved connection, if it waited.  Its server may have
     * said goodbye meanwhile (some give a connection that asks nothing a
     * second and no more): then it is ended here and the call made again
     * (conn.c), not left for the app's first request to fall into nothing. */
    if (s_out == 1) {
        int back = tcp_unpark();
        if (back == 2) {
            serial_printf("[revoke] %s: its server hung up while it waited; calling again\n", host);
            tls_close();
            tcp_close();
        }
        s_out = back == 1 ? 0 : 2;
    }
    if (net_stop_asked()) { fmt_str(why, (usize)whycap, "stopped"); return V_NONE; }
    if (v == V_GOOD) {
        x509_standing(how);
        tls_stands();
        memcpy8(s_memo, fp, 32);
        s_memo_at = ms_now();
        return s_out == 2 ? 2 : V_GOOD;
    }
    if (!why[0]) {
        if (v == V_GONE) {
            fmt_str(day, sizeof day, "%u-%02u-%02u", w.date / 10000, w.date / 100 % 100, w.date % 100);
            fmt_str(why, (usize)whycap, "its certificate was withdrawn by its authority on %s", day);
        } else fmt_str(why, (usize)whycap, "its authority did not answer whether the certificate still stands");
    }
    return v;
}

/* ---- while the clock is being set (nts.c) -------------------------------------- */
void revoke_clock(int on)
{
    s_clock = on;
    if (on) { s_wfrom = 0; s_wto = 0xFFFFFFFFu; s_wset = 0; }
}

/* The time a server just gave, in seconds since 2000: inside what the
 * answers judged without a clock hold between?  Asked once: the answers
 * are done with then. */
int revoke_clock_ok(u32 secs)
{
    int ok = !s_wset || ((secs >= s_wfrom || s_wfrom - secs <= SLACK_S) && (secs <= s_wto || secs - s_wto <= SLACK_S));
    s_wset = 0;
    return ok;
}
