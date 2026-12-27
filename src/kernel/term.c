/* ===========================================================================
 * term.c -- the terminal, drawn by hand, on whichever grid is in use.
 *
 * The face is a runtime choice, not a build-time one: the cell grid is
 * always allocated at the largest face's width and only as much of each
 * row is shown as the current face has columns.  So changing face costs
 * nothing and loses nothing, which matters because the only way to find
 * out how small text can get on a 1996 panel is to sit in front of one.
 *
 * A ring of cells holds both the visible screen and the scrollback, each
 * cell a character and a palette index.  The whole visible window is
 * redrawn every frame over whatever the background is doing, because the
 * background is always doing something.  Blank cells are skipped, which is
 * most of them, so a full redraw costs far less than the worst case.
 *
 * Every glyph gets a one-pixel drop shadow.  That single detail is what
 * keeps text readable against a moving field of colour, and it is not
 * optional on a laptop panel.
 * ===========================================================================
 */
#include "gen/version.h"
#include "flopos.h"
#include "io.h"

#define SCROLLBACK 200
/* Wide enough for the densest face on the biggest screen, since the grid
 * is allocated once and the screen can change under it. */
#define STRIDE     134

typedef struct {
    u16 ch;                              /* a character, wide ones too     */
    u8  col;
} Cell;

static const Face *s_face = &g_faces[1];   /* close, by default      */
static Cell *s_grid;                     /* SCROLLBACK rows of STRIDE      */
static u32   s_line;                     /* absolute row the cursor is on  */
static int   s_col;
static u8    s_colour = C_TEXT;
static int   s_view;                     /* rows scrolled back, 0 = bottom */
static int   s_zalgo;
static u8    s_style[SCROLLBACK];        /* one quirk per line of history  */
static int   s_quirks = 1;
static int   s_mute;                     /* say it down the wire only      */
static int   s_nocursor;                 /* nothing to type into here      */

static void style_birth(u32 abs);

/* Where the picture currently is and how big a glyph is drawn.  All of it
 * can change while the machine is running, so none of it is a constant. */
static int s_pitch = SCR_W, s_vw = SCR_W, s_vh = SCR_H, s_scale = 1;

/* Every glyph again at double size, built once.  Doing the smoothing per
 * glyph per frame would be a million comparisons a second for a picture
 * that never changes; doing it once costs two kilobytes. */
static u16 s_big[FONT_GLYPHS][10];
static int s_big_for = -1;

/* Small over fast: the whole font once a face, an app's letter as drawn. */
static __attribute__((optimize("Os"))) void big_of(const u8 *src, int w, int h, u16 *out)
{
    int col, row;
    for (col = 0; col < w * 2; col++) out[col] = 0;
    {
        for (col = 0; col < w; col++) {
            for (row = 0; row < h; row++) {
#define ON(cx, cy) ((cx) >= 0 && (cx) < w && (cy) >= 0 && (cy) < h && \
                    ((src[cx] >> (cy)) & 1))
                int p = ON(col, row);
                int a = ON(col, row - 1), b = ON(col + 1, row);
                int c = ON(col - 1, row), d = ON(col, row + 1);
                int e0 = p, e1 = p, e2 = p, e3 = p;
#undef ON
                /* Where a diagonal steps, fill the inside corner.  Blowing
                 * a letter up without this just makes bigger staircases.
                 * A straight left edge keeps its square corners, or D, B
                 * and E round off until D reads as O. */
                if (col > 0 && c == a && c != d && a != b) e0 = a;
                if (a == b && a != c && b != d) e1 = b;
                if (col > 0 && d == c && d != b && c != a) e2 = c;
                if (b == d && b != a && d != c) e3 = d;

                if (e0) out[col * 2]     |= (u16)(1u << (row * 2));
                if (e1) out[col * 2 + 1] |= (u16)(1u << (row * 2));
                if (e2) out[col * 2]     |= (u16)(1u << (row * 2 + 1));
                if (e3) out[col * 2 + 1] |= (u16)(1u << (row * 2 + 1));
            }
        }
    }
}

static void build_big(void)
{
    int g;
    for (g = 0; g < FONT_GLYPHS; g++) big_of(s_face->glyphs + g * s_face->w, s_face->w, s_face->h, s_big[g]);
    s_big_for = (int)(s_face - &g_faces[0]);
}

/* The sharp face's glyphs with their shading worked out, built once.
 * Each row is two bits a column, up to eight columns: 3 ink, 2 a stroke's
 * half-bright filling, 1 a diagonal's softened step, 0 nothing.
 *
 * At the screen's own pixels a stroke is one pixel thin and a diagonal
 * is a staircase.  The pixel to the right of each stroke gets the same
 * colour at half brightness -- unless it would fill a one-pixel gap
 * (m, w), which must stay open.  Where two pixels touch only at a corner,
 * the two empty corners between them get it dimmer still, which rounds
 * the step off.  Nothing is drawn outside the cell. */
static u16 (*s_fine)[8];                 /* FONT_GLYPHS of them, from the heap: the kernel's own memory is full */
static int s_fine_for = -1;

static __attribute__((optimize("Os"))) void fine_of(const Face *f, const u8 *src, u16 *out)
{
    int w = f->w, h = f->h, col, row;
    u8 lv[8][8];
    {
#define ON(cx, cy) ((cx) >= 0 && (cx) < w && (cy) >= 0 && (cy) < h && ((src[cx] >> (cy)) & 1))
        for (row = 0; row < 8; row++) for (col = 0; col < 8; col++) lv[row][col] = 0;
        for (col = 0; col < w; col++)
            for (row = 0; row < h; row++)
                if (ON(col, row)) lv[row][col] = 3;
        for (col = 0; col < w; col++)
            for (row = 0; row < h; row++)
                if (ON(col, row) && !ON(col + 1, row) && !ON(col + 2, row) && col + 1 < f->adv)
                    lv[row][col + 1] = 2;
        for (col = 0; col + 1 < w; col++)
            for (row = 0; row + 1 < h; row++) {
                int a = ON(col, row), b = ON(col + 1, row), c = ON(col, row + 1), d = ON(col + 1, row + 1);
                if (a && d && !b && !c) {                 /* a step down to the right */
                    if (lv[row][col + 1] < 1) lv[row][col + 1] = 1;
                    if (lv[row + 1][col] < 1) lv[row + 1][col] = 1;
                }
                if (b && c && !a && !d) {                 /* a step down to the left  */
                    if (lv[row][col] < 1) lv[row][col] = 1;
                    if (lv[row + 1][col + 1] < 1) lv[row + 1][col + 1] = 1;
                }
            }
#undef ON
        for (row = 0; row < 8; row++) {
            u16 v = 0;
            for (col = 7; col >= 0; col--) v = (u16)((v << 2) | lv[row][col]);
            out[row] = v;
        }
    }
}

static void build_fine(void)
{
    const Face *f = s_face;
    int g;
    if (f->h > 8 || f->adv > 8) return;
    if (!s_fine) s_fine = (u16 (*)[8])halloc(FONT_GLYPHS * 8 * sizeof(u16));
    for (g = 0; g < FONT_GLYPHS; g++) fine_of(f, f->glyphs + g * f->w, s_fine[g]);
    s_fine_for = (int)(s_face - &g_faces[0]);
}

static void geometry(void)
{
    s_pitch = vga_pitch();
    s_vw    = vga_width();
    s_vh    = vga_height();
    s_scale = s_face->sharp ? 1 : vga_scale();
    if (s_scale > 1 && s_big_for != (int)(s_face - &g_faces[0])) build_big();
    if (s_face->sharp && s_fine_for != (int)(s_face - &g_faces[0])) build_fine();
}

static int cols_now(void)
{
    int n = (s_vw - s_face->x0 * s_scale) / (s_face->adv * s_scale);
    return n > STRIDE ? STRIDE : n;
}

