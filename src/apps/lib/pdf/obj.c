/* ===========================================================================
 * obj.c -- a PDF file's objects: reading the file through a few cached
 * blocks, the lexer and parser (ISO 32000-1, 7.2-7.3), the cross-reference
 * tables and streams with their incremental updates (7.5), object streams
 * (7.5.7), a scan that rebuilds the index when it is broken, and the page
 * tree (7.7.3).
 *
 * Memory is the app's one block cut in four regions, each filled upwards:
 * what lasts as long as the file (the index, fonts), the object cache
 * (swept between pages when it is half full), an operator's operands, and
 * the page's text while it is laid out.
 * ===========================================================================
 */
#include "pdfint.h"

/* ---- small things the C library would have given ------------------------ */
int pd_streq(const char *a, const char *b)
{
    while (*a && *a == *b) a++, b++;
    return *a == *b;
}

u32 pd_strlen(const char *s) { u32 n = 0; while (s[n]) n++; return n; }

void pd_copy(void *d, const void *s, u32 n)
{
    u8 *a = d; const u8 *b = s;
    if (a < b) while (n--) *a++ = *b++;
    else { a += n; b += n; while (n--) *--a = *--b; }
}

s32 pd_fmul(s32 a, s32 b) { return (s32)(((s64)a * b) >> 16); }

/* base + x a + y c, kept within +-lim: a matrix's move, x and y 16.16 of
 * any size (pd_wide), a and c its scales. */
static s64 wm(s64 x, s32 a) { return (x >> 16) * a + (((x & 0xFFFF) * a) >> 16); }
s64 pd_move(s64 x, s64 y, s32 a, s32 c, s64 base, s64 lim)
{
    s64 v = wm(x, a) + wm(y, c) + base;
    return v > lim ? lim : v < -lim ? -lim : v;
}

/* ---- memory --------------------------------------------------------------- */
void *pd_alloc(Pdf *p, int r, u32 n)
{
    Region *g = &p->r[r];
    u8 *m = g->top + ((PD_AL - ((unsigned long)g->top & (PD_AL - 1))) & (PD_AL - 1));
    if (m > g->hi || n > (u32)(g->hi - m) || pd_round(n) > (u32)(g->hi - m)) { p->err = PDF_EMEMORY; return 0; }
    g->top = m + pd_round(n);
    return m;
}

static void *zalloc(Pdf *p, int r, u32 n)
{
    u8 *m = pd_alloc(p, r, n);
    if (m) { u32 i; for (i = 0; i < n; i++) m[i] = 0; }
    return m;
}

void pd_flush(Pdf *p)
{
    u32 i;
    p->r[R_CACHE].top = p->r[R_CACHE].lo;
    for (i = 0; i < HASHN; i++) p->hash[i] = 0;
    for (i = 0; i < NOBJS; i++) p->os[i].num = 0;
    p->pagefonts = 0;
}

/* What was loaded from mark up given back: the objects, object streams and
 * fonts found there forgotten, the cache's top back at mark. */
void pd_release(Pdf *p, u8 *mark)
{
    Hent **h;
    struct PdfFont **f;
    u32 k;
    if (p->r[R_CACHE].top <= mark || mark < p->r[R_CACHE].lo) return;
    for (k = 0; k < HASHN; k++)
        for (h = &p->hash[k]; *h;)
            if ((u8 *)*h >= mark || (u8 *)(*h)->o >= mark) *h = (*h)->next; else h = &(*h)->next;
    for (k = 0; k < NOBJS; k++)
        if (p->os[k].data >= mark || (u8 *)p->os[k].offs >= mark) p->os[k].num = 0;
    for (f = &p->pagefonts; *f;) if ((u8 *)*f >= mark) *f = (*f)->next; else f = &(*f)->next;
    p->r[R_CACHE].top = mark;
}

void pd_maybe_flush(Pdf *p)
{
    Region *g = &p->r[R_CACHE];
    if ((u32)(g->top - g->lo) > (u32)(g->hi - g->lo) / 2) pd_flush(p);
}

/* ---- the file, through the block cache ----------------------------------- */
int pd_read(Pdf *p, u32 off, u8 *buf, u32 n)
{
    u32 got = 0;
    while (n) {
        u32 base = off & ~(u32)(BLKSZ - 1), i, best = 0, k, have;
        if (off >= p->io.size) break;
        for (i = 0; i < NBLK; i++) if (p->blkuse[i] && p->blkoff[i] == base) break;
        if (i == NBLK) {
            for (i = 1; i < NBLK; i++) if (p->blkuse[i] < p->blkuse[best]) best = i;
            i = best;
            k = p->io.size - base < BLKSZ ? p->io.size - base : BLKSZ;
            {
                int r = p->io.read(p->io.ctx, base, p->blk + i * BLKSZ, k);
                p->blklen[i] = r < 0 ? 0 : (u32)r > k ? k : (u32)r;
            }
            p->blkoff[i] = base;
        }
        p->blkuse[i] = ++p->tick;
        if (off - base >= p->blklen[i]) break;
        have = p->blklen[i] - (off - base);
        if (have > n) have = n;
        pd_copy(buf + got, p->blk + i * BLKSZ + (off - base), have);
        got += have; off += have; n -= have;
    }
    return (int)got;
}

/* ---- the lexer ------------------------------------------------------------ */
static int lx_fill(Lex *l)
{
    int n;
    if (!l->file || l->pos >= l->limit) return 0;
    n = pd_read(l->p, l->pos, l->buf, sizeof l->buf);
    if (n <= 0) return 0;
    l->s = l->buf; l->e = l->buf + n; l->pos += (u32)n;
    return 1;
}

static inline int lx_peek(Lex *l) { return l->s < l->e || lx_fill(l) ? *l->s : -1; }
static inline int lx_get(Lex *l) { return l->s < l->e || lx_fill(l) ? *l->s++ : -1; }
int lx_byte(Lex *l) { return lx_get(l); }

void lx_mem(Lex *l, Pdf *p, const u8 *s, u32 n)
{
    l->p = p; l->s = l->base = s; l->e = s + n; l->file = 0; l->npend = 0; l->depth = 0; l->wi = 0;
}

static void lx_file(Lex *l, Pdf *p, u32 off)
{
    l->p = p; l->s = l->e = l->base = l->buf; l->pos = off; l->limit = p->io.size;
    l->file = 1; l->npend = 0; l->depth = 0; l->wi = 0;
}

static u32 lx_tell(Lex *l)
{
    return l->file ? l->pos - (u32)(l->e - l->s) : (u32)(l->s - l->base);
}

