/* ===========================================================================
 * text.c -- a page's text for reflowing.
 *
 * The page's operators are run (content.c) keeping as much of the graphics
 * and text state as places each glyph (ISO 32000-1, 9.3-9.4): the matrices,
 * the font and its size, character and word spacing, horizontal scale and
 * rise.  Each glyph becomes a character with where it starts and ends on
 * the page and how big it is.
 *
 * Then the characters are joined by where they stand: runs along a
 * baseline (spans), cut into blocks by the widest white gaps (columns before
 * rows, the "XY cut"), lines in each block, and paragraphs by the space
 * between lines, a change of size, an indented first line or a short last
 * one.  Repeated headers and footers and bare page numbers are left out;
 * a paragraph clearly bigger than the page's body text is a heading.
 * ===========================================================================
 */
#include "pdfint.h"

typedef struct {
    s32 u0, u1, v, size;          /* along the baseline, across it (down), all 16.16 points */
    u32 uni;
    u16 op;                       /* which showing operator drew it */
    u8  dir, bold;
} Glyph;

typedef struct { u32 first, n; s32 u0, u1, v, size; u8 dir; } Span;
typedef struct { u32 span, n; s32 u0, u1, v, size; u32 block, glyphs; u8 dir, drop; } Line;

typedef struct {
    s64 ctm[6];                   /* 16.16; a move past 32767 too */
    s32 tc, tw, th, tl, ts, fs;
    PdfFont *font;
} Gs;

typedef struct {
    Pdf *p;
    PdfPage pg;
    Glyph *g;
    u32 ng;
    Span *sp;
    u32 nsp;
    Line *ln;
    u32 nln, nblock;
    s32 *key;                     /* for sorting */
    u32 *idx;                     /* spans, in the order read; lines point into it */
    s32 body;                     /* the body text's size */
    int full;
} Ctx;

/* ---- matrices --------------------------------------------------------------------
 * In 64 bits, 16.16: a page drawn far out on a canvas of its own (moved by
 * 500000 points one way and back the other) adds up right.  The four
 * scales are kept to 32 bits, the moves to 2^46. */
static s64 move(s64 x, s64 y, s64 a, s64 c, s64 base) { return pd_move(x, y, (s32)a, (s32)c, base, 1LL << 46); }

static void mul(s64 *r, const s64 *a, const s64 *b)       /* r = a x b */
{
    s64 t[6];
    int k;
    for (k = 0; k < 4; k++) t[k] = pd_fmul((s32)a[k & 2], (s32)b[k & 1]) + pd_fmul((s32)a[(k & 2) + 1], (s32)b[(k & 1) + 2]);
    t[4] = move(a[4], a[5], b[0], b[2], b[4]);
    t[5] = move(a[4], a[5], b[1], b[3], b[5]);
    pd_copy(r, t, sizeof t);
}

static void ident(s64 *m) { m[0] = m[3] = 65536; m[1] = m[2] = m[4] = m[5] = 0; }

static void translate(s64 *m, s64 tx, s64 ty)            /* m = [1 0 0 1 tx ty] x m */
{
    m[4] = move(tx, ty, m[0], m[2], m[4]);
    m[5] = move(tx, ty, m[1], m[3], m[5]);
}

static s32 s32of(s64 v) { return (s32)pd_move(0, 0, 0, 0, v, 0x7FFF0000LL); }

static s32 iabs(s32 v) { return v < 0 ? -v : v; }

static s32 length(s32 x, s32 y)                          /* sqrt(x^2 + y^2), 16.16 */
{
    u64 v = (u64)((s64)x * x + (s64)y * y), r = 0, bit = (u64)1 << 62;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; } else r >>= 1;
        bit >>= 2;
    }
    return (s32)r;
}

/* The next item of an array growing at the top of the text region. */
static void *more(Ctx *c, void *base, u32 n, u32 size)
{
    Region *g = &c->p->r[R_TEXT];
    u8 *at = (u8 *)base + n * size;
    if (at + size > g->hi) { c->full = 1; return 0; }
    g->top = at + size;
    return at;
}

