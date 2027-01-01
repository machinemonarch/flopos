/* ===========================================================================
 * webp.c -- WebP pictures into rows of pixels (see webp.h).
 *
 * The file's chunks are walked to the frame: a lossy one (VP8) with
 * perhaps its see-through layer, or a lossless one (VP8L).
 *
 * Lossy: the frame is a grid of 16 x 16 macroblocks, each predicted from
 * the pixels above and to the left of it and corrected by its residue (a
 * 4 x 4 transform each block), all read by a boolean (arithmetic) decoder.
 * A row of macroblocks is put together, then smoothed across its blocks'
 * edges (the loop filter), and given out; only a band of rows is kept:
 * eight luma rows (four of each chroma) wait for the next row's
 * smoothing, and the unsmoothed bottom row predicts the next.
 *
 * Lossless: the pixels are read whole (prefix codes, copies from earlier
 * pixels, a cache of recent colours), then the transforms are undone in
 * the reverse of their order.  A packed see-through layer is the same
 * thing with only green kept.
 *
 * Every length and number is the file's word and is checked against what
 * is there: chunks end inside the file, codes are whole prefix codes, a
 * copy never reaches before the first pixel or past the last, and nothing
 * is written but in the memory handed over.  Reading past a stream's end
 * reads zeros and is found at the next row: a damaged picture.
 *
 * Where this comes from.  Written for FLOPOS from RFC 6386 (lossy) and
 * RFC 9649 (lossless), but for one piece: the reader of a block's
 * coefficients (block() below, with its band and cat tables) follows
 * GetCoeffs and GetLargeValue in libwebp's src/dec/vp8_dec.c (Copyright
 * (c) 2010, Google Inc., under the BSD licence in
 * licenses/BSD-3-Clause-libwebp.txt), where the RFC walks a tree.  The
 * fixed tables in vp8tab.h are the RFCs' own.
 * ===========================================================================
 */
#include "webp.h"

typedef signed char s8;
typedef short s16;

#define R16(n) (((n) + 15) & ~(__typeof__(n))15)
#define POOL (64u << 10)                 /* the least room for a lossless picture's codes */

#include "vp8tab.h"

static u32 le16(const u8 *p) { return (u32)p[0] | (u32)p[1] << 8; }
static u32 le24(const u8 *p) { return le16(p) | (u32)p[2] << 16; }
static u32 le32(const u8 *p) { return le24(p) | (u32)p[3] << 24; }
static int is(const u8 *p, const char *t) { return p[0] == (u8)t[0] && p[1] == (u8)t[1] && p[2] == (u8)t[2] && p[3] == (u8)t[3]; }
static u32 sub(u32 n, int bits) { return (n + (1u << bits) - 1) >> bits; }
static int clip(int v) { return (unsigned)v > 255 ? (v < 0 ? 0 : 255) : v; }

/* The lossy reader's state, in the memory handed over (the app carries none of it). */
typedef struct {
    u8 norm[256];                        /* shifts to bring a range to 128 or more */
    s32 ty[256], vr[256], ug[256], vg[256], ub[256];   /* YUV to RGB, times 65536 */
    u32 mbw, mbh;
    int seg_map, skip_p, simple, np;
    u8 seg_p[3];
    int dq[4][6];                        /* each segment's steps: Y dc, ac; Y2 dc, ac; UV dc, ac */
    u8 lim[4][2][4];                     /* each segment, B_PRED or not: macroblock edge, subblock edge, interior, high variance; 0: none */
    u8 coef[4][8][3][11];
    struct Bd_ { const u8 *p, *end; u32 value, range; int bits, over; } hdr, part[8];
    s16 co[25 * 16];
    u8 ybuf[17 * 32], ubuf[9 * 32], vbuf[9 * 32];
} Lossy;
static Lossy *V;

/* ---- the file ------------------------------------------------------------ */
/* A frame's chunks from i to end: its see-through layer, then its pixels. */
static int frame(const u8 *d, u32 i, u32 end, WebpInfo *f)
{
    f->an = 0;
    while (i < end && end - i >= 8) {
        u32 sz = le32(d + i + 4), body = i + 8;
        if (sz > end - body) return 0;
        if (is(d + i, "ALPH")) { f->aat = body; f->an = sz; }
        else if (is(d + i, "VP8 ") || is(d + i, "VP8L")) { f->at = body; f->n = sz; f->lossless = d[i + 3] == 'L'; return 1; }
        i = body + sz + (sz & 1);
    }
    return 0;
}

int webp_info(const u8 *d, u32 n, WebpInfo *f)
{
    u32 end, cw = 0, ch = 0, bw, bh, ext = 0;
    if (n < 20 || !is(d, "RIFF") || !is(d + 8, "WEBP")) return 0;
    end = le32(d + 4);
    end = end > n - 8 ? n : end + 8;
    __builtin_memset(f, 0, sizeof *f);
    if (is(d + 12, "VP8X")) {
        u32 sz = le32(d + 16), i;
        if (sz < 10 || sz > end - 20) return 0;
        ext = 1;
        cw = le24(d + 24) + 1; ch = le24(d + 27) + 1;
        i = 20 + sz + (sz & 1);
        if (d[20] & 2) {                                     /* moving: its first frame */
            for (;;) {
                u32 s, b;
                if (i >= end || end - i < 8) return 0;
                s = le32(d + i + 4); b = i + 8;
                if (s > end - b) return 0;
                if (is(d + i, "ANMF")) {
                    if (s < 16) return 0;
                    f->fx = le24(d + b) * 2; f->fy = le24(d + b + 3) * 2;
                    if (!frame(d, b + 16, b + s, f)) return 0;
                    ext = 2;
                    bw = le24(d + b + 6) + 1; bh = le24(d + b + 9) + 1;
                    f->fw = bw; f->fh = bh;
                    break;
                }
                i = b + s + (s & 1);
            }
        } else if (!frame(d, i, end, f)) return 0;
    } else if (!frame(d, 12, end, f)) return 0;
    if (f->lossless) {
        u32 v;
        if (f->n < 5 || d[f->at] != 0x2F) return 0;
        v = le32(d + f->at + 1);
        if (v >> 29) return 0;                               /* version 0 only */
        bw = (v & 0x3FFF) + 1; bh = (v >> 14 & 0x3FFF) + 1;
        f->an = 0;                                           /* its own alpha */
    } else {
        const u8 *p = d + f->at;
        if (f->n < 10 || (p[0] & 1) || p[3] != 0x9D || p[4] != 1 || p[5] != 0x2A) return 0;   /* a key frame only */
        bw = le16(p + 6) & 0x3FFF; bh = le16(p + 8) & 0x3FFF;
        if (!bw || !bh) return 0;
        if (f->an && (d[f->aat] & 3) > 1) f->an = 0;         /* a layer packed some unknown way: none */
        f->packed = f->an && (d[f->aat] & 3);
    }
    if (ext == 2) { if (bw != f->fw || bh != f->fh) return 0; }
    else if (ext) { if (bw != cw || bh != ch) return 0; }
    else { cw = bw; ch = bh; }
    if ((u64)f->fx + bw > cw || (u64)f->fy + bh > ch) return 0;
    f->fw = bw; f->fh = bh; f->w = (int)cw; f->h = (int)ch;
    return 1;
}

/* The memory a lossless picture of w x h needs, codes apart. */
static u64 lossless_need(u64 w, u64 h)
{
    return R16(w * h * 4) + 3 * R16(((w + 3) >> 2) * ((h + 3) >> 2) * 4) + 2 * 1040 + POOL;
}

