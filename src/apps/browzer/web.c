/* ===========================================================================
 * web.c -- asking a web server for a page, and making it readable.
 *
 * Part of browzer, the app.  The connection itself -- the lookup, TCP,
 * and for a secure page the keys and the proof of who the server is -- is
 * the kernel's (conn_open); everything from the request on is here.
 *
 * HTTP is text over a TCP (or TLS) conversation: a line saying what you
 * want, a few lines about yourself, a blank line.  The answer is the same
 * shape the other way, then the page.  Pages are asked for in HTTP/1.1,
 * read to the end their length or their chunks say, and the connection
 * is kept for the next fetch from the same site (see "one connection
 * kept").  Forms and sound files are asked in 1.0 and hung up after.
 *
 * A page is mostly HTML, which is not for reading, so it goes through a
 * small reader on the way: tags dropped, scripts and styles skipped whole,
 * entities decoded, UTF-8 and Latin-1 both understood with the Swedish
 * letters drawn properly, whitespace squeezed, a break where a paragraph
 * or heading or list item would be, words wrapped to the width available.
 * Headings come out bright, links in the accent colour.
 *
 * The reader writes to one of two places.  `fetch` sends it to the
 * terminal, to scroll past like anything else.  browzer hands it a Page:
 * a grid of cells that keeps which link each character belongs to, the
 * links' addresses, and the page's title, so it can be scrolled and
 * clicked around in.
 * ===========================================================================
 */
#include "dom.h"
#include "../sdk/gen/app_glyphs.h"
#include "html.h"

/* A line down the serial cable, if there is one. */
static void wire_clean(char *line)
{
    for (; line[0] && line[1]; line++) if ((u8)line[0] < ' ') line[0] = '?';   /* the last \n stays */
}

static void wire(const char *a, const char *b)
{
    char line[200];
    fmt_str(line, sizeof line, "%s%s\n", a, b);
    wire_clean(line);                    /* a page's text never forges a line of its own */
    A->wire(line);
}

char web_unchecked[64];
static int eq_ci(const char *a, const char *b);
void web_check_for(const char *host) { A->conn_check(!(web_unchecked[0] && eq_ci(host, web_unchecked))); }

/* ---- where the words go ---------------------------------------------- */
static Page *s_pg;                       /* a page, or 0 for the terminal  */
int web_quiet;                           /* fetches the status line need not show */

static void note(const char *t, u8 col)
{
    int i;
    if (!s_pg) { term_colour(col); term_print(t); term_newline(); return; }
    wire("[web] ", t);                 /* browzer's status, for the wire  */
    if (web_quiet) { if (s_pg->progress) s_pg->progress(); return; }
    for (i = 0; t[i] && i < (int)sizeof s_pg->note - 1; i++) s_pg->note[i] = t[i];
    s_pg->note[i] = 0;
    s_pg->note_col = col;
    if (s_pg->progress) s_pg->progress();
}

static int out_width(void) { return s_pg ? s_pg->width : term_cols() - 1; }

/* What the handshake says while it checks a certificate, which on this
 * machine takes a moment worth knowing about. */
static void tls_note(const char *t)
{
    if (!t) return;
    note(t, C_BUSY);
    if (!s_pg) main_pump(1);
}

static void page_line_clear(int line)
{
    int i;
    for (i = 0; i < s_pg->width; i++) {
        PageCell *c = &s_pg->cells[line * s_pg->width + i];
        c->ch = ' '; c->col = C_TEXT; c->link = 0; c->at = 0;
    }
}

static void out_newline(void)
{
    if (!s_pg) { term_newline(); return; }
    if (s_pg->lines < s_pg->max_lines) {
        page_line_clear(s_pg->lines);
        s_pg->lines++;
    } else {
        s_pg->full = 1;
    }
    s_pg->col = 0;
}

static void out_char_at(int ch, u8 col, u16 link, u8 at)
{
    PageCell *c;
    if (!s_pg) { term_colour(col); term_putc(ch); return; }
    if (s_pg->full || s_pg->col >= s_pg->width) return;
    c = &s_pg->cells[(s_pg->lines - 1) * s_pg->width + s_pg->col++];
    c->ch = ch; c->col = col; c->link = link; c->at = at;
}
static void out_char(int ch, u8 col, u16 link) { out_char_at(ch, col, link, 0); }

static int s_select, s_opt;              /* a list being read (below)       */
static void table_drop(Page *pg);

static int s_rerender;
void page_clear(Page *pg)
{
    Page *keep = s_pg;
    table_drop(pg);                      /* a table the last page left open */
    s_pg = pg;
    pg->lines = 1;
    pg->col = 0;
    pg->full = 0; pg->cut = 0;
    page_line_clear(0);
    pg->nlinks = 0;
    pg->hpool[0] = 0;                    /* offset 0: no address (a field's link) */
    pg->hpool_used = 1;
    pg->nforms = 0;
    pg->nfields = 0;
    pg->nopts = 0;
    s_select = s_opt = -1;
    pg->pool_used = 0;
    pg->title[0] = 0;
    if (!web_quiet) pg->note[0] = 0;     /* an HLS piece leaves the status be */
    pg->bytes = 0;
    pg->status = 0;
    pg->refresh = 0;
    pg->refresh_url[0] = 0;
    pg->gen++;
    if (!s_rerender) pic_forget();       /* a new page: its pictures are fetched afresh */
    pg->secure = 0;
    pg->pq = 0;
    s_pg = keep;
}

/* ---- turning HTML into lines --------------------------------------------- */
static int  s_html;
static Html s_h;                         /* the tags and the text (lib/html) */
static u16  s_word[80];
static u8   s_word_col[80];
static u8   s_word_at[80];
/* Styles from the tree (css.c, through dom.c's marks): a colour and
 * bold/italic/underline for a stretch, and blocks indented or aligned. */
static u8   s_scol, s_sat;
static u8   s_sstack[32][2];
static int  s_sdepth;
static int  s_indent;
static struct { int line, align, indent; } s_bstack[32];
static int  s_bdepth;
static int  s_rerender;                  /* drawing from the tree, not the wire */
static int  s_capture;                   /* building the tree as it streams in */
static char s_fl[8], s_flc[6], s_fla[6], s_flal[4], s_flin[4], s_fln[8], s_fltx[6], s_fltw[6];
static u16  fl_num(const char *s) { u32 v = 0; while (*s >= '0' && *s <= '9') v = v * 10 + (u32)(*s++ - '0'); return (u16)(v > 65535 ? 0 : v); }
static void align_lines(int first, int last, int how);
static u16  s_word_link[80];
static int  s_word_len, s_col, s_newlines, s_space;
static int  s_bold, s_link, s_dim, s_in_title, s_kbd;
static u16  s_linkid;
static u32  s_cp, s_cp_left;

/* Attributes: only href and alt are kept. */
static char s_href[PAGE_HREF_MAX];

/* Forms: the attributes a field needs, the form being read, and the text
 * area or button being read, if any.  A value can be long -- a page may
 * keep a whole conversation in a hidden field -- so it is read straight
 * into the page's pool, past what is used (VAL_GAP on, leaving room for
 * the field's name in front), where add_field finds it. */
#define VAL_GAP 64
static char s_action[PAGE_HREF_MAX], s_method[8], s_type[12], s_fname[64], s_size[6], s_enctype[24];
static char s_val_small[256], *s_val = s_val_small;
static int  s_has_val;
static int  s_form = -1, s_area = -1, s_area_w, s_button = -1, s_area_fresh;
static int  s_select = -1;               /* the <select> being read; -2 one with no room */
static int  s_opt = -1, s_opt_val, s_opt_sel;   /* the <option> being read     */
static int  s_checked;                   /* the tag says checked or selected */
#define OPT_LAB 60                       /* bytes of a choice's words kept  */
static char s_alt[60];
static char s_equiv[16], s_content[PAGE_HREF_MAX + 32], s_src[PAGE_HREF_MAX];   /* meta, frames */
static int  s_refresh_go;                 /* a refresh of 0 s elsewhere: stop reading */
static char s_wattr[8], s_hattr[8];      /* an image's width and height    */

static u8 colour_now(void)
{
    return s_dim ? C_DIM : s_kbd ? C_KEY : s_link ? C_ACCENT : s_bold ? C_BRIGHT : s_scol ? s_scol : C_TEXT;
}

static int  s_word_cont;                 /* the word goes on past what is flushed */
static void bare_link(void);

static void flush_word(void)
{
    int i, w = out_width();

    if (!s_word_len) return;
    bare_link();
    if (s_col && s_col + 1 + s_word_len > w) { out_newline(); s_col = 0; }
    if (!s_col && s_indent && s_pg) {         /* an indented block's margin */
        while (s_col < s_indent && s_col < w / 2) { out_char(' ', C_TEXT, 0); s_col++; }
    }
    else if (s_col && s_space) {
        /* A space inside a link belongs to the link, so a highlighted link
         * is one unbroken bar rather than words with gaps. */
        out_char(' ', C_TEXT, (s_linkid && s_word_link[0] == s_linkid) ? s_linkid : 0);
        s_col++;
    }
    for (i = 0; i < s_word_len; i++) {
        if (s_col >= w) { out_newline(); s_col = 0; }
        out_char_at(s_word[i], s_word_col[i], s_word_link[i], s_word_at[i]);
        s_col++;
    }
    s_word_len = 0;
    s_space = 0;
    s_newlines = 0;
}

static void newline(int want)
{
    flush_word();
    while (s_newlines < want) {
        if (s_col || s_newlines || want > 1) out_newline();
        s_col = 0;
        s_newlines++;
        if (want == 1) break;
    }
    s_space = 0;
}

static void push(int g, u8 col)
{
    if (s_word_len < (int)(sizeof s_word / sizeof *s_word)) {
        s_word[s_word_len] = g;
        s_word_col[s_word_len] = col;
        s_word_at[s_word_len] = s_sat;
        s_word_link[s_word_len] = s_linkid;
        s_word_len++;
    }
    if (s_word_len == (int)(sizeof s_word / sizeof *s_word)) { s_word_cont = 1; flush_word(); s_word_cont = 0; }
}

#define glyph_for html_glyph

/* Text a station sends about itself (its name, what is playing): UTF-8,
 * or Latin-1 where it does not hold together as UTF-8, turned into what
 * the font can show.  Returns the bytes written; dst always ends in 0. */
int web_show_text(char *dst, int cap, const char *src)
{
    const u8 *p = (const u8 *)src;
    int o = 0;
    while (*p) {
        u32 c = *p++;
        int g, more = c >= 0xF0 && c <= 0xF4 ? 3 : c >= 0xE0 && c <= 0xEF ? 2 : c >= 0xC2 && c <= 0xDF ? 1 : 0;
        if (more) {
            const u8 *q = p;
            u32 v = c & (0x3Fu >> more);
            int m = more;
            while (m && (*q & 0xC0) == 0x80) { v = (v << 6) | (*q++ & 0x3F); m--; }
            if (!m) { c = v; p = q; }             /* else: a Latin-1 letter */
        }
        if (c < 32) continue;
        g = glyph_for(c);
        if (o + (g >= A_CH_WIDE ? 4 : 1) > cap - 1) break;
        o += a_ch_put(dst + o, g);
    }
    dst[o] = 0;
    return o;
}

static int put_utf8(char *o, u32 c)
{
    if (c < 0x80)    { o[0] = (char)c; return 1; }
    if (c < 0x800)   { o[0] = (char)(0xC0 | (c >> 6)); o[1] = (char)(0x80 | (c & 0x3F)); return 2; }
    if (c < 0x10000) { o[0] = (char)(0xE0 | (c >> 12)); o[1] = (char)(0x80 | ((c >> 6) & 0x3F));
                       o[2] = (char)(0x80 | (c & 0x3F)); return 3; }
    o[0] = (char)(0xF0 | (c >> 18)); o[1] = (char)(0x80 | ((c >> 12) & 0x3F));
    o[2] = (char)(0x80 | ((c >> 6) & 0x3F)); o[3] = (char)(0x80 | (c & 0x3F));
    return 4;
}

/* One character of readable text, already decoded. */
static void emit(u32 c)
{
    /* Inside a drop-down list, the words are its choices'; anything
     * between them is not shown. */
    if (s_select != -1 && s_pg) {
        if (s_opt >= 0) {
            PageOption *o = &s_pg->opts[s_opt];
            char b[4];
            int n, k;
            if (c == ' ' || c == '\n' || c == '\t' || c == '\r' || c == 0xA0) {
                if (!o->llen || s_pg->pool[o->lab + o->llen - 1] == ' ') return;
                c = ' ';
            }
            n = put_utf8(b, c);
            if (o->llen + (u32)n <= OPT_LAB)
                for (k = 0; k < n; k++) s_pg->pool[o->lab + o->llen++] = b[k];
        }
        return;
    }
    /* Inside a text area, the text is the box's value, not the page's. */
    if (s_area >= 0 && s_pg) {
        PageField *f = &s_pg->fields[s_area];
        char b[4];
        int n;
        if (s_area_fresh && c == '\n') { s_area_fresh = 0; return; }   /* HTML drops it */
        s_area_fresh = 0;
        if (c == '\r') return;
        n = put_utf8(b, c);
        if (f->vlen + (u32)n <= f->vcap || page_field_room(s_pg, f, f->vlen + (u32)n)) {
            int k;
            for (k = 0; k < n; k++) s_pg->pool[f->val + f->vlen + (u32)k] = b[k];
            f->vlen += (u32)n;
        }
        return;
    }
    if (s_in_title) {
        if (s_pg) {
            int n = 0;
            while (s_pg->title[n]) n++;
            if (c == ' ' || c == '\n' || c == '\t' || c == '\r' || c == 0xA0) {
                if (n && s_pg->title[n - 1] != ' ' && n < 62) { s_pg->title[n] = ' '; s_pg->title[n + 1] = 0; }
            } else if (n < 59) {             /* room for a wide one: 4 bytes  */
                n += a_ch_put(s_pg->title + n, glyph_for(c));
                s_pg->title[n] = 0;
            }
            return;
        }
    }
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == 0xA0) {
        flush_word();
        s_space = 1;
        return;
    }
    push(glyph_for(c), colour_now());
}

static void emit_text(const char *t, u8 col)
{
    for (; *t; t++) {
        if (*t == ' ') { flush_word(); s_space = 1; continue; }
        push((u8)*t, col);
    }
}

