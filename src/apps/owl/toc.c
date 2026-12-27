/* ===========================================================================
 * toc.c -- a book's table of contents, for the pane at owl's left.
 *
 * A PDF's is its outline (/Outlines, PDF 1.7 section 12.3.3): each entry's
 * title and the page its destination is on, whether written in the entry
 * (/Dest), in a GoTo action (/A), or by name (the catalog's /Dests, or
 * its /Names /Dests tree).  An EPUB's is its nav page (EPUB 3: the <a>s
 * in the <nav> of type toc) or its toc.ncx (EPUB 2: each navPoint's label
 * and content), each entry the chapter its link is in.  A link into the
 * middle of a chapter goes to that chapter's start.
 *
 * Titles are kept as FLOPOS strings, cut to TITLE letters.  Entries whose
 * place cannot be found are left out; a book with none has an empty table,
 * and owl lists the pages or chapters instead.
 * ===========================================================================
 */
#include "owl.h"
#include "html.h"
#include "pdf.h"
#pragma GCC optimize("Os")       /* small over fast: read once a book */

#define TOC_MAX  1024
#define TOC_POOL (16u << 10)
#define TITLE    64
static struct { u32 title; s32 at; u8 level; } s_e[TOC_MAX];
static int  s_n;
static char s_pool[TOC_POOL];
static u32  s_used;
static char s_t[TITLE * 4 + 8];          /* the title being gathered       */
static int  s_tn, s_tl, s_sp;            /* its bytes, letters, a space owed */

int toc_count(void) { return s_n; }
const char *toc_title(int i) { return s_pool + s_e[i].title; }
int toc_at(int i) { return (int)s_e[i].at; }
int toc_level(int i) { return s_e[i].level; }

static void t_begin(void) { s_tn = s_tl = s_sp = 0; }
static void t_char(u32 c)
{
    if (c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == 0xA0) { s_sp = s_tl > 0; return; }
    if (c < 32 || s_tl >= TITLE) return;
    if (s_sp) { s_t[s_tn++] = ' '; s_tl++; s_sp = 0; if (s_tl >= TITLE) return; }
    s_tn += a_ch_put(s_t + s_tn, html_glyph(c));
    s_tl++;
}
static void t_add(int at, int level)
{
    if (!s_tl || at < 0 || at >= g_nchap || s_n >= TOC_MAX || (u32)s_tn + 1 > TOC_POOL - s_used) return;
    memcpy(s_pool + s_used, s_t, (u32)s_tn);
    s_pool[s_used + (u32)s_tn] = 0;
    s_e[s_n].title = s_used; s_e[s_n].at = at; s_e[s_n].level = (u8)(level > 9 ? 9 : level);
    s_used += (u32)s_tn + 1;
    s_n++;
}

/* ---- a PDF's outline ------------------------------------------------------- */
static int bytes_cmp(const u8 *a, u32 an, const u8 *b, u32 bn)
{
    u32 i;
    for (i = 0; i < an && i < bn; i++) if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return an < bn ? -1 : an > bn;
}

/* A name in a name tree (7.9.6): its value, or 0.  Every node and name
 * looked at costs one of s_look, so a tree whose kids repeat each other
 * cannot keep owl busy for ever. */
static u32 s_look;
static PdfObj *tree_find(Pdf *p, PdfObj *node, const PdfObj *k, int depth)
{
    PdfObj *a, *r;
    u32 i;
    if (!node || node->type != PDF_DICT || depth > 16 || !s_look) return 0;
    s_look--;
    if ((a = pdf_get(p, node, "Names")) && a->type == PDF_ARRAY)
        for (i = 0; i + 1 < a->n && s_look; i += 2, s_look--) {
            PdfObj *key = pdf_at(p, a, i);
            if (key && key->type == PDF_STRING && !bytes_cmp(key->v.str, key->n, k->v.str, k->n)) return pdf_at(p, a, i + 1);
        }
    if ((a = pdf_get(p, node, "Kids")) && a->type == PDF_ARRAY)
        for (i = 0; i < a->n && s_look; i++) {
            PdfObj *kid = pdf_at(p, a, i), *lim = pdf_get(p, kid, "Limits"), *lo, *hi;
            if (lim && lim->type == PDF_ARRAY && (lo = pdf_at(p, lim, 0)) && (hi = pdf_at(p, lim, 1)) &&
                lo->type == PDF_STRING && hi->type == PDF_STRING &&
                (bytes_cmp(k->v.str, k->n, lo->v.str, lo->n) < 0 || bytes_cmp(k->v.str, k->n, hi->v.str, hi->n) > 0)) continue;
            if ((r = tree_find(p, kid, k, depth + 1)) != 0) return r;
        }
    return 0;
}

