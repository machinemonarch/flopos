/* ===========================================================================
 * x509.c -- is this site who it says it is?
 *
 * A secure site sends a chain of certificates: its own, which names it and
 * carries its public key, then one or more from the authorities that
 * vouch for it, each signed by the next.  The chain is believed if it ends
 * at an authority this machine already trusts (a root, from ROOTS.DAT on
 * the floppy, made from Mozilla's list), every signature in it checks out,
 * every certificate is in date by the laptop's own clock, every authority
 * in it is allowed to vouch, and the first certificate names the site that
 * was asked for.
 *
 * Certificates arrive as DER: nested tag, length, value.  Everything read
 * here comes from whoever answered, so every length is checked against
 * what is left before it is believed, and anything not understood is
 * refused rather than guessed at.  An extension marked critical that this
 * does not know refuses the certificate, as the standard says it must.
 *
 * A certificate found in WITHDRAW.DAT (the floppy's own list of withdrawn
 * ones, made with ROOTS.DAT) is refused here.  Whether its authority has
 * withdrawn it since is asked afterwards, over the network (revoke.c): what
 * that needs of the proved chain is handed over from here (x509_links), and
 * every signature it meets is checked here (x509_signed), nowhere else.
 *
 * What it does not do: fetch an authority's certificate a site forgot to
 * send.
 * ===========================================================================
 */
#include "flopos.h"
#include "inflate.h"
#include "io.h"

typedef DerSpan Span;

/* ---- DER ------------------------------------------------------------------ */
/* One element at *p: its tag, its value, and (if asked) the whole thing,
 * header included.  *p moves past it. */
static int der(const u8 **p, const u8 *end, int *tag, Span *val, Span *whole)
{
    const u8 *q = *p, *start = *p;
    int len;

    if (end - q < 2) return 0;
    *tag = q[0];
    if ((q[0] & 0x1F) == 0x1F) return 0;         /* long tags: never in a cert */
    len = q[1];
    q += 2;
    if (len & 0x80) {
        int k = len & 0x7F;
        if (k < 1 || k > 3 || end - q < k) return 0;
        len = 0;
        while (k--) len = (len << 8) | *q++;
    }
    if (len < 0 || end - q < len) return 0;
    val->p = q;
    val->len = len;
    if (whole) { whole->p = start; whole->len = (int)(q + len - start); }
    *p = q + len;
    return 1;
}

static int want(const u8 **p, const u8 *end, int tag, Span *val, Span *whole)
{
    int t;
    const u8 *save = *p;
    if (!der(p, end, &t, val, whole) || t != tag) { *p = save; return 0; }
    return 1;
}

static int same(const Span *a, const u8 *b, int blen)
{
    int i;
    if (a->len != blen) return 0;
    for (i = 0; i < blen; i++) if (a->p[i] != b[i]) return 0;
    return 1;
}

static int same_span(const Span *a, const Span *b) { return same(a, b->p, b->len); }

/* ---- the numbers that name things ------------------------------------------ */
static const u8 OID_RSA[]       = { 0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x01 };
static const u8 OID_RSA_PSS[]   = { 0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x0A };
static const u8 OID_RSA_256[]   = { 0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x0B };
static const u8 OID_RSA_384[]   = { 0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x0C };
static const u8 OID_RSA_512[]   = { 0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x0D };
static const u8 OID_RSA_SHA1[]  = { 0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x05 };
static const u8 OID_ECDSA_SHA1[]= { 0x2A,0x86,0x48,0xCE,0x3D,0x04,0x01 };
static const u8 OID_MGF1[]      = { 0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x08 };
static const u8 OID_EC[]        = { 0x2A,0x86,0x48,0xCE,0x3D,0x02,0x01 };
static const u8 OID_P256[]      = { 0x2A,0x86,0x48,0xCE,0x3D,0x03,0x01,0x07 };
static const u8 OID_P384[]      = { 0x2B,0x81,0x04,0x00,0x22 };
static const u8 OID_ECDSA_256[] = { 0x2A,0x86,0x48,0xCE,0x3D,0x04,0x03,0x02 };
static const u8 OID_ECDSA_384[] = { 0x2A,0x86,0x48,0xCE,0x3D,0x04,0x03,0x03 };
static const u8 OID_ECDSA_512[] = { 0x2A,0x86,0x48,0xCE,0x3D,0x04,0x03,0x04 };
static const u8 OID_SHA256[]    = { 0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x01 };
static const u8 OID_SHA384[]    = { 0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x02 };
static const u8 OID_SHA512[]    = { 0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x03 };
static const u8 OID_BASIC[]     = { 0x55,0x1D,0x13 };
static const u8 OID_KU[]        = { 0x55,0x1D,0x0F };
static const u8 OID_EKU[]       = { 0x55,0x1D,0x25 };
static const u8 OID_SAN[]       = { 0x55,0x1D,0x11 };
static const u8 OID_NC[]        = { 0x55,0x1D,0x1E };
static const u8 OID_POLICIES[]  = { 0x55,0x1D,0x20 };
static const u8 OID_POLMAP[]    = { 0x55,0x1D,0x21 };
static const u8 OID_POLCONS[]   = { 0x55,0x1D,0x24 };
static const u8 OID_INHIBIT[]   = { 0x55,0x1D,0x36 };
static const u8 OID_SERVER[]    = { 0x2B,0x06,0x01,0x05,0x05,0x07,0x03,0x01 };
static const u8 OID_ANY_EKU[]   = { 0x55,0x1D,0x25,0x00 };
static const u8 OID_ORG[]       = { 0x55,0x04,0x0A };
static const u8 OID_CN[]        = { 0x55,0x04,0x03 };
/* For revoke.c: where to ask whether a certificate still stands, the
 * promise of a stapled answer (RFC 7633), and who may sign such answers. */
static const u8 OID_CRLDP[]     = { 0x55,0x1D,0x1F };
static const u8 OID_AIA[]       = { 0x2B,0x06,0x01,0x05,0x05,0x07,0x01,0x01 };
static const u8 OID_AD_OCSP[]   = { 0x2B,0x06,0x01,0x05,0x05,0x07,0x30,0x01 };
static const u8 OID_TLSFEAT[]   = { 0x2B,0x06,0x01,0x05,0x05,0x07,0x01,0x18 };
static const u8 OID_OCSPSIGN[]  = { 0x2B,0x06,0x01,0x05,0x05,0x07,0x03,0x09 };
#define IS(span, oid) same(&(span), oid, (int)sizeof oid)

/* ---- keys and signatures ------------------------------------------------------ */
enum { KEY_NONE, KEY_RSA, KEY_P256, KEY_P384 };
enum { SIG_NONE, SIG_PKCS1, SIG_PSS, SIG_ECDSA };

typedef struct { int type; Span n, e, pt; } Key;

