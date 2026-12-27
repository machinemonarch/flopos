/* ===========================================================================
 * flow.c -- a chapter's text into lines, set as a book's page is.
 *
 * The column is at most MEASURE letters wide, in the middle of the window
 * (a line much longer is hard to follow back), and the words wrap at
 * spaces, ragged on the right; a word longer than the line is cut where
 * the line ends.  A line remembers where in the text it starts and the
 * style and indent there, so it can be drawn on its own, and a place in
 * the book is the text's offset, which stays put whatever the width.
 *
 * Knowing how many lines a page has (g_rows), nothing is cut by a page's
 * end: big letters and pictures that would be start the next page, a
 * page starts with words rather than a blank line, and a new page asked
 * for (CSS) is one.  Lines centred or to the right are moved over here.
 *
 * A text file's lines may be kept as they are instead (g_nowrap, an .NFO's
 * art): what is past the window's edge is then not shown.
 *
 * The text may still be coming (epub_text_more): flow_more lays out the
 * lines it can finish and leaves the last, unfinished one for next time.
 * ===========================================================================
 */
#include "owl.h"
/* Built for speed, not size: every letter of a chapter passes through flow_more. */

#define MEASURE 72

Line g_line[LINES_MAX];
int  g_nlines;
int  g_rows;
int  g_measure, g_nowrap;

static u32 s_i;                          /* where the next line starts      */
static u8  s_style, s_indent;            /* and the style and indent there  */
static int s_width, s_margin, s_stop;

void flow_begin(int width)
{
    int k;
    s_i = 0; s_style = 0; s_indent = 0; g_nlines = 0; s_stop = 0;
    if (width < 8) width = 8;
    k = g_measure ? g_measure : MEASURE;
    s_width = width > k ? k : width;
    s_margin = (width - s_width) / 2;
    if (g_nowrap) s_width = width - s_margin;    /* cut at the window's edge, not before */
    look_measure();
}

int flow_done(void) { return g_text_done && (s_i >= g_text_len || s_stop); }

static int room(int n)
{
    if (g_nlines + n > LINES_MAX) { s_stop = 1; return 0; }
    return 1;
}
static void add(u32 off, u8 style, int indent, int kind, int part)
{
    Line *L = &g_line[g_nlines++];
    L->off = off; L->style = style; L->kind = (u8)kind; L->part = (u8)part;
    L->indent = (u8)(indent < 0 ? 0 : indent > 200 ? 200 : indent);
}
static int row(void) { return g_rows > 0 ? g_nlines % g_rows : 0; }
static void to_page_top(u32 off) { while (g_rows > 0 && row() && room(1)) add(off, 0, 0, K_TEXT, 0); }

/* A line's style where its letters start (the marks before them may
 * change the one it was given), and whether it has nothing in it: room
 * between paragraphs. */
static u8 lead(const Line *L, int *blank)
{
    u32 i = L->off;
    u8 st = L->style;
    while (i < g_text_len && text_mark(g_text[i])) {
        if (g_text[i] == T_STYLE && i + 1 < g_text_len) st = g_text[i + 1];
        i += (u32)text_mark(g_text[i]);
    }
    *blank = L->kind == K_TEXT && (i >= g_text_len || g_text[i] == T_NL);
    return st;
}

/* What starts a new page takes the heading lines just above it along (and
 * the room under them), if they and `need` more rows fit there: a heading
 * never ends a page. */
static void keep(int need)
{
    Line t[6];
    int k = 0, b = 0, i, e;
    if (g_rows <= 0) return;
    while (b < 2 && b < g_nlines && (lead(&g_line[g_nlines - 1 - b], &e), e)) b++;
    while (k < 4 && b + k < g_nlines && lead(&g_line[g_nlines - 1 - b - k], &e) & S_HEAD && !e && g_line[g_nlines - 1 - b - k].kind != K_PIC) k++;
    if (!k) return;
    k += b;
    if ((g_nlines - k) % g_rows == 0 || (g_nlines - k) / g_rows != (g_nlines - 1) / g_rows || k + need > g_rows) return;
    g_nlines -= k;
    for (i = 0; i < k; i++) t[i] = g_line[g_nlines + i];
    to_page_top(t[0].off);
    for (i = 0; i < k && room(1); i++) g_line[g_nlines++] = t[i];
}