/* The page a destination is on (12.3.2): an array whose first item is the
 * page, a dictionary with one in /D, or a name for either. */
static int dest_page(Pdf *p, PdfObj *d, int depth)
{
    PdfObj *root = pdf_get(p, pdf_trailer(p), "Root");
    if (!d || depth > 4) return -1;
    if (d->type == PDF_DICT) return dest_page(p, pdf_get(p, d, "D"), depth + 1);
    if (d->type == PDF_NAME) return dest_page(p, pdf_get(p, pdf_get(p, root, "Dests"), d->v.name), depth + 1);
    if (d->type == PDF_STRING) return dest_page(p, tree_find(p, pdf_get(p, pdf_get(p, root, "Names"), "Dests"), d, 0), depth + 1);
    if (d->type == PDF_ARRAY && d->n) {
        PdfObj *f = &d->v.a[0];
        if (f->type == PDF_REF) return pdf_page_of(p, f->n);
        if (f->type == PDF_INT) return f->v.i;
    }
    return -1;
}

/* A text string (7.9.2.2): UTF-16BE after its mark, UTF-8 after its own,
 * else PDFDocEncoding, taken as Latin-1. */
static void pdf_title_of(const PdfObj *t)
{
    const u8 *s = t->v.str;
    u32 i, n = t->n;
    t_begin();
    if (n >= 2 && s[0] == 0xFE && s[1] == 0xFF) {
        for (i = 2; i + 1 < n; i += 2) {
            u32 c = (u32)s[i] << 8 | s[i + 1];
            if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) { c = 0x10000 + ((c - 0xD800) << 10) + (((u32)s[i + 2] << 8 | s[i + 3]) & 0x3FF); i += 2; }
            t_char(c);
        }
    } else if (n >= 3 && s[0] == 0xEF && s[1] == 0xBB && s[2] == 0xBF) {
        for (i = 3; i < n; ) {
            u32 c = s[i++];
            int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
            if (more) c &= 0x3Fu >> more;
            while (more-- && i < n && (s[i] & 0xC0) == 0x80) c = c << 6 | (s[i++] & 0x3F);
            t_char(c);
        }
    } else for (i = 0; i < n; i++) t_char(s[i]);
}

static void outline(Pdf *p, PdfObj *it, int level, int *left)
{
    while (it && it->type == PDF_DICT && (*left)-- > 0 && s_n < TOC_MAX) {
        PdfObj *t = pdf_get(p, it, "Title"), *d = pdf_get(p, it, "Dest"), *a;
        if (!d && (a = pdf_get(p, it, "A")) && pdf_isname(pdf_get(p, a, "S"), "GoTo")) d = pdf_get(p, a, "D");
        if (t && t->type == PDF_STRING) { pdf_title_of(t); t_add(dest_page(p, d, 0), level); }
        if (level < 8) outline(p, pdf_get(p, it, "First"), level + 1, left);
        it = pdf_get(p, it, "Next");
    }
}

/* ---- an EPUB's nav page or toc.ncx ---------------------------------------------- */
#define VAL 256
static char s_href[VAL], s_type[VAL], s_link[VAL], s_dir[VAL];
static int  s_depth, s_label, s_nav, s_navs;

