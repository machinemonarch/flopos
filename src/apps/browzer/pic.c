/* ===========================================================================
 * pic.c -- a page's pictures, fetched once the page is in, each drawn in
 * its box as it arrives.
 *
 * The reader (web.c) draws every <img> worth a box as a frame and tells
 * this file about it (pic_find).  Then, one at a time between keys, each
 * is fetched like the page's other parts, down the connection the page
 * left open where it is the same server's (web_get_picture: the site's
 * cookies to its own site, none to another), decoded by the libraries owl
 * reads books with (a JPEG at 1/2, 1/4 or 1/8 of its size where that is
 * still as big as shown; a PNG; a GIF's or a WebP's first frame), or drawn at the
 * size shown if it is an SVG (svg.c; an inline <svg> comes as an <img>
 * of "flopos:svg:" and its node, written out from the tree), and spread over 36
 * colours (three reds, four greens, three blues) by error diffusion
 * (Floyd and Steinberg).  The page is then laid
 * out again with the box as big as the picture, which is laid over the
 * window, see-through around it (A->win_picture).
 *
 * Caps, so a page full of pictures cannot hold browzer up: the first
 * PICS_FETCHED pictures of a page, each file at most FILE_MAX, the shown
 * pixels of a page at most PIX_MAX.  Esc stops them all until the next
 * page.  A picture of another kind, or too big for the memory, or one
 * that will not come, says so in its box, in words.
 * ===========================================================================
 */
#include "web.h"
#include "jpeg.h"
#include "png.h"
#include "gif.h"
#include "webp.h"

#define PICS          24                 /* pictures a page keeps track of  */
#define PICS_FETCHED  24                 /* of which fetched                */
#define FILE_MAX      (512u << 10)
#define COMP          (800u * 600u)       /* what is laid over the window    */
#define SRC_POOL      3072

int web_get_picture(const char *page, const char *url, char *out, int cap, int *status);   /* script.c */
u32 dom_html(u32 n, char *out, u32 cap, int outer);                                         /* dom.c */
int svg_size(const u8 *d, u32 n, int *w, int *h);                                           /* svg.c */
u32 svg_need(int w, int h);
int svg_draw(const u8 *d, u32 n, int w, int h, u8 *work, u32 room,
             int (*row)(void *ctx, int y, const u8 *px, int w), void *ctx, void (*breathe)(void));
void browzer_say(const char *t, u8 col);

typedef struct {
    u32 src;                             /* its address as the page wrote it, in s_srcs */
    u16 w, h;                            /* as shown; 0: not yet            */
    u16 room;                            /* the widest its box may be, in cells */
    u16 ew, eh;                          /* the size its page gave (width, height), as it will be shown: its box kept for it */
    short iw, ih;                        /* the <img>'s width= and height= (-1: none): an SVG is drawn so */
    u8  tried;
    u32 at;                              /* its pixels in s_pix             */
    char why[44];                        /* what went wrong, in words       */
} Pic;
static Pic  s_pic[PICS];
static int  s_npic, s_halt, s_fetched;
static char s_srcs[SRC_POOL];
static u32  s_srcs_used;
/* The memory: the media's buffer (browzer.c's s_dl) while no sound uses
 * it -- there is no other room in the app's 12 MB.  What is laid over the
 * window first, then the pixels shown, and for a while the file at the
 * top and the decoder's own room between. */
static u8  *s_mem;
static u32  s_mem_n;
#define s_comp s_mem
#define s_pix  (s_mem + COMP)
static u32  s_pix_used, s_pix_gen;
int pic_cw = 8, pic_ch = 12;             /* a cell's pixels                 */
int pic_maxh;                            /* the tallest a picture is shown, in pixels: the window's */

void pic_forget(void) { s_npic = 0; s_srcs_used = 0; s_pix_used = 0; s_halt = 0; s_fetched = 0; s_pix_gen++; }

/* Sound wants the memory: the pictures go, to come again after. */
void pic_lose(void)
{
    int i;
    if (!s_pix_used) return;
    for (i = 0; i < s_npic; i++) if (s_pic[i].w) { s_pic[i].w = s_pic[i].h = 0; s_pic[i].tried = 0; }
    s_pix_used = 0; s_fetched = 0; s_pix_gen++;
}
void pic_halt(void) { s_halt = 1; }

