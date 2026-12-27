/* ===========================================================================
 * look.c -- what owl draws over a page's letters: big letters for
 * headings, and the book's pictures.
 *
 * Both are one picture over the window (A->win_picture), see-through
 * where it is colour 0, so the letters around show.  It covers only the
 * lines from the first big letter or picture on the page to the last,
 * and is made again only when the page changes.  Memory: the picture at
 * the end of g_text (an EPUB's text stops short of it, LOOK_PIX); each
 * picture's pixels, once drawn at the size shown, kept in g_raw past the
 * chapter's XHTML until the chapter changes or the room runs out; and
 * room for a while (a picture's file unpacked, the decoder's own) past
 * the book's end in g_file, or else in g_raw.
 *
 * Big letters are FLOPOS's own, twice their size and rounded (Scale2x,
 * from Andrea Mazzoleni's description), bold made a pixel wider, italic
 * leaning.
 *
 * Pictures: JPEG (lib/jpeg, decoded straight at 1/2, 1/4 or 1/8 of its
 * size when that is still as big as shown) and PNG (lib/png: every colour
 * type and depth, transparency over white, interlaced ones), averaged
 * down to the size shown: as wide as the column at most and a page high,
 * never made bigger.  The app's 40 colours are greys while a page holds
 * no coloured picture, else three reds, four greens, three blues and
 * four greys, which a picture is spread over by error diffusion (Floyd
 * and Steinberg).  A picture that will not decode is a frame of its size.
 * ===========================================================================
 */
#include "owl.h"
#include "jpeg.h"
#include "png.h"
#pragma GCC optimize("Os")       /* small over fast, but for the pixels' loops (O2 below) */

static int s_cw = 8, s_ch = 12, s_wpx = 800;   /* a letter's pixels; the window's width */
static int s_gen;                        /* goes up whenever the page must be made again */
static int s_up;                         /* the picture is in the window   */
static int s_pal;                        /* the app's colours: 1 greys, 2 colours, 0 not set by look.c */

void look_forget(void) { s_gen++; }

void look_measure(void)
{
    int sz, cols, rows;
    if (!A->win_picture || !A->win_width) return;
    cols = A->win_width(); rows = A->win_height();
    if (cols <= 0 || rows <= 0) return;
    sz = A->win_picture(0, 0, 0, 0, 0);      /* this takes the picture away */
    s_up = 0;
    if ((sz >> 16) >= cols && (sz & 0xFFFF) >= rows) {
        s_cw = (sz >> 16) / cols; s_ch = (sz & 0xFFFF) / rows; s_wpx = sz >> 16;
    }
    if (s_wpx > 800) s_wpx = 800;
    look_forget();
}

static int adv(void) { int a = s_cw * 3 / 2; return a < 11 ? 11 : a; }   /* a big letter's width */
int look_big(int cols) { int n = cols * s_cw / adv(); return n < 4 ? 4 : n; }
int look_big_cols(int n) { return (n * adv() + s_cw - 1) / s_cw; }

/* ---- the pictures a chapter names ----------------------------------------- */
typedef struct {
    int zip;
    u16 w, h, dw, dh;                    /* its own size; as shown          */
    u8  kind, colour, mode, bad;         /* kind 1 JPEG, 2 PNG; mode: the colours its pixels are for, 0 none yet */
    u32 at;                              /* its pixels in g_raw            */
} Pic;
#define PICS 512
static Pic s_pic[PICS];
static int s_npic;
static u32 s_cache;                      /* g_raw's bytes past the chapter the pixels use */

void look_reset(void) { s_npic = 0; s_cache = 0; css_reset(); look_forget(); }

static u32 base(void) { return (g_raw_used + 15) & ~15u; }

