/* ===========================================================================
 * crypt.c -- "protected" PDFs: the standard security handler (ISO 32000-1,
 * 7.6.3; ISO 32000-2, 7.6.4 for AES-256), opened with the empty user
 * password most such files have, or one the user gives.
 *
 * Its pieces, written here from their specifications: MD5 (RFC 1321), RC4,
 * SHA-256/384/512 (FIPS 180-4) and AES (FIPS 197) both ways -- the kernel
 * offers only AES-128 undone, and AES-256 files need AES-128 done (to make
 * their key) and AES-256 undone.
 * ===========================================================================
 */
#include "pdfint.h"
#include "gen/pdftab.h"

/* ---- MD5 -------------------------------------------------------------------- */
static u32 rol(u32 x, int n) { return x << n | x >> (32 - n); }

typedef struct { u32 h[4]; u8 b[64]; u32 n; u64 total; } Md5;

static void md5_block(Md5 *m, const u8 *p)
{
    static const u8 S[16] = { 7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21 };
    u32 w[16], a = m->h[0], b = m->h[1], c = m->h[2], d = m->h[3], i;
    for (i = 0; i < 16; i++) w[i] = p[4 * i] | (u32)p[4 * i + 1] << 8 | (u32)p[4 * i + 2] << 16 | (u32)p[4 * i + 3] << 24;
    for (i = 0; i < 64; i++) {
        u32 f, g, r = i >> 4, t;
        if (r == 0) { f = (b & c) | (~b & d); g = i; }
        else if (r == 1) { f = (d & b) | (~d & c); g = (5 * i + 1) & 15; }
        else if (r == 2) { f = b ^ c ^ d; g = (3 * i + 5) & 15; }
        else { f = c ^ (b | ~d); g = (7 * i) & 15; }
        t = d; d = c; c = b;
        b = b + rol(a + f + MD5K[i] + w[g], S[r * 4 + (i & 3)]);
        a = t;
    }
    m->h[0] += a; m->h[1] += b; m->h[2] += c; m->h[3] += d;
}

static void md5_init(Md5 *m)
{
    m->h[0] = 0x67452301; m->h[1] = 0xEFCDAB89; m->h[2] = 0x98BADCFE; m->h[3] = 0x10325476;
    m->n = 0; m->total = 0;
}

static void md5_add(Md5 *m, const u8 *p, u32 n)
{
    m->total += n;
    while (n--) { m->b[m->n++] = *p++; if (m->n == 64) { md5_block(m, m->b); m->n = 0; } }
}

static void md5_end(Md5 *m, u8 out[16])
{
    u64 bits = m->total * 8;
    u8 z = 0x80;
    int i;
    md5_add(m, &z, 1);
    z = 0;
    while (m->n != 56) md5_add(m, &z, 1);
    for (i = 0; i < 8; i++) { z = (u8)(bits >> (8 * i)); md5_add(m, &z, 1); }
    for (i = 0; i < 16; i++) out[i] = (u8)(m->h[i >> 2] >> (8 * (i & 3)));
}

void pd_md5(const u8 *p, u32 n, u8 out[16]) { Md5 m; md5_init(&m); md5_add(&m, p, n); md5_end(&m, out); }

/* ---- RC4 --------------------------------------------------------------------- */
static void rc4(const u8 *key, u32 kn, u8 *d, u32 n)
{
    u8 s[256], t;
    u32 i, j = 0, k;
    for (i = 0; i < 256; i++) s[i] = (u8)i;
    for (i = 0; i < 256; i++) { j = (j + s[i] + key[i % kn]) & 255; t = s[i]; s[i] = s[j]; s[j] = t; }
    i = j = 0;
    for (k = 0; k < n; k++) {
        i = (i + 1) & 255; j = (j + s[i]) & 255;
        t = s[i]; s[i] = s[j]; s[j] = t;
        d[k] ^= s[(s[i] + s[j]) & 255];
    }
}

