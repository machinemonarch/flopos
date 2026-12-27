/* ===========================================================================
 * draw.c -- a page's operators run onto the raster (ISO 32000-1, 8 and 9):
 * the graphics state and its stack, paths and how they are painted and
 * clipped, text and its fonts.  Pictures, colours and shadings: image.c.
 * ===========================================================================
 */
#include "pdpriv.h"

#define G (&r->gs[r->sp])
#define OP(a, b, c) ((u32)(a) | (u32)(b) << 8 | (u32)(c) << 16)

/* Built small: everything but the per-pixel work runs once a path or a glyph. */
#pragma GCC push_options
#pragma GCC optimize("Os")

s32 pr_num(const PdfObj *o)
{
    if (!o) return 0;
    if (o->type == PDF_REAL) return o->v.fx;
    if (o->type == PDF_INT) return o->v.i > 32767 ? 32767 * 65536 : o->v.i < -32767 ? -32767 * 65536 : o->v.i * 65536;
    return 0;
}

/* ---- matrices with a big move (pdpriv.h's WMat) ---------------------------------- */
#define FAR (1LL << 46)
static void wm_mul(WMat *o, const WMat *x, const WMat *y)    /* x, then y */
{
    WMat t;
    t.a = fmul(x->a, y->a) + fmul(x->b, y->c); t.b = fmul(x->a, y->b) + fmul(x->b, y->d);
    t.c = fmul(x->c, y->a) + fmul(x->d, y->c); t.d = fmul(x->c, y->b) + fmul(x->d, y->d);
    t.e = pd_move(x->e, x->f, y->a, y->c, y->e, FAR);
    t.f = pd_move(x->e, x->f, y->b, y->d, y->f, FAR);
    *o = t;
}

void pr_dev(const WMat *w, s64 ox, s64 oy, RMat *m)
{
    m->a = w->a; m->b = w->b; m->c = w->c; m->d = w->d;
    m->e = (s32)pd_move(ox, oy, w->a, w->c, w->e, 0x7FFF0000LL);
    m->f = (s32)pd_move(ox, oy, w->b, w->d, w->f, 0x7FFF0000LL);
}

static void zero(void *p, u32 n) { u8 *z = p; while (n--) *z++ = 0; }
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int to255(s32 v) { return clampi((int)(((s64)v * 255 + 32768) >> 16), 0, 255); }

/* ---- memory ------------------------------------------------------------------ */
void *pr_alloc(Dr *r, u32 n)
{
    u8 *m;
    n = (n + 7) & ~7u;
    if (n > r->scrsize - r->sk) { r->rough |= PDR_R_MEMORY; return 0; }
    m = r->scr + r->sk;
    r->sk += n;
    return m;
}

static void *aalloc(Dr *r, u32 n)
{
    u8 *m;
    n = (n + 3) & ~3u;
    if (n > r->asize - r->aused) { r->rough |= PDR_R_MEMORY; return 0; }
    m = r->amem + r->aused;
    r->aused += n;
    zero(m, n);
    return m;
}

/* lib/pdf's cache: what was loaded after the mark (a picture's bytes, a
 * font file) given back, the objects found there forgotten. */
u8 *pr_mark(Dr *r) { return r->p->r[R_CACHE].top; }
void pr_release(Dr *r, u8 *mark) { pd_release(r->p, mark); }

#pragma GCC pop_options

/* ---- the sink: a gray, or a picture, laid over the page ---------------------- */
static int m255(int a, int b) { int v = a * b + 128; return (v + (v >> 8)) >> 8; }

void pr_paint(Dr *r, int gray) { r->gray = gray; r->im = 0; }

static void sink(void *ctx, int y, int x, int n, const u8 *cov, int c)
{
    Dr *r = ctx;
    u8 *d = r->pix + y * r->stride + x;
    int i, al = r->alpha, g = r->gray;
    if (!r->im) {
        if (!cov && c >= 255 && al >= 255) { rfill8(d, g, (u32)n); return; }
        for (i = 0; i < n; i++) {
            int a = m255(cov ? cov[i] : c, al);
            if (a) d[i] = (u8)(d[i] + (((g - d[i]) * a * 257 + 32768) >> 16));
        }
        return;
    } else {
        s64 X = ((s64)x << 16) + 32768 - r->ie, Y = ((s64)y << 16) + 32768 - r->iff;
        s64 tx = (r->ux * X + r->uy * Y) >> 16, ty = ((r->vx * X + r->vy * Y) >> 16) + ((s64)r->imh << 16);
        int mw = r->imw - 1, mh = r->imh - 1;
        for (i = 0; i < n; i++, tx += r->ux, ty += r->vx) {
            int a = cov ? cov[i] : c, ix, iy, k;
            if (!a) continue;
            ix = tx < 0 ? 0 : tx >> 16 > mw ? mw : (int)(tx >> 16);
            iy = ty < 0 ? 0 : ty >> 16 > mh ? mh : (int)(ty >> 16);
            k = iy * r->imw + ix;
            if (r->stencil) a = m255(a, r->im[k]);
            else { g = r->im[k]; if (r->sm) a = m255(a, r->sm[k]); }
            a = m255(a, al);
            if (a) d[i] = (u8)(d[i] + (((g - d[i]) * a * 257 + 32768) >> 16));
        }
    }
}

#pragma GCC push_options
#pragma GCC optimize("Os")

/* ---- the graphics state ---------------------------------------------------------- */
static void push(Dr *r)
{
    if (r->sp + 1 >= NGS) { r->over++; return; }
    G->clip = r->R.clip; G->top = r->sk;
    r->gs[r->sp + 1] = r->gs[r->sp];
    r->sp++;
}
static void unwind(Dr *r, int sp, int over)
{
    if (r->over > over) r->over = over;
    if (r->sp > sp) { r->sp = sp; r->R.clip = G->clip; r->sk = G->top; }
}
static void pop(Dr *r)
{
    if (r->over) r->over--;
    else if (r->sp) unwind(r, r->sp - 1, 0);
}