/* Room for a while: the larger of the book's file's end and g_raw's. */
static u8 *s_sb;
static u32 s_sl, s_su;
static void scratch_from(u32 keep)
{
    u32 fa = (g_file_len + 15) & ~15u, ra = (base() + s_cache + keep + 15) & ~15u;
    u32 fl = fa < zip_top() ? zip_top() - fa : 0, rl = ra < RAW_MAX ? RAW_MAX - ra : 0;
    if (fl >= rl) { s_sb = g_file + fa; s_sl = fl; } else { s_sb = g_raw + ra; s_sl = rl; }
    s_su = 0;
}
static u8 *take(u32 n)
{
    u8 *p;
    if (n > 0x7FFFFFF0u) return 0;
    n = (n + 15) & ~15u;
    if (n > s_sl - s_su) return 0;
    p = s_sb + s_su;
    s_su += n;
    return p;
}
u8 *look_scratch(u32 need) { scratch_from(0); return take(need); }

/* The first bytes of a piece, to see what it is: as it lies, or unpacked
 * as far as 128 KB (whole blocks of it: the rest stays 0). */
static const u8 *head(int zip, u32 *n)
{
    ZipEnt z;
    const u8 *p;
    u32 cap;
    u8 *buf;
    if (!zip_entry(zip, &z) || !(p = zip_at(zip, &z, z.method == 8 ? ~0u : 128u << 10))) return 0;   /* packed: all of it */
    if (z.method == 0) { *n = z.csize < z.usize ? z.csize : z.usize; return p; }
    if (z.method != 8) return 0;
    cap = z.usize < (128u << 10) ? z.usize : 128u << 10;
    if (!(buf = look_scratch(cap))) return 0;
    memset(buf, 0, cap);
    A->inflate(p, z.csize, buf, cap);
    *n = cap;
    return buf;
}

/* What a picture is, from its first bytes: 0 if owl cannot show it. */
static int sniff(const u8 *d, u32 n, Pic *p)
{
    u32 i, w = 0, h = 0;
    if (n >= 4 && d[0] == 0xFF && d[1] == 0xD8) {            /* JPEG: to its frame header */
        for (i = 2; i + 4 <= n; ) {
            u32 m;
            if (d[i] != 0xFF) { i++; continue; }
            m = d[i + 1];
            if (m == 0xFF) { i++; continue; }
            if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) { i += 2; continue; }
            if (m == 0xC0 || m == 0xC1 || m == 0xC2) {
                if (i + 10 > n || d[i + 4] != 8) return 0;
                h = (u32)d[i + 5] << 8 | d[i + 6]; w = (u32)d[i + 7] << 8 | d[i + 8];
                p->colour = d[i + 9] >= 3; p->kind = 1;
                break;
            }
            if ((m >= 0xC3 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) || m == 0xDA || m == 0xD9) return 0;
            i += 2 + ((u32)d[i + 2] << 8 | d[i + 3]);
        }
    } else {
        PngInfo f;
        if (!png_info(d, n, &f)) return 0;
        w = (u32)f.w; h = (u32)f.h;
        p->kind = 2;
        p->colour = (u8)f.colour;
    }
    if (!w || !h || w > 30000 || h > 30000) return 0;
    p->w = (u16)w; p->h = (u16)h;
    return 1;
}

int pic_add(int zip)
{
    Pic *p;
    const u8 *d;
    u32 n = 0;
    int i;
    for (i = 0; i < s_npic; i++) if (s_pic[i].zip == zip) return i;
    if (s_npic >= PICS || !(d = head(zip, &n))) return -1;
    p = &s_pic[s_npic];
    memset(p, 0, sizeof *p);
    p->zip = zip;
    if (!sniff(d, n, p)) return -1;
    return s_npic++;
}

/* Its size as shown, in a column cols letters wide and a page high; the
 * lines it takes. */