static int read_key(const Span *spki, Key *k)
{
    const u8 *p = spki->p, *end = spki->p + spki->len;
    Span alg, oid, bits, rest;
    const u8 *a, *aend;

    k->type = KEY_NONE;
    if (!want(&p, end, 0x30, &rest, 0) || p != end) return 0;   /* the wrapper */
    p = rest.p; end = rest.p + rest.len;
    if (!want(&p, end, 0x30, &alg, 0) || !want(&p, end, 0x03, &bits, 0)) return 0;
    if (bits.len < 2 || bits.p[0] != 0) return 0;             /* whole bytes  */
    a = alg.p; aend = alg.p + alg.len;
    if (!want(&a, aend, 0x06, &oid, 0)) return 0;

    if (IS(oid, OID_RSA)) {
        const u8 *q = bits.p + 1, *qend = bits.p + bits.len;
        if (!want(&q, qend, 0x30, &rest, 0)) return 0;
        q = rest.p; qend = rest.p + rest.len;
        if (!want(&q, qend, 0x02, &k->n, 0) || !want(&q, qend, 0x02, &k->e, 0)) return 0;
        k->type = KEY_RSA;
        return 1;
    }
    if (IS(oid, OID_EC)) {
        Span curve;
        if (!want(&a, aend, 0x06, &curve, 0)) return 0;
        k->pt.p = bits.p + 1;
        k->pt.len = bits.len - 1;
        if (IS(curve, OID_P256) && k->pt.len == 65) { k->type = KEY_P256; return 1; }
        if (IS(curve, OID_P384) && k->pt.len == 97) { k->type = KEY_P384; return 1; }
    }
    return 0;                                   /* anything else: not ours  */
}

static int hash_of(const Span *oid)
{
    if (IS(*oid, OID_SHA256)) return HASH_SHA256;
    if (IS(*oid, OID_SHA384)) return HASH_SHA384;
    if (IS(*oid, OID_SHA512)) return HASH_SHA512;
    return 0;
}

/* An AlgorithmIdentifier for a signature: which kind, which hash, and for
 * PSS the salt length. */
static int read_sig_alg(const Span *alg, int *kind, int *hash, int *salt)
{
    const u8 *p = alg->p, *end = alg->p + alg->len;
    Span oid, params;

    *kind = SIG_NONE; *hash = 0; *salt = 0;
    if (!want(&p, end, 0x06, &oid, 0)) return 0;
    if (IS(oid, OID_RSA_256)) { *kind = SIG_PKCS1; *hash = HASH_SHA256; return 1; }
    if (IS(oid, OID_RSA_384)) { *kind = SIG_PKCS1; *hash = HASH_SHA384; return 1; }
    if (IS(oid, OID_RSA_512)) { *kind = SIG_PKCS1; *hash = HASH_SHA512; return 1; }
    if (IS(oid, OID_ECDSA_256)) { *kind = SIG_ECDSA; *hash = HASH_SHA256; return 1; }
    if (IS(oid, OID_ECDSA_384)) { *kind = SIG_ECDSA; *hash = HASH_SHA384; return 1; }
    if (IS(oid, OID_ECDSA_512)) { *kind = SIG_ECDSA; *hash = HASH_SHA512; return 1; }
    if (IS(oid, OID_RSA_PSS)) {
        /* SEQUENCE { [0] hash, [1] MGF1(hash), [2] salt length } -- the
         * defaults are SHA-1, which is not accepted here. */
        const u8 *q, *qend;
        Span h, inner, o, m, s;
        if (!want(&p, end, 0x30, &params, 0)) return 0;
        q = params.p; qend = params.p + params.len;
        if (!want(&q, qend, 0xA0, &h, 0)) return 0;
        { const u8 *r = h.p, *rend = h.p + h.len;
          if (!want(&r, rend, 0x30, &inner, 0)) return 0;
          r = inner.p; rend = inner.p + inner.len;
          if (!want(&r, rend, 0x06, &o, 0)) return 0;
          *hash = hash_of(&o); }
        if (!*hash) return 0;
        if (!want(&q, qend, 0xA1, &m, 0)) return 0;
        { const u8 *r = m.p, *rend = m.p + m.len;
          Span mo, mp, ho, hp;
          if (!want(&r, rend, 0x30, &inner, 0)) return 0;
          r = inner.p; rend = inner.p + inner.len;
          if (!want(&r, rend, 0x06, &mo, 0) || !IS(mo, OID_MGF1)) return 0;
          if (!want(&r, rend, 0x30, &mp, 0)) return 0;
          r = mp.p; rend = mp.p + mp.len;
          if (!want(&r, rend, 0x06, &ho, 0) || hash_of(&ho) != *hash) return 0;
          (void)hp; }
        *salt = 20;
        if (want(&q, qend, 0xA2, &s, 0)) {
            const u8 *r = s.p, *rend = s.p + s.len;
            Span si;
            if (!want(&r, rend, 0x02, &si, 0) || si.len < 1 || si.len > 2) return 0;
            *salt = si.len == 1 ? si.p[0] : (si.p[0] << 8) | si.p[1];
        }
        *kind = SIG_PSS;
        return 1;
    }
    return 0;
}

/* Does this key sign bytes with this hash so?  The one place a signature
 * is checked: certificates, the handshake, and an authority's word on
 * whether a certificate still stands (a list comes hashed as it arrived). */
static int check_digest(const Key *k, int kind, int hash, int salt, const u8 *h, const u8 *sig, int slen)
{
    int ok = 0;

    switch (kind) {
    case SIG_PKCS1:
        ok = k->type == KEY_RSA &&
             rsa_verify_pkcs1(k->n.p, k->n.len, k->e.p, k->e.len, sig, slen, hash, h);
        break;
    case SIG_PSS:
        ok = k->type == KEY_RSA &&
             rsa_verify_pss(k->n.p, k->n.len, k->e.p, k->e.len, sig, slen, hash, h, salt);
        break;
    case SIG_ECDSA:
        if (k->type == KEY_P256) ok = ecdsa_verify(CURVE_P256, k->pt.p, k->pt.len, sig, slen, h, hash_len(hash));
        if (k->type == KEY_P384) ok = ecdsa_verify(CURVE_P384, k->pt.p, k->pt.len, sig, slen, h, hash_len(hash));
        break;
    }
    return ok && !net_stop_asked();          /* Esc on the way (conn.c): the sums were given up, so not proved */
}

/* Does this key sign these bytes so?  (Shared with the handshake.) */
static int check_sig(const Key *k, int kind, int hash, int salt,
                     const u8 *data, int dlen, const u8 *sig, int slen)
{
    u8 h[64];

    if (kind == SIG_NONE) return 0;          /* a kind this machine does not take */
    hash_buf(hash, data, (u32)dlen, h);
    return check_digest(k, kind, hash, salt, h, sig, slen);
}

/* ---- a certificate ------------------------------------------------------------- */
typedef struct {
    Span tbs, issuer, subject, spki, sig, san, nc;
    Span serial, crldp, aia;             /* its number; where its authority's list and answers are */
    int  kind, hash, salt;               /* kind SIG_NONE: signed some way not taken here */
    int  sha1;                           /* ... and that way was SHA-1   */
    u32  from_d, from_t, until_d, until_t;  /* YYYYMMDD, hhmmss            */
    int  ca, path_len;                   /* path_len -1: no limit           */
    int  ku, ku_sign, ku_dsig, ku_crl;   /* keyUsage present / keyCertSign / digitalSignature / cRLSign */
    int  eku, eku_server, eku_ocsp;
    int  staple;                         /* it promises a stapled answer (RFC 7633, status_request) */
    int  strange;                        /* a critical extension we do not know */
    u8   fp[32];                         /* what its signature is known by, once checked (cert_sig) */
} Cert;

/* A certificate's signature that checked out once checks out always: the
 * same key, the same way of signing, the same signed bytes, the same
 * signature.  So the fingerprint (SHA-256) of those four is kept for the
 * last SIGS_KEPT that passed, in memory only, and going back to a site --
 * or to another one under the same authority -- does not do the slow sums
 * again.  Only that: every date, name, purpose and limit is looked at each
 * time, and the handshake's own signature, new each time, is always
 * summed. */
