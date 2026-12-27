/* ===========================================================================
 * pick.c -- choosing a book inside owl: the drives, their folders, and the
 * books in them (EPUB and PDF; other files are left out).
 *
 * At the top are the drives there are: the floppy, the card (or hard disk)
 * and the CD.  Enter goes into a drive or a folder, or opens a book;
 * Backspace or Left goes up, back to the drives from a drive's top.  The
 * inv_ calls go to the drive looked at (inv_drive; the CD through drive
 * 0), and back to the book's drive if nothing is chosen.
 * ===========================================================================
 */
#include "owl.h"
#include "drives.h"
#pragma GCC optimize("Os")       /* small over fast: a list, a key at a time, and the drives are the wait */

#define PICK_MAX  600
#define PICK_POOL (16u << 10)
enum { E_FOLDER, E_BOOK, E_DRIVE };
static struct { u32 name, size; u8 kind, drive; } s_e[PICK_MAX];
static int  s_n, s_more;                 /* s_more: things left out, no room */
static char s_pool[PICK_POOL];
static u32  s_used;
static int  s_sel, s_top, s_rows = 1;
static int  s_where;                     /* -1 the drives; 0 or 1 an inventory drive; 2 the CD */
static char s_dir[INV_PATH];             /* the folder in it: "" its top ("CD:" on the CD) */
static int  s_was, s_cur;                /* the drive owl's calls went to before; go to now */
static int  s_hard, s_book;
static char s_say[160];
static u8   s_say_c;
static char s_path[INV_PATH];

const char *pick_path(void) { return s_path; }
static void say(const char *t, u8 c) { scopy(s_say, t, (int)sizeof s_say); s_say_c = c; }
static int up_c(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }

static const char *word(int where) { return drive_word(where, s_hard); }   /* lib/drives */
static int on(int d)
{
    int r = 1;
    if (d != s_cur) { r = A->inv_drive(d) >= 0; s_cur = d; }
    return r;
}

static int is_book(const char *n)
{
    int i, dot = -1;
    char e[5];
    for (i = 0; n[i]; i++) if (n[i] == '.') dot = i;
    if (dot < 0 || i - dot - 1 > 4) return 0;
    for (i = 0; n[dot + 1 + i]; i++) e[i] = (char)up_c((u8)n[dot + 1 + i]);
    e[i] = 0;
    return same_ci(e, "EPUB") || same_ci(e, "EPU") || same_ci(e, "PDF") || same_ci(e, "TXT") || same_ci(e, "NFO");
}

static void add(const char *name, u32 size, int kind, int drive)
{
    u32 n = (u32)slen(name) + 1;
    if (s_n >= PICK_MAX || n > PICK_POOL - s_used) { s_more++; return; }
    memcpy(s_pool + s_used, name, n);
    s_e[s_n].name = s_used; s_e[s_n].size = size; s_e[s_n].kind = (u8)kind; s_e[s_n].drive = (u8)drive;
    s_used += n;
    s_n++;
}
static void take(const InvItem *it, void *ctx)
{
    (void)ctx;
    if (it->folder || is_book(it->name)) add(it->name, it->size, it->folder ? E_FOLDER : E_BOOK, s_where);
}
static const char *name_of(int i) { return s_pool + s_e[i].name; }

/* Folders first, then by name, in any case. */
static int before(int a, int b)
{
    const u8 *x = (const u8 *)name_of(a), *y = (const u8 *)name_of(b);
    if (s_e[a].kind != s_e[b].kind) return s_e[a].kind < s_e[b].kind;
    while (*x && up_c(*x) == up_c(*y)) x++, y++;
    return up_c(*x) < up_c(*y);
}