int pic_rows(int i, int cols, int *left)
{
    Pic *p;
    u32 mw = (u32)cols * (u32)s_cw, mh = (u32)(g_rows > 0 ? g_rows : 40) * (u32)s_ch, w, h;
    *left = 0;
    if (i < 0 || i >= s_npic) return 1;
    p = &s_pic[i];
    if (mw > 800) mw = 800;
    if (mh > 600) mh = 600;
    w = p->w; h = p->h;
    if (w > mw) { h = h * mw / w; w = mw; }
    if (h > mh) { w = w * mh / h; h = mh; }
    if (!w) w = 1;
    if (!h) h = 1;
    if (w != p->dw || h != p->dh) { p->dw = (u16)w; p->dh = (u16)h; p->mode = 0; p->bad = 0; }
    *left = (cols - (int)((w + (u32)s_cw - 1) / (u32)s_cw)) / 2;
    return (int)((h + (u32)s_ch - 1) / (u32)s_ch);
}

/* ---- pictures to the size shown, in the app's colours ------------------------ */
static u8  s_pal8[A_PAL_APP_N][3];       /* the colours, 0..255, as the error is reckoned */
static u8  s_near[4096];                 /* the nearest of them to a colour, 4 bits a part */
static int s_near_ok;

static void colours(int i, u8 *rgb)      /* the coloured set: 0..63 a part */
{
    if (i < 36) { rgb[0] = (u8)(i / 12 * 63 / 2); rgb[1] = (u8)(i / 3 % 4 * 21); rgb[2] = (u8)(i % 3 * 63 / 2); }
    else if (i == 36) { rgb[0] = 63; rgb[1] = 62; rgb[2] = 56; }   /* paper's cream: a page's tint, not yellow dots */
    else rgb[0] = rgb[1] = rgb[2] = (u8)((i - 35) * 63 / 5);
}

static void nearest(void)
{
    int i, k;
    for (i = 0; i < A_PAL_APP_N; i++) {
        u8 c[3];
        colours(i, c);
        for (k = 0; k < 3; k++) s_pal8[i][k] = (u8)(c[k] * 255 / 63);
    }
    for (i = 0; i < 4096; i++) {
        int r = (i >> 8) * 17, g = (i >> 4 & 15) * 17, b = (i & 15) * 17, best = 0;
        u32 bd = 0xFFFFFFFFu;
        for (k = 0; k < A_PAL_APP_N; k++) {
            int dr = r - s_pal8[k][0], dg = g - s_pal8[k][1], db = b - s_pal8[k][2];
            u32 d = (u32)(3 * dr * dr + 4 * dg * dg + 2 * db * db);
            if (d < bd) { bd = d; best = k; }
        }
        s_near[i] = (u8)best;
    }
    s_near_ok = 1;
}

static void palette(int mode)
{
    u8 rgb[A_PAL_APP_N * 3];
    int i;
    if (mode == s_pal || !A->palette) return;
    s_pal = mode;
    for (i = 0; i < A_PAL_APP_N; i++)
        if (mode == 1) rgb[i * 3] = rgb[i * 3 + 1] = rgb[i * 3 + 2] = (u8)(i * 63 / (A_PAL_APP_N - 1));
        else colours(i, rgb + i * 3);
    A->palette(A_PAL_APP, A_PAL_APP_N, rgb);
}

/* Rows of a picture (1 grey or 3 colour bytes a pixel) averaged down to
 * the size shown, then to the app's colours. */
typedef struct { int sw, sh, nc, dw, dh, mode, y, oy, rows; u8 *out; } Sc;
static u32 s_acc[800 * 3], s_rec[800];
static u16 s_cnt[800];
static int s_rec_rows;
static short s_err[2][(800 + 2) * 3];

static void sc_begin(Sc *s, int sw, int sh, int nc, const Pic *p, int mode, u8 *out)
{
    int x, ox = 0;
    u32 e = 0;
    s->sw = sw; s->sh = sh; s->nc = nc; s->dw = p->dw; s->dh = p->dh; s->mode = mode;
    s->y = 0; s->oy = 0; s->rows = 0; s->out = out;
    memset(s_acc, 0, (u32)s->dw * 3 * 4);
    memset(s_cnt, 0, sizeof s_cnt);
    memset(s_err, 0, sizeof s_err);
    for (x = 0; x < sw; x++) {               /* how many of its columns go into each shown */
        s_cnt[ox]++;
        e += (u32)s->dw;
        if (e >= (u32)sw) { e -= (u32)sw; if (ox < s->dw - 1) ox++; }
    }
    s_rec_rows = -1;
    if (mode == 2 && !s_near_ok) nearest();
}

