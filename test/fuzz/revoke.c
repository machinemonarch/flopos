/* revoke.c -- the readers of what an authority says about a certificate
 * (src/kernel/revoke.c: its answer, OCSP, and its list of withdrawn ones,
 * a CRL, as it streams), given garbage.
 *
 * fuzz.py makes a root, an authority under it and a site's certificate
 * that names where to ask (FUZZ_REVOKE is their folder); that chain is
 * proved once, as a handshake would, and then every input is one thing
 * said about it.  An input's first byte picks who says it:
 *     0  the site's authority, asked            1  ... its list
 *     2  the authority's own authority, asked   3  ... its list
 *     4  the site itself, sending the answer along (stapled)
 *     5-8  as 0-3, and the input is the whole http answer, its head too
 * The rest is what is said.  The other certificate's roads get honest
 * answers, so the reading gets as far as the garbage.  The mode: bit 0
 * takes every signature as good (what comes after the signature's check
 * is read as well -- a real one could not be forged); bit 1 has the clock
 * being set; bits 2-3 the http head (a length, none, a wrong one); bits
 * 4-15 how many bytes come at a time; bit 16 the proved connection will
 * not step aside.
 *
 *   revoke --check        the question's form and the clock's rules, tried one by one (revoketest.py)
 */
#include "../../src/kernel/revoke.c"     /* in here whole: its tables are emptied between inputs */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *fuzz_name = "revoke";
const u32 fuzz_max = 32 * 1024;

void kshim_reset(void);
void fuzz_fail(const char *why);
int real_ecdsa_verify(int curve, const u8 *pub, int publen, const u8 *sig, int siglen, const u8 *hash, int hlen);

static int s_forge;
int ecdsa_verify(int curve, const u8 *pub, int publen, const u8 *sig, int siglen, const u8 *hash, int hlen)
{
    return s_forge ? 1 : real_ecdsa_verify(curve, pub, publen, sig, siglen, hash, hlen);
}

/* ---- the network, pretended -------------------------------------------------- */
enum { SLOTS = 4 };
static const char *const PATHS[SLOTS] = { "/ocsp-s", "/mid.crl", "/ocsp-root", "/root.crl" };
static struct { const u8 *p; u32 len; int raw; } s_serve[SLOTS];   /* what each address answers; p 0: nobody there */
static u8  *s_out_buf;                   /* the answer being sent: head and body */
static u32  s_out_len, s_out_at, s_piece, s_head, s_asked;
static int  s_to, s_nopark;
static const u8 *s_stapled; static int s_nstapled;
static struct { char head[1024]; u8 body[256]; int nbody; } s_sent[SLOTS];   /* the last question to each address, as sent */