static void look(const char *pick)
{
    char m[INV_PATH + 80];
    int i, k, r = 0;
    s_n = 0; s_used = 0; s_more = 0; s_sel = s_top = 0; s_say[0] = 0;
    if (s_where < 0) {
        u32 f, t;
        InvItem it;
        add(word(s_hard), 0, E_DRIVE, s_hard);
        if (s_hard || A->disk_space(1, &f, &t)) add(word(!s_hard), 0, E_DRIVE, !s_hard);
        if (on(0) && A->inv_stat("CD:", &it)) add(word(2), 0, E_DRIVE, 2);
    } else {
        if (!on(s_where == 2 ? 0 : s_where)) {
            say(s_where == s_hard ? "There is no floppy in the drive, or it does not read." : A->inv_why(), DRIVES_FAIL);
            r = -1;
        } else if ((r = A->inv_list(s_dir, take, 0)) < 0) say(A->inv_why(), DRIVES_FAIL);
        for (i = 1; i < s_n; i++) {                       /* by insertion: a few hundred at most */
            for (k = i; k > 0 && before(k, k - 1); k--) {
                u32 t0 = s_e[k].name, t1 = s_e[k].size; u8 t2 = s_e[k].kind;
                s_e[k].name = s_e[k - 1].name; s_e[k].size = s_e[k - 1].size; s_e[k].kind = s_e[k - 1].kind;
                s_e[k - 1].name = t0; s_e[k - 1].size = t1; s_e[k - 1].kind = t2;
            }
        }
        if (!s_n && r >= 0) say("There are no books or folders here.", A_DIM);
    }
    if (pick) for (i = 0; i < s_n; i++) if (same_ci(name_of(i), pick)) s_sel = i;
    A->format(m, sizeof m, "[owl] pick: %s at /%s: %u things\n", s_where < 0 ? "drives" : word(s_where), s_dir, (u32)s_n);
    A->wire(m);
}

void pick_open(const char *now, int has_book)
{
    int i, cut = -1;
    s_hard = A->disk_hard() ? 1 : 0;
    s_was = s_cur = A->inv_drive(4);
    s_book = has_book;
    s_where = s_cur;
    s_dir[0] = 0;
    if (now && now[0]) {
        int cd = now[0] == 'C' && now[1] == 'D' && now[2] == ':';
        if (cd) s_where = 2;
        for (i = 0; now[i] && i < INV_PATH - 1; i++) { s_dir[i] = now[i]; if (now[i] == '/') cut = i; }
        s_dir[cut < 0 ? (cd ? 3 : 0) : cut] = 0;
        if (cd && cut == 3) s_dir[3] = 0;                 /* "CD:/X": the CD's top */
        look(now + cut + 1 + (cut < 0 && cd ? 3 : 0));
    } else look(0);
}

/* dir + "/" + name; 0 if it will not fit. */
static int join(char *out, const char *dir, const char *name)
{
    if (slen(dir) + 1 + slen(name) >= INV_PATH) return 0;
    if (*dir) A->format(out, INV_PATH, "%s/%s", dir, name);
    else scopy(out, name, INV_PATH);
    return 1;
}

static void go_up(void)
{
    char was[INV_PATH];
    int i, cut = -1, top = !s_dir[0] || (s_where == 2 && !s_dir[3]);
    if (s_where < 0) { say("These are the drives.", A_DIM); return; }
    if (top) { scopy(was, word(s_where), INV_PATH); s_where = -1; s_dir[0] = 0; look(was); return; }
    for (i = 0; s_dir[i]; i++) if (s_dir[i] == '/') cut = i;
    scopy(was, s_dir + cut + 1, INV_PATH);
    s_dir[cut < 0 ? 0 : cut] = 0;
    look(was);
}