static void sc_flush(Sc *s)
{
    int ox, c, dw = s->dw, nc = s->nc;
    u8 *o = s->out + (u32)s->oy * (u32)dw;
    short *ec = s_err[s->oy & 1], *en = s_err[(s->oy & 1) ^ 1];
    if (!s->rows || s->oy >= s->dh) return;
    if (s->rows != s_rec_rows) {
        for (ox = 0; ox < dw; ox++) s_rec[ox] = s_cnt[ox] ? (1u << 20) / ((u32)s_cnt[ox] * (u32)s->rows) : 0;
        s_rec_rows = s->rows;
    }
    if (s->mode == 2) memset(en, 0, sizeof s_err[0]);
    for (ox = 0; ox < dw; ox++) {
        u32 *a = s_acc + ox * nc, k = s_rec[ox];
        int v[3];
        for (c = 0; c < 3; c++) v[c] = (int)((a[c < nc ? c : 0] * k) >> 20);
        if (s->mode == 1) {
            int g = nc == 3 ? (v[0] * 77 + v[1] * 150 + v[2] * 29) >> 8 : v[0];
            o[ox] = (u8)(A_PAL_APP + (g * (A_PAL_APP_N - 1) + 127) / 255);
        } else {                             /* Floyd-Steinberg */
            int i;
            for (c = 0; c < 3; c++) { v[c] += ec[(ox + 1) * 3 + c]; v[c] = v[c] < 0 ? 0 : v[c] > 255 ? 255 : v[c]; }
            i = s_near[(v[0] >> 4) << 8 | (v[1] >> 4) << 4 | v[2] >> 4];
            for (c = 0; c < 3; c++) {
                int err = v[c] - s_pal8[i][c];
                ec[(ox + 2) * 3 + c] = (short)(ec[(ox + 2) * 3 + c] + err * 7 / 16);
                en[ox * 3 + c] = (short)(en[ox * 3 + c] + err * 3 / 16);
                en[(ox + 1) * 3 + c] = (short)(en[(ox + 1) * 3 + c] + err * 5 / 16);
                en[(ox + 2) * 3 + c] = (short)(en[(ox + 2) * 3 + c] + err / 16);
            }
            o[ox] = (u8)(A_PAL_APP + i);
        }
    }
    memset(s_acc, 0, (u32)dw * (u32)nc * 4);
    s->rows = 0;
}

#pragma GCC push_options
#pragma GCC optimize("O2")                /* every pixel of the picture goes through here */
static void sc_row(Sc *s, const u8 *px)
{
    int oy, x, ox = 0, c, nc = s->nc;
    u32 e = 0;
    if (s->y >= s->sh) return;
    oy = (int)((u32)s->y * (u32)s->dh / (u32)s->sh);
    if (oy != s->oy) { sc_flush(s); s->oy = oy; }
    for (x = 0; x < s->sw; x++, px += nc) {
        u32 *a = s_acc + ox * nc;
        for (c = 0; c < nc; c++) a[c] += px[c];
        e += (u32)s->dw;
        if (e >= (u32)s->sw) { e -= (u32)s->sw; if (ox < s->dw - 1) ox++; }
    }
    s->rows++; s->y++;
    if (!(s->y & 31)) A->pump(0);
}

#pragma GCC pop_options

static void sc_end(Sc *s)                /* the last row out; rows that never came, white */
{
    int y;
    sc_flush(s);
    for (y = s->y ? s->oy + 1 : 0; y < s->dh; y++)
        memset(s->out + (u32)y * (u32)s->dw, s->mode == 1 ? A_PAL_APP + A_PAL_APP_N - 1 : A_PAL_APP + 35, (u32)s->dw);
}