#define SIGS_KEPT 16
/* And the same for an authority's word on whether a certificate still
 * stands (revoke.c): a stapled answer, an asked one, a list, and the
 * certificate of whoever signed an answer for the authority.  Eight of
 * their own, so they never push a site's chain out of the sixteen. */
#define ANS_KEPT  8
static u8  s_sig_ok[SIGS_KEPT + ANS_KEPT][32];
static u32 s_sig_n, s_ans_n;

static void fp_part(Sha256 *h, const u8 *p, int n)
{
    u8 l[4] = { (u8)(n >> 24), (u8)(n >> 16), (u8)(n >> 8), (u8)n };
    sha256_update(h, l, 4);
    sha256_update(h, p, (u32)n);
}

/* The key, the way of signing, the signed bytes (or, for a list, the hash
 * of them that was made as it arrived: digest) and the signature: checked,
 * unless that very lot has passed before.  ans: among the answers' eight.
 * The fingerprint is left in fp. */
static int kept_sig(const Span *spki, const Key *k, int kind, int hash, int salt,
                    const u8 *data, int dlen, const u8 *digest, const Span *sig, int ans, u8 fp[32])
{
    Sha256 h;
    u8 how[3] = { (u8)kind, (u8)hash, (u8)salt };
    u8 (*ring)[32] = s_sig_ok + (ans ? SIGS_KEPT : 0);
    u32 i, size = ans ? ANS_KEPT : SIGS_KEPT, *n = ans ? &s_ans_n : &s_sig_n;
    sha256_init(&h);
    fp_part(&h, spki->p, spki->len);
    fp_part(&h, how, 3);
    if (digest) fp_part(&h, digest, hash_len(hash)); else fp_part(&h, data, dlen);
    fp_part(&h, sig->p, sig->len);
    sha256_final(&h, fp);
    for (i = 0; i < size; i++) if (same(&(Span){ fp, 32 }, ring[i], 32)) return 1;
    if (digest ? kind == SIG_NONE || !check_digest(k, kind, hash, salt, digest, sig->p, sig->len)
               : !check_sig(k, kind, hash, salt, data, dlen, sig->p, sig->len)) return 0;
    memcpy8(ring[(*n)++ % size], fp, 32);
    return 1;
}

static int cert_sig(const Span *spki, const Key *k, Cert *c)
{
    return kept_sig(spki, k, c->kind, c->hash, c->salt, c->tbs.p, c->tbs.len, 0, &c->sig, 0, c->fp);
}

/* A time as two numbers that sort the way time does: the date as
 * YYYYMMDD and the time of day as hhmmss.  UTCTime has two-digit years,
 * 50 and over meaning the 1900s. */
static int read_time(const Span *t, int tag, u32 *date, u32 *tod)
{
    u32 d = 0, h = 0;
    int i, n = tag == 0x17 ? 12 : 14, dn = n - 6;
    if (t->len != n + 1 || t->p[n] != 'Z') return 0;
    for (i = 0; i < n; i++) {
        if (t->p[i] < '0' || t->p[i] > '9') return 0;
        if (i < dn) d = d * 10 + (u32)(t->p[i] - '0');
        else        h = h * 10 + (u32)(t->p[i] - '0');
    }
    if (tag == 0x17) d += t->p[0] < '5' ? 20000000u : 19000000u;
    *date = d;
    *tod = h;
    return 1;
}

static int before(u32 ad, u32 at, u32 bd, u32 bt) { return ad < bd || (ad == bd && at < bt); }

static void read_extension(Cert *c, const Span *ext)
{
    const u8 *p = ext->p, *end = ext->p + ext->len, *q, *qend;
    Span oid, crit, val, inner, x;
    int critical = 0;

    if (!want(&p, end, 0x06, &oid, 0)) { c->strange = 1; return; }
    if (want(&p, end, 0x01, &crit, 0)) critical = crit.len == 1 && crit.p[0] != 0;
    if (!want(&p, end, 0x04, &val, 0)) { c->strange = 1; return; }
    q = val.p; qend = val.p + val.len;

    if (IS(oid, OID_BASIC)) {
        if (!want(&q, qend, 0x30, &inner, 0)) { c->strange = 1; return; }
        q = inner.p; qend = inner.p + inner.len;
        if (want(&q, qend, 0x01, &x, 0)) c->ca = x.len == 1 && x.p[0] != 0;
        if (want(&q, qend, 0x02, &x, 0)) c->path_len = x.len == 1 ? x.p[0] : 255;
    } else if (IS(oid, OID_KU)) {
        if (!want(&q, qend, 0x03, &x, 0) || x.len < 2) { c->strange = 1; return; }
        c->ku = 1;
        c->ku_sign = (x.p[1] & 0x04) != 0;       /* bit 5: keyCertSign      */
        c->ku_dsig = (x.p[1] & 0x80) != 0;       /* bit 0: digitalSignature */
        c->ku_crl  = (x.p[1] & 0x02) != 0;       /* bit 6: cRLSign          */
    } else if (IS(oid, OID_EKU)) {
        if (!want(&q, qend, 0x30, &inner, 0)) { c->strange = 1; return; }
        c->eku = 1;
        q = inner.p; qend = inner.p + inner.len;
        while (q < qend) {
            if (!want(&q, qend, 0x06, &x, 0)) { c->strange = 1; return; }
            if (IS(x, OID_SERVER) || IS(x, OID_ANY_EKU)) c->eku_server = 1;
            if (IS(x, OID_OCSPSIGN)) c->eku_ocsp = 1;
        }
    } else if (IS(oid, OID_CRLDP)) {
        c->crldp = val;                          /* read when its authority is asked (list_url) */
    } else if (IS(oid, OID_AIA)) {
        c->aia = val;                            /* the same (ocsp_url)     */
    } else if (IS(oid, OID_TLSFEAT)) {
        /* What the site's server must do: 5, send a stapled answer.  Any
         * other demand is one this machine does not know. */
        if (!want(&q, qend, 0x30, &inner, 0)) { c->strange = 1; return; }
        q = inner.p; qend = inner.p + inner.len;
        while (q < qend) {
            if (!want(&q, qend, 0x02, &x, 0)) { c->strange = 1; return; }
            if (x.len == 1 && x.p[0] == 5) c->staple = 1;
            else if (critical) c->strange = 1;
        }
    } else if (IS(oid, OID_SAN)) {
        if (!want(&q, qend, 0x30, &c->san, 0)) c->strange = 1;
    } else if (IS(oid, OID_NC)) {
        if (!want(&q, qend, 0x30, &c->nc, 0)) c->strange = 1;
    } else if (IS(oid, OID_POLICIES) || IS(oid, OID_POLMAP) ||
               IS(oid, OID_POLCONS) || IS(oid, OID_INHIBIT)) {
        /* Policies: understood well enough to be allowed, not enforced --
         * the web does not use them to keep anyone out. */
    } else if (critical) {
        c->strange = 1;
    }
}