int pick_key(int key)
{
    int i = s_sel;
    switch (key) {
    case K_ESC:
        if (!on(s_was) && s_book) A->wire("[owl] pick: the book's drive does not read\n");
        return -1;
    case K_UP: s_sel--; break;
    case K_DOWN: s_sel++; break;
    case K_PGUP: s_sel -= s_rows; break;
    case K_PGDN: s_sel += s_rows; break;
    case K_HOME: s_sel = 0; break;
    case K_END: s_sel = s_n - 1; break;
    case K_BKSP: case K_LEFT: go_up(); return 0;
    case K_ENTER: case K_RIGHT:
        if (!s_n) return 0;
        if (s_e[i].kind == E_DRIVE) {
            s_where = s_e[i].drive;
            scopy(s_dir, s_where == 2 ? "CD:" : "", INV_PATH);
            look(0);
            return 0;
        }
        if (!join(s_path, s_dir, name_of(i))) { say("That is too many folders deep.", A_ACCENT); return 0; }
        if (s_e[i].kind == E_FOLDER) { scopy(s_dir, s_path, INV_PATH); look(0); return 0; }
        if (key != K_ENTER) return 0;
        on(s_where == 2 ? 0 : s_where);
        return 1;
    default: return 0;
    }
    if (s_sel >= s_n) s_sel = s_n - 1;
    if (s_sel < 0) s_sel = 0;
    return 0;
}

/* At most max letters of t at x, y; where it ended. */
static int put_cut(int x, int y, const char *t, int max, u8 fg, u8 bg)
{
    int c;
    while (max-- > 0 && (c = a_ch_next(&t)) != 0) A->win_put(x++, y, c, fg, bg, 0);
    return x;
}

void pick_draw(int W, int H)
{
    char m[INV_PATH + 64];
    int r, y, x, folders = 0, books = 0;
    const char *d = s_dir;
    s_rows = H - 7 > 1 ? H - 7 : 1;
    if (s_sel < s_top) s_top = s_sel;
    if (s_sel >= s_top + s_rows) s_top = s_sel - s_rows + 1;
    put_cut(2, 1, s_book ? "Open another book." : "Owl is the EBOOK reader. Handles EPUB and PDFs.", W - 4, A_BRIGHT, A_PAPER);
    if (s_where < 0) scopy(m, "The drives", (int)sizeof m);
    else if (s_where == 2) A->format(m, sizeof m, "CD: %s", d[3] ? d + 4 : "the top");
    else A->format(m, sizeof m, "%s: INVENTORY%s%s", word(s_where), *d ? "/" : "", d);
    put_cut(2, 2, m, W - 4, A_DIM, A_PAPER);
    for (r = 0; r < s_rows && s_top + r < s_n; r++) {
        int i = s_top + r, sel = i == s_sel;
        u8 bg = sel ? A_HILITE : A_PAPER;
        y = 4 + r;
        if (sel) A->win_band(y, 1, W - 2, A_HILITE);
        m[0] = 0;
        if (s_e[i].kind == E_BOOK) A->format(m, sizeof m, "%u KB", (s_e[i].size + 1023) >> 10);
        x = put_cut(2, y, name_of(i), W - 8 - slen(m), s_e[i].kind == E_BOOK ? A_TEXT : A_BRIGHT, bg);
        if (s_e[i].kind == E_FOLDER) A->win_put(x, y, '/', A_DIM, bg, 0);
        if (m[0]) A->win_text(W - 2 - slen(m), y, m, A_DIM, bg);
    }
    for (r = 0; r < s_n; r++) { folders += s_e[r].kind == E_FOLDER; books += s_e[r].kind == E_BOOK; }
    if (s_say[0]) put_cut(2, H - 3, s_say, W - 4, s_say_c, A_PAPER);
    else if (s_more) {
        A->format(m, sizeof m, "Only the first %u things here are shown.", (u32)s_n);
        put_cut(2, H - 3, m, W - 4, A_ACCENT, A_PAPER);
    } else if (s_where >= 0) {
        A->format(m, sizeof m, "%u book%s, %u folder%s", (u32)books, books == 1 ? "" : "s", (u32)folders, folders == 1 ? "" : "s");
        put_cut(2, H - 3, m, W - 4, A_DIM, A_PAPER);
    }
    A->win_text(2, H - 2, s_book ? "\1Enter\1 open   \1Backspace\1 up   \1Esc\1 back to the book"
                                 : "\1Enter\1 open   \1Backspace\1 up   \1Esc\1 leave", A_DIM, A_PAPER);
}