static int pic_row(void *ctx, int y, const u8 *px, int w) { (void)y; (void)w; sc_row((Sc *)ctx, px); return 0; }

/* The picture's pixels made, at the size shown, for the colours `mode`. */
static int decode(Pic *p, int mode)
{
    ZipEnt z;
    const u8 *d = zip_at(p->zip, &z, ~0u);
    u32 n, size = (u32)p->dw * p->dh, at = base() + s_cache;
    u8 *buf;
    Sc s;
    int nc = mode == 2 && p->colour ? 3 : 1, ok = 0;
    if (!d || at + size > RAW_MAX || size > LOOK_PIX) return 0;
    scratch_from(size);
    if (z.method == 8) {
        if (!(buf = take(z.usize)) || A->inflate(d, z.csize, buf, z.usize) != (int)z.usize) return 0;
        d = buf; n = z.usize;
    } else n = z.csize < z.usize ? z.csize : z.usize;
    if (p->kind == 1) {
        JpegInfo f;
        int sc = 0, jm = nc == 3 ? JPEG_RGB : JPEG_GRAY, r;
        u32 need;
        void *work;
        if (jpeg_info(d, n, &f) != JPEG_OK) return 0;
        while (sc < 3 && JPEG_SCALED(f.w, sc + 1) >= p->dw && JPEG_SCALED(f.h, sc + 1) >= p->dh) sc++;
        if ((JPEG_SCALED(f.w, sc) / p->dw + 1) * (JPEG_SCALED(f.h, sc) / p->dh + 1) > 60000) return 0;
        if (!(need = jpeg_need(&f, sc, jm)) || !(work = take(need))) return 0;
        sc_begin(&s, JPEG_SCALED(f.w, sc), JPEG_SCALED(f.h, sc), nc, p, mode, g_raw + at);
        r = jpeg_decode(&f, d, n, sc, jm, work, need, pic_row, &s);
        ok = r == JPEG_OK || r == JPEG_SHORT;
    } else {
        static const u8 white[3] = { 255, 255, 255 };       /* see-through over white, as on a page */
        u32 need;
        void *work;
        if ((p->w / p->dw + 1) * (p->h / p->dh + 1) > 60000 || n < 33) return 0;
        if (!(need = png_need(d, n, nc)) || !(work = take(need))) return 0;
        sc_begin(&s, p->w, p->h, nc, p, mode, g_raw + at);
        ok = png_decode(d, n, nc, white, work, need, A->inflate, pic_row, &s, 0);
    }
    if (!ok) return 0;
    sc_end(&s);
    p->at = at; p->mode = (u8)mode;
    s_cache += (size + 15) & ~15u;
    return 1;
}

/* ---- the page ---------------------------------------------------------------------- */
static int pic_of(const Line *L)         /* the picture a line is part of, or -1 */
{
    u32 i = L->off;
    int k;
    while (i < g_text_len && g_text[i] != T_PIC && (k = text_mark(g_text[i])) != 0) i += (u32)k;
    if (i + 2 >= g_text_len || g_text[i] != T_PIC) return -1;
    k = (g_text[i + 1] & 0x7F) | (g_text[i + 2] & 0x7F) << 7;
    return k < s_npic ? k : -1;
}

static u8 *s_buf;
static int s_bw, s_bh;
static void dot(int x, int y, u8 c) { if (x >= 0 && x < s_bw && y >= 0 && y < s_bh) s_buf[y * s_bw + x] = c; }

/* A letter twice its size, rounded: each pixel four, the corners of a
 * step filled where the pixels around say a line goes through. */
