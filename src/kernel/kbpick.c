/* ===========================================================================
 * kbpick.c -- the way home: Ctrl+Shift+F2, on any keyboard, anywhere.
 *
 * Pressed with the wrong keyboard chosen, a typed command may be a puzzle:
 * on a Hebrew or a French keyboard "keyboard se" is not where it was.  The
 * F keys are in the same place on every keyboard, so Ctrl+Shift+F2 opens a
 * small window over whatever is on the screen, an app's included, listing
 * every keyboard, A to Z.  The arrows pick, Enter chooses
 * (and keeps the choice, as `keyboard` does), Esc, or Ctrl+Shift+F2 again, leaves it as it was.
 * ===========================================================================
 */
#include "flopos.h"

volatile int g_kbpick_open;              /* Ctrl+Shift+F2, from the interrupt */

static int s_open, s_sel, s_drawn;
static int s_px, s_py, s_w, s_h, s_cw, s_ch;

int kbpick_takes_keys(void) { return s_open; }

static void close_it(void)
{
    s_open = 0;
    term_refresh();                      /* what was under it, drawn again */
}

void kbpick_key(int ev)
{
    int sc = KEV_SCAN(ev), n = keymap_count();
    if (sc == SC_UP)   { s_sel = (s_sel + n - 1) % n; return; }
    if (sc == SC_DOWN) { s_sel = (s_sel + 1) % n; return; }
    if (sc == SC_ESC)  { close_it(); return; }
    if (sc == SC_ENTER) {
        keymap_set(keymap_code_at(s_sel));
        store_keys_set(keymap_code());
        if (serial_present()) serial_printf("[keyboard] %s\n", keymap_code());
        close_it();
    }
}

static void put(u8 *dst, int cx, int cy, int c, u8 fg, u8 bg)
{
    term_overlay_cell(dst, s_px + cx * s_cw, s_py + cy * s_ch, c, fg, bg);
}

static void text(u8 *dst, int cx, int cy, const char *t, u8 fg, u8 bg)
{
    int c, key = 0;
    while ((c = ch_next(&t)) != 0 && cx < s_w - 1) {
        if (c == 1) { key = !key; continue; }
        put(dst, cx++, cy, c, key ? C_KEY : fg, bg);
    }
}

/* A tiny flag: three stripes across (H) or down (V), or a cross (X: the
 * ground, the cross, the cross inside it).  0 is black. */
#define BL PAL_BLUE
#define WH PAL_WHITE
#define RD PAL_RED
#define YE PAL_GOLD
#define GR PAL_ON
static const struct { char code[3], kind; u8 a, b, c; } s_flags[] = {
    { "se", 'X', BL, YE, YE }, { "fi", 'X', WH, BL, BL }, { "no", 'X', RD, WH, BL },
    { "dk", 'X', RD, WH, WH }, { "us", 'U', RD, WH, BL }, { "uk", 'C', BL, WH, RD },
    { "de", 'H', 0, RD, YE },  { "fr", 'V', BL, WH, RD }, { "be", 'V', 0, YE, RD },
    { "es", 'E', RD, YE, RD }, { "it", 'V', GR, WH, RD }, { "nl", 'H', RD, WH, BL },
    { "ro", 'V', BL, YE, RD }, { "bg", 'H', WH, GR, RD }, { "ua", '2', BL, YE, YE },
    { "il", 'I', WH, BL, WH }, { "yi", 'S', WH, BL, WH },
    { "jp", 'J', WH, RD, RD }, { "kr", 'K', WH, RD, BL },
};

/* A Star of David, six pixels by five, in the middle of the flag: six
 * across, so on a flag an even number wide it sits dead centre. */
static void star(u8 *dst, int px, int py, int w, int h, u8 colour)
{
    static const char *const s5[5] = { "..##..", "######", ".#..#.", "######", "..##.." };
    int x, y, x0 = px + (w - 6) / 2, y0 = py + (h - 5) / 2;
    for (y = 0; y < 5; y++)
        for (x = 0; x < 6; x++)
            if (s5[y][x] == '#') term_overlay_fill(dst, x0 + x, y0 + y, 1, 1, colour);
}