/* ---- SHA-2 ------------------------------------------------------------------- */
static u32 ror(u32 x, int n) { return x >> n | x << (32 - n); }
static u64 ror64(u64 x, int n) { return x >> n | x << (64 - n); }

static void sha256(const u8 *p, u32 n, u8 out[32])
{
    u32 h[8], w[64], i, j, k;
    u8 blk[64];
    u64 bits = (u64)n * 8;
    u32 total = (n + 9 + 63) & ~63u;          /* with the 80 byte and the length */
    for (i = 0; i < 8; i++) h[i] = SHA256H[i];
    for (k = 0; k < total; k += 64) {
        u32 a, b, c, d, e, f, g, hh;
        for (j = 0; j < 64; j++) {
            u32 at = k + j;
            blk[j] = at < n ? p[at] : at == n ? 0x80 : 0;
        }
        if (k + 64 == total) for (j = 0; j < 8; j++) blk[56 + j] = (u8)(bits >> (56 - 8 * j));
        for (i = 0; i < 16; i++) w[i] = (u32)blk[4 * i] << 24 | (u32)blk[4 * i + 1] << 16 | (u32)blk[4 * i + 2] << 8 | blk[4 * i + 3];
        for (; i < 64; i++) {
            u32 s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
            u32 s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        a = h[0]; b = h[1]; c = h[2]; d = h[3]; e = h[4]; f = h[5]; g = h[6]; hh = h[7];
        for (i = 0; i < 64; i++) {
            u32 t1 = hh + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & f) ^ (~e & g)) + SHA256K[i] + w[i];
            u32 t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    for (i = 0; i < 32; i++) out[i] = (u8)(h[i >> 2] >> (24 - 8 * (i & 3)));
}

/* SHA-512, or SHA-384 (outn 48) */
static void sha512(const u8 *p, u32 n, u8 *out, int outn)
{
    u64 h[8], w[80];
    u32 i, j, k;
    u8 blk[128];
    u64 bits = (u64)n * 8;
    u32 total = (n + 17 + 127) & ~127u;
    for (i = 0; i < 8; i++) h[i] = outn == 48 ? SHA384H[i] : SHA512H[i];
    for (k = 0; k < total; k += 128) {
        u64 a, b, c, d, e, f, g, hh;
        for (j = 0; j < 128; j++) {
            u32 at = k + j;
            blk[j] = at < n ? p[at] : at == n ? 0x80 : 0;
        }
        if (k + 128 == total) for (j = 0; j < 8; j++) blk[120 + j] = (u8)(bits >> (56 - 8 * j));
        for (i = 0; i < 16; i++) {
            w[i] = 0;
            for (j = 0; j < 8; j++) w[i] = w[i] << 8 | blk[8 * i + j];
        }
        for (; i < 80; i++) {
            u64 s0 = ror64(w[i - 15], 1) ^ ror64(w[i - 15], 8) ^ (w[i - 15] >> 7);
            u64 s1 = ror64(w[i - 2], 19) ^ ror64(w[i - 2], 61) ^ (w[i - 2] >> 6);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        a = h[0]; b = h[1]; c = h[2]; d = h[3]; e = h[4]; f = h[5]; g = h[6]; hh = h[7];
        for (i = 0; i < 80; i++) {
            u64 t1 = hh + (ror64(e, 14) ^ ror64(e, 18) ^ ror64(e, 41)) + ((e & f) ^ (~e & g)) + SHA512K[i] + w[i];
            u64 t2 = (ror64(a, 28) ^ ror64(a, 34) ^ ror64(a, 39)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    for (i = 0; i < (u32)outn; i++) out[i] = (u8)(h[i >> 3] >> (56 - 8 * (i & 7)));
}

/* ---- AES ----------------------------------------------------------------------- */
static u8 SBOX[256], INV[256];

static u8 xt(u8 x) { return (u8)(x << 1 ^ (x & 0x80 ? 0x1B : 0)); }

static void aes_tables(void)
{
    u8 p = 1, q = 1, x;
    int i;
    if (SBOX[0]) return;
    do {
        p = (u8)(p ^ (p << 1) ^ (p & 0x80 ? 0x1B : 0));          /* times 3 */
        q ^= (u8)(q << 1); q ^= (u8)(q << 2); q ^= (u8)(q << 4);  /* divided by 3 */
        if (q & 0x80) q ^= 0x09;
        x = (u8)(q ^ (q << 1 | q >> 7) ^ (q << 2 | q >> 6) ^ (q << 3 | q >> 5) ^ (q << 4 | q >> 4));
        SBOX[p] = x ^ 0x63;
    } while (p != 1);
    SBOX[0] = 0x63;
    for (i = 0; i < 256; i++) INV[SBOX[i]] = (u8)i;
}

typedef struct { u8 rk[240]; int nr; } Aes;

static void aes_key(Aes *a, const u8 *key, int bytes)
{
    int nk = bytes / 4, i, total;
    u8 rcon = 1, t[4], k;
    aes_tables();
    a->nr = nk + 6;
    total = 4 * (a->nr + 1);
    pd_copy(a->rk, key, (u32)bytes);
    for (i = nk; i < total; i++) {
        pd_copy(t, a->rk + 4 * (i - 1), 4);
        if (i % nk == 0) {
            k = t[0]; t[0] = SBOX[t[1]] ^ rcon; t[1] = SBOX[t[2]]; t[2] = SBOX[t[3]]; t[3] = SBOX[k];
            rcon = xt(rcon);
        } else if (nk > 6 && i % nk == 4) {
            t[0] = SBOX[t[0]]; t[1] = SBOX[t[1]]; t[2] = SBOX[t[2]]; t[3] = SBOX[t[3]];
        }
        for (k = 0; k < 4; k++) a->rk[4 * i + k] = a->rk[4 * (i - nk) + k] ^ t[k];
    }
}

static void mix(u8 *s)
{
    int c;
    for (c = 0; c < 16; c += 4) {
        u8 a0 = s[c], a1 = s[c + 1], a2 = s[c + 2], a3 = s[c + 3], t = a0 ^ a1 ^ a2 ^ a3;
        s[c] ^= t ^ xt(a0 ^ a1); s[c + 1] ^= t ^ xt(a1 ^ a2);
        s[c + 2] ^= t ^ xt(a2 ^ a3); s[c + 3] ^= t ^ xt(a3 ^ a0);
    }
}

static void addkey(u8 *s, const u8 *k) { int i; for (i = 0; i < 16; i++) s[i] ^= k[i]; }

static void aes_enc(const Aes *a, u8 *s)
{
    int r, i, c;
    u8 t[16];
    addkey(s, a->rk);
    for (r = 1; r <= a->nr; r++) {
        for (c = 0; c < 4; c++) for (i = 0; i < 4; i++) t[c * 4 + i] = SBOX[s[((c + i) & 3) * 4 + i]];
        pd_copy(s, t, 16);
        if (r < a->nr) mix(s);
        addkey(s, a->rk + 16 * r);
    }
}

static void aes_dec(const Aes *a, u8 *s)
{
    int r, i, c;
    u8 t[16];
    addkey(s, a->rk + 16 * a->nr);
    for (r = a->nr - 1; r >= 0; r--) {
        for (c = 0; c < 4; c++) for (i = 0; i < 4; i++) t[((c + i) & 3) * 4 + i] = INV[s[c * 4 + i]];
        pd_copy(s, t, 16);
        addkey(s, a->rk + 16 * r);
        if (r) {
            for (c = 0; c < 16; c += 4) {
                u8 u = xt(xt(s[c] ^ s[c + 2])), v = xt(xt(s[c + 1] ^ s[c + 3]));
                s[c] ^= u; s[c + 1] ^= v; s[c + 2] ^= u; s[c + 3] ^= v;
            }
            mix(s);
        }
    }
}

/* CBC undone: n bytes (a multiple of 16) after the 16 of iv, written from d. */
static void cbc_dec(const Aes *a, const u8 *iv, u8 *d, const u8 *in, u32 n)
{
    u8 prev[16], cur[16];
    u32 i, k;
    pd_copy(prev, iv, 16);
    for (i = 0; i + 16 <= n; i += 16) {
        pd_copy(cur, in + i, 16);
        pd_copy(d + i, cur, 16);
        aes_dec(a, d + i);
        for (k = 0; k < 16; k++) d[i + k] ^= prev[k];
        pd_copy(prev, cur, 16);
    }
}

/* ---- per object ------------------------------------------------------------------ */
u32 pd_decrypt(Pdf *p, u32 num, u16 gen, u8 *buf, u32 n, int stream)
{
    int mode = stream ? p->cstm : p->cstr;
    u8 k[32], m[16 + 9];
    u32 kn = 32, pad;
    Aes a;
    if (!mode || !buf) return n;
    if (mode != 3) {
        pd_copy(m, p->key, p->keylen);
        m[p->keylen] = (u8)num; m[p->keylen + 1] = (u8)(num >> 8); m[p->keylen + 2] = (u8)(num >> 16);
        m[p->keylen + 3] = (u8)gen; m[p->keylen + 4] = (u8)(gen >> 8);
        kn = p->keylen + 5;
        if (mode == 2) { m[kn] = 's'; m[kn + 1] = 'A'; m[kn + 2] = 'l'; m[kn + 3] = 'T'; kn += 4; }
        pd_md5(m, kn, k);
        kn = p->keylen + 5 > 16 ? 16 : p->keylen + 5;
    } else pd_copy(k, p->key, 32);
    if (mode == 1) { rc4(k, kn, buf, n); return n; }
    if (n < 32) return 0;                  /* an IV and at least one block */
    aes_key(&a, k, mode == 3 ? 32 : 16);
    n = (n - 16) & ~15u;
    cbc_dec(&a, buf, buf, buf + 16, n);
    pad = n ? buf[n - 1] : 0;
    if (pad >= 1 && pad <= 16 && pad <= n) n -= pad;
    return n;
}

/* ---- the security handler --------------------------------------------------------- */
static const u8 PAD[32] = {
    0x28, 0xBF, 0x4E, 0x5E, 0x4E, 0x75, 0x8A, 0x41, 0x64, 0x00, 0x4E, 0x56, 0xFF, 0xFA, 0x01, 0x08,
    0x2E, 0x2E, 0x00, 0xB6, 0xD0, 0x68, 0x3E, 0x80, 0x2F, 0x0C, 0xA9, 0xFE, 0x64, 0x53, 0x69, 0x7A
};

typedef struct { int r; u32 n; const u8 *o, *u, *id; u32 idn; s32 perm; int meta; } Sec;

static void padded(const char *pw, u8 out[32])
{
    u32 i = 0;
    for (; pw && pw[i] && i < 32; i++) out[i] = (u8)pw[i];
    pd_copy(out + i, PAD, 32 - i);
}

/* Algorithm 2: the file's key from a (padded) user password. */
static void file_key(const Sec *s, const u8 pw[32], u8 key[16])
{
    Md5 m;
    u8 b[4];
    int i;
    md5_init(&m);
    md5_add(&m, pw, 32);
    md5_add(&m, s->o, 32);
    b[0] = (u8)s->perm; b[1] = (u8)(s->perm >> 8); b[2] = (u8)(s->perm >> 16); b[3] = (u8)(s->perm >> 24);
    md5_add(&m, b, 4);
    md5_add(&m, s->id, s->idn);
    if (s->r >= 4 && !s->meta) { b[0] = b[1] = b[2] = b[3] = 0xFF; md5_add(&m, b, 4); }
    md5_end(&m, key);
    if (s->r >= 3) for (i = 0; i < 50; i++) pd_md5(key, s->n, key);
}

/* Algorithms 4 and 5: does the key make /U? */
static int user_ok(const Sec *s, const u8 key[16])
{
    u8 x[32], k[16];
    int i, j;
    Md5 m;
    if (s->r == 2) {
        pd_copy(x, PAD, 32);
        rc4(key, s->n, x, 32);
        for (i = 0; i < 32 && x[i] == s->u[i]; i++) { }
        return i == 32;
    }
    md5_init(&m); md5_add(&m, PAD, 32); md5_add(&m, s->id, s->idn); md5_end(&m, x);
    for (i = 0; i < 20; i++) {
        for (j = 0; j < (int)s->n; j++) k[j] = key[j] ^ (u8)i;
        rc4(k, s->n, x, 16);
    }
    for (i = 0; i < 16 && x[i] == s->u[i]; i++) { }
    return i == 16;
}

/* Algorithm 7: an owner password gives the user's. */
static void owner_to_user(const Sec *s, const char *pw, u8 out[32])
{
    u8 key[16], k[16];
    int i, j;
    padded(pw, out);
    pd_md5(out, 32, key);
    if (s->r >= 3) for (i = 0; i < 50; i++) pd_md5(key, 16, key);
    pd_copy(out, s->o, 32);
    if (s->r == 2) { rc4(key, s->n, out, 32); return; }
    for (i = 19; i >= 0; i--) {
        for (j = 0; j < (int)s->n; j++) k[j] = key[j] ^ (u8)i;
        rc4(k, s->n, out, 32);
    }
}

/* Algorithm 2.B (and plain SHA-256 for revision 5): a password's hash. */
static void hash6(Pdf *p, int r, const u8 *pw, u32 pn, const u8 *salt, const u8 *u, u32 un, u8 out[32])
{
    u8 k[64], *k1;
    u32 kn = 32, i, len, rounds, sum;
    Aes a;
    pd_copy(p->r[R_TEXT].lo, pw, pn);
    pd_copy(p->r[R_TEXT].lo + pn, salt, 8);
    pd_copy(p->r[R_TEXT].lo + pn + 8, u, un);
    sha256(p->r[R_TEXT].lo, pn + 8 + un, k);
    if (r < 6) { pd_copy(out, k, 32); return; }
    k1 = p->r[R_TEXT].lo;
    for (rounds = 0;; ) {
        u32 one = pn + kn + un;
        for (i = 0; i < 64; i++) {
            pd_copy(k1 + i * one, pw, pn);
            pd_copy(k1 + i * one + pn, k, kn);
            pd_copy(k1 + i * one + pn + kn, u, un);
        }
        len = 64 * one;
        aes_key(&a, k, 16);
        {   /* CBC, done, with k[16..31] the IV */
            u8 *prev = k + 16;
            for (i = 0; i < len; i += 16) {
                u32 j;
                for (j = 0; j < 16; j++) k1[i + j] ^= prev[j];
                aes_enc(&a, k1 + i);
                prev = k1 + i;
            }
        }
        for (i = sum = 0; i < 16; i++) sum += k1[i];
        sum %= 3;
        if (sum == 0) { sha256(k1, len, k); kn = 32; }
        else if (sum == 1) { sha512(k1, len, k, 48); kn = 48; }
        else { sha512(k1, len, k, 64); kn = 64; }
        rounds++;
        if (rounds >= 64 && (s32)k1[len - 1] <= (s32)rounds - 32) break;
        if (rounds > 2000) break;
    }
    pd_copy(out, k, 32);
}

static int str32(PdfObj *o, u32 min) { return o && o->type == PDF_STRING && o->n >= min; }

int pd_crypt_open(Pdf *p, PdfObj *e, const char *pw)
{
    PdfObj *id = pdf_get(p, p->trailer, "ID"), *o = pdf_get(p, e, "O"), *u = pdf_get(p, e, "U"), *x;
    int v = pdf_int(pdf_get(p, e, "V")), i, mode = 1;
    Sec s;
    u8 key[32], up[32];
    if (!pdf_isname(pdf_get(p, e, "Filter"), "Standard")) return PDF_ECRYPT;
    s.r = pdf_int(pdf_get(p, e, "R"));
    s.perm = pdf_int(pdf_get(p, e, "P"));
    x = pdf_get(p, e, "EncryptMetadata");
    s.meta = !(x && x->type == PDF_BOOL && !x->v.i);
    p->meta = (u8)s.meta;
    x = id && id->type == PDF_ARRAY ? pdf_at(p, id, 0) : 0;
    s.id = x && x->type == PDF_STRING ? x->v.str : (const u8 *)"";
    s.idn = x && x->type == PDF_STRING ? x->n : 0;
    s.n = v == 1 || !v ? 5 : (u32)pdf_int(pdf_get(p, e, "Length")) / 8;
    if (s.n < 5 || s.n > 16) s.n = v >= 4 ? 16 : 5;
    if (v == 4 || v == 5) {
        /* crypt filters: what streams and strings each use */
        PdfObj *cf = pdf_get(p, e, "CF");
        const char *which[2] = { "StmF", "StrF" };
        int k;
        for (k = 0; k < 2; k++) {
            PdfObj *nm = pdf_get(p, e, which[k]), *f, *cfm;
            int m = 0;
            if (nm && nm->type == PDF_NAME && !pd_streq(nm->v.name, "Identity")) {
                f = pdf_get(p, cf, nm->v.name);
                cfm = pdf_get(p, f, "CFM");
                m = pdf_isname(cfm, "V2") ? 1 : pdf_isname(cfm, "AESV2") ? 2 : pdf_isname(cfm, "AESV3") ? 3 : 0;
                if (!cfm || pdf_isname(cfm, "None")) m = 0;
                else if (!m) return PDF_ECRYPT;
            }
            if (k) p->cstr = (u8)m; else p->cstm = (u8)m;
            if (m) mode = m;
        }
    } else if (v == 1 || v == 2 || !v) p->cstr = p->cstm = 1;
    else return PDF_ECRYPT;
    if (s.r >= 5) {
        u32 pn = 0;
        PdfObj *ue = pdf_get(p, e, "UE"), *oe = pdf_get(p, e, "OE");
        u8 h[32], iv[16];
        Aes a;
        if (!str32(o, 48) || !str32(u, 48)) return PDF_ECRYPT;
        while (pw && pw[pn] && pn < 127) pn++;
        for (i = 0; i < 16; i++) iv[i] = 0;
        hash6(p, s.r, (const u8 *)(pw ? pw : ""), pn, u->v.str + 32, 0, 0, h);
        for (i = 0; i < 32 && h[i] == u->v.str[i]; i++) { }
        if (i == 32 && str32(ue, 32)) {
            hash6(p, s.r, (const u8 *)(pw ? pw : ""), pn, u->v.str + 40, 0, 0, h);
            aes_key(&a, h, 32);
            cbc_dec(&a, iv, key, ue->v.str, 32);
        } else {
            hash6(p, s.r, (const u8 *)(pw ? pw : ""), pn, o->v.str + 32, u->v.str, 48, h);
            for (i = 0; i < 32 && h[i] == o->v.str[i]; i++) { }
            if (i < 32 || !str32(oe, 32)) return PDF_EPASSWORD;
            hash6(p, s.r, (const u8 *)(pw ? pw : ""), pn, o->v.str + 40, u->v.str, 48, h);
            aes_key(&a, h, 32);
            cbc_dec(&a, iv, key, oe->v.str, 32);
        }
        pd_copy(p->key, key, 32);
        p->keylen = 32;
        if (p->cstr) p->cstr = 3;
        if (p->cstm) p->cstm = 3;
        return PDF_OK;
    }
    if (!str32(o, 32) || !str32(u, 16) || mode == 3) return PDF_ECRYPT;
    s.o = o->v.str; s.u = u->v.str;
    padded(pw, up);
    file_key(&s, up, key);
    if (!user_ok(&s, key)) {
        owner_to_user(&s, pw, up);
        file_key(&s, up, key);
        if (!user_ok(&s, key)) return PDF_EPASSWORD;
    }
    pd_copy(p->key, key, s.n);
    p->keylen = (u8)s.n;
    return PDF_OK;
}