/* A rule across the page, drawn with the frame pieces so it joins up. */
static void rule(void)
{
    int i, w = out_width();
    newline(1);
    for (i = 0; i < w; i++) out_char(FR_H, C_GREY, 0);
    out_newline();
    s_col = 0;
    s_newlines = 1;
}

/* A number of pixels out of a width= or height=, or -1 for none or for a
 * percentage, which says nothing about size on its own. */
static int pixels(const char *a)
{
    int v = 0, i;
    if (!a[0]) return -1;
    for (i = 0; a[i] >= '0' && a[i] <= '9'; i++) v = v * 10 + (a[i] - '0');
    if (i == 0 || a[i] == '%') return -1;
    return v;
}

/* An image, as a box the size it would have been, saying what it is.
 * Width and height come from the tag where it gives them, turned from
 * pixels into character cells; tiny ones -- icons, tracking pixels --
 * are not worth a box, and get their description in brackets, or
 * nothing at all if they have none. */
static void image(void)
{
    int pw = pixels(s_wattr), ph = pixels(s_hattr), w = out_width();
    int cw, rows, x, y, tl, i, pi = -1, sw = 0, sh = 0, ew = 0, eh = 0;
    const char *why;
    char label[80];

    for (tl = 0; s_alt[tl] == ' '; tl++) { }
    if (!s_alt[tl]) s_alt[0] = 0;        /* alt=" ": says nothing */
    if ((pw >= 0 && pw < 48) || (ph >= 0 && ph < 32)) {
        if (s_alt[0]) {
            s_dim = 1;
            emit_text("[", C_DIM); emit_text(s_alt, C_DIM); emit_text("]", C_DIM);
            flush_word();
            s_dim = 0;
            s_space = 1;
        }
        return;
    }

    if (s_alt[0]) fmt_str(label, sizeof label, "Image of %s", s_alt);
    else          fmt_str(label, sizeof label, "Image");
    /* Its picture (pic.c): once come, the box is its size; if it would
     * not come, the box says why. */
    if (s_pg && s_src[0] && (pi = pic_find(s_src, w, pw, ph)) >= 0 && (why = pic_state(pi, &sw, &sh)) != 0)
        fmt_str(label, sizeof label, "%s", s_alt[0] ? s_alt : why);   /* what the page says it shows, else why not */
    else if (pi >= 0 && !sw) pic_expect(pi, pw, ph, &ew, &eh);   /* not come yet: its box the size it will be */
    for (tl = 0; label[tl]; tl++) { }

    cw = pw > 0 ? pw / 12 : tl + 6;      /* a cell is about 12 pixels wide */
    if (cw < tl + 4) cw = tl + 4;
    if (cw < 16) cw = 16;
    rows = ph > 0 ? ph / 16 : 3;         /* and 16 high                    */
    if (rows < 3) rows = 3;
    if (rows > 9) rows = 9;
    if (sw) { cw = (sw + pic_cw - 1) / pic_cw + 2; rows = (sh + pic_ch - 1) / pic_ch + 2; tl = 0; }
    else if (ew) { cw = (ew + pic_cw - 1) / pic_cw + 2; rows = (eh + pic_ch - 1) / pic_ch + 2; }
    if (cw > w) cw = w;
    if (tl > cw - 4) tl = cw - 4;

    newline(1);
    for (y = 0; y < rows; y++) {
        for (x = 0; x < cw; x++) {
            int ch;
            if (y == 0)             ch = x == 0 ? FR_TL : x == cw - 1 ? FR_TR : FR_H;
            else if (y == rows - 1) ch = x == 0 ? FR_BL : x == cw - 1 ? FR_BR : FR_H;
            else                    ch = (x == 0 || x == cw - 1) ? FR_V : ' ';
            if ((sw || ew) && y == 1 && x == 1) {  /* the picture's mark: pic_paint finds it (and draws it once come) */
                out_char_at(' ', PIC_MARK, 0, (u8)pi);
            } else if (y == rows / 2 && x >= (cw - tl) / 2 && x < (cw - tl) / 2 + tl) {
                i = x - (cw - tl) / 2;
                out_char((u8)label[i], C_DIM, s_linkid);
            } else {
                out_char(ch, C_GREY, s_linkid);
            }
        }
        out_newline();
    }
    s_col = 0;
    s_newlines = 1;
    s_space = 0;
}

static int tag_is(const char *t) { return html_tag_is(&s_h, t); }

/* &amp; inside an address is the one entity that matters there. */
static void decode_amp(char *s)
{
    char *r = s, *w = s;
    while (*r) {
        if (r[0] == '&' && r[1] == 'a' && r[2] == 'm' && r[3] == 'p' && r[4] == ';') {
            *w++ = '&'; r += 5;
        } else {
            *w++ = *r++;
        }
    }
    *w = 0;
}

/* A new link to u, its address kept in the page's pool with room for
 * `room` bytes (an address read in pieces grows into it); 0 if the page
 * has no room for another. */
static u16 link_new(const char *u, u32 room, u16 node)
{
    u32 n = 0, i;
    if (!s_pg || !u[0] || s_pg->nlinks >= PAGE_LINKS) return 0;
    while (u[n] && n < PAGE_HREF_MAX - 1) n++;
    if (room < n + 1) room = n + 1;
    if (room > PAGE_HREF_POOL - s_pg->hpool_used) return 0;
    s_pg->hat[s_pg->nlinks] = s_pg->hpool_used;
    for (i = 0; i < n; i++) s_pg->hpool[s_pg->hpool_used + i] = u[i];
    s_pg->hpool[s_pg->hpool_used + n] = 0;
    s_pg->hpool_used += room;
    ++s_pg->nlinks;
    if (s_pg->link_field) s_pg->link_field[s_pg->nlinks] = 0;
    if (s_pg->link_node) s_pg->link_node[s_pg->nlinks] = node;
    return (u16)s_pg->nlinks;
}

static u16 add_link(void)
{
    if (!s_pg || !s_href[0]) return 0;
    decode_amp(s_href);
    return link_new(s_href, 0, fl_num(s_fl));
}

static int stop_asked(void);
static int lower_eq(const char *a, const char *b, int n);
static int conn_write(const u8 *d, int n);
int web_read(u8 *b, int n, int w);
static void conn_close(void);

/* One line down the serial cable, for whoever is testing: what a page
 * turned out to be, and the links browzer made itself. */
static void wire_line(const char *what, const char *t)
{
    char line[PAGE_HREF_MAX + 80];
    fmt_str(line, sizeof line, "[page] %s%s\n", what, t);
    wire_clean(line);
    A->wire(line);
}

/* A link made from an address, not from s_href (which a tag may be using). */
static u16 add_link_to(const char *u) { return link_new(u, 0, 0); }

static int is_http(const u16 *w, int n)
{
    return n > 10 && (w[0] | 32) == 'h' && w[1] == 't' && w[2] == 't' && w[3] == 'p' &&
           ((w[4] == ':' && w[5] == '/' && w[6] == '/') || (w[4] == 's' && w[5] == ':' && w[6] == '/' && w[7] == '/'));
}

/* An address written out as text, not as a link -- some radio pages show
 * their stations' stream addresses so -- is made a link to itself.  A long one
 * arrives in pieces of a word's length; s_bare is its link meanwhile. */
static u16 s_bare;

static void bare_link(void)
{
    int i, k;
    if (!s_pg) { s_bare = 0; return; }
    if (s_bare) {                                  /* the rest of a long one */
        char *h = page_href(s_pg, s_bare - 1);
        for (k = 0; h[k]; k++) { }
        for (i = 0; i < s_word_len && k < PAGE_HREF_MAX - 1; i++) h[k++] = s_word[i] < 0x80 ? (char)s_word[i] : '?';
        h[k] = 0;
        for (i = 0; i < s_word_len; i++) { s_word_link[i] = s_bare; s_word_col[i] = C_ACCENT; }
    } else if (!s_word_link[0] && is_http(s_word, s_word_len)) {
        char u[PAGE_HREF_MAX];
        u16 id;
        for (i = 0; i < s_word_len && i < PAGE_HREF_MAX - 1; i++) u[i] = s_word[i] < 0x80 ? (char)s_word[i] : '?';
        u[i] = 0;
        id = link_new(u, PAGE_HREF_MAX, 0);   /* room for the rest of it, in pieces */
        if (id) {
            s_bare = id;
            for (i = 0; i < s_word_len; i++) { s_word_link[i] = id; s_word_col[i] = C_ACCENT; }
        }
    }
    if (s_bare && !s_word_cont) {
        /* It has ended.  A full stop or bracket after it is the sentence's. */
        char *h = page_href(s_pg, s_bare - 1);
        for (k = 0; h[k]; k++) { }
        while (k > 0 && (h[k - 1] == '.' || h[k - 1] == ',' || h[k - 1] == ')' || h[k - 1] == ';' ||
                         h[k - 1] == ':' || h[k - 1] == '!' || h[k - 1] == '?' || h[k - 1] == '"' || h[k - 1] == '\''))
            h[--k] = 0;
        wire_line("an address in the text: ", h);
        s_bare = 0;
    }
}

/* ---- sound a page names without a link to it ----------------------------
 * A player written in JavaScript keeps its stream's address in a script,
 * or in a data attribute, as JSON: "stream":"/sc/stream/1/", or
 * "url":"https:\/\/host\/show.mp3".  Whether the site's scripts are allowed
 * or not, browzer reads the page as it arrives, as plain text, for such
 * addresses, and lists them at the top as links, by name where the page
 * gives one.  Nothing in them is run. */
#define SNIFF_MAX 12
static char s_sniffed[SNIFF_MAX][PAGE_HREF_MAX];
static char s_sniffname[SNIFF_MAX][48];  /* its "name" in the JSON, if any  */
static int  s_nsniffed;
/* The last "name":"..." (or "title") read, and how many bytes ago: a
 * stream's address in the same JSON object, soon after, takes it. */
static char s_nm[48];
static int  s_nm_len, s_nm_on;
static u32  s_nm_age = 0xFFFFFFFFu;
static char s_sn[PAGE_HREF_MAX];         /* the address being read          */
static int  s_sn_len, s_sn_on;           /* 1 an absolute address, 2 a "stream" key's value */
static int  s_azura;                     /* the page is an AzuraCast station's */
static char s_rb[PAGE_HREF_MAX];         /* the Radio Browser directory it names */
static char s_ring[32];                  /* the page's last 32 bytes        */
static u32  s_ring_at;

static int ring_ends(const char *p)
{
    int n = 0, i;
    while (p[n]) n++;
    for (i = 0; i < n; i++) {
        char c = s_ring[(s_ring_at - 1 - (u32)i) & 31], want = p[n - 1 - i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c != want) return 0;
    }
    return 1;
}

static int has_at(const char *u, int n, const char *w)
{
    int i, k;
    for (i = 0; i < n; i++) {
        for (k = 0; w[k] && i + k < n; k++) {
            char c = u[i + k];
            if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
            if (c != w[k]) break;
        }
        if (!w[k]) return 1;
    }
    return 0;
}

/* A path that ends in a sound file's name. */
static int sound_file(const char *u)
{
    static const char *const ext[] = { ".mp3", ".aac", ".ogg", ".oga", ".opus", ".flac", ".wav",
                                       ".mod", ".xm", ".s3m", ".it", 0 };
    int n = 0, k, e;
    while (u[n] && u[n] != '?' && u[n] != '#') n++;
    for (k = 0; ext[k]; k++) {
        for (e = 0; ext[k][e]; e++) { }
        if (n > e && has_at(u + n - e, e, ext[k])) return 1;
    }
    return 0;
}

/* Does it look like something to listen to? */
static int sounds(const char *u, int mode)
{
    static const char *const ext[] = { ".mp3", ".aac", ".aacp", ".ogg", ".oga", ".flac", ".wav",
                                       ".m3u", ".pls", ".mod", ".xm", ".s3m", ".it", 0 };
    int n = 0, k, e;
    while (u[n] && u[n] != '?' && u[n] != '#') n++;      /* the path's end   */
    for (k = 0; ext[k]; k++) {
        for (e = 0; ext[k][e]; e++) { }
        if (n > e && has_at(u + n - e, e, ext[k])) return 1;
    }
    if (has_at(u, n, "/stream") || has_at(u, n, "/;") || has_at(u, n, "icecast") || has_at(u, n, "shoutcast"))
        return 1;
    return mode == 2 && has_at(u, n, "/");                /* a stream key's address */
}

static void sniff_end(void)
{
    char u[PAGE_HREF_MAX];
    int i, k = 0, mode = s_sn_on;
    s_sn_on = 0;
    s_sn[s_sn_len] = 0;
    /* JSON's \/ and \u0026, and HTML's &amp; */
    for (i = 0; s_sn[i] && k < PAGE_HREF_MAX - 1; i++) {
        const char *q = s_sn + i;
        if (q[0] == '\\' && q[1] == '/') { u[k++] = '/'; i++; }
        else if (q[0] == '\\' && q[1] == 'u' && q[2] == '0' && q[3] == '0' && q[4] == '2' && ((q[5] | 32) == '6' || (q[5] | 32) == 'f')) {
            u[k++] = (q[5] | 32) == '6' ? '&' : '/'; i += 5;
        } else if (q[0] == '&' && q[1] == 'a' && q[2] == 'm' && q[3] == 'p' && q[4] == ';') { u[k++] = '&'; i += 4; }
        else u[k++] = q[0];
    }
    while (k && (u[k - 1] == '&' || u[k - 1] == '\\' || u[k - 1] == '.')) k--;   /* what began &quot; or a \", or a sentence's end */
    u[k] = 0;
    if (mode == 1 && !s_rb[0] && has_at(u, k, "radio-browser") && k < PAGE_HREF_MAX)
        for (i = 0; i <= k; i++) s_rb[i] = u[i];
    if (!k || !sounds(u, mode) || s_nsniffed >= SNIFF_MAX) return;
    for (i = 0; i < s_nsniffed; i++) if (eq_ci(s_sniffed[i], u)) return;
    for (i = 0; i <= k; i++) s_sniffed[s_nsniffed][i] = u[i];
    s_sniffname[s_nsniffed][0] = 0;
    if (s_nm_age < 400 && s_nm[0]) {              /* named just before, in the same object */
        for (i = 0; s_nm[i]; i++) s_sniffname[s_nsniffed][i] = s_nm[i];
        s_sniffname[s_nsniffed][i] = 0;
        s_nm[0] = 0;
    }
    s_nsniffed++;
}

