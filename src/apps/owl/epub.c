/* ===========================================================================
 * epub.c -- an EPUB's chapters, in order, and each one as text.
 *
 * From the EPUB 3 and OCF specifications: META-INF/container.xml names
 * the package file (the OPF); its manifest names every piece of the book
 * and its spine says which of them are read, in which order.  A book
 * missing either is still read: without a container, the first .opf
 * there is; without a spine, every page in the order it was packed.
 *
 * A chapter is XHTML, read by lib/html (browzer's reader) into text with
 * a few marks of its own (owl.h), set the way a printed book is: headings
 * big or bright, paragraphs indented one after another (or with room
 * between them, when the book's CSS says so), lists with their bullets
 * hanging, quotations set in, tables as text, pictures where they stand
 * (look.c draws them).  The book's style sheets are read as far as a page
 * of letters can follow them (look.c): sizes, bold and italic, centring,
 * indents, room above and below, capitals, what is hidden, new pages.
 * Scripts are not read.  The cover, when the book names one that its
 * first page does not show, is a page of its own before the rest.
 * ===========================================================================
 */
#include "owl.h"
#include "html.h"
#pragma GCC optimize("Os")       /* small over fast: a chapter is made a piece at a time, between keys */

Chapter g_chap[CHAP_MAX];
int g_nchap;
char g_title[96];
u8  g_text[TEXT_MAX];
u32 g_text_cap = TEXT_MAX;
u32 g_text_len;
const char *epub_why = "";