void flow_more(void)
{
    u32 n = g_text_len;
    while (s_i < n && !s_stop) {
        u32 i = s_i, start = s_i, sp_at = 0;
        u8 style = s_style, ind = s_indent, sp_style = 0;
        u8 head;
        int first = 0, page = 0, big = 0, w = 8, col = 0, last = 0, sp = 0, sp_col = 0, ended = 0, len = -1, at, cells, k;

        /* the marks before the line's first letter */
        while (i < n) {
            u8 b = g_text[i];
            if (b == T_PAGE) { page = 1; i++; continue; }
            if (b != T_STYLE && b != T_INDENT && b != T_FIRST) break;
            if (i + 1 >= n) { i = n; break; }
            if (b == T_STYLE) style = g_text[i + 1];
            else if (b == T_INDENT) ind = g_text[i + 1];
            else first = (signed char)g_text[i + 1];
            i += 2;
        }
        if (i >= n) {
            if (!g_text_done) return;            /* more is coming: this line later */
            s_i = n; s_style = style; s_indent = ind;
            break;
        }
        if (page) to_page_top(start);
        head = style;                            /* the style its letters start in */
        at = (ind & I_MASK) + first;
        if (at < 0) at = 0;

        if (g_text[i] == T_PIC) {                /* a picture: as many lines as it is high */
            int pic, rows, left;
            if (i + 3 >= n && !g_text_done) return;     /* the byte after it too: a line's end it takes */
            if (i + 2 >= n) { s_i = n; break; }
            pic = (g_text[i + 1] & 0x7F) | (g_text[i + 2] & 0x7F) << 7;
            w = s_width - (ind & I_MASK);
            rows = pic_rows(pic, w < 8 ? 8 : w, &left);
            if (g_rows > 0 && row() + rows > g_rows) { keep(rows); if (row() + rows > g_rows) to_page_top(start); }
            if (!room(rows)) break;
            for (k = 0; k < rows; k++) add(start, style, s_margin + (ind & I_MASK) + left, K_PIC, k);
            i += 3;
            if (i < n && g_text[i] == T_NL) i++;
            s_i = i; s_style = style; s_indent = ind;
            continue;
        }
        if (g_text[i] == T_NL && g_rows > 0 && g_nlines && !row() && !g_nowrap) {   /* no blank line at a page's top (but in art) */
            s_i = i + 1; s_style = style; s_indent = ind;
            continue;
        }

        while (i < n) {
            u8 b = g_text[i];
            if (b == T_STYLE) {
                if (i + 1 >= n) { i = n; break; }
                if (col && ((b = g_text[i + 1]) ^ style) & S_BIG) { ended = 1; break; }   /* big and small: lines of their own */
                style = g_text[i + 1];
                i += 2;
                continue;
            }
            if (b == T_INDENT || b == T_FIRST) { i += 2; continue; }   /* at a line's start, so not here */
            if (b == T_PAGE || b == T_PIC) { if (!col) { i += (u32)text_mark(b); continue; } ended = 1; break; }
            if (b == T_NL) { i++; ended = 1; break; }
            if (b == ' ') {
                if (col) { sp = 1; sp_at = i; sp_style = style; sp_col = last; col++; }
                i++;
                continue;
            }
            if (!col) {                          /* the line's first letter says how wide it may be */
                big = (style & S_BIG) != 0;
                w = s_width - at;
                if (w < 8) w = 8;
                if (big) w = look_big(w);
            }
            if (col >= w) {                      /* full: back to the last space, or cut here */
                if (g_nowrap) {                  /* or the rest of the line not shown */
                    while (i < n && g_text[i] != T_NL) i++;
                    if (i >= n && !g_text_done) return;
                    if (i < n) i++;
                    ended = 1;
                    break;
                }
                if (sp) { i = sp_at + 1; style = sp_style; len = sp_col; }
                ended = 1;
                break;
            }
            i += (b == A_CH_WIDE_ESC && i + 3 < n) ? 4 : 1;     /* a letter, or a space that stays */
            last = ++col;
        }
        if (!ended && !g_text_done) return;      /* the text ran out mid-line: more is coming */
        if (i > n) i = n;
        if (len < 0) len = last;
        cells = big ? look_big_cols(len) : len;
        k = s_width - at;
        if (ind & I_CENTRE) at += (k - cells) / 2;
        else if (ind & I_RIGHT) at += k - cells;
        if (big) {
            if (g_rows > 1 && row() == g_rows - 1) to_page_top(start);
            if (!room(2)) break;
            add(start, s_style, s_margin + at, K_BIG, 0);
            add(start, s_style, s_margin + at, K_BIG2, 0);
        } else {
            if (g_rows > 0 && !row() && g_nlines && !(head & S_HEAD)) keep(1);
            if (!room(1)) break;
            add(start, s_style, s_margin + at, K_TEXT, 0);
        }
        s_i = i; s_style = style; s_indent = ind;
    }
}

void flow(int width)
{
    flow_begin(width);
    flow_more();
}

/* The line a text offset is on: the last that starts at or before it, or
 * where that is the lower part of big letters or a picture, its top. */
int flow_line_at(u32 off)
{
    int lo = 0, hi = g_nlines - 1;
    if (g_nlines <= 0) return 0;
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        if (g_line[mid].off <= off) lo = mid; else hi = mid - 1;
    }
    while (lo > 0 && (g_line[lo].kind == K_BIG2 || (g_line[lo].kind == K_PIC && g_line[lo].part))) lo--;
    return lo;
}