/* A name's characters as JSON writes them: \uXXXX and \" undone. */
static u32 s_nm_esc;
static void name_char(u8 b)
{
    static u32 hex;
    u32 esc = s_nm_esc;
    if (esc == 1) {
        if (b == 'u') { s_nm_esc = 2; hex = 0; return; }
        s_nm_esc = 0;
        if (b != '"' && b != '\\' && b != '/') return;
    } else if (esc >= 2) {
        hex = (hex << 4) | (u32)(b <= '9' ? b - '0' : (b | 32) - 'a' + 10);
        if (++s_nm_esc < 6) return;
        s_nm_esc = 0;
        if (hex >= 32 && s_nm_len + 4 < (int)sizeof s_nm) s_nm_len += put_utf8(s_nm + s_nm_len, hex);
        return;
    } else if (b == '\\') { s_nm_esc = 1; return; }
    if (s_nm_len < (int)sizeof s_nm - 1) s_nm[s_nm_len++] = (char)b;
}

static void sniff(u8 b)
{
    s_ring[s_ring_at++ & 31] = (char)b;
    if (s_nm_age != 0xFFFFFFFFu) s_nm_age++;
    if (b == '}' || b == '{') s_nm_age = 0xFFFFFFFFu;    /* another object's: not this name */
    if (s_nm_on) {
        if (b == '"' && !s_nm_esc) { s_nm[s_nm_len] = 0; s_nm_on = 0; s_nm_age = 0; return; }
        if (b < ' ' || s_nm_len >= (int)sizeof s_nm - 1) { s_nm_on = 0; s_nm[0] = 0; return; }
        name_char(b);
        return;
    }
    if (b == '"' && (ring_ends("\"name\":\"") || ring_ends("\"title\":\"") || ring_ends("\"name\": \""))) {
        s_nm_on = 1; s_nm_len = 0; s_nm[0] = 0; s_nm_esc = 0;
        return;
    }
    if (b == '/' && ring_ends("/api/nowplaying/")) s_azura = 1;
    if (s_sn_on) {
        if (b == '"' || b == '\'' || b == '<' || b == '>' || b <= ' ' || b == ',' || b == '}' || b == ']' ||
            (b == 'q' && s_sn_len && s_sn[s_sn_len - 1] == '&')) { sniff_end(); return; }
        if (s_sn_len < PAGE_HREF_MAX - 1) s_sn[s_sn_len++] = (char)b;
        else s_sn_on = 0;                          /* too long to be one      */
        return;
    }
    if (b == '/') {
        int sec = ring_ends("https://") || ring_ends("https:\\/\\/");
        if (sec || ring_ends("http://") || ring_ends("http:\\/\\/")) {
            const char *pre = sec ? "https://" : "http://";
            for (s_sn_len = 0; pre[s_sn_len]; s_sn_len++) s_sn[s_sn_len] = pre[s_sn_len];
            s_sn_on = 1;
        }
    } else if (b == '"' || b == ';') {
        static const char *const keys[] = { "stream", "streamurl", "stream_url", "listen_url", "listenurl",
                                            "audiourl", "audio_url", "mp3", 0 };
        static const char *const seps[] = { "\":\"", "\": \"", "&quot;:&quot;", 0 };
        char pat[40];
        int k, j, a, c;
        for (k = 0; keys[k]; k++)
            for (j = 0; seps[j]; j++) {
                for (a = 0; keys[k][a]; a++) pat[a] = keys[k][a];
                for (c = 0; seps[j][c]; c++) pat[a + c] = seps[j][c];
                pat[a + c] = 0;
                if (ring_ends(pat)) { s_sn_len = 0; s_sn_on = 2; return; }
            }
    }
}

/* Asks a page's server, or the directory it names, for something the
 * page's script would have asked for, and hands each byte of the answer
 * to eat().  Nothing in it is run. */
static void side_fetch(const Url *u, const char *path, const char *what, void (*eat)(u8))
{
    static u8 buf[2048];
    char req[URL_PATH_MAX + 400];
    int n, i, status = 0, state = 0, sp = 0;
    u32 got = 0, last = 0;
    web_check_for(u->host);
    web_forget_kept();                               /* the kernel holds one connection: this one now */
    if (!A->conn_open(u->host, u->port, u->secure | 2, tls_note)) return;   /* no cookies */
    note(what, C_BUSY);
    fmt_str(req, sizeof req, "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: " BROWZER_UA "\r\n"
            "Accept: application/json\r\nConnection: close\r\n\r\n", path, u->host, A->os_version());
    for (n = 0; req[n]; n++) { }
    conn_write((const u8 *)req, n);
    while (got < 65536) {
        n = web_read(buf, sizeof buf, 15000);
        if (n <= 0) break;
        for (i = 0; i < n; i++) {
            u8 b = buf[i];
            if (!state) {                          /* the headers: "HTTP/1.1 200", up to a blank line */
                if (sp == 1 && b >= '0' && b <= '9') status = status * 10 + (b - '0');
                if (b == ' ' && sp < 2) sp++;
                last = (last << 8) | b;
                if (last == 0x0D0A0D0Au || (last & 0xFFFF) == 0x0A0A) state = 1;
                continue;
            }
            if (status != 200) break;
            eat(b);
            got++;
        }
        if (state && status != 200) break;
        if (stop_asked()) break;
        main_pump(0);
    }
    conn_close();
}

/* AzuraCast's station pages (radio.zelerk.com/public/chiptune, behind
 * watch.chiptune.fm) are drawn by JavaScript from the station's own
 * description at /api/nowplaying/<station>: JSON that names its streams.
 * browzer asks for it the same way, and reads it for addresses as it does
 * a page. */
static void azuracast(const Url *u)
{
    char path[80], st[48];
    int k;
    if (!lower_eq(u->path, "/public/", 8)) return;
    for (k = 0; u->path[8 + k] && u->path[8 + k] != '/' && u->path[8 + k] != '?' && u->path[8 + k] != '#'; k++) {
        char c = u->path[8 + k];
        if (k >= (int)sizeof st - 1 || !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return;
        st[k] = c;
    }
    st[k] = 0;
    if (!k) return;
    fmt_str(path, sizeof path, "/api/nowplaying/%s", st);
    side_fetch(u, path, "Asking the station (AzuraCast) for its streams...", sniff);
}

/* Some radio pages name their stations without links: their script asks
 * the open Radio Browser directory, which the page names in a
 * <link rel="preconnect">.  browzer asks it the same way, and lists
 * the stations, most voted first, as links to their streams. */
static struct {
    char str[PAGE_HREF_MAX], key[16], name[96], url[PAGE_HREF_MAX], codec[12];
    int  in_str, esc, hex, nhex, len, want, depth, n;
    u32  kbps, u;
} s_rj;

static void rb_station(void)
{
    const u8 *p = (const u8 *)s_rj.name;
    char t[40];
    int shown = 0, heb = 0, arab = 0;
    s_linkid = add_link_to(s_rj.url);
    if (!s_linkid) return;
    wire_line("station: ", s_rj.url);
    s_link = 1;
    while (*p) {                                  /* UTF-8, to what the font can show */
        u32 c = *p++;
        int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (more) c &= 0x3F >> more;
        while (more-- && (*p & 0xC0) == 0x80) c = (c << 6) | (*p++ & 0x3F);
        if (c >= 0x590 && c < 0x600) heb = 1;
        if (c >= 0x600 && c < 0x700) arab = 1;
        if (glyph_for(c) == '?' && c != '?') continue;
        if (!shown && (c == ' ' || c == '-' || c == '|')) continue;
        emit(c);
        shown++;
    }
    if (!shown) emit_text(heb ? "(a name in Hebrew)" : arab ? "(a name in Arabic)" : "(a name in another script)", C_ACCENT);
    flush_word();
    s_link = 0; s_linkid = 0;
    if (s_rj.codec[0]) {
        if (s_rj.kbps) fmt_str(t, sizeof t, " - %s, %u kbps", s_rj.codec, s_rj.kbps);
        else fmt_str(t, sizeof t, " - %s", s_rj.codec);
        emit_text(t, C_DIM);
        flush_word();
    }
    newline(1);
    s_rj.n++;
}

static void rb_eat(u8 b)
{
    if (s_rj.in_str) {
        char c[4];
        int n = 1, k;
        if (s_rj.hex) {                           /* \uXXXX */
            int v = b >= '0' && b <= '9' ? b - '0' : (b | 32) >= 'a' && (b | 32) <= 'f' ? (b | 32) - 'a' + 10 : 0;
            s_rj.u = (s_rj.u << 4) | (u32)v;
            if (++s_rj.nhex < 4) return;
            s_rj.hex = 0;
            n = put_utf8(c, s_rj.u);
        } else if (s_rj.esc) {
            s_rj.esc = 0;
            if (b == 'u') { s_rj.hex = 1; s_rj.nhex = 0; s_rj.u = 0; return; }
            c[0] = b == 'n' || b == 't' || b == 'r' ? ' ' : (char)b;
        } else if (b == '\\') { s_rj.esc = 1; return; }
        else if (b == '"') {
            s_rj.in_str = 0;
            s_rj.str[s_rj.len] = 0;
            if (!s_rj.want) {
                for (k = 0; k < 15 && s_rj.str[k]; k++) s_rj.key[k] = s_rj.str[k];
                s_rj.key[k] = 0;
            } else if (s_rj.depth == 2) {
                char *to = eq_ci(s_rj.key, "name") ? s_rj.name : eq_ci(s_rj.key, "url_resolved") ? s_rj.url :
                           eq_ci(s_rj.key, "codec") ? s_rj.codec : 0;
                int max = to == s_rj.name ? (int)sizeof s_rj.name : to == s_rj.codec ? (int)sizeof s_rj.codec : PAGE_HREF_MAX;
                if (to) {
                    for (k = 0; k < max - 1 && s_rj.str[k]; k++) to[k] = s_rj.str[k];
                    to[k] = 0;
                }
            }
            s_rj.want = 0;
            return;
        } else c[0] = (char)b;
        for (k = 0; k < n; k++) if (s_rj.len < PAGE_HREF_MAX - 1) s_rj.str[s_rj.len++] = c[k];
        return;
    }
    if (b == '"') { s_rj.in_str = 1; s_rj.len = 0; return; }
    if (b == ':') { s_rj.want = 1; if (eq_ci(s_rj.key, "bitrate")) s_rj.kbps = 0; return; }
    if (b >= '0' && b <= '9' && s_rj.want && s_rj.depth == 2 && eq_ci(s_rj.key, "bitrate")) {
        s_rj.kbps = s_rj.kbps * 10 + (b - '0');
        return;
    }
    if (b == '{' || b == '[') {
        if (++s_rj.depth == 2) { s_rj.name[0] = s_rj.url[0] = s_rj.codec[0] = 0; s_rj.kbps = 0; }
    } else if (b == '}' || b == ']') {
        if (s_rj.depth == 2 && b == '}' && s_rj.url[0]) rb_station();
        s_rj.depth--;
    }
    if (b == ',' || b == '{' || b == '}') s_rj.want = 0;
}

static void radiobrowser(const Url *page)
{
    const char *p = page->path;
    char path[PAGE_HREF_MAX + 120], cc[3];
    Url d;
    int k;
    if (!s_rb[0] || !lower_eq(p, "/radio/", 7)) return;
    for (k = 0; k < 2; k++) {
        char c = p[7 + k];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) return;
        cc[k] = (char)(c & ~32);
    }
    cc[2] = 0;
    if (p[9] && p[9] != '/' && p[9] != '?' && p[9] != '#') return;
    if (!url_parse(s_rb, &d)) return;
    for (k = 0; d.host[k]; k++) { }
    if (!has_at(d.host, k, "radio-browser")) return;   /* the directory itself, not any site the page names */
    for (k = 0; d.path[k]; k++) { }
    while (k && d.path[k - 1] == '/') d.path[--k] = 0;
    fmt_str(path, sizeof path, "%s/json/stations/bycountrycodeexact/%s?order=votes&reverse=true&hidebroken=true&limit=40",
            d.path, cc);
    for (k = 0; k < (int)sizeof s_rj; k++) ((u8 *)&s_rj)[k] = 0;
    newline(2);
    emit_text("Its stations, from the Radio Browser directory:", C_BRIGHT);
    newline(1);
    side_fetch(&d, path, "Asking the Radio Browser directory for the stations...", rb_eat);
    if (!s_rj.n) { emit_text("(It named none.)", C_DIM); flush_word(); newline(1); }
}

/* At the end of a page: what it named, as links, unless it links to them. */
/* Lines first.. (the end) of the page moved to its top: the sound a page
 * names, where it is seen at once rather than under a long page. */
static void cells_flip(PageCell *a, u32 n)
{
    u32 i;
    for (i = 0; i < n / 2; i++) { PageCell t = a[i]; a[i] = a[n - 1 - i]; a[n - 1 - i] = t; }
}

static void move_to_top(int first)
{
    int w = s_pg->width, k = s_pg->lines - first, i;
    u32 all = (u32)(s_pg->lines * w), head = (u32)(first * w);
    if (k <= 0 || first <= 0 || k > 48 || s_pg->full) return;
    /* turned round in place, as three reversals: no copy of the page needed */
    cells_flip(s_pg->cells, head);
    cells_flip(s_pg->cells + head, all - head);
    cells_flip(s_pg->cells, all);
    for (i = 0; i < s_pg->nfields; i++) if (s_pg->fields[i].width) s_pg->fields[i].line = (u16)(s_pg->fields[i].line + k);
}

const char *web_first_sound(void)
{
    if (s_sn_on) sniff_end();
    return s_nsniffed ? s_sniffed[0] : 0;
}