/* ---- small things ---------------------------------------------------------- */
int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
void scopy(char *d, const char *s, int cap)
{
    int i;
    for (i = 0; s[i] && i < cap - 1; i++) d[i] = s[i];
    d[i] = 0;
}
static int lc(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
int same_ci(const char *a, const char *b)
{
    while (*a && lc((u8)*a) == lc((u8)*b)) a++, b++;
    return !*a && !*b;
}
static int ends_ci(const char *s, int n, const char *end)
{
    int k = slen(end);
    if (n < k) return 0;
    while (k--) if (lc((u8)s[--n]) != lc((u8)end[k])) return 0;
    return 1;
}
/* A tag's name without its namespace: "opf:item" is "item". */
static const char *local(const Html *h)
{
    const char *t = h->tag, *p;
    for (p = t; *p; p++) if (*p == ':') t = p + 1;
    return t;
}

/* ---- reading the package ------------------------------------------------------
 * Attribute values are caught in these while a tag is read. */
#define VAL 256
static char a_path[VAL], a_type[VAL], a_id[VAL], a_href[VAL], a_idref[VAL], a_props[VAL], a_name[VAL], a_content[VAL];
static void catch_begin(Html *h)
{
    (void)h;
    a_path[0] = a_type[0] = a_id[0] = a_href[0] = a_idref[0] = a_props[0] = a_name[0] = a_content[0] = 0;
}
static void catch_attr(Html *h, int valued)
{
    static const struct { const char *n; char *buf; } want[] = {
        { "full-path", a_path }, { "media-type", a_type }, { "id", a_id }, { "href", a_href },
        { "idref", a_idref }, { "properties", a_props }, { "name", a_name }, { "content", a_content },
    };
    u32 i;
    h->aval = 0;
    if (!valued || h->aname_len >= (int)sizeof h->aname) return;
    for (i = 0; i < sizeof want / sizeof want[0]; i++)
        if (same_ci(h->aname, want[i].n)) { h->aval = want[i].buf; h->aval_max = VAL; h->aval_len = 0; want[i].buf[0] = 0; return; }
}

/* The manifest: each piece's id and where it is, in one pool of names. */
#define ITEMS 4096
#define POOL  (192 * 1024)
static struct { u32 id, path; u8 text, image; } s_item[ITEMS];
static int s_nitems;
static char s_pool[POOL];
static u32 s_pool_used;
static int s_spine[CHAP_MAX], s_nspine;
static char s_dir[VAL];                  /* the package's folder, with its / */
static char s_opf[VAL];
static char s_cover[VAL], s_cover_id[VAL];   /* the cover picture: its path, or its id (EPUB 2) */
static int s_in_title;

static u32 keep(const char *s)
{
    u32 at = s_pool_used, n = (u32)slen(s) + 1;
    if (n > POOL - s_pool_used) return 0;    /* 0: the empty name at the pool's start */
    memcpy(s_pool + at, s, n);
    s_pool_used += n;
    return at;
}

static int has_word(const char *s, const char *w)    /* w among s's words, in any case */
{
    int n = slen(w);
    while (*s) {
        int k = 0;
        while (s[k] && s[k] != ' ') k++;
        if (k == n) { int i; for (i = 0; i < n && lc((u8)s[i]) == lc((u8)w[i]); i++) { } if (i == n) return 1; }
        s += k;
        while (*s == ' ') s++;
    }
    return 0;
}

static int hexv(int c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }

/* href, from the folder dir, as a name in the zip: %20 and &amp; undone,
 * a #place dropped, . and .. walked.  out holds VAL. */
static void resolve(const char *dir, const char *href, char *out)
{
    char t[VAL * 2];
    int n = 0, i, o = 0;
    if (href[0] != '/') for (i = 0; dir[i] && n < VAL - 1; i++) t[n++] = dir[i];
    for (i = href[0] == '/' ? 1 : 0; href[i] && href[i] != '#' && n < (int)sizeof t - 1; i++) {
        if (href[i] == '%' && hexv((u8)href[i + 1]) >= 0 && hexv((u8)href[i + 2]) >= 0) {
            t[n++] = (char)(hexv((u8)href[i + 1]) * 16 + hexv((u8)href[i + 2])); i += 2;
        } else if (href[i] == '&' && href[i + 1] == 'a' && href[i + 2] == 'm' && href[i + 3] == 'p' && href[i + 4] == ';') {
            t[n++] = '&'; i += 4;
        } else t[n++] = href[i];
    }
    t[n] = 0;
    /* each part of the path: "." left out, ".." takes the last one back */
    for (i = 0; i < n; ) {
        int e = i;
        while (e < n && t[e] != '/') e++;
        if (e - i == 1 && t[i] == '.') { }
        else if (e - i == 2 && t[i] == '.' && t[i + 1] == '.') {
            if (o) { o--; while (o && out[o - 1] != '/') o--; }
        } else if (e > i) {
            if (o + (e - i) + 1 >= VAL) break;
            memcpy(out + o, t + i, (unsigned)(e - i)); o += e - i;
            if (e < n) out[o++] = '/';
        }
        i = e + 1;
    }
    out[o] = 0;
}

static void container_end(Html *h)
{
    if (!h->close && same_ci(local(h), "rootfile") && a_path[0] && !s_opf[0] &&
        (!a_type[0] || same_ci(a_type, "application/oebps-package+xml")))
        scopy(s_opf, a_path, VAL);
}
/* The table of contents: the EPUB 3 nav page (properties "nav"), else
 * the EPUB 2 toc.ncx; toc.c reads it. */
static char s_toc[VAL];
const char *epub_toc_file(void) { return s_toc; }
void epub_resolve(const char *dir, const char *href, char *out) { resolve(dir, href, out); }

static void opf_end(Html *h)
{
    const char *t = local(h);
    if (same_ci(t, "title")) { s_in_title = !h->close && !g_title[0]; return; }
    if (h->close) return;
    if (same_ci(t, "item") && a_id[0] && a_href[0] && s_nitems < ITEMS) {
        char p[VAL];
        resolve(s_dir, a_href, p);
        s_item[s_nitems].id = keep(a_id);
        s_item[s_nitems].path = keep(p);
        s_item[s_nitems].text = same_ci(a_type, "application/xhtml+xml") || same_ci(a_type, "text/html") ||
                                same_ci(a_type, "application/x-dtbook+xml");
        s_item[s_nitems].image = a_type[0] == 'i' && a_type[1] == 'm';
        if (s_item[s_nitems].image && has_word(a_props, "cover-image")) scopy(s_cover, p, VAL);
        s_nitems++;
        if (has_word(a_props, "nav") || (!s_toc[0] && same_ci(a_type, "application/x-dtbncx+xml"))) scopy(s_toc, p, VAL);
    } else if (same_ci(t, "meta") && same_ci(a_name, "cover") && a_content[0]) {
        scopy(s_cover_id, a_content, VAL);
    } else if (same_ci(t, "itemref") && a_idref[0] && s_nspine < CHAP_MAX) {
        s_spine[s_nspine++] = (int)keep(a_idref);
    }
}
static void title_text(Html *h, u32 c)
{
    int n;
    (void)h;
    if (!s_in_title) return;
    n = slen(g_title);
    if (c == ' ' || c == '\n' || c == '\t' || c == '\r' || c == 0xA0) {
        if (n && g_title[n - 1] != ' ' && n < (int)sizeof g_title - 2) { g_title[n] = ' '; g_title[n + 1] = 0; }
    } else if (n < (int)sizeof g_title - 5) {
        n += a_ch_put(g_title + n, html_glyph(c));
        g_title[n] = 0;
    }
}
static void no_text(Html *h, u32 c) { (void)h; (void)c; }

static void read_xml(const u8 *x, u32 n, void (*end)(Html *), void (*text)(Html *, u32))
{
    static Html h;
    u32 i;
    memset(&h, 0, sizeof h);
    h.tag_begin = catch_begin; h.attr = catch_attr; h.tag_end = end; h.text = text;
    html_reset(&h);
    for (i = 0; i < n; i++) html_byte(&h, x[i]);
}

/* A chapter's name, for one that is missing: the last part of its path. */
static void chap_name(Chapter *c, const char *path)
{
    const char *p, *last = path;
    for (p = path; *p; p++) if (*p == '/') last = p + 1;
    scopy(c->name, last, (int)sizeof c->name);
}

static void add_chapter(int zip, const char *path, int image)
{
    Chapter *c = &g_chap[g_nchap++];
    ZipEnt z;
    c->zip = zip;
    c->image = (u8)image;
    c->weight = zip >= 0 && zip_entry(zip, &z) ? (z.usize >> 10) + 1 : 1;
    if (c->weight > 16384) c->weight = 16384;     /* how far along is counted in KB, and must not overflow */
    chap_name(c, path);
}

static int lc_cmp_pool(u32 at, const char *s) { return !same_ci(s_pool + at, s); }

/* The cover as the first page, unless the book's first page shows it
 * already (its file's name is in that page). */
static void cover_first(void)
{
    const char *base = s_cover, *p;
    int z, got, n, i, k;
    if (!s_cover[0] || g_nchap >= CHAP_MAX || (z = zip_find(s_cover)) < 0) return;
    for (p = s_cover; *p; p++) if (*p == '/') base = p + 1;
    n = slen(base);
    if (g_chap[0].zip == z) return;
    if (g_chap[0].zip >= 0 && !g_chap[0].image && (got = zip_read(g_chap[0].zip, g_raw, RAW_MAX)) > 0)
        for (i = 0; i + n <= got; i++) {
            for (k = 0; k < n && lc(g_raw[i + k]) == lc((u8)base[k]); k++) { }
            if (k == n) return;
        }
    memmove(g_chap + 1, g_chap, (u32)g_nchap * sizeof *g_chap);
    g_nchap++;
    g_chap[0].zip = z; g_chap[0].image = 1; g_chap[0].weight = 1;
    chap_name(&g_chap[0], s_cover);
}

int epub_open(const u8 *f, u32 len, const char *path)
{
    int n, i, k, got;
    g_nchap = 0; g_title[0] = 0; s_opf[0] = 0; s_dir[0] = 0; s_cover[0] = s_cover_id[0] = 0; s_toc[0] = 0;
    g_text_cap = TEXT_MAX - LOOK_PIX;                   /* the rest: a page's picture (look.c) */
    s_nitems = 0; s_nspine = 0; s_pool_used = 1; s_pool[0] = 0; s_in_title = 0;
    if ((n = f ? zip_open(f, len) : zip_open_file(path, len)) < 0) { epub_why = zip_why; return -1; }
    if (!n) { epub_why = "The book is empty."; return -1; }

    if ((i = zip_find("META-INF/container.xml")) >= 0 && (got = zip_read(i, g_raw, RAW_MAX)) > 0)
        read_xml(g_raw, (u32)got, container_end, no_text);
    if (!s_opf[0])                                       /* no container: the first package there is */
        for (i = 0; i < n; i++) {
            ZipEnt z;
            if (zip_entry(i, &z) && z.nlen < VAL && ends_ci((const char *)z.name, (int)z.nlen, ".opf")) {
                memcpy(s_opf, z.name, z.nlen); s_opf[z.nlen] = 0;
                break;
            }
        }
    if (s_opf[0] && (i = zip_find(s_opf)) >= 0 && (got = zip_read(i, g_raw, RAW_MAX)) > 0) {
        int cut = -1;
        for (k = 0; s_opf[k]; k++) if (s_opf[k] == '/') cut = k;
        for (k = 0; k <= cut; k++) s_dir[k] = s_opf[k];
        s_dir[cut + 1] = 0;
        read_xml(g_raw, (u32)got, opf_end, title_text);
    }
    for (i = 0; i < s_nspine && g_nchap < CHAP_MAX; i++) {
        const char *want = s_pool + s_spine[i];
        for (k = 0; k < s_nitems; k++) if (*want && same_ci(s_pool + s_item[k].id, want)) break;
        if (k == s_nitems) { add_chapter(-1, want, 0); continue; }      /* named, but not in the manifest */
        add_chapter(zip_find(s_pool + s_item[k].path), s_pool + s_item[k].path, s_item[k].image || !s_item[k].text);
    }
    if (!g_nchap)                                        /* no spine: the pages as they were packed */
        for (i = 0; i < n && g_nchap < CHAP_MAX; i++) {
            ZipEnt z;
            char nm[VAL];
            if (!zip_entry(i, &z) || z.nlen >= VAL) continue;
            memcpy(nm, z.name, z.nlen); nm[z.nlen] = 0;
            if (ends_ci(nm, (int)z.nlen, ".xhtml") || ends_ci(nm, (int)z.nlen, ".html") || ends_ci(nm, (int)z.nlen, ".htm"))
                add_chapter(i, nm, 0);
        }
    if (!g_nchap) { epub_why = "It has no chapters that owl can find: it may not be a book."; return -1; }
    if (!s_cover[0] && s_cover_id[0])                    /* EPUB 2: <meta name="cover"> names the picture's id */
        for (k = 0; k < s_nitems; k++)
            if (s_item[k].image && !lc_cmp_pool(s_item[k].id, s_cover_id)) { scopy(s_cover, s_pool + s_item[k].path, VAL); break; }
    cover_first();
    return g_nchap;
}

/* ---- a chapter into text ---------------------------------------------------
 * The elements open around the text, each with its style worked out when
 * it opens: the tag's own (an h1 is big and bold), then the book's rules
 * for the tag, for its classes, and its own style="".  What a parent has
 * that children keep (bold, centring, indent, size) they start from. */
typedef struct {
    u32 tag;                             /* its name's sum, to find its end */
    u16 b;                               /* B_ bits in force               */
    u16 size;                            /* letters' size, per cent of the page's */
    u8  kind;                            /* E_ below                        */
    u8  indent;                          /* letters in from the left        */
    u8  align;                           /* I_CENTRE, I_RIGHT or 0          */
    u8  set;                             /* 1: the book said its text-indent; 2: its alignment */
    short num;                             /* a list: the next number, -1 bullets */
} El;
enum { E_INLINE, E_BLOCK, E_PARA, E_HEAD, E_LIST, E_ITEM, E_PRE, E_ROW, E_CELL, E_QUOTE };
#define DEPTH 48
static El  s_el[DEPTH + 1];              /* [0]: the page's own              */
static int s_depth, s_over;              /* s_over: opened past DEPTH, not kept */

static u32 T;                            /* g_text_len while it is made    */
static int s_full;
static int s_nl;                         /* line ends wanted before the next letter: 1, or 2 for a blank line */
static int s_trail;                      /* line ends just made            */
static int s_space;                      /* a space wanted before the next letter */
static u8  s_style_now = 0xFF, s_indent_now = 0;
static int s_page;                       /* a new page before the next letter */
static int s_first;                      /* the next line's first-line move */
static int s_fresh;                      /* a block began: its first letter decides its indent */
static int s_after_para;                 /* the last block with letters was a paragraph */
static int s_letters;                    /* letters in this block so far   */
static int s_any;                        /* letters in the chapter's body so far */
static int s_head_of, s_svg, s_cell;
static u8  s_extra;                      /* styles from text_para          */
static u8  s_align_now;                  /* an <hr>'s centring             */
static char a_alt[VAL], a_src[VAL], a_class[VAL], a_style[VAL], a_rel[VAL];
static char s_cdir[VAL];                 /* the chapter's folder, for its links */

static int s_ending;                     /* the chapter's last words: room kept for them */
#pragma GCC push_options
#pragma GCC optimize("O2")                /* every letter of a chapter goes through here */
static void put(u8 b) { if (T < g_text_cap - 8) g_text[T++] = b; }
/* A letter or a mark is put whole or not at all: never half of one. */
static int no_room(void)
{
    if (T + 256 > g_text_cap) s_full = 1;
    return s_full && !s_ending;
}

int text_mark(u8 b)
{
    return b == T_STYLE || b == T_INDENT || b == T_FIRST ? 2 : b == T_PIC ? 3 : b == T_PAGE ? 1 : 0;
}

static El *top(void) { return &s_el[s_depth]; }
static const El *block(void)             /* the block the text is in */
{
    int d = s_depth;
    while (d > 0 && s_el[d].kind == E_INLINE) d--;
    return &s_el[d];
}

/* What the letters at the top of the stack are: worked out once after
 * each tag (s_now.ok 0), not for every letter. */
static struct { u8 ok, style, skip, pre, caps; } s_now;
static void now(void)
{
    const El *e = top(), *k = block();
    u8 s = s_extra;
    if (e->b & B_BOLD) s |= S_BOLD;
    if (e->b & B_ITAL) s |= S_ITALIC;
    if (e->b & B_UNDER) s |= S_UNDER;
    if (k->kind == E_HEAD || e->size >= 115 * s_el[0].size / 100) s |= S_HEAD;
    if (k->size >= 140 * s_el[0].size / 100) s |= S_BIG;
    s_now.style = s;
    s_now.skip = s_head_of || (e->b & B_HIDE) || s_svg;
    s_now.pre = e->kind == E_PRE || k->kind == E_PRE;
    s_now.caps = (e->b & B_CAPS) != 0;
    s_now.ok = 1;
}
static u8 style_now(void) { if (!s_now.ok) now(); return s_now.style; }
static u8 indent_now(void)
{
    const El *e = block();
    return (u8)((e->indent > 24 ? 24 : e->indent) | (s_align_now ? s_align_now : e->align));
}

static void brk(int n) { if (T && n > s_nl) s_nl = n; s_fresh = 1; }
/* One line end more than there are (<br>, or a line of <pre>): two in a
 * row make a blank line, and no more than that. */
static void line_end(void)
{
    int have = s_nl > s_trail ? s_nl : s_trail;
    if (T) s_nl = have >= 2 ? 2 : have + 1;
}

/* A block's first letter: is it a paragraph, and is it indented?  The
 * book's text-indent where it says one; else as books are set, a
 * paragraph straight after another is, the first after anything else
 * is not. */
static void para_start(void)
{
    const El *e = block();
    s_fresh = 0; s_letters = 0;
    if ((e->kind == E_PARA || e->kind == E_BLOCK) && !e->align) {
        int ind = e->set & 1 ? (e->b & B_INDENT) != 0 : s_after_para && s_nl < 2;
        if (ind) s_first = 3;
        s_after_para = 1;
    } else s_after_para = 0;
}

/* What a line owes before its first letter or picture: line ends, a new
 * page, its indent, its first line's move. */
static void line_owed(void)
{
    if (s_nl) {
        while (s_trail < s_nl) { put(T_NL); s_trail++; }
        s_nl = 0; s_space = 0;
    }
    if (s_trail || !T) {
        if (s_page && T) put(T_PAGE);
        s_page = 0;
        if (s_indent_now != indent_now()) { s_indent_now = indent_now(); put(T_INDENT); put(s_indent_now); }
        if (s_first) { put(T_FIRST); put((u8)s_first); s_first = 0; }
    }
}

/* A character of the chapter's, as the font shows it, with whatever line
 * ends, indent, style and space are owed before it. */
static void letter(int g, u8 style)
{
    if (no_room()) return;
    if (s_fresh) para_start();
    line_owed();
    if (s_space && !s_trail) put(' ');         /* the space in the style before it */
    if (style != s_style_now) { s_style_now = style; put(T_STYLE); put(style); }
    s_space = 0; s_trail = 0; s_letters++;
    if (g >= A_CH_WIDE) { char w[4]; int k; a_ch_put(w, g); for (k = 0; k < 4; k++) put((u8)w[k]); }
    else put((u8)g);
}
static void words(const char *t, u8 style) { for (; *t; t++) if (*t == ' ') s_space = 1; else letter((u8)*t, style); }

static int hidden(void) { return s_head_of || (top()->b & B_HIDE); }

static void chapter_text(Html *h, u32 c)
{
    (void)h;
    if (!s_now.ok) now();
    if (s_now.skip) return;
    if (c == 0xAD || c == 0x200B || c == 0x200C || c == 0x200D || c == 0xFEFF || c == 0x2060 ||
        c == 0x200E || c == 0x200F) return;     /* invisible */
    if (s_now.pre) {
        if (c == '\n') { line_end(); return; }
        if (c == '\r') return;
        if (c == ' ' || c == '\t' || c == 0xA0) { letter(T_SPACE, style_now()); return; }
    }
    if (c == ' ' || c == '\n' || c == '\t' || c == '\r' || c == 0xA0 || c == 0x3000 || (c >= 0x2000 && c <= 0x200A)) {
        if (!s_trail && T) s_space = 1;
        return;
    }
    if (c < 32) return;
    if (s_now.caps && ((c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7))) c -= 32;
    s_any = 1;
    if (c == 0x2026) { letter('.', style_now()); letter('.', style_now()); }   /* an ellipsis: three dots */
    letter(html_glyph(c), style_now());
}

#pragma GCC pop_options

static void chapter_attr(Html *h, int valued)
{
    static const struct { const char *n; char *buf; } want[] = {
        { "alt", a_alt }, { "src", a_src }, { "href", a_src }, { "xlink:href", a_src },
        { "class", a_class }, { "style", a_style }, { "rel", a_rel },
    };
    u32 i;
    h->aval = 0;
    if (!valued || h->aname_len >= (int)sizeof h->aname) return;
    for (i = 0; i < sizeof want / sizeof want[0]; i++)
        if (same_ci(h->aname, want[i].n)) { h->aval = want[i].buf; h->aval_max = VAL; h->aval_len = 0; want[i].buf[0] = 0; return; }
}
static void chapter_begin(Html *h) { (void)h; a_alt[0] = a_src[0] = a_class[0] = a_style[0] = a_rel[0] = 0; }

/* A picture: drawn where it stands when look.c can, else its name. */
static void picture(void)
{
    char m[VAL + 16];
    const char *p, *name = a_src;
    int i, z, pic = -1;
    if (hidden()) return;
    if (a_src[0]) {
        resolve(s_cdir, a_src, m);
        if ((z = zip_find(m)) >= 0) pic = pic_add(z);
    }
    if (pic >= 0 && !no_room()) {
        brk(2);
        s_fresh = 0; s_after_para = 0;
        line_owed();
        put(T_PIC); put((u8)(0x80 | (pic & 0x7F))); put((u8)(0x80 | (pic >> 7)));
        s_trail = 0; s_space = 0;
        brk(2);
        return;
    }
    for (p = a_src; *p; p++) if (*p == '/') name = p + 1;
    for (i = 0; a_alt[i] == ' '; i++) { }
    if (a_alt[i]) name = a_alt + i;
    brk(1);
    A->format(m, sizeof m, "[picture: %s]", *name ? name : "no name");
    for (i = 0; m[i]; i++) if ((u8)m[i] < 32) m[i] = ' ';
    {   /* the name as written: UTF-8 undone, as the font shows it */
        const u8 *q = (const u8 *)m;
        while (*q) {
            u32 c = *q++;
            if (c >= 0xC2 && c <= 0xF4) {            /* else a Latin-1 letter */
                int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
                u32 v = c & (0x3Fu >> more);
                const u8 *r = q;
                while (more && (*r & 0xC0) == 0x80) { v = v << 6 | (*r++ & 0x3F); more--; }
                if (!more) { c = v; q = r; }
            }
            if (c == ' ') s_space = 1; else letter(html_glyph(c), S_DIM);
        }
    }
    brk(1);
}

/* ---- elements opening and closing ------------------------------------------ */
static int memcmp_n(const char *a, const char *b, int n) { while (n--) if (*a++ != *b++) return 1; return 0; }

/* What a tag is before any style sheet, as browsers draw them: a capital
 * before each name says which of these it is. */
static const struct { u8 kind; u8 b; u8 size; } s_kinds[] = {
    { E_PARA, 0, 0 }, { E_HEAD, B_BOLD | B_MTOP | B_MBOT, 200 }, { E_HEAD, B_BOLD | B_MTOP | B_MBOT, 150 },
    { E_HEAD, B_BOLD | B_MTOP | B_MBOT, 117 }, { E_HEAD, B_BOLD | B_MTOP | B_MBOT, 0 }, { E_QUOTE, B_MTOP | B_MBOT, 0 },
    { E_LIST, B_MTOP | B_MBOT, 0 }, { E_ITEM, 0, 0 }, { E_PRE, B_MTOP | B_MBOT, 0 }, { E_BLOCK, B_MTOP | B_MBOT, 0 },
    { E_ROW, 0, 0 }, { E_CELL, 0, 0 }, { E_CELL, B_BOLD, 0 }, { E_BLOCK, B_BOLD, 0 }, { E_QUOTE, 0, 0 },
    { E_BLOCK, 0, 0 }, { E_BLOCK, B_ITAL, 0 }, { E_INLINE, B_BOLD, 0 }, { E_INLINE, B_ITAL, 0 }, { E_INLINE, B_UNDER, 0 },
};
static const char s_tags[] = "Ap" "Bh1" "Ch2" "Dh3" "Eh4" "Eh5" "Eh6" "Fblockquote" "Gul" "Gol" "Hli" "Ipre" "Jtable" "Jdl"
    "Jfigure" "Jaside" "Ktr" "Ltd" "Mth" "Ndt" "Odd" "Pfigcaption" "Pcaption" "Pcenter" "Pdiv" "Psection" "Particle"
    "Pnav" "Pheader" "Pfooter" "Pmain" "Pbody" "Qaddress" "Rb" "Rstrong" "Si" "Sem" "Scite" "Svar" "Sdfn" "Tu" "Tins";
static int tag_kind(const char *t)       /* its row in s_kinds, or -1 */
{
    const char *q = s_tags;
    while (*q) {
        int k = *q++ - 'A', i = 0;
        while (q[i] >= 'a' || (q[i] >= '0' && q[i] <= '9')) i++;
        if (!t[i] && !memcmp_n(q, t, i)) return k;
        q += i;
    }
    return -1;
}
/* A rule's say over an element. */
static void apply(El *e, const Rule *r, u16 parent_size)
{
    e->b = (u16)((e->b & ~r->set) | (r->val & r->set));
    if (r->set & B_INDENT) e->set |= 1;
    if (r->align >= 0) { e->align = (u8)(r->align == 1 ? I_CENTRE : r->align == 2 ? I_RIGHT : 0); e->set |= 2; }
    if (r->size) e->size = (u16)(r->size & SZ_ABS ? (r->size & 0x7FFF) : (u32)parent_size * r->size / 100);
}

/* <tag> seen: its style worked out and kept on the stack. */
static El *open_el(const char *t, u32 tag)
{
    El *p = top(), *e;
    const Rule *r;
    int k;
    if (s_depth >= DEPTH) { s_over++; return 0; }
    e = &s_el[++s_depth];
    e->tag = tag; e->kind = E_INLINE; e->set = 0; e->num = -1;
    e->b = (u16)(p->b & (B_BOLD | B_ITAL | B_UNDER | B_CAPS | B_HIDE | B_INDENT | B_NOMARK));   /* what children keep */
    e->size = p->size; e->indent = p->indent; e->align = p->align;
    if (p->set & 1) e->set = 1;
    if ((k = tag_kind(t)) >= 0) {
        e->kind = s_kinds[k].kind; e->b |= s_kinds[k].b;
        if (s_kinds[k].size) e->size = (u16)((u32)p->size * s_kinds[k].size / 100);
    }
    if (same_ci(t, "center")) e->align = I_CENTRE;
    if (same_ci(t, "body") || same_ci(t, "html")) e->align = 0;
    for (r = 0; (r = css_next(r, tag, 0)) != 0; ) apply(e, r, p->size);
    for (k = 0; a_class[k]; ) {                  /* each of its classes, as the book's rules have them */
        int n = 0;
        while (a_class[k] == ' ' || a_class[k] == '\t' || a_class[k] == '\n') k++;
        while (a_class[k + n] && a_class[k + n] != ' ' && a_class[k + n] != '\t' && a_class[k + n] != '\n') n++;
        if (n) {
            u32 c = css_sum(a_class + k, n, 0);
            for (r = 0; (r = css_next(r, 0, c)) != 0; ) apply(e, r, p->size);
            for (r = 0; (r = css_next(r, tag, c)) != 0; ) apply(e, r, p->size);
        }
        k += n;
    }
    if (a_style[0]) {
        Rule r1;
        css_decls(a_style, (u32)slen(a_style), &r1);
        apply(e, &r1, p->size);
    }
    if (e->kind == E_INLINE && (e->b & (B_MTOP | B_MBOT))) e->b &= (u16)~(B_MTOP | B_MBOT);
    if (same_ci(t, "body") || same_ci(t, "html")) { s_el[0].size = e->size; e->b &= (u16)~B_LEFT; }
    if (e->kind == E_QUOTE) e->indent = (u8)(e->indent + 4);
    else if (e->b & B_LEFT && e->kind != E_INLINE) e->indent = (u8)(e->indent + 3);
    if (e->kind == E_LIST) { e->indent = (u8)(e->indent + (t[0] == 'o' ? 4 : 3)); e->num = t[0] == 'o' ? 1 : -1; }
    if (e->indent > 40) e->indent = 40;
    if (e->kind == E_HEAD && !(e->set & 2) && !s_any) e->align = I_CENTRE;   /* a chapter's title, at its top */
    return e;
}

/* The element at the top of the stack ends. */
static void close_top(void)
{
    El *e = top();
    if (e->kind != E_INLINE && e->kind != E_CELL) {
        int empty = (e->kind == E_PARA || e->kind == E_BLOCK) && !s_fresh && !s_letters;
        brk(e->b & B_MBOT || empty ? 2 : 1);
        if (e->kind == E_HEAD || e->kind == E_LIST || e->kind == E_QUOTE || e->kind == E_PRE) s_after_para = 0;
    }
    s_depth--; s_now.ok = 0;
}

/* The chapter's XHTML, made into text a piece at a time (epub_text_more),
 * so its first page can be shown while the rest is still to come. */
static Html s_h;
static const u8 *s_x;
static u32 s_xn, s_xi;                   /* s_xi: past the byte lib/html has */

static int self_closed(void)                /* <tag/>: the byte before its '>' */
{
    u32 i = s_xi;
    while (i > 1 && (s_x[i - 2] == ' ' || s_x[i - 2] == '\n' || s_x[i - 2] == '\t' || s_x[i - 2] == '\r')) i--;
    return s_x && i > 1 && s_x[i - 2] == '/';
}

/* <style>: its rules read straight from the XHTML, up to its end tag,
 * which lib/html then reads as usual. */
static void inline_sheet(void)
{
    u32 i;
    if (!s_x) return;
    for (i = s_xi; i + 8 <= s_xn; i++)
        if (s_x[i] == '<' && s_x[i + 1] == '/' && lc(s_x[i + 2]) == 's' && lc(s_x[i + 3]) == 't' && lc(s_x[i + 4]) == 'y' &&
            lc(s_x[i + 5]) == 'l' && lc(s_x[i + 6]) == 'e') break;
    if (i + 8 > s_xn) i = s_xn;
    css_sheet(s_x + s_xi, i - s_xi);
    s_xi = i;
}

static void style_sheet(void)               /* <link rel="stylesheet" href="..."> */
{
    char p[VAL];
    int z, got;
    ZipEnt e;
    u8 *buf;
    if (!has_word(a_rel, "stylesheet") || !a_src[0]) return;
    resolve(s_cdir, a_src, p);
    if ((z = zip_find(p)) < 0 || !zip_entry(z, &e) || e.usize > (256u << 10) || !(buf = look_scratch(e.usize + 1))) return;
    if ((got = zip_read(z, buf, e.usize)) > 0) css_sheet(buf, (u32)got);
}

static void chapter_end(Html *h)
{
    const char *t = local(h);
    u32 tag = css_sum(t, slen(t), 1);
    int open = !h->close;
    s_now.ok = 0;                        /* the stack may change */
    El *e;
    if (same_ci(t, "script")) { if (open) html_skip(h); return; }
    if (same_ci(t, "style")) { if (open) inline_sheet(); return; }
    if (same_ci(t, "link")) { if (open) style_sheet(); return; }
    if (same_ci(t, "head")) { s_head_of = open; return; }
    if (same_ci(t, "title") && s_head_of) return;
    if (same_ci(t, "svg")) { s_svg = open; return; }
    if (t[0] == '!' || t[0] == '?') return;
    if (same_ci(t, "img") || same_ci(t, "image")) { if (open) picture(); return; }
    if (s_head_of) return;
    if (same_ci(t, "br")) { if (!hidden()) line_end(); return; }
    if (same_ci(t, "hr")) {
        if (!open || hidden()) return;
        brk(2);
        s_align_now = I_CENTRE; s_fresh = 0; s_after_para = 0;
        words("*   *   *", S_DIM);
        s_align_now = 0;
        brk(2);
        return;
    }
    if (!open) {
        int d;
        if (s_over) { s_over--; return; }
        for (d = s_depth; d > 0 && s_el[d].tag != tag; d--) { }
        if (d > 0) while (s_depth >= d) close_top();
        return;
    }
    if (!(e = open_el(t, tag))) return;
    if (e->kind != E_INLINE && e->kind != E_CELL) {
        brk(e->b & B_MTOP ? 2 : 1);
        if (e->b & B_PAGE && !(e->b & B_HIDE)) s_page = 1;
        if (e->kind == E_HEAD) s_after_para = 0;
    }
    if (e->kind == E_ITEM && !(e->b & B_HIDE)) {
        El *l = e - 1;
        char n[12];
        while (l > s_el && l->kind != E_LIST) l--;
        if (l->kind == E_LIST && !(l->b & B_NOMARK)) {
            int len = 1;
            if (l->num > 0) { A->format(n, sizeof n, "%u.", (u32)l->num++); len = slen(n); }
            else n[a_ch_put(n, html_glyph(0x2022))] = 0;
            s_fresh = 0; s_after_para = 0;
            s_first = -(len > 3 ? 4 : len + 1);      /* the bullet hangs out to the left */
            line_owed();
            for (len = 0; n[len]; ) { const char *q = n + len; int c = a_ch_next(&q); letter(c, S_DIM); len = (int)(q - n); }
            s_space = 1;
        }
    }
    if (e->kind == E_ROW) s_cell = 0;
    if (e->kind == E_CELL && s_cell++ && !hidden()) { s_space = 1; words("|", S_DIM); s_space = 1; }
    if (self_closed()) close_top();
}

/* ---- making it, a piece at a time ------------------------------------------- */
int g_text_done = 1;                     /* all of the chapter is in g_text */
int g_text_empty;

static void text_reset(void)
{
    T = 0; s_full = 0; s_nl = 0; s_trail = 0; s_space = 0; s_style_now = 0; s_indent_now = 0;
    s_page = 0; s_first = 0; s_fresh = 1; s_after_para = 0; s_letters = 0; s_any = 0;
    s_head_of = s_svg = s_cell = 0; s_extra = 0; s_align_now = 0;
    s_depth = 0; s_over = 0; s_now.ok = 0;
    memset(&s_el[0], 0, sizeof s_el[0]);
    s_el[0].size = 100; s_el[0].num = -1;
    s_x = 0; s_xn = s_xi = 0;
    g_text_len = 0; g_text_done = 0; g_text_empty = 0;
    look_reset();
}

void epub_text_begin(const u8 *x, u32 n)
{
    text_reset();
    memset(&s_h, 0, sizeof s_h);
    s_h.tag_begin = chapter_begin; s_h.attr = chapter_attr; s_h.tag_end = chapter_end; s_h.text = chapter_text;
    html_reset(&s_h);
    s_x = x; s_xn = n; s_xi = 0;
}

int epub_text_more(u32 budget)
{
    u32 end;
    if (g_text_done) return 1;
    end = s_xn - s_xi > budget ? s_xi + budget : s_xn;
    while (s_xi < end && !s_full) {
        if (s_x[s_xi] == '<' && s_xi + 3 < s_xn && s_x[s_xi + 1] == '!' && s_x[s_xi + 2] == '-' && s_x[s_xi + 3] == '-') {
            u32 i = s_xi + 4;                /* a comment, '>' and all, to its end */
            while (i + 2 < s_xn && !(s_x[i] == '-' && s_x[i + 1] == '-' && s_x[i + 2] == '>')) i++;
            s_xi = i + 3 > s_xn ? s_xn : i + 3;
            continue;
        }
        html_byte(&s_h, s_x[s_xi++]);
    }
    if (s_full) {
        brk(2);
        s_depth = 0; s_extra = 0; s_fresh = 0; s_page = 0; s_ending = 1; s_now.ok = 0;
        words("[The rest of this chapter is too long for owl.]", S_DIM);
        s_ending = 0; s_full = 0;
        s_xi = s_xn;
    }
    if (s_xi >= s_xn) {
        if (!T) { s_depth = 0; s_fresh = 0; s_now.ok = 0; words("(This page is empty.)", S_DIM); g_text_empty = 1; }
        g_text_done = 1;
    }
    g_text_len = T;
    return g_text_done;
}

u32 epub_text_part(void) { return g_text_done || !s_xn ? 1000 : s_xi * 1000 / s_xn; }   /* below 2.5 MB: fits */

void epub_text(const u8 *x, u32 n)
{
    epub_text_begin(x, n);
    epub_text_more(n);
}

/* A note of owl's own as the chapter: quiet, on a line of its own. */
static void note(const char *t)
{
    text_reset();
    s_fresh = 0;
    words(t, S_DIM);
    g_text_len = T;
    g_text_done = 1;
}

/* Text from elsewhere (a PDF page's paragraphs, in UTF-8), made the way a
 * chapter's is: text_begin, a text_para each, text_end. */
void text_begin(void) { text_reset(); }

void text_para(const char *s, u32 n, int heading)
{
    const u8 *p = (const u8 *)s, *e = p + n;
    brk(2);
    s_extra = heading ? S_HEAD | S_BOLD : 0;     /* a PDF's words: big letters are an EPUB's (look.c) */
    s_now.ok = 0;
    while (p < e && !s_full) {
        u32 c = *p++;
        int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (c >= 0x80 && !more) { chapter_text(0, 0xFFFD); continue; }   /* a stray continuation byte */
        if (more) c &= 0x3Fu >> more;
        while (more-- && p < e && (*p & 0xC0) == 0x80) c = (c << 6) | (*p++ & 0x3F);
        chapter_text(0, c);
    }
    s_extra = 0; s_now.ok = 0;
    brk(2);
}

void text_end(const char *empty)
{
    if (!T && empty) { s_fresh = 0; words(empty, S_DIM); }
    g_text_len = T;
    g_text_done = 1;
}

u32 g_raw_used;

int epub_chapter(int c)
{
    Chapter *ch;
    char m[160];
    int got, i, cut = -1;
    ZipEnt z;
    g_raw_used = 0;
    if (c < 0 || c >= g_nchap) { note("There is no such chapter."); return 0; }
    ch = &g_chap[c];
    if (ch->zip < 0) {
        A->format(m, sizeof m, "(This chapter, %s, is missing from the book.)", ch->name);
        note(m);
        epub_why = "A chapter is missing from the book.";
        return 0;
    }
    s_cdir[0] = 0;
    if (zip_entry(ch->zip, &z) && z.nlen < VAL) {       /* its folder, for the pictures and styles it names */
        for (i = 0; i < (int)z.nlen; i++) if (z.name[i] == '/') cut = i;
        memcpy(s_cdir, z.name, (u32)(cut + 1)); s_cdir[cut + 1] = 0;
    }
    if (ch->image) {                                     /* a page that is a picture: the cover, say */
        int pic;
        text_reset();
        if ((pic = pic_add(ch->zip)) >= 0) {
            s_fresh = 0;
            line_owed();
            put(T_PIC); put((u8)(0x80 | (pic & 0x7F))); put((u8)(0x80 | (pic >> 7)));
            g_text_len = T;
            g_text_done = 1;
            return 1;
        }
        A->format(m, sizeof m, "[picture: %s]", ch->name);
        note(m);
        return 1;
    }
    if (zip_entry(ch->zip, &z) && z.usize > RAW_MAX) {
        A->format(m, sizeof m, "(This chapter is %u KB unpacked. owl unpacks up to %u KB, so it skips this one.)",
                  z.usize >> 10, RAW_MAX >> 10);
        note(m);
        epub_why = "That chapter is too long for owl.";
        return 0;
    }
    if ((got = zip_read(ch->zip, g_raw, RAW_MAX)) < 0) {
        A->format(m, sizeof m, "(This chapter could not be read. %s)", zip_why);
        note(m);
        epub_why = zip_why;
        return 0;
    }
    epub_text_begin(g_raw, (u32)got);    /* made into text as it is wanted: epub_text_more */
    g_raw_used = (u32)got;
    return 1;
}