/* ---- collecting the glyphs ------------------------------------------------------------- */
static void add_glyph(Ctx *c, s32 x0, s32 y0, s32 x1, s32 y1, s32 size, u32 uni, u32 op, int bold)
{
    Glyph *g;
    s32 w = c->pg.crop[2] - c->pg.crop[0], h = c->pg.crop[3] - c->pg.crop[1], X0, Y0, X1, Y1, dx, dy;
    int dir;
    /* the page as it is shown: crop box at the origin, turned by /Rotate, y down */
    switch (c->pg.rotate) {
    case 90:  X0 = y0 - c->pg.crop[1]; Y0 = x0 - c->pg.crop[0]; X1 = y1 - c->pg.crop[1]; Y1 = x1 - c->pg.crop[0]; break;
    case 180: X0 = c->pg.crop[2] - x0; Y0 = y0 - c->pg.crop[1]; X1 = c->pg.crop[2] - x1; Y1 = y1 - c->pg.crop[1]; break;
    case 270: X0 = c->pg.crop[3] - y0; Y0 = c->pg.crop[2] - x0; X1 = c->pg.crop[3] - y1; Y1 = c->pg.crop[2] - x1; break;
    default:  X0 = x0 - c->pg.crop[0]; Y0 = c->pg.crop[3] - y0; X1 = x1 - c->pg.crop[0]; Y1 = c->pg.crop[3] - y1; break;
    }
    if (c->pg.rotate == 90 || c->pg.rotate == 270) { s32 t = w; w = h; h = t; }
    /* far off the page: hidden */
    if (X0 < -w / 8 || X0 > w + w / 8 || Y0 < -h / 8 || Y0 > h + h / 8) return;
    dx = X1 - X0; dy = Y1 - Y0;
    dir = iabs(dx) >= iabs(dy) ? (dx >= 0 ? 0 : 2) : (dy > 0 ? 1 : 3);
    if (dx == 0 && dy == 0) dir = 0;
    if (!c->ng) c->g = pd_alloc(c->p, R_TEXT, 0);
    g = more(c, c->g, c->ng, sizeof *g);
    if (!g) return;
    c->ng++;
    switch (dir) {
    case 1:  g->u0 = Y0; g->u1 = Y1; g->v = -X0; break;
    case 2:  g->u0 = -X0; g->u1 = -X1; g->v = -Y0; break;
    case 3:  g->u0 = -Y0; g->u1 = -Y1; g->v = X0; break;
    default: g->u0 = X0; g->u1 = X1; g->v = Y0; break;
    }
    if (g->u1 < g->u0) g->u1 = g->u0;
    g->size = size > 0 ? size : 65536;
    g->uni = uni; g->op = (u16)op; g->dir = (u8)dir; g->bold = (u8)bold;
}

static void show(Ctx *c, Gs *gs, s64 *tm, const u8 *s, u32 n, u32 op)
{
    PdfGlyph pg;
    u32 i = 0, k;
    s64 m[6], trs[6];
    PdfFont *f = gs->font;
    if (!f) return;
    while (pdf_font_next(c->p, f, s, n, &i, &pg)) {
        s32 tx, ty, x0, y0, x1, y1, size, adv;
        int nu = pg.nuni;
        u32 u[6];
        /* the glyph's matrix: [fs*th 0 0 fs 0 rise] x tm x ctm */
        trs[0] = pd_fmul(gs->fs, gs->th); trs[1] = trs[2] = 0; trs[3] = gs->fs; trs[4] = 0; trs[5] = gs->ts;
        mul(m, tm, gs->ctm);
        mul(trs, trs, m);
        if (f->vertical) { tx = 0; ty = -(gs->fs - gs->tc); adv = 0; }
        else {
            adv = pd_fmul(pg.width, gs->fs) + gs->tc + (pg.bytes == 1 && pg.code == 32 ? gs->tw : 0);
            tx = pd_fmul(adv, gs->th); ty = 0;
        }
        x0 = s32of(trs[4]); y0 = s32of(trs[5]);
        size = length(s32of(trs[2]), s32of(trs[3]));
        translate(tm, tx, ty);
        x1 = s32of(move(tx, ty, m[0], m[2], x0));
        y1 = s32of(move(tx, ty, m[1], m[3], y0));
        /* the characters: ligatures spelt out, a no-break space a space */
        for (k = 0; k < (u32)nu; k++) u[k] = pg.uni[k];
        if (nu == 1 && u[0] >= 0xFB00 && u[0] <= 0xFB04) {
            static const char *const lig[5] = { "ff", "fi", "fl", "ffi", "ffl" };
            const char *l = lig[u[0] - 0xFB00];
            for (nu = 0; l[nu]; nu++) u[nu] = (u8)l[nu];
        }
        for (k = 0; k < (u32)nu; k++) {
            u32 ch = u[k];
            s32 sx = (x1 - x0) / nu, sy = (y1 - y0) / nu;
            s32 a0 = x0 + sx * (s32)k, b0 = y0 + sy * (s32)k, a1 = a0 + sx, b1 = b0 + sy;
            if (ch == 0xA0 || ch == 9) ch = ' ';
            if (ch < 32 || (ch >= 0x7F && ch < 0xA0) || ch == 0xFEFF || ch == 0xFFFD) continue;
            add_glyph(c, a0, b0, a1, b1, size, ch, op, f->bold);
        }
    }
}