/* 1 white space, 2 a delimiter */
static int cls(int c)
{
    switch (c) {
    case 0: case 9: case 10: case 12: case 13: case 32: return 1;
    case '(': case ')': case '<': case '>': case '[': case ']':
    case '{': case '}': case '/': case '%': return 2;
    }
    return c < 0 ? 1 : 0;
}

static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c |= 32;
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* Room at the top of the parse's region for something of unknown length. */
static u8 *grow(Pdf *p, u32 *cap)
{
    Region *g = &p->r[p->where];
    *cap = (u32)(g->hi - g->top);
    return g->top;
}

static void grown(Pdf *p, u32 n) { Region *g = &p->r[p->where]; g->top += pd_round(n); }

static void lit_string(Lex *l, PdfObj *o)
{
    u32 cap, n = 0;
    u8 *d = grow(l->p, &cap);
    int depth = 1, c;
    if (cap) cap--;
    while ((c = lx_get(l)) >= 0) {
        if (c == '(') depth++;
        else if (c == ')') { if (!--depth) break; }
        else if (c == '\r') { if (lx_peek(l) == '\n') lx_get(l); c = '\n'; }
        else if (c == '\\') {
            c = lx_get(l);
            switch (c) {
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case '\r': if (lx_peek(l) == '\n') lx_get(l);   /* fall through */
            case '\n': continue;
            case -1: goto done;
            default:
                if (c >= '0' && c <= '7') {
                    int v = c - '0', k;
                    for (k = 0; k < 2 && lx_peek(l) >= '0' && lx_peek(l) <= '7'; k++) v = v * 8 + lx_get(l) - '0';
                    c = v & 255;
                }
            }
        }
        if (n < cap) d[n++] = (u8)c;
    }
done:
    o->type = PDF_STRING; o->flags = 0; o->n = n; o->v.str = d;
    if (cap) { d[n] = 0; grown(l->p, n + 1); }
    else { o->type = PDF_NULL; l->p->err = PDF_EMEMORY; }
}

static void hex_string(Lex *l, PdfObj *o)
{
    u32 cap, n = 0;
    u8 *d = grow(l->p, &cap);
    int c, hi = -1;
    if (cap) cap--;
    while ((c = lx_get(l)) >= 0 && c != '>') {
        int v = hexval(c);
        if (v < 0) continue;
        if (hi < 0) hi = v;
        else { if (n < cap) d[n++] = (u8)(hi << 4 | v); hi = -1; }
    }
    if (hi >= 0 && n < cap) d[n++] = (u8)(hi << 4);
    o->type = PDF_STRING; o->flags = 1; o->n = n; o->v.str = d;
    if (cap) { d[n] = 0; grown(l->p, n + 1); }
    else { o->type = PDF_NULL; l->p->err = PDF_EMEMORY; }
}

static void name(Lex *l, PdfObj *o)
{
    char b[128];
    u32 n = 0;
    int c;
    char *d;
    while (!cls(c = lx_peek(l))) {
        lx_get(l);
        if (c == '#' && hexval(lx_peek(l)) >= 0) {
            int h = hexval(lx_get(l)), k = hexval(lx_peek(l));
            if (k >= 0) { lx_get(l); c = h << 4 | k; } else c = h;
            if (!c) continue;
        }
        if (n < sizeof b - 1) b[n++] = (char)c;
    }
    d = pd_alloc(l->p, l->p->where, n + 1);
    if (!d) { o->type = PDF_NULL; return; }
    pd_copy(d, b, n); d[n] = 0;
    o->type = PDF_NAME; o->n = n; o->v.name = d;
}

static void number(Lex *l, int c, PdfObj *o)
{
    s32 ip;
    u32 u = 0;                           /* the whole part, to 4 GB less a byte: */
    int neg = 0, real = 0, nd = 0, any = 0, k;   /* offsets in files over 2 GB */
    u8 dig[9];
    for (;;) {
        if (c >= '0' && c <= '9') {
            any = 1;
            if (!real) u = u < 429496729 || (u == 429496729 && c <= '5') ? u * 10 + (u32)(c - '0') : 0xFFFFFFFF;
            else if (nd < 9) dig[nd++] = (u8)(c - '0');
        } else if (c == '.') real = 1;
        else if (c == '-' && !any && !real) neg = !neg;
        /* anything else in a number ("1.2.3", "5-") is passed over */
        if (cls(lx_peek(l))) break;
        c = lx_get(l);
    }
    ip = u > 0x7FFFFFFF ? 0x7FFFFFFF : (s32)u;
    if (!real) { o->type = PDF_INT; o->v.i = neg ? -ip : ip; o->x = neg ? 0 : u; return; }
    {
        u32 f = 0;
        for (k = nd - 1; k >= 0; k--) f = (f + ((u32)dig[k] << 16)) / 10;
        o->x = u; o->gen = (u16)f; o->flags = (u8)neg;   /* pd_wide's, past 32767 too */
        if (ip > 32767) f = 0x7FFFFFFF;
        else f += (u32)ip << 16;
        o->type = PDF_REAL; o->v.fx = neg ? -(s32)f : (s32)f;
    }
}

/* A number as 16.16 in 64 bits: a page drawn far out on a canvas of its
 * own (translated by 500000 points and back) needs more than pdf_fx's 32767. */
s64 pd_wide(const PdfObj *o)
{
    s64 v;
    if (!o) return 0;
    if (o->type == PDF_INT) return (s64)o->v.i * 65536;
    if (o->type != PDF_REAL) return 0;
    v = (s64)o->x * 65536 + o->gen;
    return o->flags ? -v : v;
}

/* One token: an object that is not a container, or an operator. */
static int token(Lex *l, PdfObj *o)
{
    int c;
    if (l->npend) { *o = l->pend[--l->npend]; return 1; }
    for (;;) {
        c = lx_get(l);
        if (c < 0) return 0;
        if (c == '%') { while ((c = lx_get(l)) >= 0 && c != '\n' && c != '\r') { } continue; }
        if (!cls(c) || c >= '(') break;
        if (c == 0 || c == 9 || c == 10 || c == 12 || c == 13 || c == 32) continue;
        break;
    }
    o->flags = 0; o->gen = 0; o->n = 0; o->x = 0;
    if (c == '(') { lit_string(l, o); return 1; }
    if (c == '/') { name(l, o); return 1; }
    if (c == '<') {
        if (lx_peek(l) == '<') { lx_get(l); o->type = PDF_OP; o->v.name = "<<"; return 1; }
        hex_string(l, o);
        return 1;
    }
    if (c == '>') {
        if (lx_peek(l) == '>') lx_get(l);
        o->type = PDF_OP; o->v.name = ">>"; return 1;
    }
    if ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.') { number(l, c, o); return 1; }
    {
        char *w = l->word[l->wi++ & 3];
        u32 n = 0;
        w[n++] = (char)c;
        if (c != '[' && c != ']' && c != '{' && c != '}' && c != ')')
            while (!cls(lx_peek(l))) { c = lx_get(l); if (n < 15) w[n++] = (char)c; }
        w[n] = 0;
        if (pd_streq(w, "true") || pd_streq(w, "false")) { o->type = PDF_BOOL; o->v.i = w[0] == 't'; return 1; }
        if (pd_streq(w, "null")) { o->type = PDF_NULL; return 1; }
        o->type = PDF_OP; o->v.name = w;
        return 1;
    }
}

