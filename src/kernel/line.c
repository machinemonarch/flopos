/* ===========================================================================
 * line.c -- the line editor.
 *
 * Insert, delete either way, move by character or to either end, and a
 * history ring on the up and down arrows.  It knows nothing about the
 * terminal: it holds a string and a caret, and whoever owns the screen
 * asks for them.
 * ===========================================================================
 */
#include "flopos.h"

#define HIST_N 24

static int  s_code[LINE_MAX + 1];       /* the characters, wide ones too  */
static char s_text[LINE_MAX * 4 + 1 + 4];   /* the same as a string (ch_put)  */
static int  s_len, s_caret;
static int  s_anchor = -1;              /* Shift and the arrows: where the pick began */

static char (*s_hist)[LINE_MAX * 4 + 1];  /* HIST_N of them, from the heap */
static int  s_hist_count;                /* how many are filled           */
static int  s_hist_next;                 /* where the next one goes        */
static int  s_hist_pos;                  /* 0 = editing, 1.. = looking back */

void line_init(void)
{
    if (!s_hist) s_hist = (char (*)[LINE_MAX * 4 + 1])halloc(HIST_N * (LINE_MAX * 4 + 1));
    s_len = s_caret = 0;
    s_code[0] = 0;
    s_hist_count = s_hist_next = s_hist_pos = 0;
}

void line_reset(void)
{
    s_anchor = -1;
    s_len = s_caret = 0;
    s_code[0] = 0;
    s_hist_pos = 0;
}

const char *line_text(void)
{
    int i, n = 0;
    for (i = 0; i < s_len; i++) n += ch_put(s_text + n, s_code[i]);
    s_text[n] = 0;
    return s_text;
}
/* The line as it is shown: the Korean syllable being made in it, at the
 * caret, which then stands after it. */
const char *line_shown(int *caret)
{
    int i, n = 0, p = keymap_preedit();
    for (i = 0; i <= s_len; i++) {
        if (i == s_caret && p) n += ch_put(s_text + n, p);
        if (i < s_len) n += ch_put(s_text + n, s_code[i]);
    }
    s_text[n] = 0;
    *caret = s_caret + (p != 0);
    return s_text;
}
int         line_caret(void) { return s_caret; }

/* What is picked, from a up to b: 0 if nothing. */
int line_pick(int *a, int *b)
{
    if (s_anchor < 0 || s_anchor == s_caret) return 0;
    *a = s_anchor < s_caret ? s_anchor : s_caret;
    *b = s_anchor < s_caret ? s_caret : s_anchor;
    return 1;
}

static void set_from(const char *s)
{
    int i = 0, c;
    while (i < LINE_MAX && (c = ch_next(&s)) != 0) s_code[i++] = c;
    s_code[i] = 0;
    s_len = i;
    s_caret = i;
}

static void history_push(const char *s)
{
    int i;
    if (!s[0]) return;

    /* Do not store the same thing twice in a row. */
    if (s_hist_count) {
        int last = (s_hist_next - 1 + HIST_N) % HIST_N;
        const char *p = s_hist[last];
        for (i = 0; p[i] == s[i]; i++) if (!s[i]) return;
    }

    for (i = 0; s[i] && i < LINE_MAX * 4; i++) s_hist[s_hist_next][i] = s[i];
    s_hist[s_hist_next][i] = 0;
    s_hist_next = (s_hist_next + 1) % HIST_N;
    if (s_hist_count < HIST_N) s_hist_count++;
}

static void history_recall(int delta)
{
    int pos = s_hist_pos + delta;
    int idx;

    if (pos < 0) pos = 0;
    if (pos > s_hist_count) pos = s_hist_count;
    s_hist_pos = pos;

    if (pos == 0) { s_len = s_caret = 0; s_code[0] = 0; return; }
    idx = (s_hist_next - pos + HIST_N * 2) % HIST_N;
    set_from(s_hist[idx]);
}

static void insert(int c)
{
    int i;
    if (s_len >= LINE_MAX) return;
    for (i = s_len; i > s_caret; i--) s_code[i] = s_code[i - 1];
    s_code[s_caret] = c;
    s_len++;
    s_caret++;
    s_code[s_len] = 0;
}

static void erase_at(int at)
{
    int i;
    if (at < 0 || at >= s_len) return;
    for (i = at; i < s_len - 1; i++) s_code[i] = s_code[i + 1];
    s_len--;
    s_code[s_len] = 0;
}