static void pt(const RMat *m, s32 x, s32 y, s32 *o)
{
    s64 u = ((s64)m->a * x + (s64)m->c * y) / 65536 + m->e, v = ((s64)m->b * x + (s64)m->d * y) / 65536 + m->f;
    o[0] = u > 0x7FFF0000 ? 0x7FFF0000 : u < -0x7FFF0000 ? -0x7FFF0000 : (s32)u;
    o[1] = v > 0x7FFF0000 ? 0x7FFF0000 : v < -0x7FFF0000 ? -0x7FFF0000 : (s32)v;
}

/* a path's points through m, in place */
static void xform(RPath *p, const RMat *m)
{
    int i = 0;
    while (i < p->n) {
        int op = p->v[i++], k = op == RP_CUBIC ? 3 : op == RP_CLOSE ? 0 : 1;
        if (i + 2 * k > p->n) break;
        for (; k; k--, i += 2) pt(m, p->v[i], p->v[i + 1], p->v + i);
    }
}

/* The path one rectangle ("re") upright on the device: its corners there,
 * b[0] <= b[2] and b[1] <= b[3], 16.16 pixels. */
static int upright(const RPath *p, const RMat *m, s32 *b)
{
    const s32 *v = p->v;
    s32 c[4], t;
    /* four corners, either way round, perhaps the first again at the end */
    if (p->n == 16 && v[12] == RP_LINE && v[13] == v[1] && v[14] == v[2] && v[15] == RP_CLOSE) { }
    else if (p->n != 13 || v[12] != RP_CLOSE) return 0;
    if (v[0] != RP_MOVE || v[3] != RP_LINE || v[6] != RP_LINE || v[9] != RP_LINE
        || !((!m->b && !m->c) || (!m->a && !m->d))
        || !((v[4] == v[7] && v[1] == v[10] && v[2] == v[5] && v[8] == v[11])
             || (v[1] == v[4] && v[5] == v[8] && v[7] == v[10] && v[11] == v[2]))) return 0;
    pt(m, v[1], v[2], c); pt(m, v[7], v[8], c + 2);
    if (c[0] > c[2]) t = c[0], c[0] = c[2], c[2] = t;
    if (c[1] > c[3]) t = c[1], c[1] = c[3], c[3] = t;
    b[0] = c[0]; b[1] = c[1]; b[2] = c[2]; b[3] = c[3];
    return 1;
}
static int rnd(s32 v) { return (int)(((s64)v + 32768) >> 16); }

/* The clip narrowed to the path: an upright rectangle is only a box. */
static void clip(Dr *r, RPath *p, const RMat *m, int eo)
{
    s32 b[4];
    if (upright(p, m, b)) { r_clip_rect(&r->R, rnd(b[0]), rnd(b[1]), rnd(b[2]), rnd(b[3])); return; }
    {
        u8 *buf = r->scr + r->sk, *old = (u8 *)r->R.clip.mask;
        RClip *k = &r->R.clip;
        u32 n;
        if (r_clip_path(&r->R, p, m, eo, buf, r->scrsize - r->sk) < 0) {
            int bx[4];
            r->rough |= PDR_R_MEMORY;
            if (r_box(p, m, bx)) r_clip_rect(&r->R, bx[0], bx[1], bx[2], bx[3]);
        } else if (k->mask == buf) {
            n = (u32)(k->x1 - k->x0) * (u32)(k->y1 - k->y0);
            /* a mask made since the last q is never needed again: the new
             * one takes its place (clips narrowed again and again stay one) */
            if (old && !r->over && old >= r->scr + (r->sp ? r->gs[r->sp - 1].top : 0) && old < buf) {
                pd_copy(old, buf, n);
                k->mask = old;
                r->sk = (u32)(old - r->scr);
            }
            r->sk += (n + 7) & ~7u;
        }
    }
}

static void newpath(Dr *r) { if (r->path.err) r->rough |= PDR_R_MEMORY; rp_init(&r->path, r->path.v, PATHW); }

static void stroke_of(const Gs *g, RStroke *s)
{
    s->width = g->lw; s->miter = g->miter; s->join = g->join; s->cap = g->cap;
    s->dash = g->dash; s->ndash = g->ndash; s->phase = g->phase;
}

static const RMat ID = { R_ONE, 0, 0, R_ONE, 0, 0 };

/* Lines and rules under a pixel and a half wide laid on whole pixels, so
 * a table's rules come out crisp, not two rows of gray. */
static int hairline(Dr *r, const RMat *m, RStroke *s)
{
    RPath *q = &r->gp, *p = &r->path;
    s64 dt = (s64)m->a * m->d - (s64)m->b * m->c;
    s32 sc = (s32)r_isqrt((u64)(dt < 0 ? -dt : dt)), w = fmul(s->width < 0 ? -s->width : s->width, sc), dash[8];
    int i;
    if (w > 3 * R_ONE / 2 || p->n > q->cap) return 0;
    for (i = 0; i < p->n; i += p->v[i] == RP_CLOSE ? 1 : 3) if (p->v[i] == RP_CUBIC) return 0;
    for (i = 0; i < p->n; i++) q->v[i] = p->v[i];
    q->n = p->n; q->err = 0;
    xform(q, m);
    for (i = 0; i < q->n; i += q->v[i] == RP_CLOSE ? 1 : 3)
        if (q->v[i] != RP_CLOSE) { q->v[i + 1] = (q->v[i + 1] & ~0xFFFF) | 0x8000; q->v[i + 2] = (q->v[i + 2] & ~0xFFFF) | 0x8000; }
    for (i = 0; i < s->ndash; i++) dash[i] = fmul(s->dash[i], sc);
    s->dash = dash; s->phase = fmul(s->phase, sc);
    s->width = w < R_ONE ? R_ONE : w;
    r_stroke(&r->R, q, &ID, s);
    return 1;
}

/* A filled rectangle under two pixels thin: as thick as it rounds to, at
 * least one, on whole pixels. */