static int rows_now(void)
{
    int n = s_vh / (s_face->pitch * s_scale);
    return n > SCROLLBACK ? SCROLLBACK : n;
}

#define COLS cols_now()
#define ROWS rows_now()

const Face *term_face(void) { return s_face; }
int  term_cols(void) { geometry(); return COLS; }
int  term_rows(void) { geometry(); return ROWS; }
int  term_face_index(void) { return (int)(s_face - &g_faces[0]); }

int term_set_face(int n)
{
    if (n < 0) n = 0;
    if (n >= FACE_COUNT) n = FACE_COUNT - 1;
    s_face = &g_faces[n];
    geometry();
    if (s_scale > 1) build_big();
    if (s_col > COLS) s_col = COLS;
    s_view = 0;
    return n;
}

static Cell *row_of(u32 abs)
{
    return s_grid + (abs % SCROLLBACK) * STRIDE;
}

static void clear_row(u32 abs)
{
    Cell *r = row_of(abs);
    int i;
    for (i = 0; i < STRIDE; i++) { r[i].ch = ' '; r[i].col = 0; }
}

static void win_alloc(void);

void term_init(void)
{
    u32 i;
    s_grid = (Cell *)halloc(SCROLLBACK * STRIDE * sizeof(Cell));
    win_alloc();
    for (i = 0; i < SCROLLBACK; i++) clear_row(i);
    s_line = 0;
    s_col = 0;
    s_view = 0;
    s_colour = C_TEXT;
    style_birth(0);
}

void term_clear(void)
{
    u32 i;
    for (i = 0; i < SCROLLBACK; i++) clear_row(i);
    s_line = 0;
    s_col = 0;
    s_view = 0;
    style_birth(0);
}

void term_colour(u8 c) { s_colour = c; }

void term_zalgo(int on) { s_zalgo = on ? 1 : 0; }

/* ---- every line is born with an affliction ----------------------------
 * A line is given its treatment at the moment it comes into existence,
 * not when it is drawn, so it keeps the same one for as long as it stays
 * in the scrollback.  Styles that move are animated off the frame clock
 * rather than re-rolled, or the screen would simply seethe.
 */
#define ST_PLAIN   0
#define ST_GLITCH  1
#define ST_SHINE   2
#define ST_BOUNCE  3
#define ST_MONO    4
#define ST_RUNES   5
#define ST_SHIVER  6
#define ST_FADE    7
#define ST_RAINBOW 8
#define ST_COUNT   9

/* Text that came from somewhere else -- a web page -- is for reading, so
 * lines born while this is on are plain whatever the quirks are doing. */
static int s_plain;
void term_plain(int on) { s_plain = on; }

static void style_birth(u32 abs)
{
    u32 r = rnd();
    if (s_plain) { s_style[abs % SCROLLBACK] = ST_PLAIN; return; }
    /* Plain is weighted heavily. Every line being peculiar is just noise;
     * it is the ordinary ones in between that make the rest land. */
    s_style[abs % SCROLLBACK] =
        (u8)(((r >> 3) & 1) ? ST_PLAIN : (r % ST_COUNT));
}

void term_quirks(int on) { s_quirks = on ? 1 : 0; }
int  term_quirks_on(void) { return s_quirks; }

static void (*s_tap)(int c);              /* the HUD, while a command of its runs */
void term_tap(void (*fn)(int c)) { s_tap = fn; }

void term_newline(void)
{
    if (s_tap) s_tap('\n');
    /* The mirror lives here rather than in term_putc, because almost
     * nothing writes a newline as a character -- they call this. */
    if (serial_echo()) serial_putc('\n');
    if (s_mute) return;

    s_line++;
    s_col = 0;
    s_view = 0;                          /* any output returns to the end  */
    clear_row(s_line);
    style_birth(s_line);
}

/* While muted, everything still goes down the wire and nothing lands on
 * the screen.  The report is a page of hex and register values written
 * for me, and there is no reason to make somebody sit and watch it
 * scroll past on the machine itself. */
void term_mute(int on) { s_mute = on; }
int  term_muted(void) { return s_mute; }
void term_cursor(int on) { s_nocursor = !on; }

/* Hidden, only windows are drawn: the shell, locked behind the wizard. */
static int s_hidden;
void term_hide(int on) { s_hidden = on; }

void term_putc(int c)
{
    Cell *r;

    if (c == '\n') { term_newline(); return; }   /* mirrors on its own */
    if (s_tap) s_tap(c);

    /* Everything FLOPOS says to itself, it also says down the wire, so a
     * session can be watched live from another machine. */
    if (serial_echo()) serial_putc(c);

    if (s_mute) return;                  /* the report is not for here     */

    if (c == '\r') { s_col = 0; return; }
    if (c == '\t') {
        do { term_putc(' '); } while (s_col & 7);
        return;
    }
    if (s_col >= COLS) term_newline();

    r = row_of(s_line);
    r[s_col].ch  = (u16)c;
    r[s_col].col = s_colour;
    s_col++;
    s_view = 0;
}

void term_print(const char *s)
{
    int c;
    while ((c = ch_next(&s)) != 0) term_putc(c);
}

void term_printf(const char *fmt, ...)
{
    char buf[192];
    __builtin_va_list ap;

    __builtin_va_start(ap, fmt);
    fmt_vstr(buf, sizeof buf, fmt, ap);
    __builtin_va_end(ap);
    term_print(buf);
}

int  term_cursor_col(void) { return s_col; }

/* True when nothing has been written since the last clear, so callers can
 * avoid opening with a blank line on an empty screen. */
int  term_at_origin(void) { return s_line == 0 && s_col == 0; }

/* ---- frames ----------------------------------------------------------- *
 * The terminal is a stream, not a surface, so a frame here is three calls
 * that print their own rows into it rather than something drawn at a
 * coordinate.  That is enough to put a border round a block of text, which
 * is where every text interface starts, and it needs no cursor addressing
 * to go wrong.
 */
static void frame_run(int w, int left, int mid, int right)
{
    int i;
    term_putc(left);
    for (i = 0; i < w - 2; i++) term_putc(mid);
    term_putc(right);
}

void term_frame_top(int w, const char *title, int dbl)
{
    int base = dbl ? CH_FRAME2 : CH_FRAME;
    int i, n = 0;

    if (w > COLS) w = COLS;
    if (w < 4) w = 4;
    if (title) n = ch_count(title);
    if (n > w - 6) n = w - 6;

    term_putc(base | FR_DOWN | FR_RIGHT);
    if (n > 0) {
        term_putc(base | FR_LEFT | FR_RIGHT);
        term_putc(' ');
        const char *t = title;
        for (i = 0; i < n; i++) term_putc(ch_next(&t));
        term_putc(' ');
    }
    for (i = 0; i < w - 2 - (n > 0 ? n + 3 : 0); i++)
        term_putc(base | FR_LEFT | FR_RIGHT);
    term_putc(base | FR_DOWN | FR_LEFT);
    term_newline();
}

void term_frame_row(int w, const char *text, int dbl)
{
    int base = dbl ? CH_FRAME2 : CH_FRAME;
    int i, n = 0;

    if (w > COLS) w = COLS;
    if (w < 4) w = 4;
    if (text) n = ch_count(text);
    if (n > w - 4) n = w - 4;

    term_putc(base | FR_UP | FR_DOWN);
    term_putc(' ');
    { const char *t = text; for (i = 0; i < n; i++) term_putc(ch_next(&t)); }
    for (i = n; i < w - 4; i++) term_putc(' ');
    term_putc(' ');
    term_putc(base | FR_UP | FR_DOWN);
    term_newline();
}

void term_frame_bottom(int w, int dbl)
{
    int base = dbl ? CH_FRAME2 : CH_FRAME;
    if (w > COLS) w = COLS;
    if (w < 4) w = 4;
    frame_run(w, base | FR_UP | FR_RIGHT,
                 base | FR_LEFT | FR_RIGHT,
                 base | FR_UP | FR_LEFT);
    term_newline();
}

