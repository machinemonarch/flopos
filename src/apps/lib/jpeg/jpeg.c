/* ===========================================================================
 * jpeg.c -- JPEG pictures, decoded straight to the size they are shown at.
 *
 * Written from ITU-T T.81 (the JPEG standard itself), JFIF 1.02 and
 * Adobe's technical note 5116 (the APP14 marker).  How it goes:
 *
 *   headers   markers and their segments: the frame (SOF), tables (DQT,
 *             DHT), restart spacing (DRI), Adobe's colour flag (APP14)
 *   scans     Huffman-coded numbers, 64 per 8x8 block, read with an
 *             8-bit lookahead table (most codes are found in one look,
 *             and a short AC code with its value in another); progressive
 *             passes add numbers, or single bits of them, to blocks kept
 *             for the whole picture
 *   blocks    only the numbers the chosen size needs are kept: all 64 at
 *             1/1, the lowest 4x4 at 1/2, 2x2 at 1/4, the average at 1/8;
 *             a pass that touches none of them is stepped over unread
 *   pixels    each block through an inverse DCT of its size (8 points by
 *             the Arai-Agui-Nakajima flow, 4, 2, or 1, across and down);
 *             halved chroma is made twice as big as the brightness, so it
 *             keeps all its detail at the smaller sizes; then YCbCr to RGB
 *             by tables
 *
 * Every number the file gives is checked before it is used as a size or
 * an index; a damaged scan reads as zeros (grey) from where it breaks, and
 * no loop runs longer than the picture has blocks.  All integer: the
 * Pentium multiplies by a constant with shifts and adds.
 * ===========================================================================
 */
#include "jpeg.h"

typedef short i16;
typedef signed char i8;
typedef u32 __attribute__((may_alias)) u32a;       /* a block's numbers read two at a time */
#define clear(p, n) __builtin_memset((p), 0, (n))   /* crt.c's memset in an app */

/* Zeros a word at a time (crt.c's memset goes a byte at a time, and a
 * progressive picture's numbers can be megabytes); n a multiple of 4. */
static void zero(void *p, u32 n)
{
    u32a *w = p;
    for (n /= 4; n; n--) *w++ = 0;
}

/* A block's numbers come in zigzag order, lowest frequencies first; this
 * is where each lands in the 8x8 block (row * 8 + column), T.81 figure A.6. */