/* The picture with this address on the page: found, or added. */
int pic_find(const char *src, int room, int iw, int ih)
{
    int i;
    u32 n;
    for (i = 0; i < s_npic; i++) {
        const char *a = s_srcs + s_pic[i].src, *b = src;
        while (*a && *a == *b) { a++; b++; }
        if (*a == *b) return i;
    }
    for (n = 0; src[n]; n++) { }
    if (s_npic >= PICS || !n || n + 1 > SRC_POOL - s_srcs_used) return -1;
    memset(&s_pic[s_npic], 0, sizeof s_pic[0]);
    s_pic[s_npic].src = s_srcs_used;
    s_pic[s_npic].room = (u16)room;
    s_pic[s_npic].iw = (short)(iw > 0 && iw < 30000 ? iw : -1);
    s_pic[s_npic].ih = (short)(ih > 0 && ih < 30000 ? ih : -1);
    memcpy(s_srcs + s_srcs_used, src, n + 1);
    s_srcs_used += n + 1;
    return s_npic++;
}

/* Its size as shown (0 if not), or what went wrong (0 if nothing). */
const char *pic_state(int i, int *w, int *h)
{
    *w = s_pic[i].w; *h = s_pic[i].h;
    return s_pic[i].why[0] ? s_pic[i].why : 0;
}

/* The size a picture will be shown at, from the width and height its page
 * gave, before it comes: its box is laid out that size at once, and when
 * it comes it is drawn into it with no laying out again (seconds on a long
 * page).  Shrunk to fit as decode shrinks it; 0 when the page gave none. */
void pic_expect(int i, int pw, int ph, int *w, int *h)
{
    Pic *p = &s_pic[i];
    int maxw = (p->room > 2 ? p->room - 2 : 1) * pic_cw, dw = pw, dh = ph;
    *w = *h = 0;
    if (pw < 1 || ph < 1 || !pic_maxh) return;
    if (dw > maxw) { dh = (int)((u32)dh * (u32)maxw / (u32)dw); dw = maxw; }
    if (dh > pic_maxh) { dw = (int)((u32)dw * (u32)pic_maxh / (u32)dh); dh = pic_maxh; }
    if (dw < 1 || dh < 1) return;
    p->ew = (u16)dw; p->eh = (u16)dh;
    *w = dw; *h = dh;
}

/* ---- into the window's colours ------------------------------------------- */
typedef struct { int sw, sh, dw, dh, last; u8 *out; } Sc;
/* The error carried to the next pixels: two rows, in what is laid over
 * the window (made again from the pixels after). */
#define ERR_ROW ((800 + 2) * 3)
#define s_err(k) ((short *)s_comp + (k) * ERR_ROW)

static int row(void *ctx, int y, const u8 *px, int w)
{
    Sc *s = (Sc *)ctx;
    int oy = (int)((u32)y * (u32)s->dh / (u32)s->sh), ox, c;
    short *ec, *en;
    u8 *o;
    (void)w;
    if (oy == s->last || oy >= s->dh) return 0;
    s->last = oy;
    ec = s_err(oy & 1); en = s_err((oy & 1) ^ 1);
    memset(en, 0, ERR_ROW * 2);
    o = s->out + (u32)oy * (u32)s->dw;
    for (ox = 0; ox < s->dw; ox++) {
        const u8 *p = px + (u32)ox * (u32)s->sw / (u32)s->dw * 3;
        int idx = 0;
        for (c = 0; c < 3; c++) {
            int n = c == 1 ? 3 : 2, v = p[c] + ec[(ox + 1) * 3 + c], l, err;
            v = v < 0 ? 0 : v > 255 ? 255 : v;
            l = (v * n + 127) / 255;
            err = v - l * 255 / n;
            idx = idx * (n + 1) + l;
            ec[(ox + 2) * 3 + c] = (short)(ec[(ox + 2) * 3 + c] + err * 7 / 16);
            en[ox * 3 + c] = (short)(en[ox * 3 + c] + err * 3 / 16);
            en[(ox + 1) * 3 + c] = (short)(en[(ox + 1) * 3 + c] + err * 5 / 16);
            en[(ox + 2) * 3 + c] = (short)(en[(ox + 2) * 3 + c] + err / 16);
        }
        o[ox] = (u8)(A_PAL_APP + idx);
    }
    if (!(oy & 15)) main_pump(0);
    return 0;
}

