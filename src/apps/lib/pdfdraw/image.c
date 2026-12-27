/* ===========================================================================
 * image.c -- colours to grays, gradients to one shade, pictures to the
 * page (ISO 32000-1, 8.6 colour spaces, 8.7 patterns and shadings, 7.10
 * functions, 8.9 images).
 *
 * A picture is decoded row by row and shrunk on the way, by averaging
 * boxes of its pixels, to no more pixels than it covers on the page (a
 * JPEG is first asked for 1/2, 1/4 or 1/8 of its size, which costs less
 * than decoding it whole).  The page then takes it through the raster's
 * filler: the image's square, transformed, filled, each pixel of it
 * looked up in the shrunk picture, so clips and smooth edges come free.
 * ===========================================================================
 */
#include "pdpriv.h"
#include "jpeg.h"

/* Built small: everything but the per-pixel work runs once a path or a glyph. */
#pragma GCC push_options
#pragma GCC optimize("Os")

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static s32 unit(s32 v) { return v < 0 ? 0 : v > R_ONE ? R_ONE : v; }
static int to255(s32 v) { return (int)(((s64)unit(v) * 255 + 32768) >> 16); }
static int is(const PdfObj *o, const char *a, const char *b) { return pdf_isname(o, a) || (b && pdf_isname(o, b)); }

/* ---- colour spaces ------------------------------------------------------------ */
int pr_cspace(Dr *r, PdfObj *o, PdfObj *res, Cs *cs, int depth)
{
    Pdf *p = r->p;
    PdfObj *nm;
    cs->kind = K_GRAY; cs->n = 1; cs->o = 0;
    if (!o || depth > 3) return 0;
    if (o->type == PDF_NAME) {
        if (is(o, "DeviceGray", "G") || is(o, "CalGray", 0)) return 1;
        if (is(o, "DeviceRGB", "RGB") || is(o, "CalRGB", 0)) { cs->kind = K_RGB; cs->n = 3; return 1; }
        if (is(o, "DeviceCMYK", "CMYK")) { cs->kind = K_CMYK; cs->n = 4; return 1; }
        if (is(o, "Pattern", 0)) { cs->kind = K_PAT; cs->n = 0; return 1; }
        nm = pdf_get(p, pdf_get(p, res, "ColorSpace"), o->v.name);
        return nm && nm != o ? pr_cspace(r, nm, 0, cs, depth + 1) : 0;
    }
    if (o->type != PDF_ARRAY || !o->n) return 0;
    nm = pdf_at(p, o, 0);
    if (is(nm, "ICCBased", 0)) {
        int n = pdf_int(pdf_get(p, pdf_at(p, o, 1), "N"));
        cs->kind = (u8)(n == 3 ? K_RGB : n == 4 ? K_CMYK : K_GRAY); cs->n = (u8)(n == 3 || n == 4 ? n : 1);
    } else if (is(nm, "Lab", 0)) { cs->kind = K_LAB; cs->n = 3; }
    else if (is(nm, "Indexed", "I")) { cs->kind = K_IDX; cs->o = o; }
    else if (is(nm, "Separation", 0)) cs->kind = K_SEP;
    else if (is(nm, "DeviceN", 0)) {
        PdfObj *names = pdf_at(p, o, 1);
        cs->kind = K_SEP; cs->n = (u8)(names && names->type == PDF_ARRAY && names->n && names->n <= 8 ? names->n : 1);
    } else if (is(nm, "Pattern", 0)) {
        Cs b;
        pr_cspace(r, pdf_at(p, o, 1), res, &b, depth + 1);
        cs->kind = K_PAT; cs->n = o->n > 1 ? b.n : 0; cs->o = o;
    } else return pr_cspace(r, nm, res, cs, depth + 1);
    return 1;
}

static int luma(int R, int G, int B) { return (R * 77 + G * 150 + B * 29 + 128) >> 8; }

