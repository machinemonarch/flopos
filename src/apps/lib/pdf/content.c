/* ===========================================================================
 * content.c -- a page's drawing, one operator at a time (ISO 32000-1, 7.8,
 * 8.9.7 for inline images, 8.10 for forms): its operands, and the named
 * resource it uses looked up in the page's (or the form's) /Resources.
 * Forms can be walked into, as "q", their matrix as "cm", their own
 * operators, then "Q".  The text layer (text.c) runs on this; a renderer
 * will too.
 * ===========================================================================
 */
#include "pdfint.h"

/* A page's content: its streams one after another, a space between.  Each
 * is moved down onto the end of those before it, over what was loaded in
 * between (forgotten), so the page takes its streams' room only once. */
static u8 *contents(Pdf *p, PdfObj *page, u32 *len)
{
    PdfObj *c = pdf_get(p, page, "Contents"), *st;
    u8 *out = 0, *s;
    u32 total = 0, n, i;
    *len = 0;
    if (!c) return 0;
    if (c->type == PDF_STREAM) return pdf_stream(p, c, len, 0);
    if (c->type != PDF_ARRAY) return 0;
    for (i = 0; i < c->n; i++) {
        if (!(st = pdf_at(p, c, i)) || st->type != PDF_STREAM || !(s = pdf_stream(p, st, &n, 0))) continue;
        if (!out) { out = s; total = n; continue; }
        pd_release(p, out + total + 1);
        out[total++] = ' ';
        pd_copy(out + total, s, n);
        total += n;
        out[total] = 0;
        p->r[R_CACHE].top = out + total + 1;
    }
    *len = total;
    return out;
}

/* A stream's bytes as they lie in the file, by its /Length (an array's: all of them). */
static u32 packed(Pdf *p, PdfObj *c)
{
    PdfObj *s, *l;
    u32 i, n = 0, k = c && c->type == PDF_ARRAY ? c->n : 1;
    for (i = 0; i < k; i++)
        if ((s = c && c->type == PDF_ARRAY ? pdf_at(p, c, i) : c) != 0 && s->type == PDF_STREAM
            && (l = pdf_get(p, s, "Length")) != 0 && l->type == PDF_INT && l->v.i > 0) n += (u32)l->v.i;
    return n;
}

/* The page's content and the pictures it names, packed. */
static u32 page_size(Pdf *p, PdfPage *pg)
{
    PdfObj *x = pd_dict(pdf_get(p, pg->resources, "XObject"));
    u32 i, n = packed(p, pdf_get(p, pg->dict, "Contents"));
    for (i = 0; x && i < x->n; i++) n += packed(p, pdf_resolve(p, &x->v.a[2 * i + 1]));
    return n;
}

int pdf_draw_begin(Pdf *p, int index, PdfDraw *d, int flags)
{
    PdfPage pg;
    u32 len;
    u8 *s;
    int k;
    if (!(flags & PD_TEXT)) p->r[R_CACHE].hi = p->r[R_TEXT].hi;   /* drawing: the text's room is the cache's too */
    pd_maybe_flush(p);
    p->r[R_OPS].top = p->r[R_OPS].lo;
    d->p = p; d->depth = 0; d->flags = flags; d->pend = 0;
    /* a page too big for what the cache has left (by its and its
     * pictures' packed size, or when it did not fit): loaded again into all of it */
    for (k = 0; k < 2; k++) {
        p->err = 0;
        if (!pd_page_info(p, index, &pg)) return 0;
        if (!k && page_size(p, &pg) > (u32)(p->r[R_CACHE].hi - p->r[R_CACHE].top) / 6) { pd_flush(p); continue; }
        s = contents(p, pg.dict, &len);
        if (p->err != PDF_EMEMORY || k) break;
        pd_flush(p);
    }
    p->cut = p->err == PDF_EMEMORY;
    if (!s) { s = (u8 *)""; len = 0; }
    d->src[0].s = s; d->src[0].e = s + len; d->src[0].res = pg.resources; d->src[0].num = p->pages[index];
    lx_mem(&p->lx, p, s, len);
    return 1;
}

static PdfObj *resource(Pdf *p, PdfObj *res, const char *cat, const PdfObj *nm, PdfObj **raw)
{
    PdfObj *r;
    if (raw) *raw = 0;
    if (!nm || nm->type != PDF_NAME) return 0;
    r = pd_rawget(pdf_get(p, res, cat), nm->v.name);
    if (raw) *raw = r;
    return pdf_resolve(p, r);
}

static const char *const IMG_KEYS[] = {
    "W", "Width", "H", "Height", "BPC", "BitsPerComponent", "CS", "ColorSpace", "F", "Filter",
    "DP", "DecodeParms", "IM", "ImageMask", "D", "Decode", "I", "Interpolate", "L", "Length", 0
};
static const char *const IMG_VALS[] = {
    "G", "DeviceGray", "RGB", "DeviceRGB", "CMYK", "DeviceCMYK", "I", "Indexed", 0
};