static u64 lossy_need(u64 w)
{
    u64 mbw = (w + 15) >> 4;
    return R16(mbw * 16 * 24) + 2 * R16(mbw * 8 * 12) + R16(mbw * 16 + 4) + 2 * R16(mbw * 8) + R16(mbw * 4)
         + R16(mbw * 2) + R16(mbw) + R16(sizeof(Lossy)) + 64;
}

u32 webp_need(const WebpInfo *f)
{
    u64 need = R16((u64)f->w * 3) + 16, w = f->fw, h = f->fh, l;
    if (f->lossless) need += lossless_need(w, h);
    else {
        l = lossy_need(w);
        if (f->an) {
            need += R16(w * h);
            if (f->packed && lossless_need(w, h) > l) l = lossless_need(w, h);   /* the layer is read first, in the same room */
        }
        need += l;
    }
    return need > 0x7FFFFFF0ull ? 0 : (u32)need;
}

/* ---- memory, and where the rows go ----------------------------------------- */
static u8 *M_at, *M_end;
static int M_short;                      /* more was wanted than there is   */

static void *take(u32 n)
{
    u32 room = (u32)(M_end - M_at);
    u8 *p = M_at;
    if (n > room || R16(n) > room) { M_short = 1; return 0; }
    M_at += R16(n);
    return p;
}

static struct {
    WebpRow row;
    void *ctx;
    const u8 *paper;
    u8 *line;
    u32 cw, ch, fx, fy, fw, y;
    void (*breathe)(void);
    u32 count;
} O;

static void breath(u32 n)                /* n more pixels unpacked */
{
    if ((O.count += n) >= 0x4000) { O.count = 0; if (O.breathe) O.breathe(); }
}

/* Canvas rows of paper up to y. */
static int paper_to(u32 y)
{
    u32 x;
    for (x = 0; x < O.cw; x++) { O.line[x * 3] = O.paper[0]; O.line[x * 3 + 1] = O.paper[1]; O.line[x * 3 + 2] = O.paper[2]; }
    while (O.y < y) if (O.row(O.ctx, (int)O.y++, O.line, (int)O.cw)) return 0;
    return 1;
}

static void over_paper(u8 *c, u32 a)
{
    int k;
    for (k = 0; k < 3; k++) {
        u32 v = c[k] * a + O.paper[k] * (255 - a) + 128;
        c[k] = (u8)((v + (v >> 8)) >> 8);
    }
}

/* The frame's next row, its pixels at line + fx * 3, out on the canvas. */
static int frame_row(void)
{
    u32 x;
    for (x = 0; x < O.fx; x++) __builtin_memcpy(O.line + x * 3, O.paper, 3);
    for (x = O.fx + O.fw; x < O.cw; x++) __builtin_memcpy(O.line + x * 3, O.paper, 3);
    return !O.row(O.ctx, (int)O.y++, O.line, (int)O.cw);
}

/* ======================================================================
 * Lossless (RFC 9649, section 3)
 * ====================================================================== */
typedef struct { const u8 *p, *end; u32 acc; int n, over; } Lb;   /* bits, first lowest */

static void lfill(Lb *b)
{
    while (b->n <= 24) {
        u32 c = 0;
        if (b->p < b->end) c = *b->p++; else b->over++;
        b->acc |= c << b->n;
        b->n += 8;
    }
}

static u32 lget(Lb *b, int k)            /* k: 0 to 24 */
{
    u32 v;
    if (b->n < k) lfill(b);
    v = b->acc & ((1u << k) - 1);
    b->acc >>= k; b->n -= k;
    return v;
}

static int lpast(const Lb *b) { return b->over * 8 > b->n; }   /* bits taken that the stream does not have */

/* A prefix code: a table read by the next `root` bits (an entry: symbol
 * << 8 | length, or a second table's place << 8 | 0x80 | its width), or
 * no table at all when it has one symbol, which takes no bits. */
typedef struct { u32 *tab; u16 one; u8 root; } Code;

static int lsym(Lb *b, const Code *c)
{
    u32 e;
    if (!c->tab) return c->one;
    if (b->n < 15) lfill(b);
    e = c->tab[b->acc & ((1u << c->root) - 1)];
    if (e & 0x80) {
        b->acc >>= c->root; b->n -= c->root;
        e = c->tab[(e >> 8) + (b->acc & ((1u << (e & 15)) - 1))];
    }
    b->acc >>= e & 15; b->n -= (int)(e & 15);
    return (int)(e >> 8);
}

static u32 rev(u32 v, int n)
{
    u32 r = 0;
    while (n--) { r = r << 1 | (v & 1); v >>= 1; }
    return r;
}

/* The canonical code for these lengths (0: not used), into `into` (128
 * entries, for codes of 7 bits at most) or taken from the memory.  It
 * must be whole: every string of bits begins exactly one code. */
static int build(Code *c, const u8 *len, u32 n, u32 *into)
{
    u32 cnt[16], next[16], nx[16], s, k = 0, one = 0, size, i, j, code = 0, *t;
    u8 wid[256];
    int left = 1, l, maxl = 0, root;
    __builtin_memset(cnt, 0, sizeof cnt);
    for (s = 0; s < n; s++) if (len[s]) { cnt[len[s]]++; k++; one = s; if (len[s] > maxl) maxl = len[s]; }
    if (!k) return 0;
    c->tab = 0; c->one = (u16)one; c->root = 0;
    if (k == 1) return 1;
    for (l = 1; l < 16; l++) if ((left = left * 2 - (int)cnt[l]) < 0) return 0;
    if (left) return 0;
    root = maxl < 8 ? maxl : 8;
    cnt[0] = 0;
    for (l = 1; l < 16; l++) { code = (code + cnt[l - 1]) << 1; next[l] = nx[l] = code; }
    size = 1u << root;
    __builtin_memset(wid, 0, sizeof wid);
    if (maxl > root) {
        u32 more = 0;
        for (s = 0; s < n; s++)
            if (len[s] > root) {
                u32 r = rev(nx[len[s]]++, len[s]) & (size - 1);
                if (len[s] - root > wid[r]) wid[r] = (u8)(len[s] - root);
            }
        for (i = 0; i < size; i++) if (wid[i]) more += 1u << wid[i];
        if (into || !(t = take((size + more) * 4))) return 0;
    } else if (!(t = into ? into : take(size * 4))) return 0;
    c->tab = t; c->root = (u8)root;
    for (i = 0, j = size; i < size; i++) if (wid[i]) { t[i] = j << 8 | 0x80 | wid[i]; j += 1u << wid[i]; }
    for (s = 0; s < n; s++) {
        u32 r;
        if (!(l = len[s])) continue;
        r = rev(next[l]++, l);
        if (l <= root) for (j = r; j < size; j += 1u << l) t[j] = s << 8 | (u32)l;
        else {
            u32 e = t[r & (size - 1)], base = e >> 8, w = e & 15, l2 = (u32)l - (u32)root;
            for (j = r >> root; j < (1u << w); j += 1u << l2) t[base + j] = s << 8 | l2;
        }
    }
    return 1;
}