static int read_cert(const u8 *der_, int len, Cert *c)
{
    const u8 *p = der_, *end = der_ + len, *t, *tend;
    Span cert, alg, alg2, v, val, validity, from, until, exts;
    int tag, tag2, kind2, hash2, salt2;

    for (tag = 0; tag < (int)sizeof *c; tag++) ((u8 *)c)[tag] = 0;
    c->path_len = -1;

    if (!want(&p, end, 0x30, &cert, 0) || p != end) return 0;
    p = cert.p; end = cert.p + cert.len;
    if (!want(&p, end, 0x30, &val, &c->tbs)) return 0;
    if (!want(&p, end, 0x30, &alg, 0)) return 0;
    if (!want(&p, end, 0x03, &c->sig, 0) || c->sig.len < 2 || c->sig.p[0] != 0) return 0;
    c->sig.p++; c->sig.len--;
    /* A signature of a kind not taken here (SHA-1, say) still leaves the
     * certificate readable: a site may send a root it need not have sent,
     * and that root's own signature is never checked.  Any path that does
     * need it fails in check_sig, and says why. */
    if (!read_sig_alg(&alg, &c->kind, &c->hash, &c->salt)) {
        const u8 *r = alg.p;
        Span oid;
        if (!want(&r, alg.p + alg.len, 0x06, &oid, 0)) return 0;
        c->kind = SIG_NONE;
        c->sha1 = IS(oid, OID_RSA_SHA1) || IS(oid, OID_ECDSA_SHA1);
    }

    t = val.p; tend = val.p + val.len;
    if (want(&t, tend, 0xA0, &v, 0)) {                 /* version: must be 3 */
        const u8 *r = v.p;
        Span ver;
        if (!want(&r, v.p + v.len, 0x02, &ver, 0) || ver.len != 1 || ver.p[0] != 2) return 0;
    }
    if (!want(&t, tend, 0x02, &c->serial, 0)) return 0;   /* serial          */
    if (!want(&t, tend, 0x30, &alg2, 0)) return 0;     /* the same algorithm */
    if (c->kind == SIG_NONE ? !same_span(&alg2, &alg)
                            : !read_sig_alg(&alg2, &kind2, &hash2, &salt2) ||
                              kind2 != c->kind || hash2 != c->hash || salt2 != c->salt) return 0;
    if (!want(&t, tend, 0x30, &v, &c->issuer)) return 0;
    if (!want(&t, tend, 0x30, &validity, 0)) return 0;
    {
        const u8 *r = validity.p, *rend = validity.p + validity.len;
        if (!der(&r, rend, &tag, &from, 0) || (tag != 0x17 && tag != 0x18)) return 0;
        if (!read_time(&from, tag, &c->from_d, &c->from_t)) return 0;
        if (!der(&r, rend, &tag2, &until, 0) || (tag2 != 0x17 && tag2 != 0x18)) return 0;
        if (!read_time(&until, tag2, &c->until_d, &c->until_t)) return 0;
    }
    if (!want(&t, tend, 0x30, &v, &c->subject)) return 0;
    if (!want(&t, tend, 0x30, &v, &c->spki)) return 0;
    while (t < tend) {
        int et;
        Span ev;
        if (!der(&t, tend, &et, &ev, 0)) return 0;
        if (et == 0xA3) {
            const u8 *r = ev.p, *rend = ev.p + ev.len;
            if (!want(&r, rend, 0x30, &exts, 0)) return 0;
            r = exts.p; rend = exts.p + exts.len;
            while (r < rend) {
                Span one;
                if (!want(&r, rend, 0x30, &one, 0)) return 0;
                read_extension(c, &one);
            }
        }
    }
    return 1;
}

/* ---- names ---------------------------------------------------------------- */
static int lower(int ch) { return ch >= 'A' && ch <= 'Z' ? ch + 32 : ch; }

static int eq_host(const u8 *a, int alen, const char *b, int blen)
{
    int i;
    if (alen != blen) return 0;
    for (i = 0; i < alen; i++) if (lower(a[i]) != lower((u8)b[i])) return 0;
    return 1;
}

/* A certificate name against the host asked for.  "*.example.com" stands
 * for exactly one label in front of example.com, and never for a whole
 * domain on its own ("*.com"). */
static int name_ok(const u8 *pat, int plen, const char *host)
{
    int hlen = strlen8(host), dots = 0, i, first;

    if (plen >= 2 && pat[0] == '*' && pat[1] == '.') {
        for (i = 2; i < plen; i++) if (pat[i] == '.') dots++;
        if (dots < 1) return 0;
        for (first = 0; first < hlen && host[first] != '.'; first++) { }
        if (first == 0 || first >= hlen) return 0;
        return eq_host(pat + 1, plen - 1, host + first, hlen - first);
    }
    return eq_host(pat, plen, host, hlen);
}

/* Is host inside the subtree an authority was limited to?  "example.com"
 * covers example.com and everything under it; ".example.com" only what is
 * under it. */
static int within(const u8 *base, int blen, const char *host)
{
    int hlen = strlen8(host);
    if (blen == 0) return 1;
    if (hlen == blen) return base[0] != '.' && eq_host(base, blen, host, hlen);
    if (hlen < blen) return 0;
    if (base[0] == '.') return eq_host(base, blen, host + hlen - blen, blen);
    return host[hlen - blen - 1] == '.' && eq_host(base, blen, host + hlen - blen, blen);
}

/* Name constraints on an authority, applied to the names the site's own
 * certificate carries.  Only names of the dNSName kind are looked at. */
static int nc_allows(const Cert *ca, const Cert *leaf)
{
    const u8 *p = ca->nc.p, *end = ca->nc.p + ca->nc.len;
    int pass;

    if (!ca->nc.len) return 1;
    for (pass = 0; pass < 2; pass++) {
        const u8 *q = p;
        while (q < end) {
            int tag;
            Span set, tmp;
            if (!der(&q, end, &tag, &set, 0)) return 0;
            if ((pass == 0 && tag != 0xA0) || (pass == 1 && tag != 0xA1)) continue;
            {
                const u8 *s = leaf->san.p, *send = leaf->san.p + leaf->san.len;
                while (s < send) {
                    int nt, any_dns = 0, hit = 0;
                    Span nm;
                    char host[256];
                    const u8 *r;
                    if (!der(&s, send, &nt, &nm, 0)) return 0;
                    if (nt != 0x82 || nm.len >= (int)sizeof host) continue;
                    { int i; for (i = 0; i < nm.len; i++) host[i] = (char)nm.p[i]; host[nm.len] = 0; }
                    if (host[0] == '*') { int i; for (i = 0; host[i + 1]; i++) host[i] = host[i + 1]; host[i] = 0; if (host[0] == '.') { for (i = 0; host[i + 1]; i++) host[i] = host[i + 1]; host[i] = 0; } }
                    r = set.p;
                    while (r < set.p + set.len) {
                        Span sub, base;
                        int bt;
                        const u8 *b;
                        if (!want(&r, set.p + set.len, 0x30, &sub, 0)) return 0;
                        b = sub.p;
                        if (!der(&b, sub.p + sub.len, &bt, &base, &tmp)) return 0;
                        if (bt != 0x82) continue;
                        any_dns = 1;
                        if (within(base.p, base.len, host)) hit = 1;
                    }
                    if (pass == 0 && any_dns && !hit) return 0;   /* outside what is permitted */
                    if (pass == 1 && hit) return 0;               /* inside what is excluded  */
                }
            }
        }
    }
    return 1;
}