static void push_back(Lex *l, const PdfObj *o) { if (l->npend < 2) l->pend[l->npend++] = *o; }

static int isop(const PdfObj *o, const char *w) { return o->type == PDF_OP && pd_streq(o->v.name, w); }

/* Items pushed on the shared stack since base, made into an array of their own. */
static PdfObj *gather(Pdf *p, u32 base)
{
    u32 n = p->sp - base;
    PdfObj *a = pd_alloc(p, p->where, n * sizeof(PdfObj) + 1);
    if (a) pd_copy(a, p->stack + base, n * sizeof(PdfObj));
    p->sp = base;
    return a;
}

int lx_object(Lex *l, PdfObj *o, int content)
{
    Pdf *p = l->p;
    if (!token(l, o)) return 0;
    if (o->type == PDF_INT && !content) {
        PdfObj g, r;
        if (token(l, &g)) {
            if (g.type == PDF_INT && token(l, &r)) {
                if (isop(&r, "R") && o->v.i >= 0) {
                    o->type = PDF_REF; o->n = (u32)o->v.i; o->gen = (u16)g.v.i;
                    return 1;
                }
                push_back(l, &r);
            }
            push_back(l, &g);
        }
        return 1;
    }
    if (o->type != PDF_OP || l->depth >= 32) return 1;
    if (isop(o, "[") || isop(o, "<<")) {
        int dict = o->v.name[0] == '<';
        u32 base = p->sp;
        PdfObj it;
        l->depth++;
        while (lx_object(l, &it, content)) {
            if (it.type == PDF_OP) {
                if (isop(&it, dict ? ">>" : "]")) break;
                if (isop(&it, dict ? "]" : ">>")) continue;      /* stray: passed over */
                push_back(l, &it);                               /* endobj, stream, an operator */
                break;
            }
            if (dict && !((p->sp - base) & 1) && it.type != PDF_NAME) continue;   /* a key that is not a name */
            if (p->sp < STACKN) p->stack[p->sp++] = it;
        }
        l->depth--;
        if (dict && ((p->sp - base) & 1)) p->sp--;               /* a key with no value */
        o->n = (p->sp - base) >> dict;
        o->type = dict ? PDF_DICT : PDF_ARRAY;
        o->v.a = gather(p, base);
        if (!o->v.a) { o->n = 0; o->type = PDF_NULL; }
    }
    return 1;
}

/* ---- looking at objects ------------------------------------------------------ */
PdfObj *pd_dict(PdfObj *o)
{
    if (!o) return 0;
    if (o->type == PDF_STREAM) return o->v.a;
    return o->type == PDF_DICT ? o : 0;
}

PdfObj *pd_rawget(PdfObj *d, const char *key)
{
    u32 i;
    d = pd_dict(d);
    if (!d) return 0;
    for (i = 0; i < d->n; i++)
        if (pd_streq(d->v.a[2 * i].v.name, key)) return &d->v.a[2 * i + 1];
    return 0;
}

PdfObj *pdf_resolve(Pdf *p, PdfObj *o)
{
    int k;
    for (k = 0; o && o->type == PDF_REF && k < 8; k++) o = pdf_load(p, o->n);
    if (o && (o->type == PDF_REF || o->type == PDF_NULL)) return 0;
    return o;
}

PdfObj *pdf_get(Pdf *p, PdfObj *d, const char *key) { return pdf_resolve(p, pd_rawget(d, key)); }

PdfObj *pdf_at(Pdf *p, PdfObj *a, u32 i)
{
    return a && a->type == PDF_ARRAY && i < a->n ? pdf_resolve(p, &a->v.a[i]) : 0;
}

int pdf_isname(const PdfObj *o, const char *n) { return o && o->type == PDF_NAME && pd_streq(o->v.name, n); }

s32 pdf_fx(const PdfObj *o)
{
    if (!o) return 0;
    if (o->type == PDF_REAL) return o->v.fx;
    if (o->type != PDF_INT) return 0;
    if (o->v.i > 32767) return 0x7FFFFFFF;
    if (o->v.i < -32767) return -0x7FFFFFFF;
    return o->v.i * 65536;
}

s32 pdf_int(const PdfObj *o)
{
    if (!o) return 0;
    if (o->type == PDF_INT) return o->v.i;
    if (o->type == PDF_REAL) return (o->v.fx + 0x8000) >> 16;
    return 0;
}

PdfObj *pdf_trailer(Pdf *p) { return p->trailer; }

/* ---- the index ------------------------------------------------------------------ */
/* type 0: room made for entries up to num only (a section's size, known
 * before its entries: the index is not made again and again as it grows) */
static void xset(Pdf *p, u32 num, int type, u32 off, u32 gen, int force)
{
    if (num >= p->nx) {
        u32 cap = p->nx * 2 > num + 1 ? p->nx * 2 : num + 64, i;
        XEnt *x;
        if (num > p->io.size || num >= 0x800000) return;
        if (cap - 1 > p->io.size) cap = p->io.size + 1;
        x = pd_alloc(p, R_PERM, cap * sizeof(XEnt));
        if (!x) { p->err = 0; return; }
        for (i = 0; i < cap; i++) { if (i < p->nx) x[i] = p->xref[i]; else x[i].type = 0; }
        p->xref = x; p->nx = cap;
    }
    if (!type || (p->xref[num].type && !force)) return;
    p->xref[num].type = (u8)type; p->xref[num].off = off; p->xref[num].gen = (u16)gen;
}

static u32 be(const u8 *b, u32 w)
{
    u32 v = 0;
    while (w--) v = v << 8 | *b++;
    return v;
}

static PdfObj *load_at(Pdf *p, u32 off, u32 num, int check);