static int palette(Dr *r, PdfObj *arr, u8 *pal);

int pr_gray(Dr *r, const Cs *cs, const s32 *c)
{
    int k, s = 0;
    switch (cs->kind) {
    case K_RGB: return luma(to255(c[0]), to255(c[1]), to255(c[2]));
    case K_CMYK:
        return luma(255 - to255(c[0] + unit(c[3])), 255 - to255(c[1] + unit(c[3])), 255 - to255(c[2] + unit(c[3])));
    case K_LAB: return to255(c[0] / 100);
    case K_SEP:
        for (k = 0; k < cs->n; k++) s += to255(c[k]);
        return 255 - s / (cs->n ? cs->n : 1);
    case K_IDX: {
        u8 pal[256];
        int n = palette(r, cs->o, pal);
        return n ? pal[clampi(c[0] >> 16, 0, n - 1)] : 0;
    }
    case K_PAT: return 128;
    default: return to255(c[0]);
    }
}

/* An Indexed space's colours as grays: how many (0 if none). */
static int palette(Dr *r, PdfObj *arr, u8 *pal)
{
    Pdf *p = r->p;
    Cs base;
    PdfObj *lk;
    const u8 *b = 0;
    u32 len = 0;
    int hi, i, k;
    u8 *mark;
    if (!arr || arr->type != PDF_ARRAY || arr->n < 4) return 0;
    pr_cspace(r, pdf_at(p, arr, 1), 0, &base, 2);
    if (base.kind == K_IDX || base.kind == K_PAT) base.kind = K_GRAY, base.n = 1;
    hi = clampi(pdf_int(pdf_at(p, arr, 2)), 0, 255);
    mark = pr_mark(r);
    lk = pdf_at(p, arr, 3);
    if (lk && lk->type == PDF_STRING) b = lk->v.str, len = lk->n;
    else if (lk && lk->type == PDF_STREAM) b = pdf_stream(p, lk, &len, 0);
    for (i = 0; i <= hi; i++) {
        s32 c[8];
        for (k = 0; k < base.n && k < 8; k++) {
            u32 at = (u32)(i * base.n + k);
            c[k] = b && at < len ? b[at] * 257 : 0;
            if (base.kind == K_LAB && !k) c[k] *= 100;
        }
        pal[i] = (u8)pr_gray(r, &base, c);
    }
    for (; i < 256; i++) pal[i] = pal[hi];
    pr_release(r, mark);
    return hi + 1;
}

/* ---- functions and shadings: an average shade -------------------------------- */
static int fn(Dr *r, PdfObj *f, s32 t, s32 *out, int depth)
{
    Pdf *p = r->p;
    PdfObj *dom, *o, *o2;
    s32 d0 = 0, d1 = R_ONE;
    int type, n, k;
    if (!f || depth > 4) return 0;
    if (f->type == PDF_ARRAY) {
        for (k = n = 0; (u32)k < f->n && n < 8; k++) if (fn(r, pdf_at(p, f, (u32)k), t, out + n, depth + 1)) n++;
        return n;
    }
    type = pdf_int(pdf_get(p, f, "FunctionType"));
    dom = pdf_get(p, f, "Domain");
    if (dom && dom->type == PDF_ARRAY && dom->n >= 2) { d0 = pr_num(pdf_at(p, dom, 0)); d1 = pr_num(pdf_at(p, dom, 1)); }
    if (t < d0) t = d0;
    if (t > d1) t = d1;
    if (type == 2) {
        s32 N = pr_num(pdf_get(p, f, "N")), x = t;
        o = pdf_get(p, f, "C0"); o2 = pdf_get(p, f, "C1");
        if (N == 2 * R_ONE) x = fmul(t, t);
        n = o && o->type == PDF_ARRAY ? (int)o->n : o2 && o2->type == PDF_ARRAY ? (int)o2->n : 1;
        for (k = 0; k < n && k < 8; k++) {
            s32 a = o && o->type == PDF_ARRAY ? pr_num(pdf_at(p, o, (u32)k)) : 0;
            s32 b = o2 && o2->type == PDF_ARRAY ? pr_num(pdf_at(p, o2, (u32)k)) : R_ONE;
            out[k] = a + fmul(x, b - a);
        }
        return k;
    }
    if (type == 3) {
        PdfObj *fs = pdf_get(p, f, "Functions"), *bd = pdf_get(p, f, "Bounds"), *en = pdf_get(p, f, "Encode");
        s32 lo = d0, hi = d1, e0, e1;
        int nb = bd && bd->type == PDF_ARRAY ? (int)bd->n : 0;
        for (k = 0; k < nb; k++) { s32 b = pr_num(pdf_at(p, bd, (u32)k)); if (t < b) { hi = b; break; } lo = b; }
        e0 = pr_num(pdf_at(p, en, (u32)(2 * k))); e1 = pr_num(pdf_at(p, en, (u32)(2 * k + 1)));
        if (!en) e0 = 0, e1 = R_ONE;
        return fn(r, pdf_at(p, fs, (u32)k), e0 + (hi > lo ? sdiv(t - lo, e1 - e0, hi - lo) : 0), out, depth + 1);
    }
    return 0;                            /* sampled and calculator functions: not read */
}