/* ---- scrollback ------------------------------------------------------- */
void term_scroll_view(int lines)
{
    int max = (int)(s_line > (u32)(SCROLLBACK - ROWS)
                    ? (u32)(SCROLLBACK - ROWS) : s_line);
    s_view += lines;
    if (s_view < 0) s_view = 0;
    if (s_view > max) s_view = max;
}

void term_scroll_home(void) { s_view = 0; }

/* ---- the input line lives in the terminal's current row ---------------
 * The shell writes a prompt, remembers the column it stopped at, and from
 * then on this rewrites everything to the right of it from the line editor
 * on every frame.  That way the input is part of the scrollback the moment
 * it is committed, and there is only one renderer.
 */
/* The next term_input_line shows characters a up to b as picked. */
static int s_pick_a = -1, s_pick_b = -1;
void term_input_pick(int a, int b) { s_pick_a = a; s_pick_b = b; }

/* A copy, seen: the picked block goes gold a moment. */
static u32 s_copied_at;
void term_pick_copied(void) { s_copied_at = ms_now() | 1; }
/* Where the picked cells are, for term_render to light them up: which
 * line, and its columns c0 up to c1. */
static u32 s_lit_line = ~0u;
static int s_lit_c0, s_lit_c1;

void term_input_line(int from_col, const char *s, int caret, u8 colour)
{
    Cell *r = row_of(s_line);
    int avail = COLS - from_col;
    int off = 0, i, c;

    if (avail <= 0) return;

    /* Slide the window so the caret stays on screen on a long line. */
    if (caret >= avail) off = caret - avail + 1;

    for (i = 0; i < off && ch_next(&s); i++) ;
    for (i = 0; i < avail; i++) {
        c = ch_next(&s);                 /* 0 at the end, and stays there  */
        r[from_col + i].ch  = c ? (u16)c : ' ';
        r[from_col + i].col = !c ? 0 : colour;
    }
    s_lit_line = ~0u;
    if (s_pick_a >= 0 && s_pick_b > s_pick_a) {
        s_lit_line = s_line;
        s_lit_c0 = from_col + (s_pick_a > off ? s_pick_a - off : 0);
        s_lit_c1 = from_col + s_pick_b - off;
    }
    s_pick_a = s_pick_b = -1;            /* once: the next drawing asks again */
    s_col = from_col + (caret - off);
    if (s_col > COLS) s_col = COLS;
}


/* What accretes around a character once the place has turned.
 *
 * The glyph itself is never drawn differently -- that is the whole
 * difference between this and illegibility.  Everything here grows into
 * the space between the lines and over its neighbours: strokes rather
 * than specks, several per character, some of them long enough to reach
 * into the row above or below.
 *
 * Every mark is derived from the character, where it sits, and a phase
 * that turns over about twice a second.  So it writhes slowly rather than
 * seething at frame rate, which is both far more unpleasant to look at
 * and much easier to read through.
 */
static void zalgo_marks(u8 *dst, int x, int y, int ch, int col, int row, u32 t)
{
    u32 h;
    int n, i;

    if (ch == ' ' || ch == 0) return;

    h = (u32)(ch * 2654435761u) ^ (u32)(col * 40503u)
      ^ (u32)(row * 2246822519u);
    h ^= (t >> 9) * 2654435761u;         /* the slow writhe                */

    n = 4 + (int)(h & 7);

    for (i = 0; i < n; i++) {
        int mx, up, d, len, k;
        u8 ink;

        h = h * 1664525u + 1013904223u;
        mx  = x + (int)((h >> 7) % (u32)s_face->w);
        up  = (int)(h & 1);
        d   = 1 + (int)((h >> 9) % 7);
        len = 1 + (int)((h >> 13) % 3);
        if (((h >> 17) & 15) == 0) len += 6;   /* occasionally, a tendril */
        /* Text-weight ink, not shadow.  Once the place has turned, the
         * palette is its own negative and the shadow colour comes back as
         * near-white -- which makes every mark vanish against the lighter
         * parts of the screen.  These two invert to something that still
         * contrasts wherever it lands. */
        ink = ((h >> 21) & 3) ? C_DIM : C_TEXT;

        if (mx < 0 || mx >= s_pitch) continue;
        for (k = 0; k < len; k++) {
            int my = up ? (y - d - k) : (y + s_face->pitch - 1 + d + k);
            if (my < 0 || my >= s_vh) break;
            dst[my * s_pitch + mx] = ink;
        }
    }
}

/* An alphabet of our own.
 *
 * A line in this style is not translated into anything -- the letters are
 * all still there, in order.  They are simply written in a script this
 * machine made up: a stem with ticks hung off it, the pattern of ticks
 * decided by which letter it is.  Consistent enough to work out, foreign
 * enough to stop you reading it by accident.
 */
static void rune_cols(int letter, u8 *cols)
{
    int w = s_face->w, h = s_face->h;
    int mid = w / 2;
    int t = 1, b = h - 3;                /* the stem's extent              */
    int md = (t + b) / 2;
    int l1 = mid - 1, l2 = mid >= 2 ? mid - 2 : 0;
    int r1 = mid + 1, r2 = mid + 2 < w ? mid + 2 : w - 1;
    int i, k;

    for (i = 0; i < w; i++) cols[i] = 0;
    for (k = t; k <= b; k++) cols[mid] |= (u8)(1 << k);

    if (letter & 1)  { cols[l1] |= (u8)(1 << md); cols[l2] |= (u8)(1 << (md + 1)); }
    if (letter & 2)  { cols[r1] |= (u8)(1 << md); cols[r2] |= (u8)(1 << (md - 1)); }
    if (letter & 4)  { cols[l1] |= (u8)(1 << b);  cols[l2] |= (u8)(1 << b); }
    if (letter & 8)  { cols[r1] |= (u8)(1 << t);  cols[r2] |= (u8)(1 << t); }
    if (letter & 16) { cols[l1] |= (u8)(1 << t);  cols[r1] |= (u8)(1 << t); }
    if (letter >= 16) {                  /* a longer stem for the back half */
        cols[mid] |= (u8)(1 << (t - 1 > 0 ? t - 1 : 0));
        cols[mid] |= (u8)(1 << (b + 1 < h ? b + 1 : h - 1));
    }
}

static void blit_cols(u8 *dst, int x, int y, const u8 *g, u8 colour)
{
    int col, row, sx, sy, h = s_face->h;

    for (col = 0; col < s_face->w; col++) {
        u8 bits = g[col];
        for (row = 0; row < h; row++) {
            if (!((bits >> row) & 1)) continue;
            for (sy = 0; sy < s_scale; sy++) {
                int py = y + row * s_scale + sy;
                if (py < 0 || py >= s_vh) continue;
                for (sx = 0; sx < s_scale; sx++) {
                    int px = x + col * s_scale + sx;
                    if (px < 0 || px >= s_vw) continue;
                    dst[py * s_pitch + px] = colour;
                }
            }
        }
    }
}

/* Work out how one cell of a line is to be drawn.  Returns 1 if the glyph
 * has been replaced wholesale and sits in runes. */