/* A prefix code of n symbols from the stream; len: n bytes to use. */
static int read_code(Lb *b, Code *c, u32 n, u8 *len)
{
    __builtin_memset(len, 0, n);
    if (lget(b, 1)) {                                        /* one or two symbols */
        int two = (int)lget(b, 1);
        u32 s = lget(b, lget(b, 1) ? 8 : 1);
        if (s >= n) return 0;
        len[s] = 1;
        if (two) { if ((s = lget(b, 8)) >= n) return 0; len[s] = 1; }
    } else {
        static const u8 order[19] = { 17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
        u8 cl[19];
        u32 tab[128], i, k = 4 + lget(b, 4), max = n, s = 0;
        Code cc;
        int prev = 8;
        __builtin_memset(cl, 0, sizeof cl);
        for (i = 0; i < k; i++) cl[order[i]] = (u8)lget(b, 3);
        if (!build(&cc, cl, 19, tab)) return 0;
        if (lget(b, 1)) { int nb = 2 + 2 * (int)lget(b, 3); if ((max = 2 + lget(b, nb)) > n) return 0; }
        while (s < n && max--) {
            int v = lsym(b, &cc);
            if (v < 16) { len[s++] = (u8)v; if (v) prev = v; }
            else {
                u32 rep = v == 16 ? 3 + lget(b, 2) : v == 17 ? 3 + lget(b, 3) : 11 + lget(b, 7);
                u8 val = (u8)(v == 16 ? prev : 0);
                if (rep > n - s) return 0;
                while (rep--) len[s++] = val;
            }
        }
    }
    return build(c, len, n, 0);
}

static u32 lz(Lb *b, u32 p)              /* a length or distance from its prefix */
{
    u32 e;
    if (p < 4) return p + 1;
    e = (p - 2) >> 1;
    return ((2 + (p & 1)) << e) + lget(b, (int)e) + 1;
}

/* An entropy-coded image of xs x ys into dst; the main one (top) may vary
 * its codes from place to place.  What it takes of the memory it gives
 * back. */
static int image(Lb *b, u32 xs, u32 ys, int top, u32 *dst)
{
    static const u16 alpha[5] = { 280, 256, 256, 256, 40 };
    u8 *mark = M_at, *len;
    u32 cbits = 0, csize, ng = 1, pbits = 0, ew = 0, *emap = 0, *cache = 0, i, total = xs * ys, pos = 0, x = 0, y = 0, gm = 0;
    Code *gr, *g;
    int ok = 0, regroup = 0;
    if (lget(b, 1) && ((cbits = lget(b, 4)) < 1 || cbits > 11)) return 0;
    csize = cbits ? 1u << cbits : 0;
    if (top && lget(b, 1)) {                                 /* the codes by place: an image of their numbers */
        pbits = lget(b, 3) + 2;
        ew = sub(xs, (int)pbits);
        if (!(emap = take(ew * sub(ys, (int)pbits) * 4)) || !image(b, ew, sub(ys, (int)pbits), 0, emap)) goto out;
        ng = 0;
        for (i = 0; i < ew * sub(ys, (int)pbits); i++) if ((emap[i] >> 8 & 0xFFFF) >= ng) ng = (emap[i] >> 8 & 0xFFFF) + 1;
        gm = (1u << pbits) - 1;
    }
    if ((csize && !(cache = take(csize * 4))) || !(gr = take(ng * 5 * (u32)sizeof(Code))) || !(len = take(280 + csize))) goto out;
    if (cache) __builtin_memset(cache, 0, csize * 4);
    for (i = 0; i < ng * 5; i++)
        if (!read_code(b, gr + i, alpha[i % 5] + (i % 5 ? 0 : csize), len)) goto out;
    if (lpast(b)) goto out;
    g = gr;
    while (pos < total) {
        int s;
        if (emap && !(x & gm)) g = gr + 5 * (emap[(y >> pbits) * ew + (x >> pbits)] >> 8 & 0xFFFF);
        s = lsym(b, g);
        if (s < 256) {
            u32 p = (u32)s << 8 | (u32)lsym(b, g + 1) << 16;
            p |= (u32)lsym(b, g + 2) | (u32)lsym(b, g + 3) << 24;
            dst[pos++] = p;
            if (cache) cache[(0x1E35A7BDu * p) >> (32 - cbits)] = p;
            x++;
        } else if (s < 280) {                                /* a copy of earlier pixels */
            u32 n = lz(b, (u32)s - 256), d = lz(b, (u32)lsym(b, g + 4)), k;
            if (d <= 120) {
                int dd = (int)(dmap[d - 1] >> 4) * (int)xs + (int)(dmap[d - 1] & 15) - 7;
                d = dd < 1 ? 1 : (u32)dd;
            } else d -= 120;
            if (d > pos || n > total - pos) goto out;
            for (k = 0; k < n; k++, pos++) {
                u32 p = dst[pos - d];
                dst[pos] = p;
                if (cache) cache[(0x1E35A7BDu * p) >> (32 - cbits)] = p;
            }
            x += n;
            regroup = 1;
        } else dst[pos++] = cache[s - 280], x++;             /* a recent colour (put back where it was) */
        while (x >= xs) {
            x -= xs; y++;
            breath(xs);
            if (lpast(b)) goto out;
        }
        if (regroup && emap && pos < total) g = gr + 5 * (emap[(y >> pbits) * ew + (x >> pbits)] >> 8 & 0xFFFF);
        regroup = 0;
    }
    ok = !lpast(b);
out:
    M_at = mark;
    return ok;
}

static u32 add(u32 a, u32 b)             /* each byte apart */
{
    return (((a & 0xFF00FF00u) + (b & 0xFF00FF00u)) & 0xFF00FF00u) | (((a & 0x00FF00FFu) + (b & 0x00FF00FFu)) & 0x00FF00FFu);
}
static u32 avg(u32 a, u32 b) { return (((a ^ b) & 0xFEFEFEFEu) >> 1) + (a & b); }

static u32 predict(int mode, u32 L, u32 T, u32 TR, u32 TL)
{
    u32 r = 0;
    int k, sh;
    switch (mode) {
    case 1: return L;
    case 2: return T;
    case 3: return TR;
    case 4: return TL;
    case 5: return avg(avg(L, TR), T);
    case 6: return avg(L, TL);
    case 7: return avg(L, T);
    case 8: return avg(TL, T);
    case 9: return avg(T, TR);
    case 10: return avg(avg(L, TL), avg(T, TR));
    case 11: {
        int pl = 0, pt = 0;
        for (sh = 0; sh < 32; sh += 8) {
            int l = (int)(L >> sh & 255), t = (int)(T >> sh & 255), tl = (int)(TL >> sh & 255);
            pl += t > tl ? t - tl : tl - t;
            pt += l > tl ? l - tl : tl - l;
        }
        return pl < pt ? L : T;
    }
    case 12:
        for (sh = 0; sh < 32; sh += 8)
            r |= (u32)clip((int)(L >> sh & 255) + (int)(T >> sh & 255) - (int)(TL >> sh & 255)) << sh;
        return r;
    case 13: {
        u32 a = avg(L, T);
        for (sh = 0; sh < 32; sh += 8) {
            k = (int)(a >> sh & 255);
            r |= (u32)clip(k + (k - (int)(TL >> sh & 255)) / 2) << sh;
        }
        return r;
    }
    default: return 0xFF000000u;
    }
}

typedef struct { int type, bits; u32 xs; u32 *data; } Tf;

/* A transform undone over the whole image, w = its width as read. */
static void undo(const Tf *t, u32 *px, u32 h)
{
    u32 w = t->xs, x, y, tw = sub(w, t->bits);
    if (t->type == 2) {                                      /* green added back to red and blue */
        for (x = 0; x < w * h; x++) { u32 p = px[x], g = p >> 8 & 255; px[x] = (p & 0xFF00FF00u) | (((p & 0x00FF00FFu) + (g << 16 | g)) & 0x00FF00FFu); }
    } else if (t->type == 3) {                               /* colours from the table; packed ones unpacked, from the end back */
        int bits = t->bits, bpp = 8 >> bits;
        u32 pw = sub(w, bits), m = (1u << bpp) - 1, i = w * h;
        for (y = h; y-- > 0; ) {
            for (x = w; x-- > 0; ) {
                u32 v = px[y * pw + (x >> bits)] >> 8 & 255;
                px[--i] = t->data[(v >> ((x & ((1u << bits) - 1)) * (u32)bpp)) & (bits ? m : 255)];
            }
            breath(w);
        }
    } else if (t->type == 0) {                               /* each pixel from its neighbours */
        for (y = 0; y < h; y++) {
            u32 *r = px + y * w;
            const u32 *m = t->data + (y >> t->bits) * tw, *up = r - w;
            if (!y) {
                r[0] = add(r[0], 0xFF000000u);
                for (x = 1; x < w; x++) r[x] = add(r[x], r[x - 1]);
                continue;
            }
            r[0] = add(r[0], up[0]);
            for (x = 1; x < w; x++)
                r[x] = add(r[x], predict((int)(m[x >> t->bits] >> 8 & 15), r[x - 1], up[x], up[x + 1], up[x - 1]));
            breath(w);
        }
    } else {                                                 /* red and blue from green, blue from red */
        for (y = 0; y < h; y++) {
            u32 *r = px + y * w;
            const u32 *m = t->data + (y >> t->bits) * tw;
            for (x = 0; x < w; x++) {
                u32 p = r[x], e = m[x >> t->bits];
                int g = (s8)(p >> 8), red = (int)(p >> 16 & 255), blue = (int)(p & 255);
                red = (red + (((s8)e * g) >> 5)) & 255;
                blue = (blue + (((s8)(e >> 8) * g) >> 5)) & 255;
                blue = (blue + (((s8)(e >> 16) * (s8)red) >> 5)) & 255;
                r[x] = (p & 0xFF00FF00u) | (u32)red << 16 | (u32)blue;
            }
            breath(w);
        }
    }
}

/* A lossless image-stream of w x h into px (w * h words): transforms,
 * the pixels, the transforms undone. */
static int lossless(Lb *b, u32 w, u32 h, u32 *px)
{
    Tf t[4];
    int nt = 0, seen = 0, i;
    u32 xs = w;
    while (lget(b, 1)) {
        Tf *T = &t[nt];
        int type = (int)lget(b, 2);
        if (seen >> type & 1) return 0;                      /* each once at most: four at most */
        seen |= 1 << type; nt++;
        T->type = type; T->xs = xs; T->bits = 0; T->data = 0;
        if (type < 2) {
            T->bits = (int)lget(b, 3) + 2;
            if (!(T->data = take(sub(xs, T->bits) * sub(h, T->bits) * 4)) || !image(b, sub(xs, T->bits), sub(h, T->bits), 0, T->data)) return 0;
        } else if (type == 3) {
            u32 n = lget(b, 8) + 1, k;
            if (!(T->data = take(256 * 4))) return 0;
            __builtin_memset(T->data, 0, 256 * 4);
            if (!image(b, n, 1, 0, T->data)) return 0;
            for (k = 1; k < n; k++) T->data[k] = add(T->data[k], T->data[k - 1]);
            T->bits = n > 16 ? 0 : n > 4 ? 1 : n > 2 ? 2 : 3;
            xs = sub(xs, T->bits);
        }
    }
    if (!image(b, xs, h, 1, px)) return 0;
    for (i = nt - 1; i >= 0; i--) undo(&t[i], px, h);
    return 1;
}

static int do_lossless(const u8 *d, const WebpInfo *f)
{
    Lb b;
    u32 *px, x, y;
    b.p = d + f->at + 5; b.end = d + f->at + f->n; b.acc = 0; b.n = 0; b.over = 0;
    if (!(px = take(f->fw * f->fh * 4)) || !lossless(&b, f->fw, f->fh, px)) return 0;
    for (y = 0; y < f->fh; y++) {
        u8 *o = O.line + O.fx * 3;
        const u32 *r = px + y * f->fw;
        for (x = 0; x < f->fw; x++, o += 3) {
            u32 p = r[x];
            o[0] = (u8)(p >> 16); o[1] = (u8)(p >> 8); o[2] = (u8)p;
            if (p >> 24 != 255) over_paper(o, p >> 24);
        }
        if (!frame_row()) return 0;
    }
    return 1;
}

/* The see-through layer of a lossy frame into a (w x h bytes). */
static int layer(const u8 *d, const WebpInfo *f, u8 *a)
{
    const u8 *p = d + f->aat;
    u32 w = f->fw, h = f->fh, x, y, n = w * h;
    int filt = p[0] >> 2 & 3;
    if (!(p[0] & 3)) {
        if (f->an - 1 < n) return 0;
        __builtin_memcpy(a, p + 1, n);
    } else {
        u8 *mark = M_at;
        u32 *px, i;
        Lb b;
        b.p = p + 1; b.end = p + f->an; b.acc = 0; b.n = 0; b.over = 0;
        if (!(px = take(n * 4)) || !lossless(&b, w, h, px)) return 0;
        for (i = 0; i < n; i++) a[i] = (u8)(px[i] >> 8);
        M_at = mark;
    }
    if (filt)
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++) {
                u8 *q = a + y * w + x;
                int pr;
                if (!y) pr = x ? q[-1] : 0;
                else if (!x) pr = q[-(int)w];
                else pr = filt == 1 ? q[-1] : filt == 2 ? q[-(int)w] : clip(q[-1] + q[-(int)w] - q[-(int)w - 1]);
                *q = (u8)(*q + pr);
            }
    return 1;
}

