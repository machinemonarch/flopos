/* ===========================================================================
 * owl.c -- a reader for books: EPUB, and PDF as real pages or as words;
 * and text files, .TXT and DOS's .NFO with its box art (text.c).
 *
 * OWL.APP on the floppy; typed as `owl`, or opened by the inventory with
 * Enter on a book.  The book is read from the floppy, the CF card or a
 * CD as it is wanted, and shown a chapter at a time as text that flows to the window's
 * width.  Where each book was left, and its bookmark, are kept in OWL.TXT
 * (place.c) and found again on the next boot.
 *
 *   owl                  shows the drives, to choose a book from (pick.c)
 *   owl BOOKS/STORY.EPU  opens that one
 *
 *   Left Right  a page       Up Down  a line      G  go to a per cent
 *   B  bookmark this page    Shift-B  back to it  Esc  leave
 *   C  the contents, in a pane at the left        O  open another book
 *
 * A PDF shows its real pages (pages.c), a page at a time, at first with
 * its text column filling the window's width: + - zoom (the whole page
 * at the smallest), the arrows move down the page and on to the next,
 * PgUp PgDn a page, G a page by number, T its words as text instead (and
 * back).  A key stops a page being drawn; the next page is drawn while
 * no key is.
 *
 * The status line says what owl is doing while it does it ("Unpacking
 * chapter 3..."), and where in the book you are the rest of the time.
 * ===========================================================================
 */
#include "owl.h"
#include "pdfdraw.h"

const Api *A;
u8  g_file[BOOK_MAX + RAW_MAX];         /* g_raw follows: a PDF's library takes most of both */
u32 g_file_len;

static int  W, H, TW, TH;
static char s_path[INV_PATH];            /* the book, as it was opened     */
static char s_name[256];                 /* its file's name, for the title */
static u32  s_size;
static int  s_back;                      /* opened from the inventory: back there on leaving */
static int  s_open, s_pdf;
static int  s_txt;                       /* a text file: 1 a .TXT, 2 an .NFO (text.c) */
static int  s_chap = -1;                 /* the chapter in g_line          */
static int  s_top;                       /* its first line shown           */
static int  s_flowed;                    /* the width it was laid out for  */
static u32  s_t0;                        /* when the chapter was asked for */
static int  s_told;                      /* its whole layout told on the wire */
static u32  s_total;                     /* every chapter's weight         */
static Place s_pl;
static char s_say[160];
static u8   s_say_c;
static char s_why[160];                  /* why the book did not open      */
/* A PDF shown as its real pages (pages.c), else as its words: */
static int  s_pages;
static int  s_pg;                        /* the page                       */
static int  s_step = STEP_FIT, s_vx, s_vy;   /* zoom step (pages.c); the window's top left on the page */
static int  s_home;                      /* the view goes to the text's top (1) or foot (2) when drawn */
static int  s_need;                      /* the page in the window is not that one yet */
static int  s_ahead;                     /* the next page was drawn ahead, or tried */
static int  s_rough;                     /* what the page shown has drawn roughly */
static int  s_key = -1, s_kmods;         /* a key that stopped a drawing, still to be done */
static u32  s_dt;
/* The book chooser (pick.c) over the window, and the contents pane at its left: */
static int  s_picking, s_pane, s_reshow;
static int  s_tocn = -1;                 /* the contents' entries; -1 not read yet */
static int  s_psel, s_ptop;
static int  s_px;                        /* the columns the pane takes, its line included; 0 shut */

static void say(const char *t, u8 c) { scopy(s_say, t, (int)sizeof s_say); s_say_c = c; }
static int get_key(int *mods)
{
    int k = s_key;
    if (k < 0) return A->key(mods);
    s_key = -1; *mods = s_kmods;
    return k;
}
/* How much of the book a chapter is: its KB, or for a PDF one a page. */
static u32 weight(int c) { return s_pdf ? 1 : s_txt ? txt_weight(c) : g_chap[c].weight; }
/* How much of the chapter is made into text, in thousandths. */
static u32 made(void) { return s_txt ? txt_part() : epub_text_part(); }

/* ---- drawing ---------------------------------------------------------------- */
static u8 ink(u8 st) { return st & S_HEAD ? A_BRIGHT : st & S_DIM ? A_DIM : A_TEXT; }

/* At most max letters of a FLOPOS string at x, y; returns where it ended. */
static int text_cut(int x, int y, const char *t, int max, u8 fg)
{
    int c;
    while (max-- > 0 && (c = a_ch_next(&t)) != 0) A->win_put(x++, y, c, fg, A_PAPER, 0);
    return x;
}
static int key_letters(const char *t) { int n = 0, c; while ((c = a_ch_next(&t)) != 0) n += c != 1; return n; }

/* One line of the chapter: plain stretches in one call, styled letters one by one. */
static void draw_line(int li, int y)
{
    const Line *L = &g_line[li];
    u32 i = L->off, end = li + 1 < g_nlines ? g_line[li + 1].off : g_text_len;
    u8 st = L->style;
    int x = 0, w = TW - s_px - L->indent, x0 = 2 + s_px + L->indent, run_x = x0, rn = 0;
    char run[600];
    if (L->kind) return;                         /* big letters or a picture: look.c's */
    if (w < 1) w = 1;
#define FLUSH() do { if (rn) { run[rn] = 0; A->win_text(run_x, y, run, ink(st), A_PAPER); rn = 0; } } while (0)
    while (i < end && i < g_text_len) {
        u8 b = g_text[i];
        int c;
        if (b == T_STYLE) { FLUSH(); if (i + 1 < g_text_len) st = g_text[i + 1]; i += 2; continue; }
        if (text_mark(b)) { i += (u32)text_mark(b); continue; }
        if (b == T_NL) break;
        if (b == ' ' && x == 0) { i++; continue; }
        if (b == A_CH_WIDE_ESC && i + 3 < g_text_len) {
            const char *p = (const char *)g_text + i;
            c = a_ch_next(&p);
            i = (u32)((const u8 *)p - g_text);
        } else { c = b == T_SPACE ? ' ' : b; i++; }
        if (x >= w) { x++; continue; }
        if (st & 7) { FLUSH(); A->win_put(x0 + x, y, c, ink(st), A_PAPER, st & 7); }
        else {
            if (!rn) run_x = x0 + x;
            if (rn < (int)sizeof run - 5) rn += a_ch_put(run + rn, c < 32 ? '?' : c);
        }
        x++;
    }
    FLUSH();
#undef FLUSH
}