static void run(Ctx *c, int index)
{
    PdfDraw d;
    PdfOp op;
    Gs gs, stack[32];
    int sp = 0, r;
    s64 tm[6], tlm[6];
    u32 nop = 0;
    Pdf *p = c->p;
    ident(gs.ctm); ident(tm); ident(tlm);
    gs.tc = gs.tw = gs.tl = gs.ts = 0; gs.th = 65536; gs.fs = 65536; gs.font = 0;
    if (!pdf_draw_begin(p, index, &d, PDF_ENTER_FORMS | PD_TEXT)) return;
    pd_page_info(p, index, &c->pg);
    while ((r = pdf_draw_next(&d, &op)) > 0 && !c->full) {
        const char *o = op.op;
        PdfObj *a = op.arg;
        int n = op.nargs;
        s32 v[6];
        int k;
        for (k = 0; k < 6; k++) v[k] = k < n ? pdf_fx(&a[n - 1 - k]) : 0;     /* v[0] the last operand */
        switch (o[0]) {
        case 'q': if (!o[1] && sp < 32) stack[sp++] = gs; break;
        case 'Q': if (!o[1] && sp > 0) gs = stack[--sp]; break;
        case 'c': if (o[1] == 'm' && !o[2] && n >= 6) { s64 m[6]; for (k = 0; k < 6; k++) m[k] = pd_wide(&a[n - 6 + k]); mul(gs.ctm, m, gs.ctm); } break;
        case 'B': if (o[1] == 'T' && !o[2]) { ident(tm); ident(tlm); } break;
        case 'T':
            switch (o[1]) {
            case 'c': if (n) gs.tc = v[0]; break;
            case 'w': if (n) gs.tw = v[0]; break;
            case 'z': if (n) gs.th = v[0] / 100; break;
            case 'L': if (n) gs.tl = v[0]; break;
            case 's': if (n) gs.ts = v[0]; break;
            case 'f': if (n >= 2) { gs.fs = v[0]; gs.font = op.font; } break;
            case 'd': case 'D':
                if (n >= 2) { if (o[1] == 'D') gs.tl = -v[0]; translate(tlm, pd_wide(&a[n - 2]), pd_wide(&a[n - 1])); pd_copy(tm, tlm, sizeof tm); }
                break;
            case 'm':
                if (n >= 6) { for (k = 0; k < 6; k++) tlm[k] = pd_wide(&a[n - 6 + k]); pd_copy(tm, tlm, sizeof tm); }
                break;
            case '*': translate(tlm, 0, -gs.tl); pd_copy(tm, tlm, sizeof tm); break;
            case 'j':
                if (n && a[n - 1].type == PDF_STRING) show(c, &gs, tm, a[n - 1].v.str, a[n - 1].n, ++nop);
                break;
            case 'J':
                if (n && a[n - 1].type == PDF_ARRAY) {
                    PdfObj *arr = &a[n - 1];
                    u32 i;
                    nop++;
                    for (i = 0; i < arr->n; i++) {
                        PdfObj *e = &arr->v.a[i];
                        if (e->type == PDF_STRING) show(c, &gs, tm, e->v.str, e->n, nop);
                        else if (e->type == PDF_INT || e->type == PDF_REAL) {
                            s32 adj = -pd_fmul(pdf_fx(e) / 1000, gs.fs);
                            if (gs.font && gs.font->vertical) translate(tm, 0, adj);
                            else translate(tm, pd_fmul(adj, gs.th), 0);
                        }
                    }
                }
                break;
            }
            break;
        case '\'': case '"':
            if (o[0] == '"' && n >= 3) { gs.tw = v[2]; gs.tc = v[1]; }
            translate(tlm, 0, -gs.tl); pd_copy(tm, tlm, sizeof tm);
            if (n && a[n - 1].type == PDF_STRING) show(c, &gs, tm, a[n - 1].v.str, a[n - 1].n, ++nop);
            break;
        }
    }
}