static const char *full(const char *const *t, const char *n)
{
    int k;
    for (k = 0; t[k]; k += 2) if (pd_streq(n, t[k])) return t[k + 1];
    return n;
}

static int ws(int c) { return c == 0 || c == 9 || c == 10 || c == 12 || c == 13 || c == 32; }

/* BI ... ID: the dictionary; then the bytes, up to EI. */
static int inline_image(Pdf *p, PdfDraw *d, PdfOp *op)
{
    Lex *l = &p->lx;
    PdfObj o, *kv = p->stack + p->sp, *dict;
    u32 n = 0, base = p->sp, want = 0xFFFFFFFF;
    s32 w = 0, h = 0, bpc = 8, comps = 0, filt = 0;
    const u8 *start, *e;
    /* the stack's top kept above the pairs so far: a value that is itself
     * a dictionary or an array (/DP << ... >>) is built above them */
    while ((p->sp = base + n, lx_object(l, &o, 1))) {
        if (o.type == PDF_OP) { if (pd_streq(o.v.name, "ID")) break; continue; }
        if (!(n & 1) && o.type != PDF_NAME) continue;
        if (base + n < STACKN) {
            if (o.type == PDF_NAME) o.v.name = full(n & 1 ? IMG_VALS : IMG_KEYS, o.v.name);
            kv[n++] = o;
        }
    }
    if (n & 1) n--;
    dict = pd_alloc(p, R_OPS, sizeof *dict + n * sizeof(PdfObj));
    if (!dict) return -1;
    dict->type = PDF_DICT; dict->n = n / 2; dict->v.a = dict + 1;
    pd_copy(dict->v.a, kv, n * sizeof(PdfObj));
    {
        PdfObj *x;
        if ((x = pd_rawget(dict, "Width")) != 0) w = pdf_int(x);
        if ((x = pd_rawget(dict, "Height")) != 0) h = pdf_int(x);
        if ((x = pd_rawget(dict, "BitsPerComponent")) != 0) bpc = pdf_int(x);
        if ((x = pd_rawget(dict, "ImageMask")) != 0 && x->type == PDF_BOOL && x->v.i) comps = 1, bpc = 1;
        x = pd_rawget(dict, "ColorSpace");
        if (pdf_isname(x, "DeviceGray") || pdf_isname(x, "Indexed")) comps = 1;
        else if (pdf_isname(x, "DeviceRGB")) comps = 3;
        else if (pdf_isname(x, "DeviceCMYK")) comps = 4;
        else if (x && x->type == PDF_ARRAY && x->n && pdf_isname(&x->v.a[0], "Indexed")) comps = 1;
        filt = pd_rawget(dict, "Filter") != 0;
        if ((x = pd_rawget(dict, "Length")) != 0 && x->type == PDF_INT && x->v.i >= 0) want = (u32)x->v.i;
        else if (!filt && comps && w > 0 && h > 0 && bpc > 0 && bpc <= 16 && w < 65536 && h < 65536)
            want = (u32)((w * comps * bpc + 7) / 8) * (u32)h;
    }
    /* one white space after ID, then the bytes */
    if (l->s < l->e && ws(*l->s)) l->s++;
    start = l->s; e = l->e;
    if (want != 0xFFFFFFFF && want <= (u32)(e - start)) l->s = start + want;
    else {
        /* "EI" between white spaces, and what follows looks like operators */
        const u8 *q;
        for (q = start; q + 2 <= e; q++) {
            if (q[0] == 'E' && q[1] == 'I' && (q == start || ws(q[-1])) && (q + 2 == e || ws(q[2]))) {
                const u8 *t = q + 2;
                int ok = 1, k;
                for (k = 0; t + k < e && k < 32 && ok; k++) if (t[k] > 126 || (t[k] < 32 && !ws(t[k]))) ok = 0;
                if (ok) break;
            }
        }
        l->s = q < e ? q : e;
        if (l->s > start && ws(l->s[-1])) l->s--;
    }
    op->data = start; op->len = (u32)(l->s - start);
    /* past EI */
    while (l->s < l->e && ws(*l->s)) l->s++;
    if (l->e - l->s >= 2 && l->s[0] == 'E' && l->s[1] == 'I') l->s += 2;
    op->arg = dict; op->nargs = 1;
    p->sp = base;
    (void)d;
    return 1;
}