u32  ip_lookup(const char *name) { (void)name; return 0x0A000202u; }
int  tcp_done(void) { return 0; }
int  tcp_park(void) { return !s_nopark; }
int  tcp_unpark(void) { return !s_nopark; }
int  tcp_pending(int wait_ms) { (void)wait_ms; return 0; }
void tcp_close(void) { free(s_out_buf); s_out_buf = 0; s_out_len = s_out_at = 0; s_to = -1; }
int  tcp_connect(u32 to, u16 port, int wait_ms) { (void)to; (void)port; (void)wait_ms; tcp_close(); s_to = -2; return 1; }
int  tcp_write(const u8 *data, int len)
{
    char hd[80];
    const char *at = len > 5 ? (const char *)memchr(data, '/', (size_t)len) : 0;
    int i, n;
    if (getenv("FUZZ_SAY")) { fwrite(data, 1, (size_t)len, stdout); printf("\n"); }   /* for --one: what was asked, as sent */
    if (s_to != -2) {                    /* a question's body */
        if (s_to >= 0 && len <= (int)sizeof s_sent[0].body) { memcpy(s_sent[s_to].body, data, (size_t)len); s_sent[s_to].nbody = len; }
        return len;
    }
    s_to = -1;
    s_asked++;
    for (i = 0; at && i < SLOTS; i++)
        if ((size_t)(len - (int)(at - (const char *)data)) >= strlen(PATHS[i]) && !memcmp(at, PATHS[i], strlen(PATHS[i]))) s_to = i;
    if (s_to >= 0 && len < (int)sizeof s_sent[0].head) { memcpy(s_sent[s_to].head, data, (size_t)len); s_sent[s_to].head[len] = 0; s_sent[s_to].nbody = 0; }
    if (s_to < 0 || !s_serve[s_to].p) return len;
    n = s_serve[s_to].raw ? 0 :
        s_head == 1 ? snprintf(hd, sizeof hd, "HTTP/1.0 200 OK\r\n\r\n") :
        s_head == 2 ? snprintf(hd, sizeof hd, "HTTP/1.1 200 OK\r\ncontent-LENGTH:  %u\r\n\r\n", s_serve[s_to].len / 2 + 3) :
                      snprintf(hd, sizeof hd, "HTTP/1.0 200 OK\r\nContent-Length: %u\r\n\r\n", s_serve[s_to].len);
    s_out_len = (u32)n + s_serve[s_to].len;
    s_out_buf = malloc(s_out_len ? s_out_len : 1);
    memcpy(s_out_buf, hd, (size_t)n);
    memcpy(s_out_buf + n, s_serve[s_to].p, s_serve[s_to].len);
    s_out_at = 0;
    return len;
}
int  tcp_read(u8 *buf, int max, int wait_ms)
{
    u32 n = s_out_len - s_out_at;
    (void)wait_ms;
    if (!s_out_buf || !n) return 0;
    if (n > s_piece) n = s_piece;
    if (n > (u32)max) n = (u32)max;
    memcpy(buf, s_out_buf + s_out_at, n);
    s_out_at += n;
    return (int)n;
}
void tls_close(void) { }
int  tls_settle(int wait_ms) { (void)wait_ms; return 1; }
void tls_stands(void) { }
int  tls_staple(const u8 **p) { *p = s_stapled; return s_nstapled; }

/* ---- the chain, proved once; the honest answers ------------------------------- */
static u8 *s_good[SLOTS]; static u32 s_good_len[SLOTS];

static u8 *slurp(const char *name, u32 *len)
{
    char path[1024];
    FILE *f;
    u8 *b = malloc(64 * 1024);
    snprintf(path, sizeof path, "%s/%s", getenv("FUZZ_REVOKE") ? getenv("FUZZ_REVOKE") : ".", name);
    if (!(f = fopen(path, "rb"))) { fprintf(stderr, "no %s\n", path); exit(2); }
    *len = (u32)fread(b, 1, 64 * 1024, f);
    fclose(f);
    return b;
}

static void prove(void)
{
    static const char *const GOOD[SLOTS] = { "ocsp-s.good", "mid.crl.good", "ocsp-root.good", "root.crl.good" };
    static int done;
    const u8 *certs[4];
    int lens[4], n = 0, i;
    u32 len, at = 0;
    u8 *chain;
    char why[160];
    if (done) return;
    done = 1;
    chain = slurp("chain.bin", &len);
    while (n < 4 && at + 2 <= len) {
        u32 l = (u32)(chain[at] << 8 | chain[at + 1]);
        certs[n] = chain + at + 2; lens[n++] = (int)l;
        at += 2 + l;
    }
    kshim_reset();
    if (!x509_check(certs, lens, n, "10.0.2.2", why, (int)sizeof why)) { fprintf(stderr, "the chain is not proved: %s\n", why); exit(2); }
    if (x509_path() != 2) { fprintf(stderr, "the chain is %d long, not 2\n", x509_path()); exit(2); }
    for (i = 0; i < SLOTS; i++) s_good[i] = slurp(GOOD[i], &s_good_len[i]);
}

