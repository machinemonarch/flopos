/* ===========================================================================
 * png.c -- PNG pictures into rows of pixels (see png.h).
 *
 * The file's pieces are walked once to find the palette, what is
 * see-through and the packed pixels; those are unpacked whole (the
 * system's deflate has no way to stop and go on), each row's filter
 * undone where it lies, and its pixels handed on a row at a time.  An
 * interlaced picture's seven passes are put together first.
 *
 * Every length is the file's word and is checked against what is there:
 * a piece ends inside the file, the pixels unpack to exactly the size
 * the header gives, and nothing is written but in `work`.
 * ===========================================================================
 */
#include "png.h"
#pragma GCC optimize("Os")       /* small over fast: browzer and owl each carry it */

#define R16(n) (((n) + 15) & ~(__typeof__(n))15)

static int P_ct, P_depth, P_nc;
static const u8 *P_plte, *P_trns, *P_paper;
static u32 P_pn, P_tn;

static u32 be32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }

static int piece_is(const u8 *t, const char *name)
{
    return t[0] == (u8)name[0] && t[1] == (u8)name[1] && t[2] == (u8)name[2] && t[3] == (u8)name[3];
}

int png_info(const u8 *d, u32 n, PngInfo *f)
{
    u32 i, w, h;
    int depth, ct;
    if (n < 33 || d[0] != 0x89 || d[1] != 'P' || d[2] != 'N' || d[3] != 'G' || be32(d + 8) != 13 || !piece_is(d + 12, "IHDR")) return 0;
    depth = d[24]; ct = d[25];
    w = be32(d + 16); h = be32(d + 20);
    if (d[26] || d[27] || d[28] > 1) return 0;
    if (!(ct == 0 && (depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16)) &&
        !(ct == 3 && (depth == 1 || depth == 2 || depth == 4 || depth == 8)) &&
        !((ct == 2 || ct == 4 || ct == 6) && (depth == 8 || depth == 16))) return 0;
    if (!w || !h || w > 30000 || h > 30000) return 0;
    f->w = (int)w; f->h = (int)h;
    f->colour = ct == 2 || ct == 6;
    if (ct == 3) {                           /* a palette: coloured if any of it is */
        f->colour = 1;
        for (i = 33; i + 12 <= n; ) {
            u32 len = be32(d + i);
            if (len > n - i - 12) break;
            if (piece_is(d + i + 4, "PLTE")) {
                u32 k;
                f->colour = 0;
                for (k = 0; k + 3 <= len; k += 3)
                    if (d[i + 8 + k] != d[i + 9 + k] || d[i + 9 + k] != d[i + 10 + k]) f->colour = 1;
                break;
            }
            i += 12 + len;
        }
    }
    return 1;
}

/* ---- where everything is, and how much room it takes ----------------------- */
typedef struct {
    u32 w, h, bits, zl, nidat, raw_n, need;
    int il;
    const u8 *z1;                        /* the first piece of packed pixels */
} Lay;

static const u8 xs[7] = { 0, 4, 0, 2, 0, 1, 0 }, ys[7] = { 0, 0, 4, 0, 2, 0, 1 },
                xd[7] = { 8, 8, 4, 4, 2, 2, 1 }, yd[7] = { 8, 8, 8, 4, 4, 2, 2 };

/* A pass's size (the whole picture's, if it is not interlaced). */
static void pass_size(const Lay *L, int pass, u32 *pw, u32 *ph)
{
    *pw = L->il ? (L->w > xs[pass] ? (L->w - xs[pass] + xd[pass] - 1) / xd[pass] : 0) : L->w;
    *ph = L->il ? (L->h > ys[pass] ? (L->h - ys[pass] + yd[pass] - 1) / yd[pass] : 0) : L->h;
}

/* The file's pieces up to its end mark; the packed pixels' pieces copied
 * end to end to `z` (zl bytes of room) if it is given. */