/* How many lines the chapter has: while the rest is still being laid out,
 * about that many, from how much of it is laid out so far. */
static int lines_about(void)
{
    u32 part;
    if (s_pdf || flow_done()) return g_nlines;
    part = made();
    return part ? (int)((u32)g_nlines * 1000 / part) : g_nlines;
}
static int pages_here(void) { int n = lines_about(); return n ? (n + TH - 1) / TH : 1; }

static u32 percent(void)
{
    u32 cum = 0, w;
    int c, n;
    if (s_open && s_pages) return g_nchap > 1 ? (u32)s_pg * 100 / (u32)(g_nchap - 1) : 100;
    if (!s_open || !s_total || s_chap < 0) return 0;
    if (s_chap == g_nchap - 1 && s_top + TH >= g_nlines && flow_done()) return 100;
    for (c = 0; c < s_chap; c++) cum += weight(c);
    w = weight(s_chap);                  /* weights are KB, at most 2048 x 16384: times 100 still fits */
    n = lines_about();
    return (cum * 100 + (n ? w * ((u32)s_top * 100 / (u32)n) : 0)) / s_total;
}

static int marked_here(void)
{
    u32 a, b;
    if (s_pages) return s_pl.marked && (int)s_pl.mark_chap == s_pg;
    if (!s_pl.marked || (int)s_pl.mark_chap != s_chap || s_top >= g_nlines) return 0;
    a = g_line[s_top].off;
    b = s_top + TH < g_nlines ? g_line[s_top + TH].off : 0xFFFFFFFFu;
    return s_pl.mark_off >= a && s_pl.mark_off < b;
}

/* ---- the contents pane ------------------------------------------------------
 * At the window's left, over the book: the table of contents (toc.c), or,
 * for a book without one, its pages or chapters.  The entry for where you
 * are is brighter, and chosen when the pane opens. */
static int pane_w(void) { int w = W / 3; return w < 18 ? 18 : w > 34 ? 34 : w; }
static int pane_n(void) { return s_tocn > 0 ? s_tocn : g_nchap; }
static int pane_at(int i) { return s_tocn > 0 ? toc_at(i) : i; }
static int pane_here(void)
{
    int i, best = -1, now = s_pages ? s_pg : s_chap;
    for (i = 0; i < pane_n(); i++)
        if (pane_at(i) <= now && (best < 0 || pane_at(i) > pane_at(best))) best = i;
    return best < 0 ? 0 : best;
}
static void pane_draw(void)
{
    char m[40];
    const char *t;
    int pw = pane_w(), rows = TH - 1, r, n = pane_n(), here = pane_here(), c;
    if (s_psel >= n) s_psel = n - 1;
    if (s_psel < 0) s_psel = 0;
    if (s_psel < s_ptop) s_ptop = s_psel;
    if (s_psel >= s_ptop + rows) s_ptop = s_psel - rows + 1;
    for (r = 1; r <= TH; r++) A->win_put(pw + 1, r, A_FR_V, A_GREY, A_PAPER, 0);
    A->win_text(2, 1, s_tocn > 0 ? "Contents" : s_pdf ? "Pages" : "Chapters", A_DIM, A_PAPER);
    for (r = 0; r < rows && s_ptop + r < n; r++) {
        int i = s_ptop + r, y = 2 + r, x = 2, max = pw - 1;
        u8 bg = i == s_psel ? A_HILITE : A_PAPER;
        if (i == s_psel) A->win_band(y, 1, pw, A_HILITE);
        if (s_tocn > 0) {
            int ind = toc_level(i) * 2;
            x += ind > 6 ? 6 : ind; max -= x - 2;
            t = toc_title(i);
        } else {
            A->format(m, sizeof m, s_pdf ? "Page %u" : "Chapter %u", (u32)i + 1);
            t = m;
        }
        while (max-- > 0 && (c = a_ch_next(&t)) != 0) A->win_put(x++, y, c, i == here ? A_BRIGHT : A_TEXT, bg, 0);
    }
}

static const char *zoom_words(void)
{
    static char z[24];
    if (!s_step) return "whole page";
    if (s_step == STEP_FIT) return "fit to width";
    A->format(z, sizeof z, "zoom %u%%", (u32)pages_pct(s_step));
    return z;
}