int pr_shading(Dr *r, PdfObj *sh)
{
    Pdf *p = r->p;
    Cs cs;
    PdfObj *f, *dom;
    s32 acc[8], out[8], t0 = 0, t1 = R_ONE;
    int k, i, n = 0;
    r->rough |= PDR_R_SHADE;
    if (!sh) return 192;
    pr_cspace(r, pdf_get(p, sh, "ColorSpace"), r->top->src[r->top->depth].res, &cs, 0);
    for (k = 0; k < 8; k++) acc[k] = 0;
    f = pdf_get(p, sh, "Function");
    dom = pdf_get(p, sh, "Domain");
    if (dom && dom->type == PDF_ARRAY && dom->n == 2) { t0 = pr_num(pdf_at(p, dom, 0)); t1 = pr_num(pdf_at(p, dom, 1)); }
    if (f) {
        for (i = 0; i < 5; i++) {
            n = fn(r, f, t0 + (t1 - t0) / 4 * i, out, 0);
            for (k = 0; k < n; k++) acc[k] += out[k] / 5;
        }
        if (n) return pr_gray(r, &cs, acc);
    }
    return 192;
}

int pr_pattern(Dr *r, PdfObj *pat, const Cs *cs, const s32 *c, int n)
{
    Pdf *p = r->p;
    r->rough |= PDR_R_SHADE;
    if (pdf_int(pdf_get(p, pat, "PatternType")) == 2) return pr_shading(r, pdf_get(p, pat, "Shading"));
    if (pdf_int(pdf_get(p, pat, "PaintType")) == 2 && cs->o && n > 0) {
        Cs b;
        pr_cspace(r, pdf_at(p, cs->o, 1), r->top->src[r->top->depth].res, &b, 1);
        return pr_gray(r, &b, c);
    }
    return 176;
}

/* ---- shrinking: boxes of pixels averaged --------------------------------------- */
typedef struct {
    u8 *t; int tw, th, sw, sh, ty, rows, inv;
    u32 *acc, *rc; u16 *xm;
} Box;

static int box_init(Dr *r, Box *b, u8 *t, int tw, int th, int sw, int sh)
{
    int x;
    b->t = t; b->tw = tw; b->th = th; b->sw = sw; b->sh = sh; b->ty = 0; b->rows = 0; b->inv = 0;
    b->acc = pr_alloc(r, (u32)tw * 4); b->rc = pr_alloc(r, (u32)tw * 4); b->xm = pr_alloc(r, (u32)sw * 2);
    if (!b->acc || !b->rc || !b->xm) return 0;
    for (x = 0; x < tw; x++) b->acc[x] = b->rc[x] = 0;
    for (x = 0; x < sw; x++) { b->xm[x] = (u16)((u32)x * (u32)tw / (u32)sw); b->rc[b->xm[x]]++; }
    for (x = 0; x < tw; x++) b->rc[x] = (65536 + b->rc[x] - 1) / (b->rc[x] ? b->rc[x] : 1);
    return 1;
}