/* An object copied whole into the region that lasts (the trailer). */
static int deep(Pdf *p, PdfObj *d, const PdfObj *s, int depth)
{
    u32 n, i;
    *d = *s;
    switch (s->type) {
    case PDF_NAME: case PDF_STRING:
        d->v.str = pd_alloc(p, R_PERM, s->n + 1);
        if (!d->v.str) return 0;
        pd_copy(d->v.str, s->v.str, s->n + 1);
        return 1;
    case PDF_ARRAY: case PDF_DICT: case PDF_STREAM:
        n = s->type == PDF_STREAM ? 1 : s->type == PDF_DICT ? 2 * s->n : s->n;
        if (depth > 6) { d->type = PDF_NULL; return 1; }
        d->v.a = pd_alloc(p, R_PERM, n * sizeof(PdfObj) + 1);
        if (!d->v.a) return 0;
        for (i = 0; i < n; i++) if (!deep(p, &d->v.a[i], &s->v.a[i], depth + 1)) return 0;
        return 1;
    }
    return 1;
}

/* A trailer: the first becomes the file's; an older (or a repaired) one
 * fills in what the newer lacks. */
static void take_trailer(Pdf *p, PdfObj *dict)
{
    static const char *const keep[] = { "Root", "Info", "Encrypt", "ID" };
    int i;
    if (!p->trailer) {
        PdfObj *c = pd_alloc(p, R_PERM, sizeof *c);
        if (c && deep(p, c, dict, 0)) p->trailer = c;
        return;
    }
    for (i = 0; i < 4; i++) if (!pd_rawget(p->trailer, keep[i]) && pd_rawget(dict, keep[i])) {
        PdfObj *t = p->trailer, *a = pd_alloc(p, R_PERM, (t->n + 1) * 2 * sizeof(PdfObj));
        if (!a) return;
        pd_copy(a, t->v.a, t->n * 2 * sizeof(PdfObj));
        a[2 * t->n].type = PDF_NAME; a[2 * t->n].v.name = keep[i]; a[2 * t->n].n = pd_strlen(keep[i]);
        if (!deep(p, &a[2 * t->n + 1], pd_rawget(dict, keep[i]), 0)) return;
        t->v.a = a; t->n++;
    }
}

/* One section of the index, at off, and the ones before it. */
static int read_xref(Pdf *p, u32 off, int depth, u32 *seen)
{
    Lex l;
    PdfObj t, tr, *dict;
    int i;
    if (depth >= 32 || off >= p->io.size) return 0;
    for (i = 0; i < depth; i++) if (seen[i] == off) return 1;
    seen[depth] = off;
    lx_file(&l, p, off);
    if (!token(&l, &t)) return 0;
    if (isop(&t, "xref")) {
        for (;;) {
            PdfObj a, b, c;
            u32 k, start;
            if (!token(&l, &a)) return 0;
            if (isop(&a, "trailer")) break;
            if (a.type != PDF_INT || !token(&l, &b) || b.type != PDF_INT || a.v.i < 0 || b.v.i < 0) return 0;
            start = (u32)a.v.i;
            if (b.v.i) xset(p, start + (u32)b.v.i - 1, 0, 0, 0, 0);
            for (k = 0; k < (u32)b.v.i; k++) {
                if (!token(&l, &a)) return 0;
                if (isop(&a, "trailer")) goto trailer;          /* fewer entries than it said */
                if (!token(&l, &c) || !token(&l, &t)) return 0;
                if (a.type != PDF_INT || c.type != PDF_INT || t.type != PDF_OP) return 0;
                if (t.v.name[0] == 'n' && a.x) xset(p, start + k, 1, a.x, (u32)c.v.i, 0);
            }
        }
    trailer:
        if (!lx_object(&l, &tr, 0) || tr.type != PDF_DICT) return 0;
        dict = &tr;
    } else {
        PdfObj *s, *w, *ix;
        u32 wid[3], len, step, at = 0, k, sz;
        u8 *d;
        if (t.type != PDF_INT) return 0;
        s = load_at(p, off, (u32)t.v.i, 0);
        if (!s || s->type != PDF_STREAM || !pdf_isname(pdf_get(p, s, "Type"), "XRef")) return 0;
        dict = s->v.a;
        w = pdf_get(p, s, "W"); ix = pdf_get(p, s, "Index");
        sz = (u32)pdf_int(pdf_get(p, s, "Size"));
        d = pdf_stream(p, s, &len, 0);
        if (!d || !w || w->type != PDF_ARRAY || w->n < 3) return 0;
        for (k = 0; k < 3; k++) { wid[k] = (u32)pdf_int(&w->v.a[k]); if (wid[k] > 4) return 0; }
        step = wid[0] + wid[1] + wid[2];
        if (!step) return 0;
        if (ix && (ix->type != PDF_ARRAY || ix->n < 2)) ix = 0;
        if (sz) xset(p, sz - 1, 0, 0, 0, 0);
        for (k = 0; ix ? k + 1 < ix->n : k == 0; k += 2) {
            u32 first = ix ? (u32)pdf_int(&ix->v.a[k]) : 0, cnt = ix ? (u32)pdf_int(&ix->v.a[k + 1]) : sz, j;
            for (j = 0; j < cnt && at + step <= len; j++, at += step) {
                u32 ty = wid[0] ? be(d + at, wid[0]) : 1, f2 = be(d + at + wid[0], wid[1]),
                    f3 = be(d + at + wid[0] + wid[1], wid[2]);
                if ((ty == 1 && f2) || ty == 2) xset(p, first + j, (int)ty, f2, f3, 0);
            }
        }
    }
    take_trailer(p, dict);
    {
        PdfObj *x = pd_rawget(dict, "XRefStm"), *prev = pd_rawget(dict, "Prev");
        u32 xo = x && x->type == PDF_INT ? x->x : 0;
        if (xo) read_xref(p, xo, depth + 1, seen);
        if (prev && prev->type == PDF_INT && prev->v.i >= 0) read_xref(p, prev->x, depth + 1, seen);
    }
    return 1;
}

/* ---- loading objects ------------------------------------------------------------ */
static void decrypt_strings(Pdf *p, PdfObj *o, u32 num, u16 gen, int depth)
{
    u32 i, n;
    if (o->type == PDF_STRING) {
        o->n = pd_decrypt(p, num, gen, o->v.str, o->n, 0);
        if (o->v.str) o->v.str[o->n] = 0;
        return;
    }
    if (depth > 16 || (o->type != PDF_ARRAY && o->type != PDF_DICT && o->type != PDF_STREAM)) return;
    n = o->type == PDF_STREAM ? 1 : o->type == PDF_DICT ? 2 * o->n : o->n;
    for (i = 0; i < n; i++) decrypt_strings(p, &o->v.a[i], num, gen, depth + 1);
}