static int rule(Dr *r, const RMat *m)
{
    s32 b[4];
    int k, x[4];
    if (!upright(&r->path, m, b) || (b[2] - b[0] >= 2 * R_ONE && b[3] - b[1] >= 2 * R_ONE)) return 0;
    for (k = 0; k < 4; k++) if (b[k] > 16000 * R_ONE || b[k] < -16000 * R_ONE) return 0;
    for (k = 0; k < 2; k++) {
        int t = rnd(b[k + 2] - b[k]);
        if (t < 1) t = 1;
        x[k] = (int)(((s64)b[k] + b[k + 2] - ((s64)t << 16) + 65536) >> 17);
        x[k + 2] = x[k] + t;
    }
    rp_init(&r->gp, r->gp.v, TPATHW);
    rp_rect(&r->gp, x[0] << 16, x[1] << 16, (x[2] - x[0]) << 16, (x[3] - x[1]) << 16);
    r_fill(&r->R, &r->gp, &ID, 0);
    return 1;
}

static void paint(Dr *r, int fill, int eo, int stroke)
{
    Gs *g = G;
    RMat m;
    pr_dev(&g->ctm, r->ox, r->oy, &m);
    if (fill) { pr_paint(r, g->fg); r->alpha = g->fa; if (!rule(r, &m)) r_fill(&r->R, &r->path, &m, eo); }
    if (stroke) {
        RStroke s;
        stroke_of(g, &s);
        pr_paint(r, g->sg); r->alpha = g->sa;
        if (!hairline(r, &m, &s)) r_stroke(&r->R, &r->path, &m, &s);
    }
    if (r->clipping) clip(r, &r->path, &m, r->clip_eo);
    r->clipping = 0;
    newpath(r);
}

static void dash(Gs *g, PdfObj *a, s32 phase)
{
    u32 i;
    g->ndash = 0; g->phase = phase;
    if (!a || a->type != PDF_ARRAY) return;
    for (i = 0; i < a->n && i < 8; i++) g->dash[i] = pr_num(&a->v.a[i]);
    g->ndash = (u8)i;
}

static int alpha(const PdfObj *o) { return to255(pr_num(o)); }

static void ext(Dr *r, PdfObj *e)
{
    Pdf *p = r->p;
    Gs *g = G;
    PdfObj *o;
    if (!e || e->type != PDF_DICT) return;
    if ((o = pdf_get(p, e, "LW")) != 0) g->lw = pr_num(o);
    if ((o = pdf_get(p, e, "LC")) != 0) g->cap = (u8)clampi(pdf_int(o), 0, 2);
    if ((o = pdf_get(p, e, "LJ")) != 0) g->join = (u8)clampi(pdf_int(o), 0, 2);
    if ((o = pdf_get(p, e, "ML")) != 0) g->miter = pr_num(o);
    if ((o = pdf_get(p, e, "D")) != 0 && o->type == PDF_ARRAY && o->n >= 2) dash(g, pdf_at(p, o, 0), pr_num(pdf_at(p, o, 1)));
    if ((o = pdf_get(p, e, "CA")) != 0) g->sa = (u8)(alpha(o) * g->ga / 255);
    if ((o = pdf_get(p, e, "ca")) != 0) g->fa = (u8)(alpha(o) * g->ga / 255);
}