static int style_cell(u8 st, int c, u32 abs, u32 t,
                      int *ch, u8 *colour, int *dx, int *dy, u8 *runes)
{
    u32 h;

    switch (st) {
    case ST_GLITCH:
        /* Runs of the line tear sideways, and re-tear a few times a
         * second rather than every frame. */
        h = (u32)((c >> 2) * 2654435761u) ^ (abs * 40503u)
          ^ ((t >> 7) * 2246822519u);
        if ((h & 7) == 0) {
            *dx = (int)((h >> 3) & 3) - 1;
            *colour = (u8)(PAL_ACCENT + ((h >> 5) & 15) + 8);
        }
        break;

    case ST_SHINE:
        *colour = (u8)(PAL_BRIGHT + (((c * 3) + (int)(t >> 5)) & (PAL_BRIGHT_N - 1)));
        break;

    case ST_BOUNCE: {
        int ph = (int)((t >> 3) + (u32)(c & 1) * (SINLEN / 2));
        *dy = (SIN(ph) * 2) >> 12;
        break;
    }

    case ST_MONO:
        *colour = (u8)(PAL_GREY + PAL_GREY_N - 4);
        break;

    case ST_RUNES:
        if (*ch >= 'a' && *ch <= 'z') { rune_cols(*ch - 'a', runes); return 1; }
        if (*ch >= 'A' && *ch <= 'Z') { rune_cols(*ch - 'A', runes); return 1; }
        break;

    case ST_SHIVER:
        h = (abs * 2654435761u) ^ ((t >> 6) * 40503u);
        *dx = (int)(h & 1) - (int)((h >> 1) & 1);
        *dy = (int)((h >> 2) & 1) - (int)((h >> 3) & 1);
        break;

    case ST_FADE: {
        int k = (PAL_TEXT_N - 1) - (c * (PAL_TEXT_N - 1)) / COLS;
        if (k < 2) k = 2;
        *colour = (u8)(PAL_TEXT + k);
        break;
    }

    case ST_RAINBOW:
        /* Letter by letter round the neon loop, which turns by itself;
         * the letters walk along it as well, so it moves even where the
         * loop's turning is not seen. */
        *colour = (u8)(PAL_NEON + ((c + (int)(t >> 9)) & (PAL_NEON_N - 1)));
        break;

    default:
        break;
    }
    return 0;
}

/* Frames shine: every frame piece of FLOPOS's own (0x90..0xAF), whoever
 * draws it, is coloured from a loop of sixteen neon colours by where it
 * is on the screen (down the diagonal, so neighbouring cells join), with
 * every other pixel taken half a band on, which blends the bands.  The loop itself turns in the
 * palette (mood_neon), so the shimmer costs no drawing at all.  A colour
 * of -1 asks for the neon; a text's box lines (CH_BOXES) pass their ink,
 * as a DOS text has no colours. */
#define NEON(x, y) ((u8)(PAL_NEON + ((((x) + (y) + ((((x) ^ (y)) & 1) << 3)) >> 4) & (PAL_NEON_N - 1))))

static void hrun(u8 *dst, int x0, int x1, int y, int colour)
{
    if (y < 0 || y >= s_vh) return;
    if (x0 < 0) x0 = 0;
    if (x1 >= s_pitch) x1 = s_pitch - 1;
    for (; x0 <= x1; x0++) dst[y * s_pitch + x0] = colour < 0 ? NEON(x0, y) : (u8)colour;
}

static void vrun(u8 *dst, int x, int y0, int y1, int colour)
{
    if (x < 0 || x >= s_pitch) return;
    if (y0 < 0) y0 = 0;
    if (y1 >= s_vh) y1 = s_vh - 1;
    for (; y0 <= y1; y0++) dst[y0 * s_pitch + x] = colour < 0 ? NEON(x, y0) : (u8)colour;
}

/* Frames, rules and shading are drawn to the cell instead of being carried
 * in a glyph.  A stroke the width of the ink cannot reach the stroke in the
 * next cell, and a frame with a seam every few pixels is not a frame; and
 * doing it as geometry means every face gets frames for free, at whatever
 * size it happens to be, with no art to redraw.
 *
 * The low four bits say which arms the cell puts out, so a corner is two
 * of them, a tee is three, and there is no table to keep straight.  Past
 * one byte (an app's DOS text, lib/textfile), CH_BOXES says which of them
 * are double too, and CH_PART and CH_QUARTERS fill part of the cell. */
static __attribute__((noinline, optimize("Os"))) void cell_fill(u8 *dst, int x, int y, int x0, int y0, int x1, int y1, int ch, u8 colour)
{
    int px, py;
    for (py = y0; py < y1; py++) {
        int ay = y + py;
        if (ay < 0 || ay >= s_vh) continue;
        for (px = x0; px < x1; px++) {
            int ax = x + px, on;
            if (ax < 0 || ax >= s_pitch) continue;
            /* Keyed to absolute position, not to the cell, so that
             * neighbouring cells of the same shade tile seamlessly. */
            switch (ch) {
            case CH_SHADE1: on = !(ax & 1) && !(ay & 1);  break;
            case CH_SHADE2: on = ((ax ^ ay) & 1) == 0;    break;
            case CH_SHADE3: on = (ax & 1) || (ay & 1);    break;
            default:        on = 1;                       break;
            }
            if (on) dst[ay * s_pitch + ax] = colour;
        }
    }
}

static __attribute__((noinline, optimize("Os"))) void blit_cell(u8 *dst, int x, int y, int ch, u8 colour)
{
    int w = s_face->adv * s_scale, h = s_face->pitch * s_scale;
    int mx = x + (w - 1) / 2, my = y + (h - 1) / 2;
    int m = ch & 15, d, k, ink = -1;

    if (ch >= CH_QUARTERS) {
        for (k = 0; k < 4; k++)
            if (ch >> k & 1) cell_fill(dst, x, y, k & 1 ? w / 2 : 0, k & 2 ? h / 2 : 0, k & 1 ? w : w / 2, k & 2 ? h : h / 2, CH_FILL, colour);
        return;
    }
    if (ch >= CH_PART) {                     /* m eighths, from the foot, the left, the top or the right */
        k = ch >> 4 & 3;
        cell_fill(dst, x, y, k == 3 ? w - (w * m + 4) / 8 : 0, k ? 0 : h - (h * m + 4) / 8,
                  k == 1 ? (w * m + 4) / 8 : w, k == 2 ? (h * m + 4) / 8 : h, CH_FILL, colour);
        return;
    }
    if (ch >= CH_BOXES) d = ch >> 4 & 15, ink = colour;
    else if (ch == CH_BAR) { cell_fill(dst, x, y, 0, h / 4, w, h, CH_FILL, colour); return; }   /* rows of bars stay apart */
    else if (ch >= CH_SHADE1) { cell_fill(dst, x, y, 0, 0, w, h, ch, colour); return; }
    else d = (ch & 0xF0) == CH_FRAME2 ? 15 : 0;

    /* A double arm is two strokes a pixel either side of where the single
     * one goes.  They run a pixel past the centre where the arms across
     * them are double too, so a corner closes instead of leaving its elbow
     * hanging open; a single arm, to meet the double ones across it. */
    {
        int oh = (d & (FR_UP | FR_DOWN)) != 0, ov = (d & (FR_LEFT | FR_RIGHT)) != 0;
        for (k = -1; k <= 1; k++) {
            int a = k ? d : ~d;                  /* the arms drawn here: double ones off the centre, single ones on it */
            if (m & a & FR_LEFT)  hrun(dst, x, mx + oh, my + k, ink);
            if (m & a & FR_RIGHT) hrun(dst, mx - oh, x + w - 1, my + k, ink);
            if (m & a & FR_UP)    vrun(dst, mx + k, y, my + ov, ink);
            if (m & a & FR_DOWN)  vrun(dst, mx + k, my - ov, y + h - 1, ink);
        }
    }
}

/* A text colour at about half its brightness: the same ramp, further
 * down.  0 for colours that are not on a ramp (keys, the fixed ones). */
static u8 soft_of(u8 c, int twentieths)
{
    static const u8 ramp[][2] = { { PAL_TEXT, PAL_TEXT_N }, { PAL_BRIGHT, PAL_BRIGHT_N },
                                  { PAL_ACCENT, PAL_ACCENT_N }, { PAL_GREY, PAL_GREY_N } };
    unsigned i;
    for (i = 0; i < sizeof ramp / sizeof *ramp; i++)
        if (c >= ramp[i][0] && c < ramp[i][0] + ramp[i][1])
            return (u8)(ramp[i][0] + (c - ramp[i][0]) * twentieths / 20);
    return 0;
}