static PdfObj *load_at(Pdf *p, u32 off, u32 num, int check)
{
    Lex l;
    PdfObj a, b, c, *o;
    int w = p->where;
    lx_file(&l, p, off);
    if (!token(&l, &a) || !token(&l, &b) || !token(&l, &c) || a.type != PDF_INT || b.type != PDF_INT || !isop(&c, "obj"))
        return 0;
    if (check && (u32)a.v.i != num) return 0;
    o = pd_alloc(p, R_CACHE, sizeof *o);
    if (!o) return 0;
    p->where = R_CACHE;
    if (!lx_object(&l, o, 0) || o->type == PDF_OP || o->type == PDF_REF) o->type = PDF_NULL;
    if (o->type == PDF_DICT && token(&l, &c) && isop(&c, "stream")) {
        PdfObj *d = pd_alloc(p, R_CACHE, sizeof *d);
        int ch;
        if (d) {
            while ((ch = lx_peek(&l)) == ' ' || ch == '\t') lx_get(&l);
            if (lx_peek(&l) == '\r') lx_get(&l);
            if (lx_peek(&l) == '\n') lx_get(&l);
            *d = *o;
            o->type = PDF_STREAM; o->v.a = d; o->x = lx_tell(&l);
            o->n = (u32)a.v.i; o->gen = (u16)b.v.i;
        }
    }
    if (p->cstr && (u32)a.v.i != p->encnum) decrypt_strings(p, o, (u32)a.v.i, (u16)b.v.i, 0);
    p->where = w;
    return o;
}

static ObjStm *objstm(Pdf *p, u32 snum)
{
    ObjStm *s;
    PdfObj *st, o;
    Lex l;
    u32 i, len, *offs;
    s32 n, first;
    u8 *d;
    for (i = 0; i < NOBJS; i++) if (p->os[i].num == snum && snum) return &p->os[i];
    st = pdf_load(p, snum);
    if (!st || st->type != PDF_STREAM) return 0;
    n = pdf_int(pdf_get(p, st, "N")); first = pdf_int(pdf_get(p, st, "First"));
    d = pdf_stream(p, st, &len, 0);
    if (!d || n <= 0 || first < 0 || (u32)first > len || (u32)n > len) return 0;
    offs = pd_alloc(p, R_CACHE, (u32)n * 8);
    if (!offs) return 0;
    lx_mem(&l, p, d, (u32)first);
    for (i = 0; i < 2 * (u32)n; i++) offs[i] = lx_object(&l, &o, 1) && o.type == PDF_INT && o.v.i >= 0 ? (u32)o.v.i : 0xFFFFFFFF;
    s = &p->os[p->os_next++ % NOBJS];
    s->offs = offs; s->num = snum; s->n = (u32)n; s->first = (u32)first; s->len = len; s->data = d;
    return s;
}

static PdfObj *load_objstm(Pdf *p, u32 snum, u32 idx, u32 num)
{
    ObjStm *s = objstm(p, snum);
    PdfObj *o;
    Lex l;
    u32 off, i;
    int w = p->where;
    if (!s) return 0;
    if (idx >= s->n || s->offs[2 * idx] != num) {
        for (i = 0; i < s->n && s->offs[2 * i] != num; i++) { }
        if (i == s->n) return 0;
        idx = i;
    }
    off = s->offs[2 * idx + 1];
    if (off > s->len - s->first) return 0;
    o = pd_alloc(p, R_CACHE, sizeof *o);
    if (!o) return 0;
    p->where = R_CACHE;
    lx_mem(&l, p, s->data + s->first + off, s->len - s->first - off);
    if (!lx_object(&l, o, 0) || o->type == PDF_OP || o->type == PDF_REF) o->type = PDF_NULL;
    p->where = w;
    return o;
}

static void repair(Pdf *p);

static void remember(Pdf *p, u32 num, PdfObj *o)
{
    Hent *h = pd_alloc(p, R_CACHE, sizeof *h);
    if (h) { h->num = num; h->o = o; h->next = p->hash[num & (HASHN - 1)]; p->hash[num & (HASHN - 1)] = h; }
}

PdfObj *pdf_load(Pdf *p, u32 num)
{
    Hent *h;
    PdfObj *o = 0;
    XEnt x;
    if (num >= p->nx || !p->xref[num].type || p->depth > 8) return 0;
    for (h = p->hash[num & (HASHN - 1)]; h; h = h->next) if (h->num == num) return h->o;
    x = p->xref[num];
    p->depth++;
    if (x.type == 1) {
        o = load_at(p, x.off, num, 1);
        if (!o && !p->repaired && p->err != PDF_EMEMORY) {
            repair(p);
            p->depth--;
            return pdf_load(p, num);
        }
    } else if (x.off != num) o = load_objstm(p, x.off, x.gen, num);
    p->depth--;
    if (o) remember(p, num, o);
    return o;
}

/* ---- rebuilding a broken index ---------------------------------------------------- */
static int digit(int c) { return c >= '0' && c <= '9'; }

static int setup_crypt(Pdf *p);

static void forget(Pdf *p, u8 *mark)
{
    u32 k;
    p->r[R_CACHE].top = mark;
    for (k = 0; k < HASHN; k++) p->hash[k] = 0;
    for (k = 0; k < NOBJS; k++) p->os[k].num = 0;
}