#pragma GCC pop_options

static void box_flush(Box *b)
{
    u32 rr, v;
    int x;
    u8 *o;
    if (!b->rows || b->ty >= b->th) return;
    rr = (65536 + (u32)b->rows - 1) / (u32)b->rows;
    o = b->t + b->ty * b->tw;
    for (x = 0; x < b->tw; x++) {
        v = (u32)((((u64)b->acc[x] * b->rc[x] >> 16) * rr) >> 16);
        o[x] = (u8)(v > 255 ? 255 : v);
        if (b->inv) o[x] = (u8)(255 - o[x]);
        b->acc[x] = 0;
    }
    b->rows = 0;
}

static void box_row(Box *b, int sy, const u8 *px)
{
    int ty = (int)((u32)sy * (u32)b->th / (u32)b->sh), x;
    u32 *acc = b->acc;
    const u16 *xm = b->xm;
    if (ty != b->ty) { box_flush(b); b->ty = ty; }
    for (x = 0; x < b->sw; x++) acc[xm[x]] += px[x];
    b->rows++;
}

static int jrow(void *ctx, int y, const u8 *px, int w) { (void)w; box_row(ctx, y, px); return 0; }

#pragma GCC push_options
#pragma GCC optimize("Os")

/* ---- decoding ------------------------------------------------------------------ */
/* An inline image's bytes with its filters undone, in lib/pdf's cache. */
static u8 *inline_bytes(Dr *r, PdfObj *d, const u8 *data, u32 len, u32 *n, const char **left)
{
    Pdf *p = r->p;
    Filt plan[8];
    int nf, crypt;
    u8 *buf;
    nf = pd_plan(p, pdf_get(p, d, "Filter"), pdf_get(p, d, "DecodeParms"), plan, 8, &crypt);
    buf = pd_alloc(p, R_CACHE, len + 1);
    *left = 0; *n = len;
    if (!buf) return 0;
    pd_copy(buf, data, len);
    p->r[R_CACHE].top = buf + pd_round(len + 1);
    return nf ? pd_unfilter(p, buf, n, plan, nf, left) : buf;
}

/* The picture (stream x, or inline: dictionary d and bytes) shrunk into t
 * (tw x th).  mask: read as coverage (an /ImageMask): 255 where it paints.
 * 1, or 0 if it could not be read. */