/* The picked part: to the one clipboard, out of the line, or both. */
static void copy_pick(void)
{
    static char buf[LINE_MAX * 4 + 1];
    int a, b, n = 0;
    if (!line_pick(&a, &b)) return;
    while (a < b) n += ch_put(buf + n, s_code[a++]);
    clip_put(buf, n);
    term_pick_copied();
}

static int cut_pick(void)
{
    int a, b;
    if (!line_pick(&a, &b)) { s_anchor = -1; return 0; }
    while (b > a) erase_at(--b);
    s_caret = a;
    s_anchor = -1;
    return 1;
}

static void paste(void)
{
    static char buf[LINE_MAX * 4 + 1];
    const char *p = buf;
    int c;
    cut_pick();
    clip_get(buf, sizeof buf);
    while ((c = ch_next(&p)) != 0) if (c >= 32) insert(c);
}

/* Shift held: the pick grows from where the caret was; without: it goes. */
static void moving(int event)
{
    if (!(event & KEV_SHIFT)) s_anchor = -1;
    else if (s_anchor < 0) s_anchor = s_caret;
}

static int word_edge(int at, int dir)
{
    if (dir < 0) {
        while (at > 0 && s_code[at - 1] == ' ') at--;
        while (at > 0 && s_code[at - 1] != ' ') at--;
    } else {
        while (at < s_len && s_code[at] != ' ') at++;
        while (at < s_len && s_code[at] == ' ') at++;
    }
    return at;
}

/* A character from somewhere that has no scancodes.  The far end of a
 * serial line sends CR for return and either backspace or delete for
 * rubout, depending on whose terminal it is, so accept all of them. */
int line_inject(int c)
{
    if (c == '\r' || c == '\n') {
        s_code[s_len] = 0;
        history_push(line_text());
        return 1;
    }
    if (c == 0x08 || c == 0x7F) {        /* backspace or delete            */
        if (s_caret > 0) { s_caret--; erase_at(s_caret); }
        return 0;
    }
    if (c == 0x03) return 2;             /* ^C: the caller drops the line  */
    if (c == 0x15) {                     /* ^U                             */
        s_len = s_caret = 0;
        s_code[0] = 0;
        return 0;
    }
    if (c == 0x1B) {                     /* escape: abandon the line       */
        s_len = s_caret = 0;
        s_code[0] = 0;
        return 0;
    }
    if (c >= 32 && c < 127) insert(c);
    return 0;
}

/* ---- Tab: the first word finished, from the words the shell knows ----
 * One that fits is written out whole; several are written out as far as
 * they agree, and Tab again goes through them one by one (Shift-Tab back). */
#define TAB_N 48
static char s_tab[TAB_N][16];
static int  s_tab_n, s_tab_i, s_tab_live;
static char s_tab_typed[16];

static void tab_take(const char *w, void *ctx)
{
    int i, k;
    (void)ctx;
    for (i = 0; s_tab_typed[i]; i++) if ((w[i] | 32) != (s_tab_typed[i] | 32)) return;
    if (s_tab_n >= TAB_N) return;
    for (k = 0; k < s_tab_n; k++) {      /* each word once */
        for (i = 0; w[i] && w[i] == s_tab[k][i]; i++) { }
        if (w[i] == s_tab[k][i]) return;
    }
    for (i = 0; w[i] && i < 15; i++) s_tab[s_tab_n][i] = w[i];
    s_tab[s_tab_n][i] = 0;
    s_tab_n++;
}

static int before(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return (u8)*a < (u8)*b;
}