static void repair(Pdf *p)
{
    u8 buf[BLKSZ + 32];
    u32 carry = 0, base = 0, i, trail[8], ntrail = 0, pass;
    p->repaired = 1;
    for (i = 0; i < p->nx; i++) p->xref[i].type = 0;
    forget(p, p->r[R_CACHE].top);       /* what the old index loaded may be wrong */
    /* every "N G obj"; the last of each number wins, as in an update */
    for (;;) {
        int n = pd_read(p, base + carry, buf + carry, BLKSZ);
        u32 end = carry + (u32)(n > 0 ? n : 0), lim = n > 0 ? end - 3 : end;
        if (end < 4) break;
        for (i = 1; i + 3 <= lim; i++) {
            if (buf[i] == 'o' && buf[i + 1] == 'b' && buf[i + 2] == 'j' && (i + 3 >= end || cls(buf[i + 3]))) {
                s32 j = (s32)i - 1, e;
                u32 v = 0, m = 1;
                if (cls(buf[j]) != 1) continue;
                while (j >= 0 && cls(buf[j]) == 1) j--;
                if (j < 0 || !digit(buf[j])) continue;
                while (j >= 0 && digit(buf[j])) j--;
                if (j < 0 || cls(buf[j]) != 1) continue;
                while (j >= 0 && cls(buf[j]) == 1) j--;
                if (j < 0 || !digit(buf[j])) continue;
                e = j;
                while (j >= 0 && digit(buf[j]) && e - j < 9) { v += (u32)(buf[j] - '0') * m; m *= 10; j--; }
                if (j >= 0 && cls(buf[j]) == 0) continue;
                xset(p, v, 1, base + (u32)(j + 1), 0, 1);
            } else if (buf[i] == 't' && i + 7 <= end && buf[i + 1] == 'r' && buf[i + 2] == 'a' && buf[i + 3] == 'i'
                       && buf[i + 4] == 'l' && buf[i + 5] == 'e' && buf[i + 6] == 'r') {
                if (ntrail == 8) { for (i = 1; i < 8; i++) trail[i - 1] = trail[i]; ntrail--; i = 0; continue; }
                trail[ntrail++] = base + i + 7;
            }
        }
        if (n <= 0) break;
        carry = end > 24 ? 24 : end;          /* a number can stand across the boundary */
        pd_copy(buf, buf + end - carry, carry);
        base += end - carry;
    }
    p->trailer = 0;
    while (ntrail) {
        Lex l;
        PdfObj t;
        u8 *mark = p->r[R_CACHE].top;
        p->where = R_CACHE;
        lx_file(&l, p, trail[--ntrail]);
        if (lx_object(&l, &t, 0) && t.type == PDF_DICT) take_trailer(p, &t);
        p->r[R_CACHE].top = mark;
    }
    /* cross-reference streams (a trailer), then object streams and the catalog */
    for (pass = 0; pass < 2; pass++) {
        for (i = 0; i < p->nx; i++) {
            u8 *mark = p->r[R_CACHE].top;
            PdfObj *o, *ty, *root;
            if (p->xref[i].type != 1) continue;
            o = load_at(p, p->xref[i].off, i, 1);
            ty = o ? pd_rawget(o, "Type") : 0;
            if (!o) { forget(p, mark); continue; }
            if (pass == 0 && o->type == PDF_STREAM && pdf_isname(ty, "XRef")) take_trailer(p, o->v.a);
            if (pass == 1 && o->type == PDF_STREAM && pdf_isname(ty, "ObjStm")) {
                ObjStm *s;
                u32 k;
                remember(p, i, o);
                s = objstm(p, i);
                for (k = 0; s && k < s->n; k++)
                    if (s->offs[2 * k] != 0xFFFFFFFF && s->offs[2 * k] != i) xset(p, s->offs[2 * k], 2, i, k, 0);
            }
            if (pass == 1 && o->type == PDF_DICT && pdf_isname(ty, "Catalog")) {
                root = p->trailer ? pdf_get(p, p->trailer, "Root") : 0;
                if (!root || !pd_rawget(root, "Pages")) {
                    PdfObj d, kv[2];
                    d.type = PDF_DICT; d.n = 1; d.v.a = kv;
                    kv[0].type = PDF_NAME; kv[0].v.name = "Root"; kv[0].n = 4;
                    kv[1].type = PDF_REF; kv[1].n = i; kv[1].gen = 0;
                    if (p->trailer && (root = pd_rawget(p->trailer, "Root")) != 0) *root = kv[1];
                    else take_trailer(p, &d);
                }
            }
            forget(p, mark);
        }
        if (pass == 0 && p->pw && !p->cryptdone && p->trailer && pd_rawget(p->trailer, "Encrypt")) setup_crypt(p);
    }
    if (p->err != PDF_EMEMORY) p->err = 0;
}

/* ---- streams ---------------------------------------------------------------------- */
static int ends_at(Pdf *p, u32 at)
{
    u8 b[24];
    int n = pd_read(p, at, b, sizeof b), i = 0;
    while (i < n && cls(b[i]) == 1 && i < 4) i++;
    if (n - i >= 9 && b[i] == 'e' && b[i + 1] == 'n' && b[i + 2] == 'd' && b[i + 3] == 's') return 1;
    return n - i >= 6 && b[i] == 'e' && b[i + 1] == 'n' && b[i + 2] == 'd' && b[i + 3] == 'o';
}

/* Where "endstream" is, from at: the bytes before it, less the line end. */
static u32 find_end(Pdf *p, u32 at)
{
    u8 b[BLKSZ + 16];
    u32 base = at, carry = 0, i;
    for (;;) {
        int n = pd_read(p, base + carry, b + carry, BLKSZ);
        u32 end = carry + (u32)(n > 0 ? n : 0);
        for (i = 0; i + 9 <= end; i++)
            if (b[i] == 'e' && b[i + 1] == 'n' && b[i + 2] == 'd' && b[i + 3] == 's' && b[i + 4] == 't'
                && b[i + 5] == 'r' && b[i + 6] == 'e' && b[i + 7] == 'a' && b[i + 8] == 'm') {
                u32 len = base + i - at;
                u8 t[2];
                if (len >= 2 && pd_read(p, at + len - 2, t, 2) == 2) {
                    if (t[1] == '\n') len -= t[0] == '\r' ? 2 : 1;
                    else if (t[1] == '\r') len--;
                } else if (len == 1 && pd_read(p, at, t, 1) == 1 && cls(t[0]) == 1) len = 0;
                return len;
            }
        if (n <= 0) return base + end - at;
        carry = end > 9 ? 9 : end;
        pd_copy(b, b + end - carry, carry);
        base += end - carry;
    }
}

u8 *pdf_stream(Pdf *p, PdfObj *s, u32 *len, const char **left)
{
    PdfObj *d, *lo, *f, *ty;
    Filt plan[8];
    int nf, crypt;
    u32 start, n;
    u8 *buf;
    if (left) *left = 0;
    *len = 0;
    if (!s || s->type != PDF_STREAM) return 0;
    d = s->v.a; start = s->x;
    if (start > p->io.size) return 0;
    /* everything it needs looked up first: nothing is loaded while it unpacks */
    lo = pdf_get(p, d, "Length");
    f = pdf_get(p, d, "Filter");
    ty = pdf_get(p, d, "Type");
    nf = pd_plan(p, f, pdf_get(p, d, "DecodeParms"), plan, 8, &crypt);
    n = lo && lo->type == PDF_INT && lo->v.i >= 0 ? (u32)lo->v.i : 0xFFFFFFFF;
    if (n > p->io.size - start || !ends_at(p, start + n)) n = find_end(p, start);
    buf = pd_alloc(p, R_CACHE, n + 1);
    if (!buf) return 0;
    n = (u32)pd_read(p, start, buf, n);
    if (p->cstm && s->n != p->encnum && !pdf_isname(ty, "XRef") && !(pdf_isname(ty, "Metadata") && !p->meta) && !crypt)
        n = pd_decrypt(p, s->n, s->gen, buf, n, 1);
    p->r[R_CACHE].top = buf + pd_round(n + 1);
    if (nf) buf = pd_unfilter(p, buf, &n, plan, nf, left);
    if (buf) buf[n] = 0, *len = n;
    return buf;
}

/* ---- pages ------------------------------------------------------------------------- */
typedef struct { u32 *list, n, cap; u8 *seen; } Walk;