/* The organisation, or failing that the common name, out of a Name. */
static void org_of(const Span *name, char *out, int cap)
{
    const u8 *p = name->p, *end = name->p + name->len;
    Span set, seq, oid, val, whole;
    char cn[64];
    int tag, i;

    out[0] = 0; cn[0] = 0;
    if (!want(&p, end, 0x30, &seq, &whole)) return;
    p = seq.p; end = seq.p + seq.len;
    while (p < end) {
        const u8 *s, *a;
        if (!want(&p, end, 0x31, &set, 0)) return;
        s = set.p;
        while (s < set.p + set.len) {
            Span atv;
            if (!want(&s, set.p + set.len, 0x30, &atv, 0)) return;
            a = atv.p;
            if (!want(&a, atv.p + atv.len, 0x06, &oid, 0)) continue;
            if (!der(&a, atv.p + atv.len, &tag, &val, 0)) continue;
            if (IS(oid, OID_ORG) || IS(oid, OID_CN)) {
                char *dst = IS(oid, OID_ORG) ? out : cn;
                int lim = IS(oid, OID_ORG) ? cap : (int)sizeof cn;
                for (i = 0; i < val.len && i < lim - 1; i++)
                    dst[i] = val.p[i] >= 32 && val.p[i] < 127 ? (char)val.p[i] : '?';
                dst[i] = 0;
            }
        }
    }
    if (!out[0]) for (i = 0; cn[i] && i < cap - 1; i++) out[i] = cn[i], out[i + 1] = 0;
}

/* ---- the roots ---------------------------------------------------------------
 * ROOTS.DAT: "FLOPROO2", a count, then for each root its subject Name and
 * its SubjectPublicKeyInfo, as DER, each after a 16-bit length; then the
 * limits Mozilla put on it: a date YYYYMMDD and a time of day hhmmss as
 * two 32-bit numbers (date 0: none), and a name's ending (".tr") after
 * its length in a byte (0: none).  The older "FLOPROOT" has no limits. */
static u8  *s_roots;
static int  s_roots_len, s_nroots, s_roots2;
typedef struct { u32 date, tod; Span name; } Limit;

/* A root limited by date is trusted for a certificate made (notBefore) by
 * that date and time.  1: only the site's own certificate is held to it;
 * 0: every certificate in the chain. */
#define ROOT_LIMIT_SITE_ONLY 1

static int roots_load(void)
{
    FsFile f;
    u32 n = 0;
    if (s_roots) return 1;
    if (!fs_mount() || !fs_find("ROOTS.DAT", &f)) return 0;
    s_roots = load_whole(&f, 400000, &n);               /* packed on the floppy */
    if (s_roots && n >= 10) s_roots2 = same(&(Span){ s_roots, 8 }, (const u8 *)"FLOPROO2", 8);
    if (!s_roots || n < 10 || !(s_roots2 || same(&(Span){ s_roots, 8 }, (const u8 *)"FLOPROOT", 8))) { s_roots = 0; return 0; }
    s_roots_len = (int)n;
    s_nroots = (s_roots[8] << 8) | s_roots[9];
    return 1;
}

int x509_roots(void) { return roots_load() ? s_nroots : 0; }

static u32 be32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }

/* The k'th root after *at: subject, key and limits. */
static int root_next(int *at, Span *subject, Span *spki, Limit *lim)
{
    int a = *at, l;
    if (a < 10) a = 10;
    if (a + 2 > s_roots_len) return 0;
    l = (s_roots[a] << 8) | s_roots[a + 1]; a += 2;
    if (a + l + 2 > s_roots_len) return 0;
    subject->p = s_roots + a; subject->len = l; a += l;
    l = (s_roots[a] << 8) | s_roots[a + 1]; a += 2;
    if (a + l > s_roots_len) return 0;
    spki->p = s_roots + a; spki->len = l; a += l;
    lim->date = lim->tod = 0; lim->name.len = 0;
    if (s_roots2) {
        if (a + 9 > s_roots_len) return 0;
        lim->date = be32(s_roots + a); lim->tod = be32(s_roots + a + 4);
        l = s_roots[a + 8]; a += 9;
        if (a + l > s_roots_len) return 0;
        lim->name.p = s_roots + a; lim->name.len = l; a += l;
    }
    *at = a;
    return 1;
}

/* Every name the site's certificate carries ends the way the root's
 * limit says (".tr"). */
static int names_end(const Span *ending, const Cert *leaf)
{
    const u8 *s = leaf->san.p, *send = leaf->san.p + leaf->san.len;
    while (s < send) {
        int nt, i;
        Span nm;
        if (!der(&s, send, &nt, &nm, 0)) return 0;
        if (nt != 0x82) continue;
        if (nm.len <= ending->len) return 0;
        for (i = 0; i < ending->len; i++)
            if (lower(nm.p[nm.len - ending->len + i]) != ending->p[i]) return 0;
    }
    return 1;
}

/* ---- withdrawn ------------------------------------------------------------------
 * WITHDRAW.DAT (data/withdrawn.dat; the floppy's own files have names of
 * eight letters and three), made with ROOTS.DAT from Mozilla's own list of
 * withdrawn authority certificates: "FLOPGONE"; a 16-bit count and that many
 * fingerprints in rising order, each the first 8 bytes of SHA-256 over a
 * certificate's issuer Name and its serial number's bytes; then a count
 * and as many again, each over a subject Name and the SHA-256 of its
 * SubjectPublicKeyInfo.  A floppy without the file withdraws nothing. */
#define GONE_MAX 65536                   /* room for 8,000 fingerprints; 946 at the time of writing */
static u8  *s_gone;
static int  s_gone_len, s_gone_tried, s_final;

int x509_final(void) { return s_final; }

static __attribute__((optimize("Os"), noinline)) int gone_has(int at, const u8 fp[8])
{
    int n, lo = 0, hi, i, d;
    if (at + 2 > s_gone_len) return 0;
    n = hi = (s_gone[at] << 8) | s_gone[at + 1];
    if (at + 2 + n * 8 > s_gone_len) return 0;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        const u8 *e = s_gone + at + 2 + mid * 8;
        for (i = 0, d = 0; i < 8 && !d; i++) d = (int)fp[i] - (int)e[i];
        if (!d) return 1;
        if (d < 0) hi = mid; else lo = mid + 1;
    }
    return 0;
}

/* Is it there: by who made it and its number (serial), or, with none, by
 * its own name and key? */
static __attribute__((optimize("Os"), noinline)) int withdrawn(const Span *issuer, const Span *serial, const Span *subject, const Span *spki)
{
    Sha256 h;
    u8 fp[32], k[32];
    int b;
    if (!s_gone_tried) {
        FsFile f;
        u32 n = 0;
        s_gone_tried = 1;
        if (fs_mount() && fs_find("WITHDRAW.DAT", &f) && (s_gone = load_whole(&f, GONE_MAX, &n)) != 0) {
            s_gone_len = (int)n;
            if (n < 12 || !same(&(Span){ s_gone, 8 }, (const u8 *)"FLOPGONE", 8)) s_gone_len = 0;
        }
    }
    if (s_gone_len < 12) return 0;
    b = 10 + 8 * ((s_gone[8] << 8) | s_gone[9]);
    if (serial) {
        sha256_init(&h);
        sha256_update(&h, issuer->p, (u32)issuer->len);
        sha256_update(&h, serial->p, (u32)serial->len);
        sha256_final(&h, fp);
        if (gone_has(8, fp)) return 1;
    }
    hash_buf(HASH_SHA256, spki->p, (u32)spki->len, k);
    sha256_init(&h);
    sha256_update(&h, subject->p, (u32)subject->len);
    sha256_update(&h, k, 32);
    sha256_final(&h, fp);
    return gone_has(b, fp);
}

/* ---- the chain ------------------------------------------------------------------ */
#define CHAIN_MAX 8