static void draw(void)
{
    char m[200];
    int x, r, right;
    A->win_open(A->screen_cols(), A->screen_rows());
    W = A->win_width(); H = A->win_height();
    TW = W - 4; TH = H - 5;                      /* a blank row between the book and the status line */
    g_rows = TH;
    if (s_pages && pages_area(W, H)) s_need = 1;
    A->win_frame(0, A_GREY);
    x = A->win_text(2, 0, " ", A_GREY, A_PAPER);
    {                                            /* the name in the frame's own colours, which turn */
        static const char n[] = "owl";
        int i;
        for (i = 0; n[i]; i++) A->win_put(x++, 0, n[i], (u8)(A_NEON + (i * 2) % A_NEON_N), A_PAPER, 0);
    }
    x = A->win_text(x, 0, " " OWL_VERSION " ", A_DIM, A_PAPER);
    if (s_open) A->format(m, sizeof m, s_pages || flow_done() ? " %u%% " : " about %u%% ", percent()); else m[0] = 0;
    right = W - 2 - slen(m);
    if (s_name[0]) {
        A->win_put(x++, 0, A_FR_H, A_GREY, A_PAPER, 0);
        A->win_put(x++, 0, ' ', A_GREY, A_PAPER, 0);
        x = text_cut(x, 0, s_name, right - x - 1, A_TEXT);
        A->win_put(x, 0, ' ', A_GREY, A_PAPER, 0);
    }
    if (m[0]) A->win_text(right, 0, m, A_BRIGHT, A_PAPER);

    if (s_picking) { pick_draw(W, H); return; }
    s_px = s_pane ? pane_w() + 1 : 0;
    if (s_open && s_pages) {
        look_forget();                           /* the page is the picture over these cells */
    } else if (s_open && s_chap >= 0) {
        for (r = 0; r < TH && s_top + r < g_nlines; r++) draw_line(s_top + r, 1 + r);
        look_page(s_top, TH, s_px);
    } else if (s_why[0]) {
        A->win_text(2, 2, "That book did not open.", A_BRIGHT, A_PAPER);
        text_cut(2, 4, s_why, TW, A_TEXT);
    }
    if (s_pane) pane_draw();

    if (s_say[0]) A->win_text(2, H - 3, s_say, s_say_c, A_PAPER);
    else if (s_open && s_pages) {
        static const char *const rough[5] = { "some pictures shown as grey boxes", "some parts left out (not enough memory)",
                                              "some letters in FLOPOS's font", "shading shown flat", "some parts left out (too much on the page)" };
        int i, n = 0;
        A->format(m, sizeof m, "Page %u of %u, %s", (u32)s_pg + 1, (u32)g_nchap, zoom_words());
        for (i = 0; i < 5; i++)
            if (s_rough & (1 << i)) {
                int k = slen(m);
                A->format(m + k, (u32)(sizeof m - (u32)k), "%s%s", n++ ? ", " : ": ", rough[i]);
            }
        x = text_cut(2, H - 3, m, TW, A_DIM);
        if (marked_here()) text_cut(x, H - 3, ", bookmarked", TW + 2 - x, A_DIM);
    } else if (s_open && s_chap >= 0) {
        if (s_txt && g_nchap > 1)
            A->format(m, sizeof m, "Part %u of %u, page %u of %s%u", (u32)s_chap + 1, (u32)g_nchap,
                      (u32)(s_top / TH) + 1, flow_done() ? "" : "about ", (u32)pages_here());
        else if (s_txt) A->format(m, sizeof m, "Page %u of %s%u", (u32)(s_top / TH) + 1, flow_done() ? "" : "about ", (u32)pages_here());
        else if (s_pdf && pages_here() > 1)
            A->format(m, sizeof m, "Page %u of %u, part %u of %u", (u32)s_chap + 1, (u32)g_nchap,
                      (u32)(s_top / TH) + 1, (u32)pages_here());
        else if (s_pdf) A->format(m, sizeof m, "Page %u of %u", (u32)s_chap + 1, (u32)g_nchap);
        else if (flow_done())
            A->format(m, sizeof m, "Chapter %u of %u, page %u of %u", (u32)s_chap + 1, (u32)g_nchap,
                      (u32)(s_top / TH) + 1, (u32)pages_here());
        else A->format(m, sizeof m, "Chapter %u of %u, page %u of about %u (the rest being laid out, %u%%)",
                       (u32)s_chap + 1, (u32)g_nchap, (u32)(s_top / TH) + 1, (u32)pages_here(), made() / 10);
        x = text_cut(2, H - 3, m, TW, A_DIM);
        if (marked_here()) text_cut(x, H - 3, ", bookmarked", TW + 2 - x, A_DIM);
    }
    if (s_pane) A->win_text(2, H - 2, "\1Up\1 \1Down\1 choose   \1Enter\1 go there   \1C\1 close", A_DIM, A_PAPER);
    else if (s_open) {
        const char *k = "\1Left\1 \1Right\1 page   \1Up\1 \1Down\1 line   \1G\1 go to   \1B\1 bookmark   \1C\1 contents   \1O\1 open   \1Esc\1 leave",
                   *k2 = "\1Left\1\1Right\1 page \1G\1 go \1B\1 mark \1C\1 contents \1O\1 open \1Esc\1";
        if (s_pages) {
            k = "\1Arrows\1 move   \1+\1 \1-\1 zoom   \1G\1 go to   \1B\1 bookmark   \1C\1 contents   \1T\1 text   \1O\1 open   \1Esc\1 leave";
            k2 = "\1Arrows\1 move \1+\1\1-\1 zoom \1G\1 go \1B\1 mark \1C\1 contents \1T\1 text \1O\1 open \1Esc\1";
        } else if (s_txt) {                     /* a text has no contents */
            k = "\1Left\1 \1Right\1 page   \1Up\1 \1Down\1 line   \1G\1 go to   \1B\1 bookmark   \1O\1 open   \1Esc\1 leave";
            k2 = "\1Left\1\1Right\1 page \1G\1 go \1B\1 mark \1O\1 open \1Esc\1";
        } else if (s_pdf) {
            k = "\1Left\1 \1Right\1 page   \1Up\1 \1Down\1 line   \1G\1 go to   \1B\1 bookmark   \1C\1 contents   \1T\1 pages   \1O\1 open   \1Esc\1 leave";
            k2 = "\1Left\1\1Right\1 page \1G\1 go \1B\1 mark \1C\1 contents \1T\1 pages \1O\1 open \1Esc\1";
        }
        if (key_letters(k) > TW) k = k2;
        A->win_text(2, H - 2, k, A_DIM, A_PAPER);
    } else A->win_text(2, H - 2, "\1O\1 open another book   \1Esc\1 leave", A_DIM, A_PAPER);
}

static void show(void) { draw(); A->pump(1); }

/* ---- moving about ---------------------------------------------------------- */
/* A chapter is made into text and laid out a piece at a time: the first
 * page shows at once, and the rest is done between keys (or straight
 * away, when a key needs it, with the status line saying how far along). */