/* A node whose /Count is the number of its kids has only pages under it
 * (or nodes of one page each, which pd_page_info goes down through): they
 * are listed without being read, so opening a long file reads only the
 * tree's upper nodes, not a block of the file for every page. */
static void walk(Pdf *p, PdfObj *node, int depth, Walk *w)
{
    PdfObj *kids = pdf_get(p, node, "Kids"), *ty = pdf_get(p, node, "Type"), *cnt = pdf_get(p, node, "Count");
    u32 i;
    int flat;
    if (depth > 32) return;
    if (!kids || kids->type != PDF_ARRAY || pdf_isname(ty, "Page")) return;
    flat = cnt && cnt->type == PDF_INT && cnt->v.i == (s32)kids->n;
    for (i = 0; i < kids->n; i++) {
        PdfObj *k = &kids->v.a[i], *kd, *kk;
        u32 num;
        if (k->type != PDF_REF || (num = k->n) >= p->nx || (w->seen[num >> 3] >> (num & 7) & 1)) continue;
        w->seen[num >> 3] |= (u8)(1 << (num & 7));
        if (flat) { if (w->n < w->cap) w->list[w->n++] = num; continue; }
        kd = pdf_load(p, num);
        if (!kd || kd->type != PDF_DICT) continue;
        kk = pdf_get(p, kd, "Kids");
        if (pdf_isname(pdf_get(p, kd, "Type"), "Page") || !kk || kk->type != PDF_ARRAY) {
            if (w->n < w->cap) w->list[w->n++] = num;
        } else walk(p, kd, depth + 1, w);
    }
}

static int find_pages(Pdf *p)
{
    PdfObj *root = pdf_get(p, p->trailer, "Root"), *pages = pdf_get(p, root, "Pages");
    Walk w;
    Region *t = &p->r[R_TEXT];
    u32 i;
    t->top = t->lo;
    w.seen = zalloc(p, R_TEXT, (p->nx + 8) / 8);
    w.cap = (u32)(t->hi - t->top) / 4;
    w.list = (u32 *)t->top;
    w.n = 0;
    if (!w.seen || !pages) return 0;
    if (pdf_isname(pdf_get(p, pages, "Type"), "Page")) {
        PdfObj *r = pd_rawget(root, "Pages");
        if (r && r->type == PDF_REF) w.list[w.n++] = r->n;
    } else walk(p, pages, 0, &w);
    p->pages = pd_alloc(p, R_PERM, w.n * 4 + 4);
    if (!p->pages) return 0;
    for (i = 0; i < w.n; i++) p->pages[i] = w.list[i];
    p->npages = w.n;
    t->top = t->lo;
    return (int)w.n;
}

int pdf_pages(Pdf *p) { return (int)p->npages; }
int pdf_page_of(Pdf *p, u32 num) { u32 i; for (i = 0; i < p->npages; i++) if (p->pages[i] == num) return (int)i; return -1; }
int pdf_repaired(Pdf *p) { return p->repaired; }
int pdf_cut(Pdf *p) { return p->cut; }

static int rect(PdfObj *a, s32 r[4])
{
    s32 t;
    if (!a || a->type != PDF_ARRAY || a->n < 4) return 0;
    for (t = 0; t < 4; t++) r[t] = pdf_fx(&a->v.a[t]);
    if (r[0] > r[2]) { t = r[0]; r[0] = r[2]; r[2] = t; }
    if (r[1] > r[3]) { t = r[1]; r[1] = r[3]; r[3] = t; }
    return r[2] > r[0] && r[3] > r[1];
}

int pd_page_info(Pdf *p, int index, PdfPage *pg)
{
    PdfObj *node, *x;
    int k, hm = 0, hc = 0, hr = 0;
    s32 rot = 0;
    if (index < 0 || (u32)index >= p->npages) return 0;
    pg->media[0] = pg->media[1] = 0; pg->media[2] = PDF_FX(612); pg->media[3] = PDF_FX(792);
    pg->resources = 0; pg->rotate = 0;
    node = pg->dict = pdf_load(p, p->pages[index]);
    for (k = 0; k < 8 && node && !pdf_isname(pdf_get(p, node, "Type"), "Page")
                && (x = pdf_get(p, node, "Kids")) && x->type == PDF_ARRAY && x->n; k++)
        node = pg->dict = pdf_at(p, x, 0);                 /* a node of one page: down to it */
    if (!node || node->type != PDF_DICT) return 0;
    for (k = 0; node && k < 32; k++) {
        if (!pg->resources && (x = pdf_get(p, node, "Resources")) && x->type == PDF_DICT) pg->resources = x;
        if (!hm) hm = rect(pdf_get(p, node, "MediaBox"), pg->media);
        if (!hc) hc = rect(pdf_get(p, node, "CropBox"), pg->crop);
        if (!hr && (x = pdf_get(p, node, "Rotate")) && x->type == PDF_INT) { rot = x->v.i; hr = 1; }
        node = pdf_get(p, node, "Parent");
    }
    if (!hc) for (k = 0; k < 4; k++) pg->crop[k] = pg->media[k];
    else {
        /* the crop box inside the media box */
        if (pg->crop[0] < pg->media[0]) pg->crop[0] = pg->media[0];
        if (pg->crop[1] < pg->media[1]) pg->crop[1] = pg->media[1];
        if (pg->crop[2] > pg->media[2]) pg->crop[2] = pg->media[2];
        if (pg->crop[3] > pg->media[3]) pg->crop[3] = pg->media[3];
        if (pg->crop[2] <= pg->crop[0] || pg->crop[3] <= pg->crop[1]) for (k = 0; k < 4; k++) pg->crop[k] = pg->media[k];
    }
    rot %= 360;
    if (rot < 0) rot += 360;
    pg->rotate = (int)((rot + 45) / 90 % 4) * 90;
    return 1;
}

int pdf_page(Pdf *p, int index, PdfPage *pg)
{
    pd_maybe_flush(p);
    return pd_page_info(p, index, pg);
}

/* ---- text strings (/Title) ----------------------------------------------------------- */
u32 pd_utf8(char *o, u32 at, u32 cap, u32 c)
{
    if (c < 0x80) { if (at + 1 < cap) o[at++] = (char)c; }
    else if (c < 0x800) { if (at + 2 < cap) { o[at++] = (char)(0xC0 | c >> 6); o[at++] = (char)(0x80 | (c & 63)); } }
    else if (c < 0x10000) {
        if (at + 3 < cap) { o[at++] = (char)(0xE0 | c >> 12); o[at++] = (char)(0x80 | (c >> 6 & 63)); o[at++] = (char)(0x80 | (c & 63)); }
    } else if (at + 4 < cap) {
        o[at++] = (char)(0xF0 | c >> 18); o[at++] = (char)(0x80 | (c >> 12 & 63));
        o[at++] = (char)(0x80 | (c >> 6 & 63)); o[at++] = (char)(0x80 | (c & 63));
    }
    return at;
}