/* A shaded face's letter: its rows (two bits a pixel) and how many. */
static __attribute__((noinline)) const u16 *shaded(int gi, int *rows)
{
    const Face *f = s_face;
    if (f->lv) { *rows = f->lh; return f->lv + gi * f->lh; }
    if (f->sharp && s_fine_for == (int)(f - &g_faces[0])) { *rows = f->h; return s_fine[gi]; }
    return 0;
}

/* The ink's width and height on the screen. */
static int ink_w(void) { return s_face->lv ? s_face->adv - 1 : s_face->w * s_scale; }

/* Korean at the screen's own pixels, in the middle of the cell, where a
 * cell has the room (eight by twelve: every face on the big screen but
 * fine).  0 where it has not, and the font's '?' is drawn instead. */
static int blit_hangul(u8 *dst, int x, int y, int c, u8 colour)
{
    u16 r[11];
    int cw = s_face->adv * s_scale, ch = s_face->pitch * s_scale, row, col;
    if (c < 0x3131 || cw < 8 || ch < 12 || !hangul_rows(c, r)) return 0;
    x += (cw - 8) / 2;
    y += (ch - 12) / 2;
    for (row = 0; row < 11; row++) {
        u8 *q = dst + (y + row) * s_pitch + x;
        if (y + row < 0 || y + row >= s_vh) continue;
        for (col = 0; col < 7; col++)
            if ((r[row] >> col) & 1 && x + col >= 0 && x + col < s_pitch) q[col] = colour;
    }
    return 1;
}

/* An app's own letters (term_letters), in its memory for as long as it
 * runs: 32 bytes each, as app.h's letters says. */
static const u8 *s_lt;
static int s_lt_n;

void term_letters(const u8 *art, int n) { s_lt = art; s_lt_n = n; }

static int is_letter(int c) { return (unsigned)(c - CH_LETTER) < (unsigned)s_lt_n; }

/* An app's letter in the face now: its columns, and in *g its rows at
 * double size or shaded (made in own, or the easy face's it carries); 0
 * when it is drawn plain. */
static __attribute__((noinline, optimize("Os"))) const u8 *letter_of(int c, u16 *own, const u16 **g, int *lh)
{
    const Face *f = s_face;
    const u8 *lt = s_lt + (c - CH_LETTER) * 32, *cols = lt + (f->w == 4 ? 27 : 22);
    *g = 0;
    if (s_scale > 1) big_of(cols, f->w, f->h, own), *g = own;
    else if (f->lv) *lh = f->lh, *g = (const u16 *)lt;
    else if (f->sharp && s_fine_for == (int)(f - &g_faces[0])) *lh = f->h, fine_of(f, cols, own), *g = own;
    return cols;
}

static void blit_glyph(u8 *dst, int x, int y, int c, u8 colour)
{
    const Face *f = s_face;
    u8 *p = dst + y * s_pitch + x;
    int col, lh = 0;
    const u8 *cols;
    const u16 *g;
    u16 own[10];

    if (is_letter(c)) cols = letter_of(c, own, &g, &lh);
    else {
        int gi;
        if (c >= 0x3131 && blit_hangul(dst, x, y, c, colour)) return;
        gi = glyph_index(c);
        cols = f->glyphs + gi * f->w;
        g = s_scale > 1 ? s_big[gi] : shaded(gi, &lh);
    }

    if (s_scale > 1) {
        for (col = 0; col < f->w * 2; col++) {
            u16 bits = g[col];
            u8 *q = p + col;
            while (bits) {
                if (bits & 1) *q = colour;
                bits >>= 1;
                q += s_pitch;
            }
        }
        return;
    }

    if (g) {
        /* Three brightnesses: the ink, the half-bright pixels that fill
         * out a stroke, the dimmer ones that round off a curve. */
        u8 shade[4];
        int row;
        shade[0] = 0;
        shade[3] = colour;
        shade[2] = soft_of(colour, 12);
        shade[1] = soft_of(colour, 7);
        for (row = 0; row < lh; row++) {
            u16 lv = g[row];
            u8 *q = p + row * s_pitch;
            for (col = 0; lv; col++, lv >>= 2) {
                u8 v = shade[lv & 3];
                if (v && x + col < s_vw) q[col] = v;
            }
        }
        return;
    }

    for (col = 0; col < f->w; col++) {
        u8 bits = cols[col];
        u8 *q = p + col;
        while (bits) {
            if (bits & 1) *q = colour;
            bits >>= 1;
            q += s_pitch;
        }
    }
}

/* ---- a window over the terminal ----------------------------------------
 * The terminal is a stream: things are printed into it and scroll away.
 * A window is the other thing a text interface needs -- a block of cells
 * at fixed places that can be drawn, changed and redrawn while the stream
 * carries on underneath.  It is drawn on top of the terminal every frame,
 * opaque, with a shadow, at whatever size the current face and screen are,
 * so it looks the same at 320x200 and 800x600.
 *
 * One at a time, which is all a modal menu needs.  Cells carry their own
 * background as well as their own colour, so a highlighted row is just a
 * row of cells with a lighter background.
 */
#define WIN_W 134
#define WIN_H 67
/* Taken from the heap in term_init, as are the copies below: together they
 * are too big to sit in the kernel's own memory under 0x70000. */
static u16 (*s_win_ch)[WIN_W];
static u8  (*s_win_fg)[WIN_W], (*s_win_bg)[WIN_W];
static u8  (*s_win_at)[WIN_W];           /* bold, italic, underline        */
static int s_win_on, s_win_c, s_win_r, s_win_w, s_win_h;
static int s_win_bare;                   /* no paper, no shadow             */

/* Drawing only what changed.  When a window with paper covers the whole
 * screen -- browzer, write -- nothing under it can be seen, so nothing
 * under it is drawn (main.c), and the window itself is drawn only where a
 * cell differs from how it was drawn last time; the rows touched are
 * kept, so only those go to the card.  The picture is the same to the
 * pixel; the machine does a small part of the work. */
static u16 (*s_dr_ch)[WIN_W];
static u8  (*s_dr_fg)[WIN_W], (*s_dr_bg)[WIN_W], (*s_dr_at)[WIN_W];
static int s_win_fresh = 1;              /* draw every cell next time       */
static int s_cover;                      /* pixel rows the HUD covers: see term_cover */

static void win_alloc(void)
{
    s_win_ch = (u16 (*)[WIN_W])halloc(WIN_H * WIN_W * sizeof(u16));
    s_dr_ch  = (u16 (*)[WIN_W])halloc(WIN_H * WIN_W * sizeof(u16));
    s_win_fg = (u8 (*)[WIN_W])halloc(WIN_H * WIN_W);
    s_win_bg = (u8 (*)[WIN_W])halloc(WIN_H * WIN_W);
    s_win_at = (u8 (*)[WIN_W])halloc(WIN_H * WIN_W);
    s_dr_fg  = (u8 (*)[WIN_W])halloc(WIN_H * WIN_W);
    s_dr_bg  = (u8 (*)[WIN_W])halloc(WIN_H * WIN_W);
    s_dr_at  = (u8 (*)[WIN_W])halloc(WIN_H * WIN_W);
}
static int s_open_w, s_open_h, s_open_c, s_open_r;   /* the window as last opened */
/* An app's picture over the window (term_win_picture): in the app's own
 * memory, drawn again whenever a cell under it is. */
static const u8 *s_pic;
static int s_pic_x, s_pic_y, s_pic_w, s_pic_h, s_pic_new;
static int s_pic_clear;                  /* colour 0 lets the cells under it show (owl's books) */
static int s_dirty_y0 = -1, s_dirty_y1 = -1;   /* pixel rows drawn this frame */


