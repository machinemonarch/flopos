/* ===========================================================================
 * text.c -- a text file as a book: .TXT, and .NFO, DOS's text with box art.
 *
 * Read from the drive as it is wanted, never whole, so a text of any size
 * opens.  It is cut into parts of PART bytes (each part's lines fit in
 * g_line), each a chapter to owl, starting after a line's end; a part is
 * read and made into text a piece at a time, the first page shown at once.
 *
 * A .TXT is wrapped at words, the lines it has kept, and so is its
 * indent.  An .NFO is not wrapped: its lines are shown as they are, every
 * space kept, in the middle of the window as wide as its widest line, and
 * what is past the window's edge is not shown.  Which characters a file
 * holds (UTF-8, Windows' or DOS's) is lib/textfile's guess.
 * ===========================================================================
 */
#include "owl.h"
#include "textfile.h"
#pragma GCC optimize("Os")       /* small over fast: the reading of the file is the wait, not this */

#define PART  (96u << 10)                /* bytes a part: fewer than LINES_MAX lines, whatever they are */
#define EDGE  4096u                      /* a part starts after the first line end in its first EDGE bytes */

static const char *s_path;
static u32 s_len;                        /* the text's bytes: to a DOS text's end mark (Ctrl-Z) */
static int s_enc, s_dos;
static u32 s_from, s_pos, s_end;         /* the part's bytes, and how far it is read */
static int s_col, s_lead, s_cr, s_bad;
static u32 T;

int txt_kind(const char *name)
{
    int n = slen(name);
    if (n > 4 && name[n - 4] == '.') {
        if (same_ci(name + n - 3, "TXT")) return 1;
        if (same_ci(name + n - 3, "NFO")) return 2;
    }
    return 0;
}

/* Where part c starts: after the first line end in its first EDGE bytes,
 * else at a character's start. */
static u32 part_start(int c)
{
    u8 *e = g_file;                      /* a text has no other use for it */
    u32 at = (u32)c * PART, i;
    int n;
    if (c <= 0) return 0;
    if (at >= s_len) return s_len;
    n = A->inv_read_at(s_path, at, e, EDGE);
    if (n <= 0) { s_bad = 1; return at; }
    for (i = 0; i < (u32)n; i++) if (e[i] == '\n') return at + i + 1;
    for (i = 0; s_enc == TF_UTF8 && i < 3 && i < (u32)n && (e[i] & 0xC0) == 0x80; i++) { }
    return at + i;
}

u32 txt_weight(int c)                    /* a part's KB, for how far along */
{
    u32 a = (u32)c * PART, b = a + PART > s_len ? s_len : a + PART;
    return b > a + 1024 ? (b - a) >> 10 : 1;
}

int txt_open(const char *path, u32 size, int dos)
{
    char m[160];
    int n, i, col = 0, wide = 8;
    s_path = path; s_len = size; s_dos = dos; s_bad = 0;
    { const u8 *l = tf_letters(&n); A->letters(l, n); }   /* DOS's signs the font lacks */
    n = size ? A->inv_read_at(path, 0, g_raw, 32u << 10) : 0;
    if (n < 0) { epub_why = A->inv_why(); return -1; }
    s_enc = tf_guess(g_raw, (u32)n, dos);
    if (s_enc == TF_CP437)                       /* DOS's end mark: what is after it is not text */
        for (i = 0; i < n; i++) if (g_raw[i] == 0x1A) { s_len = (u32)i; break; }
    if (dos) {                                   /* the widest line, in letters */
        const u8 *p = g_raw, *e = g_raw + ((u32)n < s_len ? (u32)n : s_len);
        while (p < e) {
            int ch, k = tf_get(s_enc, p, e, &ch);
            p += k;
            if (ch == '\n' || ch == '\r') col = 0;
            else if (ch == '\t') col = (col + 8) & ~7;
            else if (ch >= 32) col++;
            if (col > wide) wide = col;
        }
    }
    g_measure = dos ? wide : 80;                 /* a text's lines are kept up to 80 letters */
    g_nowrap = dos;
    g_nchap = s_len ? (int)((s_len + PART - 1) / PART) : 1;
    g_title[0] = 0;
    A->format(m, sizeof m, "[owl] text: %s, %u parts, widest line %u\n", tf_name(s_enc), (u32)g_nchap, (u32)wide);
    A->wire(m);
    return g_nchap;
}