/* ======================================================================
 * Lossy (RFC 6386): key frames
 * ====================================================================== */
typedef struct Bd_ Bd;


static void bfill(Bd *b)
{
    while (b->bits < 16) {
        u32 c = 0;
        if (b->p < b->end) c = *b->p++; else b->over++;
        b->value = b->value << 8 | c;
        b->bits += 8;
    }
}

static void binit(Bd *b, const u8 *p, u32 n)
{
    b->p = p; b->end = p + n; b->value = 0; b->range = 255; b->bits = -8; b->over = 0;
    bfill(b);
}

static inline int bget(Bd *b, u32 prob)
{
    u32 split = 1 + (((b->range - 1) * prob) >> 8), bs;
    int bit;
    if (b->bits < 0) bfill(b);
    bs = split << b->bits;
    if (b->value >= bs) { b->range -= split; b->value -= bs; bit = 1; }
    else { b->range = split; bit = 0; }
    if (b->range < 128) { int s = V->norm[b->range]; b->range <<= s; b->bits -= s; }
    return bit;
}

static u32 blit(Bd *b, int n) { u32 v = 0; while (n--) v = v << 1 | (u32)bget(b, 128); return v; }
static int bsigned(Bd *b, int n) { int v = (int)blit(b, n); return bget(b, 128) ? -v : v; }
static int bmaybe(Bd *b, int n) { return bget(b, 128) ? bsigned(b, n) : 0; }

/* Read a tree: tree[i], tree[i + 1] are where a 0 and a 1 lead; a leaf is minus its value. */
static int tree(Bd *b, const s8 *t, const u8 *p)
{
    int i = 0;
    while ((i = t[i + bget(b, p[i >> 1])]) > 0) { }
    return -i;
}

enum { DC, VP, HP, TM, BP };             /* the 16 x 16 modes, and subblocks of their own */
#define BPS 32                           /* the macroblock's work rows      */

static void tables(void)
{
    int i;
    for (i = 1; i < 256; i++) { int s = 0; while ((i << s) < 128) s++; V->norm[i] = (u8)s; }
    for (i = 0; i < 256; i++) {
        V->ty[i] = (i - 16) * 76309; V->vr[i] = (i - 128) * 104597; V->ug[i] = (i - 128) * 25675;
        V->vg[i] = (i - 128) * 53279; V->ub[i] = (i - 128) * 132201;
    }
}

static int qclip(int q) { return q < 0 ? 0 : q > 127 ? 127 : q; }