int term_win_open(int w, int h)
{
    int x, y;

    geometry();
    if (w > COLS) w = COLS;              /* the whole screen, if asked     */
    if (h > ROWS) h = ROWS;
    if (w > WIN_W) w = WIN_W;
    if (h > WIN_H) h = WIN_H;
    s_win_w = w;
    s_win_h = h;
    s_win_c = (COLS - w) / 2;
    s_win_r = (ROWS - h) / 2;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            s_win_ch[y][x] = ' ';
            s_win_fg[y][x] = C_TEXT;
            s_win_bg[y][x] = WIN_PAPER;
            s_win_at[y][x] = 0;
        }
    /* Drawn whole only when it is new, or has moved or changed size.  An
     * app opening the same window again to redraw its contents -- browzer
     * does, every time -- needs only the cells that differ, which the
     * shadow arrays find. */
    if (!s_win_on || s_win_bare || w != s_open_w || h != s_open_h || s_win_c != s_open_c || s_win_r != s_open_r)
        s_win_fresh = 1, s_pic = 0;
    s_open_w = w; s_open_h = h; s_open_c = s_win_c; s_open_r = s_win_r;
    s_win_on = 1;
    s_win_bare = 0;
    return w;
}

/* A window with nothing behind it: every cell starts clear, so the screen
 * shows through wherever nothing is put, and the window casts no shadow.
 * Cells given a paper of their own still get it. */
void term_win_bare(void)
{
    int x, y;
    for (y = 0; y < s_win_h; y++)
        for (x = 0; x < s_win_w; x++) s_win_at[y][x] = ATTR_CLEAR;
    s_win_bare = 1;
}

void term_win_close(void) { s_win_on = 0; s_win_fresh = 1; s_pic = 0; }

/* The window's size in pixels, width << 16 | height; and the picture to
 * lay over it from now on (0: none). */
int term_win_picture(int x, int y, int w, int h, const u8 *pix)
{
    if (s_pic_clear || h < 0) s_win_fresh = 1;   /* the cells a see-through one lay over: drawn again */
    s_pic_clear = h < 0;
    if (h < 0) h = -h;
    s_pic = pix; s_pic_x = x; s_pic_y = y; s_pic_w = w; s_pic_h = h; s_pic_new = 1;
    return (s_win_w * s_face->adv * s_scale) << 16 | (s_win_h * s_face->pitch * s_scale);
}

/* Does a window with paper cover every cell of the screen?  A cell left
 * clear would show what is under it, so then it does not count. */
int term_win_covers(void)
{
    int x, y;
    if (!s_win_on || s_win_bare || s_win_w < COLS || s_win_h < ROWS || s_view) return 0;
    for (y = 0; y < s_win_h; y++)
        for (x = 0; x < s_win_w; x++)
            if (s_win_at[y][x] & ATTR_CLEAR) return 0;
    return 1;
}

/* The rows of pixels drawn since last asked: 0 if none. */
int term_dirty_rows(int *y0, int *y1)
{
    int any = s_dirty_y0 >= 0;
    *y0 = s_dirty_y0; *y1 = s_dirty_y1;
    s_dirty_y0 = s_dirty_y1 = -1;
    return any;
}

/* The same, without forgetting them: for the HUD, which draws over them. */
int term_dirty_peek(int *y0, int *y1)
{
    *y0 = s_dirty_y0; *y1 = s_dirty_y1;
    return s_dirty_y0 >= 0;
}

static void dirty(int y0, int y1)
{
    if (y0 < 0) y0 = 0;
    if (y1 >= s_vh) y1 = s_vh - 1;
    if (y1 < y0) return;
    if (s_dirty_y0 < 0 || y0 < s_dirty_y0) s_dirty_y0 = y0;
    if (y1 > s_dirty_y1) s_dirty_y1 = y1;
}
int  term_win_width(void)  { return s_win_w; }
int  term_win_height(void) { return s_win_h; }

void term_win_put_at(int x, int y, int ch, u8 fg, u8 bg, u8 attr)
{
    if (x < 0 || y < 0 || x >= s_win_w || y >= s_win_h) return;
    s_win_ch[y][x] = (u16)ch;
    s_win_fg[y][x] = fg;
    s_win_bg[y][x] = bg;
    s_win_at[y][x] = attr;
}

void term_win_put(int x, int y, int ch, u8 fg, u8 bg)
{
    term_win_put_at(x, y, ch, fg, bg, 0);
}


u8 g_key_colour = PAL_KEY;              /* green, unless a program has asked for its own look */
/* \1 in the text turns green on, for a key to press, and off again.
 * Text never runs onto the frame at the sides: what does not fit is left
 * out.  (A program's name sits in the top edge, where it belongs.) */
int term_win_text(int x, int y, const char *t, u8 fg, u8 bg)
{
    int key = 0, c;
    while (x < s_win_w - 1 && (c = ch_next(&t)) != 0) {
        if (c == 1) { key = !key; continue; }
        if (x >= 1) term_win_put(x, y, c, key ? g_key_colour : fg, bg);
        x++;
    }
    return x;
}

/* A row cleared to one background, from x to the right edge less one. */
void term_win_band(int y, int x0, int x1, u8 bg)
{
    int x;
    for (x = x0; x <= x1; x++) term_win_put(x, y, ' ', C_TEXT, bg);
}

/* The border, with a title let into the top edge. */
void term_win_frame(const char *title, u8 fg)
{
    int x, y, w = s_win_w, h = s_win_h;

    for (x = 1; x < w - 1; x++) {
        term_win_put(x, 0, FR_H, fg, WIN_PAPER);
        term_win_put(x, h - 1, FR_H, fg, WIN_PAPER);
    }
    for (y = 1; y < h - 1; y++) {
        term_win_put(0, y, FR_V, fg, WIN_PAPER);
        term_win_put(w - 1, y, FR_V, fg, WIN_PAPER);
    }
    term_win_put(0, 0, FR_TL, fg, WIN_PAPER);
    term_win_put(w - 1, 0, FR_TR, fg, WIN_PAPER);
    term_win_put(0, h - 1, FR_BL, fg, WIN_PAPER);
    term_win_put(w - 1, h - 1, FR_BR, fg, WIN_PAPER);
    if (title && *title) {
        term_win_put(2, 0, ' ', fg, WIN_PAPER);
        x = term_win_text(3, 0, title, C_BRIGHT, WIN_PAPER);
        term_win_put(x, 0, ' ', fg, WIN_PAPER);
    }
}

/* A glyph, bold and/or italic.  Bold is the classic trick: drawn twice,
 * one pixel apart.  Italic slants it: the top third shifted right by two
 * pixels' worth, the middle by one, the bottom left where it was -- the
 * bottom stays put so letters still sit on their line. */
static void blit_styled(u8 *dst, int x, int y, int c, u8 colour, u8 attr)
{
    const Face *f = s_face;
    int cols = f->w * s_scale, rows = f->h * s_scale, col, row;

    if (!(attr & (ATTR_BOLD | ATTR_ITALIC)) || c >= CH_LETTER) { blit_glyph(dst, x, y, c, colour); return; }   /* an app's letter: as it is */
    if (c >= 0x3131 && blit_hangul(dst, x, y, c, colour)) return;   /* Korean has no bold or italic */

    {
        /* A shaded letter: each row's shades, made one pixel wider for
         * bold (the brighter of the two wins) and slid right for italic. */
        int lh;
        const u16 *g = shaded(glyph_index(c), &lh);
        if (g) {
            u8 shade[4], lv[12];
            shade[0] = 0; shade[3] = colour;
            shade[2] = soft_of(colour, 12); shade[1] = soft_of(colour, 7);
            for (row = 0; row < lh; row++) {
                int k, sh = (attr & ATTR_ITALIC) ? (row < lh / 3 ? 2 : row < 2 * lh / 3 ? 1 : 0) : 0;
                u16 v = g[row];
                for (k = 0; k < 12; k++) lv[k] = 0;
                for (k = 0; k < 8; k++, v >>= 2) {
                    u8 l = (u8)(v & 3);
                    if (l > lv[k]) lv[k] = l;
                    if ((attr & ATTR_BOLD) && l > lv[k + 1]) lv[k + 1] = l;
                }
                for (k = 0; k < 10; k++) {
                    int px = x + k + sh, py = y + row;
                    u8 o = shade[lv[k]];
                    if (o && px >= 0 && px < s_vw && py >= 0 && py < s_vh) dst[py * s_pitch + px] = o;
                }
            }
            return;
        }
    }

    for (col = 0; col < cols; col++) {
        u32 bits = s_scale > 1 ? s_big[glyph_index(c)][col]
                               : f->glyphs[glyph_index(c) * f->w + col];
        for (row = 0; row < rows && bits; row++, bits >>= 1) {
            int px, py;
            if (!(bits & 1)) continue;
            px = x + col;
            py = y + row;
            if (attr & ATTR_ITALIC) px += s_scale * (row < rows / 3 ? 2 : row < 2 * rows / 3 ? 1 : 0);
            if (px >= 0 && px < s_vw && py >= 0 && py < s_vh) {
                dst[py * s_pitch + px] = colour;
                if ((attr & ATTR_BOLD) && px + 1 < s_vw) dst[py * s_pitch + px + 1] = colour;
            }
        }
    }
}