static const u8 s_zz[64] = {
     0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

enum { C_GRAY, C_YCC, C_RGB, C_CMYK, C_YCCK };

typedef struct {
    u16 look[256];                       /* next 8 bits -> (length << 8) | symbol; 0: longer */
    i16 fast[256];                       /* AC: next 8 bits -> value << 8 | run << 4 | bits used, when both fit */
    u32 maxcode[17];                     /* codes of each length end below this, as 16 bits */
    int delta[17];                       /* a code of that length + delta = its symbol's place */
    u8  sym[256];
    int ok;
} Huff;

typedef struct {
    int h, v, rh, rv;                    /* sampling; how many pixels across and down a sample covers */
    int nh, nv, k, kmax;                 /* a block's pixels across and down, numbers kept, last kept's place */
    int bw, bh, bwp;                     /* blocks across and down; across, to whole MCUs */
    int show, dummy, qset, td, ta, pred, pw;
    i8 slot[64];                         /* zigzag place -> kept number, or -1 */
    i16 *coef;                           /* the kept numbers, `k` a block */
    u32 *mask;                           /* progressive: which numbers are not zero, kept or not, 2 words a block */
    u8 *plane, *line;                    /* one MCU row of pixels; a row widened */
    s32 q[64];                           /* dequantising, for this size's inverse DCT */
} Comp;

typedef struct {
    int ns, sc[4], td[4], ta[4], ss, se, ah, al;
} Scan;

typedef struct Dec Dec;
static void bandmask(int a, int b, u32 *m);
typedef void (*BlockFn)(Dec *, Comp *, i16 *, u32 *);

struct Dec {
    JpegInfo f;
    const u8 *p, *end;
    u32 acc;                             /* bits, first one highest */
    int nb, fake, hit, shortdata;        /* bits held; made-up zeros among them; at a marker; data ran out */
    int n, mode, colour, ow, oh, ri, usemask, eobrun, ss, se, al;
    u32 band[2];                         /* the scan's zigzag places, as bits */
    u32 need[4][2];                      /* zigzag places each component's decoded passes reach */
    u16 qt[4][64];
    u8 qok[4];
    Huff dc[4], ac[4];
    Comp c[4];
    i16 crr[256], cbb[256], cbg[256], crg[256];
    u8 *out;
    JpegRow row;
    void *ctx;
};

static u32 be16(const u8 *p) { return (u32)p[0] << 8 | p[1]; }
static int fail(JpegInfo *f, int code, const char *why) { f->why = why; return code; }
static inline int clamp(int v) { return (unsigned)v > 255 ? (v < 0 ? 0 : 255) : v; }

/* Headers, tables and memory are dealt with once a picture: that code is
 * built small.  What runs for every bit, block and pixel stays fast. */
#pragma GCC push_options
#pragma GCC optimize("Os")

/* ---- markers ---------------------------------------------------------------- */

/* The next marker at or after p: its 0xFF, or end.  0xFF 0x00 is a byte
 * of data and 0xFF 0xFF is filling, neither a marker. */
static const u8 *seek(const u8 *p, const u8 *end)
{
    for (; p + 1 < end; p++)
        if (p[0] == 0xFF && p[1] && p[1] != 0xFF) return p;
    return end;
}

static int marker(const u8 **pp, const u8 *end)
{
    const u8 *q = seek(*pp, end);
    if (q >= end) { *pp = end; return -1; }
    *pp = q + 2;
    return q[1];
}

/* A segment after its marker: its body and length, or 0 if cut short. */
static const u8 *segment(const u8 **pp, const u8 *end, u32 *n)
{
    const u8 *p = *pp;
    u32 len;
    if (end - p < 2 || (len = be16(p)) < 2 || len > (u32)(end - p)) return 0;
    *pp = p + len;
    *n = len - 2;
    return p + 2;
}

static int standalone(int m) { return m == 0x01 || (m >= 0xD0 && m <= 0xD8); }
static int is_sof(int m) { return m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC; }

static int frame(JpegInfo *f, int m, const u8 *s, u32 n)
{
    int i, j, nc;
    if (m & 8) return fail(f, JPEG_UNSUPPORTED, "arithmetic coding");
    if (m > 0xC2) return fail(f, JPEG_UNSUPPORTED, "lossless or hierarchical JPEG");
    if (n < 6) return fail(f, JPEG_BAD, "damaged header");
    if (s[0] != 8) return fail(f, s[0] == 12 ? JPEG_UNSUPPORTED : JPEG_BAD, s[0] == 12 ? "12-bit samples" : "damaged header");
    f->h = (int)be16(s + 1);
    f->w = (int)be16(s + 3);
    nc = s[5];
    if (n != 6 + 3u * nc || !f->w) return fail(f, JPEG_BAD, "damaged header");
    if (!f->h) return fail(f, JPEG_UNSUPPORTED, "height given at the end (DNL)");
    if (nc != 1 && nc != 3 && nc != 4) return fail(f, JPEG_UNSUPPORTED, "this many colour components");
    f->comps = nc;
    f->progressive = m == 0xC2;
    f->hmax = f->vmax = 1;
    for (i = 0; i < nc; i++) {
        const u8 *c = s + 6 + 3 * i;
        f->id[i] = c[0];
        f->hs[i] = c[1] >> 4;
        f->vs[i] = c[1] & 15;
        f->tq[i] = c[2];
        if (!f->hs[i] || f->hs[i] > 4 || !f->vs[i] || f->vs[i] > 4 || c[2] > 3) return fail(f, JPEG_BAD, "damaged header");
        for (j = 0; j < i; j++) if (f->id[j] == c[0]) return fail(f, JPEG_BAD, "damaged header");
        if (f->hs[i] > f->hmax) f->hmax = f->hs[i];
        if (f->vs[i] > f->vmax) f->vmax = f->vs[i];
    }
    for (i = 0; i < nc; i++)
        if (f->hmax % f->hs[i] || f->vmax % f->vs[i]) return fail(f, JPEG_UNSUPPORTED, "these sampling factors");
    if (nc == 1) f->hs[0] = f->vs[0] = f->hmax = f->vmax = 1;   /* one component: a block is an MCU */
    f->mcux = (f->w + 8 * f->hmax - 1) / (8 * f->hmax);
    f->mcuy = (f->h + 8 * f->vmax - 1) / (8 * f->vmax);
    return JPEG_OK;
}

static int scanhead(JpegInfo *f, const u8 *s, u32 n, Scan *sc)
{
    int i, j, sum = 0;
    if (!n || (sc->ns = s[0]) < 1 || sc->ns > f->comps || n != 4 + 2u * sc->ns) return fail(f, JPEG_BAD, "damaged scan");
    for (i = 0; i < sc->ns; i++) {
        for (j = 0; j < f->comps && f->id[j] != s[1 + 2 * i]; j++) { }
        if (j == f->comps) return fail(f, JPEG_BAD, "damaged scan");
        sc->sc[i] = j;
        sc->td[i] = s[2 + 2 * i] >> 4;
        sc->ta[i] = s[2 + 2 * i] & 15;
        if (sc->td[i] > 3 || sc->ta[i] > 3) return fail(f, JPEG_BAD, "damaged scan");
        for (j = 0; j < i; j++) if (sc->sc[j] == sc->sc[i]) return fail(f, JPEG_BAD, "damaged scan");
        sum += f->hs[sc->sc[i]] * f->vs[sc->sc[i]];
    }
    if (sc->ns > 1 && sum > 10) return fail(f, JPEG_BAD, "damaged scan");
    s += 1 + 2 * sc->ns;
    sc->ss = s[0]; sc->se = s[1]; sc->ah = s[2] >> 4; sc->al = s[2] & 15;
    if (!f->progressive) { sc->ss = 0; sc->se = 63; sc->ah = sc->al = 0; }
    else if (sc->ss ? sc->ns != 1 || sc->se < sc->ss || sc->se > 63 : sc->se != 0) return fail(f, JPEG_BAD, "damaged scan");
    if (sc->ah > 13 || sc->al > 13) return fail(f, JPEG_BAD, "damaged scan");
    return JPEG_OK;
}

int jpeg_info(const u8 *data, u32 len, JpegInfo *f)
{
    const u8 *p = data + 2, *end = data + len, *s;
    int m, r, sof = 0, scans = 0;
    u32 n;
    clear(f, sizeof *f);
    if (!data || len < 4 || data[0] != 0xFF || data[1] != 0xD8) return fail(f, JPEG_BAD, "not a JPEG");
    while ((m = marker(&p, end)) >= 0 && m != 0xD9) {
        if (standalone(m)) continue;
        if (!(s = segment(&p, end, &n))) break;
        if (is_sof(m)) {
            if (sof++) break;            /* a second picture: not looked at */
            if ((r = frame(f, m, s, n))) return r;
        } else if (m == 0xEE && n >= 12 && s[0] == 'A' && s[1] == 'd' && s[2] == 'o' && s[3] == 'b' && s[4] == 'e') {
            f->adobe = 1;
            f->transform = s[11];
        } else if (m == 0xDA) {
            Scan sc;
            if (!sof) return fail(f, JPEG_BAD, "damaged header");
            if ((r = scanhead(f, s, n, &sc))) return r;
            if (!scans++) {
                f->buffered = f->progressive || sc.ns < f->comps;
                if (!f->progressive) return JPEG_OK;
            }
            if (sc.ss) {                 /* an AC pass: which numbers it brings */
                if (f->nscan < 64) {
                    f->scan[f->nscan][0] = (u8)sc.sc[0];
                    f->scan[f->nscan][1] = (u8)sc.ss;
                    f->scan[f->nscan][2] = (u8)sc.se;
                }
                if (f->nscan < 65) f->nscan++;
            }
        }
    }
    if (!sof) return fail(f, JPEG_BAD, "no picture in it");
    if (!scans) return fail(f, JPEG_BAD, "no picture data");
    return JPEG_OK;
}

/* ---- tables ------------------------------------------------------------------ */

static int build(Huff *h, const u8 *count, const u8 *sym, int ac)
{
    u32 code = 0;
    int len, i, k = 0;
    clear(h, sizeof *h);
    for (len = 1; len <= 16; len++) {
        int m = count[len - 1];
        if (code + m > (1u << len)) return 0;          /* more codes than there is room for */
        h->delta[len] = k - (int)code;
        for (i = 0; i < m; i++, k++, code++) {
            h->sym[k] = sym[k];
            if (len <= 8) {
                u32 a = code << (8 - len), b = (code + 1) << (8 - len);
                for (; a < b; a++) h->look[a] = (u16)(len << 8 | sym[k]);
            }
        }
        h->maxcode[len] = code << (16 - len);
        code <<= 1;
    }
    if (ac)
        for (i = 0; i < 256; i++) {      /* a short code and its short value, in one look */
            int e = h->look[i], len = e >> 8, s = e & 15, v;
            if (!e || !s || len + s > 8) continue;
            v = (i >> (8 - len - s)) & ((1 << s) - 1);
            if (v < 1 << (s - 1)) v -= (1 << s) - 1;
            h->fast[i] = (i16)(v * 256 + (e & 0xF0) + len + s);
        }
    h->ok = 1;
    return 1;
}

static int dht(Dec *d, const u8 *s, u32 n)
{
    while (n) {
        u32 i, total = 0;
        int tc, th;
        if (n < 17) return 0;
        tc = s[0] >> 4; th = s[0] & 15;
        for (i = 1; i <= 16; i++) total += s[i];
        if (tc > 1 || th > 3 || total > 256 || n < 17 + total) return 0;
        if (!build(tc ? &d->ac[th] : &d->dc[th], s + 1, s + 17, tc)) return 0;
        s += 17 + total; n -= 17 + total;
    }
    return 1;
}

static int dqt(Dec *d, const u8 *s, u32 n)
{
    while (n) {
        int pq = s[0] >> 4, t = s[0] & 15, i;
        u32 size = pq ? 129 : 65;
        if (pq > 1 || t > 3 || n < size) return 0;
        for (i = 0; i < 64; i++) d->qt[t][s_zz[i]] = (u16)(pq ? be16(s + 1 + 2 * i) : s[1 + i]);
        d->qok[t] = 1;
        s += size; n -= size;
    }
    return 1;
}

/* A component's quantiser, four bits up for precision through the two
 * passes, with the AAN flow's own scale (sqrt 2 cos(k pi / 16), in 2^14ths)
 * folded in along a side of 8. */
static void quant(Comp *c, const u16 *qt)
{
    static const u16 aan[8] = { 16384, 22725, 21407, 19266, 16384, 12873, 8867, 4520 };
    int u, v;
    for (v = 0; v < c->nv; v++)
        for (u = 0; u < c->nh; u++)
            c->q[v * c->nh + u] = (s32)(((u64)(qt[v * 8 + u] * (c->nv == 8 ? aan[v] : 16384u))
                                         * (c->nh == 8 ? aan[u] : 16384u) + (1u << 23)) >> 24);
}

#pragma GCC pop_options

/* ---- bits --------------------------------------------------------------------- */

/* Up to 32 bits held, the next one highest.  At a marker or the end, zeros
 * are made up instead, and counted: if any are used, the data was short. */
static void fill(Dec *d)
{
    if (d->fake > d->nb) { d->shortdata = 1; d->fake = d->nb; }
    while (d->nb <= 24) {
        u32 c = 0;
        if (d->hit) d->fake += 8;
        else if (d->p < d->end && (c = *d->p) != 0xFF) d->p++;
        else if (d->p + 1 < d->end && d->p[1] == 0) d->p += 2;
        else { d->hit = 1; d->fake += 8; c = 0; }
        d->acc |= c << (24 - d->nb);
        d->nb += 8;
    }
}

static inline u32 bits(Dec *d, int n)
{
    u32 v;
    if (d->nb < n) fill(d);
    v = d->acc >> (32 - n);
    d->acc <<= n;
    d->nb -= n;
    return v;
}

static inline int extend(u32 v, int s) { return v < 1u << (s - 1) ? (int)v - (1 << s) + 1 : (int)v; }

/* A code longer than 8 bits: rare, so kept out of the way. */
static __attribute__((noinline)) int huffslow(Dec *d, const Huff *h)
{
    u32 c = d->acc >> 16;
    int len;
    for (len = 9; len <= 16; len++)
        if (c < h->maxcode[len]) {
            d->acc <<= len;
            d->nb -= len;
            return h->sym[((c >> (16 - len)) + h->delta[len]) & 255];
        }
    d->acc <<= 16;                       /* no such code: damaged */
    d->nb -= 16;
    return 0;
}

static inline int huff(Dec *d, const Huff *h)
{
    u32 e;
    if (d->nb < 16) fill(d);
    if (!(e = h->look[d->acc >> 24])) return huffslow(d, h);
    d->acc <<= e >> 8;
    d->nb -= e >> 8;
    return e & 255;
}

/* ---- blocks ------------------------------------------------------------------- */

/* A progressive AC number: kept if this size needs it, and marked not
 * zero either way (a refining pass reads a bit for each such number). */
static inline void put(const Comp *c, i16 *b, u32 *m, int k, int v)
{
    int sl = k <= c->kmax ? c->slot[k] : -1;
    if (sl >= 0) b[sl] = (i16)v;
    m[k >> 5] |= 1u << (k & 31);
}

/* A whole block in one go (baseline): the DC difference, then the AC
 * numbers, mostly by the one-look table. */
static void seq(Dec *d, Comp *c, i16 *b, u32 *m)
{
    const Huff *h = &d->ac[c->ta];
    int k, s, r, f, sl;
    (void)m;
    if (c->k == 1) b[0] = 0;
    else zero(b, (u32)c->k * 2);
    s = huff(d, &d->dc[c->td]) & 15;
    c->pred += s ? extend(bits(d, s), s) : 0;
    b[0] = (i16)c->pred;
    for (k = 1; k < 64; k++) {
        if (d->nb < 16) fill(d);
        if ((f = h->fast[d->acc >> 24])) {
            k += f >> 4 & 15;
            d->acc <<= f & 15;
            d->nb -= f & 15;
            s = f >> 8;
        } else {
            s = huff(d, h);
            r = s >> 4;
            if (!(s &= 15)) {
                if (r < 15) break;       /* the end of the block */
                k += 15;
                continue;
            }
            k += r;
            s = extend(bits(d, s), s);
        }
        if (k <= c->kmax && (sl = c->slot[k]) >= 0) b[sl] = (i16)s;
    }
}

static void dcfirst(Dec *d, Comp *c, i16 *b, u32 *m)
{
    int s = huff(d, &d->dc[c->td]) & 15;
    (void)m;
    c->pred += s ? extend(bits(d, s), s) : 0;
    b[0] = (i16)((u32)c->pred << d->al);
}

static void dcrefine(Dec *d, Comp *c, i16 *b, u32 *m)
{
    (void)c; (void)m;
    if (bits(d, 1)) b[0] |= (i16)(1 << d->al);
}

static void acfirst(Dec *d, Comp *c, i16 *b, u32 *m)
{
    const Huff *h = &d->ac[c->ta];
    int k, r, s;
    if (d->eobrun) { d->eobrun--; return; }
    for (k = d->ss; k <= d->se; k++) {
        s = huff(d, h);
        r = s >> 4;
        if (!(s &= 15)) {
            if (r < 15) {                /* this block and the next EOBRUN end here */
                d->eobrun = (1 << r) - 1 + (r ? (int)bits(d, r) : 0);
                break;
            }
            k += 15;
            continue;
        }
        if ((k += r) > d->se) break;
        put(c, b, m, k, (int)((u32)extend(bits(d, s), s) << d->al));
    }
}

/* A number already not zero gets one more bit of itself, read in passing;
 * zeros are counted off as the run says, and the new one placed after.
 * Past the block's end only the ones not zero get a bit: found by their
 * marks, a byte of them at a time, so a blank block costs next to nothing. */
static inline void refine(Dec *d, const Comp *c, i16 *b, int k, int p1)
{
    int sl;
    if (bits(d, 1) && (sl = k <= c->kmax ? c->slot[k] : -1) >= 0 && !(b[sl] & p1))
        b[sl] = (i16)(b[sl] + (b[sl] >= 0 ? p1 : -p1));
}

static void acrefine(Dec *d, Comp *c, i16 *b, u32 *m)
{
    const Huff *h = &d->ac[c->ta];
    int k = d->ss, r, s, v, p1 = 1 << d->al;
    if (!d->eobrun)
        for (; k <= d->se; k++) {
            s = huff(d, h);
            r = s >> 4;
            v = 0;
            if (s & 15) v = bits(d, 1) ? p1 : -p1;
            else if (r < 15) {
                d->eobrun = (1 << r) + (r ? (int)bits(d, r) : 0);
                break;
            }
            for (; k <= d->se; k++) {
                if (m[k >> 5] >> (k & 31) & 1) refine(d, c, b, k, p1);
                else if (!r--) { if (v) put(c, b, m, k, v); break; }
            }
        }
    if (d->eobrun) {
        int w;
        for (w = k >> 5; w < 2; w++) {
            u32 x = m[w] & d->band[w];
            int at = w * 32;
            if (k > at) x &= ~0u << (k - at);
            for (; x; x >>= 1, at++) {
                while (!(x & 0xFF)) { x >>= 8; at += 8; }
                if (x & 1) refine(d, c, b, at, p1);
            }
        }
        d->eobrun--;
    }
}

/* ---- inverse DCTs: a block's kept numbers into nh x nv pixels ----------------- */

#define DQ(c, q)     ((s32)((u32)(s32)(c) * (u32)(q)))
#define MUL(x, c, s) ((s32)((u32)(x) * (u32)(c)) >> (s))

/* Each size's 1-D transform gives 2 sqrt 2 times the pixel (the 8-point
 * one with its scale in the quantiser), so a block always comes out 8
 * times, and four bits up from the quantiser: 7 bits off at the end. */

/* 8 points by Arai, Agui and Nakajima: five multiplies.  Constants in
 * 1024ths: sqrt 2, 2 cos(pi/8), sqrt 2 (cos(pi/8) - cos(3pi/8)), sqrt 2
 * (cos(pi/8) + cos(3pi/8)). */
static inline void eight(s32 *x, int step)
{
    s32 a0 = x[0], a1 = x[2 * step], a2 = x[4 * step], a3 = x[6 * step];
    s32 b0 = x[step], b1 = x[3 * step], b2 = x[5 * step], b3 = x[7 * step];
    s32 e10 = a0 + a2, e11 = a0 - a2, e13 = a1 + a3, e12 = MUL(a1 - a3, 1448, 10) - e13;
    s32 e0 = e10 + e13, e3 = e10 - e13, e1 = e11 + e12, e2 = e11 - e12;
    s32 z13 = b2 + b1, z10 = b2 - b1, z11 = b0 + b3, z12 = b0 - b3;
    s32 o7 = z11 + z13, o11 = MUL(z11 - z13, 1448, 10), z5 = MUL(z10 + z12, 1892, 10);
    s32 o10 = MUL(z12, 1108, 10) - z5, o12 = z5 - MUL(z10, 2676, 10);
    s32 o6 = o12 - o7, o5 = o11 - o6, o4 = o10 + o5;
    x[0] = e0 + o7; x[7 * step] = e0 - o7;
    x[step] = e1 + o6; x[6 * step] = e1 - o6;
    x[2 * step] = e2 + o5; x[5 * step] = e2 - o5;
    x[4 * step] = e3 + o4; x[3 * step] = e3 - o4;
}

/* 4 points: sqrt 2 cos(pi/8) and sqrt 2 cos(3pi/8), in 4096ths. */
static inline void four(s32 *x, int step)
{
    s32 x0 = x[0], x1 = x[step], x2 = x[2 * step], x3 = x[3 * step];
    s32 e0 = x0 + x2, e1 = x0 - x2;
    s32 o0 = MUL(x1, 5352, 12) + MUL(x3, 2217, 12), o1 = MUL(x1, 2217, 12) - MUL(x3, 5352, 12);
    x[0] = e0 + o0; x[step] = e1 + o1; x[2 * step] = e1 - o1; x[3 * step] = e0 - o0;
}

static inline void points(s32 *x, int n, int step)
{
    s32 a;
    if (n == 8) eight(x, step);
    else if (n == 4) four(x, step);
    else if (n == 2) { a = x[0]; x[0] = a + x[step]; x[step] = a - x[step]; }
}

static __attribute__((noinline)) void idct(const i16 *b, const Comp *c, u8 *o, int st)
{
    s32 w[64], *p;
    const s32 *q = c->q;
    int nh = c->nh, nv = c->nv, i, j;
    u32 any = 0;
    if (c->k > 1) {                      /* just the average, as most of a page is */
        const u32a *bw = (const u32a *)b;
        any = bw[0] >> 16;
        for (i = 1; i < c->k / 2; i++) any |= bw[i];
    }
    if (!any) {
        int v = clamp((DQ(b[0], q[0]) + (128 << 7) + 64) >> 7);
        for (j = 0; j < nv; j++, o += st) for (i = 0; i < nh; i++) o[i] = (u8)v;
        return;
    }
    for (i = 0; i < nh; i++) {           /* columns */
        const i16 *cb = b + i;
        p = w + i;
        for (j = 1; j < nv && !cb[j * nh]; j++) { }
        if (j == nv) {
            s32 v = DQ(cb[0], q[i]);
            for (j = 0; j < nv; j++) p[j * nh] = v;
            continue;
        }
        for (j = 0; j < nv; j++) p[j * nh] = DQ(cb[j * nh], q[j * nh + i]);
        points(p, nv, nh);
    }
    for (j = 0, p = w; j < nv; j++, p += nh, o += st) {   /* rows, then to pixels */
        p[0] += (128 << 7) + 64;
        for (i = 1; i < nh && !p[i]; i++) { }
        if (i == nh) {
            int v = clamp(p[0] >> 7);
            for (i = 0; i < nh; i++) o[i] = (u8)v;
            continue;
        }
        points(p, nh, 1);
        for (i = 0; i < nh; i++) o[i] = (u8)clamp(p[i] >> 7);
    }
}

/* ---- rows out ----------------------------------------------------------------- */

#pragma GCC push_options
#pragma GCC optimize("Os")

/* RGB, CMYK and YCCK pictures: rare, so built small. */
static __attribute__((noinline)) const u8 *inks(Dec *d, const u8 *const *s)
{
    u8 *o = d->out;
    int x, n = d->ow, col = d->colour, gray = d->mode == JPEG_GRAY;
    for (x = 0; x < n; x++) {
        int r = s[0][x], g = s[1][x], b = s[2][x];
        if (col == C_YCCK) {             /* YCbCr of 255 minus the ink's light */
            int y = r;
            r = 255 - clamp(y + d->crr[b]);
            g = 255 - clamp(y + ((d->cbg[g] + d->crg[b]) >> 6));
            b = 255 - clamp(y + d->cbb[s[1][x]]);
        }
        if (col >= C_CMYK) {             /* Adobe keeps CMYK as light, not ink */
            int k = s[3][x], t;
            if (!d->f.adobe) { r = 255 - r; g = 255 - g; b = 255 - b; k = 255 - k; }
            t = r * k + 128; r = (t + (t >> 8)) >> 8;
            t = g * k + 128; g = (t + (t >> 8)) >> 8;
            t = b * k + 128; b = (t + (t >> 8)) >> 8;
        }
        if (gray) *o++ = (u8)((r * 77 + g * 150 + b * 29 + 128) >> 8);
        else { o[0] = (u8)r; o[1] = (u8)g; o[2] = (u8)b; o += 3; }
    }
    return d->out;
}

#pragma GCC pop_options

static __attribute__((noinline)) const u8 *convert(Dec *d, const u8 *const *s)
{
    u8 *o = d->out;
    int x, n = d->ow, col = d->colour, gray = d->mode == JPEG_GRAY;
    if (col == C_GRAY || (col == C_YCC && gray)) {
        if (gray) return s[0];
        for (x = 0; x < n; x++, o += 3) o[0] = o[1] = o[2] = s[0][x];
        return d->out;
    }
    if (col == C_YCC) {
        for (x = 0; x < n; x++, o += 3) {
            int y = s[0][x], cb = s[1][x], cr = s[2][x];
            o[0] = (u8)clamp(y + d->crr[cr]);
            o[1] = (u8)clamp(y + ((d->cbg[cb] + d->crg[cr]) >> 6));
            o[2] = (u8)clamp(y + d->cbb[cb]);
        }
        return d->out;
    }
    return inks(d, s);
}

#pragma GCC push_options
#pragma GCC optimize("Os")

/* One MCU row of blocks into pixels, and its rows out. */
static __attribute__((noinline)) int emit(Dec *d, int my)
{
    int i, y, n = d->n, rows = d->f.vmax * n, y0 = my * rows;
    for (i = 0; i < d->f.comps; i++) {
        Comp *c = &d->c[i];
        int by, bx, r0 = d->f.buffered ? my * c->v : 0;
        if (!c->show) continue;
        for (by = 0; by < c->v; by++) {
            const i16 *b = c->coef + (u32)(r0 + by) * c->bwp * c->k;
            u8 *o = c->plane + by * c->nv * c->pw;
            for (bx = 0; bx < c->bwp; bx++, b += c->k, o += c->nh) idct(b, c, o, c->pw);
        }
    }
    if (rows > d->oh - y0) rows = d->oh - y0;
    for (y = 0; y < rows; y++) {
        const u8 *s[4] = { 0, 0, 0, 0 };
        for (i = 0; i < d->f.comps; i++) {
            Comp *c = &d->c[i];
            const u8 *src;
            int x, j, t;
            if (!c->show) continue;
            src = c->plane + (y / c->rv) * c->pw;
            if (c->rh > 1) {
                for (x = j = 0; x < d->ow; j++) for (t = 0; t < c->rh && x < d->ow; t++) c->line[x++] = src[j];
                src = c->line;
            }
            s[i] = src;
        }
        if (d->row(d->ctx, y0 + y, convert(d, s), d->ow)) return 1;
    }
    return 0;
}

/* ---- scans -------------------------------------------------------------------- */

static void reset(Dec *d, int ns, const Scan *sc)
{
    int i;
    d->acc = 0;
    d->nb = d->fake = d->hit = d->eobrun = 0;
    for (i = 0; i < ns; i++) d->c[sc->sc[i]].pred = 0;
}

/* At a restart marker the bits start afresh.  Bytes before it (the scan
 * was damaged) are skipped: the picture picks up again here. */
static void restart(Dec *d, int ns, const Scan *sc)
{
    const u8 *q = seek(d->p, d->end);
    if (d->fake > d->nb) d->shortdata = 1;
    if (q < d->end && (q[1] & 0xF8) == 0xD0) q += 2;   /* RSTn; anything else stays for the reader to stop at */
    d->p = q;
    reset(d, ns, sc);
}

static void block(Dec *d, BlockFn fn, Comp *c, int row, int col)
{
    u32 i = c->dummy ? 0 : (u32)row * c->bwp + col;
    fn(d, c, c->coef + i * c->k, d->usemask ? c->mask + 2 * i : 0);
}

/* A scan from its header to its last MCU.  1 if the caller said stop. */
static __attribute__((noinline)) int scan(Dec *d, const Scan *sc, const u8 **pp)
{
    Comp *one = sc->ns == 1 ? &d->c[sc->sc[0]] : 0;
    int i, mx, my, by, bx, left = d->ri, nx, ny;
    int prog = d->f.progressive, first = !sc->ah;
    BlockFn fn = !prog ? seq : sc->ss ? (first ? acfirst : acrefine) : (first ? dcfirst : dcrefine);
    for (i = 0; i < sc->ns; i++) {
        Comp *c = &d->c[sc->sc[i]];
        int t = d->f.tq[sc->sc[i]];
        c->td = sc->td[i];
        c->ta = sc->ta[i];
        if (!c->qset) {
            if (!d->qok[t]) return -1;
            quant(c, d->qt[t]);
            c->qset = 1;
        }
        if (((!prog || (!sc->ss && first)) && !d->dc[c->td].ok) || ((!prog || sc->ss) && !d->ac[c->ta].ok)) return -1;
    }
    d->ss = sc->ss; d->se = sc->se; d->al = sc->al;
    bandmask(sc->ss, sc->se, d->band);
    d->p = *pp;
    reset(d, sc->ns, sc);
    nx = one ? one->bw : d->f.mcux;
    ny = one ? one->bh : d->f.mcuy;
    for (my = 0; my < ny; my++) {
        for (mx = 0; mx < nx; mx++) {
            if (d->ri) {
                if (!left) { restart(d, sc->ns, sc); left = d->ri; }
                left--;
            }
            if (one) { block(d, fn, one, d->f.buffered ? my : 0, mx); continue; }
            for (i = 0; i < sc->ns; i++) {
                Comp *c = &d->c[sc->sc[i]];
                int r0 = d->f.buffered ? my * c->v : 0;
                for (by = 0; by < c->v; by++)
                    for (bx = 0; bx < c->h; bx++) block(d, fn, c, r0 + by, mx * c->h + bx);
            }
        }
        if (!d->f.buffered && emit(d, my)) return 1;
    }
    if (d->fake > d->nb) d->shortdata = 1;
    *pp = d->p;
    return 0;
}

/* ---- memory ------------------------------------------------------------------- */

static int colour(const JpegInfo *f)
{
    if (f->comps == 1) return C_GRAY;
    if (f->comps == 4) return f->adobe && f->transform == 2 ? C_YCCK : C_CMYK;
    if (f->adobe) return f->transform ? C_YCC : C_RGB;
    return f->id[0] == 'R' && f->id[1] == 'G' && f->id[2] == 'B' ? C_RGB : C_YCC;
}

static void bandmask(int a, int b, u32 *m)
{
    m[0] = m[1] = 0;
    for (; a <= b && a < 64; a++) m[a >> 5] |= 1u << (a & 31);
}

/* Which numbers each component's decoded passes reach: those this size
 * keeps, and every band a pass brings that holds some of them (a refining
 * pass reads a bit for every number in its band already not zero, kept
 * or not).  A pass whose band holds none is stepped over.  1 if any AC
 * pass is read, and so "not zero" must be marked. */
static int needed(const JpegInfo *f, const int *nh, const int *nv, const int *show, u32 need[4][2])
{
    u32 m[2], kept[4][2];
    int i, c, more, use = 0;
    for (c = 0; c < 4; c++) {
        kept[c][0] = kept[c][1] = 0;
        for (i = 0; i < 64; i++)
            if ((s_zz[i] >> 3) < nv[c] && (s_zz[i] & 7) < nh[c]) kept[c][i >> 5] |= 1u << (i & 31);
        need[c][0] = show[c] ? kept[c][0] : 1;       /* a hidden component: its DC only, read in passing */
        need[c][1] = show[c] ? kept[c][1] : 0;
        if (f->progressive && f->nscan > 64 && show[c]) need[c][0] = need[c][1] = ~0u;
    }
    if (!f->progressive) return 0;
    do {
        more = 0;
        for (i = 0; i < f->nscan && i < 64; i++) {
            u32 *nd = need[f->scan[i][0] & 3];
            bandmask(f->scan[i][1], f->scan[i][2], m);
            if (((m[0] & nd[0]) | (m[1] & nd[1])) && ((m[0] & ~nd[0]) | (m[1] & ~nd[1]))) {
                nd[0] |= m[0]; nd[1] |= m[1]; more = 1;
            }
        }
    } while (more);
    for (c = 0; c < f->comps; c++) if (show[c] && ((need[c][0] & ~1u) | need[c][1])) use = 1;   /* an AC pass is read */
    return use;
}

/* A block's pixels along one side: n, or for a component sampled r times
 * more sparsely as many more as stay a power of two, up to 8, and divide
 * n * r (the rest is made up by repeating).  Halved chroma at 1/2 comes
 * out 8 x 8, all the detail it has. */
static int side(int n, int r)
{
    int s = n;
    while (s < 8 && (n * r) % (2 * s) == 0) s *= 2;
    return s;
}

/* Lays out the work memory (when d is given) and says how much it takes:
 * 0 past 2 GB, or past 4 million kept blocks a component (16384 x 16384
 * pixels), which keeps every sum here inside 32 bits. */
static u32 layout(const JpegInfo *f, int scale, int mode, Dec *d)
{
    int n = 8 >> scale, i, show[4] = { 0, 0, 0, 0 }, nh[4] = { 1, 1, 1, 1 }, nv[4] = { 1, 1, 1, 1 }, col = colour(f), use;
    u32 at = (sizeof(Dec) + 15) & ~15u;
    u32 need[4][2];
    u8 *base = (u8 *)d;
    for (i = 0; i < f->comps; i++) {
        show[i] = mode != JPEG_GRAY || i == 0 || (col != C_GRAY && col != C_YCC);
        nh[i] = side(n, f->hmax / f->hs[i]);
        nv[i] = side(n, f->vmax / f->vs[i]);
    }
    use = needed(f, nh, nv, show, need);
    if (d) { d->usemask = use; for (i = 0; i < 4; i++) { d->need[i][0] = need[i][0]; d->need[i][1] = need[i][1]; } }
    for (i = 0; i < f->comps; i++) {
        int h = f->hs[i], v = f->vs[i];
        u32 bwp = (u32)f->mcux * h, bhp = f->buffered ? (u32)f->mcuy * v : (u32)v;
        u32 blocks = show[i] ? bwp * bhp : 1;
        u32 coef = (blocks * nh[i] * nv[i] * 2 + 15) & ~15u, mask = use ? blocks * 8 : 0;
        u32 plane = show[i] ? (bwp * nh[i] * v * nv[i] + 15) & ~15u : 0;
        u32 line = show[i] && f->hmax * n > h * nh[i] ? ((u32)f->mcux * f->hmax * n + 16) & ~15u : 0;
        if (blocks > 1u << 22 || at + coef + mask + plane + line > 0x7FFFFFF0u) return 0;
        if (d) {
            Comp *c = &d->c[i];
            u32 cw = ((u32)f->w * h + f->hmax - 1) / f->hmax, ch = ((u32)f->h * v + f->vmax - 1) / f->vmax;
            int z;
            c->h = h; c->v = v; c->nh = nh[i]; c->nv = nv[i]; c->k = nh[i] * nv[i];
            c->rh = n * f->hmax / h / nh[i]; c->rv = n * f->vmax / v / nv[i];
            c->bw = (int)((cw + 7) / 8); c->bh = (int)((ch + 7) / 8); c->bwp = (int)bwp; c->pw = (int)bwp * nh[i];
            for (z = 0; z < 64; z++) {
                int y = s_zz[z] >> 3, x = s_zz[z] & 7;
                c->slot[z] = (i8)(y < nv[i] && x < nh[i] ? y * nh[i] + x : -1);
                if (c->slot[z] >= 0) c->kmax = z;
            }
            c->show = show[i]; c->dummy = !show[i];
            c->coef = (i16 *)(base + at); zero(c->coef, coef);
            c->mask = (u32 *)(base + at + coef); zero(c->mask, mask);
            c->plane = base + at + coef + mask;
            c->line = base + at + coef + mask + plane;
        }
        at += coef + mask + plane + line;
    }
    if (d) d->out = base + at;
    return at + (u32)JPEG_SCALED(f->w, scale) * 3 + 16;
}

u32 jpeg_need(const JpegInfo *f, int scale, int mode)
{
    if (!f->comps || scale < 0 || scale > 3) return 0;
    return layout(f, scale, mode, 0);
}

/* ---- the whole picture -------------------------------------------------------- */

int jpeg_decode(JpegInfo *f, const u8 *data, u32 len, int scale, int mode,
                void *work, u32 size, JpegRow row, void *ctx)
{
    Dec *d = work;
    const u8 *p, *end = data + len, *s;
    int r, m, i, sof = 0, scans = 0, eoi = 0;
    u32 n, need;
    if ((r = jpeg_info(data, len, f)) < 0) return r;
    if (scale < 0 || scale > 3 || (mode != JPEG_GRAY && mode != JPEG_RGB) || !row) return fail(f, JPEG_BAD, "asked wrongly");
    need = layout(f, scale, mode, 0);
    if (!need || !work || size < need || ((unsigned long)work & 3)) return fail(f, JPEG_NOMEM, "too big for the memory given");
    clear(d, sizeof *d);
    d->f = *f;
    d->n = 8 >> scale;
    d->mode = mode;
    d->colour = colour(f);
    d->ow = JPEG_SCALED(f->w, scale);
    d->oh = JPEG_SCALED(f->h, scale);
    d->row = row;
    d->ctx = ctx;
    d->end = end;
    layout(f, scale, mode, d);
    for (i = 0; i < 256; i++) {          /* YCbCr to RGB (T.871): 1.402, 1.772; green's in 64ths */
        int x = i - 128;
        d->crr[i] = (i16)((91881 * x + 32768) >> 16);
        d->cbb[i] = (i16)((116130 * x + 32768) >> 16);
        d->cbg[i] = (i16)(((-1443413 * x + 32768) >> 16) + 32);
        d->crg[i] = (i16)((-2995289 * x + 32768) >> 16);
    }
    p = data + 2;
    while ((m = marker(&p, end)) >= 0) {
        if (m == 0xD9) { eoi = 1; break; }
        if (standalone(m)) continue;
        if (!(s = segment(&p, end, &n))) break;
        r = 1;
        if (is_sof(m)) { if (sof++) break; }
        else if (m == 0xDB) r = dqt(d, s, n);
        else if (m == 0xC4) r = dht(d, s, n);
        else if (m == 0xDD) { if ((r = n >= 2)) d->ri = (int)be16(s); }
        else if (m == 0xDA) {
            Scan sc;
            u32 b[2];
            int wanted = 0;
            if (scanhead(&d->f, s, n, &sc)) { r = 0; goto broken; }
            for (i = 0; i < sc.ns; i++) wanted |= d->c[sc.sc[i]].show;
            if (wanted && f->progressive && sc.ss) {         /* a pass bringing nothing this size uses */
                bandmask(sc.ss, sc.se, b);
                wanted = ((b[0] & d->need[sc.sc[0]][0]) | (b[1] & d->need[sc.sc[0]][1])) != 0;
            }
            if (!wanted) continue;       /* stepped over: the next marker is found past its data */
            if ((r = scan(d, &sc, &p)) > 0) return fail(f, JPEG_STOPPED, "stopped");
            if (!(r = !r)) goto broken;
            scans++;
            if (!f->buffered) return d->shortdata ? fail(f, JPEG_SHORT, "the data ends early") : JPEG_OK;
        }
        if (!r) {
        broken:
            if (!scans) return fail(f, JPEG_BAD, "damaged tables or scan");
            d->shortdata = 1;
            break;
        }
    }
    if (!scans) return fail(f, JPEG_BAD, "no picture data");
    if (!eoi) d->shortdata = 1;
    for (i = 0; i < d->f.mcuy; i++) if (emit(d, i)) return fail(f, JPEG_STOPPED, "stopped");
    return d->shortdata ? fail(f, JPEG_SHORT, "the data ends early") : JPEG_OK;
}

#pragma GCC pop_options