/* The frame header: segments, the loop filter, partitions, steps, probabilities. */
static int header(const u8 *p, u32 n)
{
    Bd *b = &V->hdr;
    u32 first = le24(p) >> 5, at, left, i, j;
    int seg_on, seg_abs = 0, sq[4] = { 0 }, sl[4] = { 0 }, ref0 = 0, mode0 = 0, deltas = 0, level, sharp, q, dl[5], s, k;
    if (((p[0] >> 1) & 7) > 3 || first > n - 10) return 0;
    binit(b, p + 10, first);
    blit(b, 2);                                              /* colour space, clamping: always clamped here */
    if ((seg_on = bget(b, 128))) {
        V->seg_map = bget(b, 128);
        if (bget(b, 128)) {
            seg_abs = bget(b, 128);
            for (i = 0; i < 4; i++) sq[i] = bmaybe(b, 7);
            for (i = 0; i < 4; i++) sl[i] = bmaybe(b, 6);
        }
        if (V->seg_map) for (i = 0; i < 3; i++) V->seg_p[i] = (u8)(bget(b, 128) ? blit(b, 8) : 255);
    } else V->seg_map = 0;
    V->simple = bget(b, 128);
    level = (int)blit(b, 6); sharp = (int)blit(b, 3);
    if (bget(b, 128)) {
        deltas = 1;
        if (bget(b, 128)) {
            int r[4], m[4];
            for (i = 0; i < 4; i++) r[i] = bmaybe(b, 6);
            for (i = 0; i < 4; i++) m[i] = bmaybe(b, 6);
            ref0 = r[0]; mode0 = m[0];                       /* a key frame's: intra, and B_PRED */
        }
    }
    V->np = 1 << blit(b, 2);
    q = (int)blit(b, 7);
    for (i = 0; i < 5; i++) dl[i] = bmaybe(b, 4);
    bget(b, 128);                                            /* keep the probabilities: there is one frame */
    __builtin_memcpy(V->coef, coef_default, sizeof V->coef);
    for (i = 0; i < sizeof V->coef; i++) if (bget(b, coef_update[i])) (&V->coef[0][0][0][0])[i] = (u8)blit(b, 8);
    V->skip_p = bget(b, 128) ? (int)blit(b, 8) : -1;
    /* The token partitions: their sizes, then them; the last takes the rest. */
    at = 10 + first; left = n - at;
    if (left < 3 * (u32)(V->np - 1)) return 0;
    j = at + 3 * (u32)(V->np - 1); left -= 3 * (u32)(V->np - 1);
    for (i = 0; i < (u32)V->np; i++) {
        u32 sz = i + 1 < (u32)V->np ? le24(p + at + 3 * i) : left;
        if (sz > left) sz = left;
        binit(&V->part[i], p + j, sz);
        j += sz; left -= sz;
    }
    for (s = 0; s < 4; s++) {
        int qi = seg_on ? (seg_abs ? sq[s] : q + sq[s]) : q, base = seg_on ? (seg_abs ? sl[s] : level + sl[s]) : level;
        int *d = V->dq[s];
        d[0] = q_dc[qclip(qi + dl[0])]; d[1] = q_ac[qclip(qi)];
        d[2] = q_dc[qclip(qi + dl[1])] * 2; d[3] = q_ac[qclip(qi + dl[2])] * 155 / 100;
        if (d[3] < 8) d[3] = 8;
        d[4] = q_dc[qclip(qi + dl[3])]; d[5] = q_ac[qclip(qi + dl[4])];
        if (d[4] > 132) d[4] = 132;
        for (k = 0; k < 2; k++) {
            int lv = base + (deltas ? ref0 + (k ? mode0 : 0) : 0), il;
            u8 *L = V->lim[s][k];
            lv = lv < 0 ? 0 : lv > 63 ? 63 : lv;
            L[0] = 0;
            if (!lv || !level) continue;                     /* no filter: not at all if the frame says 0 */
            il = lv;
            if (sharp) { il >>= sharp > 4 ? 2 : 1; if (il > 9 - sharp) il = 9 - sharp; }
            if (il < 1) il = 1;
            L[0] = (u8)(2 * lv + il + 4); L[1] = (u8)(2 * lv + il); L[2] = (u8)il;
            L[3] = (u8)(lv >= 40 ? 2 : lv >= 15 ? 1 : 0);
        }
    }
    return 1;
}

/* ---- coefficients ---------------------------------------------------------- */
static const u8 zz[16] = { 0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15 };
static const u8 band[17] = { 0, 1, 2, 3, 6, 4, 5, 6, 6, 6, 6, 6, 6, 6, 6, 7, 0 };
static const u8 cat3[] = { 173, 148, 140, 0 }, cat4[] = { 176, 155, 140, 135, 0 }, cat5[] = { 180, 157, 141, 134, 130, 0 },
                cat6[] = { 254, 254, 243, 230, 196, 177, 153, 140, 133, 130, 129, 0 };

/* One block's coefficients from position `first`, times their steps (dq:
 * dc, ac), into out.  0 if it ended at once; else 1, and 2 if any but the
 * first came.  The unrolled reading follows libwebp's GetCoeffs (see the
 * top of the file). */
static int block(Bd *b, int type, int ctx, const int *dq, s16 *out, int c)
{
    const u8 *p = V->coef[type][band[c]][ctx];
    int r = 0;
    while (c < 16) {
        int v;
        if (!bget(b, p[0])) return r;                        /* the end */
        r |= 1;
        while (!bget(b, p[1])) {                             /* a zero */
            if (++c == 16) return r;
            p = V->coef[type][band[c]][0];
        }
        if (!bget(b, p[2])) { v = 1; ctx = 1; }
        else {
            if (!bget(b, p[3])) v = !bget(b, p[4]) ? 2 : 3 + bget(b, p[5]);
            else if (!bget(b, p[6])) {
                if (!bget(b, p[7])) v = 5 + bget(b, 159);
                else { v = 7 + 2 * bget(b, 165); v += bget(b, 145); }
            } else {
                const u8 *e;
                int base;
                if (!bget(b, p[8])) { if (!bget(b, p[9])) e = cat3, base = 11; else e = cat4, base = 19; }
                else if (!bget(b, p[10])) e = cat5, base = 35;
                else e = cat6, base = 67;
                for (v = 0; *e; e++) v = v * 2 + bget(b, *e);
                v += base;
            }
            ctx = 2;
        }
        if (bget(b, 128)) v = -v;
        out[zz[c]] = (s16)(v * dq[c > 0]);
        if (c) r |= 2;
        p = V->coef[type][band[++c]][ctx];
    }
    return r;
}

/* ---- the inverse transforms, added to the prediction ---------------------- */
static void idct_add(const s16 *in, u8 *d)
{
    s16 t[16];
    int i;
    for (i = 0; i < 4; i++) {
        int a = in[i] + in[8 + i], b = in[i] - in[8 + i];
        int c = ((in[4 + i] * 35468) >> 16) - (in[12 + i] + ((in[12 + i] * 20091) >> 16));
        int e = in[4 + i] + ((in[4 + i] * 20091) >> 16) + ((in[12 + i] * 35468) >> 16);
        t[i] = (s16)(a + e); t[12 + i] = (s16)(a - e); t[4 + i] = (s16)(b + c); t[8 + i] = (s16)(b - c);
    }
    for (i = 0; i < 4; i++, d += BPS) {
        const s16 *r = t + 4 * i;
        int a = r[0] + r[2], b = r[0] - r[2];
        int c = ((r[1] * 35468) >> 16) - (r[3] + ((r[3] * 20091) >> 16));
        int e = r[1] + ((r[1] * 20091) >> 16) + ((r[3] * 35468) >> 16);
        d[0] = (u8)clip(d[0] + ((a + e + 4) >> 3)); d[3] = (u8)clip(d[3] + ((a - e + 4) >> 3));
        d[1] = (u8)clip(d[1] + ((b + c + 4) >> 3)); d[2] = (u8)clip(d[2] + ((b - c + 4) >> 3));
    }
}