/* ---- sorting ------------------------------------------------------------------------- */
static void sort_by(u32 *idx, u32 n, const s32 *key)
{
    u32 gap, i, j;
    for (gap = n / 2; gap; gap = gap == 2 ? 1 : gap * 5 / 11)
        for (i = gap; i < n; i++) {
            u32 t = idx[i];
            for (j = i; j >= gap && key[idx[j - gap]] > key[t]; j -= gap) idx[j] = idx[j - gap];
            idx[j] = t;
        }
}

/* ---- spans: glyphs along one baseline, in the order drawn -------------------------------- */
static void spans(Ctx *c)
{
    u32 i;
    Span *s = 0;
    c->sp = 0; c->nsp = 0;
    for (i = 0; i < c->ng; i++) {
        Glyph *g = &c->g[i];
        s32 em = g->size, gap;
        int same = 0;
        if (s && g->dir == s->dir) {
            gap = g->u0 - s->u1;
            same = iabs(g->v - s->v) < em * 3 / 10 && gap > -em * 6 / 10
                   && gap < (g->op == c->g[s->first + s->n - 1].op ? em * 3 : em);
        }
        if (!same) {
            Span *ns;
            if (!c->nsp) c->sp = pd_alloc(c->p, R_TEXT, 0);
            ns = more(c, c->sp, c->nsp, sizeof *ns);
            if (!ns) return;
            c->nsp++;
            s = ns;
            s->first = i; s->n = 0; s->u0 = g->u0; s->u1 = g->u1; s->v = g->v; s->size = g->size; s->dir = g->dir;
        }
        s->n++;
        if (g->u0 < s->u0) s->u0 = g->u0;
        if (g->u1 > s->u1) s->u1 = g->u1;
        if (g->size > s->size) s->size = g->size;
    }
}

/* ---- the cut ---------------------------------------------------------------------------- */
static s32 top(const Span *s) { return s->v - s->size * 6 / 10; }
static s32 bottom(const Span *s) { return s->v + s->size / 10; }

static void leaf(Ctx *c, u32 *idx, u32 n, u32 block)
{
    u32 i, j, k;
    for (i = 0; i < n; i++) c->key[idx[i]] = c->sp[idx[i]].v;
    sort_by(idx, n, c->key);
    for (i = 0; i < n; i = j) {
        Line *l;
        s32 v = c->sp[idx[i]].v, sz = c->sp[idx[i]].size;
        for (j = i + 1; j < n && c->sp[idx[j]].v - v < sz / 2; j++) { }
        /* the line's spans, left to right, in place in idx */
        for (k = i; k < j; k++) c->key[idx[k]] = c->sp[idx[k]].u0;
        sort_by(idx + i, j - i, c->key);
        if (!c->nln) c->ln = pd_alloc(c->p, R_TEXT, 0);
        l = more(c, c->ln, c->nln, sizeof *l);
        if (!l) return;
        c->nln++;
        l->span = (u32)(idx + i - c->idx); l->n = j - i;
        l->u0 = 0x7FFFFFFF; l->u1 = -0x7FFFFFFF; l->v = v; l->size = 0; l->block = block; l->glyphs = 0;
        l->dir = c->sp[idx[i]].dir; l->drop = 0;
        for (k = i; k < j; k++) {
            Span *s = &c->sp[idx[k]];
            if (s->u0 < l->u0) l->u0 = s->u0;
            if (s->u1 > l->u1) l->u1 = s->u1;
            if (s->size > l->size) l->size = s->size;
            l->glyphs += s->n;
        }
    }
}