#define PIECE (16u << 10)                /* XHTML bytes a piece: tens of ms on the laptop (estimate) */

static void told_all(void)
{
    char m[160];
    if (s_told || !flow_done()) return;
    s_told = 1;
    A->format(m, sizeof m, "[owl] chapter %u of %u: %u lines, %u KB of text, %u ms\n", (u32)s_chap + 1, (u32)g_nchap,
              (u32)g_nlines, g_text_len >> 10, A->ms() - s_t0);
    A->wire(m);
}

/* One more piece laid out; 1 when the whole chapter is. */
static int lay_piece(void)
{
    if (!flow_done()) {
        if (s_txt) txt_more(PIECE);
        else if (!s_pdf) epub_text_more(PIECE);
        flow_more();
    }
    told_all();
    return flow_done();
}

/* Laid out until there are `want` lines, or one starting past text offset
 * `off`, or the chapter's end. */
static void ahead(int want, u32 off)
{
    char m[120];
    u32 t = A->ms();
    int told = 0;
    while ((g_nlines < want || (off && (!g_nlines || g_line[g_nlines - 1].off <= off))) && !lay_piece()) {
        if (A->ms() - t > 250) {             /* taking a while: say so */
            if (s_txt) A->format(m, sizeof m, "Reading the text, %u%%...", made() / 10);
            else A->format(m, sizeof m, "Laying out chapter %u, %u%%...", (u32)s_chap + 1, made() / 10);
            say(m, A_TEXT);
            show();
            told = 1;
            t = A->ms();
        } else A->pump(0);
    }
    if (told) s_say[0] = 0;
}
static void finish(void) { ahead(LINES_MAX + 1, 0); }

static void load(int c)
{
    char m[160];
    int ok = 1;
    if (c < 0) c = 0;
    if (c >= g_nchap) c = g_nchap - 1;
    if (c == s_chap && s_flowed == TW) return;
    s_t0 = A->ms(); s_told = 0;
    if (c != s_chap) {
        A->format(m, sizeof m, s_pdf ? "Reading page %u..." : s_txt ? "Reading part %u..." : "Unpacking chapter %u...", (u32)c + 1);
        say(m, A_TEXT);
        show();
        ok = s_pdf ? pdf_chapter(c) : s_txt ? txt_chapter(c) : epub_chapter(c);
        s_chap = c;
    }
    flow_begin(TW);
    s_top = 0; s_flowed = TW;
    ahead(2 * TH, 0);                    /* this page and the next */
    if (ok) s_say[0] = 0; else say(epub_why, A_ACCENT);
    A->format(m, sizeof m, "[owl] chapter %u of %u: first page in %u ms\n", (u32)c + 1, (u32)g_nchap, A->ms() - s_t0);
    A->wire(m);
    told_all();
}

static int last_page_top(void) { return g_nlines > 0 ? (g_nlines - 1) / TH * TH : 0; }

static void page(int dir)
{
    if (dir > 0) {
        ahead(s_top + 3 * TH, 0);
        if (s_top + TH < g_nlines) s_top += TH;
        else if (s_chap < g_nchap - 1) do load(s_chap + 1); while (g_text_empty && s_chap < g_nchap - 1);
        else say("This is the end of the book.", A_DIM);
    } else {
        if (s_top > 0) s_top = s_top > TH ? s_top - TH : 0;
        else if (s_chap > 0) { do load(s_chap - 1); while (g_text_empty && s_chap > 0); finish(); s_top = last_page_top(); }
        else say("This is the start of the book.", A_DIM);
    }
}

static void line(int dir)
{
    if (dir > 0) {
        ahead(s_top + 2 * TH + 1, 0);
        if (s_top + TH < g_nlines) s_top++;
        else if (s_chap < g_nchap - 1) load(s_chap + 1);
        else say("This is the end of the book.", A_DIM);
    } else {
        if (s_top > 0) s_top--;
        else if (s_chap > 0) { load(s_chap - 1); finish(); s_top = g_nlines > TH ? g_nlines - TH : 0; }
        else say("This is the start of the book.", A_DIM);
    }
}

/* A place in a chapter, from its text's offset. */
static void go(u32 chap, u32 off)
{
    load((int)chap);
    ahead(0, off);
    s_top = flow_line_at(off) / TH * TH;         /* pages start where paging from the chapter's start puts them */
    ahead(s_top + 2 * TH, 0);
}

static void go_percent(u32 p)
{
    u32 target, cum = 0;
    int c;
    if (p >= 100) { load(g_nchap - 1); finish(); s_top = last_page_top(); return; }
    target = s_total * p;                       /* in hundredths of a KB */
    for (c = 0; c < g_nchap - 1 && (cum + weight(c)) * 100 <= target; c++) cum += weight(c);
    load(c);
    finish();
    s_top = (int)((u32)g_nlines * ((target - cum * 100) / weight(c)) / 100) / TH * TH;
    if (s_top >= g_nlines) s_top = last_page_top();
}

/* ---- a PDF's real pages ---------------------------------------------------------- */
/* While a page is drawn: the screen and the music go on, and a key stops
 * it (kept for the main loop, which does it).  ctx 0: drawn ahead, quietly. */
static int keep_going(void *ctx, int permille)
{
    char m[120];
    A->pump(0);
    if (s_key < 0) s_key = A->key(&s_kmods);
    if (s_key >= 0) return 1;
    if (ctx && A->ms() - s_dt > 500) {
        A->format(m, sizeof m, "Drawing page %u of %u, %u%%...", (u32)s_pg + 1, (u32)g_nchap, (u32)permille / 10);
        say(m, A_TEXT);
        draw();
        s_dt = A->ms();
    }
    return 0;
}

static void to_words(const char *why)
{
    s_pages = 0; s_need = 0;
    pages_hide();
    s_flowed = 0;
    load(s_pg);
    if (why) say(why, A_ACCENT);
}