int pdf_title(Pdf *p, char *out, u32 cap)
{
    PdfObj *t = pdf_get(p, pdf_get(p, p->trailer, "Info"), "Title");
    u32 at = 0, i;
    if (!cap) return 0;
    if (t && t->type == PDF_STRING) {
        const u8 *s = t->v.str;
        if (t->n >= 2 && s[0] == 0xFE && s[1] == 0xFF) {
            for (i = 2; i + 1 < t->n; i += 2) {
                u32 c = (u32)s[i] << 8 | s[i + 1];
                if (c >= 0xD800 && c < 0xDC00 && i + 3 < t->n) {
                    c = 0x10000 + ((c - 0xD800) << 10) + (((u32)s[i + 2] << 8 | s[i + 3]) & 0x3FF);
                    i += 2;
                }
                if (c >= 32) at = pd_utf8(out, at, cap, c);
            }
        } else if (t->n >= 3 && s[0] == 0xEF && s[1] == 0xBB && s[2] == 0xBF) {
            for (i = 3; i < t->n && at + 1 < cap; i++) out[at++] = (char)s[i];
        } else
            for (i = 0; i < t->n; i++) { u32 c = pd_enc_uni(3, s[i]); if (c >= 32) at = pd_utf8(out, at, cap, c); }
    }
    out[at] = 0;
    return (int)at;
}

/* ---- opening ------------------------------------------------------------------------- */
static int setup_crypt(Pdf *p)
{
    PdfObj *e = pd_rawget(p->trailer, "Encrypt"), *ed;
    int r;
    if (!e) return PDF_OK;
    p->cryptdone = 1;
    p->encnum = e->type == PDF_REF ? e->n : 0xFFFFFFFF;
    ed = pdf_resolve(p, e);
    if (!ed || ed->type != PDF_DICT) return PDF_OK;          /* nothing to go by: read as it is */
    r = pd_crypt_open(p, ed, p->pw);
    forget(p, p->r[R_CACHE].top);                           /* loaded before the key was known */
    return r;
}

const char *pdf_why(int err)
{
    switch (err) {
    case PDF_OK: return "It opened.";
    case PDF_ENOTPDF: return "It is not a PDF file.";
    case PDF_EDAMAGED: return "It is too damaged to read.";
    case PDF_EPASSWORD: return "It is locked with a password.";
    case PDF_ECRYPT: return "It is sealed in a way owl cannot open.";
    case PDF_EMEMORY: return "It is too big for the memory there is.";
    case PDF_ERANGE: return "There is no such page.";
    }
    return "It has no pages.";
}

Pdf *pdf_open(const PdfIo *io, void *mem, u32 size, const char *password, int *err)
{
    u8 *m = (u8 *)mem + ((PD_AL - ((unsigned long)mem & (PD_AL - 1))) & (PD_AL - 1)), b[1024];
    u32 total, i, off = 0, seen[32];
    int n, ok = 0, r;
    Pdf *p = (Pdf *)m;
    *err = PDF_EMEMORY;
    if (size < (1u << 20)) return 0;
    for (i = 0; i < sizeof *p; i++) m[i] = 0;
    m += pd_round(sizeof *p);
    total = (u32)((u8 *)mem + size - m) & ~127u;
    p->io = *io;
    p->r[R_PERM].lo = m;                  p->r[R_PERM].hi = m + total / 4;
    p->r[R_OPS].lo = p->r[R_PERM].hi;     p->r[R_OPS].hi = p->r[R_OPS].lo + total / 16;
    p->r[R_CACHE].lo = p->r[R_OPS].hi;    p->r[R_CACHE].hi = m + total - total / 8;
    p->r[R_TEXT].lo = p->r[R_CACHE].hi;   p->r[R_TEXT].hi = m + total;
    for (i = 0; i < R_N; i++) p->r[i].top = p->r[i].lo;
    p->blk = pd_alloc(p, R_PERM, NBLK * BLKSZ);
    p->stack = pd_alloc(p, R_PERM, STACKN * sizeof(PdfObj));
    p->hash = zalloc(p, R_PERM, HASHN * sizeof(Hent *));
    if (!p->blk || !p->stack || !p->hash) return 0;
    p->where = R_CACHE;
    p->pw = password;
    /* the header, somewhere in the first kilobyte */
    *err = PDF_ENOTPDF;
    n = pd_read(p, 0, b, sizeof b);
    for (i = 0; i + 5 <= (u32)n; i++) if (b[i] == '%' && b[i + 1] == 'P' && b[i + 2] == 'D' && b[i + 3] == 'F' && b[i + 4] == '-') break;
    if (i + 5 > (u32)n) return 0;
    /* startxref, near the end */
    n = pd_read(p, io->size > sizeof b ? io->size - sizeof b : 0, b, sizeof b);
    for (i = n > 9 ? (u32)n - 9 : 0; i > 0; i--)
        if (b[i] == 's' && b[i + 1] == 't' && b[i + 2] == 'a' && b[i + 3] == 'r' && b[i + 4] == 't' && b[i + 5] == 'x') {
            for (i += 9; i < (u32)n && cls(b[i]) == 1; i++) { }
            while (i < (u32)n && digit(b[i])) off = off * 10 + (u32)(b[i++] - '0');
            ok = off > 0;
            break;
        }
    if (ok) ok = read_xref(p, off, 0, seen) && pd_rawget(p->trailer, "Root");
    if (!ok || p->err) { p->err = 0; repair(p); }
    *err = PDF_EDAMAGED;
    if (!p->trailer) return 0;
    if (!p->cryptdone && (r = setup_crypt(p)) != PDF_OK) { *err = r; return 0; }
    if (!find_pages(p) && !p->repaired) {
        repair(p);
        find_pages(p);
    }
    p->pw = 0;
    if (!p->npages) { *err = p->err == PDF_EMEMORY ? PDF_EMEMORY : PDF_EEMPTY; return 0; }
    /* what the index and the pages left of the lasting region, but room
     * for fonts, goes to the cache: a page's content can be that much bigger */
    pd_flush(p);
    m = p->r[R_PERM].top + total / 16;
    if (m < p->r[R_PERM].hi) {
        p->r[R_PERM].hi = p->r[R_OPS].lo = p->r[R_OPS].top = m;
        p->r[R_OPS].hi = p->r[R_CACHE].lo = p->r[R_CACHE].top = m + total / 16;
    }
    p->err = 0;
    *err = PDF_OK;
    return p;
}