static void fill_rect(u8 *dst, int x, int y, int w, int h, u8 colour)
{
    int r;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > s_vw) w = s_vw - x;
    if (y + h > s_vh) h = s_vh - y;
    if (w <= 0 || h <= 0) return;
    for (r = 0; r < h; r++) memset8(dst + (y + r) * s_pitch + x, colour, (usize)w);
}

/* The app's picture, cut to the window (which is on the screen), if it is
 * new or anything drawn lately may lie under it. */
static __attribute__((noinline, optimize("Os"))) void pic_draw(u8 *dst, int ox, int oy, int ww, int wh)
{
    int y, x0 = s_pic_x < 0 ? 0 : s_pic_x, y0 = s_pic_y < 0 ? 0 : s_pic_y;
    int x1 = s_pic_x + s_pic_w, y1 = s_pic_y + s_pic_h;
    if (!s_pic || !(s_pic_new || (s_dirty_y0 >= 0 && s_dirty_y0 < oy + y1 && s_dirty_y1 >= oy + s_pic_y))) return;
    s_pic_new = 0;
    if (x1 > ww) x1 = ww;
    if (y1 > wh) y1 = wh;
    if (x1 <= x0 || y1 <= y0) return;
    for (y = y0; y < y1; y++) {
        u8 *d = dst + (oy + y) * s_pitch + ox + x0;
        const u8 *p = s_pic + (y - s_pic_y) * s_pic_w + (x0 - s_pic_x);
        int x;
        if (!s_pic_clear) memcpy8(d, p, (usize)(x1 - x0));
        else for (x = 0; x < x1 - x0; x++) if (p[x]) d[x] = p[x];
    }
    dirty(oy + y0, oy + y1 - 1);
}

static void render_window(u8 *dst, int only_changed)
{
    const Face *f = s_face;
    int cw = f->adv * s_scale, ch = f->pitch * s_scale;
    int ox = (f->x0 + s_win_c * f->adv) * s_scale;
    int oy = s_win_r * f->pitch * s_scale;
    int x, y;

    if (!only_changed) dirty(0, s_vh - 1);

    /* A shadow down the right and along the bottom, half a cell deep, so
     * the window sits on the screen rather than in it. */
    if (!s_win_bare && !only_changed) {
        fill_rect(dst, ox + s_win_w * cw, oy + ch / 2, cw / 2, s_win_h * ch, PAL_SHADOW);
        fill_rect(dst, ox + cw / 2, oy + s_win_h * ch, s_win_w * cw, ch / 2, PAL_SHADOW);
    }

    for (y = 0; y < s_win_h; y++) {
        u16 order[WIN_W];
        int turned;
        if (oy + (y + 2) * ch <= s_cover) continue;           /* under the HUD, a row clear of it */
        turned = bidi_order(s_win_ch[y], s_win_w, order);       /* Hebrew: right to left */
        for (x = 0; x < s_win_w; x++) {
            int lx = turned ? (order[x] & ~BIDI_MIRROR) : x;
            int px = ox + x * cw, py = oy + y * ch;
            int c = s_win_ch[y][lx];
            u8 at = s_win_at[y][lx], fg = s_win_fg[y][lx], bg = s_win_bg[y][lx];
            if (turned && (order[x] & BIDI_MIRROR)) c = bidi_mirror(c);
            if (only_changed) {
                if (s_dr_ch[y][x] == (u16)c && s_dr_fg[y][x] == fg &&
                    s_dr_bg[y][x] == bg && s_dr_at[y][x] == at) continue;
                dirty(py, py + ch - 1);
            }
            s_dr_ch[y][x] = (u16)c; s_dr_fg[y][x] = fg;
            s_dr_bg[y][x] = bg; s_dr_at[y][x] = at;
            if (at & ATTR_CLEAR) {
                /* Over the moving background: a drop shadow, as the
                 * terminal's own text has, or it sinks into the colours. */
                if (c == ' ' || c == 0) continue;
                if (CH_IS_CELL(c)) { blit_cell(dst, px, py, c, fg); continue; }
                blit_styled(dst, px + s_scale, py + s_scale, c, C_SHADOW, at);
                blit_styled(dst, px, py, c, fg, at);
                continue;
            }
            fill_rect(dst, px, py, cw, ch, bg);
            /* Underline: a line under the letters, the width of the cell,
             * so an underlined word is one line rather than dashes. */
            if (at & ATTR_UNDERLINE)
                fill_rect(dst, px, py + (s_face->pitch - 1) * s_scale, cw, s_scale, fg);
            if (c == ' ' || c == 0) continue;
            if (CH_IS_CELL(c)) { blit_cell(dst, px, py, c, fg); continue; }
            blit_styled(dst, px, py, c, fg, at);
        }
    }
    pic_draw(dst, ox, oy, s_win_w * cw, s_win_h * ch);
}

#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
/* What the screen says, down the wire (Ctrl-\\ from the far end): the
 * terminal's rows, then a window's if one is open.  Letters past ASCII as
 * '?'; trailing blanks dropped. */
static void wire_line(const char *tag, const u16 *ch, int stride, int n)
{
    char line[STRIDE + 2];
    int i, e = 0;
    for (i = 0; i < n && i < STRIDE; i++) {
        int c = stride ? ((const Cell *)(const void *)ch)[i].ch : ch[i];
        line[i] = (char)(c >= 32 && c < 127 ? c : c ? '?' : ' ');
        if (line[i] != ' ') e = i + 1;
    }
    line[e] = 0;
    serial_printf("%s%s\n", tag, line);
}

static void wire_look(void)
{
    u32 base = (s_line >= (u32)(ROWS - 1)) ? s_line - (ROWS - 1) : 0;
    int r;
    serial_printf("[screen] %dx%d\n", COLS, ROWS);
    if ((u32)s_view <= base) base -= (u32)s_view; else base = 0;
    if (!term_win_covers())
        for (r = 0; r < ROWS; r++) wire_line("| ", &row_of(base + (u32)r)->ch, 1, COLS);
    if (s_win_on) {
        serial_printf("[screen] window %dx%d\n", s_win_w, s_win_h);
        for (r = 0; r < s_win_h; r++) wire_line("# ", s_win_ch[r], 0, s_win_w);
    }
    serial_printf("[screen] end\n");
}

#endif