static int load(Dr *r, PdfObj *d, const u8 *idata, u32 ilen, PdfObj *res, u8 *t, int tw, int th, int mask)
{
    Pdf *p = r->p;
    Cs cs;
    Box b;
    PdfObj *dec = pdf_get(p, d, "Decode");
    int w = pdf_int(pdf_get(p, d, "Width")), h = pdf_int(pdf_get(p, d, "Height"));
    int bpc = mask ? 1 : pdf_int(pdf_get(p, d, "BitsPerComponent")), ok = 0, n, k, y, x, maxv;
    u8 *mark = pr_mark(r), *buf, *row;
    u32 len, rb, keep = r->sk;
    const char *left;
    static u8 lut[8][256];
    if (!mask) pr_cspace(r, pdf_get(p, d, "ColorSpace"), res, &cs, 0);
    else cs.kind = K_GRAY, cs.n = 1;
    if (cs.kind == K_PAT) cs.kind = K_GRAY, cs.n = 1;
    n = cs.kind == K_IDX ? 1 : cs.n;
    if (bpc != 1 && bpc != 2 && bpc != 4 && bpc != 16) bpc = 8;
    rfill8(t, mask ? 0 : 255, (u32)tw * (u32)th);
    p->err = 0;
    buf = idata ? inline_bytes(r, d, idata, ilen, &len, &left) : pdf_stream(p, d, &len, &left);
    if (p->err == PDF_EMEMORY) r->rough |= PDR_R_MEMORY;     /* too big: none of it, or only its top */
    if (!buf) goto out;
    if (left) {
        JpegInfo ji;
        int s = 0;
        u32 need;
        void *work = 0;
        int rough = r->rough;
        if (!pd_streq(left, "DCTDecode") || jpeg_info(buf, len, &ji) != JPEG_OK) goto out;
        while (s < 3 && JPEG_SCALED(ji.w, s + 1) >= tw && JPEG_SCALED(ji.h, s + 1) >= th) s++;
        for (;; s++) {
            if (s > 3) goto out;
            need = jpeg_need(&ji, s, JPEG_GRAY);
            r->sk = keep;
            if (need && need < r->scrsize - r->sk && box_init(r, &b, t, tw, th, JPEG_SCALED(ji.w, s), JPEG_SCALED(ji.h, s))
                && (work = pr_alloc(r, need)) != 0) break;
        }
        r->rough = rough;
        b.inv = dec && dec->type == PDF_ARRAY && dec->n >= 2 && ji.comps != 4 && pr_num(pdf_at(p, dec, 0)) > pr_num(pdf_at(p, dec, 1));
        ok = jpeg_decode(&ji, buf, len, s, JPEG_GRAY, work, need, jrow, &b) >= 0;
        box_flush(&b);
        goto out;
    }
    if (w <= 0 || h <= 0 || n > 8) goto out;
    /* each component's samples to 0..255 (an Indexed one straight to its gray) */
    maxv = bpc == 16 ? 255 : (1 << bpc) - 1;
    {
        u8 pal[256];
        if (cs.kind == K_IDX && !palette(r, cs.o, pal)) goto out;
        for (k = 0; k < n; k++) {
            s32 lo = 0, hi = R_ONE;
            if (cs.kind == K_IDX) hi = maxv * R_ONE;
            if (cs.kind == K_LAB) { hi = 100 * R_ONE; }
            if (dec && dec->type == PDF_ARRAY && dec->n >= (u32)(2 * k + 2)) { lo = pr_num(pdf_at(p, dec, (u32)(2 * k))); hi = pr_num(pdf_at(p, dec, (u32)(2 * k + 1))); }
            for (x = 0; x <= maxv; x++) {
                s32 v = lo + sdiv(hi - lo, x, maxv);
                lut[k][x] = (u8)(mask ? (v < R_ONE / 2 ? 255 : 0) : cs.kind == K_IDX ? pal[clampi(v >> 16, 0, 255)]
                               : cs.kind == K_LAB ? (k ? 0 : to255(v / 100)) : to255(v));
            }
        }
    }
    rb = ((u32)w * (u32)n * (u32)bpc + 7) / 8;
    if (!box_init(r, &b, t, tw, th, w, h) || !(row = pr_alloc(r, (u32)w))) goto out;
    for (y = 0; y < h && (u32)(y + 1) * rb <= len; y++) {
        const u8 *s = buf + (u32)y * rb;
        u32 bit = 0;
        for (x = 0; x < w; x++) {
            int c[8];
            for (k = 0; k < n; k++) {
                int v;
                if (bpc == 8) v = s[bit >> 3];
                else if (bpc == 16) v = s[bit >> 3];
                else v = s[bit >> 3] >> (8 - bpc - (bit & 7)) & maxv;
                bit += (u32)bpc;
                c[k] = lut[k][v];
            }
            switch (cs.kind) {
            case K_RGB: c[0] = luma(c[0], c[1], c[2]); break;
            case K_CMYK: c[0] = luma(255 - clampi(c[0] + c[3], 0, 255), 255 - clampi(c[1] + c[3], 0, 255), 255 - clampi(c[2] + c[3], 0, 255)); break;
            case K_SEP: { int sum = 0; for (k = 0; k < n; k++) sum += c[k]; c[0] = 255 - sum / n; break; }
            default: break;
            }
            row[x] = (u8)c[0];
        }
        box_row(&b, y, row);
    }
    box_flush(&b);
    ok = 1;
out:
    r->sk = keep;
    pr_release(r, mark);
    return ok;
}