static void a_begin(Html *h) { (void)h; s_href[0] = s_type[0] = 0; }
static void a_attr(Html *h, int valued)
{
    h->aval = 0;
    if (!valued || h->aname_len >= (int)sizeof h->aname) return;
    if (same_ci(h->aname, "href") || same_ci(h->aname, "src")) h->aval = s_href;
    else if (same_ci(h->aname, "epub:type")) h->aval = s_type;
    if (h->aval) { h->aval_max = VAL; h->aval_len = 0; h->aval[0] = 0; }
}
static void a_text(Html *h, u32 c) { (void)h; if (s_label) t_char(c); }

/* The chapter a link is in, from the table's folder; -1 if none. */
static int chap_of(const char *href)
{
    char path[VAL];
    int z, c;
    epub_resolve(s_dir, href, path);
    if ((z = zip_find(path)) < 0) return -1;
    for (c = 0; c < g_nchap; c++) if (g_chap[c].zip == z) return c;
    return -1;
}

static void a_end(Html *h)
{
    const char *t = h->tag, *q;
    int open = !h->close;
    for (q = t; *q; q++) if (*q == ':') t = q + 1;
    /* toc.ncx */
    if (same_ci(t, "navpoint")) { s_depth += open ? 1 : s_depth ? -1 : 0; return; }
    if (same_ci(t, "text") && s_depth) { s_label = open; if (open) t_begin(); return; }
    if (same_ci(t, "content") && open && s_depth && s_href[0]) { t_add(chap_of(s_href), s_depth - 1); return; }
    /* the nav page: the first <nav> of type toc, or of none */
    if (same_ci(t, "nav")) {
        int toc = !s_type[0];
        const char *w;
        for (w = s_type; *w; w++) if ((w[0] | 32) == 't' && (w[1] | 32) == 'o' && (w[2] | 32) == 'c') toc = 1;
        if (open && !s_navs && toc) { s_nav = 1; s_depth = 0; }
        else if (!open && s_nav) { s_nav = 0; s_navs = 1; }
        return;
    }
    if (!s_nav) return;
    if (same_ci(t, "ol")) { s_depth += open ? 1 : s_depth ? -1 : 0; return; }
    if (same_ci(t, "a")) {
        if (open) { scopy(s_link, s_href, VAL); t_begin(); s_label = 1; }
        else if (s_label) { s_label = 0; if (s_link[0]) t_add(chap_of(s_link), s_depth ? s_depth - 1 : 0); }
    }
}

static void epub_toc(void)
{
    static Html h;
    const char *f = epub_toc_file();
    int z, got, i, cut = -1;
    ZipEnt e;
    u8 *buf;
    /* its packed bytes first (zip.c puts them at g_file's end), then room past them */
    if (!f[0] || (z = zip_find(f)) < 0 || !zip_entry(z, &e) || e.usize > RAW_MAX || (e.method == 8 && !zip_at(z, &e, ~0u)) ||
        !(buf = look_scratch(e.usize + 16)) || (got = zip_read(z, buf, e.usize + 16)) <= 0) return;
    for (i = 0; f[i] && i < VAL - 1; i++) { s_dir[i] = f[i]; if (f[i] == '/') cut = i; }
    s_dir[cut + 1] = 0;
    s_depth = s_label = s_nav = s_navs = 0;
    memset(&h, 0, sizeof h);
    h.tag_begin = a_begin; h.attr = a_attr; h.tag_end = a_end; h.text = a_text;
    html_reset(&h);
    for (i = 0; i < got; i++) html_byte(&h, buf[i]);
}

/* The table, read afresh: how many entries.  An EPUB's is read into
 * look.c's room for a while, so the chapter shown keeps its own. */
int toc_build(int pdf)
{
    s_n = 0; s_used = 0;
    if (pdf) {
        Pdf *p = pdf_handle();
        int left = 4 * TOC_MAX;
        s_look = 1u << 20;
        PdfObj *o = pdf_get(p, pdf_get(p, pdf_trailer(p), "Root"), "Outlines");
        if (o) outline(p, pdf_get(p, o, "First"), 0, &left);
    } else epub_toc();
    return s_n;
}