/* ---- fitting the text to the window -------------------------------------------
 * The zoom steps above the whole page fit the book's text column to the
 * window's width (pages.c), measured once a book, the first time one is
 * wanted; a key stops that, and it is done again later.  0 if stopped. */
static int s_measured;
static int measured(void)
{
    char m[120];
    u32 t = A->ms();
    int r;
    if (s_measured) return 1;
    say("Finding where the text is on the pages...", A_TEXT);
    show();
    r = pages_measure(keep_going, 0);
    s_say[0] = 0;
    if (r == 2) {
        A->format(m, sizeof m, "[owl] text column: %u to %u of 1024 across, %u to %u down, in %u ms\n", (u32)pages_column(0),
                  (u32)pages_column(2), (u32)pages_column(1), (u32)pages_column(3), A->ms() - t);
        A->wire(m);
    } else if (!r) A->wire("[owl] text column: stopped by a key\n");
    return s_measured = r != 0;
}

/* Where the view starts on a page: the text column's top (or foot), and
 * across, the column in the middle of the window, or its left edge when
 * it is wider. */
static void home_of(int pg, int foot, int *x, int *y)
{
    int b[4], w = pages_view_w(), h = pages_view_h(), pw, ph;
    if (!s_step) { *x = 0; *y = foot ? 1 << 30 : 0; }
    else {
        pages_ink(pg, s_step, b);
        *x = b[2] - b[0] <= w ? (b[0] + b[2] - w) / 2 : b[0];
        *y = foot ? b[3] - h : b[1];
    }
    pages_fit(pg, s_step, x, y, &pw, &ph);
}

/* The page s_pg in the window as s_step and the view say: at once if it
 * was drawn ahead, else drawn now, unless a key comes first. */
static void show_page(void)
{
    char m[120];
    int pw, ph, r, n;
    u32 t;
    if (s_step && !measured()) return;               /* a key: s_need stays */
    if (s_home) { home_of(s_pg, s_home == 2, &s_vx, &s_vy); s_home = 0; }
    if (!pages_fit(s_pg, s_step, &s_vx, &s_vy, &pw, &ph)) { to_words("This page could not be drawn, so here is its text."); return; }
    A->format(m, sizeof m, "[owl] page %u of %u, zoom %u: ", (u32)s_pg + 1, (u32)g_nchap, (u32)s_step);
    n = slen(m);
    if (pages_ready(s_pg, s_step, s_vx, s_vy)) {
        s_rough = pages_show();
        A->format(m + n, sizeof m - (u32)n, "shown at once (drawn before), rough %u\n", (u32)s_rough);
    } else {
        char d[80];
        A->format(d, sizeof d, "Drawing page %u of %u...", (u32)s_pg + 1, (u32)g_nchap);
        say(d, A_TEXT);
        show();
        t = s_dt = A->ms();
        r = pages_draw(s_pg, s_step, s_vx, s_vy, keep_going, &s_pg);
        s_say[0] = 0;
        if (r == PDR_STOPPED) {                      /* s_need stays: drawn again after the key */
            A->format(m + n, sizeof m - (u32)n, "stopped by a key after %u ms\n", A->ms() - t);
            A->wire(m);
            return;
        }
        if (r != PDR_OK) { to_words("This page could not be drawn, so here is its text."); return; }
        s_rough = pages_show();
        A->format(m + n, sizeof m - (u32)n, "drawn in %u ms, rough %u\n", A->ms() - t, (u32)s_rough);
    }
    A->wire(m);
    s_need = 0; s_ahead = 0;
}

/* The next page drawn while no key is pressed: shown at once when asked for. */
static void draw_ahead(void)
{
    char m[120];
    int x, y, r;
    u32 t = A->ms();
    s_ahead = 1;
    if (s_pg + 1 >= g_nchap) return;
    home_of(s_pg + 1, 0, &x, &y);
    r = pages_draw(s_pg + 1, s_step, x, y, keep_going, 0);
    if (r == PDR_STOPPED) s_ahead = 0;               /* tried again after the key */
    if (r != PDR_OK) return;
    A->format(m, sizeof m, "[owl] page %u of %u, zoom %u: drawn ahead in %u ms\n", (u32)s_pg + 2, (u32)g_nchap, (u32)s_step, A->ms() - t);
    A->wire(m);
}

static void turn_to(int pg, int bottom)
{
    if (pg < 0) { say("This is the start of the book.", A_DIM); return; }
    if (pg >= g_nchap) { say("This is the end of the book.", A_DIM); return; }
    if (pg != s_pg) s_rough = 0;
    s_pg = pg; s_home = bottom ? 2 : 1;
    s_need = 1;
}

/* Arrows: the view moves three quarters of the window over the text
 * column, or, at its edge (or when it all fits), the page turns: with the
 * column fitting the width, Left and Right turn pages and Up and Down
 * read down them. */
static void pan(int dx, int dy)
{
    int pw, ph, b[4], x = s_vx, y = s_vy, w = pages_view_w(), h = pages_view_h();
    if (!pages_fit(s_pg, s_step, &x, &y, &pw, &ph)) return;
    pages_ink(s_pg, s_step, b);
    if (dy > 0) {
        if (ph <= h || y >= ph - h || y + h >= b[3]) { turn_to(s_pg + 1, 0); return; }
        y += h * 3 / 4;
        if (y + h > b[3]) y = b[3] - h;
    } else if (dy < 0) {
        if (ph <= h || y <= 0 || y <= b[1]) { turn_to(s_pg - 1, 1); return; }
        y -= h * 3 / 4;
        if (y < b[1]) y = b[1];
    } else if (dx > 0) {
        if (pw <= w || x >= pw - w || x + w >= b[2]) { turn_to(s_pg + 1, 0); return; }
        x += w * 3 / 4;
        if (x + w > b[2]) x = b[2] - w;
    } else if (dx < 0) {
        if (pw <= w || x <= 0 || x <= b[0]) { turn_to(s_pg - 1, 0); return; }
        x -= w * 3 / 4;
        if (x < b[0]) x = b[0];
    }
    s_vx = x; s_vy = y;
    s_need = 1;
}