static Cert s_c[CHAIN_MAX];
static Key  s_leaf_key;
static char s_who[64];
static char s_site[48], s_from[12], s_until[12], s_keyname[16];
static u8   s_standing;                  /* STANDS_...: how it is known the certificate still stands */
/* The chain as proved: which of s_c, the site's own first; and the root
 * that ended it (its name and key stay where ROOTS.DAT is). */
static int  s_path[CHAIN_MAX], s_npath;
static Span s_root_subj, s_root_spki;

const char *x509_who(void) { return s_who; }
int x509_standing(int set) { if (set >= 0) s_standing = (u8)set; return s_standing; }
static void date_of(u32 d, char *out);

/* The proved site's own certificate, for showing: whose it is, its dates,
 * its key.  Empty until a chain has checked out. */
void x509_detail(char site[48], char from[12], char until[12], char key[16])
{
    int i;
    for (i = 0; i < 48; i++) site[i] = s_site[i];
    for (i = 0; i < 12; i++) { from[i] = s_from[i]; until[i] = s_until[i]; }
    for (i = 0; i < 16; i++) key[i] = s_keyname[i];
}

/* All of that, kept with a site's tickets (tls.c) and put back when a
 * connection goes on from one: the same proof, shown the same. */
void x509_shown(u8 *keep, int put)
{
    static char *const p[6] = { s_who, s_site, s_from, s_until, s_keyname, (char *)&s_standing };
    static const u8 n[6] = { 64, 48, 12, 12, 16, 1 };
    int i, j;
    for (i = 0; i < 6; i++)
        for (j = 0; j < n[i]; j++, keep++)
            if (put) p[i][j] = (char)*keep; else *keep = (u8)p[i][j];
}

/* ---- for asking whether a certificate still stands (revoke.c) ------------------
 * Everything below is used once a chain has been proved and before the
 * next handshake brings other certificates: s_c still reads the proved
 * ones where the handshake left them.  What is handed out is copied. */
#pragma GCC push_options
#pragma GCC optimize("Os")               /* once a certificate, the network the wait: small */
int der_next(const u8 **p, const u8 *end, int *tag, DerSpan *val, DerSpan *whole) { return der(p, end, tag, val, whole); }
int der_want(const u8 **p, const u8 *end, int tag, DerSpan *val, DerSpan *whole) { return want(p, end, tag, val, whole); }
int der_time(const DerSpan *t, int tag, u32 *date, u32 *tod) { return (tag == 0x17 || tag == 0x18) && read_time(t, tag, date, tod); }

/* The first plain-http address among names (GeneralNames' inside). */
static int http_of(const Span *names, char *out)
{
    const u8 *p = names->p, *end = names->p + names->len;
    Span nm;
    int tag, i;
    while (p < end) {
        if (!der(&p, end, &tag, &nm, 0)) return 0;
        if (tag != 0x86 || nm.len < 8 || nm.len >= LINK_URL) continue;
        for (i = 0; i < nm.len; i++) {
            if (nm.p[i] <= 32 || nm.p[i] >= 127 || (i < 7 && lower(nm.p[i]) != "http://"[i])) break;
            out[i] = (char)nm.p[i];
        }
        if (i == nm.len) { out[i] = 0; return 1; }
    }
    return 0;
}

/* Where the list of withdrawn certificates is that covers this one: the
 * first place named that is the authority's own list for every reason
 * (RFC 5280 4.2.1.13).  1 if the certificate names any place at all. */
static int list_url(const Cert *c, char *out)
{
    const u8 *p = c->crldp.p, *end = c->crldp.p + c->crldp.len, *q, *qend;
    Span seq, dp, name, full;
    out[0] = 0;
    if (!c->crldp.len || !want(&p, end, 0x30, &seq, 0)) return c->crldp.len != 0;
    p = seq.p; end = seq.p + seq.len;
    while (p < end && !out[0]) {
        if (!want(&p, end, 0x30, &dp, 0)) break;
        q = dp.p; qend = dp.p + dp.len;
        if (!want(&q, qend, 0xA0, &name, 0) || q < qend) continue;   /* no name; or only some reasons, or another's list */
        q = name.p; qend = name.p + name.len;
        if (want(&q, qend, 0xA0, &full, 0) && !http_of(&full, out)) out[0] = 0;
    }
    return 1;
}

/* Where its authority answers about it (OCSP, RFC 5280 4.2.2.1). */
static int ocsp_url(const Cert *c, char *out)
{
    const u8 *p = c->aia.p, *end = c->aia.p + c->aia.len, *q;
    Span seq, ad, oid, rest;
    int named = 0;
    out[0] = 0;
    if (!c->aia.len || !want(&p, end, 0x30, &seq, 0)) return 0;
    p = seq.p; end = seq.p + seq.len;
    while (p < end && !out[0]) {
        if (!want(&p, end, 0x30, &ad, 0)) break;
        q = ad.p;
        if (!want(&q, ad.p + ad.len, 0x06, &oid, 0) || !IS(oid, OID_AD_OCSP)) continue;
        named = 1;
        rest.p = q; rest.len = (int)(ad.p + ad.len - q);
        if (!http_of(&rest, out)) out[0] = 0;
    }
    return named;
}

/* A key's own bytes out of its SubjectPublicKeyInfo: what an answer's
 * label and a responder's name are the hash of (RFC 6960 4.1.1). */
static int key_bits(const Span *spki, Span *bits)
{
    const u8 *p = spki->p, *end = spki->p + spki->len;
    Span in, alg;
    if (!want(&p, end, 0x30, &in, 0)) return 0;
    p = in.p; end = in.p + in.len;
    if (!want(&p, end, 0x30, &alg, 0) || !want(&p, end, 0x03, bits, 0) || bits->len < 1) return 0;
    bits->p++; bits->len--;
    return 1;
}

static void sha1_of(const u8 *p, int n, u8 out[20])
{
    Sha1 h;
    sha1_init(&h);
    sha1_update(&h, p, (u32)n);
    sha1_final(&h, out);
}

int x509_path(void) { return s_npath; }

int x509_link_fp(int i, u8 fp[32])
{
    if (i < 0 || i >= s_npath) return 0;
    memcpy8(fp, s_c[s_path[i]].fp, 32);
    return 1;
}

/* The certificate being asked about, and its authority's key: the one
 * copy, good until the next is made ready.  An RSA key of 4096 bits, the
 * biggest any trusted authority has, is 550 bytes as it is written. */
#define LINK_KEY 600
static X509Link s_link;
static u8   s_auth_spki[LINK_KEY];
static Span s_auth;                      /* that copy; len 0: none ready    */
static int  s_auth_lists;                /* it may sign lists of withdrawn certificates */