static void forget(void)
{
    memset(s_known, 0, sizeof s_known); memset(s_nknown, 0, sizeof s_nknown);
    memset(s_silent, 0, sizeof s_silent); s_nsilent = 0;
    memset(s_memo, 0, sizeof s_memo); s_memo_at = 0;
    s_asked = 0;
}

/* One visit: who answers what is in s_serve and s_stapled. */
static int visit(void)
{
    char *why = malloc(100);             /* exact: writing past it is caught */
    int r;
    why[0] = 1;
    r = revoke_check("10.0.2.2", 0, why, 100);
    if (r < -1 || r > 2) fuzz_fail("a verdict that is none of the four");
    if (!memchr(why, 0, 100)) fuzz_fail("a reason without an end");
    if (r <= 0 && !why[0]) fuzz_fail("refused without a reason");
    if (getenv("FUZZ_SAY")) printf("%d %s (%u asked)\n", r, why, s_asked);
    free(why);
    tcp_close();
    return r;
}

static void honest(void)
{
    int i;
    for (i = 0; i < SLOTS; i++) { s_serve[i].p = s_good[i]; s_serve[i].len = s_good_len[i]; s_serve[i].raw = 0; }
    s_stapled = 0; s_nstapled = 0;
    s_piece = 1460; s_head = 0; s_nopark = 0; s_forge = 0;
}

void fuzz_one(const u8 *data, u32 len, u32 mode)
{
    u8 *own;
    int who, slot;
    if (len < 2) return;
    prove();
    kshim_reset();
    forget();
    honest();
    own = malloc(len - 1);               /* exact, so reading past it is caught */
    memcpy(own, data + 1, len - 1);
    who = data[0] % 9;
    s_forge = (int)(mode & 1);
    s_head = (mode >> 2) & 3;
    s_piece = 1 + ((mode >> 4) & 0xFFF);
    s_nopark = (int)((mode >> 16) & 1);
    if (who == 4) { s_stapled = own; s_nstapled = (int)(len - 1); }
    else {
        slot = who > 4 ? who - 5 : who;
        s_serve[slot].p = own; s_serve[slot].len = len - 1; s_serve[slot].raw = who > 4;
        s_serve[slot ^ 1].p = 0;         /* that certificate's other road: nobody there */
    }
    if (mode & 2) revoke_clock(1);
    visit();
    if (mode & 2) { revoke_clock(0); (void)revoke_clock_ok(s_now + (mode >> 20)); }
    visit();                             /* and again, with whatever it remembered */
    free(own);
}

/* ---- the clock's rules (--check) ---------------------------------------------- */
static int s_bad;
static void want(const char *what, int got, int should)
{
    printf("%-7s %s\n", got == should ? "ok" : "FAILED", what);
    if (got != should) { printf("        got %d, not %d\n", got, should); s_bad = 1; }
}

/* The question last sent to an address: is it, byte for byte, openssl's
 * own question about that certificate (the file)?  One in the address is
 * read strictly: base 64 with only %2B, %2F and %3D written out. */
static int same_question(int slot, const char *file)
{
    static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    u8 got[512], *theirs;
    u32 ntheirs, acc = 0;
    int n = 0, bits = 0, pad = 0;
    const char *p = strstr(s_sent[slot].head, PATHS[slot]), *at;
    theirs = slurp(file, &ntheirs);
    if (!p) return 0;
    if (s_sent[slot].nbody) return (u32)s_sent[slot].nbody == ntheirs && !memcmp(s_sent[slot].body, theirs, ntheirs);
    for (p = strchr(p + 1, '/') + 1; *p && *p != ' ' && n < (int)sizeof got; p++) {
        int c = *p;
        if (c == '%') {
            c = !strncmp(p, "%2B", 3) ? '+' : !strncmp(p, "%2F", 3) ? '/' : !strncmp(p, "%3D", 3) ? '=' : 0;
            if (!c) return 0;
            p += 2;
        } else if (c == '+' || c == '/' || c == '=') return 0;       /* must not stand bare in an address */
        if (c == '=') { pad++; continue; }
        if (pad || !(at = strchr(B64, c))) return 0;
        acc = acc << 6 | (u32)(at - B64); bits += 6;
        if (bits >= 8) { bits -= 8; got[n++] = (u8)(acc >> bits); }
    }
    return (u32)n == ntheirs && !memcmp(got, theirs, ntheirs);
}