static void big_letter(int x, int y, int c, u8 st)
{
    u8 col[5], ink = st & S_HEAD ? A_BRIGHT : st & S_DIM ? A_DIM : A_TEXT;
    u16 m[16];
    int cx, cy, r, k;
    if (!A->glyph(c, col) && !A->glyph('?', col)) return;
#define P(px, py) ((px) >= 0 && (px) < 5 && (py) >= 0 && (py) < 8 && (col[px] >> (py) & 1))
    memset(m, 0, sizeof m);
    for (cy = 0; cy < 8; cy++)
        for (cx = 0; cx < 5; cx++) {
            int e = P(cx, cy), b = P(cx, cy - 1), d = P(cx - 1, cy), f = P(cx + 1, cy), h = P(cx, cy + 1);
            int e0 = e, e1 = e, e2 = e, e3 = e;
            if (b != h && d != f) { e0 = d == b ? d : e; e1 = b == f ? f : e; e2 = d == h ? d : e; e3 = h == f ? f : e; }
            m[cy * 2] |= (u16)(e0 << (cx * 2) | e1 << (cx * 2 + 1));
            m[cy * 2 + 1] |= (u16)(e2 << (cx * 2) | e3 << (cx * 2 + 1));
        }
#undef P
    y += (2 * s_ch - 16) / 2;
    for (r = 0; r < 16; r++) {
        int lean = st & S_ITALIC ? (15 - r) / 4 : 0;
        if (st & S_BOLD) m[r] |= (u16)(m[r] << 1);
        for (k = 0; k < 11; k++) if (m[r] >> k & 1) dot(x + k + lean, y + r, ink);
    }
    if (st & S_UNDER) for (k = 0; k < adv(); k++) dot(x + k, y + 17, ink);
}

static int s_shift;                      /* pixels the page sits to the right: owl's contents pane */
static void big_line(int li, int y)
{
    const Line *L = &g_line[li];
    u32 i = L->off, end = g_text_len;
    int k, x = s_shift + (2 + L->indent) * s_cw, any = 0;
    u8 st = L->style;
    for (k = li + 1; k < g_nlines; k++) if (g_line[k].off > L->off) { end = g_line[k].off; break; }
    while (i < end && i < g_text_len) {
        u8 b = g_text[i];
        int c;
        if (b == T_STYLE) { if (i + 1 < g_text_len) st = g_text[i + 1]; i += 2; continue; }
        if (b == T_NL) break;
        if ((k = text_mark(b)) != 0) { i += (u32)k; continue; }
        if (b == ' ' && !any) { i++; continue; }
        if (b == A_CH_WIDE_ESC && i + 3 < g_text_len) {
            const char *p = (const char *)g_text + i;
            c = a_ch_next(&p);
            i = (u32)((const u8 *)p - g_text);
        } else { c = b == T_SPACE ? ' ' : b; i++; }
        any = 1;
        if (c != ' ') big_letter(x, y, c, st);
        x += adv();
    }
}

static void put_pic(const Pic *p, int x, int y)
{
    int r, c;
    if (!p->mode) {                          /* would not decode: a frame its size */
        for (c = 0; c < p->dw; c++) { dot(x + c, y, A_DIM); dot(x + c, y + p->dh - 1, A_DIM); }
        for (r = 0; r < p->dh; r++) { dot(x, y + r, A_DIM); dot(x + p->dw - 1, y + r, A_DIM); }
        return;
    }
    for (r = 0; r < p->dh; r++) {
        const u8 *src = g_raw + p->at + (u32)r * p->dw;
        int x0 = x < 0 ? -x : 0, x1 = x + p->dw > s_bw ? s_bw - x : p->dw;
        if (y + r < 0 || y + r >= s_bh || x1 <= x0) continue;
        memcpy(s_buf + (y + r) * s_bw + x + x0, src + x0, (u32)(x1 - x0));
    }
}

/* Before a picture is drawn, which takes a moment: the status line says so. */
static void telling(const Pic *p)
{
    char m[100];
    int h = A->win_height ? A->win_height() : 0;
    if (h < 4 || !A->win_band) return;
    A->win_band(h - 3, 1, A->win_width() - 2, A_PAPER);     /* p 0: the line left clear for the status */
    if (!p) return;
    A->format(m, sizeof m, "Drawing a picture, %u x %u...", (u32)p->w, (u32)p->h);
    A->win_text(2, h - 3, m, A_TEXT, A_PAPER);
    A->pump(1);
}