/* Zoom: the middle of the window stays where it is on the page; to and
 * from the whole page, the view starts at the text's top. */
static void zoom(int dir)
{
    int pw, ph, nw, nh, x = s_vx, y = s_vy, step, w = pages_view_w(), h = pages_view_h();
    if (!measured()) return;
    if ((step = pages_step(s_pg, s_step, dir)) < 0) {
        say(dir < 0 ? "The whole page is already in view." : "This is the closest zoom.", A_DIM);
        return;
    }
    if (!step || !s_step) { s_step = step; s_home = 1; s_need = 1; return; }
    if (!pages_fit(s_pg, s_step, &x, &y, &pw, &ph)) return;
    s_step = step;
    s_vx = 0; s_vy = 0;
    if (!pages_fit(s_pg, s_step, &s_vx, &s_vy, &nw, &nh) || pw < 1 || ph < 1) return;
    s_vx = (x + w / 2) * nw / pw - w / 2;        /* sizes are at most 30000: no overflow */
    s_vy = (y + h / 2) * nh / ph - h / 2;
    s_need = 1;
}

/* How a PDF was shown, kept with its place: 64 + twice the zoom step, + 1
 * for its words instead of its pages.  Below 64, an older owl's: twice
 * its step (0 the whole page, 1 the page's width, 2 and 3 that 1.5 and 2
 * times), + 1 for words; 0 nothing kept. */
static u32 view_kept(void) { return s_pdf ? 64 + (u32)s_step * 2 + !s_pages : 0; }
static void view_found(u32 v, int *step, int *words)
{
    static const u8 old[4] = { 0, STEP_FIT, 6, 8 };
    *words = v & 1;
    *step = v >= 64 ? (int)((v - 64) >> 1) : v ? old[(v >> 1) & 3] : STEP_FIT;
    if (*step > STEP_MAX) *step = STEP_FIT;
}

static void keep_place(void)
{
    if (!s_open || (!s_pages && s_chap < 0)) return;
    s_pl.chap = (u32)(s_pages ? s_pg : s_chap);
    s_pl.off = s_pages ? 0 : s_top < g_nlines ? g_line[s_top].off : 0;
    s_pl.view = view_kept();
    place_put(s_path, s_size, &s_pl);
}

/* A number typed on the status line; -1 if Esc. */
static int ask_number(const char *what)
{
    char t[8], m[200];
    int n = 0, key, mods;
    t[0] = 0;
    for (;;) {
        A->format(m, sizeof m, "%s %s_", what, t);
        say(m, A_BRIGHT);
        draw();
        while ((key = get_key(&mods)) < 0) A->pump(0);
        if (key == K_ESC) { s_say[0] = 0; return -1; }
        if (key == K_ENTER) { s_say[0] = 0; break; }
        if (key == K_BKSP && n) t[--n] = 0;
        else if (key >= '0' && key <= '9' && n < 5) { t[n++] = (char)key; t[n] = 0; }
        else if (key == '%' && n < 5) { t[n++] = '%'; t[n] = 0; }
    }
    if (!n) return -1;
    {
        int v = 0, i;
        for (i = 0; t[i] >= '0' && t[i] <= '9'; i++) v = v * 10 + (t[i] - '0');
        return t[i] == '%' ? 100000 + v : v;
    }
}

/* ---- opening a book ------------------------------------------------------------ */
static int open_book(const char *path)
{
    InvItem it;
    char m[300];
    int n, i;
    u32 t0, t1;
    const char *last = path;
    scopy(s_path, path, INV_PATH);
    if (!A->inv_stat(s_path, &it)) {                    /* as typed, then as the floppy names things */
        for (i = 0; s_path[i]; i++) if (s_path[i] >= 'a' && s_path[i] <= 'z') s_path[i] = (char)(s_path[i] - 32);
        if (!A->inv_stat(s_path, &it)) { A->format(s_why, sizeof s_why, "Cannot find %s.", path); return 0; }
    }
    for (i = 0; s_path[i]; i++) if (s_path[i] == '/' || s_path[i] == ':') last = s_path + i + 1;
    scopy(s_name, it.name[0] ? it.name : last, (int)sizeof s_name);
    if (it.folder) { scopy(s_why, "That is a folder, not a book.", sizeof s_why); return 0; }
    s_size = it.size;
    t0 = A->ms();
    s_txt = txt_kind(s_name);
    n = s_txt ? 0 : A->inv_read_at(s_path, 0, g_raw, 2048);   /* a PDF, an EPUB too big to hold, a text, are read as they are wanted */
    s_pdf = n > 0 && pdf_is(g_raw, (u32)n);
    g_file_len = 0;
    if (!s_txt && !s_pdf && it.size <= BOOK_MAX) {
        A->format(m, sizeof m, "Reading the book, %u KB...", (it.size + 1023) >> 10);
        say(m, A_TEXT);
        show();
        n = A->inv_read(s_path, g_file, BOOK_MAX);
        if (n < 0) { scopy(s_why, A->inv_why(), sizeof s_why); return 0; }
        g_file_len = (u32)n;
    }
    say(s_txt ? "Reading the text..." : s_pdf ? "Finding the pages..." : "Finding the chapters...", A_TEXT);
    show();
    t1 = A->ms();
    if ((s_txt ? txt_open(s_path, s_size, s_txt == 2) : s_pdf ? pdf_open_text(s_path, s_size) : epub_open(it.size <= BOOK_MAX ? g_file : 0, it.size <= BOOK_MAX ? g_file_len : it.size, s_path)) <= 0) { scopy(s_why, epub_why, sizeof s_why); return 0; }
    for (s_total = 0, i = 0; i < g_nchap; i++) s_total += weight(i);
    s_open = 1;
    A->format(m, sizeof m, "[owl] opened %s: %u chapters, %u KB, read in %u ms, opened in %u ms\n", s_path, (u32)g_nchap,
              s_size >> 10, t1 - t0, A->ms() - t1);
    A->wire(m);
    {   /* greys for pages, in the colours an app may set: given back when owl leaves */
        u8 grey[A_PAL_APP_N * 3];
        for (i = 0; i < A_PAL_APP_N * 3; i++) grey[i] = (u8)(i / 3 * 63 / (A_PAL_APP_N - 1));
        A->palette(A_PAL_APP, A_PAL_APP_N, grey);
    }
    i = place_get(s_path, s_size, &s_pl) && s_pl.chap < (u32)g_nchap;
    view_found(i ? s_pl.view : 0, &s_step, &n);
    if (s_pdf && !n) {                           /* real pages, unless words were asked for last time */
        say("Getting the pages ready...", A_TEXT);
        show();
        if (pages_start()) {
            s_pages = 1; s_need = 1; s_home = 1;
            s_pg = i ? (int)s_pl.chap : 0;
            s_say[0] = 0;
            if (i) say("Back where you left off.", A_DIM);
            return 1;
        }
        A->wire("[owl] the page drawer would not start: words only\n");
    }
    if (i) {
        go(s_pl.chap, s_pl.off);
        say("Back where you left off.", A_DIM);
    } else {
        s_pl.marked = 0;
        load(0);
    }
    return 1;
}