static void sniff_list(void)
{
    int i, j, shown = 0, first = 0, many = 0;
    if (s_sn_on) sniff_end();
    for (i = 0; i < s_nsniffed; i++) {          /* how many will be listed */
        for (j = 0; j < s_pg->nlinks && !eq_ci(page_href(s_pg, j), s_sniffed[i]); j++) { }
        if (j == s_pg->nlinks) many++;
    }
    for (i = 0; i < s_nsniffed; i++) {
        for (j = 0; j < s_pg->nlinks && !eq_ci(page_href(s_pg, j), s_sniffed[i]); j++) { }
        if (j < s_pg->nlinks) continue;
        if (!shown++) {
            newline(2);
            first = s_pg->lines - 1;
            emit_text(many > 1 ? "Streams and recordings on this page:" : "A stream or recording on this page:", C_BRIGHT);
            newline(1);
        }
        s_linkid = add_link_to(s_sniffed[i]);
        if (!s_linkid) break;
        wire_line("sound it names: ", s_sniffed[i]);
        s_link = 1;
        if (s_sniffname[i][0]) {                  /* its name, and the address after it, dim */
            char t[100];
            const char *q = t;
            int g;
            web_show_text(t, sizeof t, s_sniffname[i]);
            while ((g = a_ch_next(&q)) != 0) {
                if (g == ' ') { flush_word(); s_space = 1; }
                else push(g, C_ACCENT);
            }
            flush_word();
            s_link = 0; s_linkid = 0;
            {                                     /* the host it comes from, dim */
                char h[64];
                const char *u = s_sniffed[i];
                int n = 0;
                while (*u && *u != ':') u++;
                if (u[0] == ':' && u[1] == '/' && u[2] == '/') u += 3;
                while (*u && *u != '/' && *u != ':' && n < 63) h[n++] = *u++;
                h[n] = 0;
                s_space = 1;
                if (n) { push('(', C_DIM); emit_text(h, C_DIM); push(')', C_DIM); }
            }
        } else {
            for (j = 0; s_sniffed[i][j]; j++) emit((u8)s_sniffed[i][j]);
        }
        flush_word();
        s_link = 0; s_linkid = 0;
        newline(1);
    }
    if (shown && first > 0) { newline(2); move_to_top(first); }
}

/* ---- forms ------------------------------------------------------------- */
#define entity_code html_entity
/* An attribute's value with its entities turned into the characters they
 * stand for, as UTF-8, in place: that is what a form sends back, so it
 * has to be exact.  (It only ever gets shorter.) */
static void decode_entities(char *s)
{
    char *r = s, *w = s;
    while (*r) {
        if (*r == '&') {
            char name[12];
            int n = 0;
            const char *q = r + 1;
            while (n < 11 && *q && *q != ';' && *q != '&' && *q != ' ') name[n++] = *q++;
            name[n] = 0;
            if (*q == ';') {
                u32 c = entity_code(name);
                if (c) { w += put_utf8(w, c); r = (char *)q + 1; continue; }
            }
        }
        *w++ = *r++;
    }
    *w = 0;
}

static int eq_ci(const char *a, const char *b)
{
    while (*a && *b) {
        char x = *a++, y = *b++;
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return 0;
    }
    return *a == *b;
}

static int number(const char *t)
{
    int v = 0;
    while (*t >= '0' && *t <= '9') v = v * 10 + (*t++ - '0');
    return v;
}

/* More room for a box's value: if it is the last thing in the pool it
 * grows where it is; else it moves to the end first, everything after it
 * closing up (the bytes turned round in three passes, so no copy is
 * needed), and whatever points past it moved down to match.  0 if the
 * pool, or FIELD_MAX, is full. */
static __attribute__((noinline)) void flip(char *p, u32 a, u32 b) { while (a + 1 < b) { char t = p[a]; p[a++] = p[--b]; p[b] = t; } }
static __attribute__((noinline)) void moved(u32 *x, u32 a, u32 m, u32 end)
{
    if (*x >= a + m && *x < end) *x -= m;
    else if (*x >= a && *x < a + m) *x += end - a - m;
}
__attribute__((noinline, cold)) void page_cut(Page *pg)
{
    static const char t[] = "That box is full: 512 KB a box, 640 KB a page.";
    u32 i;
    if (!pg->cut) wire("[web] ", t);     /* once a page, for the wire       */
    pg->cut = 1;
    for (i = 0; i < sizeof t; i++) pg->note[i] = t[i];
    pg->note_col = C_ACCENT;
}
int page_field_room(Page *pg, PageField *f, u32 need)
{
    u32 a = f->val, m = f->vcap, end = pg->pool_used, cap = need + 4096;
    int i;
    if (need <= m || f->kind == FK_SELECT) return need <= m;   /* a list's value is its choice's */
    if (need > FIELD_MAX || a + m > end) goto full;
    if (a + m < end) {
        if (end - m + need > PAGE_POOL) goto full;
        flip(pg->pool, a, a + m); flip(pg->pool, a + m, end); flip(pg->pool, a, end);
        for (i = 0; i < pg->nfields; i++) { moved(&pg->fields[i].name, a, m, end); moved(&pg->fields[i].val, a, m, end); }
        for (i = 0; i < pg->nopts; i++) { moved(&pg->opts[i].val, a, m, end); moved(&pg->opts[i].lab, a, m, end); }
        f->val = end - m;
    }
    if (cap > FIELD_MAX) cap = FIELD_MAX;
    if (f->val + cap > PAGE_POOL) cap = PAGE_POOL - f->val;
    if (cap < need) goto full;
    f->vcap = cap;
    pg->pool_used = f->val + cap;
    return 1;
full:
    page_cut(pg);
    return 0;
}

/* A field of the form being read, its name and value into the pool with
 * room for vcap bytes of value.  -1 if there is no form, or no room. */
static int add_field(int kind, const char *val, int vlen, int vcap)
{
    Page *p = s_pg;
    PageField *f;
    int nlen = 0, i;

    if (!p || !p->fields || (s_form < 0 && !s_rerender) || p->nfields >= PAGE_FIELDS) return -1;
    while (s_fname[nlen]) nlen++;
    if (vcap < vlen) vcap = vlen;
    if (p->pool_used + (u32)nlen + (u32)vcap > PAGE_POOL) { page_cut(p); return -1; }
    f = &p->fields[p->nfields];
    f->form = s_form < 0 ? FORM_NONE : (u8)s_form; f->kind = (u8)kind; f->link = 0; f->on = 0;
    f->node = fl_num(s_fl);
    f->opt0 = f->nopt = f->sel = 0;
    f->line = f->col = f->width = 0;
    f->name = p->pool_used; f->nlen = (u32)nlen;
    for (i = 0; i < nlen; i++) p->pool[p->pool_used++] = s_fname[i];
    f->val = p->pool_used; f->vlen = (u32)vlen; f->vcap = (u32)vcap;
    for (i = 0; i < vlen; i++) p->pool[p->pool_used + (u32)i] = val[i];
    p->pool_used += (u32)vcap;
    return p->nfields++;
}

/* A link number for a field, so tab can reach it and enter acts on it. */
static u16 field_link(int fi)
{
    Page *p = s_pg;
    if (p->nlinks >= PAGE_LINKS) return 0;
    p->hat[p->nlinks] = 0;               /* no address: a field */
    p->nlinks++;
    p->link_field[p->nlinks] = (u16)(fi + 1);
    if (p->link_node) p->link_node[p->nlinks] = p->fields[fi].node;
    p->fields[fi].link = (u16)p->nlinks;
    return (u16)p->nlinks;
}

/* Room on this line for n more cells, or a new line. */
static void make_room(int n)
{
    int w = out_width();
    flush_word();
    if (s_col && s_col + 1 + n > w) { out_newline(); s_col = 0; }
    else if (s_col && s_space) { out_char(' ', C_TEXT, 0); s_col++; }
}

/* A box to type into: [________], its value shown in it. */
static void field_box(int fi, int width)
{
    Page *p = s_pg;
    PageField *f = &p->fields[fi];
    u16 id = field_link(fi);
    int w = out_width(), i;

    if (width > w - 4) width = w - 4;
    if (width < 6) width = 6;
    make_room(width + 2);
    out_char('[', C_GREY, id); s_col++;
    f->line = (u16)(p->lines - 1);
    f->col = (u16)p->col;
    f->width = (u16)width;
    for (i = 0; i < width; i++) { out_char('_', C_DIM, id); s_col++; }
    out_char(']', C_GREY, id); s_col++;
    s_space = 1;
    s_newlines = 0;
    page_field_show(p, fi);
}

/* What goes into a box: the tail of the value, as glyphs, then
 * underscores.  A password is stars. */
void page_field_show(Page *pg, int fi)
{
    PageField *f = &pg->fields[fi];
    PageCell *c;
    const u8 *v = (const u8 *)pg->pool + f->val;
    u32 k = 0;
    int n = 0, skip, i, fw = f->width;

    if (!fw || f->col >= pg->width) return;
    if (f->col + fw > pg->width) fw = pg->width - f->col;   /* never past its row */
    c = &pg->cells[f->line * pg->width + f->col];
    if (f->kind == FK_CHECK || f->kind == FK_RADIO) {       /* [x]  (*)      */
        c[0].ch = f->on ? (f->kind == FK_RADIO ? '*' : 'x') : ' ';
        c[0].col = C_BRIGHT;
        return;
    }
    if (f->kind == FK_SELECT) {                              /* [words v]     */
        const PageOption *o = &pg->opts[f->opt0 + f->sel];
        v = (const u8 *)pg->pool + o->lab;
        for (i = 0; i < fw; i++) { c[i].ch = ' '; c[i].col = C_BRIGHT; }
        for (k = 0, i = 0; k < o->llen && i < fw - 2; i++) {
            u32 cp = v[k++];
            if (cp >= 0xC0) {
                int more = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : 1;
                cp &= more == 3 ? 0x07 : more == 2 ? 0x0F : 0x1F;
                while (more-- && k < o->llen) cp = (cp << 6) | (v[k++] & 0x3F);
            }
            c[i].ch = glyph_for(cp);
        }
        c[fw - 1].ch = 'v';
        c[fw - 1].col = C_GREY;
        return;
    }
    for (k = 0; k < f->vlen; k++) if ((v[k] & 0xC0) != 0x80) n++;     /* characters */
    skip = n > fw - 1 ? n - (fw - 1) : 0;                 /* room for the caret */
    for (i = 0; i < fw; i++) { c[i].ch = '_'; c[i].col = C_DIM; }
    for (k = 0, i = 0; k < f->vlen; ) {
        u32 cp = v[k++];
        if (cp >= 0xC0) {
            int more = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : 1;
            cp &= more == 3 ? 0x07 : more == 2 ? 0x0F : 0x1F;
            while (more-- && k < f->vlen) cp = (cp << 6) | (v[k++] & 0x3F);
        }
        if (skip) { skip--; continue; }
        if (i >= fw) break;
        c[i].ch = f->kind == FK_PASSWORD ? '*' : cp == '\n' ? ' ' : glyph_for(cp);
        c[i].col = C_BRIGHT;
        i++;
    }
}

/* [ Send ], a button that sends the form. */
static void submit_button(const char *label)
{
    int fi, i, n = 0;
    u16 id;
    char lab[40];

    decode_entities(s_val);
    for (n = 0; s_val[n]; n++) { }
    fi = add_field(FK_SUBMIT, s_val, n, n);
    if (fi < 0) return;
    id = field_link(fi);
    for (i = 0; label[i] && i < 36; i++) lab[i] = label[i];
    lab[i] = 0;
    make_room(i + 4);
    out_char('[', C_GREY, id); out_char(' ', C_ACCENT, id); s_col += 2;
    for (i = 0; lab[i]; i++) {
        u32 cp = (u8)lab[i];
        if (cp >= 0xC0 && (lab[i + 1] & 0xC0) == 0x80) { cp = ((cp & 0x1F) << 6) | (lab[i + 1] & 0x3F); i++; }
        out_char(glyph_for(cp), C_ACCENT, id); s_col++;
    }
    out_char(' ', C_ACCENT, id); out_char(']', C_GREY, id); s_col += 2;
    s_space = 1;
    s_newlines = 0;
}

/* [x] or (*): a tick box, or one of a set of choices. */
static void tick_box(int fi)
{
    Page *p = s_pg;
    PageField *f = &p->fields[fi];
    u16 id = field_link(fi);
    int radio = f->kind == FK_RADIO;
    make_room(3);
    out_char(radio ? '(' : '[', C_GREY, id); s_col++;
    f->line = (u16)(p->lines - 1);
    f->col = (u16)p->col;
    f->width = 1;
    out_char(' ', C_BRIGHT, id); s_col++;
    out_char(radio ? ')' : ']', C_GREY, id); s_col++;
    s_space = 1;
    s_newlines = 0;
    page_field_show(p, fi);
}

static int same_name(const PageField *a, const PageField *b)
{
    u32 k;
    if (a->form != b->form || a->nlen != b->nlen) return 0;
    for (k = 0; k < a->nlen; k++) if (s_pg->pool[a->name + k] != s_pg->pool[b->name + k]) return 0;
    return 1;
}

/* The end of a choice in a list: words tidied, and its value is its words
 * if it was given none. */
static void option_end(void)
{
    PageOption *o;
    PageField *f;
    if (s_opt < 0) return;
    o = &s_pg->opts[s_opt];
    f = &s_pg->fields[s_select];
    while (o->llen && s_pg->pool[o->lab + o->llen - 1] == ' ') o->llen--;
    if (!s_opt_val) { o->val = o->lab; o->vlen = o->llen; }
    f->nopt = (u16)(s_opt - f->opt0 + 1);
    if (s_opt_sel) f->sel = (u16)(s_opt - f->opt0);
    s_opt = -1;
}

static void option_begin(void)
{
    Page *p = s_pg;
    PageOption *o;
    int n, i;
    if (s_select < 0 || p->nopts >= PAGE_OPTIONS) return;
    decode_entities(s_val);
    for (n = 0; s_val[n]; n++) { }
    if (p->pool_used + (u32)n + OPT_LAB > PAGE_POOL) return;
    o = &p->opts[p->nopts];
    o->val = p->pool_used; o->vlen = s_has_val ? (u32)n : 0;
    for (i = 0; i < (int)o->vlen; i++) p->pool[p->pool_used++] = s_val[i];
    o->lab = p->pool_used; o->llen = 0;
    p->pool_used += OPT_LAB;
    s_opt_val = s_has_val;
    s_opt_sel = s_checked;
    s_opt = p->nopts++;
}

/* </select>: the list drawn as a box showing the choice, [words v]. */
static void select_end(void)
{
    Page *p = s_pg;
    PageField *f;
    int w = 4, i, fi = s_select;
    u16 id;
    option_end();
    s_select = -1;
    if (fi < 0) return;
    f = &p->fields[fi];
    if (!f->nopt) return;
    for (i = 0; i < f->nopt; i++) {
        const PageOption *o = &p->opts[f->opt0 + i];
        u32 k;
        int n = 0;
        for (k = 0; k < o->llen; k++) if ((p->pool[o->lab + k] & 0xC0) != 0x80) n++;
        if (n > w) w = n;
    }
    if (w > 30) w = 30;
    if (w > out_width() - 6) w = out_width() - 6;
    if (w < 1) w = 1;                    /* a narrow table cell: the box still fits in a row */
    f->val = p->opts[f->opt0 + f->sel].val;
    f->vlen = p->opts[f->opt0 + f->sel].vlen;
    id = field_link(fi);
    make_room(w + 4);
    out_char('[', C_GREY, id); s_col++;
    f->line = (u16)(p->lines - 1);
    f->col = (u16)p->col;
    f->width = (u16)(w + 2);
    for (i = 0; i < w + 2; i++) { out_char(' ', C_BRIGHT, id); s_col++; }
    out_char(']', C_GREY, id); s_col++;
    s_space = 1;
    s_newlines = 0;
    page_field_show(p, fi);
}