static void tab(int back)
{
    int i, k, n;
    if (s_tab_live && s_tab_n > 1) {     /* again: the next one */
        s_tab_i = s_tab_i < 0 ? (back ? s_tab_n - 1 : 0) : (s_tab_i + (back ? s_tab_n - 1 : 1)) % s_tab_n;
        set_from(s_tab[s_tab_i]);
        return;
    }
    if (s_caret != s_len || s_len >= 15) return;
    for (i = 0; i < s_len; i++) if (s_code[i] <= ' ' || s_code[i] > 126) return;   /* the first word only */
    for (i = 0; i < s_len; i++) s_tab_typed[i] = (char)s_code[i];
    s_tab_typed[i] = 0;
    s_tab_n = 0;
    shell_names(tab_take, 0);
    if (!s_tab_n) return;
    for (i = 1; i < s_tab_n; i++)        /* in order, so Tab goes through them alphabetically */
        for (k = i; k > 0 && before(s_tab[k], s_tab[k - 1]); k--) {
            char t[16];
            int j;
            for (j = 0; j < 16; j++) { t[j] = s_tab[k][j]; s_tab[k][j] = s_tab[k - 1][j]; s_tab[k - 1][j] = t[j]; }
        }
    if (s_tab_n == 1) {
        set_from(s_tab[0]);
        insert(' ');
        return;
    }
    for (n = 0; s_tab[0][n]; n++) {      /* as far as they all agree */
        for (k = 1; k < s_tab_n && s_tab[k][n] == s_tab[0][n]; k++) { }
        if (k < s_tab_n) break;
    }
    s_tab_live = 1;
    if (n > s_len) {
        char w[16];
        for (i = 0; i < n; i++) w[i] = s_tab[0][i];
        w[n] = 0;
        set_from(w);
        s_tab_i = -1;
    } else {
        s_tab_i = back ? s_tab_n - 1 : 0;
        set_from(s_tab[s_tab_i]);
    }
}

int line_key(int event)
{
    int sc = KEV_SCAN(event);
    int c;

    if (sc == SC_TAB && !(event & (KEV_CTRL | KEV_ALT))) {
        s_anchor = -1;
        int b[8];
        if (!keymap_pending(b, 8)) tab((event & KEV_SHIFT) != 0);
        return 0;
    }
    s_tab_live = 0;

    switch (sc) {
    case SC_ENTER:
        s_anchor = -1;
        if (keymap_settle())             /* a last n, say: ン before the line goes */
            for (c = keymap_more(); c; c = keymap_more()) insert(c);
        s_code[s_len] = 0;
        history_push(line_text());
        return 1;

    case SC_BKSP:
        if (keymap_unwind()) return 0;   /* a letter of the syllable being made */
        if (cut_pick()) return 0;
        if (s_caret > 0) { s_caret--; erase_at(s_caret); }
        return 0;

    case SC_DEL:                         /* keypad or the real Delete key  */
        if (cut_pick()) return 0;
        erase_at(s_caret);
        return 0;

    case SC_LEFT:
        moving(event);
        if (event & KEV_CTRL) s_caret = word_edge(s_caret, -1);
        else if (s_caret > 0) s_caret--;
        return 0;

    case SC_RIGHT:
        moving(event);
        if (event & KEV_CTRL) s_caret = word_edge(s_caret, +1);
        else if (s_caret < s_len) s_caret++;
        return 0;

    case SC_HOME:
        moving(event);
        s_caret = 0;
        return 0;

    case SC_END:
        moving(event);
        s_caret = s_len;
        return 0;

    case SC_UP:
        s_anchor = -1;
        history_recall(+1);
        return 0;

    case SC_DOWN:
        s_anchor = -1;
        history_recall(-1);
        return 0;

    case SC_ESC:
        s_anchor = -1;
        s_len = s_caret = 0;
        s_code[0] = 0;
        s_hist_pos = 0;
        return 0;

    default:
        break;
    }

    /* Control codes we honour, before the keymap gets a look in. */
    if (event & KEV_CTRL) {
        /* By the letter on the key, so ^A is where the A is on a French
         * board too. */
        switch (keymap_key(event & ~KEV_CTRL) | 0x20) {
        case 'c':                        /* something picked: copied; else ^C drops the line */
            if (line_pick(&c, &c)) { copy_pick(); return 0; }
            return 2;
        case 'x': copy_pick(); cut_pick(); return 0;
        case 'v': paste(); return 0;
        case 'u': s_anchor = -1; s_len = s_caret = 0; s_code[0] = 0; return 0;
        case 'a': s_anchor = 0; s_caret = s_len; return 0;   /* all of it, as everywhere */
        case 'e': s_caret = s_len; return 0;
        case 'k': while (s_len > s_caret) erase_at(s_caret); return 0;
        default: return 0;
        }
    }

    c = keymap_char(event);
    if (c) cut_pick();                   /* typing over a pick replaces it */
    while (c) { insert(c); c = keymap_more(); }
    return 0;
}
