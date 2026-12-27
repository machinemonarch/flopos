/* ===========================================================================
 * pages.c -- a PDF's real pages, drawn in greys by lib/pdfdraw.
 *
 * A page is drawn into s_work, one grey a byte, and only once it is whole
 * turned into owl's 40 greys (the app's colours, owl.c sets them) in
 * s_show, which is what the window shows (A->win_picture).  So the page
 * on the screen stays as it was while the next is drawn, and a drawing
 * stopped halfway (a key) is never seen.  s_work is also where the next
 * page is drawn ahead between keys: when it is the one asked for, it is
 * shown at once.
 *
 * The zoom steps: 0 the whole page in the window; from 1 the book's text
 * column (its inked part, found by drawing a few pages small: measure)
 * filling the window's width, times s_pct.  STEP_FIT is that width alone.
 *
 * Memory, from g_text, which a PDF uses only for one page's words: those
 * first (PDF_TEXT), then s_work, then the renderer's (fonts, pictures).
 * ===========================================================================
 */
#include "owl.h"
#include "pdfdraw.h"

#define PIX_MAX (800 * 600)
static u8 s_show[PIX_MAX];
static int s_shown;                      /* s_show holds a page at this window's size */
#define s_work (g_text + PDF_TEXT)
#define DRAW_MEM (TEXT_MAX - PDF_TEXT - PIX_MAX)
static PdfDrawer *s_d;
static u8 s_lut[256];
static int AX, AY, AW, AH;               /* the pages' place in the window, pixels */
static int w_page = -1, w_step, w_x, w_y, w_rough;   /* what s_work holds, whole */

static const u16 s_pct[STEP_MAX + 1] = { 0, 70, 85, 100, 115, 130, 150, 175, 200, 250, 300 };
static int s_ink[4] = { 0, 0, 1024, 1024 };   /* the text column, in 1024ths of the page: x0 y0 x1 y1 */
static int s_inked;                      /* measured for this book */

int pages_start(void)
{
    int g;
    if (s_d) return 1;                   /* once a book: its memory is the renderer's from then on */
    for (g = 0; g < 256; g++) s_lut[g] = (u8)(A_PAL_APP + (g * (A_PAL_APP_N - 1) + 127) / 255);
    w_page = -1;
    s_d = pdfdraw_init(s_work + PIX_MAX, DRAW_MEM, A->glyph);
    return s_d != 0;
}

/* Another book: the renderer and what was measured let go. */
void pages_stop(void)
{
    s_d = 0; w_page = -1; s_shown = 0; s_inked = 0;
    s_ink[0] = s_ink[1] = 0; s_ink[2] = s_ink[3] = 1024;
}

/* The pages' place: the window (cols x rows letters) but its frame and
 * the two lines under it.  Asking the window's size takes the picture
 * away, so it is asked only when the window is new or another size:
 * 1 then, and the page has to be drawn again. */
int pages_area(int cols, int rows)
{
    static int c0, r0;
    int sz, cw, ch, w, h;
    if (cols == c0 && rows == r0) return 0;
    c0 = cols; r0 = rows;
    sz = A->win_picture(0, 0, 0, 0, 0);
    cw = (sz >> 16) / cols; ch = (sz & 0xFFFF) / rows;
    w = cw * (cols - 2); h = ch * (rows - 4);
    if (w < 1 || h < 1) w = h = 1;
    if (w * h > PIX_MAX) h = PIX_MAX / w;
    AX = cw; AY = ch; AW = w; AH = h; w_page = -1; s_shown = 0;
    return 1;
}
int pages_cell_w(void) { return AX; }

/* ---- the text column ----------------------------------------------------------
 * A few pages from the book's middle (where the body is, not the cover)
 * drawn small, and the box round all their ink: margins left out.  A key
 * stops it (0, measured again next time); a page that takes more than two
 * seconds is the last one tried. */
#define MW 160
#define MH 208
static u32 s_t0;
static int s_late;
static PdfProgress s_go;
static int measure_go(void *ctx, int permille)
{
    if (s_go(ctx, permille)) return 1;
    if (A->ms() - s_t0 > 2000) { s_late = 1; return 1; }
    return 0;
}
int pages_measure(PdfProgress go, void *ctx)
{
    Pdf *p = pdf_handle();
    PdfView v;
    int n = g_nchap, pick[3], i, k, r, x, y, pw, ph, b[4] = { 1024, 1024, 0, 0 };
    if (s_inked) return 1;
    if (!s_d) return 0;
    pick[0] = n / 3; pick[1] = n / 2; pick[2] = 2 * n / 3;
    s_go = go; s_late = 0;
    w_page = -1;
    for (i = 0; i < 3 && !s_late; i++) {
        if ((i && pick[i] == pick[i - 1]) || !pdfdraw_size(p, pick[i], 0, MW, MH, &pw, &ph, 0) || pw < 8 || ph < 8) continue;
        memset(s_work, 255, MW * MH);
        v.zoom = 0; v.x = 0; v.y = 0;
        s_t0 = A->ms();
        r = pdfdraw_page(s_d, p, pick[i], s_work, MW, MH, MW, &v, measure_go, ctx);
        if (r == PDR_STOPPED && !s_late) return 0;
        if (r != PDR_OK) continue;
        for (y = 0; y < ph && y < MH; y++)
            for (x = 0; x < pw && x < MW; x++)
                if (s_work[y * MW + x] < 192) {
                    k = x * 1024 / pw; if (k < b[0]) b[0] = k;
                    k = (x + 1) * 1024 / pw; if (k > b[2]) b[2] = k;
                    k = y * 1024 / ph; if (k < b[1]) b[1] = k;
                    k = (y + 1) * 1024 / ph; if (k > b[3]) b[3] = k;
                }
    }
    s_inked = 1;
    if (b[2] - b[0] < 256 || b[3] <= b[1]) return 2;     /* no ink, or a sliver: the whole page */
    s_ink[0] = b[0] > 16 ? b[0] - 16 : 0;    s_ink[1] = b[1] > 16 ? b[1] - 16 : 0;
    s_ink[2] = b[2] < 1008 ? b[2] + 16 : 1024; s_ink[3] = b[3] < 1008 ? b[3] + 16 : 1024;
    return 2;
}
int pages_column(int i) { return s_ink[i]; }