static void input_tag(void)
{
    int n;
    decode_entities(s_val);
    for (n = 0; s_val[n]; n++) { }
    if ((u32)n >= FIELD_MAX && s_pg) page_cut(s_pg);   /* the value= was longer than a box holds */
    if (eq_ci(s_type, "hidden")) {
        (void)add_field(FK_HIDDEN, s_val, n, n);
    } else if (eq_ci(s_type, "submit") || eq_ci(s_type, "image")) {
        if (s_has_val && s_val[0]) {
            static char lab[40];
            int i;
            for (i = 0; s_val[i] && i < 39; i++) lab[i] = s_val[i];
            lab[i] = 0;
            submit_button(lab);
        } else
            submit_button("Send");
    } else if (eq_ci(s_type, "checkbox") || eq_ci(s_type, "radio")) {
        int radio = eq_ci(s_type, "radio");
        int fi = add_field(radio ? FK_RADIO : FK_CHECK, s_has_val ? s_val : "on", s_has_val ? n : 2, 0);
        if (fi >= 0) {
            PageField *f = &s_pg->fields[fi];
            int i;
            f->on = (u8)s_checked;
            if (radio && f->on)                  /* only one of a set is picked */
                for (i = 0; i < fi; i++)
                    if (s_pg->fields[i].kind == FK_RADIO && same_name(&s_pg->fields[i], f)) {
                        s_pg->fields[i].on = 0;
                        page_field_show(s_pg, i);
                    }
            tick_box(fi);
        }
    } else if (!s_type[0] || eq_ci(s_type, "text") || eq_ci(s_type, "search") ||
               eq_ci(s_type, "email") || eq_ci(s_type, "url") || eq_ci(s_type, "tel") ||
               eq_ci(s_type, "number") || eq_ci(s_type, "password")) {
        int fi = add_field(eq_ci(s_type, "password") ? FK_PASSWORD : FK_TEXT, s_val, n, n + 512);
        int w = s_size[0] ? number(s_size) : 24;
        if (fi >= 0) field_box(fi, w);
    }
    /* Files, and buttons that only do something with JavaScript: not yet. */
}

/* ---- tables ------------------------------------------------------------
 * A table the tree laid out (dom.c) arrives as rows of cells, each with
 * its place and width: <fl-tab>, <fl-tr>, <fl-td tx tw>.  Each cell is
 * read on its own, into a scratch page of its own width at the far end of
 * the page's memory (the page stops short of it while a table is open),
 * so it wraps, links and boxes just as the page does; at the end of the
 * row the cells are put side by side, line by line. */
#define TAB_LINES 160                    /* lines one cell may take          */
#define TAB_CELLS 16
static int s_tab_ok, s_tab_keep, s_tab_used, s_in_cell, s_ntcell;
static PageCell *s_tab_base;
static struct { PageCell *at; int w, x, h, f0, f1; } s_tcell[TAB_CELLS];
static struct { PageCell *cells; int width, lines, col, full, max_lines, scol, indent, newlines, space; } s_tmain;

/* A page that ended (or was stopped) inside a table: the page's own
 * lines and width back, before anything else is drawn.  Left as it was,
 * the next page was drawn into a cell's scratch rows, as wide as the
 * page, and ran off their end. */
static void table_drop(Page *pg)
{
    if (s_in_cell) {
        pg->cells = s_tmain.cells; pg->width = s_tmain.width; pg->lines = s_tmain.lines;
        pg->col = s_tmain.col; pg->full = s_tmain.full; pg->max_lines = s_tmain.max_lines;
    }
    if (s_tab_ok) pg->max_lines = s_tab_keep;
    s_in_cell = s_tab_ok = s_ntcell = s_tab_used = 0;
}

static int cell_line_empty(const PageCell *row, int w)
{
    int i;
    for (i = 0; i < w; i++) if (row[i].ch != ' ' || row[i].link) return 0;
    return 1;
}

static void table_mark(void)
{
    if (!s_pg) { if (!s_h.close) { flush_word(); s_space = 1; } return; }
    if (tag_is("fl-tab")) {
        flush_word();
        if (!s_h.close) {
            newline(1);
            s_tab_ok = !s_in_cell && s_pg->max_lines - s_pg->lines > TAB_LINES + 20;
            if (s_tab_ok) {
                s_tab_keep = s_pg->max_lines;
                s_pg->max_lines -= TAB_LINES;
                s_tab_base = s_pg->cells + s_pg->max_lines * s_pg->width;
            }
        } else {
            if (s_tab_ok) s_pg->max_lines = s_tab_keep;
            s_tab_ok = 0;
            newline(1);
        }
        return;
    }
    if (tag_is("fl-tr")) {
        int r, i, top, H = 0;
        flush_word();
        if (!s_h.close) { newline(1); s_ntcell = 0; s_tab_used = 0; return; }
        if (!s_tab_ok) { newline(1); return; }
        for (i = 0; i < s_ntcell; i++) if (s_tcell[i].h > H) H = s_tcell[i].h;
        if (!H) return;
        top = s_pg->lines - 1;
        for (r = 0; r < H; r++) {
            int L;
            if (r) out_newline();
            if (s_pg->full) break;
            L = s_pg->lines - 1;
            for (i = 0; i < s_ntcell; i++) {
                int k, w = s_tcell[i].w;
                if (r >= s_tcell[i].h) continue;
                for (k = 0; k < w && s_tcell[i].x + k < s_pg->width; k++)
                    s_pg->cells[L * s_pg->width + s_tcell[i].x + k] = s_tcell[i].at[r * w + k];
            }
        }
        for (i = 0; i < s_ntcell; i++) {                 /* boxes move with their cell */
            int f;
            for (f = s_tcell[i].f0; f < s_tcell[i].f1 && f < s_pg->nfields; f++) {
                s_pg->fields[f].line = (u16)(s_pg->fields[f].line + top);
                s_pg->fields[f].col = (u16)(s_pg->fields[f].col + s_tcell[i].x);
            }
        }
        s_col = 1; s_newlines = 0; s_space = 0;
        s_ntcell = 0; s_tab_used = 0;
        return;
    }
    /* fl-td */
    if (!s_h.close) {
        int w = fl_num(s_fltw), x = fl_num(s_fltx);
        flush_word();
        if (!s_tab_ok || s_in_cell || s_ntcell >= TAB_CELLS) { s_space = 1; return; }
        if (x >= s_pg->width) x = s_pg->width - 1;
        if (w < 1) w = 1;
        if (x + w > s_pg->width) w = s_pg->width - x;
        if (s_tab_used + w * TAB_LINES > TAB_LINES * s_pg->width) { s_space = 1; return; }
        s_tmain.cells = s_pg->cells; s_tmain.width = s_pg->width; s_tmain.lines = s_pg->lines;
        s_tmain.col = s_pg->col; s_tmain.full = s_pg->full; s_tmain.max_lines = s_pg->max_lines;
        s_tmain.scol = s_col; s_tmain.indent = s_indent; s_tmain.newlines = s_newlines; s_tmain.space = s_space;
        s_tcell[s_ntcell].at = s_tab_base + s_tab_used;
        s_tcell[s_ntcell].w = w;
        s_tcell[s_ntcell].x = x;
        s_tcell[s_ntcell].f0 = s_pg->nfields;
        s_pg->cells = s_tcell[s_ntcell].at;
        s_pg->width = w;
        s_pg->lines = 0; s_pg->col = 0; s_pg->full = 0; s_pg->max_lines = TAB_LINES;
        out_newline();
        s_col = 0; s_indent = 0; s_newlines = 2; s_space = 0;
        s_in_cell = 1;
    } else if (s_in_cell) {
        int h, w = s_pg->width;
        flush_word();
        h = s_pg->lines;
        while (h > 0 && cell_line_empty(&s_pg->cells[(h - 1) * w], w)) h--;
        s_tcell[s_ntcell].h = h;
        s_tcell[s_ntcell].f1 = s_pg->nfields;
        s_tab_used += w * TAB_LINES;
        s_pg->cells = s_tmain.cells; s_pg->width = s_tmain.width; s_pg->lines = s_tmain.lines;
        s_pg->col = s_tmain.col; s_pg->full = s_tmain.full; s_pg->max_lines = s_tmain.max_lines;
        s_col = s_tmain.scol; s_indent = s_tmain.indent; s_newlines = s_tmain.newlines; s_space = s_tmain.space;
        s_in_cell = 0;
        s_ntcell++;
    }
}

static void tag_ended(void)
{
    static const char *block[] = { "p", "div", "tr", "ul", "ol", "table",
        "section", "article", "header", "footer", "nav", "pre", "blockquote",
        "dt", "dd", "form", "main", "center", "aside", "figure", 0 };
    int i;

    /* Marks from the tree (dom.c): a styled stretch, a block that is
     * indented or aligned, a list item without its bullet, and something
     * a script has made clickable. */
    if (tag_is("fl-s")) {
        if (!s_h.close) {
            if (s_sdepth < 32) { s_sstack[s_sdepth][0] = s_scol; s_sstack[s_sdepth][1] = s_sat; }
            s_sdepth++;
            s_scol = (u8)fl_num(s_flc);
            s_sat = (u8)fl_num(s_fla);
        } else if (s_sdepth > 0) {
            s_sdepth--;
            if (s_sdepth < 32) { s_scol = s_sstack[s_sdepth][0]; s_sat = s_sstack[s_sdepth][1]; }
        }
        return;
    }
    if (tag_is("fl-b")) {
        if (!s_h.close) {
            newline(1);
            if (s_bdepth < 32) {
                s_bstack[s_bdepth].line = s_pg ? s_pg->lines - 1 : 0;
                s_bstack[s_bdepth].align = fl_num(s_flal);
                s_bstack[s_bdepth].indent = s_indent;
            }
            s_bdepth++;
            s_indent += fl_num(s_flin);
            if (s_indent > 24) s_indent = 24;
        } else if (s_bdepth > 0) {
            s_bdepth--;
            newline(1);
            if (s_bdepth < 32) {
                if (s_pg && s_bstack[s_bdepth].align) align_lines(s_bstack[s_bdepth].line, s_pg->lines - 1, s_bstack[s_bdepth].align);
                s_indent = s_bstack[s_bdepth].indent;
            }
        }
        return;
    }
    if (tag_is("fl-li")) { if (!s_h.close) newline(1); return; }
    if (tag_is("fl-tab") || tag_is("fl-tr") || tag_is("fl-td")) { table_mark(); return; }
    if (tag_is("fl-c")) {
        flush_word();
        if (!s_h.close && s_pg) {
            char where[24];
            fmt_str(where, sizeof where, "flopos:node:%s", s_fln);
            for (i = 0; where[i] && i < PAGE_HREF_MAX - 1; i++) s_href[i] = where[i];
            s_href[i] = 0;
            for (i = 0; s_fln[i] && i < 7; i++) s_fl[i] = s_fln[i];
            s_fl[i] = 0;
            s_link = 1; s_linkid = add_link();
        } else { s_link = 0; s_linkid = 0; }
        return;
    }
    if (tag_is("script") || tag_is("style") || tag_is("svg") || tag_is("template")) {
        if (!s_h.close) { html_skip(&s_h); return; }
    }
    if (tag_is("select")) {
        if (!s_h.close) {
            int fi;
            if (s_select != -1) select_end();
            fi = add_field(FK_SELECT, "", 0, 0);
            s_select = fi >= 0 ? fi : -2;
            if (fi >= 0) s_pg->fields[fi].opt0 = (u16)s_pg->nopts;
        } else if (s_select != -1) select_end();
        return;
    }
    if (s_select != -1) {                /* inside a list: only its choices */
        if (tag_is("option")) { option_end(); if (!s_h.close) option_begin(); }
        return;
    }
    if (tag_is("form")) {
        newline(2);
        if (s_h.close) { s_form = -1; return; }
        s_form = -1;
        if (s_pg && s_pg->forms && s_pg->nforms < PAGE_FORMS) {
            PageForm *f = &s_pg->forms[s_pg->nforms];
            int k;
            decode_entities(s_action);
            for (k = 0; s_action[k] && k < PAGE_HREF_MAX - 1; k++) f->action[k] = s_action[k];
            f->action[k] = 0;
            f->post = (u8)(eq_ci(s_method, "post") ? 1 + lower_eq(s_enctype, "multipart/form-data", 19) : 0);   /* 2: multipart */
            f->node = fl_num(s_fl);
            s_form = s_pg->nforms++;
        }
        return;
    }
    if (tag_is("input")) { if (!s_h.close) input_tag(); return; }
    if (tag_is("textarea")) {
        if (!s_h.close) {
            int fi = add_field(FK_AREA, "", 0, 4096);
            s_area_w = s_size[0] ? number(s_size) : 48;
            if (fi >= 0) { newline(1); s_area = fi; s_area_fresh = 1; }
        } else if (s_area >= 0) {
            int fi = s_area;
            s_area = -1;
            field_box(fi, s_area_w);
            newline(1);
        }
        return;
    }
    if (tag_is("button")) {
        /* Its own words are its label: they become the link, in brackets. */
        if (!s_h.close) {
            int n, fi;
            if (eq_ci(s_type, "flopos") && s_pg) {   /* a button a script answers */
                char where[24];
                flush_word();
                fmt_str(where, sizeof where, "flopos:node:%s", s_fl);
                for (n = 0; where[n] && n < PAGE_HREF_MAX - 1; n++) s_href[n] = where[n];
                s_href[n] = 0;
                s_linkid = add_link();
                s_link = 1;
                s_button = -2;
                push('[', C_GREY);
                return;
            }
            if (eq_ci(s_type, "button") || eq_ci(s_type, "reset")) return;
            decode_entities(s_val);
            for (n = 0; s_val[n]; n++) { }
            fi = add_field(FK_SUBMIT, s_val, n, n);
            if (fi < 0) return;
            flush_word();
            s_linkid = field_link(fi);
            s_link = 1;
            s_button = fi;
            push('[', C_GREY);
        } else if (s_button >= 0 || s_button == -2) {
            push(']', C_GREY);
            flush_word();
            s_link = 0;
            s_linkid = 0;
            s_button = -1;
        }
        return;
    }
    if (tag_is("kbd")) { s_kbd = !s_h.close; return; }   /* a key to press: pink */
    if (tag_is("title")) {
        if (s_pg) { s_in_title = !s_h.close; return; }
        newline(2);
        s_bold = !s_h.close;
        if (s_h.close) newline(1);
        return;
    }
    if (s_h.tag[0] == 'h' && s_h.tag[1] >= '1' && s_h.tag[1] <= '6' && !s_h.tag[2]) {
        newline(2);
        s_bold = !s_h.close;
        if (s_h.close) newline(1);
        return;
    }
    /* <meta http-equiv="refresh" content="5; url=...">: chat pages without
     * JavaScript reload themselves this way to show what is new.  Kept for
     * browzer to act on (browzer.c). */
    if (tag_is("meta")) {
        if (s_pg && eq_ci(s_equiv, "refresh") && !s_h.close) {
            const char *c = s_content;
            int secs = 0, k = 0, digits = 0;
            decode_entities(s_content);          /* url=&quot;...&quot; is common */
            while (*c == ' ') c++;
            while (*c >= '0' && *c <= '9') { secs = secs * 10 + (*c++ - '0'); digits++; }
            s_pg->refresh = secs > 0 ? secs : 1;
            for (; *c; c++)
                if ((c[0] | 32) == 'u' && (c[1] | 32) == 'r' && (c[2] | 32) == 'l' && c[3] == '=') {
                    c += 4;
                    while (*c == ' ' || *c == '\'' || *c == '"') c++;
                    while (c[k] && c[k] != '\'' && c[k] != '"' && k < PAGE_HREF_MAX - 1) { s_pg->refresh_url[k] = c[k]; k++; }
                    break;
                }
            s_pg->refresh_url[k] = 0;
            /* At once, to somewhere else: the rest of this page is not
             * worth the wait.  (DuckDuckGo sends 200 KB of scripts after
             * pointing a page without them to its plain version.) */
            if (digits && secs == 0 && k) s_refresh_go = 1;
        }
        return;
    }
    /* A frame: not drawn inside the page, but a link to open it by. */
    if ((tag_is("iframe") || tag_is("frame")) && !s_h.close && s_src[0] && s_pg) {
        int i, last = 0;
        const char *lab = "[a frame: ";
        for (i = 0; s_src[i] && i < PAGE_HREF_MAX - 1; i++) { s_href[i] = s_src[i]; if (s_src[i] == '/' && s_src[i + 1]) last = i + 1; }
        s_href[i] = 0;
        flush_word();
        newline(1);
        s_linkid = add_link();
        if (s_linkid) {
            s_link = 1;
            for (i = 0; lab[i]; i++) emit((u8)lab[i]);
            for (i = last; s_src[i] && s_src[i] != '?' && i < last + 40; i++) emit((u8)s_src[i]);
            emit(']');
            flush_word();
            s_link = 0; s_linkid = 0;
        }
        newline(1);
        return;
    }
    if (tag_is("a")) {
        /* No break at a link's edges: each letter knows its own link, so
         * "(" and the link it opens stay one word and wrap together. */
        if (s_h.close) { s_link = 0; s_linkid = 0; }
        else if (s_href[0]) { s_link = 1; s_linkid = add_link(); }
        return;
    }
    if (tag_is("img")) { image(); return; }
    if (tag_is("hr")) { rule(); return; }
    if (tag_is("br")) { newline(1); s_newlines = 0; return; }
    if (tag_is("li")) {
        if (!s_h.close) { newline(1); emit_text("* ", C_DIM); }
        return;
    }
    for (i = 0; block[i]; i++)
        if (tag_is(block[i])) { newline(2); return; }
}