static void cut(Ctx *c, u32 *idx, u32 n, u32 block, int depth)
{
    u32 i, at = 0;
    s32 em = 0, best = 0, reach, lo, right;
    if (!n || c->full) return;
    if (n == 1 || depth > 200) { leaf(c, idx, n, block); return; }
    for (i = 0; i < n; i++) em += c->sp[idx[i]].size / (s32)n;
    if (em < 65536) em = 65536;
    /* a column gap first: white from top to bottom, a column's width each side */
    for (i = 0; i < n; i++) c->key[idx[i]] = c->sp[idx[i]].u0;
    sort_by(idx, n, c->key);
    lo = c->sp[idx[0]].u0;
    reach = right = c->sp[idx[0]].u1;
    for (i = 1; i < n; i++) if (c->sp[idx[i]].u1 > right) right = c->sp[idx[i]].u1;
    for (i = 1; i < n; i++) {
        Span *s = &c->sp[idx[i]];
        s32 gap = s->u0 - reach;
        if (gap > best && gap >= em && reach - lo >= em * 5 / 2 && right - s->u0 >= em * 5 / 2) { best = gap; at = i; }
        if (s->u1 > reach) reach = s->u1;
    }
    if (best) {                                  /* sorted by u0: the left side comes first */
        cut(c, idx, at, ++c->nblock, depth + 1);
        cut(c, idx + at, n - at, ++c->nblock, depth + 1);
        return;
    }
    /* else the widest gap between rows */
    for (i = 0; i < n; i++) c->key[idx[i]] = top(&c->sp[idx[i]]);
    sort_by(idx, n, c->key);
    reach = bottom(&c->sp[idx[0]]);
    for (i = 1; i < n; i++) {
        Span *s = &c->sp[idx[i]];
        s32 gap = top(s) - reach;
        if (gap > best) { best = gap; at = i; }
        if (bottom(s) > reach) reach = bottom(s);
    }
    if (!best) { leaf(c, idx, n, block); return; }
    cut(c, idx, at, block, depth + 1);
    cut(c, idx + at, n - at, block, depth + 1);
}

/* ---- headers and footers --------------------------------------------------------------- */
static u32 *line_spans(Ctx *c, const Line *l) { return c->idx + l->span; }

static u32 line_hash(Ctx *c, const Line *l, int *numeric)
{
    u32 h = 2166136261u, k, i, letters = 0, *sp = line_spans(c, l);
    for (k = 0; k < l->n; k++) {
        Span *s = &c->sp[sp[k]];
        for (i = 0; i < s->n; i++) {
            u32 u = c->g[s->first + i].uni;
            if (u == ' ') continue;
            if (u >= '0' && u <= '9') u = '#';
            else if (!(u == '-' || u == '.' || u == '/' || u == 0x2013 || u == 0x2014 || u == '(' || u == ')' ||
                       u == 'i' || u == 'v' || u == 'x' || u == 'I' || u == 'V' || u == 'X')) letters++;
            h = (h ^ u) * 16777619u;
        }
    }
    *numeric = letters == 0;
    return h;
}

/* Lines near the top or bottom: a bare page number goes; so does a line
 * seen in the same place on a page read before. */
static void headers(Ctx *c)
{
    Pdf *p = c->p;
    s32 h = c->pg.rotate == 90 || c->pg.rotate == 270 ? c->pg.crop[2] - c->pg.crop[0] : c->pg.crop[3] - c->pg.crop[1];
    u32 i, seen[8], nseen = 0;
    int k, have = p->nhf < NHF ? p->nhf : NHF, numeric;
    for (i = 0; i < c->nln; i++) {
        Line *l = &c->ln[i];
        u32 hh;
        if (l->dir || (l->v > h / 12 && l->v < h - h / 12) || l->glyphs > 150) continue;
        hh = line_hash(c, l, &numeric);
        if (numeric) { l->drop = 1; continue; }
        for (k = 0; k < have; k++) if (p->hf[k] == hh) l->drop = 1;
        if (nseen < 8) seen[nseen++] = hh;
    }
    for (i = 0; i < nseen; i++) p->hf[p->nhf++ % NHF] = seen[i];
    if (p->nhf > 1000000) p->nhf = NHF;
}

/* ---- writing it out --------------------------------------------------------------------- */
typedef struct { char *out; u32 at, cap, last, before; } Out;

static void put(Out *o, u32 u)
{
    if (u == ' ' && (o->last == ' ' || o->last == '\n')) return;
    if (o->at + 5 > o->cap) return;
    o->at = pd_utf8(o->out, o->at, o->cap, u);
    o->before = o->last; o->last = u;
}

static int rtl(u32 u) { return (u >= 0x590 && u < 0x900) || (u >= 0xFB1D && u < 0xFE00) || (u >= 0xFE70 && u < 0xFF00); }
static int letter(u32 u) { return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= 0xC0 && u < 0x2000 && !rtl(u)); }
static int lower(u32 u) { return (u >= 'a' && u <= 'z') || (u >= 0xDF && u <= 0xFF && u != 0xF7); }