/* ---- another book, chosen in owl (pick.c) ---------------------------------------
 * The one open is closed, its place kept, and everything about it let go
 * before the next is opened. */
static void reopen(const char *path)
{
    char m[INV_PATH + 200];
    keep_place();
    if (s_pages) pages_hide();
    pages_stop();
    s_open = s_pdf = s_pages = s_txt = 0; s_chap = -1; g_measure = g_nowrap = 0; s_top = 0; s_flowed = 0; s_total = 0;
    s_pg = 0; s_step = STEP_FIT; s_vx = s_vy = 0; s_need = s_ahead = s_rough = s_home = s_measured = 0;
    s_why[0] = 0; s_name[0] = 0; s_tocn = -1; s_pane = 0;
    memset(&s_pl, 0, sizeof s_pl);
    g_text_cap = TEXT_MAX;                       /* a PDF's was smaller */
    if (!open_book(path)) {
        s_say[0] = 0;
        A->format(m, sizeof m, "[owl] would not open %s: %s\n", path, s_why);
        A->wire(m);
    }
}

static void pick_start(void)
{
    if (s_pages) pages_hide();
    pick_open(s_path[0] ? s_path : 0, s_open);
    s_picking = 1;
}

/* A key for the chooser: 1 when owl leaves (closed with no book open). */
static int picking(int key)
{
    int r = pick_key(key);
    if (!r) return 0;
    s_picking = 0;
    A->win_close();                              /* the book's window drawn whole again */
    if (r < 0) {
        if (!s_open) return !s_why[0];
        s_reshow = s_pages;
        return 0;
    }
    reopen(pick_path());
    return 0;
}

/* ---- the contents pane's keys ----------------------------------------------------- */
static void pane_show(int on)
{
    s_pane = on;
    if (s_pages) { pages_hide(); s_reshow = 1; s_ahead = 0; }   /* every cell drawn again, then the page beside the pane (its copy is where the next page was drawn ahead) */
}

static void pane_open(void)
{
    char m[80];
    if (s_tocn < 0) {
        say("Reading the contents...", A_TEXT);
        show();
        s_tocn = toc_build(s_pdf);
        s_say[0] = 0;
        A->format(m, sizeof m, "[owl] contents: %u entries\n", (u32)s_tocn);
        A->wire(m);
    }
    s_psel = pane_here();
    s_ptop = s_psel - (TH - 1) / 2;
    if (s_ptop < 0) s_ptop = 0;
    pane_show(1);
}

static void pane_key(int key)
{
    char m[80];
    int rows = TH - 1, at;
    switch (key) {
    case K_UP: s_psel--; break;
    case K_DOWN: s_psel++; break;
    case K_PGUP: s_psel -= rows; s_ptop -= rows; break;
    case K_PGDN: s_psel += rows; s_ptop += rows; break;
    case K_HOME: s_psel = 0; break;
    case K_END: s_psel = pane_n() - 1; break;
    case K_ESC: case 'c': case 'C': pane_show(0); break;
    case K_ENTER:
        if (s_psel < 0 || s_psel >= pane_n()) break;
        at = pane_at(s_psel);
        pane_show(0);
        if (s_pages) turn_to(at, 0);
        else { load(at); s_top = 0; }
        A->format(m, sizeof m, "[owl] contents: to %s %u\n", s_pdf ? "page" : "chapter", (u32)at + 1);
        A->wire(m);
        break;
    }
    if (s_ptop > pane_n() - rows) s_ptop = pane_n() - rows;
    if (s_ptop < 0) s_ptop = 0;
}