/* An attribute's name is complete: the ones that matter with no value. */
static void attr_named(void)
{
    if (s_h.aname_len >= (int)sizeof s_h.aname) return;
    s_h.aname[s_h.aname_len] = 0;
    if (eq_ci(s_h.aname, "checked") || eq_ci(s_h.aname, "selected")) s_checked = 1;
}

static void attr_begin_value(void)
{
    /* A name too long to be one of ours is marked by a length of the
     * whole array: its end is the last place, not one past it. */
    s_h.aname[s_h.aname_len < (int)sizeof s_h.aname ? s_h.aname_len : (int)sizeof s_h.aname - 1] = 0;
    s_h.aval = 0;
    if (s_h.aname_len == 4 && s_h.aname[0] == 'h' && s_h.aname[1] == 'r' &&
        s_h.aname[2] == 'e' && s_h.aname[3] == 'f') {
        s_h.aval = s_href; s_h.aval_max = PAGE_HREF_MAX;
    } else if (s_h.aname_len == 3 && s_h.aname[0] == 'a' && s_h.aname[1] == 'l' &&
               s_h.aname[2] == 't') {
        s_h.aval = s_alt; s_h.aval_max = (int)sizeof s_alt;
    } else if (s_h.aname_len == 5 && s_h.aname[0] == 'w' && s_h.aname[1] == 'i' &&
               s_h.aname[2] == 'd' && s_h.aname[3] == 't' && s_h.aname[4] == 'h') {
        s_h.aval = s_wattr; s_h.aval_max = (int)sizeof s_wattr;
    } else if (s_h.aname_len == 6 && s_h.aname[0] == 'h' && s_h.aname[1] == 'e' &&
               s_h.aname[2] == 'i' && s_h.aname[3] == 'g' && s_h.aname[4] == 'h' && s_h.aname[5] == 't') {
        s_h.aval = s_hattr; s_h.aval_max = (int)sizeof s_hattr;
    }
    else if (s_h.aname_len == 5 && eq_ci(s_h.aname, "value")) {
        u32 room = s_pg && s_pg->pool ? PAGE_POOL - s_pg->pool_used : 0;
        s_val = s_val_small; s_h.aval_max = (int)sizeof s_val_small;
        if (room > VAL_GAP + sizeof s_val_small) {   /* long: straight into the pool */
            s_val = s_pg->pool + s_pg->pool_used + VAL_GAP;
            s_h.aval_max = (int)(room - VAL_GAP < FIELD_MAX + 1 ? room - VAL_GAP : FIELD_MAX + 1);
        }
        s_h.aval = s_val;
        s_has_val = 1;
    }
    else {
        static const struct { const char *n; char *buf; int max; } more[] = {
            { "action", s_action, PAGE_HREF_MAX }, { "method", s_method, 8 },
            { "type", s_type, 12 }, { "name", s_fname, 64 },
            { "http-equiv", s_equiv, 16 }, { "content", s_content, (int)sizeof s_content }, { "src", s_src, PAGE_HREF_MAX },
            { "enctype", s_enctype, (int)sizeof s_enctype }, { "size", s_size, 6 }, { "cols", s_size, 6 },
            { "fl", s_fl, 8 }, { "c", s_flc, 6 }, { "a", s_fla, 6 }, { "al", s_flal, 4 },
            { "in", s_flin, 4 }, { "n", s_fln, 8 }, { "tx", s_fltx, 6 }, { "tw", s_fltw, 6 },
        };
        int k, j;
        for (k = 0; k < (int)(sizeof more / sizeof more[0]); k++) {
            for (j = 0; more[k].n[j] && j < s_h.aname_len && more[k].n[j] == s_h.aname[j]; j++) { }
            if (!more[k].n[j] && j == s_h.aname_len) {
                s_h.aval = more[k].buf; s_h.aval_max = more[k].max;
                break;
            }
        }
    }
    s_h.aval_len = 0;
    if (s_h.aval) s_h.aval[0] = 0;
}

static void tag_start(Html *h)
{
    (void)h;
    s_href[0] = 0;
    s_alt[0] = 0;
    s_wattr[0] = s_hattr[0] = 0;
    s_action[0] = s_method[0] = s_type[0] = s_fname[0] = s_size[0] = s_enctype[0] = 0;
    s_val = s_val_small;
    s_val[0] = 0;
    s_has_val = 0;
    s_checked = 0;
    s_equiv[0] = s_content[0] = s_src[0] = 0;
    s_fl[0] = s_flc[0] = s_fla[0] = s_flal[0] = s_flin[0] = s_fln[0] = s_fltx[0] = s_fltw[0] = 0;
}

static void on_attr(Html *h, int valued) { (void)h; attr_named(); if (valued) attr_begin_value(); }
static void on_tag(Html *h) { (void)h; tag_ended(); }
static void on_text(Html *h, u32 c) { (void)h; emit(c); }

/* One byte of the page, as it arrives. */
static void page_byte(u8 b)
{
    if (!s_h.text) { s_h.tag_begin = tag_start; s_h.attr = on_attr; s_h.tag_end = on_tag; s_h.text = on_text; }
    html_byte(&s_h, b);
}

static void filter_reset(int html)
{
    s_sdepth = s_bdepth = s_indent = 0;
    if (s_pg) table_drop(s_pg);
    s_ntcell = s_tab_used = 0;
    s_scol = s_sat = 0;
    s_html = html;
    html_reset(&s_h);
    s_word_len = s_col = s_space = 0;
    s_newlines = 1;
    s_bold = s_link = s_dim = s_in_title = s_kbd = 0;
    s_linkid = 0;
    s_cp_left = 0;
    s_form = s_area = s_button = -1;
}

static void body_byte(u8 b)
{
    if (s_pg) sniff(b);
    if (s_capture) dom_byte(b);
    if (s_html) { page_byte(b); return; }
    if (b == '\n') { flush_word(); out_newline(); s_col = 0; s_newlines = 1; return; }
    if (b == '\r') return;
    if (b == ' ') { flush_word(); s_space = 1; return; }
    if (s_cp_left || b >= 0x80) {            /* decode only, no tags in text */
        if (s_cp_left && (b & 0xC0) == 0x80) {
            s_cp = (s_cp << 6) | (b & 0x3F);
            if (--s_cp_left == 0) emit(s_cp);
            return;
        }
        s_cp_left = 0;
        if (b >= 0xC2 && b <= 0xDF) { s_cp = b & 0x1F; s_cp_left = 1; return; }
        if (b >= 0xE0 && b <= 0xEF) { s_cp = b & 0x0F; s_cp_left = 2; return; }
        emit(b);
        return;
    }
    emit(b);
}

/* ---- for the tree (dom.c) and the scripts (script.c) ----------------------- */
void (*web_page_loaded)(Page *pg, const Url *u);

void web_html_byte(u8 b) { page_byte(b); }
void web_html_flush(void) { flush_word(); }
u32  web_entity(const char *name) { return entity_code(name); }

/* Lines first..last of the page, moved to the middle (1) or the right (2)
 * of the width, the boxes on them too. */
static void align_lines(int first, int last, int how)
{
    int l, w = s_pg->width;
    for (l = first; l <= last && l < s_pg->lines; l++) {
        PageCell *row = &s_pg->cells[l * w];
        int used = w, lead = 0, shift, k;
        while (used > 0 && row[used - 1].ch == ' ' && !row[used - 1].link) used--;
        while (lead < used && row[lead].ch == ' ' && !row[lead].link) lead++;
        if (!used) continue;
        shift = how == 1 ? (w - (used - lead)) / 2 - lead : w - used - 1;
        if (shift <= 0) continue;
        for (k = used - 1; k >= 0; k--) row[k + shift] = row[k];
        for (k = 0; k < shift; k++) { row[k].ch = ' '; row[k].col = C_TEXT; row[k].link = 0; row[k].at = 0; }
        for (k = 0; k < s_pg->nfields; k++) if (s_pg->fields[k].line == l && s_pg->fields[k].width) s_pg->fields[k].col = (u16)(s_pg->fields[k].col + shift);
    }
}

/* The page drawn again, from its tree: what scripts and styles made of
 * it.  What the page is (its address, title, how it came) stays. */
void web_rerender(Page *pg)
{
    static Page keep;
    Page *was = s_pg;
    keep = *pg;
    s_pg = pg;
    s_rerender = 1;
    page_clear(pg);
    filter_reset(1);
    dom_render(pg);
    flush_word();
    s_rerender = 0;
    {
        int i;
        for (i = 0; i < (int)sizeof pg->title; i++) pg->title[i] = keep.title[i];
    }
    pg->status = keep.status; pg->secure = keep.secure; pg->pq = keep.pq;
    pg->checked = keep.checked; pg->untrusted = keep.untrusted; pg->bytes = keep.bytes;
    pg->refresh = keep.refresh;
    {
        int i;
        for (i = 0; i < (int)sizeof pg->url; i++) pg->url[i] = keep.url[i];
        for (i = 0; i < (int)sizeof pg->who; i++) pg->who[i] = keep.who[i];
        for (i = 0; i < (int)sizeof pg->note; i++) pg->note[i] = keep.note[i];
        for (i = 0; i < (int)sizeof pg->refresh_url; i++) pg->refresh_url[i] = keep.refresh_url[i];
    }
    pg->note_col = keep.note_col;
    s_pg = was;
}

/* A page written by FLOPOS itself, through the same reader. */
void http_page_html(const char *html, Page *pg)
{
    Page *keep = s_pg;
    s_pg = pg;
    page_clear(pg);
    filter_reset(1);
    while (*html) page_byte((u8)*html++);
    flush_word();
    s_pg = keep;
}

/* A page's bytes on their way in, from the wire (fetch_once_) or from a
 * tab's store (web_replay): never both at once, so one place for both. */
static u8 s_io[4096];

/* A page drawn again from its bytes as they first came (a tab coming back
 * to the front): no network, no scripts -- unless run says whose page it
 * is (j on a page a form sent for: not asked for again). */
void web_replay(Page *pg, int id, u32 len, int html, const Url *run)
{
    u8 *b = s_io;
    Page *keep = s_pg;
    u32 at = 0, n, i;
    s_pg = pg;
    page_clear(pg);
    s_nsniffed = 0; s_sn_on = 0; s_bare = 0; s_azura = 0; s_rb[0] = 0;
    s_nm_on = 0; s_nm[0] = 0; s_nm_age = 0xFFFFFFFFu;
    filter_reset(html);
    s_capture = html;                    /* its tree too, for its styles */
    if (s_capture) dom_begin();
    while (at < len && (n = A->tabs_read(id, at, b, sizeof s_io)) != 0) {
        for (i = 0; i < n; i++) body_byte(b[i]);
        at += n;
    }
    flush_word();
    if (s_capture) { s_capture = 0; dom_end(); }
    sniff_list();
    s_pg = keep;
    if (html && run) web_page_loaded(pg, run);
    else if (html) script_restyle(pg);
}