static void flip(u32 *b, u32 x, u32 y) { while (x + 1 < y) { u32 t = b[x]; b[x] = b[y - 1]; b[y - 1] = t; x++; y--; } }

/* A line's characters into buf, spaces where the gaps are; how many. *bold
 * is cleared if any of them is not bold. */
static u32 line_chars(Ctx *c, const Line *l, u32 *buf, u32 max, int *bold)
{
    u32 k, i, n = 0, *sp = line_spans(c, l), r = 0, w = 0, a, b;
    Glyph *prev = 0;
    for (k = 0; k < l->n; k++) {
        Span *s = &c->sp[sp[k]];
        for (i = 0; i < s->n && n + 1 < max; i++) {
            Glyph *g = &c->g[s->first + i];
            if (prev) {
                s32 gap = g->u0 - prev->u1, em = g->size > prev->size ? g->size : prev->size;
                if (g->uni == prev->uni && g->uni != ' ' && iabs(g->u0 - prev->u0) < em / 8) continue;   /* drawn twice, for bold */
                if (gap > em * 15 / 100 && n && buf[n - 1] != ' ' && g->uni != ' ') buf[n++] = ' ';
            }
            prev = g;
            if (g->uni == ' ') { if (n && buf[n - 1] != ' ') buf[n++] = ' '; continue; }
            if (!g->bold) *bold = 0;
            buf[n++] = g->uni;
        }
    }
    while (n && buf[n - 1] == ' ') n--;
    /* right to left: drawn as seen, written as read */
    for (i = 0; i < n; i++) { if (rtl(buf[i])) r++; else if (letter(buf[i])) w++; }
    if (r > w) {
        flip(buf, 0, n);
        for (a = 0; a < n; a = b) {              /* runs of digits and Latin turned back */
            if (rtl(buf[a]) || buf[a] == ' ') { b = a + 1; continue; }
            for (b = a; b < n && !rtl(buf[b]); b++) { }
            while (b > a && buf[b - 1] == ' ') b--;
            flip(buf, a, b);
            if (b == a) b++;
        }
    }
    return n;
}

static s32 body_size(Ctx *c)
{
    /* the size most of the page's characters have, to half a point */
    u32 hist[128], i, best = 0;
    for (i = 0; i < 128; i++) hist[i] = 0;
    for (i = 0; i < c->ng; i++) { u32 b = (u32)c->g[i].size >> 15; if (b < 128) hist[b]++; }
    for (i = 1; i < 128; i++) if (hist[i] > hist[best]) best = i;
    return (s32)(best << 15) + (1 << 14);
}