static s32 qdiv(s64 n, s64 d)
{
    u64 q;
    int neg = (n < 0) != (d < 0);
    if (!d) return 0;
    q = r_udiv((u64)(n < 0 ? -n : n), (u64)(d < 0 ? -d : d));
    if (q > 1u << 30) q = 1u << 30;
    return neg ? -(s32)q : (s32)q;
}

void pr_image(Dr *r, PdfObj *x, PdfObj *dict, const u8 *data, u32 len, PdfObj *res)
{
    Pdf *p = r->p;
    Gs *g = &r->gs[r->sp];
    RMat dev;
    const RMat *m = &dev;
    PdfObj *d = x ? x : dict, *im = pdf_get(p, d, "ImageMask"), *sm;
    int w = pdf_int(pdf_get(p, d, "Width")), h = pdf_int(pdf_get(p, d, "Height"));
    int mask = im && im->type == PDF_BOOL && im->v.i, tw, th, ok;
    s64 det;
    u32 keep = r->sk;
    u8 *t, *s = 0;
    RPath *q = &r->gp;
    pr_dev(&g->ctm, 0, 0, &dev);
    det = ((s64)m->a * m->d - (s64)m->b * m->c) >> 16;
    if (w <= 0 || h <= 0 || w > 32767 || h > 32767 || (det < 0 ? -det : det) < 4096) return;
    tw = (int)(r_isqrt((u64)((s64)m->a * m->a + (s64)m->b * m->b)) >> 16) + 1;
    th = (int)(r_isqrt((u64)((s64)m->c * m->c + (s64)m->d * m->d)) >> 16) + 1;
    if (tw > w) tw = w;
    if (th > h) th = h;
    while ((u32)tw * (u32)th > (r->scrsize - r->sk) / 3 && (tw > 1 || th > 1)) { tw = (tw + 1) / 2; th = (th + 1) / 2; }
    rp_init(q, q->v, TPATHW);
    rp_rect(q, 0, 0, R_ONE, R_ONE);
    r->alpha = g->fa;
    if (!(t = pr_alloc(r, (u32)tw * (u32)th))) return;
    ok = load(r, d, data, len, res, t, tw, th, mask);
    if (ok && x && !mask) {
        int stencil = 0;
        sm = pdf_get(p, x, "SMask");
        if (!sm || sm->type != PDF_STREAM) { sm = pdf_get(p, x, "Mask"); stencil = 1; }
        if (sm && sm->type == PDF_STREAM && (s = pr_alloc(r, (u32)tw * (u32)th)) != 0 && !load(r, sm, 0, 0, res, s, tw, th, stencil))
            s = 0;
    }
    if (!ok) {
        r->rough |= PDR_R_IMAGE;
        pr_paint(r, 0xE0);
        r_fill(&r->R, q, m, 0);
        r->sk = keep;
        return;
    }
    r->im = t; r->sm = s; r->imw = tw; r->imh = th; r->stencil = mask; r->gray = g->fg;
    r->ie = m->e; r->iff = m->f;
    r->ux = qdiv((s64)m->d * tw * 65536, det);
    r->uy = qdiv(-(s64)m->c * tw * 65536, det);
    r->vx = qdiv((s64)m->b * th * 65536, det);
    r->vy = qdiv(-(s64)m->a * th * 65536, det);
    r_fill(&r->R, q, m, 0);
    r->im = 0; r->sm = 0;
    r->sk = keep;
}

#pragma GCC pop_options