int fuzz_extra(int argc, char **argv)
{
    u32 nfar, nlong, nroot, far, date, tod;
    u8 *afar, *along, *aroot;
    (void)argc; (void)argv;
    prove();
    forget(); honest();
    want("an honest authority's answers: the site is let in", visit(), 1);
    want("the question in an address is openssl's own, byte for byte", same_question(0, "pki/s.sha256.req"), 1);
    want("... and a posted one", same_question(2, "pki/mid.sha256.req"), 1);
    forget(); honest();
    s_serve[0].p = (const u8 *)"\x30\x03\x0A\x01\x06"; s_serve[0].len = 5;      /* "unauthorized": asked once more, by SHA-1 */
    visit();
    want("... and the second question, by SHA-1", same_question(0, "pki/s.sha1.req"), 1);
    afar = slurp("far.ocsp", &nfar);     /* an honest answer dated 1500 days ahead of this clock, three days long */
    along = slurp("long.ocsp", &nlong);  /* ... and one thirty days long */
    aroot = slurp("far-root.ocsp", &nroot);   /* ... and the authority's own, dated as the first */
    kshim_reset();
    rtc_utc(&date, &tod);
    far = stamp(date, tod) + 1500u * 86400u;

    forget(); honest();
    s_serve[0].p = afar; s_serve[0].len = nfar; s_serve[1].p = 0;
    want("the clock set: an answer dated years ahead is not taken, the site is refused", visit(), 0);

    forget();
    s_serve[2].p = aroot; s_serve[2].len = nroot; s_serve[3].p = 0;
    revoke_clock(1);
    want("the clock being set: the same answer is judged by its own dates, and taken", visit(), 1);
    revoke_clock(0);
    want("... and a time inside its dates is believed", revoke_clock_ok(far + 86400u), 1);
    s_asked = 0;
    s_serve[2].p = s_good[2]; s_serve[2].len = s_good_len[2];      /* the authority's own answer honest again: only the site's is in doubt */
    want("the clock set again: nothing of that was remembered, the site is refused", visit(), 0);
    want("... after asking anew", s_asked > 0, 1);

    forget();
    s_serve[2].p = aroot; s_serve[2].len = nroot;
    revoke_clock(1); visit(); revoke_clock(0);
    want("the clock being set: a time years before the answer's dates is not believed", revoke_clock_ok(far - 1400u * 86400u), 0);
    forget();
    revoke_clock(1); visit(); revoke_clock(0);
    want("... nor one a week after them", revoke_clock_ok(far + 10u * 86400u), 0);
    forget();
    revoke_clock(1); visit(); revoke_clock(0);
    want("... one half a day after them is (a day's give)", revoke_clock_ok(far + 3u * 86400u + 43200u), 1);

    forget(); honest();
    s_serve[0].p = along; s_serve[0].len = nlong; s_serve[1].p = 0;
    s_serve[2].p = aroot; s_serve[2].len = nroot; s_serve[3].p = 0;
    revoke_clock(1);
    want("the clock being set: an answer thirty days long is taken", visit(), 1);
    revoke_clock(0);
    want("... but believed for ten: a time twenty days into it is not", revoke_clock_ok(far + 20u * 86400u), 0);

    forget(); honest();
    want("no connection made while the clock is set: any time is believed", revoke_clock_ok(12345), 1);
    return s_bad;
}