int pdf_page_text(Pdf *p, int index, char *out, u32 cap, PdfPara *para, int maxpara)
{
    Ctx c;
    Out o;
    u32 i, *buf, start = 0, npara = 0, glyphs = 0, plines = 0, k, n;
    s32 right[64], lead = 0;
    u32 sizesum = 0;                   /* sixteenths of a point, times characters */
    int bold = 1;
    Line *prev = 0;
    p->textlen = 0;
    if (index < 0 || (u32)index >= p->npages) return -PDF_ERANGE;
    if (cap < 8 || maxpara <= 0) return 0;
    out[0] = 0;
    p->r[R_TEXT].top = p->r[R_TEXT].lo;
    if (p->r[R_CACHE].top > p->r[R_TEXT].lo) pd_flush(p);   /* a drawing had the text's room */
    p->r[R_CACHE].hi = p->r[R_TEXT].lo;
    p->err = 0;
    c.p = p; c.g = 0; c.ng = 0; c.nsp = 0; c.nln = 0; c.nblock = 0; c.full = 0; c.ln = 0;
    run(&c, index);
    if (!c.ng) return p->err == PDF_EMEMORY || p->cut ? -PDF_EMEMORY : 0;
    c.full = 0;
    spans(&c);
    c.key = pd_alloc(p, R_TEXT, c.nsp * 4 + 4);
    c.idx = pd_alloc(p, R_TEXT, c.nsp * 4 + 4);
    buf = pd_alloc(p, R_TEXT, 4096 * 4);
    if (!c.key || !c.idx || !buf) return -PDF_EMEMORY;
    /* each direction on its own, the most used first */
    {
        u32 cnt[4] = { 0, 0, 0, 0 }, d, order[4] = { 0, 1, 2, 3 }, m = 0, best = 0;
        for (i = 0; i < c.nsp; i++) cnt[c.sp[i].dir] += c.sp[i].n;
        for (d = 1; d < 4; d++) if (cnt[d] > cnt[best]) best = d;
        order[0] = best; order[best] = 0;
        for (k = 0; k < 4; k++) {
            u32 first = m;
            for (i = 0; i < c.nsp; i++) if (c.sp[i].dir == order[k]) c.idx[m++] = i;
            cut(&c, c.idx + first, m - first, ++c.nblock, 0);
        }
    }
    c.body = body_size(&c);
    headers(&c);
    for (i = 0; i < 64; i++) right[i] = -0x7FFFFFFF;
    for (i = 0; i < c.nln; i++) if (c.ln[i].u1 > right[c.ln[i].block & 63]) right[c.ln[i].block & 63] = c.ln[i].u1;
    o.out = out; o.at = 0; o.cap = cap; o.last = '\n'; o.before = '\n';
    for (i = 0; i <= c.nln; i++) {
        Line *l = i < c.nln ? &c.ln[i] : 0;
        int brk = 0;
        if (l && l->drop) continue;
        if (!l || !prev) brk = 1;
        else {
            s32 gap = l->v - prev->v, em = l->size > prev->size ? l->size : prev->size;
            s32 small = l->size < prev->size ? l->size : prev->size;
            if (l->block != prev->block || l->dir != prev->dir || gap <= 0) brk = 1;
            else if (plines >= 2 && lead > 0 && gap > lead + lead / 4 + em / 10) brk = 1;   /* more space than the leading */
            else if (plines < 2 && gap > em * 2) brk = 1;
            else if (small + small / 5 < em) brk = 1;                                       /* the size changes */
            else if (l->u0 - prev->u0 > em && i + 1 < c.nln && c.ln[i + 1].block == l->block
                     && iabs(c.ln[i + 1].u0 - prev->u0) < em / 2) brk = 1;                   /* an indented first line */
            else if (prev->u1 < right[prev->block & 63] - em * 4
                     && (o.last == '.' || o.last == '!' || o.last == '?' || o.last == ':' || o.last == 0x201D)) brk = 1;   /* a short last line */
            if (!brk) lead = plines == 1 ? gap : (lead + gap) / 2;
        }
        if (brk && prev) {
            while (o.at > start && out[o.at - 1] == ' ') o.at--;
            if (o.at > start) {
                s32 sz = glyphs ? (s32)(sizesum / glyphs) << 12 : c.body;
                if (npara < (u32)maxpara) {
                    PdfPara *pp = &para[npara++];
                    pp->off = start; pp->len = o.at - start; pp->spare = 0;
                    pp->size = (u8)((sz + 32768) >> 16 > 255 ? 255 : (sz + 32768) >> 16);
                    pp->heading = sz > c.body + c.body / 2 ? 2 : sz > c.body + c.body * 3 / 20 ? 1
                                : bold && plines == 1 && pp->len < 100 && o.last != '.' && o.last != ',' ? 1 : 0;
                } else para[npara - 1].len = o.at - para[npara - 1].off;     /* no room for more: the last runs on */
                if (o.at + 1 < cap) out[o.at++] = '\n';
                o.last = '\n';
                start = o.at;
            }
            plines = 0; lead = 0; sizesum = 0; glyphs = 0; bold = 1;
        }
        if (!l) break;
        n = line_chars(&c, l, buf, 4096, &bold);
        if (plines && n) {
            /* joining onto the line before: a hyphen at a word's end goes */
            if ((o.last == '-' || o.last == 0xAD) && letter(o.before) && lower(buf[0])) {
                u32 q = o.at - 1;
                while (q > start && ((u8)out[q] & 0xC0) == 0x80) q--;
                o.at = q; o.last = o.before;
            } else put(&o, ' ');
        }
        for (k = 0; k < n; k++) if (buf[k] != 0xAD || k + 1 == n) put(&o, buf[k]);
        sizesum += (u32)(l->size >> 12) * l->glyphs;
        glyphs += l->glyphs;
        plines++;
        prev = l;
    }
    if (o.at < cap) out[o.at] = 0;
    p->textlen = o.at;
    return (int)npara;
}

u32 pdf_text_len(Pdf *p) { return p->textlen; }