static void palette(void)
{
    static int set;
    u8 rgb[36 * 3];
    int i;
    if (set || !A->palette) return;
    set = 1;
    for (i = 0; i < 36; i++) { rgb[i * 3] = (u8)(i / 12 * 63 / 2); rgb[i * 3 + 1] = (u8)(i / 3 % 4 * 21); rgb[i * 3 + 2] = (u8)(i % 3 * 63 / 2); }
    A->palette(A_PAL_APP, 36, rgb);
}

/* ---- decoding ------------------------------------------------------------- */
static void breathe(void) { main_pump(0); }   /* the screen and the music, while a picture is unpacked */

/* The file just fetched into its pixels: a JPEG at the size shown
 * (lib/jpeg), a PNG, a GIF's or a WebP's first frame whole (lib/png,
 * lib/gif, lib/webp), what is see-through in those laid over the page's
 * paper. */
static void decode(Pic *p, const u8 *d, u32 n, int maxh)
{
    static const u8 paper[3];            /* the page's paper: all but black, in every mood */
    JpegInfo f;
    PngInfo pf;
    GifInfo gf;
    WebpInfo wf;
    Sc s;
    int kind = n < 6 ? 0 : d[0] == 0xFF && d[1] == 0xD8 ? 'J' : d[0] == 0x89 && d[1] == 'P' ? 'P'
             : d[0] == 'G' && d[1] == 'I' && d[2] == 'F' ? 'G'
             : n > 12 && d[8] == 'W' && d[9] == 'E' && d[10] == 'B' && d[11] == 'P' ? 'W' : 0;
    int sc = 0, ok, w = 0, h = 0, dw, dh, maxw = (p->room > 2 ? p->room - 2 : 1) * pic_cw;
    u32 need, room;
    u8 *work, *top = s_mem + s_mem_n - n;
    const char *why = "a damaged picture";
    if (!kind && svg_size(d, n, &w, &h)) {
        kind = 'S';
        if (p->iw > 0) { if (p->ih <= 0) h = (int)((u32)h * (u32)p->iw / (u32)w); w = p->iw; }
        if (p->ih > 0) { if (p->iw <= 0) w = (int)((u32)w * (u32)p->ih / (u32)h); h = p->ih; }
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        why = "an SVG picture browzer cannot draw";
    }
    if (!kind) { fmt_str(p->why, sizeof p->why, "not a picture browzer can show"); return; }
    if (kind == 'J') { if (jpeg_info(d, n, &f) == JPEG_OK) { w = f.w; h = f.h; } else if (f.why) why = f.why; }
    else if (kind == 'P') { if (png_info(d, n, &pf)) { w = pf.w; h = pf.h; } }
    else if (kind == 'G' && gif_info(d, n, &gf)) { w = gf.w; h = gf.h; }
    else if (kind == 'W' && webp_info(d, n, &wf)) { w = wf.w; h = wf.h; }
    if (w < 1 || h < 1) { fmt_str(p->why, sizeof p->why, "%s", why); return; }
    dw = w; dh = h;
    if (p->ew && w >= p->ew && h >= p->eh) { dw = p->ew; dh = p->eh; }   /* the size its page gave, as browsers show it */
    if (dw > maxw) { dh = (int)((u32)dh * (u32)maxw / (u32)dw); dw = maxw; }
    if (dh > maxh) { dw = (int)((u32)dw * (u32)maxh / (u32)dh); dh = maxh; }
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    s.sw = w; s.sh = h;
    if (kind == 'J') {
        while (sc < 3 && JPEG_SCALED(f.w, sc + 1) >= dw && JPEG_SCALED(f.h, sc + 1) >= dh) sc++;
        need = jpeg_need(&f, sc, JPEG_RGB);
        s.sw = JPEG_SCALED(f.w, sc); s.sh = JPEG_SCALED(f.h, sc);
    } else if (kind == 'S') { need = svg_need(dw, dh); s.sw = dw; s.sh = dh; }
    else if (w > 30000 || h > 30000 || (u32)w * (u32)h > (16u << 20)) need = 0;   /* these unpack whole */
    else if ((need = kind == 'P' ? png_need(d, n, 3) : kind == 'W' ? webp_need(&wf) : gif_need(&gf)) == 0) { fmt_str(p->why, sizeof p->why, "%s", why); return; }
    top -= (unsigned long)top & 15;
    if (d >= s_mem && top > d) { memmove(top, d, n); d = top; }   /* the file to the memory's end: all below it is room */
    s.out = s_pix + s_pix_used;
    work = s.out + (u32)dw * (u32)dh;
    work += -(unsigned long)work & 15;
    room = work < d ? (u32)(d - work) : 0;
    if (!need || need > room) {
        if (!need || need - room > s_pix_used) fmt_str(p->why, sizeof p->why, "too big a picture: %ux%u", (u32)w, (u32)h);
        else fmt_str(p->why, sizeof p->why, "no room for more pictures here");
        return;
    }
    s.dw = dw; s.dh = dh; s.last = -1;
    memset(s_comp, 0, ERR_ROW * 4);
    memset(s.out, A_PAL_APP + 13, (u32)dw * (u32)dh);   /* rows that never come: grey */
    if (kind == 'J') { ok = jpeg_decode(&f, d, n, sc, JPEG_RGB, work, need, row, &s) >= 0; if (f.why) why = f.why; }
    else if (kind == 'S') ok = svg_draw(d, n, dw, dh, work, need, row, &s, breathe);
    else if (kind == 'P') ok = png_decode(d, n, 3, paper, work, need, A->inflate, row, &s, breathe);
    else if (kind == 'W') {             /* all the room: a lossless one's codes take what they take */
        if ((ok = webp_decode(d, n, paper, work, room, row, &s, breathe)) < 0) {
            fmt_str(p->why, sizeof p->why, "too big a picture: %ux%u", (u32)w, (u32)h);
            return;
        }
    }
    else ok = gif_decode(d, n, paper, work, need, row, &s, breathe);
    if (!ok) { fmt_str(p->why, sizeof p->why, "%s", why); return; }
    p->at = s_pix_used; p->w = (u16)dw; p->h = (u16)dh;
    s_pix_used += ((u32)dw * (u32)dh + 3) & ~3u;
    s_pix_gen++;
    palette();
    {
        char t[96];
        fmt_str(t, sizeof t, "[picture] drawn %ux%u from %ux%u %s, %u bytes\n", (u32)dw, (u32)dh, (u32)w, (u32)h,
                kind == 'J' ? "JPEG" : kind == 'P' ? "PNG" : kind == 'S' ? "SVG" : kind == 'W' ? "WebP" : "GIF", n);
        A->wire(t);
    }
}