int app_main(const Api *api, int argc, char **argv)
{
    char path[INV_PATH];
    int key, mods, i, n = 0;
    A = api;
    A->keys_text(0);
    /* the book's name may have spaces in it: every word but a last "back" */
    if (argc >= 3 && same_ci(argv[argc - 1], "back")) { s_back = 1; argc--; }
    path[0] = 0;
    for (i = 1; i < argc; i++) {
        int k;
        if (i > 1 && n < INV_PATH - 1) path[n++] = ' ';
        for (k = 0; argv[i][k] && n < INV_PATH - 1; k++) path[n++] = argv[i][k];
    }
    path[n] = 0;
    draw();
    if (path[0] && !open_book(path)) {
        char m[INV_PATH + 200];
        s_say[0] = 0;
        A->format(m, sizeof m, "[owl] would not open %s: %s\n", path, s_why);
        A->wire(m);
    }
    if (!path[0]) pick_start();                  /* no book named: choose one */

    for (;;) {
        draw();
        if (s_reshow) { pages_aside(s_px * pages_cell_w()); s_reshow = 0; }
        if (s_picking || s_pane) { }
        else if (s_open && s_pages && s_need && s_key < 0) { show_page(); draw(); }
        else if (s_open && !s_pages && TW != s_flowed) {   /* the screen changed under the book: laid out again */
            u32 off = s_top < g_nlines ? g_line[s_top].off : 0;
            go((u32)s_chap, off);
            draw();
        }
        {   /* waiting for a key: the rest of the chapter laid out, or the next page drawn, meanwhile */
            u32 drawn = A->ms();
            while ((key = get_key(&mods)) < 0) {
                if (s_open && s_pages && !s_need && !s_ahead && !s_pane && !s_picking) draw_ahead();
                else if (s_open && !s_pages && !flow_done()) {
                    if (lay_piece() || A->ms() - drawn > 500) { draw(); drawn = A->ms(); }
                }
                A->pump(0);
            }
        }
        if (s_picking) { if (picking(key)) break; continue; }
        if (s_pane) { pane_key(key); continue; }
        if (key != K_ESC) s_say[0] = 0;
        if (key == K_ESC) break;
        if (key == 'o' || key == 'O') { pick_start(); continue; }
        if (!s_open) continue;
        if (key == 'c' || key == 'C') { if (!s_txt) pane_open(); continue; }
        if (key == 't' || key == 'T') {
            if (!s_pdf) continue;
            if (s_pages) to_words(0);
            else if (pages_start()) { s_pages = 1; s_pg = s_chap; s_home = 1; s_need = 1; }
            else say("There is not enough memory to draw the pages.", A_ACCENT);
            continue;
        }
        if (s_pages) {
            switch (key) {
            case K_RIGHT: pan(1, 0); break;
            case K_LEFT: pan(-1, 0); break;
            case K_DOWN: pan(0, 1); break;
            case K_UP: pan(0, -1); break;
            case K_PGDN: case ' ': turn_to(s_pg + 1, 0); break;
            case K_PGUP: turn_to(s_pg - 1, 0); break;
            case K_HOME: turn_to(0, 0); break;
            case K_END: turn_to(g_nchap - 1, 0); break;
            case '+': case '=': zoom(1); break;
            case '-': zoom(-1); break;
            case 'g': case 'G': {
                int v = ask_number("Go to which page (or per cent, with %):");
                if (v >= 100000) turn_to((int)((u32)(v - 100000 > 100 ? 100 : v - 100000) * (u32)(g_nchap - 1) / 100), 0);
                else if (v >= 0) turn_to(v > 0 ? (v > g_nchap ? g_nchap : v) - 1 : 0, 0);
                break;
            }
            case 'b':
                if (mods & M_SHIFT) goto page_mark;
                if (marked_here()) { s_pl.marked = 0; say("Bookmark removed.", A_DIM); }
                else {
                    s_pl.marked = 1; s_pl.mark_chap = (u32)s_pg; s_pl.mark_off = 0;
                    say("Bookmarked. \1Shift-B\1 returns here from anywhere in the book.", A_DIM);
                }
                keep_place();
                break;
            case 'B':
            page_mark:
                if (!s_pl.marked) { say("No bookmark yet. \1B\1 bookmarks this page.", A_DIM); break; }
                turn_to((int)s_pl.mark_chap, 0);
                say("At the bookmark.", A_DIM);
                break;
            default: continue;
            }
            {
                char m[120];
                A->format(m, sizeof m, "[owl] at page %u of %u, zoom %u, %u%%\n", (u32)s_pg + 1, (u32)g_nchap, (u32)s_step, percent());
                A->wire(m);
            }
            continue;
        }
        switch (key) {
        case K_RIGHT: case K_PGDN: case ' ': page(1); break;
        case K_LEFT: case K_PGUP: page(-1); break;
        case K_DOWN: line(1); break;
        case K_UP: line(-1); break;
        case K_HOME: load(0); s_top = 0; break;
        case K_END: load(g_nchap - 1); finish(); s_top = last_page_top(); break;
        case 'g': case 'G': {
            int v = ask_number(s_pdf ? "Go to which page (or per cent, with %):" : "Go to how far, in per cent:");
            if (v < 0) break;
            if (v >= 100000) go_percent((u32)(v - 100000));
            else if (s_pdf) { load(v > 0 ? v - 1 : 0); }
            else go_percent((u32)v);
            break;
        }
        case 'b':
            if (mods & M_SHIFT) goto back_to_mark;
            if (marked_here()) { s_pl.marked = 0; say("Bookmark removed.", A_DIM); }
            else {
                s_pl.marked = 1; s_pl.mark_chap = (u32)s_chap;
                s_pl.mark_off = s_top < g_nlines ? g_line[s_top].off : 0;
                say("Bookmarked. \1Shift-B\1 returns here from anywhere in the book.", A_DIM);
            }
            keep_place();
            break;
        case 'B':
        back_to_mark:
            if (!s_pl.marked) { say("No bookmark yet. \1B\1 bookmarks this page.", A_DIM); break; }
            go(s_pl.mark_chap, s_pl.mark_off);
            say("At the bookmark.", A_DIM);
            break;
        default: break;
        }
        if (key == 'b' || key == 'B' || key == 'g' || key == 'G' || key == K_HOME || key == K_END ||
            key == K_LEFT || key == K_RIGHT || key == K_PGUP || key == K_PGDN || key == ' ') {
            char m[120];
            A->format(m, sizeof m, "[owl] at chapter %u of %u, line %u of %u, %u%%\n", (u32)s_chap + 1, (u32)g_nchap,
                      (u32)s_top + 1, (u32)g_nlines, percent());
            A->wire(m);
        }
    }
    if (s_open) {
        say("Saving your place...", A_TEXT);
        show();
        keep_place();
    }
    if (s_back && s_path[0]) {
        char m[INV_PATH + 16];
        A->format(m, sizeof m, "inventory \"%s\"", s_path);
        A->then(m);
    }
    A->win_close();
    return 0;
}