void term_render(u8 *dst, u32 t)
{
#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
    if (g_wire_look) { g_wire_look = 0; wire_look(); }
#endif
    const Face *f = s_face;
    u32 base;
    int r;
    int cursor_row = -1, turned = 0, cursor_turned = 0;
    u16 order[STRIDE];
    u8 st;

    geometry();

    /* A window covering everything: only it, and only where it changed
     * (every cell the first time, and after anything else drew). */
    if (term_win_covers()) {
        /* the strips its cells leave at the edges get its paper: the
         * background's colours are the app's to change (api palette) */
        if (s_win_fresh) fill_rect(dst, 0, 0, s_vw, s_vh, WIN_PAPER);
        render_window(dst, !s_win_fresh);
        s_win_fresh = 0;
        return;
    }

    base = (s_line >= (u32)(ROWS - 1)) ? s_line - (ROWS - 1) : 0;
    if ((u32)s_view <= base) base -= (u32)s_view;
    else base = 0;

    for (r = 0; r < ROWS && !s_hidden; r++) {
        u32 abs = base + (u32)r;
        Cell *row;
        int c, y;

        if (abs > s_line) break;
        if (abs + SCROLLBACK <= s_line) continue;   /* aged out of the ring */

        row = row_of(abs);
        y = r * f->pitch * s_scale;
        if (abs == s_line) cursor_row = r;
        if (y + 2 * f->pitch * s_scale <= s_cover) continue;   /* under the HUD, a row clear of it */

        st = s_quirks ? s_style[abs % SCROLLBACK] : ST_PLAIN;

        /* Hebrew in the row is drawn right to left (bidi_order). */
        {
            u16 chs[STRIDE];
            for (c = 0; c < COLS; c++) chs[c] = row[c].ch;
            turned = bidi_order(chs, COLS, order);
            if (abs == s_line) cursor_turned = turned;
        }

        for (c = 0; c < COLS; c++) {
            int lc = turned ? (order[c] & ~BIDI_MIRROR) : c;
            int ch = row[lc].ch;
            int x, dx = 0, dy = 0, as_rune = 0;
            u8 col = row[lc].col;
            if (turned && (order[c] & BIDI_MIRROR)) ch = bidi_mirror(ch);
            u8 runes[GLYPH_W];
            if (abs == s_lit_line && lc >= s_lit_c0 && lc < s_lit_c1) {
                /* Picked: dark letters on a light block, as everywhere. */
                int lit = s_copied_at && ms_now() - s_copied_at < 250;
                term_overlay_fill(dst, (f->x0 + c * f->adv) * s_scale, y, f->adv * s_scale, f->pitch * s_scale, lit ? PAL_GOLD : PAL_CREAM);
                if (ch != ' ' && ch != 0)
                    blit_glyph(dst, (f->x0 + c * f->adv) * s_scale, y, ch, PAL_SHADOW);
                continue;
            }
            if (ch == ' ' || ch == 0) continue;

            /* A frame is never afflicted.  The quirks are there to make
             * the prose uneasy, and a border that shivers is just broken. */
            if (st != ST_PLAIN && !CH_IS_CELL(ch))
                as_rune = style_cell(st, c, abs, t, &ch, &col, &dx, &dy, runes);
            x = (f->x0 + c * f->adv) * s_scale + dx;

            if (CH_IS_CELL(ch)) {
                if (f->shadow && ch < CH_SHADE1)
                    blit_cell(dst, x + s_scale, y + s_scale, ch, C_SHADOW);
                blit_cell(dst, x, y, ch, col);
                continue;
            }
            if (as_rune) {
                blit_cols(dst, x + s_scale, y + dy + s_scale, runes, C_SHADOW);
                blit_cols(dst, x, y + dy, runes, col);
                continue;
            }
            if (s_zalgo) {
                /* A character in eight sits a pixel off true, which keeps
                 * the line from ever looking quite settled. */
                u32 j = (u32)(ch * 40503u) ^ (u32)(c * 2246822519u)
                      ^ ((t >> 10) * 2654435761u);
                if ((j & 7) == 0) x += (int)((j >> 3) & 1) ? 1 : -1;
                zalgo_marks(dst, x, y + dy, ch, c, (int)abs, t);
            }
            if (f->shadow)
                blit_glyph(dst, x + s_scale, y + dy + s_scale, ch, C_SHADOW);
            blit_glyph(dst, x, y + dy, ch, col);
        }
    }

    /* The cursor: a soft block that breathes, with the character under it
     * punched back out in black so you can still read what you typed. */
    if (cursor_row >= 0 && s_view == 0 && s_col < COLS && !s_nocursor) {
        int vc = s_col;
        if (cursor_turned) {             /* on the character it is on      */
            u16 chs[STRIDE];
            int k;
            for (k = 0; k < COLS; k++) chs[k] = row_of(s_line)[k].ch;
            bidi_order(chs, COLS, order);
            for (k = 0; k < COLS; k++) if ((order[k] & ~BIDI_MIRROR) == s_col) { vc = k; break; }
        }
        int x = (f->x0 + vc * f->adv) * s_scale;
        int y = cursor_row * f->pitch * s_scale;
        int phase = (int)((t >> 3) & (SINLEN - 1));
        int lvl = (SIN(phase * 2) + 4096) * (PAL_CURSOR_N - 1) >> 13;
        u8 col = (u8)(PAL_CURSOR + lvl);
        int ch = row_of(s_line)[s_col].ch;
        int i;

        for (i = 0; i < f->pitch * s_scale - s_scale; i++)
            memset8(dst + (y + i) * s_pitch + x, col, (usize)ink_w());
        if (ch != ' ' && ch != 0) blit_glyph(dst, x, y, ch, 0);
    }

    if (s_win_on) render_window(dst, 0);
    s_win_fresh = 1;                     /* drawn over a fresh background    */

    /* A thumb on the right edge while looking back through history. */
    if (s_view > 0) {
        int span = SCROLLBACK - ROWS;
        int pos = span > 0 ? (s_vh - 24) * (span - s_view) / span : 0;
        int i;
        for (i = 0; i < 24; i++) {
            u8 *p = dst + (pos + i) * s_pitch + (s_pitch - 2);
            p[0] = C_ACCENT;
            p[1] = C_ACCENT;
        }
    }
}

/* ---- drawing over everything: the HUD ------------------------------------
 * The same face, the same frame pieces, on paper, at any place on the
 * canvas -- so something laid over the screen looks like the rest of it. */
void term_refresh(void) { s_win_fresh = 1; }
int  term_pitch(void) { return s_pitch; }

/* The HUD, down over the top y rows of pixels, keeps its own picture
 * there: the rows of text wholly under it (a row of room left for what
 * hangs below a letter) are not drawn.  When it covers less, the window is
 * drawn whole again. */
void term_cover(int y)
{
    if (y < s_cover) s_win_fresh = 1;
    s_cover = y;
}

void term_cell_size(int *w, int *h)
{
    *w = s_face->adv * s_scale;
    *h = s_face->pitch * s_scale;
}

void term_overlay_fill(u8 *dst, int px, int py, int w, int h, u8 colour)
{
    if (px < 0 || py < 0 || w <= 0 || h <= 0 || px + w > s_vw || py + h > s_vh) return;
    fill_rect(dst, px, py, w, h, colour);
}

/* A letter of the large face (five by eight), one pixel a pixel whatever
 * the screen: for the HUD's window on the processor, where much has to fit
 * in little and still be read.  Its cell is six by nine. */
void term_overlay_tiny(u8 *dst, int px, int py, int c, u8 fg)
{
    const u8 *g = g_font5x8[glyph_index(c)];
    int col;
    if (px < 0 || py < 0 || px + 6 > s_vw || py + 9 > s_vh || c == ' ' || c == 0) return;
    for (col = 0; col < 5; col++) {                  /* only the pixels that are on */
        u8 bits = g[col], *q = dst + py * s_pitch + px + col;
        for (; bits; bits >>= 1, q += s_pitch) if (bits & 1) *q = fg;
    }
}

void term_overlay_cell(u8 *dst, int px, int py, int c, u8 fg, u8 bg)
{
    int w = s_face->adv * s_scale, h = s_face->pitch * s_scale;
    if (px < 0 || py < 0 || px + w > s_vw || py + h > s_vh) return;
    fill_rect(dst, px, py, w, h, bg);
    if (c == ' ' || c == 0) return;
    if (CH_IS_CELL(c)) { blit_cell(dst, px, py, c, fg); return; }
    blit_styled(dst, px, py, c, fg, 0);
}