/* ---- colour ------------------------------------------------------------------- */
static void colour(Dr *r, PdfOp *op, int fill, int setcs)
{
    Gs *g = G;
    Cs *cs = fill ? &g->fcs : &g->scs;
    s32 c[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    int n = op->nargs, k, gray, m;
    PdfObj *a = op->arg;
    if (r->uncol) return;
    if (setcs) {
        if (!n) return;
        pr_cspace(r, op->res ? op->res : &a[n - 1], r->top->src[r->top->depth].res, cs, 0);
        if (cs->kind == K_CMYK) c[3] = R_ONE;
        gray = cs->kind == K_PAT ? 0 : pr_gray(r, cs, c);
    } else if (cs->kind == K_PAT) {
        m = n && a[n - 1].type == PDF_NAME ? n - 1 : n;
        for (k = 0; k < m && k < 8; k++) c[k] = pr_num(&a[k]);
        gray = op->res ? pr_pattern(r, op->res, cs, c, m) : 0;
    } else {
        m = cs->n < 8 ? cs->n : 8;
        if (n < m) m = n;
        for (k = 0; k < m; k++) c[k] = pr_num(&a[n - m + k]);
        gray = pr_gray(r, cs, c);
    }
    if (fill) g->fg = (u8)gray; else g->sg = (u8)gray;
}

static void device(Dr *r, PdfOp *op, int fill, int kind, int n)
{
    Gs *g = G;
    Cs *cs = fill ? &g->fcs : &g->scs;
    s32 c[4];
    int k;
    if (r->uncol || op->nargs < n) return;
    cs->kind = (u8)kind; cs->n = (u8)n; cs->o = 0;
    for (k = 0; k < n; k++) c[k] = pr_num(&op->arg[op->nargs - n + k]);
    k = pr_gray(r, cs, c);
    if (fill) g->fg = (u8)k; else g->sg = (u8)k;
}

/* ---- fonts ---------------------------------------------------------------------- */
static int by_uni(Dr *r, RFont *rf, u32 u)
{
    int s, g;
    if (!r->sid_done) {
        for (s = 1; s < 391; s++) {
            u32 o[3];
            r->sid_uni[s] = pd_glyph_uni(rf_std_name(s), o) == 1 && o[0] < 65536 ? (u16)o[0] : 0;
        }
        r->sid_done = 1;
    }
    for (s = 1; s < 391; s++)
        if (r->sid_uni[s] == u && (g = rf_by_name(rf, rf_std_name(s))) > 0) return g;
    return -1;
}

/* The font file, from the store or read into it. */
static Stored *stored(Dr *r, PdfFont *pf, PdfObj *df)
{
    Pdf *p = r->p;
    PdfObj *raw = df ? pd_rawget(df, "CIDToGIDMap") : 0;
    u32 cid = raw && raw->type == PDF_REF ? raw->n : 0, len, i, need;
    Stored *s;
    u8 *mark, *data, *m;
    int which;
    const char *sub;
    if (!pf->filenum) return 0;
    for (i = 0; i < (u32)r->nstore; i++) if (r->store[i].key == pf->filenum && r->store[i].cid == cid) return &r->store[i];
    if (r->nstore == NSTORE) { r->rough |= PDR_R_MEMORY; return 0; }
    mark = pr_mark(r);
    data = pdf_font_file(p, pf, &len, &which, &sub);
    s = &r->store[r->nstore];
    need = ((len + 3) & ~3u) + (which == 1 ? len + 32768 : 0);
    if (!data || !len || need > r->ssize - r->sused) {
        if (data && len) r->rough |= PDR_R_MEMORY;
        pr_release(r, mark);
        return 0;
    }
    m = r->smem + r->sused;
    pd_copy(m, data, len);
    if (rf_open(&s->rf, m, len, m + ((len + 3) & ~3u), which == 1 ? len + 32768 : 0)) { pr_release(r, mark); return 0; }
    r->sused += need;
    s->key = pf->filenum; s->cid = cid; s->map = 0; s->mapn = 0;
    if (cid) {
        PdfObj *ms = pdf_get(p, df, "CIDToGIDMap");
        u8 *b = ms && ms->type == PDF_STREAM ? pdf_stream(p, ms, &len, 0) : 0;
        if (b && len <= r->ssize - r->sused) {
            s->map = r->smem + r->sused; s->mapn = len;
            pd_copy(s->map, b, len);
            r->sused += (len + 3) & ~3u;
        }
    }
    r->nstore++;
    pr_release(r, mark);
    return s;
}

static void t3_setup(Dr *r, Font *F, PdfObj *fd)
{
    Pdf *p = r->p;
    PdfObj *fm = pdf_get(p, fd, "FontMatrix"), *cp = pdf_get(p, fd, "CharProcs"), *enc = pdf_get(p, fd, "Encoding");
    PdfObj *diff = pdf_get(p, enc, "Differences");
    s32 *m = &F->fm.a;
    u32 i, code = 0;
    int k;
    F->fm.a = F->fm.d = 66; F->fm.b = F->fm.c = F->fm.e = F->fm.f = 0;
    if (fm && fm->type == PDF_ARRAY && fm->n >= 6) for (k = 0; k < 6; k++) m[k] = pr_num(pdf_at(p, fm, (u32)k));
    F->res = pdf_get(p, fd, "Resources");
    if (F->res && F->res->type != PDF_DICT) F->res = 0;
    F->t3 = aalloc(r, 256 * sizeof(T3));
    if (!F->t3 || !diff || diff->type != PDF_ARRAY) return;
    for (i = 0; i < diff->n; i++) {
        PdfObj *o = &diff->v.a[i];
        if (o->type == PDF_INT) code = (u32)o->v.i;
        else if (o->type == PDF_NAME) {
            if (code < 256) {
                PdfObj *s = pdf_get(p, cp, o->v.name);
                F->t3[code].proc = s && s->type == PDF_STREAM ? s : 0;
            }
            code++;
        }
    }
}

static void simple_map(Dr *r, Font *F, PdfObj *fd)
{
    Pdf *p = r->p;
    PdfFont *pf = F->pf;
    RFont *rf = F->rf;
    PdfObj *enc = pdf_get(p, fd, "Encoding"), *diff = pdf_get(p, enc, "Differences");
    PdfObj *desc = pdf_get(p, fd, "FontDescriptor");
    const char *names[256];
    int sym = pdf_int(pdf_get(p, desc, "Flags")) & 4, code, g, h;
    u32 i, c = 0;
    for (code = 0; code < 256; code++) names[code] = 0;
    if (diff && diff->type == PDF_ARRAY)
        for (i = 0; i < diff->n; i++) {
            PdfObj *o = &diff->v.a[i];
            if (o->type == PDF_INT) c = (u32)o->v.i;
            else if (o->type == PDF_NAME) { if (c < 256) names[c] = o->v.name; c++; }
        }
    for (code = 0; code < 256; code++) {
        u32 u = pf->uni ? pf->uni[code] : 0;
        g = -1;
        if (rf->kind == RF_STD14) g = rf->std >= 12 ? code : (int)u;
        else if (rf->kind == RF_TTF) {
            if (names[code] || !sym) g = u ? rf_cmap(rf, 3, 1, u) : -1;
            if (g <= 0 && (h = rf_cmap(rf, 3, 0, 0xF000 + (u32)code)) > 0) g = h;
            if (g <= 0 && (h = rf_cmap(rf, 1, 0, (u32)code)) > 0) g = h;
            if (g <= 0 && (h = rf_cmap(rf, 3, 0, (u32)code)) > 0) g = h;
            if (g <= 0 && sym && (h = rf_cmap(rf, 3, 1, (u32)code)) > 0) g = h;
            if (g < 0 && rf_cmap(rf, 3, 1, 32) < 0 && rf_cmap(rf, 1, 0, 32) < 0 && rf_cmap(rf, 3, 0, 32) < 0) g = code;
        } else {
            if (names[code]) g = rf_by_name(rf, names[code]);
            if (g <= 0 && enc && u) g = by_uni(r, rf, u);
            if (g <= 0) g = rf_by_code(rf, code);
        }
        F->gid[code] = (u16)(g > 0 && g < 65536 ? g : 0);
    }
}

static Font *font_get(Dr *r, PdfFont *pf, PdfObj *fd)
{
    Pdf *p = r->p;
    Font *F;
    PdfObj *df = 0, *bf;
    int i, kind;
    if (!pf || !fd) return 0;
    for (i = 0; i < r->nfont; i++) if (r->font[i].pf == pf) return &r->font[i];
    if (r->nfont == NFONT) { r->rough |= PDR_R_MEMORY; return 0; }
    F = &r->font[r->nfont++];
    zero(F, sizeof *F);
    F->pf = pf;
    kind = pdf_font_kind(pf);
    if (kind == PDF_FONT_TYPE3) { t3_setup(r, F, fd); return F; }
    if (kind == PDF_FONT_TYPE0) df = pdf_at(p, pdf_get(p, fd, "DescendantFonts"), 0);
    if ((F->st = stored(r, pf, df)) != 0) F->rf = &F->st->rf;
    else {
        bf = pdf_get(p, df ? df : fd, "BaseFont");
        i = rs14_find(bf && bf->type == PDF_NAME ? bf->v.name : "");
        F->rf = &r->s14[i < 0 ? 4 : i];
        r->rough |= PDR_R_FONT;
    }
    if (kind != PDF_FONT_TYPE0) simple_map(r, F, fd);
    return F;
}

/* ---- text --------------------------------------------------------------------- */
static void advance(Dr *r, s32 tx) { r->tm.e += fmul(tx, r->tm.a); r->tm.f += fmul(tx, r->tm.b); }

static void run(Dr *r, PdfDraw *d);

static void t3_glyph(Dr *r, Font *F, u32 code, const WMat *t)
{
    T3 *e = F->t3 ? &F->t3[code & 255] : 0;
    PdfDraw d;
    WMat m, fm, tm = r->tm, tlm = r->tlm;
    PdfDraw *top = r->top;
    int sp = r->sp, over = r->over, uncol = r->uncol, clipping = r->clipping;
    if (!e || !e->proc || r->t3depth >= 2) return;
    if (!e->data && !(e->data = pdf_stream(r->p, e->proc, &e->len, 0))) { e->proc = 0; return; }
    fm.a = F->fm.a; fm.b = F->fm.b; fm.c = F->fm.c; fm.d = F->fm.d; fm.e = F->fm.e; fm.f = F->fm.f;
    wm_mul(&m, &fm, t);
    wm_mul(&m, &m, &G->ctm);
    push(r);
    G->ctm = m;
    r->t3depth++; r->uncol = 0; r->clipping = 0;
    d.p = r->p; d.depth = 0; d.flags = PDF_ENTER_FORMS; d.pend = 0;
    d.src[0].s = e->data; d.src[0].e = e->data + e->len; d.src[0].num = 0;
    d.src[0].res = F->res ? F->res : top->src[top->depth].res;
    r->top = &d;
    run(r, &d);
    r->top = top;
    r->t3depth--; r->uncol = uncol; r->clipping = clipping;
    unwind(r, sp, over);
    r->tm = tm; r->tlm = tlm;
    newpath(r);
}

static void glyph(Dr *r, Font *F, const PdfGlyph *gl)
{
    Gs *g = G;
    WMat t, w;
    RMat dev, m;
    RFont *rf = F->rf;
    int mode = g->mode, gid;
    t.a = fmul(g->size, g->th); t.b = t.c = 0; t.e = 0; t.d = g->size; t.f = g->rise;
    wm_mul(&t, &t, &r->tm);
    if (!rf) { if (mode != 3 && mode != 7) t3_glyph(r, F, gl->code, &t); return; }
    if (mode == 3) return;
    if (pdf_font_kind(F->pf) != PDF_FONT_TYPE0) gid = F->gid[gl->code & 255];
    else if (rf->kind == RF_STD14) gid = gl->nuni ? (int)gl->uni[0] : 0;
    else if (rf->kind == RF_TTF && F->st && F->st->map) {
        u32 k = gl->cid * 2;
        gid = k + 1 < F->st->mapn ? F->st->map[k] << 8 | F->st->map[k + 1] : 0;
    } else if (rf->kind == RF_CFF && rf->cid) gid = rf_by_cid(rf, (int)gl->cid);
    else gid = (int)gl->cid;
    if (gid <= 0) return;
    wm_mul(&w, &t, &g->ctm);
    pr_dev(&w, 0, 0, &dev);
    rf_matrix(rf, &dev, &m);
    if (mode == 0 || mode == 2 || mode == 4 || mode == 6) { pr_paint(r, g->fg); r->alpha = g->fa; rg_draw(&r->C, &r->R, rf, gid, &m); }
    if (mode == 1 || mode == 2 || mode == 5 || mode == 6 || mode >= 4) {
        s32 adv;
        rp_init(&r->gp, r->gp.v, TPATHW);
        if (rf_outline(rf, gid, &r->gp, &adv) < 0) return;
        if (mode == 1 || mode == 2 || mode == 5 || mode == 6) {
            RStroke s;
            RMat u, t0 = { t.a, t.b, t.c, t.d, 0, 0 };     /* from the glyph's place, (t.e, t.f) */
            rf_matrix(rf, &t0, &u);
            xform(&r->gp, &u);
            stroke_of(g, &s);
            pr_paint(r, g->sg); r->alpha = g->sa;
            pr_dev(&g->ctm, t.e, t.f, &u);
            r_stroke(&r->R, &r->gp, &u, &s);
            if (mode >= 4) { rp_init(&r->gp, r->gp.v, TPATHW); rf_outline(rf, gid, &r->gp, &adv); }
        }
        if (mode >= 4) {
            int i;
            xform(&r->gp, &m);
            for (i = 0; i < r->gp.n && r->tclip.n < r->tclip.cap; i++) r->tclip.v[r->tclip.n++] = r->gp.v[i];
            if (i < r->gp.n) r->tclip.err = 1;
            r->tclipn++;
        }
    }
}

static void show(Dr *r, const PdfObj *s)
{
    Gs *g = G;
    Font *F = g->font;
    PdfGlyph gl;
    u32 i = 0;
    if (!s || s->type != PDF_STRING || !F) return;
    while (pdf_font_next(r->p, F->pf, s->v.str, s->n, &i, &gl)) {
        s32 adv;
        glyph(r, F, &gl);
        g = G;
        adv = fmul(gl.width, g->size) + g->tc;
        if (gl.bytes == 1 && gl.code == 32) adv += g->tw;
        advance(r, fmul(adv, g->th));
    }
}

/* A string or an array of them and numbers copied out of the operator's
 * room, which a Type 3 glyph's own operators would overwrite. */
static PdfObj *keep(Dr *r, const PdfObj *o)
{
    u32 n = o->type == PDF_ARRAY ? o->n : 1, i, need = n * sizeof(PdfObj) + sizeof(PdfObj);
    PdfObj *c, *src = o->type == PDF_ARRAY ? o->v.a : (PdfObj *)o;
    u8 *b;
    for (i = 0; i < n; i++) if (src[i].type == PDF_STRING) need += src[i].n + 4;
    if (!(c = pr_alloc(r, need))) return 0;
    *c = *o;
    b = (u8 *)(c + 1 + n);
    if (o->type == PDF_ARRAY) c->v.a = c + 1; else { c[1] = *o; c->v.a = 0; }
    for (i = 0; i < n; i++) {
        PdfObj *e = c + 1 + i;
        *e = src[i];
        if (e->type == PDF_STRING) { pd_copy(b, src[i].v.str, src[i].n); e->v.str = b; b += (src[i].n + 4) & ~3u; }
    }
    return o->type == PDF_ARRAY ? c : c + 1;
}

/* ---- the operators ---------------------------------------------------------------- */
static u32 opc(const char *s)
{
    u32 v = 0;
    int i;
    for (i = 0; s[i]; i++) { if (i == 3) return 0xFFFFFFFF; v |= (u32)(u8)s[i] << (8 * i); }
    return v;
}

static void td(Dr *r, s64 x, s64 y)
{
    WMat t = { R_ONE, 0, 0, R_ONE, 0, 0 };
    t.e = x; t.f = y;
    wm_mul(&r->tlm, &t, &r->tlm);
    r->tm = r->tlm;
}

static void exec(Dr *r, PdfDraw *d, PdfOp *op)
{
    PdfObj *a = op->arg;
    int n = op->nargs;
    u32 c = opc(op->op);
    Gs *g = G;
    RPath *P = &r->path;
    s32 v[6], x[6];
    s64 w[6];
    int k;
    for (k = 0; k < 6; k++) v[k] = 0, w[k] = 0;
    for (k = 0; k < 6 && k < n; k++) v[5 - k] = pr_num(&a[n - 1 - k]), w[5 - k] = pd_wide(&a[n - 1 - k]);
#define V(m, i) v[6 - (m) + (i)]
#define W(m, i) w[6 - (m) + (i)]
    /* a path's points from its first one: far out on a big canvas they
     * are small again */
    if (!P->n && (c == 'm' || c == OP('r', 'e', 0)) && n >= 2) { r->ox = W(n >= 4 && c != 'm' ? 4 : 2, 0); r->oy = W(n >= 4 && c != 'm' ? 4 : 2, 1); }
    for (k = 0; k < 6; k++) x[k] = (s32)pd_move(0, 0, 0, 0, w[k] - (k & 1 ? r->oy : r->ox), 0x7FFF0000LL);
#define X(m, i) x[6 - (m) + (i)]
    if (!P->n && (c == 'l' || c == 'c' || c == 'v' || c == 'y')) rp_move(P, P->cx, P->cy);
    switch (c) {
    case OP('w', 0, 0): if (n >= 1) g->lw = V(1, 0); break;
    case OP('J', 0, 0): if (n >= 1) g->cap = (u8)clampi(V(1, 0) >> 16, 0, 2); break;
    case OP('j', 0, 0): if (n >= 1) g->join = (u8)clampi(V(1, 0) >> 16, 0, 2); break;
    case OP('M', 0, 0): if (n >= 1) g->miter = V(1, 0); break;
    case OP('d', 0, 0): if (n >= 2) dash(g, &a[n - 2], V(1, 0)); break;
    case OP('g', 's', 0): ext(r, op->res); break;
    case OP('q', 0, 0): push(r); break;
    case OP('Q', 0, 0): pop(r); break;
    case OP('c', 'm', 0):
        if (n >= 6) { WMat m; m.a = v[0]; m.b = v[1]; m.c = v[2]; m.d = v[3]; m.e = w[4]; m.f = w[5]; wm_mul(&g->ctm, &m, &g->ctm); }
        break;
    case OP('m', 0, 0): if (n >= 2) rp_move(P, X(2, 0), X(2, 1)); break;
    case OP('l', 0, 0): if (n >= 2) rp_line(P, X(2, 0), X(2, 1)); break;
    case OP('c', 0, 0): if (n >= 6) rp_cubic(P, x[0], x[1], x[2], x[3], x[4], x[5]); break;
    case OP('v', 0, 0): if (n >= 4) rp_cubic(P, P->cx, P->cy, x[2], x[3], x[4], x[5]); break;
    case OP('y', 0, 0): if (n >= 4) rp_cubic(P, x[2], x[3], x[4], x[5], x[4], x[5]); break;
    case OP('h', 0, 0): rp_close(P); break;
    case OP('r', 'e', 0): if (n >= 4) rp_rect(P, x[2], x[3], v[4], v[5]); break;
    case OP('S', 0, 0): paint(r, 0, 0, 1); break;
    case OP('s', 0, 0): rp_close(P); paint(r, 0, 0, 1); break;
    case OP('f', 0, 0): case OP('F', 0, 0): paint(r, 1, 0, 0); break;
    case OP('f', '*', 0): paint(r, 1, 1, 0); break;
    case OP('B', 0, 0): paint(r, 1, 0, 1); break;
    case OP('B', '*', 0): paint(r, 1, 1, 1); break;
    case OP('b', 0, 0): rp_close(P); paint(r, 1, 0, 1); break;
    case OP('b', '*', 0): rp_close(P); paint(r, 1, 1, 1); break;
    case OP('n', 0, 0): paint(r, 0, 0, 0); break;
    case OP('W', 0, 0): r->clipping = 1; r->clip_eo = 0; break;
    case OP('W', '*', 0): r->clipping = 1; r->clip_eo = 1; break;
    /* text */
    case OP('B', 'T', 0):
        r->tm.a = r->tm.d = R_ONE; r->tm.b = r->tm.c = r->tm.e = r->tm.f = 0; r->tlm = r->tm;
        r->tclipn = 0; rp_init(&r->tclip, r->tclip.v, TPATHW);
        break;
    case OP('E', 'T', 0):
        if (r->tclipn && g->mode >= 4) clip(r, &r->tclip, &ID, 0);
        r->tclipn = 0;
        break;
    case OP('T', 'c', 0): if (n >= 1) g->tc = V(1, 0); break;
    case OP('T', 'w', 0): if (n >= 1) g->tw = V(1, 0); break;
    case OP('T', 'z', 0): if (n >= 1) g->th = V(1, 0) / 100; break;
    case OP('T', 'L', 0): if (n >= 1) g->tl = V(1, 0); break;
    case OP('T', 's', 0): if (n >= 1) g->rise = V(1, 0); break;
    case OP('T', 'r', 0): if (n >= 1) g->mode = (u8)clampi(V(1, 0) >> 16, 0, 7); break;
    case OP('T', 'f', 0): if (n >= 2) { g->font = font_get(r, op->font, op->res); g->size = V(1, 0); } break;
    case OP('T', 'd', 0): if (n >= 2) td(r, W(2, 0), W(2, 1)); break;
    case OP('T', 'D', 0): if (n >= 2) { g->tl = -V(2, 1); td(r, W(2, 0), W(2, 1)); } break;
    case OP('T', 'm', 0):
        if (n >= 6) { r->tm.a = v[0]; r->tm.b = v[1]; r->tm.c = v[2]; r->tm.d = v[3]; r->tm.e = w[4]; r->tm.f = w[5]; r->tlm = r->tm; }
        break;
    case OP('T', '*', 0): td(r, 0, -g->tl); break;
    case OP('T', 'j', 0): case OP('\'', 0, 0): case OP('"', 0, 0): case OP('T', 'J', 0): {
        PdfObj *s;
        u32 keep_sk = r->sk, i;
        if (!n) break;
        s = &a[n - 1];
        if (c == OP('"', 0, 0) && n >= 3) { g->tw = pr_num(&a[n - 3]); g->tc = pr_num(&a[n - 2]); }
        if (c == OP('\'', 0, 0) || c == OP('"', 0, 0)) td(r, 0, -g->tl);
        if (g->font && g->font->t3 && !(s = keep(r, s))) break;
        if (s->type == PDF_ARRAY) {
            for (i = 0; i < s->n; i++) {
                PdfObj *e = &s->v.a[i];
                if (e->type == PDF_STRING) show(r, e);
                else if (e->type == PDF_INT || e->type == PDF_REAL) { g = G; advance(r, fmul(-sdiv(pr_num(e), g->size, 1000 * 65536), g->th)); }
            }
        } else show(r, s);
        r->sk = keep_sk;
        break;
    }
    case OP('d', '0', 0): break;
    case OP('d', '1', 0): if (r->t3depth) r->uncol = 1; break;
    /* colour */
    case OP('C', 'S', 0): colour(r, op, 0, 1); break;
    case OP('c', 's', 0): colour(r, op, 1, 1); break;
    case OP('S', 'C', 0): case OP('S', 'C', 'N'): colour(r, op, 0, 0); break;
    case OP('s', 'c', 0): case OP('s', 'c', 'n'): colour(r, op, 1, 0); break;
    case OP('G', 0, 0): device(r, op, 0, K_GRAY, 1); break;
    case OP('g', 0, 0): device(r, op, 1, K_GRAY, 1); break;
    case OP('R', 'G', 0): device(r, op, 0, K_RGB, 3); break;
    case OP('r', 'g', 0): device(r, op, 1, K_RGB, 3); break;
    case OP('K', 0, 0): device(r, op, 0, K_CMYK, 4); break;
    case OP('k', 0, 0): device(r, op, 1, K_CMYK, 4); break;
    case OP('s', 'h', 0):
        if (op->res) {
            RPath *q = &r->gp;
            RClip *k2 = &r->R.clip;
            int gray = pr_shading(r, op->res);
            rp_init(q, q->v, TPATHW);
            rp_rect(q, k2->x0 << 16, k2->y0 << 16, (k2->x1 - k2->x0) << 16, (k2->y1 - k2->y0) << 16);
            pr_paint(r, gray); r->alpha = g->fa;
            r_fill(&r->R, q, &ID, 0);
        }
        break;
    case OP('B', 'I', 0): pr_image(r, 0, a, op->data, op->len, d->src[d->depth].res); break;
    case OP('D', 'o', 0): {
        PdfImage im;
        if (op->res && pdf_image(r->p, op->res, &im)) pr_image(r, op->res, 0, 0, 0, d->src[d->depth].res);
        break;
    }
    default: break;
    }
#undef V
#undef W
#undef X
}

static void run(Dr *r, PdfDraw *d)
{
    PdfOp op;
    int k = 0, depth = 0, bsp[PDF_DEPTH + 1], bov[PDF_DEPTH + 1];
    while (!r->stop && (k = pdf_draw_next(d, &op)) > 0) {
        if (!(++r->ops & 31) && r->progress) {
            u32 at = (u32)(r->outer->src[0].s - r->cstart);
            int pm = r->clen ? (int)(at / (r->clen / 1000 + 1)) : 0;
            if (r->progress(r->pctx, pm > 1000 ? 1000 : pm)) { r->stop = 1; break; }
        }
        if (op.depth > depth && op.op[0] == 'q' && !op.op[1]) {       /* into a form */
            depth = op.depth;
            if (depth <= PDF_DEPTH) { bsp[depth] = r->sp; bov[depth] = r->over; }
            push(r);
            if (pdf_isname(pdf_get(r->p, pdf_get(r->p, op.res, "Group"), "S"), "Transparency"))
                G->ga = G->sa = G->fa;         /* a group: what it paints, at the alpha it is painted with */
            continue;
        }
        if (op.depth < depth && op.op[0] == 'Q' && !op.op[1]) {       /* out of it */
            if (depth <= PDF_DEPTH) unwind(r, bsp[depth], bov[depth]);
            depth = op.depth;
            newpath(r);
            continue;
        }
        exec(r, d, &op);
    }
    if (k < 0) r->rough |= PDR_R_CUT;
}

/* ---- pages ----------------------------------------------------------------------- */
static int geom(Pdf *p, int page, s32 zoom, int w, int h, RMat *m, int *pw, int *ph, s32 *used)
{
    PdfPage pg;
    s32 b[4], W, H, s, t;
    s64 big;
    int k;
    if (!pdf_page(p, page, &pg)) return 0;
    for (k = 0; k < 4; k++) b[k] = pg.crop[2] > pg.crop[0] && pg.crop[3] > pg.crop[1] ? pg.crop[k] : pg.media[k];
    if (b[2] < b[0]) { t = b[0]; b[0] = b[2]; b[2] = t; }
    if (b[3] < b[1]) { t = b[1]; b[1] = b[3]; b[3] = t; }
    if (b[2] - b[0] < R_ONE || b[3] - b[1] < R_ONE) { b[0] = b[1] = 0; b[2] = 612 * R_ONE; b[3] = 792 * R_ONE; }
    W = b[2] - b[0]; H = b[3] - b[1];
    if (pg.rotate == 90 || pg.rotate == 270) { t = W; W = H; H = t; }
    if (zoom > 0) s = zoom;
    else {
        s = (s32)r_udiv((u64)(w > 0 ? w : 1) << 32, (u64)W);
        t = (s32)r_udiv((u64)(h > 0 ? h : 1) << 32, (u64)H);
        if (t < s) s = t;
    }
    big = (s64)r_udiv((u64)30000 << 32, (u64)(W > H ? W : H));
    if (s > big) s = (s32)big;
    if (s < 256) s = 256;
    *pw = (int)(((s64)W * s + 0x80000000LL) >> 32);
    *ph = (int)(((s64)H * s + 0x80000000LL) >> 32);
    if (used) *used = s;
    if (m) {
        /* y turned down, then the turn; the box's lowest corner to (0, 0) */
        k = pg.rotate / 90 & 3;
        m->a = k == 0 ? s : k == 2 ? -s : 0; m->d = -m->a;
        m->b = m->c = k == 1 ? s : k == 3 ? -s : 0;
        m->e = -(fmul(m->a, m->a > 0 ? b[0] : b[2]) + fmul(m->c, m->c > 0 ? b[1] : b[3]));
        m->f = -(fmul(m->b, m->b > 0 ? b[0] : b[2]) + fmul(m->d, m->d > 0 ? b[1] : b[3]));
    }
    return 1;
}

int pdfdraw_size(Pdf *p, int page, s32 zoom, int w, int h, int *pw, int *ph, s32 *used)
{
    return geom(p, page, zoom, w, h, 0, pw, ph, used);
}

int pdfdraw_rough(const PdfDrawer *d) { return d->rough; }

PdfDrawer *pdfdraw_init(void *mem, u32 size, int (*letter)(int ch, u8 cols[5]))
{
    u8 *m = (u8 *)mem + ((8 - ((unsigned long)mem & 7)) & 7), *end = (u8 *)mem + size;
    Dr *r = (Dr *)m;
    u32 rest, i;
    if (size < (3u << 19)) return 0;
    zero(r, sizeof *r);
    m += (sizeof *r + 7) & ~7u;
    if (r_init(&r->R, m, 192 << 10)) return 0;
    m += 192 << 10;
    if (rg_init(&r->C, m, 320 << 10)) return 0;
    m += 320 << 10;
    rp_init(&r->path, (s32 *)m, PATHW); m += 4 * PATHW;
    rp_init(&r->tclip, (s32 *)m, TPATHW); m += 4 * TPATHW;
    rp_init(&r->gp, (s32 *)m, TPATHW); m += 4 * TPATHW;
    r->amem = m; r->asize = 64 << 10; m += 64 << 10;
    rest = (u32)(end - m) & ~7u;
    r->smem = m; r->ssize = rest / 5 * 2 & ~7u; m += r->ssize;
    r->scr = m; r->scrsize = rest - r->ssize;
    for (i = 0; i < 14; i++) rf_std14(&r->s14[i], (int)i, letter);
    r->R.span = sink; r->R.ctx = r;
    return r;
}

int pdfdraw_page(PdfDrawer *r, Pdf *p, int page, u8 *pix, int w, int h, int stride,
                 const PdfView *v, PdfProgress progress, void *ctx)
{
    PdfDraw d;
    RMat base;
    int pw, ph, x0, y0, x1, y1, y;
    Gs *g;
    if (!r || !p || !pix || w <= 0 || h <= 0 || w > 4096 || h > 4096 || stride < w) return PDR_NOPAGE;
    if (!geom(p, page, v ? v->zoom : 0, w, h, &base, &pw, &ph, 0)) return PDR_NOPAGE;
    if (v) { base.e -= v->x * R_ONE; base.f -= v->y * R_ONE; }
    x0 = v ? -v->x : 0; y0 = v ? -v->y : 0; x1 = x0 + pw; y1 = y0 + ph;
    x0 = clampi(x0, 0, w); x1 = clampi(x1, 0, w); y0 = clampi(y0, 0, h); y1 = clampi(y1, 0, h);
    for (y = y0; y < y1; y++) rfill8(pix + y * stride + x0, 255, (u32)(x1 - x0));
    if (r->p != p || r->sused > r->ssize / 4 * 3 || r->nstore > NSTORE - 8) { r->nstore = 0; r->sused = 0; }
    r->p = p; r->pix = pix; r->stride = stride;
    r->R.clip.x0 = x0; r->R.clip.y0 = y0; r->R.clip.x1 = x1; r->R.clip.y1 = y1; r->R.clip.mask = 0;
    r->sp = r->over = 0; r->sk = 0; r->nfont = 0; r->aused = 0; r->rough = 0; r->ops = 0; r->stop = 0;
    r->clipping = 0; r->tclipn = 0; r->uncol = 0; r->t3depth = 0; r->im = 0;
    r->progress = progress; r->pctx = ctx;
    g = &r->gs[0];
    zero(g, sizeof *g);
    g->ctm.a = base.a; g->ctm.b = base.b; g->ctm.c = base.c; g->ctm.d = base.d; g->ctm.e = base.e; g->ctm.f = base.f;
    r->ox = r->oy = 0;
    g->lw = R_ONE; g->miter = 10 * R_ONE; g->fa = g->sa = g->ga = 255; g->th = R_ONE;
    g->fcs.n = g->scs.n = 1;
    r->tm.a = r->tm.d = R_ONE; r->tlm = r->tm;
    newpath(r);
    if (!pdf_draw_begin(p, page, &d, PDF_ENTER_FORMS)) return PDR_NOPAGE;
    if (pdf_cut(p)) r->rough |= PDR_R_MEMORY;
    r->cstart = d.src[0].s; r->clen = (u32)(d.src[0].e - d.src[0].s);
    r->top = r->outer = &d;
    run(r, &d);
    r->top = r->outer = 0;
    return r->stop ? PDR_STOPPED : PDR_OK;
}

#pragma GCC pop_options