void look_page(int top, int rows, int px)
{
    static int l_top = -1, l_rows, l_vis, l_gen, l_px;
    int r, y0 = -1, y1 = 0, vis = g_nlines - top, colour = 0, i, need = 0, again, told = 0;
    if (vis > rows) vis = rows;
    if (vis < 0 || top < 0) vis = 0;
    if (top == l_top && rows == l_rows && vis == l_vis && s_gen == l_gen && px == l_px) return;
    l_top = top; l_rows = rows; l_vis = vis; l_gen = s_gen; l_px = px;
    s_shift = px * s_cw;
    for (r = 0; r < vis; r++) {
        const Line *L = &g_line[top + r];
        if (L->kind == K_TEXT) continue;
        if (y0 < 0) y0 = r;
        y1 = r + 1;
        if (L->kind == K_PIC && (i = pic_of(L)) >= 0 && s_pic[i].colour) colour = 1;
    }
    if (y0 < 0 || g_text_cap != TEXT_MAX - LOOK_PIX) {      /* a PDF's g_text past its words is the page drawer's */
        if (s_up && A->win_picture) A->win_picture(0, 0, 0, 0, 0);
        s_up = 0;
        return;
    }
    palette(colour ? 2 : 1);
    for (again = 0; again < 2; again++) {    /* every picture on the page made, in the room there is */
        need = 0;
        for (r = y0; r < y1; r++)
            if (g_line[top + r].kind == K_PIC && (i = pic_of(&g_line[top + r])) >= 0 && s_pic[i].mode != s_pal && !s_pic[i].bad)
                need += ((u32)s_pic[i].dw * s_pic[i].dh + 15) & ~15u, s_pic[i].mode = 0;
        if (!need || base() + s_cache + (u32)need <= RAW_MAX) break;
        for (i = 0; i < s_npic; i++) s_pic[i].mode = 0;
        s_cache = 0;
    }
    for (r = y0; r < y1; r++) {
        Pic *p;
        u32 t;
        if (g_line[top + r].kind != K_PIC || (i = pic_of(&g_line[top + r])) < 0) continue;
        p = &s_pic[i];
        if (p->mode || p->bad) continue;
        telling(p);
        t = A->ms();
        if (!decode(p, s_pal)) p->bad = 1;
        {
            char m[120];
            A->format(m, sizeof m, "[owl] picture %u: %ux%u %s, shown %ux%u in %s, %s in %u ms\n", (u32)i + 1, (u32)p->w, (u32)p->h,
                      p->kind == 1 ? "JPEG" : "PNG", (u32)p->dw, (u32)p->dh, s_pal == 2 ? "colours" : "greys",
                      p->bad ? "would not decode" : "drawn", A->ms() - t);
            A->wire(m);
        }
        told = 1;
    }
    if (told) telling(0);
    s_bw = s_wpx; s_bh = (y1 - y0) * s_ch;
    if (s_bw * s_bh > (int)LOOK_PIX) s_bh = (int)LOOK_PIX / s_bw;
    s_buf = g_text + TEXT_MAX - LOOK_PIX;
    memset(s_buf, 0, (u32)(s_bw * s_bh));
    for (r = y0; r < y1; r++) {
        const Line *L = &g_line[top + r];
        int y = (r - y0) * s_ch;
        if (L->kind == K_BIG) big_line(top + r, y);
        else if (L->kind == K_BIG2 && r == y0 && top + r > 0) big_line(top + r - 1, y - s_ch);
        else if (L->kind == K_PIC && (L->part == 0 || r == y0) && (i = pic_of(L)) >= 0) {
            const Pic *p = &s_pic[i];
            int lines = (p->dh + s_ch - 1) / s_ch;
            put_pic(p, s_shift + (2 + L->indent) * s_cw, y - L->part * s_ch + (lines * s_ch - p->dh) / 2);
        }
    }
    A->win_picture(0, (1 + y0) * s_ch, s_bw, -s_bh, s_buf);
    s_up = 1;
}