static void flag(u8 *dst, int px, int py, int w, int h, const char *code)
{
    u32 i;
    int y;
    for (i = 0; i < sizeof s_flags / sizeof s_flags[0]; i++)
        if (s_flags[i].code[0] == code[0] && s_flags[i].code[1] == code[1]) break;
    if (i == sizeof s_flags / sizeof s_flags[0]) return;   /* none known */
    switch (s_flags[i].kind) {
    case 'H': case 'E': case 'I': case 'U': {
        int t, m;
        if (s_flags[i].kind == 'H' || s_flags[i].kind == 'I') h = (h + 2) / 3 * 3;   /* three equal stripes, or room for Israel's: a row more if need be */
        t = h / 3; m = t;
        if (s_flags[i].kind == 'E') { t = h / 4; m = h - 2 * t; }
        if (s_flags[i].kind == 'I') { t = h / 5; m = h - 2 * t; }
        if (s_flags[i].kind == 'U') {             /* stripes, and the blue corner */
            for (y = 0; y < h; y++)
                term_overlay_fill(dst, px, py + y, w, 1, (y & 1) ? s_flags[i].b : s_flags[i].a);
            int kw = w * 2 / 5, kh = h / 2 + 1, x;
            term_overlay_fill(dst, px, py, kw, kh, s_flags[i].c);
            for (y = 1; y < kh - 1; y += 2)       /* the stars: white dots, staggered */
                for (x = 1 + ((y >> 1) & 1); x < kw - 1; x += 2)
                    term_overlay_fill(dst, px + x, py + y, 1, 1, WH);
            break;
        }
        term_overlay_fill(dst, px, py, w, t, s_flags[i].a);
        term_overlay_fill(dst, px, py + t, w, m, s_flags[i].b);
        term_overlay_fill(dst, px, py + t + m, w, h - t - m, s_flags[i].c);
        if (s_flags[i].kind == 'I') {             /* white, a blue line in from each edge */
            term_overlay_fill(dst, px, py, w, h, WH);
            term_overlay_fill(dst, px, py + 1, w, 1, BL);   /* the star needs the rows between */
            term_overlay_fill(dst, px, py + h - 2, w, 1, BL);
            star(dst, px, py, w, h, BL);
        }
        break;
    }
    case '2':                                     /* two halves, top and bottom */
        term_overlay_fill(dst, px, py, w, h / 2, s_flags[i].a);
        term_overlay_fill(dst, px, py + h / 2, w, h - h / 2, s_flags[i].b);
        break;
    case 'J': {                                   /* white, and the red sun, five by five: dead centre */
        static const char *const d[5] = { ".###.", "#####", "#####", "#####", ".###." };
        int x, y2, x0, y0;
        h = (h + 2) / 3 * 3;                      /* nine rows: two above the sun, two below */
        w -= !(w & 1);                            /* and an odd width, so it is as far from each side */
        x0 = px + (w - 5) / 2; y0 = py + (h - 5) / 2;
        term_overlay_fill(dst, px, py, w, h, WH);
        for (y2 = 0; y2 < 5; y2++)
            for (x = 0; x < 5; x++)
                if (d[y2][x] == '#') term_overlay_fill(dst, x0 + x, y0 + y2, 1, 1, RD);
        break;
    }
    case 'K': {                                   /* South Korea: white, the red and blue circle, a black bar in each corner */
        static const char *const d[5] = { ".RRR.", "RRRRB", "RRBBB", "RBBBB", ".BBB." };
        int x, y2, x0, y0;
        h = (h + 2) / 3 * 3;
        w -= !(w & 1);
        x0 = px + (w - 5) / 2; y0 = py + (h - 5) / 2;
        term_overlay_fill(dst, px, py, w, h, WH);
        for (y2 = 0; y2 < 5; y2++)
            for (x = 0; x < 5; x++)
                if (d[y2][x] != '.') term_overlay_fill(dst, x0 + x, y0 + y2, 1, 1, d[y2][x] == 'R' ? RD : BL);
        term_overlay_fill(dst, px + 1, py + 1, 3, 1, 0);             /* the trigrams, as short bars */
        term_overlay_fill(dst, px + w - 4, py + 1, 3, 1, 0);
        term_overlay_fill(dst, px + 1, py + h - 2, 3, 1, 0);
        term_overlay_fill(dst, px + w - 4, py + h - 2, 3, 1, 0);
        break;
    }
    case 'S':                                     /* white, and the star */
        h = (h + 2) / 3 * 3;                      /* an odd height, so the star is in the middle */
        term_overlay_fill(dst, px, py, w, h, WH);
        star(dst, px, py, w, h, BL);
        break;
    case 'V': {
        int t = w / 3;
        term_overlay_fill(dst, px, py, t, h, s_flags[i].a);
        term_overlay_fill(dst, px + t, py, w - 2 * t, h, s_flags[i].b);
        term_overlay_fill(dst, px + w - t, py, t, h, s_flags[i].c);
        break;
    }
    default: {                                    /* the cross, off to the left */
        /* A cross of one colour (b == c) is a quarter of the height; one
         * edged in another (Norway) a sixth inside a pixel of edge each
         * side. */
        int edged = s_flags[i].b != s_flags[i].c;
        int cw = edged ? (h / 6 > 1 ? h / 6 : 1) : (h / 4 > 1 ? h / 4 : 1), cy = (h - cw) / 2, e = edged;
        int cx = s_flags[i].kind == 'C' ? (w - cw) / 2 : w * 5 / 14;   /* C: in the middle */
        term_overlay_fill(dst, px, py, w, h, s_flags[i].a);
        if (s_flags[i].kind == 'C') {             /* the Union: drawn by hand, sixteen by eight */
            static const char *const u[8] = {
                "WWBBBBWRRWBBBBWW", "BBWWBBWRRWBBWWBB", "WWWWWWWRRWWWWWWW", "RRRRRRRRRRRRRRRR",
                "RRRRRRRRRRRRRRRR", "WWWWWWWRRWWWWWWW", "BBWWBBWRRWBBWWBB", "WWBBBBWRRWBBBBWW" };
            int x;
            for (y = 0; y < h; y++)
                for (x = 0; x < w; x++) {
                    char k = u[y * 8 / h][x * 16 / w];
                    term_overlay_fill(dst, px + x, py + y, 1, 1, k == 'W' ? WH : k == 'R' ? RD : BL);
                }
            break;
        }
        if (e) {
            term_overlay_fill(dst, px, py + cy - e, w, cw + 2 * e, s_flags[i].b);
            term_overlay_fill(dst, px + cx - e, py, cw + 2 * e, h, s_flags[i].b);
        }
        term_overlay_fill(dst, px, py + cy, w, cw, s_flags[i].c);
        term_overlay_fill(dst, px + cx, py, cw, h, s_flags[i].c);
        break;
    }
    }
}