/* The zoom of a step (16.16; 0: the whole page fits). */
static s32 zoom_of(Pdf *p, int page, int step)
{
    int pw, ph;
    s32 z;
    u32 c;
    if (step <= 0) return 0;
    if (step > STEP_MAX) step = STEP_MAX;
    if (!pdfdraw_size(p, page, 0, AW, 1 << 20, &pw, &ph, &z) || z < 1) return 0;
    c = (u32)(z > (1 << 20) ? 1 << 20 : z) * 1024u / (u32)(s_ink[2] - s_ink[0]);   /* the column fits the width */
    return (s32)(c * s_pct[step] / 100u);
}

/* The next step up (dir 1) or down (-1) that shows the page bigger than
 * the whole of it does; 0 going down past them; -1 if there is none. */
int pages_step(int page, int step, int dir)
{
    Pdf *p = pdf_handle();
    int pw, ph;
    s32 z0;
    if (!pdfdraw_size(p, page, 0, AW, AH, &pw, &ph, &z0)) return -1;
    for (step += dir; step > 0 && step <= STEP_MAX; step += dir)
        if (zoom_of(p, page, step) > z0 + z0 / 16) return step;
    return step == 0 ? 0 : -1;
}
int pages_pct(int step) { return step > 0 && step <= STEP_MAX ? s_pct[step] : 0; }

/* The view (vx, vy: the window's top left on the page so drawn) kept on
 * the page, or the page centred where it is smaller than the window.
 * *pw, *ph: the page's size so drawn.  0 if no such page. */
int pages_fit(int page, int step, int *vx, int *vy, int *pw, int *ph)
{
    Pdf *p = pdf_handle();
    if (!pdfdraw_size(p, page, zoom_of(p, page, step), AW, AH, pw, ph, 0)) return 0;
    *vx = *pw <= AW ? -(AW - *pw) / 2 : *vx < 0 ? 0 : *vx > *pw - AW ? *pw - AW : *vx;
    *vy = *ph <= AH ? -(AH - *ph) / 2 : *vy < 0 ? 0 : *vy > *ph - AH ? *ph - AH : *vy;
    return 1;
}
/* The text column on the page so drawn, in its pixels: x0 y0 x1 y1. */
void pages_ink(int page, int step, int box[4])
{
    int pw, ph, i;
    Pdf *p = pdf_handle();
    if (!pdfdraw_size(p, page, zoom_of(p, page, step), AW, AH, &pw, &ph, 0)) pw = ph = 0;
    for (i = 0; i < 4; i++) box[i] = !step ? (i < 2 ? 0 : i == 2 ? pw : ph) : s_ink[i] * (i & 1 ? ph : pw) / 1024;
}
int pages_view_w(void) { return AW; }
int pages_view_h(void) { return AH; }

int pages_ready(int page, int step, int vx, int vy)
{
    return page == w_page && step == w_step && vx == w_x && vy == w_y;
}

/* Into s_work; PDR_OK, PDR_STOPPED (go() said stop) or PDR_NOPAGE. */
int pages_draw(int page, int step, int vx, int vy, PdfProgress go, void *ctx)
{
    Pdf *p = pdf_handle();
    PdfView v;
    int r, w = AW, h = AH;
    if (!s_d || !AW) return PDR_NOPAGE;
    w_page = -1;
    memset(s_work, 96, (u32)AW * (u32)AH);   /* round the page: a dark grey */
    v.zoom = zoom_of(p, page, step); v.x = vx; v.y = vy;
    r = pdfdraw_page(s_d, p, page, s_work, AW, AH, AW, &v, go, ctx);
    if (w != AW || h != AH) return PDR_STOPPED;  /* the window changed meanwhile: drawn again */
    if (r == PDR_OK) { w_page = page; w_step = step; w_x = vx; w_y = vy; w_rough = pdfdraw_rough(s_d); }
    return r;
}

/* s_work's page in the window; its PDR_R_ bits. */
int pages_show(void)
{
    u32 i, n = (u32)AW * (u32)AH;
    for (i = 0; i < n; i++) s_show[i] = s_lut[s_work[i]];
    s_shown = 1;
    A->win_picture(AX, AY, AW, AH, s_show);
    return w_rough;
}

/* The page shown moved px pixels right, its right edge cut, for the pane
 * at its left (0: back in its place).  The copy is made in s_work, so
 * nothing may be drawn ahead meanwhile. */
void pages_aside(int px)
{
    int y, w = AW - px;
    if (!s_shown) { A->win_picture(0, 0, 0, 0, 0); return; }
    if (px <= 0 || w < 1) { A->win_picture(AX, AY, AW, AH, s_show); return; }
    w_page = -1;
    for (y = 0; y < AH; y++) memcpy(s_work + (u32)y * (u32)w, s_show + (u32)y * (u32)AW, (u32)w);
    A->win_picture(AX + px, AY, w, AH, s_work);
}

/* The page taken away.  The window is closed too, which has every cell
 * under it drawn again when owl opens it next (draw); taking the picture
 * away alone leaves its pixels where no cell changes. */
void pages_hide(void) { A->win_picture(0, 0, 0, 0, 0); A->win_close(); }