static void pieces(const u8 *d, u32 n, Lay *L, u8 *z)
{
    u32 i, zl = 0;
    for (i = 8; i + 12 <= n; ) {
        u32 len = be32(d + i);
        const u8 *t = d + i + 4;
        if (len > n - i - 12) break;
        if (piece_is(t, "IDAT")) {
            if (z) { if (len > L->zl - zl) break; __builtin_memcpy(z + zl, t + 4, len); }
            else if (!L->z1) L->z1 = t + 4;
            zl += len;
            if (!z) L->nidat++;
        }
        else if (piece_is(t, "IEND")) break;
        else if (z) { }
        else if (piece_is(t, "PLTE")) { P_plte = t + 4; P_pn = len / 3 > 256 ? 256 : len / 3; }
        else if (piece_is(t, "tRNS")) { P_trns = t + 4; P_tn = len; }
        i += 12 + len;
    }
    if (!z) L->zl = zl;
}

static int layout(const u8 *d, u32 n, int nc, Lay *L)
{
    PngInfo f;
    unsigned long long big = 0;
    int pass;
    if ((nc != 1 && nc != 3) || !png_info(d, n, &f)) return 0;
    __builtin_memset(L, 0, sizeof *L);
    L->w = (u32)f.w; L->h = (u32)f.h; L->il = d[28];
    P_depth = d[24]; P_ct = d[25]; P_nc = nc; P_plte = P_trns = 0; P_pn = P_tn = 0;
    L->bits = (u32)P_depth * (P_ct == 0 || P_ct == 3 ? 1u : P_ct == 2 ? 3u : P_ct == 4 ? 2u : 4u);
    pieces(d, n, L, 0);
    if (P_ct == 3 && !P_plte) return 0;
    if (P_ct == 0 && P_tn < 2) P_tn = 0;
    if (L->zl < 3) return 0;
    for (pass = L->il ? 0 : 6; pass < 7; pass++) {          /* what it unpacks to */
        u32 pw, ph;
        pass_size(L, pass, &pw, &ph);
        if (pw && ph) big += (unsigned long long)ph * (((unsigned long long)pw * L->bits + 7) / 8 + 1);
    }
    if (big > 0x7FFFFFF0ull) return 0;
    L->raw_n = (u32)big;
    big = R16(big) + R16(L->w * 3);
    if (L->nidat > 1) big += R16(L->zl);
    if (L->il) big += R16((unsigned long long)L->w * L->h * (u32)nc);
    if (big > 0x7FFFFFF0ull) return 0;
    L->need = (u32)big;
    return 1;
}

u32 png_need(const u8 *d, u32 n, int nc)
{
    Lay L;
    return layout(d, n, nc, &L) ? L.need : 0;
}

/* ---- a row's samples into pixels ---------------------------------------------- */
static u32 sample(const u8 *row, u32 i)
{
    u32 bit;
    if (P_depth == 8) return row[i];
    if (P_depth == 16) return (u32)row[i * 2] << 8 | row[i * 2 + 1];
    bit = i * (u32)P_depth;
    return (u32)(row[bit >> 3] >> (8 - P_depth - (int)(bit & 7))) & ((1u << P_depth) - 1);
}
static u32 full(u32 v) { return P_depth == 16 ? v >> 8 : P_depth == 8 ? v : v * (P_depth == 4 ? 17 : P_depth == 2 ? 85 : 255); }

static void pixel(const u8 *row, u32 x, u8 *o)
{
    static const u8 chans[7] = { 1, 0, 3, 1, 2, 0, 4 };
    u32 n = chans[P_ct], v[4], c, a = 255, key = (P_ct == 0 || P_ct == 2) && P_tn >= 2 * n;
    for (c = 0; c < n; c++) {
        v[c] = sample(row, x * n + c);
        if (key && v[c] != ((u32)P_trns[2 * c] << 8 | P_trns[2 * c + 1])) key = 0;
    }
    if (key) a = 0;                          /* the colour that is see-through */
    if (P_ct == 3) {
        u32 i = v[0];
        a = i < P_tn ? P_trns[i] : 255;
        for (c = 0; c < 3; c++) v[c] = i < P_pn ? P_plte[i * 3 + c] : 0;
    } else {
        for (c = 0; c < n; c++) v[c] = full(v[c]);
        if (P_ct & 4) a = v[n - 1];          /* alpha comes last */
        if (n < 3) v[1] = v[2] = v[0];
    }
    if (a < 255) for (c = 0; c < 3; c++) v[c] = (v[c] * a + P_paper[c] * (255 - a) + 127) / 255;   /* over the paper */
    if (P_nc == 1) o[0] = (u8)((v[0] * 77 + v[1] * 150 + v[2] * 29) >> 8);
    else for (c = 0; c < 3; c++) o[c] = (u8)v[c];
}