const X509Link *x509_link(int i)
{
    const Cert *c, *a;
    const Span *subj, *spki;
    Span bits;
    X509Link *l = &s_link;

    s_auth.len = 0;
    if (i < 0 || i >= s_npath) return 0;
    c = &s_c[s_path[i]];
    a = i + 1 < s_npath ? &s_c[s_path[i + 1]] : 0;
    subj = a ? &a->subject : &s_root_subj;
    spki = a ? &a->spki : &s_root_spki;
    if (spki->len > LINK_KEY || !key_bits(spki, &bits)) return 0;
    memset8(l, 0, sizeof *l);
    if (c->serial.len <= LINK_SERIAL) { memcpy8(l->serial, c->serial.p, (usize)c->serial.len); l->nserial = c->serial.len; }
    hash_buf(HASH_SHA256, subj->p, (u32)subj->len, l->name256);
    sha1_of(subj->p, subj->len, l->name1);
    hash_buf(HASH_SHA256, bits.p, (u32)bits.len, l->key256);
    sha1_of(bits.p, bits.len, l->key1);
    l->named = (u8)(list_url(c, l->list) | ocsp_url(c, l->ocsp));
    l->ca = (u8)c->ca;
    org_of(&c->subject, l->who, (int)sizeof l->who);
    memcpy8(s_auth_spki, spki->p, (usize)spki->len);
    s_auth.p = s_auth_spki; s_auth.len = spki->len;
    /* RFC 5280 6.3.3 (f), RFC 10007: an authority whose certificate says
     * what its key is for must have list signing among it; a root has no
     * certificate here to say. */
    s_auth_lists = !a || !a->ku || a->ku_crl;
    return l;
}

int x509_sig_hash(const DerSpan *alg)
{
    int kind, hash, salt;
    return read_sig_alg(alg, &kind, &hash, &salt) ? hash : 0;
}

/* Signed by key (as its SubjectPublicKeyInfo)?  Remembered among the
 * answers' own when it was. */
static int signed_by(const Span *spki, const DerSpan *alg, const u8 *data, int dlen, const u8 *digest, const DerSpan *sig)
{
    Key k;
    int kind, hash, salt;
    u8 fp[32];
    Span s = *sig;
    if (!spki->len || !read_key(spki, &k) || !read_sig_alg(alg, &kind, &hash, &salt)) return 0;   /* SHA-1 is not read */
    if (s.len < 2 || s.p[0] != 0) return 0;      /* a BIT STRING of whole bytes */
    s.p++; s.len--;
    return kept_sig(spki, &k, kind, hash, salt, data, dlen, digest, &s, 1, fp);
}

int x509_signed(const DerSpan *alg, const u8 *data, int dlen, const u8 *digest, const DerSpan *sig, int list)
{
    if (list && !s_auth_lists) return 0;
    return signed_by(&s_auth, alg, data, dlen, digest, sig);
}

int x509_answer_signed(const DerSpan *alg, const DerSpan *tbs, const DerSpan *sig, int idtag, const DerSpan *id,
                       const DerSpan *certs, u32 valid[4])
{
    static Cert r;                       /* whoever signed for the authority */
    const u8 *p, *end;
    Span bits, one, whole;
    u8 h[32];
    int tries = 0;

    valid[0] = valid[1] = valid[2] = valid[3] = 0;
    if (!s_auth.len || !key_bits(&s_auth, &bits)) return -1;
    /* The authority itself: named by its name, or by its key's SHA-1
     * (which is what RFC 6960 4.2.1 defines that name to be). */
    if (idtag == 0xA1) hash_buf(HASH_SHA256, id->p, (u32)id->len, h); else sha1_of(bits.p, bits.len, h);
    if (idtag == 0xA1 ? same(&(Span){ h, 32 }, s_link.name256, 32) : same(id, h, 20))
        return signed_by(&s_auth, alg, tbs->p, tbs->len, 0, sig);
    /* Or one it made a certificate for, to sign its answers: made by the
     * authority's own key, for that purpose, and named by the answer. */
    p = certs->p; end = certs->p + certs->len;
    while (p < end && tries++ < 4) {
        Key k;
        if (!want(&p, end, 0x30, &one, &whole)) break;
        if (!read_cert(whole.p, whole.len, &r) || !key_bits(&r.spki, &bits)) continue;
        if (idtag == 0xA1) { if (!same_span(&r.subject, id)) continue; }
        else { sha1_of(bits.p, bits.len, h); if (!same(id, h, 20)) continue; }
        hash_buf(HASH_SHA256, r.issuer.p, (u32)r.issuer.len, h);
        if (!same(&(Span){ h, 32 }, s_link.name256, 32) || !r.eku_ocsp || r.strange || (r.ku && !r.ku_dsig)) continue;
        if (!read_key(&s_auth, &k) || !kept_sig(&s_auth, &k, r.kind, r.hash, r.salt, r.tbs.p, r.tbs.len, 0, &r.sig, 1, r.fp)) continue;
        valid[0] = r.from_d; valid[1] = r.from_t; valid[2] = r.until_d; valid[3] = r.until_t;
        return signed_by(&r.spki, alg, tbs->p, tbs->len, 0, sig);
    }
    return -1;                           /* nobody the authority lets sign for it */
}

/* Does the site's certificate, or an authority's above it, promise a
 * stapled answer (RFC 7633 4.2.2: an authority's promise binds what it
 * signs)? */
int x509_must_staple(void)
{
    int i, m = 0;
    for (i = 0; i < s_npath; i++) m |= s_c[s_path[i]].staple;
    return m;
}
#pragma GCC pop_options

static void keep_detail(const Cert *c, const Key *k)
{
    org_of(&c->subject, s_site, (int)sizeof s_site);
    date_of(c->from_d, s_from);
    date_of(c->until_d, s_until);
    if (k->type == KEY_RSA) {            /* an EC key leaves n as an earlier certificate had it */
        int len = k->n.len;
        const u8 *p = k->n.p;
        while (len > 0 && !*p) { p++; len--; }
        fmt_str(s_keyname, sizeof s_keyname, "RSA %u", (u32)len * 8u);
    } else fmt_str(s_keyname, sizeof s_keyname, "%s", k->type == KEY_P384 ? "ECDSA P-384" : "ECDSA P-256");
}

static void date_of(u32 d, char *out)
{
    fmt_str(out, 12, "%u-%02u-%02u", d / 10000, (d / 100) % 100, d % 100);
}

/* certs: DER certificates, the site's own first.  Returns 1 if the chain
 * is good for host; otherwise 0, with the reason in why. */