/* ---- fetching ------------------------------------------------------------- */
/* The next picture of the page fetched and decoded: 1 if one was (the
 * page then wants laying out again), 3 if it was drawn into the box kept
 * for it (no laying out), 2 if it only got its note (nothing to show: the
 * laying out can wait for the next), 0 if none is waiting. */
int pic_next(Page *pg, int maxh, u8 *mem, u32 size)
{
    char url[PAGE_HREF_MAX + 16], t[64];
    int i, st, n;
    u32 cap;
    u8 *file;
    Pic *p = 0;
    if (s_halt || web_stopped() || !mem) return 0;
    if (mem != s_mem || size != s_mem_n) { pic_lose(); s_mem = mem; s_mem_n = size; }
    cap = size - COMP - s_pix_used;
    cap = cap > (192u << 10) ? cap - (128u << 10) : 0;      /* the decoder's room below it */
    if (cap > FILE_MAX) cap = FILE_MAX;
    if (cap < (32u << 10)) return 0;
    file = mem + size - cap;
    file -= (unsigned long)file & 15;   /* to 16 bytes, whatever a pointer's width (the fuzzer runs 64-bit) */
    for (i = 0; i < s_npic; i++) if (!s_pic[i].tried) { p = &s_pic[i]; break; }
    if (!p || s_fetched >= PICS_FETCHED) return 0;
    p->tried = 1;
    s_fetched++;
    for (i = 0; i < 11 && s_srcs[p->src + i] == "flopos:svg:"[i]; i++) { }
    if (i == 11) {                       /* an inline <svg>: written out from the tree */
        const char *c = s_srcs + p->src + 11;
        u32 node = 0;
        while (*c >= '0' && *c <= '9' && node < 1000000) node = node * 10 + (u32)(*c++ - '0');
        n = (int)dom_html(node, (char *)file, cap, 1);
        if (n && (u32)n + 2 < cap) decode(p, file, (u32)n, maxh);
        else fmt_str(p->why, sizeof p->why, n ? "too big a picture: over %u KB" : "not a picture browzer can show", cap >> 10);
        return p->w ? 1 : 2;
    }
    if (!url_resolve(pg->url, s_srcs + p->src, url, sizeof url) || (url[0] != 'h')) {
        fmt_str(p->why, sizeof p->why, "a picture browzer cannot fetch");
        return 2;
    }
    fmt_str(t, sizeof t, "Fetching picture %u of %u...", (u32)s_fetched, (u32)(s_npic < PICS_FETCHED ? s_npic : PICS_FETCHED));
    browzer_say(t, C_BUSY);
    n = web_get_picture(pg->url, url, (char *)file, (int)cap, &st);
    if (web_stopped()) { s_halt = 1; fmt_str(p->why, sizeof p->why, "stopped"); browzer_say("Pictures stopped.", C_DIM); return 1; }
    if (n < 0 || st != 200) fmt_str(p->why, sizeof p->why, n < 0 ? "the picture did not come" : "the site said %u", (u32)st);
    else if ((u32)n >= cap) fmt_str(p->why, sizeof p->why, "too big a picture: over %u KB", cap >> 10);
    else decode(p, file, (u32)n, maxh);
    browzer_say("", C_DIM);
    if (p->w && p->ew && p->w == p->ew && p->h == p->eh) return 3;   /* its box was kept for it */
    return p->w ? 1 : 2;                 /* one that would not show has only its note */
}