static int unfilter(u8 *r, const u8 *prev, u32 n, u32 bpp, int f)
{
    u32 i;
    switch (f) {
    case 0: break;
    case 1: for (i = bpp; i < n; i++) r[i] = (u8)(r[i] + r[i - bpp]); break;
    case 2: if (prev) for (i = 0; i < n; i++) r[i] = (u8)(r[i] + prev[i]); break;
    case 3: for (i = 0; i < n; i++) r[i] = (u8)(r[i] + (((i >= bpp ? r[i - bpp] : 0) + (prev ? prev[i] : 0)) >> 1)); break;
    case 4:
        for (i = 0; i < n; i++) {
            int a = i >= bpp ? r[i - bpp] : 0, b = prev ? prev[i] : 0, c = i >= bpp && prev ? prev[i - bpp] : 0;
            int p = a + b - c, pa = p > a ? p - a : a - p, pb = p > b ? p - b : b - p, pc = p > c ? p - c : c - p;
            r[i] = (u8)(r[i] + (pa <= pb && pa <= pc ? a : pb <= pc ? b : c));
        }
        break;
    default: return 0;
    }
    return 1;
}

int png_decode(const u8 *d, u32 n, int nc, const u8 *paper, void *work, u32 size,
               PngInflate inflate, PngRow row, void *ctx, void (*breathe)(void))
{
    Lay L;
    u32 w, h, bpp, y, x, k = 0;
    int pass;
    u8 *z, *raw, *line, *img = 0, *at = work;
    if (!layout(d, n, nc, &L) || size < L.need) return 0;
    P_paper = paper;
    w = L.w; h = L.h;
    bpp = (L.bits + 7) / 8;
    if (L.nidat == 1) z = (u8 *)L.z1;
    else { z = at; at += R16(L.zl); pieces(d, n, &L, z); }   /* the pieces of the stream end to end */
    if ((z[0] & 15) != 8 || ((u32)z[0] << 8 | z[1]) % 31 || z[1] & 32) return 0;
    raw = at; at += R16(L.raw_n);
    line = at; at += R16(w * 3);
    if (L.il) img = at;
    if (inflate(z + 2, L.zl - 2, raw, L.raw_n) != (int)L.raw_n) return 0;
    at = raw;
    for (pass = L.il ? 0 : 6; pass < 7; pass++) {
        u32 pw, ph, rb;
        const u8 *prev = 0;
        pass_size(&L, pass, &pw, &ph);
        rb = (pw * L.bits + 7) / 8;
        if (!pw || !ph) continue;
        for (y = 0; y < ph; y++, at += rb + 1) {
            if (!unfilter(at + 1, prev, rb, bpp, at[0])) return 0;
            prev = at + 1;
            if (!L.il) {
                for (x = 0; x < w; x++) pixel(at + 1, x, line + x * (u32)nc);
                if (row(ctx, (int)y, line, (int)w)) return 0;
            } else {
                for (x = 0; x < pw; x++)
                    pixel(at + 1, x, img + (((ys[pass] + y * yd[pass]) * w) + xs[pass] + x * xd[pass]) * (u32)nc);
                if ((k += pw) >= 0x4000 && breathe) { k = 0; breathe(); }
            }
        }
    }
    if (L.il) for (k = 0; k < h; k++) if (row(ctx, (int)k, img + k * w * (u32)nc, (int)w)) return 0;
    return 1;
}