static void residue(const s16 *in, u8 *d, int ac)
{
    int k, j, v = (in[0] + 4) >> 3;
    if (ac) { idct_add(in, d); return; }
    if (v) for (k = 0; k < 4; k++, d += BPS) for (j = 0; j < 4; j++) d[j] = (u8)clip(d[j] + v);
}

static void wht(const s16 *in, s16 *out)  /* out: each Y block's first coefficient */
{
    int t[16], i;
    for (i = 0; i < 4; i++) {
        int a = in[i] + in[12 + i], b = in[4 + i] + in[8 + i], c = in[4 + i] - in[8 + i], d = in[i] - in[12 + i];
        t[i] = a + b; t[4 + i] = c + d; t[8 + i] = a - b; t[12 + i] = d - c;
    }
    for (i = 0; i < 4; i++) {
        const int *r = t + 4 * i;
        int a = r[0] + r[3], b = r[1] + r[2], c = r[1] - r[2], d = r[0] - r[3];
        out[(4 * i) * 16] = (s16)((a + b + 3) >> 3); out[(4 * i + 1) * 16] = (s16)((c + d + 3) >> 3);
        out[(4 * i + 2) * 16] = (s16)((a - b + 3) >> 3); out[(4 * i + 3) * 16] = (s16)((d - c + 3) >> 3);
    }
}

/* ---- prediction, in the macroblock's work rows ----------------------------- */
/* A 16 x 16 or 8 x 8 block (n) from the row above and the column left. */
static void pred_block(u8 *d, int mode, int n, int top, int left)
{
    int r, c, v = 0, sh = n == 16 ? 3 : 2;
    const u8 *a = d - BPS;
    for (r = 0; r < n; r++) {
        u8 *o = d + r * BPS;
        for (c = 0; c < n; c++) {
            if (mode == VP) o[c] = a[c];
            else if (mode == HP) o[c] = o[-1];
            else if (mode == TM) o[c] = (u8)clip(o[-1] + a[c] - a[-1]);
        }
    }
    if (mode != DC) return;
    if (top) for (c = 0; c < n; c++) v += a[c];
    if (left) for (r = 0; r < n; r++) v += d[r * BPS - 1];
    if (top || left) { sh += top + left; v = (v + (1 << (sh - 1))) >> sh; } else v = 128;
    for (r = 0; r < n; r++) __builtin_memset(d + r * BPS, v, (u32)n);
}

#define A3(x, y, z) ((u8)(((x) + 2 * (y) + (z) + 2) >> 2))
#define A2(x, y) ((u8)(((x) + (y) + 1) >> 1))
#define B(r, c) d[(r) * BPS + (c)]

/* A 4 x 4 subblock, its ten modes (RFC 6386, 12.3). */
static void pred_sub(u8 *d, int mode)
{
    const u8 *A = d - BPS;
    u8 L[4], E[9];
    int r, c, v;
    for (r = 0; r < 4; r++) L[r] = d[r * BPS - 1];
    E[0] = L[3]; E[1] = L[2]; E[2] = L[1]; E[3] = L[0]; E[4] = A[-1];
    E[5] = A[0]; E[6] = A[1]; E[7] = A[2]; E[8] = A[3];
    switch (mode) {
    case 0:
        for (v = 4, r = 0; r < 4; r++) v += A[r] + L[r];
        for (r = 0; r < 4; r++) __builtin_memset(d + r * BPS, v >> 3, 4);
        break;
    case 1: for (r = 0; r < 4; r++) for (c = 0; c < 4; c++) B(r, c) = (u8)clip(L[r] + A[c] - A[-1]); break;
    case 2: for (c = 0; c < 4; c++) B(0, c) = B(1, c) = B(2, c) = B(3, c) = A3(A[c - 1], A[c], A[c + 1]); break;
    case 3:
        for (r = 0; r < 4; r++) {
            v = r == 3 ? A3(L[2], L[3], L[3]) : A3(r ? L[r - 1] : A[-1], L[r], L[r + 1]);
            __builtin_memset(d + r * BPS, v, 4);
        }
        break;
    case 4:                                                  /* down and left */
        for (r = 0; r < 4; r++) for (c = 0; c < 4; c++)
            B(r, c) = r + c < 6 ? A3(A[r + c], A[r + c + 1], A[r + c + 2]) : A3(A[6], A[7], A[7]);
        break;
    case 5:                                                  /* down and right */
        for (r = 0; r < 4; r++) for (c = 0; c < 4; c++) B(r, c) = A3(E[3 + c - r], E[4 + c - r], E[5 + c - r]);
        break;
    case 6:                                                  /* vertical, right */
        B(3, 0) = A3(E[1], E[2], E[3]); B(2, 0) = A3(E[2], E[3], E[4]);
        B(3, 1) = B(1, 0) = A3(E[3], E[4], E[5]); B(2, 1) = B(0, 0) = A2(E[4], E[5]);
        B(3, 2) = B(1, 1) = A3(E[4], E[5], E[6]); B(2, 2) = B(0, 1) = A2(E[5], E[6]);
        B(3, 3) = B(1, 2) = A3(E[5], E[6], E[7]); B(2, 3) = B(0, 2) = A2(E[6], E[7]);
        B(1, 3) = A3(E[6], E[7], E[8]); B(0, 3) = A2(E[7], E[8]);
        break;
    case 7:                                                  /* vertical, left */
        B(0, 0) = A2(A[0], A[1]); B(1, 0) = A3(A[0], A[1], A[2]);
        B(2, 0) = B(0, 1) = A2(A[1], A[2]); B(1, 1) = B(3, 0) = A3(A[1], A[2], A[3]);
        B(2, 1) = B(0, 2) = A2(A[2], A[3]); B(3, 1) = B(1, 2) = A3(A[2], A[3], A[4]);
        B(2, 2) = B(0, 3) = A2(A[3], A[4]); B(3, 2) = B(1, 3) = A3(A[3], A[4], A[5]);
        B(2, 3) = A3(A[4], A[5], A[6]); B(3, 3) = A3(A[5], A[6], A[7]);
        break;
    case 8:                                                  /* horizontal, down */
        B(3, 0) = A2(E[0], E[1]); B(3, 1) = A3(E[0], E[1], E[2]);
        B(2, 0) = B(3, 2) = A2(E[1], E[2]); B(2, 1) = B(3, 3) = A3(E[1], E[2], E[3]);
        B(2, 2) = B(1, 0) = A2(E[2], E[3]); B(2, 3) = B(1, 1) = A3(E[2], E[3], E[4]);
        B(1, 2) = B(0, 0) = A2(E[3], E[4]); B(1, 3) = B(0, 1) = A3(E[3], E[4], E[5]);
        B(0, 2) = A3(E[4], E[5], E[6]); B(0, 3) = A3(E[5], E[6], E[7]);
        break;
    default:                                                 /* horizontal, up */
        B(0, 0) = A2(L[0], L[1]); B(0, 1) = A3(L[0], L[1], L[2]);
        B(0, 2) = B(1, 0) = A2(L[1], L[2]); B(0, 3) = B(1, 1) = A3(L[1], L[2], L[3]);
        B(1, 2) = B(2, 0) = A2(L[2], L[3]); B(1, 3) = B(2, 1) = A3(L[2], L[3], L[3]);
        B(2, 2) = B(2, 3) = B(3, 0) = B(3, 1) = B(3, 2) = B(3, 3) = L[3];
        break;
    }
}