/* The pictures shown on lines top .. top + vh - 1, laid over the window:
 * found by their mark in the page (web.c), drawn again only when the
 * page, its place or its pictures changed. */
void pic_paint(Page *pg, int top, int vh, int win_w, int hide)
{
    static int was_top = -1, was_vh, on;
    static u32 was_gen, was_pix;
    int W = win_w * pic_cw, H = vh * pic_ch, y, x, any = 0;
    if (W > 800) W = 800;
    if (H * W > (int)COMP) H = (int)COMP / W;
    if (hide) { if (on) A->win_picture(0, 0, 0, 0, 0); on = 0; was_top = -1; return; }
    if (top == was_top && vh == was_vh && pg->gen == was_gen && s_pix_gen == was_pix) return;
    was_top = top; was_vh = vh; was_gen = pg->gen; was_pix = s_pix_gen;
    if (!s_pix_used || !s_mem) { if (on) A->win_picture(0, 0, 0, 0, 0); on = 0; return; }
    for (y = top - vh < 0 ? 0 : top - vh; y < top + vh && y < pg->lines; y++)
        for (x = 0; x < pg->width; x++) {
            const PageCell *c = &pg->cells[y * pg->width + x];
            Pic *p;
            int r, px, py, w;
            if (c->col != PIC_MARK || c->ch != ' ' || c->link || c->at >= s_npic) continue;
            p = &s_pic[c->at];
            if (!p->w) continue;
            if (!any) { memset(s_comp, 0, (u32)W * (u32)H); any = 1; }
            px = (2 + x) * pic_cw; py = (y - top) * pic_ch;
            w = px + p->w > W ? W - px : p->w;
            for (r = 0; r < p->h && w > 0; r++)
                if (py + r >= 0 && py + r < H) memcpy(s_comp + (u32)(py + r) * (u32)W + (u32)px, s_pix + p->at + (u32)r * p->w, (u32)w);
        }
    if (any) A->win_picture(0, 3 * pic_ch, W, -H, s_comp);
    else if (on) A->win_picture(0, 0, 0, 0, 0);
    on = any;
}