/* ---- a part into g_text ---------------------------------------------------- */
static void put(u8 b) { if (T < g_text_cap - 8) g_text[T++] = b; }
static void letter(int c)
{
    char w[4];
    int k, n = a_ch_put(w, tf_shown(c));
    for (k = 0; k < n; k++) put((u8)w[k]);
    s_col++; s_lead = 0;
}
static void space(void) { put(s_dos || s_lead ? T_SPACE : ' '); s_col++; }

static void one(int c)
{
    if (c == '\n' && s_cr) { s_cr = 0; return; }   /* CR LF: one line end */
    s_cr = c == '\r';
    if (c == '\n' || c == '\r') { put(T_NL); s_col = 0; s_lead = 1; return; }
    if (c == '\t') { do space(); while (s_col & 7); return; }
    if (c == ' ' || !c) { space(); return; }     /* DOS's 0 is a blank too */
    if (c == '\f') { put(T_PAGE); return; }      /* a new page, as printers took it */
    if (c == 0xFEFF) return;                     /* UTF-8's mark at a file's start: not a letter */
    if (c >= 32) letter(c);
}

static void quiet(const char *t)
{
    put(T_STYLE); put(S_DIM);
    while (*t) put((u8)*t++);
}

int txt_chapter(int c)
{
    look_reset();
    g_raw_used = 0;
    T = 0; g_text_len = 0; g_text_done = 0; g_text_empty = 0;
    s_col = 0; s_lead = 1; s_cr = 0; s_bad = 0;
    s_from = s_pos = part_start(c);
    s_end = c + 1 < g_nchap ? part_start(c + 1) : s_len;
    if (s_bad) { epub_why = A->inv_why(); s_pos = s_end; }
    return !s_bad;
}

/* budget bytes more of the part read and made; 1 when it all is. */
int txt_more(u32 budget)
{
    if (g_text_done) return 1;
    while (budget && s_pos < s_end && !s_bad) {
        u32 at = s_pos & ~2047u, want = (s_pos - at + budget + 2047) & ~2047u, stop, i;
        int n;
        if (want > RAW_MAX) want = RAW_MAX;
        n = A->inv_read_at(s_path, at, g_raw, want);
        if (n <= 0) { s_bad = 1; break; }
        stop = at + (u32)n;                      /* a character cut by the piece's end is read with the next */
        if (stop < s_end) stop = stop - 3 > s_pos ? stop - 3 : stop;
        if (stop > s_end) stop = s_end;
        for (i = s_pos - at; at + i < stop; ) {
            int ch;
            i += (u32)tf_get(s_enc, g_raw + i, g_raw + ((u32)n < s_end - at ? (u32)n : s_end - at), &ch);
            one(ch);
        }
        budget = at + i - s_pos >= budget ? 0 : budget - (at + i - s_pos);
        s_pos = at + i;
    }
    if (s_bad) {
        char m[160];
        A->format(m, sizeof m, "(The rest could not be read. %s)", A->inv_why());
        if (T) { put(T_NL); put(T_NL); }
        quiet(m);
        epub_why = A->inv_why();
        s_pos = s_end;
    }
    if (s_pos >= s_end) {
        if (!T) { quiet(s_len ? "(This part is empty.)" : "(This file is empty.)"); g_text_empty = s_len != 0; }
        g_text_done = 1;
    }
    g_text_len = T;
    return g_text_done;
}

u32 txt_part(void) { return g_text_done || s_end <= s_from ? 1000 : (s_pos - s_from) * 1000 / (s_end - s_from); }   /* a part: 100 KB at most */