/* ---- the loop filter ------------------------------------------------------- */
static int c8(int v) { return v < -128 ? -128 : v > 127 ? 127 : v; }
static int ab(int v) { return v < 0 ? -v : v; }
#define S2U(v) ((u8)(c8(v) + 128))

/* The common step: p0 and q0 brought together; p at q0, s across the edge. */
static int common(u8 *p, int s, int outer)
{
    int p1 = p[-2 * s] - 128, p0 = p[-s] - 128, q0 = p[0] - 128, q1 = p[s] - 128;
    int a = c8((outer ? c8(p1 - q1) : 0) + 3 * (q0 - p0)), b = c8(a + 3) >> 3;
    a = c8(a + 4) >> 3;
    p[0] = S2U(q0 - a); p[-s] = S2U(p0 + b);
    return a;
}

/* n segments along an edge (t: the step along it), p at the first q0. */
static void fsimple(u8 *p, int s, int t, int n, int lim)
{
    for (; n--; p += t)
        if (ab(p[-s] - p[0]) * 2 + (ab(p[-2 * s] - p[s]) >> 1) <= lim) common(p, s, 1);
}

static void fnormal(u8 *p, int s, int t, int n, const u8 *L, int mb)
{
    int E = L[mb ? 0 : 1], I = L[2], H = L[3];
    for (; n--; p += t) {
        int p3 = p[-4 * s], p2 = p[-3 * s], p1 = p[-2 * s], p0 = p[-s], q0 = p[0], q1 = p[s], q2 = p[2 * s], q3 = p[3 * s], hv;
        if (ab(p0 - q0) * 2 + (ab(p1 - q1) >> 1) > E || ab(p3 - p2) > I || ab(p2 - p1) > I || ab(p1 - p0) > I
            || ab(q3 - q2) > I || ab(q2 - q1) > I || ab(q1 - q0) > I) continue;
        hv = ab(p1 - p0) > H || ab(q1 - q0) > H;
        if (mb && !hv) {
            int w = c8(c8(p1 - q1) + 3 * (q0 - p0)), a;
            a = c8((27 * w + 63) >> 7); p[0] = S2U(q0 - 128 - a); p[-s] = S2U(p0 - 128 + a);
            a = c8((18 * w + 63) >> 7); p[s] = S2U(q1 - 128 - a); p[-2 * s] = S2U(p1 - 128 + a);
            a = c8((9 * w + 63) >> 7); p[2 * s] = S2U(q2 - 128 - a); p[-3 * s] = S2U(p2 - 128 + a);
        } else if (mb) common(p, s, 1);
        else {
            int a = (common(p, s, hv) + 1) >> 1;
            if (!hv) { p[s] = S2U(q1 - 128 - a); p[-2 * s] = S2U(p1 - 128 + a); }
        }
    }
}

/* One plane's macroblock (n: 16 or 8) at p, its edges in the order the
 * specification gives: left, inside upright, top, inside across. */
static void filter_mb(u8 *p, int st, int n, const u8 *L, int left, int top, int inner)
{
    int k;
    if (V->simple) {
        if (left) fsimple(p, 1, st, n, L[0]);
        if (inner) for (k = 4; k < n; k += 4) fsimple(p + k, 1, st, n, L[1]);
        if (top) fsimple(p, st, 1, n, L[0]);
        if (inner) for (k = 4; k < n; k += 4) fsimple(p + k * st, st, 1, n, L[1]);
        return;
    }
    if (left) fnormal(p, 1, st, n, L, 1);
    if (inner) for (k = 4; k < n; k += 4) fnormal(p + k, 1, st, n, L, 0);
    if (top) fnormal(p, st, 1, n, L, 1);
    if (inner) for (k = 4; k < n; k += 4) fnormal(p + k * st, st, 1, n, L, 0);
}