int pdf_draw_next(PdfDraw *d, PdfOp *op)
{
    Pdf *p = d->p;
    Lex *l = &p->lx;
    PdfObj o, *args;
    int n = 0;
    op->res = 0; op->font = 0; op->data = 0; op->len = 0; op->nargs = 0;
    p->r[R_OPS].top = p->r[R_OPS].lo;
    args = pd_alloc(p, R_OPS, PDF_OPS_MAX * sizeof(PdfObj));
    if (!args) return -1;
    op->arg = args;
    if (d->pend) {                       /* a form's matrix, after its "q" */
        d->pend = 0;
        pd_copy(args, d->m, sizeof d->m);
        op->op = "cm"; op->nargs = 6; op->depth = d->depth;
        return 1;
    }
    p->where = R_OPS;
    if (l->s != d->src[d->depth].s || l->e != d->src[d->depth].e)
        lx_mem(l, p, d->src[d->depth].s, (u32)(d->src[d->depth].e - d->src[d->depth].s));
    for (;;) {
        if (!lx_object(l, &o, 1)) {
            if (!d->depth) { d->src[0].s = l->s; p->where = R_CACHE; return 0; }
            d->depth--;                       /* the end of a form */
            lx_mem(l, p, d->src[d->depth].s, (u32)(d->src[d->depth].e - d->src[d->depth].s));
            op->op = "Q"; op->nargs = 0; op->depth = d->depth;
            p->where = R_CACHE;
            return 1;
        }
        if (o.type != PDF_OP) {
            if (n == PDF_OPS_MAX) { pd_copy(args, args + 1, (PDF_OPS_MAX - 1) * sizeof(PdfObj)); n--; }
            args[n++] = o;
            continue;
        }
        break;
    }
    p->where = R_CACHE;
    {
        u32 k = pd_strlen(o.v.name);
        char *nm = pd_alloc(p, R_OPS, k + 1);
        if (!nm) return -1;
        pd_copy(nm, o.v.name, k + 1);
        op->op = nm;
    }
    op->nargs = n;
    op->depth = d->depth;
    {
        const char *nm = op->op;
        PdfObj *res = d->src[d->depth].res, *raw;
        if (nm[0] == 'B' && nm[1] == 'I' && !nm[2]) {
            int r;
            p->where = R_OPS;
            r = inline_image(p, d, op);
            p->where = R_CACHE;
            d->src[d->depth].s = l->s;
            return r;
        }
        if (pd_streq(nm, "Tf") && n >= 2) {
            op->res = resource(p, res, "Font", &args[n - 2], &raw);
            if (op->res) op->font = pd_font(p, raw);
        } else if (pd_streq(nm, "Do") && n >= 1) {
            op->res = resource(p, res, "XObject", &args[n - 1], &raw);
            if ((d->flags & PDF_ENTER_FORMS) && op->res && op->res->type == PDF_STREAM && d->depth + 1 < PDF_DEPTH
                && pdf_isname(pdf_get(p, op->res, "Subtype"), "Form")) {
                u32 num = raw && raw->type == PDF_REF ? raw->n : 0, len, k;
                u8 *s;
                PdfObj *m = pdf_get(p, op->res, "Matrix"), *fr = pdf_get(p, op->res, "Resources");
                for (k = 0; k <= (u32)d->depth; k++) if (num && d->src[k].num == num) break;
                if (k > (u32)d->depth && (s = pdf_stream(p, op->res, &len, 0)) != 0) {
                    d->src[d->depth].s = l->s;
                    d->depth++;
                    d->src[d->depth].s = s; d->src[d->depth].e = s + len;
                    d->src[d->depth].res = fr && fr->type == PDF_DICT ? fr : res;
                    d->src[d->depth].num = num;
                    lx_mem(l, p, s, len);
                    if (m && m->type == PDF_ARRAY && m->n >= 6) {
                        for (k = 0; k < 6; k++) { d->m[k] = m->v.a[k]; if (d->m[k].type == PDF_REF) d->m[k].type = PDF_INT, d->m[k].v.i = 0; }
                        d->pend = 1;
                    }
                    op->op = "q"; op->nargs = 0; op->depth = d->depth;   /* op->res: the form */
                    return 1;
                }
            }
        } else if (pd_streq(nm, "gs") && n >= 1) op->res = resource(p, res, "ExtGState", &args[n - 1], 0);
        else if ((pd_streq(nm, "cs") || pd_streq(nm, "CS")) && n >= 1) op->res = resource(p, res, "ColorSpace", &args[n - 1], 0);
        else if (pd_streq(nm, "sh") && n >= 1) op->res = resource(p, res, "Shading", &args[n - 1], 0);
        else if ((pd_streq(nm, "scn") || pd_streq(nm, "SCN")) && n >= 1 && args[n - 1].type == PDF_NAME)
            op->res = resource(p, res, "Pattern", &args[n - 1], 0);
    }
    d->src[d->depth].s = l->s;
    return 1;
}

int pdf_image(Pdf *p, PdfObj *x, PdfImage *im)
{
    PdfObj *m;
    if (!x || x->type != PDF_STREAM || !pdf_isname(pdf_get(p, x, "Subtype"), "Image")) return 0;
    im->dict = x->v.a;
    im->w = pdf_int(pdf_get(p, x, "Width"));
    im->h = pdf_int(pdf_get(p, x, "Height"));
    m = pdf_get(p, x, "ImageMask");
    im->mask = m && m->type == PDF_BOOL && m->v.i;
    im->bpc = im->mask ? 1 : pdf_int(pdf_get(p, x, "BitsPerComponent"));
    im->colourspace = pdf_get(p, x, "ColorSpace");
    im->decode = pdf_get(p, x, "Decode");
    return im->w > 0 && im->h > 0;
}