int x509_check(const u8 *const *certs, const int *lens, int n, const char *host,
               char *why, int whycap)
{
    u32 nd, nt, lim_date = 0;
    int i, cur = 0, depth, hosted = 0, used[CHAIN_MAX], gone = 0;
    char lim_name[40];

    s_who[0] = 0;
    s_site[0] = s_from[0] = s_until[0] = s_keyname[0] = 0;
    s_leaf_key.type = KEY_NONE;
    s_standing = STANDS_UNCHECKED;
    s_npath = s_final = 0;
    s_auth.len = 0;
    lim_name[0] = 0;
    if (n < 1) { fmt_str(why, (usize)whycap, "it sent no certificate"); return 0; }
    if (n > CHAIN_MAX) n = CHAIN_MAX;
    for (i = 0; i < n; i++) {
        used[i] = 0;
        if (!read_cert(certs[i], lens[i], &s_c[i])) {
            fmt_str(why, (usize)whycap, i ? "one of its authorities' certificates could not be read"
                                          : "its certificate could not be read");
            return 0;
        }
    }
    if (!roots_load()) { fmt_str(why, (usize)whycap, "ROOTS.DAT is missing from this floppy"); return 0; }

    if (!rtc_utc(&nd, &nt) || nd < 20240000u) {
        fmt_str(why, (usize)whycap, "this laptop's clock says %u, so no certificate can be dated; once the network is up it sets itself",
                nd / 10000u);
        return 0;
    }

    /* The site's own certificate: its name, its dates, its purpose. */
    {
        Cert *c = &s_c[0];
        const u8 *p = c->san.p, *end = c->san.p + c->san.len;
        while (p < end) {
            int tag;
            Span nm;
            if (!der(&p, end, &tag, &nm, 0)) break;
            if (tag == 0x82 && name_ok(nm.p, nm.len, host)) hosted = 1;
        }
        if (!hosted) { fmt_str(why, (usize)whycap, "its certificate is for a different site"); return 0; }
        if (before(nd, nt, c->from_d, c->from_t)) { char d[12]; date_of(c->from_d, d); fmt_str(why, (usize)whycap, "its certificate is not valid until %s", d); return 0; }
        if (before(c->until_d, c->until_t, nd, nt)) { char d[12]; date_of(c->until_d, d); fmt_str(why, (usize)whycap, "its certificate ran out on %s", d); return 0; }
        if (c->eku && !c->eku_server) { fmt_str(why, (usize)whycap, "its certificate is not for websites"); return 0; }
        /* Every way this machine lets a site prove itself is a signature. */
        if (c->ku && !c->ku_dsig) { fmt_str(why, (usize)whycap, "its certificate is not allowed to sign, which proving who it is needs"); return 0; }
        if (c->strange) { fmt_str(why, (usize)whycap, "its certificate makes a demand this machine does not understand"); return 0; }
        if (!read_key(&c->spki, &s_leaf_key)) { fmt_str(why, (usize)whycap, "its key is of a kind this machine cannot check"); return 0; }
        if (withdrawn(&c->issuer, &c->serial, &c->subject, &c->spki)) {
            s_final = 1;
            fmt_str(why, (usize)whycap, "its certificate was withdrawn");
            return 0;
        }
    }

    /* Up the chain until an authority this machine trusts signed it.  A
     * root whose limits the site's certificate is outside of, and an
     * authority's certificate that was withdrawn, are each passed over:
     * another way up may be sound. */
    for (depth = 0; depth < CHAIN_MAX; depth++) {
        Cert *c = &s_c[cur];
        Span subj, spki;
        Limit lim;
        Key k;
        int at = 0, found = -1, mis = 0, weak = c->kind == SIG_NONE ? 1 + c->sha1 : 0;

        s_path[depth] = cur;
        while (root_next(&at, &subj, &spki, &lim)) {
            if (!same_span(&subj, &c->issuer)) continue;
            if (read_key(&spki, &k) &&
                cert_sig(&spki, &k, c)) {
                if (lim.date) {
                    for (i = ROOT_LIMIT_SITE_ONLY ? 0 : depth; i >= 0; i--)
                        if (before(lim.date, lim.tod, s_c[s_path[i]].from_d, s_c[s_path[i]].from_t)) break;
                    if (i >= 0) { lim_date = lim.date; continue; }
                }
                if (lim.name.len && !names_end(&lim.name, &s_c[0])) {
                    for (i = 0; i < lim.name.len && i < (int)sizeof lim_name - 1; i++) lim_name[i] = (char)lim.name.p[i];
                    lim_name[i] = 0;
                    continue;
                }
                if (withdrawn(0, 0, &subj, &spki)) { gone = 1; continue; }
                org_of(&s_c[0].issuer, s_who, (int)sizeof s_who);
                keep_detail(&s_c[0], &s_leaf_key);
                s_root_subj = subj; s_root_spki = spki;
                s_npath = depth + 1;
                return 1;
            }
            mis = 1;
        }
        for (i = 1; i < n && found < 0; i++) {
            Cert *a = &s_c[i];
            if (i == cur || used[i] || !same_span(&a->subject, &c->issuer)) continue;
            if (a->kind == SIG_NONE) { if (!weak) weak = 1 + a->sha1; continue; }  /* a dead end */
            if (!a->ca || (a->ku && !a->ku_sign) || a->strange) continue;
            if (a->eku && !a->eku_server) continue;        /* an authority for something else */
            if (a->path_len >= 0 && a->path_len < depth) continue;
            if (before(nd, nt, a->from_d, a->from_t) || before(a->until_d, a->until_t, nd, nt)) continue;
            if (!read_key(&a->spki, &k)) continue;
            if (!cert_sig(&a->spki, &k, c)) { mis = 1; continue; }
            if (withdrawn(&a->issuer, &a->serial, &a->subject, &a->spki)) { gone = 1; continue; }
            if (!nc_allows(a, &s_c[0])) { fmt_str(why, (usize)whycap, "an authority in its chain was not allowed to vouch for this name"); return 0; }
            found = i;
        }
        if (found < 0) {
            if (gone) { s_final = 1; fmt_str(why, (usize)whycap, "an authority in its chain was withdrawn"); }
            else if (lim_date) { char d[12]; date_of(lim_date, d); fmt_str(why, (usize)whycap, "its authority is not trusted for certificates made after %s", d); }
            else if (lim_name[0]) fmt_str(why, (usize)whycap, "its authority is trusted only for names ending in %s", lim_name);
            else if (weak) fmt_str(why, (usize)whycap, weak == 2 ? "its chain uses SHA-1, which can be forged"
                                                            : "its chain uses a kind of signature this machine cannot check");
            else fmt_str(why, (usize)whycap, mis ? "a signature in its certificate chain does not check out"
                                                 : "nobody this machine trusts vouches for it");
            return 0;
        }
        used[found] = 1;
        cur = found;
    }
    fmt_str(why, (usize)whycap, "its certificate chain goes on too long");
    return 0;
}

/* TLS 1.2's signature over its key exchange: RSA PKCS#1 as well (TLS 1.3
 * has only PSS), and an ECDSA hash not tied to the curve.  SHA-1 is not
 * taken. */
int x509_check_handshake12(int scheme, const u8 *content, int clen, const u8 *sig, int slen)
{
    const Key *k = &s_leaf_key;
    int ec = k->type == KEY_P256 || k->type == KEY_P384;
    switch (scheme) {
    case 0x0401: return k->type == KEY_RSA && check_sig(k, SIG_PKCS1, HASH_SHA256, 0, content, clen, sig, slen);
    case 0x0501: return k->type == KEY_RSA && check_sig(k, SIG_PKCS1, HASH_SHA384, 0, content, clen, sig, slen);
    case 0x0601: return k->type == KEY_RSA && check_sig(k, SIG_PKCS1, HASH_SHA512, 0, content, clen, sig, slen);
    case 0x0403: return ec && check_sig(k, SIG_ECDSA, HASH_SHA256, 0, content, clen, sig, slen);
    case 0x0503: return ec && check_sig(k, SIG_ECDSA, HASH_SHA384, 0, content, clen, sig, slen);
    }
    return x509_check_handshake(scheme, content, clen, sig, slen);
}

/* The handshake's own signature, made with the site's key: TLS 1.3 says
 * which scheme by number. */
int x509_check_handshake(int scheme, const u8 *content, int clen, const u8 *sig, int slen)
{
    const Key *k = &s_leaf_key;
    switch (scheme) {
    case 0x0403: return k->type == KEY_P256 && check_sig(k, SIG_ECDSA, HASH_SHA256, 0, content, clen, sig, slen);
    case 0x0503: return k->type == KEY_P384 && check_sig(k, SIG_ECDSA, HASH_SHA384, 0, content, clen, sig, slen);
    case 0x0804: return check_sig(k, SIG_PSS, HASH_SHA256, 32, content, clen, sig, slen);
    case 0x0805: return check_sig(k, SIG_PSS, HASH_SHA384, 48, content, clen, sig, slen);
    case 0x0806: return check_sig(k, SIG_PSS, HASH_SHA512, 64, content, clen, sig, slen);
    }
    return 0;
}