/* ---- the request and the answer ------------------------------------------- */
static int lower_eq(const char *a, const char *b, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return 1;
}

/* Esc while loading: this fetch stops, and the page may not start
 * another by itself (browzer asks web_stopped) until the next page.
 * Esc is seen three ways.  The system sees one that waits to be read,
 * whatever it is doing for us -- the network coming up, a name looked
 * up, a handshake's sums, a wait for the server -- gives that up, closes
 * the connection and says "Stopped." (esc_caught); the Esc stays for the
 * main loop.  Between a page's parts, where nothing is asked of the
 * network, web_stopped asks the system whether one waits (a read of no
 * bytes: it takes nothing).  And where keys are read here, between
 * reads of a page as it comes, stop_asked finds it. */
static int s_stopped_by_esc;
int web_live;                            /* a page is coming: its connection is web_live_conn */
int web_stop_said(void)                  /* the last thing asked of the network: Esc stopped it */
{
    const char *y = A->conn_why();
    return y[0] == 'S' && y[1] == 't' && y[2] == 'o' && y[3] == 'p';
}
static int esc_caught(void)
{
    if (web_stop_said()) s_stopped_by_esc = 1;
    return s_stopped_by_esc;
}
int web_stopped(void)
{
    static u8 none;
    if (web_live && !s_stopped_by_esc) (void)A->conn_read(&none, 0, 0);
    return esc_caught();
}
static int stop_asked(void)
{
    if (ui_key() != UK_ESC) return 0;
    s_stopped_by_esc = 1;
    return 1;
}

/* The page comes over plain TCP or over TLS; everything here reads and
 * writes the same way either way. */
static int s_secure;
static int s_status;                     /* the last answer's status       */

int  (*web_media_start)(const char *ctype, const char *url, u32 length, u32 metaint, const char *station);
int  (*web_media_bytes)(const u8 *p, int n);
void (*web_media_end)(int whole);

static u32 number_at(const char *v)
{
    u32 x = 0;
    while (*v == ' ') v++;
    while (*v >= '0' && *v <= '9') x = x * 10 + (u32)(*v++ - '0');
    return x;
}
/* One byte of a response's headers into buf (cap bytes); 1 at the blank
 * line that ends them.  A line too long to keep -- a site's security policy
 * can run to several KB, and browzer has no use for it -- is left out
 * whole, but the end is still found: before, a page with 9 KB of headers
 * (Wikipedia's) filled the buffer, its end was never seen, and the page
 * never came. */
#define HEAD_LINE 5120                   /* a Set-Cookie of 4096 bytes and its attributes */
int head_byte(Head *h, char *buf, int cap, u8 b)
{
    h->last = (h->last << 8) | b;
    if (h->skip) { if (b == '\n') h->skip = 0; }
    else if (h->len >= cap - 1 || h->len - h->line >= HEAD_LINE) { h->len = h->line; h->skip = b != '\n'; }
    else { buf[h->len++] = (char)b; if (b == '\n') h->line = h->len; }
    if (h->last == 0x0D0A0D0Au || (h->last & 0xFFFF) == 0x0A0Au) { buf[h->len] = 0; return 1; }
    return 0;
}

static int conn_write(const u8 *d, int n) { return A->conn_write(d, n); }

/* A wait for the server never shuts Esc out: the system gives the wait
 * up when one is pressed, and a quarter of a second at a time the keys
 * are looked at here too. */
int (*web_meanwhile)(void);              /* browzer.c, while a picture comes: the keys looked at; 1 if Esc was one */
int web_read(u8 *b, int n, int w)
{
    u32 until = A->ms() + (u32)w;
    for (;;) {
        int r;
        if (web_meanwhile && web_meanwhile()) { s_stopped_by_esc = 1; return -1; }
        r = A->conn_read(b, n, w > 250 ? 250 : w);
        if (r != -1) return r;
        if (esc_caught() || (s32)(A->ms() - until) >= 0 || (!web_meanwhile && stop_asked())) return -1;   /* stop_asked drops any other key */
    }
}
static void conn_close(void) { A->conn_close(); }

/* Returns 0 for a page, 1 with moved filled in for a redirect, -1 for a
 * failure that has already been explained. */
/* post: a form's contents to send, or 0 for an ordinary request. */
ConnInfo web_live_conn;

/* How each certificate lately seen was found to still stand
 * (conn_standing), kept by the certificate, so the box (c) can say it for
 * whichever connection it shows: a page's, one still loading, a
 * stream's.  The last four, in 21 bytes: browzer's memory is full to
 * within three kilobytes, and a table of words would have cost it a
 * page. */
static u32 s_stand_key[4];
static u8  s_stand_how[4], s_nstands;

static u32 stand_key(const ConnInfo *c)
{
    const char *part[5] = { c->who, c->site, c->from, c->until, c->key };
    u32 h = 2166136261u;
    int i;
    for (i = 0; i < 5; i++) {
        const char *s = part[i];
        for (; *s; s++) h = (h ^ (u8)*s) * 16777619u;
        h = (h ^ 0xFFu) * 16777619u;
    }
    return h | 1;
}

/* Straight after conn_info, while it is still the open connection. */
static void stand_note(const ConnInfo *c)
{
    u32 k = stand_key(c);
    char words[4];
    int i;
    if (!c->checked) return;
    for (i = 0; i < 4 && s_stand_key[i] != k; i++) ;
    if (i == 4) i = s_nstands++ & 3;
    s_stand_key[i] = k;
    s_stand_how[i] = (u8)A->conn_standing(words, (int)sizeof words);
}

/* The words for this certificate (the system's own, conn_standing), or ""
 * if it is not among them. */
const char *web_stand(const ConnInfo *c)
{
    static const char *const how[] = { "not checked", "a stapled answer", "the authority's list", "the authority, asked",
                                       "remembered", "its authority gives nobody to ask" };
    u32 k = stand_key(c);
    int i;
    for (i = 0; i < 4; i++) if (s_stand_key[i] == k && s_stand_how[i] < 6) return how[s_stand_how[i]];
    return "";
}
int web_raw_id = -1, web_raw_ok, web_raw_html;
u32 web_raw_len;

/* ---- one connection kept ----------------------------------------------
 * A page, its style sheets, its scripts and its pictures mostly come from
 * one site, and every new connection to it is a TCP handshake and, for a
 * secure one, a TLS handshake: seconds of a Pentium's work.  So all of
 * them are asked for in HTTP/1.1, each answer is read to its exact end
 * (its length, or its chunks), and the connection stays open for the next
 * request to the same server: the same name, port and kind (secure or
 * not), so it is the same peer that proved itself when it was opened.
 * Never one opened without its proof ("go there anyway") once that load
 * is over, and never one that carried no cookies for a request that
 * carries them, or the other way round: a server cannot tie the two
 * together by the connection.  A site keeps an idle connection only so
 * long, so one kept longer than 15 seconds is hung up, and one that turns
 * out to be closed when asked is dialled again once.  The kernel holds one
 * open connection at a time: anything else that opens one forgets this one
 * first (web_forget_kept).  It can set one more aside (conn.c): going to
 * another server, the kept one is set aside rather than hung up, and the
 * server asked for is taken back if it was set aside before -- a page's
 * server and its pictures', turn and turn about, with no new call. */
#pragma GCC push_options
#pragma GCC optimize("Os")       /* small over fast: the network is the wait, not this */
#define KEEP_MS 15000
/* The connection last opened here: kept (open) or in use (not). */
static struct { int open; char host[64]; u16 port; u8 secure, bare, loose; u32 at; } s_keep;
static int s_no_reuse;
static u32 s_conns, s_reqs;              /* since the last count went down the wire */

void web_forget_kept(void) { s_keep.open = 0; }

static int loose_for(const char *host) { return web_unchecked[0] && eq_ci(host, web_unchecked); }

int web_conn(const Url *u, int bare, int fresh, void (*say)(const char *t))
{
    int i, same = s_keep.open && !fresh && s_keep.port == u->port && s_keep.secure == u->secure &&
                  s_keep.bare == bare && (!s_keep.loose || loose_for(u->host)) && A->ms() - s_keep.at <= KEEP_MS;
    for (i = 0; same && (u->host[i] || s_keep.host[i]); i++) same = u->host[i] == s_keep.host[i];
    int idle = s_keep.open;
    s_keep.open = 0;                                 /* in use; kept again only if the answer ends cleanly */
    s_reqs++;
    if (same) { A->wire("[web] same connection\n"); return 2; }
    web_check_for(u->host);
    same = A->conn_open(u->host, u->port, u->secure | (bare ? 2 : 0) | (idle ? 4 : 0) | (fresh ? 0 : 8), say);
    if (!same) return 0;
    if (same == 1) s_conns++;
    for (i = 0; u->host[i] && i < 63; i++) s_keep.host[i] = u->host[i];
    s_keep.host[i] = 0;
    s_keep.port = u->port; s_keep.secure = (u8)u->secure; s_keep.bare = (u8)bare; s_keep.loose = (u8)loose_for(u->host);
    return same;
}

void web_conn_done(int keep)
{
    s_keep.open = keep;
    s_keep.at = A->ms();
    if (!keep) A->conn_close();
}

static void tally(void)
{
    char t[64];
    if (!s_reqs) return;
    fmt_str(t, sizeof t, "[web] %u connection%s for %u request%s\n", s_conns, s_conns == 1 ? "" : "s", s_reqs, s_reqs == 1 ? "" : "s");
    A->wire(t);
    s_conns = s_reqs = 0;
}

void web_rest(void)
{
    tally();
    if (s_keep.open && A->ms() - s_keep.at > 8 * KEEP_MS) web_conn_done(0);   /* past the kernel's two minutes */
}

void web_hang_up(void)
{
    tally();
    if (s_keep.open) web_conn_done(0);
}
#pragma GCC pop_options

/* Chunked answers (HTTP/1.1): a size in hex on a line, that many bytes,
 * a line end, again, until a size of 0 and the trailer's blank line.  The
 * payload is moved down in place; how much of it there was. */
int dechunk(Chunk *c, u8 *p, int n)
{
    int i, o = 0;
    for (i = 0; i < n && !c->done; i++) {
        u8 b = p[i];
        switch (c->st) {
        case 0:                                      /* the size */
            if (b >= '0' && b <= '9') c->left = c->left * 16 + (u32)(b - '0');
            else if ((b | 32) >= 'a' && (b | 32) <= 'f') c->left = c->left * 16 + (u32)((b | 32) - 'a' + 10);
            else if (b == '\n') c->st = c->left ? 2 : 4, c->line = 0;
            else c->st = 1;                          /* ; and extensions, or the CR */
            break;
        case 1: if (b == '\n') c->st = c->left ? 2 : 4, c->line = 0; break;
        case 2: {                                    /* the data, as much as is here at once */
            u32 k = (u32)(n - i) < c->left ? (u32)(n - i) : c->left;
            memmove(p + o, p + i, k);
            o += (int)k; i += (int)k - 1; c->left -= k;
            if (!c->left) c->st = 3;
            break;
        }
        case 3: if (b == '\n') c->st = 0, c->left = 0; break;   /* the line end after the data */
        case 4:                                      /* trailer lines, to a blank one */
            if (b == '\n') { if (!c->line) { c->done = 1; c->over = n - i - 1; } c->line = 0; }
            else if (b != '\r') c->line++;
            break;
        }
    }
    return o;
}

u32 web_range_from, web_range_to;
int web_ranges;
char web_jar[JAR_HEADER];