/* ---- the frame ---------------------------------------------------------------- */
static int do_lossy(const u8 *d, const WebpInfo *f, const u8 *alpha)
{
    static const s8 ymodes[8] = { -BP, 2, 4, 6, -DC, -VP, -HP, -TM }, uvmodes[6] = { -DC, 2, -VP, 4, -HP, -TM };
    static const s8 bmodes[18] = { 0, 2, -1, 4, -2, 6, 8, 12, -3, 10, -5, -6, -4, 14, -7, 16, -8, -9 };
    static const u8 yp[4] = { 145, 156, 163, 128 }, uvp[3] = { 142, 114, 183 };
    static const u8 sub_of[4] = { 0, 2, 3, 1 };              /* a 16 x 16 mode as subblocks see it */
    const u8 *p = d + f->at;
    u32 mbw = (f->fw + 15) >> 4, mbh = (f->fh + 15) >> 4, ys = mbw * 16, cs = mbw * 8, mx, my, x, r;
    u8 *by, *bu, *bv, *ty, *tu, *tv, *tmodes, *fi;
    u16 *tnz;
    if (!(V = take(sizeof *V))) return 0;
    tables();
    if (!header(p, f->n)) return 0;
    V->mbw = mbw; V->mbh = mbh;
    if (!(by = take(ys * 24)) || !(bu = take(cs * 12)) || !(bv = take(cs * 12)) || !(ty = take(ys + 4)) || !(tu = take(cs))
        || !(tv = take(cs)) || !(tmodes = take(mbw * 4)) || !(tnz = take(mbw * 2)) || !(fi = take(mbw))) return 0;
    __builtin_memset(tmodes, 0, mbw * 4);
    __builtin_memset(tnz, 0, mbw * 2);
    for (my = 0; my < mbh; my++) {
        u8 lmodes[4] = { 0, 0, 0, 0 };
        u16 lnz = 0;
        Bd *tb = &V->part[my & (u32)(V->np - 1)];
        for (mx = 0; mx < mbw; mx++) {
            Bd *h = &V->hdr;
            u8 *Y = V->ybuf + BPS + 8, *U = V->ubuf + BPS + 8, *W = V->vbuf + BPS + 8, modes[16];
            int seg = 0, skip = 0, ym, uvm, i, k, acs = 0, any = 0;
            u16 nz = tnz[mx];
            const int *q;
            if (V->seg_map) seg = !bget(h, V->seg_p[0]) ? bget(h, V->seg_p[1]) : 2 + bget(h, V->seg_p[2]);
            if (V->skip_p >= 0) skip = bget(h, (u32)V->skip_p);
            ym = tree(h, ymodes, yp);
            if (ym == BP)
                for (i = 0; i < 16; i++) {
                    int above = i < 4 ? tmodes[mx * 4 + i] : modes[i - 4], lf = i & 3 ? modes[i - 1] : lmodes[i >> 2];
                    modes[i] = (u8)tree(h, bmodes, kf_bmode + (above * 10 + lf) * 9);
                }
            else __builtin_memset(modes, sub_of[ym], 16);
            for (i = 0; i < 4; i++) { tmodes[mx * 4 + i] = modes[12 + i]; lmodes[i] = modes[i * 4 + 3]; }
            uvm = tree(h, uvmodes, uvp);
            /* The residue. */
            q = V->dq[seg];
            if (!skip) {
                int first = 0, type = 3;
                __builtin_memset(V->co, 0, sizeof V->co);
                if (ym != BP) {
                    int got = block(tb, 1, (nz >> 8 & 1) + (lnz >> 8 & 1), q + 2, V->co + 384, 0) & 1;
                    any |= got;
                    nz = (u16)((nz & ~0x100) | got << 8); lnz = (u16)((lnz & ~0x100) | got << 8);
                    wht(V->co + 384, V->co);
                    first = 1; type = 0;
                }
                for (i = 0; i < 16; i++) {
                    int bx = i & 3, byy = i >> 2;
                    int got = block(tb, type, (nz >> bx & 1) + (lnz >> byy & 1), q, V->co + i * 16, first);
                    nz = (u16)((nz & ~(1u << bx)) | (got & 1) << bx); lnz = (u16)((lnz & ~(1u << byy)) | (got & 1) << byy);
                    acs |= (got >> 1) << i;
                    any |= got;
                }
                for (i = 16; i < 24; i++) {                  /* U then V, 2 x 2 each */
                    int bx = 4 + (i >= 20) * 2 + (i & 1), byy = 4 + (i >= 20) * 2 + ((i >> 1) & 1);
                    int got = block(tb, 2, (nz >> bx & 1) + (lnz >> byy & 1), q + 4, V->co + i * 16, 0);
                    nz = (u16)((nz & ~(1u << bx)) | (got & 1) << bx); lnz = (u16)((lnz & ~(1u << byy)) | (got & 1) << byy);
                    acs |= (got >> 1) << i;
                    any |= got;
                }
            } else {
                nz &= ym == BP ? 0x100 : 0; lnz &= ym == BP ? 0x100 : 0;
            }
            tnz[mx] = nz;
            fi[mx] = (u8)(seg * 2 + (ym == BP) + ((ym == BP || (any & 1)) << 3));
            /* The edges of the work rows: left, then above (with above-right). */
            for (k = 0; k < 16; k++) Y[k * BPS - 1] = mx ? Y[k * BPS + 15] : 129;
            for (k = 0; k < 8; k++) { U[k * BPS - 1] = mx ? U[k * BPS + 7] : 129; W[k * BPS - 1] = mx ? W[k * BPS + 7] : 129; }
            if (!my) {
                __builtin_memset(Y - BPS - 1, 127, 21); __builtin_memset(U - BPS - 1, 127, 9); __builtin_memset(W - BPS - 1, 127, 9);
            } else {
                Y[-BPS - 1] = mx ? ty[mx * 16 - 1] : 129;
                __builtin_memcpy(Y - BPS, ty + mx * 16, 16);
                if (mx + 1 < mbw) __builtin_memcpy(Y - BPS + 16, ty + mx * 16 + 16, 4);
                else __builtin_memset(Y - BPS + 16, ty[mx * 16 + 15], 4);
                U[-BPS - 1] = mx ? tu[mx * 8 - 1] : 129; W[-BPS - 1] = mx ? tv[mx * 8 - 1] : 129;
                __builtin_memcpy(U - BPS, tu + mx * 8, 8); __builtin_memcpy(W - BPS, tv + mx * 8, 8);
            }
            if (ym == BP) {
                for (k = 3; k < 12; k += 4) __builtin_memcpy(Y + k * BPS + 16, Y - BPS + 16, 4);
                for (i = 0; i < 16; i++) {
                    u8 *s = Y + (i >> 2) * 4 * BPS + (i & 3) * 4;
                    pred_sub(s, modes[i]);
                    if (!skip) residue(V->co + i * 16, s, acs >> i & 1);
                }
            } else {
                pred_block(Y, ym, 16, my > 0, mx > 0);
                if (!skip) for (i = 0; i < 16; i++) residue(V->co + i * 16, Y + (i >> 2) * 4 * BPS + (i & 3) * 4, acs >> i & 1);
            }
            pred_block(U, uvm, 8, my > 0, mx > 0);
            pred_block(W, uvm, 8, my > 0, mx > 0);
            if (!skip)
                for (i = 0; i < 4; i++) {
                    residue(V->co + (16 + i) * 16, U + (i >> 1) * 4 * BPS + (i & 1) * 4, acs >> (16 + i) & 1);
                    residue(V->co + (20 + i) * 16, W + (i >> 1) * 4 * BPS + (i & 1) * 4, acs >> (20 + i) & 1);
                }
            for (k = 0; k < 16; k++) __builtin_memcpy(by + (8 + k) * ys + mx * 16, Y + k * BPS, 16);
            for (k = 0; k < 8; k++) { __builtin_memcpy(bu + (4 + k) * cs + mx * 8, U + k * BPS, 8); __builtin_memcpy(bv + (4 + k) * cs + mx * 8, W + k * BPS, 8); }
            breath(256);
        }
        if (V->hdr.over > 8 || tb->over > 8) return 0;        /* past the end of its bytes */
        /* The bottom rows, unsmoothed, for the next row's prediction; then the smoothing. */
        __builtin_memcpy(ty, by + 23 * ys, ys);
        __builtin_memcpy(tu, bu + 11 * cs, cs); __builtin_memcpy(tv, bv + 11 * cs, cs);
        for (mx = 0; mx < mbw; mx++) {
            const u8 *L = V->lim[fi[mx] >> 1 & 3][fi[mx] & 1];
            int inner = fi[mx] >> 3;
            if (!L[0]) continue;
            filter_mb(by + 8 * ys + mx * 16, (int)ys, 16, L, mx > 0, my > 0, inner);
            if (!V->simple) {
                filter_mb(bu + 4 * cs + mx * 8, (int)cs, 8, L, mx > 0, my > 0, inner);
                filter_mb(bv + 4 * cs + mx * 8, (int)cs, 8, L, mx > 0, my > 0, inner);
            }
        }
        /* Out: the rows no later smoothing touches. */
        for (r = my ? 0 : 8; r < (my + 1 == mbh ? 24u : 16u); r++) {
            u32 fy = my * 16 + r - 8;
            const u8 *yr = by + r * ys, *ur = bu + (r >> 1) * cs, *vr = bv + (r >> 1) * cs, *ar = alpha ? alpha + fy * f->fw : 0;
            u8 *o = O.line + O.fx * 3;
            if (fy >= f->fh) break;
            for (x = 0; x < f->fw; x++, o += 3) {
                s32 l = V->ty[yr[x]], u = ur[x >> 1], v = vr[x >> 1];
                o[0] = (u8)clip((l + V->vr[v] + 32768) >> 16);
                o[1] = (u8)clip((l - V->ug[u] - V->vg[v] + 32768) >> 16);
                o[2] = (u8)clip((l + V->ub[u] + 32768) >> 16);
                if (ar && ar[x] != 255) over_paper(o, ar[x]);
            }
            if (!frame_row()) return 0;
        }
        __builtin_memmove(by, by + 16 * ys, 8 * ys);
        __builtin_memmove(bu, bu + 8 * cs, 4 * cs); __builtin_memmove(bv, bv + 8 * cs, 4 * cs);
    }
    return 1;
}

int webp_decode(const u8 *d, u32 n, const u8 *paper, void *work, u32 size, WebpRow row, void *ctx,
                void (*breathe)(void))
{
    WebpInfo f;
    u32 need;
    int ok;
    if (!webp_info(d, n, &f) || !(need = webp_need(&f)) || size < need) return 0;
    M_at = work; M_end = (u8 *)work + size; M_short = 0;
    O.row = row; O.ctx = ctx; O.paper = paper; O.cw = (u32)f.w; O.ch = (u32)f.h; O.fx = f.fx; O.fy = f.fy; O.fw = f.fw;
    O.y = 0; O.breathe = breathe; O.count = 0;
    if (!(O.line = take((u32)f.w * 3))) return -1;
    if (f.lossless) ok = paper_to(f.fy) && do_lossless(d, &f);
    else {
        u8 *a = 0;
        ok = 1;
        if (f.an && (!(a = take(f.fw * f.fh)) || !layer(d, &f, a))) ok = 0;
        ok = ok && paper_to(f.fy) && do_lossy(d, &f, a);
    }
    if (!ok) return M_short ? -1 : 0;
    return paper_to(O.ch);
}