void kbpick_frame(u8 *dst, u32 t)
{
    int n = keymap_count(), i, x, y, top;
    (void)t;
    s_drawn = 0;
    if (g_kbpick_open && s_open) { g_kbpick_open = 0; close_it(); }
    if (g_kbpick_open) {
        int k;
        g_kbpick_open = 0;
        s_open = 1;
        s_sel = 0;
        for (k = 0; k < n; k++) if (keymap_code_at(k) == keymap_code()) s_sel = k;
    }
    if (!s_open) return;

    term_cell_size(&s_cw, &s_ch);
    s_w = 29;
    s_h = n + 4;
    if (s_h * s_ch > vga_height()) s_h = vga_height() / s_ch;
    s_px = ((vga_width() - s_w * s_cw) / 2) & ~3;
    s_py = (vga_height() - s_h * s_ch) / 2;
    if (s_px < 0) s_px = 0;
    if (s_py < 0) s_py = 0;

    for (y = 0; y < s_h; y++)
        for (x = 0; x < s_w; x++) {
            int c = ' ', tp = y == 0, bt = y == s_h - 1, l = x == 0, r = x == s_w - 1;
            if ((tp || bt) && !l && !r) c = FR_H;
            else if ((l || r) && !tp && !bt) c = FR_V;
            else if (tp && l) c = FR_TL;
            else if (tp && r) c = FR_TR;
            else if (bt && l) c = FR_BL;
            else if (bt && r) c = FR_BR;
            put(dst, x, y, c, C_GREY, WIN_PAPER);
        }
    text(dst, 2, 0, " keyboard ", C_BRIGHT, WIN_PAPER);

    /* As many as fit, the chosen one always among them. */
    {
        int rows = s_h - 4;
        top = s_sel - rows + 1;
        if (top < 0) top = 0;
        for (i = 0; i < rows && top + i < n; i++) {
            int k = top + i, sel = k == s_sel;
            u8 bg = sel ? WIN_HILITE : WIN_PAPER;
            for (x = 1; x < s_w - 1; x++) put(dst, x, 1 + i, ' ', C_TEXT, bg);
            flag(dst, s_px + 2 * s_cw, s_py + (1 + i) * s_ch + s_ch / 5,
                 2 * s_cw, s_ch - 2 * (s_ch / 5), keymap_code_at(k));
            text(dst, 5, 1 + i, keymap_code_at(k), sel ? C_BRIGHT : C_ACCENT, bg);
            text(dst, 9, 1 + i, keymap_name_at(k), sel ? C_BRIGHT : C_TEXT, bg);
        }
    }
    text(dst, 2, s_h - 2, "\1up\1 \1down\1 \1enter\1 \1esc\1", C_DIM, WIN_PAPER);
    s_drawn = 1;
}

/* The rectangle it drew, for sending to the card: 0 if none. */
int kbpick_rect(int *x0, int *y0, int *x1, int *y1)
{
    if (!s_drawn) return 0;
    *x0 = s_px; *y0 = s_py;
    *x1 = s_px + s_w * s_cw - 1; *y1 = s_py + s_h * s_ch - 1;
    return 1;
}