static int fetch_once_(const Url *u, char *moved, int moved_max, const Post *post);
static int fetch_once(const Url *u, char *moved, int moved_max, const Post *post)
{
    int r = fetch_once_(u, moved, moved_max, post);
    if (r == -3) {                                   /* the kept connection had gone: once more, afresh */
        A->wire("[web] the kept connection had closed; dialling again\n");
        s_no_reuse = 1;
        r = fetch_once_(u, moved, moved_max, post);
        s_no_reuse = 0;
    }
    web_live = 0;
    return r;
}
static int fetch_once_(const Url *u, char *moved, int moved_max, const Post *post)
{
    u8 *buf = s_io;
    static char head[16384];
    Head hd = { 0, 0, 0, 0 };
    char req[URL_PATH_MAX + 400];            /* the address, and room for the rest: on the stack, not in the 8 MB */
    char line[96];
    int head_len = 0, in_body = 0, status = 0, n, i, html = 1, counting = 0, media = 0, stopped = 0, whole = 0, asked = 0;
    int reused, chunked = 0, has_len = 0, complete = 0, http11 = 0, says_close = 0, redirecting = 0, sound = 0;
    int part_ok = 0, over = 0;
    char range[48];
    Chunk ck = { 0, 0, 0, 0, 0 };
    u32 clen = 0, metaint = 0;
    char station[96];
    u32 body = 0, said = 0;
    char ctype[48];

    s_stopped_by_esc = 0;
    ctype[0] = 0;
    moved[0] = 0;
    station[0] = 0;

    s_secure = u->secure;
    s_refresh_go = 0;
    s_nsniffed = 0; s_sn_on = 0; s_bare = 0; s_azura = 0; s_rb[0] = 0;
    s_nm_on = 0; s_nm[0] = 0; s_nm_age = 0xFFFFFFFFu;
    if (s_pg) { s_pg->checked = 0; s_pg->untrusted = 0; s_pg->wanted_cert = 0; s_pg->who[0] = 0; }
    if (!s_pg) main_pump(1);
    /* A form goes down a new connection always: one that had closed
     * meanwhile could not be told from one that took the form and broke,
     * and a form is never sent twice. */
    reused = web_conn(u, 0, post || s_no_reuse, tls_note);
    if (!reused) {
        ConnInfo ci;
        A->conn_info(&ci);
        if (s_pg && u->secure) { s_pg->untrusted = ci.untrusted; s_pg->wanted_cert = ci.wanted_cert; }
        esc_caught();
        note(A->conn_why(), C_ACCENT);
        return -1;
    }
    reused = reused == 2;
    A->conn_info(&web_live_conn);
    stand_note(&web_live_conn);
    web_live = 1;
    if (u->secure) {
        ConnInfo ci;
        A->conn_info(&ci);
        if (!s_pg) {
            if (ci.checked)
                fmt_str(line, sizeof line, "encrypted%s, and it is who it says: %s vouches for it",
                        ci.pq ? ", post-quantum" : "", ci.who);
            else
                fmt_str(line, sizeof line, "encrypted%s -- but NOT checked: it could be anybody",
                        ci.pq ? ", post-quantum" : "");
            note(line, ci.checked ? C_DIM : C_ACCENT);
        } else {
            int k;
            s_pg->secure = 1;
            s_pg->conn = ci;
            s_pg->pq = ci.pq;
            s_pg->checked = ci.checked;
            for (k = 0; ci.who[k] && k < (int)sizeof s_pg->who - 1; k++) s_pg->who[k] = ci.who[k];
            s_pg->who[k] = 0;
        }
    }

    if (post)
        fmt_str(req, sizeof req,
                "POST %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: " BROWZER_UA "\r\n"
                "Accept: text/html, text/plain, */*\r\n"
                "Content-Type: %s\r\nContent-Length: %u\r\n"
                "Connection: keep-alive\r\n",
                u->path, u->host, A->os_version(), post->type, post->len);
    else {
        /* A sound file is asked for from its first byte on, as browsers'
         * players ask for one: some servers send recordings only so.  Or
         * the part asked for (web_range_from). */
        sound = sound_file(u->path) || web_range_from || web_range_to;
        if (web_range_to) fmt_str(range, sizeof range, "Range: bytes=%u-%u\r\n", web_range_from, web_range_to);
        else fmt_str(range, sizeof range, "Range: bytes=%u-\r\n", web_range_from);
        fmt_str(req, sizeof req,
                "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: " BROWZER_UA "\r\n"
                "Accept: text/html, text/plain, */*\r\nIcy-MetaData: 1\r\n%sConnection: %s\r\n",
                u->path, u->host, A->os_version(), sound ? range : "",
                sound ? "close" : "keep-alive");
    }
    web_ranges = 0;
    for (n = 0; req[n]; n++) { }
    conn_write((const u8 *)req, n);
    {
        /* Cookies the site gave us before (cookie.c), then the blank line
         * that ends the headers. */
        int cn = cookie_header(u, web_jar, (int)sizeof web_jar);
        if (cn) conn_write((const u8 *)web_jar, cn);
        conn_write((const u8 *)"\r\n", 2);
    }
    if (post) {                                      /* the form itself, made as it goes */
        u32 m = post->part(buf, sizeof s_io, 1);
        while (m) { conn_write(buf, (int)m); m = post->part(buf, sizeof s_io, 0); }
    }
    s_status = 0;

    filter_reset(1);

    for (;;) {
        /* An answer worked out before it is sent -- an AI's, say -- can
         * take a while to begin: a minute for the first byte, then fifteen
         * seconds of silence at most. */
        n = web_read(buf, sizeof s_io, head_len || body ? 15000 : 60000);
        if (n <= 0 && reused && !head_len && !s_stopped_by_esc) { web_conn_done(0); return -3; }   /* it had hung up meanwhile */
        if (n == 0) {                                /* they finished */
            whole = !(chunked || has_len) || complete;
            if (!in_body) note(head_len ? "The server hung up in the middle of hello." : "The server hung up without saying a word.", C_ACCENT);
            break;
        }
        if (n < 0) {
            flush_word();
            if (web_stopped()) { note("Stopped.", C_ACCENT); asked = 1; }
            else if (n == -1) note("It went quiet, so I stopped waiting.", C_ACCENT);
            else {
                fmt_str(line, sizeof line, "Cut off: %s.", A->conn_why());
                note(line, C_ACCENT);
                if (s_pg && s_secure) { ConnInfo ci; A->conn_info(&ci); s_pg->wanted_cert = ci.wanted_cert; }
            }
            break;
        }

        i = 0;
        if (!in_body) {
            for (; i < n; i++) {
                head_len = 1;                            /* headers are coming */
                if (!head_byte(&hd, head, (int)sizeof head, buf[i])) continue;
                {
                char *ln = head, *end;
                in_body = 1;
                i++;

                http11 = lower_eq(head, "HTTP/1.1", 8);
                for (end = ln; *end && *end != ' '; end++) { }   /* HTTP/1.1 */
                while (*end == ' ') end++;
                while (*end >= '0' && *end <= '9') status = status * 10 + (*end++ - '0');
                if (status >= 100 && status < 200 && status != 101) {
                    /* "Go on", "early hints": not the answer, which follows */
                    hd.len = hd.line = hd.skip = 0; hd.last = 0;
                    status = 0; in_body = 0; i--;
                    continue;
                }

                for (ln = head; *ln; ) {
                    for (end = ln; *end && *end != '\n'; end++) { }
                    if (lower_eq(ln, "location:", 9)) {
                        char *v = ln + 9; int k = 0;
                        while (*v == ' ') v++;
                        while (v < end && *v != '\r' && k < moved_max - 1) moved[k++] = *v++;
                        moved[k] = 0;
                    } else if (lower_eq(ln, "set-cookie:", 11)) {
                        cookie_set(u, ln + 11);
                    } else if (lower_eq(ln, "content-length:", 15)) {
                        clen = number_at(ln + 15);
                        has_len = 1;
                    } else if (lower_eq(ln, "transfer-encoding:", 18)) {
                        char *v = ln + 18;
                        while (*v == ' ') v++;
                        chunked = lower_eq(v, "chunked", 7);
                    } else if (lower_eq(ln, "connection:", 11)) {
                        char *v = ln + 11;
                        while (*v == ' ') v++;
                        says_close = lower_eq(v, "close", 5);
                    } else if (lower_eq(ln, "content-range:", 14)) {
                        char *v = ln + 14;     /* bytes FIRST-LAST/ALL: the part asked for, or not */
                        while (*v == ' ') v++;
                        part_ok = lower_eq(v, "bytes ", 6) && number_at(v + 6) == web_range_from;
                    } else if (lower_eq(ln, "icy-metaint:", 12)) {
                        metaint = number_at(ln + 12);
                    } else if (lower_eq(ln, "icy-name:", 9)) {
                        char *v = ln + 9; int k = 0;
                        while (*v == ' ') v++;
                        while (v < end && *v != '\r' && k < (int)sizeof station - 1) station[k++] = *v++;
                        station[k] = 0;
                    } else if (lower_eq(ln, "content-type:", 13)) {
                        char *v = ln + 13; int k = 0;
                        while (*v == ' ') v++;
                        while (v < end && *v != '\r' && *v != ';' && k < 47) ctype[k++] = *v++;
                        ctype[k] = 0;
                    }
                    ln = *end ? end + 1 : end;
                }
                if (chunked) has_len = 0;                /* the chunks say where it ends, not a length */
                if (status == 204 || status == 304 || (has_len && !clen))
                    complete = 1;                        /* no body to wait for */
                if (s_pg) s_pg->status = status;
                s_status = status;
                web_ranges = status == 206 && part_ok;

                if (status >= 300 && status < 400 && moved[0]) {
                    redirecting = 1;                     /* its body is read and dropped, to keep the line */
                    break;
                }
                fmt_str(line, sizeof line, "%u  %s", (u32)status, ctype[0] ? ctype : "(no type given)");
                note(line, status >= 200 && status < 300 ? C_BUSY : C_ACCENT);
                if (!s_pg && status >= 300) {            /* read out into the terminal: what it means, too */
                    char why[128];
                    http_code_line(why, sizeof why, status);
                    note(why, C_ACCENT);
                }

                html = lower_eq(ctype, "text/html", 9) ||
                       lower_eq(ctype, "application/xhtml", 17);
                if (lower_eq(head, "ICY", 3) && !ctype[0])        /* old radio */
                    fmt_str(ctype, sizeof ctype, "audio/mpeg");
                {
                    /* A playlist is often sent as plain text; it is still
                     * for playing, not for reading. */
                    int k = 0, pl;
                    while (u->path[k] && u->path[k] != '?') k++;
                    pl = (k > 4 && lower_eq(u->path + k - 4, ".m3u", 4)) || (k > 4 && lower_eq(u->path + k - 4, ".pls", 4)) ||
                         (k > 5 && lower_eq(u->path + k - 5, ".m3u8", 5));
                    if (pl && s_pg && status >= 200 && status < 300) { html = 0; fmt_str(ctype, sizeof ctype, "audio/x-mpegurl"); }
                }
                if (!html && !lower_eq(ctype, "text/", 5) && ctype[0] && s_pg && web_media_start &&
                    status >= 200 && status < 300) {
                    char where[URL_MAX];
                    url_text(u, where, (int)sizeof where);
                    media = web_media_start(ctype, where, clen, metaint, station);
                }
                if (media) {
                    /* handed on from the next byte */
                } else if (!html && !lower_eq(ctype, "text/", 5) && ctype[0]) {
                    note("Not text, so not shown. Counting the bytes instead.", C_DIM);
                    counting = 1;
                } else {
                    filter_reset(html);
                    /* Any page, a 403 too: a site's "are you human?" page
                     * is one, and its scripts are what j is for. */
                    s_capture = html && s_pg && web_page_loaded;
                    if (s_capture) dom_begin();
                    else if (s_pg) script_none();        /* the last page's scripts: not this one's */
                }
                break;
                }
            }
        }
        if (in_body && i < n && complete) over = 1;      /* bytes after an answer with no body */
        if (in_body && i < n && !complete) {             /* the body: what is left of this read */
            u8 *p = buf + i;
            int m = n - i, k;
            if (chunked) { m = dechunk(&ck, p, m); over = ck.over; }
            else if (has_len && body + (u32)m > clen) { m = (int)(clen - body); over = 1; }
            if (redirecting) body += (u32)m;
            else if (media) { body += (u32)m; if (m && !web_media_bytes(p, m)) stopped = 1; }
            else {
                if (web_raw_id >= 0 && !counting && m > 0 && web_raw_ok) {   /* kept for the tab */
                    if (!web_raw_len) web_raw_html = html;
                    if (A->tabs_write(web_raw_id, web_raw_len, p, (u32)m)) web_raw_len += (u32)m;
                    else web_raw_ok = 0;
                }
                for (k = 0; k < m; k++) { body++; if (!counting) body_byte(p[k]); }
            }
            if ((chunked && ck.done) || (has_len && body >= clen)) complete = 1;
        }
        if (complete) { whole = 1; break; }
        if (redirecting && body > 65536) break;          /* a redirect with a book attached: not kept */

        if (s_pg) {
            s_pg->bytes = body;
            if (body - said >= (media ? 16384u : 2048u) && media != 2) {
                said = body;
                if (clen && media) fmt_str(line, sizeof line, "loading... %u KB of %u KB", body >> 10, clen >> 10);
                else fmt_str(line, sizeof line, "loading... %u bytes", body);
                note(line, C_BUSY);
            }
        }
        if (stopped || s_refresh_go) break;
        if (stop_asked()) {
            flush_word();
            note("Stopped.", C_ACCENT);
            asked = 1;
            break;
        }
        main_pump(0);
    }

    flush_word();
    /* An Esc pressed while it came and not yet seen (a page that came in
     * one read, a redirect): stopped here, before anything follows. */
    if (!asked && web_stopped()) { note("Stopped.", C_ACCENT); asked = 1; }
    /* Ended cleanly, with nothing after its end: the next request to this
     * server uses it.  Anything else, and it is hung up. */
    web_conn_done(complete && http11 && !says_close && !over && !media && !stopped && !asked && !s_refresh_go);
    if (!in_body) return -1;                         /* no answer at all: why is in the note */
    if (asked && redirecting) return -1;
    if (redirecting) return 1;
    if (s_capture) {
        s_capture = 0;
        dom_end();
        if (!asked && !s_refresh_go) web_page_loaded(s_pg, u);
    }
    if (s_pg && !media && !counting && in_body) {
        char t[80];
        if (s_azura && status == 200) azuracast(u);
        if (status == 200) radiobrowser(u);
        sniff_list();
        fmt_str(t, sizeof t, "%u, %u links: ", (u32)status, (u32)s_pg->nlinks);
        wire_line(t, s_pg->title[0] ? s_pg->title : "(no title)");
    }
    if (media) web_media_end(asked ? -1 : whole && !stopped);
    if (!s_pg) {
        if (s_col) term_newline();
        fmt_str(line, sizeof line, "%u bytes.", body);
        note(line, C_DIM);
    } else {
        s_pg->bytes = body;
    }
    return s_pg && s_pg->wanted_cert ? -1 : 0;   /* refused after the handshake: nothing came */
}

/* Fetch url, following redirects, into the terminal (pg 0) or a page.
 * The address it finally came from goes into pg->url, which is what
 * relative links on it are relative to. */
static int get(const char *url, Page *pg, const Post *post)
{
    Url u;
    char moved[URL_PATH_MAX];
    int hops, r;
    Page *keep = s_pg;

    s_pg = pg;
    if (pg) page_clear(pg);
    if (!url_parse(url, &u)) {
        note("That does not read as a web address.", C_ACCENT);
        s_pg = keep;
        return 0;
    }

    if (!pg) term_plain(1);
    for (hops = 0; hops < 5; hops++) {
        if (pg) url_text(&u, pg->url, (int)sizeof pg->url);
        r = fetch_once(&u, moved, sizeof moved, post);
        if (r != 1) {
            if (!pg) term_plain(0);
            s_pg = keep;
            return r == 0;
        }
        if (!pg) {
            term_colour(C_DIM);
            term_print("moved to ");
            term_print(moved);
            term_newline();
        }
        /* After a form, "see over there" means go and look, not send it
         * again -- except 307 and 308, which mean send it there too. */
        if (s_status != 307 && s_status != 308) post = 0;
        {   /* "/x", "x", "//host/x" or a whole address: from where it was said */
            char here[URL_MAX], full[URL_MAX];
            int was_secure = u.secure;
            url_text(&u, here, (int)sizeof here);
            if (!url_resolve(here, moved, full, (int)sizeof full) || !url_parse(full, &u)) break;
            if (post && was_secure && !u.secure) {    /* a form sent encrypted is never sent on in the clear */
                note("It wants the form sent on unencrypted, so it was not.", C_ACCENT);
                if (!pg) term_plain(0);
                s_pg = keep;
                return 0;
            }
        }
        if (pg) page_clear(pg);
    }
    note("It keeps sending me somewhere else. Giving up.", C_ACCENT);
    if (!pg) term_plain(0);
    s_pg = keep;
    return 0;
}

void http_fetch(const char *url) { (void)get(url, 0, 0); }
int  http_page(const char *url, Page *pg) { return get(url, pg, 0); }
int  http_load(const char *url, Page *pg, const Post *post) { return get(url, pg, post); }
