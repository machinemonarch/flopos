/* owl.c -- owl's book reading (src/apps/owl: zip.c, epub.c, css.c,
 * flow.c, look.c, and lib/html and lib/jpeg under them), given damaged
 * books.
 *
 * The input is a whole EPUB (made by test/owltest/mkbooks.py, some of them
 * with every piece stored, so damage lands in the XML and XHTML too) or,
 * in odd modes, one chapter's XHTML on its own; mode & 2 reads the book
 * as from a drive, a piece at a time.  Every chapter is read, laid out at
 * a width and page height from the mode, the lines checked (in order,
 * inside the text), and every page's pictures drawn.  Deflate is the kernel's own
 * (src/kernel/inflate.c), as A->inflate gives it to owl. */
#include "owl.h"
#include <stdlib.h>
#include <stdarg.h>               /* not string.h: owl.h has crt.c's memcpy */

const char *fuzz_name = "owl";
const u32 fuzz_max = 64 * 1024;
void fuzz_fail(const char *why);

int inflate_raw(const u8 *in, u32 n, u8 *out, u32 cap);              /* src/kernel/inflate.c */
void fmt_vstr(char *dst, unsigned long cap, const char *fmt, __builtin_va_list ap);   /* src/kernel/fmt.c */

/* What inflate.c would have from the kernel around it. */
int fs_read(const void *f, u8 *b, u32 m) { (void)f; (void)b; (void)m; return -1; }
void *halloc(unsigned long n) { return malloc(n ? n : 1); }
void hgive_back(void *p, unsigned long n) { (void)p; (void)n; }
void busy_breathe(void) { }
int busy_share(int pct) { (void)pct; return 0; }

static void format(char *out, u32 cap, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fmt_vstr(out, cap, fmt, ap);
    va_end(ap);
}
static void wire(const char *t) { (void)slen(t); }   /* it must end */
static int win_width(void) { return 100; }
static int win_height(void) { return 50; }
static int win_text(int x, int y, const char *t, u8 fg, u8 bg) { (void)y; (void)fg; (void)bg; return x + slen(t); }
static void win_band(int y, int x0, int x1, u8 bg) { (void)y; (void)x0; (void)x1; (void)bg; }
static void pump(int now) { (void)now; }
static u32 ms(void) { return 0; }
static int glyph(int ch, u8 cols[5]) { int i; for (i = 0; i < 5; i++) cols[i] = (u8)(ch * 7 + i * 13); return 1; }
static void palette(int first, int n, const u8 *rgb)
{
    if (first < A_PAL_APP || n < 0 || first + n > A_PAL_APP + A_PAL_APP_N) fuzz_fail("colours outside the app's");
    while (n-- > 0) if (rgb[n * 3] > 63 || rgb[n * 3 + 1] > 63 || rgb[n * 3 + 2] > 63) fuzz_fail("a colour past 63");
}
static int win_picture(int x, int y, int w, int h, const u8 *pix)
{
    u32 i, n;
    if (h < 0) h = -h;
    if (x < 0 || y < 0 || w < 0 || x + w > 800 || y + h > 600) fuzz_fail("a picture outside the window");
    for (i = 0, n = pix ? (u32)w * (u32)h : 0; i < n; i++) (void)*(volatile const u8 *)(pix + i);   /* all of it there */
    return 800 << 16 | 600;
}
static const u8 *s_in;
static u32 s_inlen;
static int inv_read_at(const char *path, u32 from, u8 *buf, u32 n)
{
    u32 k, room = (n + 2047) & ~2047u;
    (void)slen(path);
    if (from & 2047) fuzz_fail("a drive read not at a 2 KB step");
    for (k = 0; k < room; k++) buf[k] = 0xA5;   /* the system may fill that much: there must be room */
    if (from >= s_inlen) return 0;
    if (n > s_inlen - from) n = s_inlen - from;
    memcpy(buf, s_in + from, n);
    return (int)n;
}
static const char *inv_why(void) { return ""; }
static Api s_api;
const Api *A;                            /* owl.c's, which is not built here */
u8 g_raw[RAW_MAX];
u8 g_file[BOOK_MAX];
u32 g_file_len;

/* The chapter made and laid out a piece at a time, as owl does it, then
 * laid out again all at once: the same lines, and every rule kept. */
static Line s_copy[LINES_MAX];
static void check(int width, u32 budget)
{
    int i, n;
    flow_begin(width);
    for (;;) {
        int done = epub_text_more(budget);
        flow_more();
        if (flow_done()) break;
        if (done && !flow_done()) fuzz_fail("all the text is made, and not all of it laid out");
    }
    n = g_nlines;
    memcpy(s_copy, g_line, (u32)n * sizeof *s_copy);
    flow(width);
    if (n != g_nlines) fuzz_fail("laid out a piece at a time, the chapter has other lines");
    for (i = 0; i < n; i++)
        if (s_copy[i].off != g_line[i].off || s_copy[i].style != g_line[i].style || s_copy[i].indent != g_line[i].indent ||
            s_copy[i].kind != g_line[i].kind || s_copy[i].part != g_line[i].part)
            fuzz_fail("laid out a piece at a time, a line is not the same");
    for (i = 0; i < g_nlines; i++) {             /* the parts of big letters and pictures, and a page's padding, share one */
        if (g_line[i].off > g_text_len) fuzz_fail("a line starts past the text");
        if (i && g_line[i].off < g_line[i - 1].off) fuzz_fail("a line starts before the one before");
    }
    if (g_nlines) {
        u32 at = g_line[g_nlines / 2].off;
        if (flow_line_at(at) != g_nlines / 2 && g_line[flow_line_at(at)].off != at) fuzz_fail("flow_line_at lost a line");
    }
    for (i = 0; i < g_nlines && i < 40 * g_rows; i += g_rows) look_page(i, g_rows);
    look_forget();
}

void fuzz_one(const u8 *data, u32 len, u32 mode)
{
    u8 *in = malloc(len ? len : 1);          /* exactly as long as the input: a step past it is caught */
    int width = 8 + (int)((mode >> 4) % 120), n, c;
    u32 budget = 1 + (mode >> 11) % 5000;    /* pieces of every size, a byte up */
    memcpy(in, data, len);
    s_api.inflate = inflate_raw; s_api.format = format; s_api.wire = wire;
    s_api.win_width = win_width; s_api.win_height = win_height; s_api.win_text = win_text; s_api.win_band = win_band;
    s_api.pump = pump; s_api.ms = ms; s_api.glyph = glyph; s_api.palette = palette; s_api.win_picture = win_picture;
    s_api.inv_read_at = inv_read_at; s_api.inv_why = inv_why;
    A = &s_api;
    s_in = in; s_inlen = len;
    g_rows = 4 + (int)((mode >> 8) % 42);           /* up to owl's 45 rows in a window of 50 */
    if (mode & 1) {
        zip_open(in, 0);                         /* no book: nothing left of the last one */
        g_text_cap = TEXT_MAX - LOOK_PIX;
        epub_text_begin(in, len);
        check(width, budget);
    } else if ((n = mode & 2 ? epub_open(0, len, "BOOKS/FUZZ.EPUB") : epub_open(in, len, 0)) > 0) {
        for (c = 0; c < n && c < 12; c++) { epub_chapter(c); check(width, budget); }
    }
    free(in);
}
