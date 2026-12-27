/* ===========================================================================
 * font.c -- what a font's codes mean (ISO 32000-1, 9.6-9.10): the simple
 * fonts' encodings with their /Differences, glyph names to Unicode, the
 * /ToUnicode CMaps, composite (Type0) fonts with their CMaps and /W
 * widths, and the widths of the standard fonts that come without any.
 * A font is made ready once and kept for the whole file.
 * ===========================================================================
 */
#include "pdfint.h"
#include "gen/pdftab.h"

/* ---- encodings and glyph names ------------------------------------------------ */
u32 pd_enc_uni(int enc, int code)
{
    code &= 255;
    if (enc == 3 && code >= 0x18 && code < 0x20) return ENC_PDFDOC18[code - 0x18];
    if (code < 0x20) return 0;
    if (code < 0x7F) {
        if (enc == 0 && code == 0x27) return 0x2019;
        if (enc == 0 && code == 0x60) return 0x2018;
        return (u32)code;
    }
    if (code == 0x7F) return enc == 1 ? 0x2022 : 0;
    switch (enc) {
    case 0: return ENC_STD[code - 0x80];
    case 1: return ENC_WIN[code - 0x80];
    case 2: return ENC_MAC[code - 0x80];
    }
    return ENC_PDFDOC[code - 0x80];
}

static int hexrun(const char *s, int n, u32 *v)
{
    int i;
    *v = 0;
    for (i = 0; i < n; i++) {
        int c = s[i], d = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return 0;
        *v = *v << 4 | (u32)d;
    }
    return 1;
}

static u32 one_name(const char *s, u32 n)
{
    const char *g = GLYPH_NAMES;
    u32 i, k, v;
    if (!n) return 0;
    for (i = 0; i < GLYPH_N; i++) {
        for (k = 0; k < n && g[k] == s[k]; k++) { }
        if (k == n && !g[k]) return GLYPH_UNI[i];
        while (*g) g++;
        g++;
    }
    /* uniXXXX, uXXXX[XX] */
    if (n >= 7 && s[0] == 'u' && s[1] == 'n' && s[2] == 'i' && hexrun(s + 3, 4, &v)) return v;
    if (n >= 5 && n <= 7 && s[0] == 'u' && hexrun(s + 1, (int)n - 1, &v) && v < 0x110000) return v;
    /* the Cyrillic afii names: afii10017-49 the capitals, 10065-97 the small letters */
    if (n == 9 && s[0] == 'a' && s[1] == 'f' && s[2] == 'i' && s[3] == 'i' && s[4] == '1' && s[5] == '0' && s[6] == '0') {
        int d = (s[7] - '0') * 10 + (s[8] - '0'), base = d >= 65 ? 0x430 : 0x410, at = d >= 65 ? d - 65 : d - 17;
        if (at < 0 || at > 32) return 0;
        if (at == 6) return base == 0x410 ? 0x401 : 0x451;
        return (u32)(base + at - (at > 6));
    }
    return 0;
}

int pd_glyph_uni(const char *name, u32 out[3])
{
    u32 n = 0, k, start = 0;
    int c = 0;
    while (name[n] && name[n] != '.') n++;          /* "a.sc" is an "a" */
    for (k = 0; k <= n; k++) {                      /* "f_f_i": each part a character */
        if (k < n && name[k] != '_') continue;
        if (k > start) {
            u32 u = one_name(name + start, k - start);
            if (!u) return 0;
            if (c < 3) out[c++] = u;
        }
        start = k + 1;
    }
    return c;
}

/* ---- ranges: building, sorting, looking up ----------------------------------------- */
typedef struct { Range *r; u32 n, cap; u32 *multi; u32 nm, mcap; } Ranges;

static void add(Ranges *R, u32 lo, u32 hi, u32 to)
{
    if (R->r && R->n < R->cap) { R->r[R->n].lo = lo; R->r[R->n].hi = hi; R->r[R->n].to = to; }
    R->n++;
}

static u32 add_multi(Ranges *R, const u32 *cp, u32 k)
{
    u32 at = R->nm, i;
    if (R->multi && at + k + 1 <= R->mcap) { R->multi[at] = k; for (i = 0; i < k; i++) R->multi[at + 1 + i] = cp[i]; }
    R->nm += k + 1;
    return 0x80000000u | at;
}

static void sort(Range *r, u32 n)
{
    u32 gap, i, j;
    for (gap = n / 2; gap; gap = gap == 2 ? 1 : gap * 5 / 11)
        for (i = gap; i < n; i++) {
            Range t = r[i];
            for (j = i; j >= gap && r[j - gap].lo > t.lo; j -= gap) r[j] = r[j - gap];
            r[j] = t;
        }
}

static Range *find(Range *r, u32 n, u32 v)
{
    u32 lo = 0, hi = n;
    while (lo < hi) { u32 m = (lo + hi) / 2; if (r[m].lo <= v) lo = m + 1; else hi = m; }
    return lo && v <= r[lo - 1].hi ? &r[lo - 1] : 0;
}

/* ---- CMaps (9.7.5, 9.10.3) ------------------------------------------------------------ */
static u32 bytes_be(const PdfObj *o)
{
    u32 v = 0, i;
    for (i = 0; i < o->n && i < 4; i++) v = v << 8 | o->v.str[i];
    return v;
}

static u32 utf16(const u8 *s, u32 n, u32 out[3])
{
    u32 k = 0, i;
    for (i = 0; i + 1 < n && k < 3; i += 2) {
        u32 c = (u32)s[i] << 8 | s[i + 1];
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) {
            c = 0x10000 + ((c - 0xD800) << 10) + ((((u32)s[i + 2] << 8) | s[i + 3]) & 0x3FF);
            i += 2;
        }
        out[k++] = c;
    }
    if (n == 1) out[k++] = s[0];
    return k;
}

static u32 dest(Ranges *R, const PdfObj *d)
{
    u32 cp[3] = { 0, 0, 0 }, k = 0;
    if (d->type == PDF_STRING) k = utf16(d->v.str, d->n, cp);
    else if (d->type == PDF_NAME) k = (u32)pd_glyph_uni(d->v.name, cp);
    if (!k) return 0;
    return k == 1 ? cp[0] : add_multi(R, cp, k);
}

/* cid: 0 a ToUnicode map (bfchar, bfrange), 1 a code -> CID map (cidchar, cidrange) */
static void cmap(Pdf *p, PdfFont *f, const u8 *d, u32 n, int cid, Ranges *R)
{
    Lex l;
    PdfObj a, b, c, e;
    u8 *mark = p->r[R_OPS].top;
    int w = p->where;
    p->where = R_OPS;
    lx_mem(&l, p, d, n);
    while (lx_object(&l, &a, 1)) {
        p->r[R_OPS].top = mark;
        if (a.type != PDF_OP) continue;
        if (pd_streq(a.v.name, "begincodespacerange")) {
            while (lx_object(&l, &b, 1) && b.type == PDF_STRING && lx_object(&l, &c, 1) && c.type == PDF_STRING)
                if (f && f->ncs < 8 && b.n >= 1 && b.n <= 4) {
                    f->cslo[f->ncs] = bytes_be(&b); f->cshi[f->ncs] = bytes_be(&c); f->cslen[f->ncs++] = (u8)b.n;
                }
        } else if (pd_streq(a.v.name, cid ? "begincidchar" : "beginbfchar")) {
            while (lx_object(&l, &b, 1) && b.type == PDF_STRING && lx_object(&l, &c, 1)) {
                u32 code = bytes_be(&b);
                if (cid) { if (c.type == PDF_INT && c.v.i >= 0) add(R, code, code, (u32)c.v.i); }
                else { u32 t = dest(R, &c); if (t) add(R, code, code, t); }
            }
        } else if (pd_streq(a.v.name, cid ? "begincidrange" : "beginbfrange")) {
            while (lx_object(&l, &b, 1) && b.type == PDF_STRING && lx_object(&l, &c, 1) && c.type == PDF_STRING
                   && lx_object(&l, &e, 1)) {
                u32 lo = bytes_be(&b), hi = bytes_be(&c), i;
                if (hi < lo || hi - lo > 0x10000) continue;
                if (cid) { if (e.type == PDF_INT && e.v.i >= 0) add(R, lo, hi, (u32)e.v.i); }
                else if (e.type == PDF_ARRAY) {
                    for (i = 0; i < e.n && lo + i <= hi; i++) { u32 t = dest(R, &e.v.a[i]); if (t) add(R, lo + i, lo + i, t); }
                } else if (e.type == PDF_STRING) {
                    u32 cp[3] = { 0, 0, 0 }, k = utf16(e.v.str, e.n, cp);
                    if (k == 1) add(R, lo, hi, cp[0]);
                    else if (k > 1)                  /* several characters: the last one counts up */
                        for (i = 0; i <= hi - lo && i < 256; i++) { u32 q[3] = { cp[0], cp[1], cp[2] }; q[k - 1] += i; add(R, lo + i, lo + i, add_multi(R, q, k)); }
                }
            }
        }
    }
    p->r[R_OPS].top = mark;
    p->where = w;
}

/* A CMap stream (or none) made into sorted ranges in region rg. */
static Range *ranges(Pdf *p, PdfFont *f, PdfObj *s, int cid, int rg, u32 *count)
{
    Ranges R;
    u32 len;
    u8 *d = pdf_stream(p, s, &len, 0);
    *count = 0;
    if (!d) return 0;
    R.r = 0; R.n = R.nm = 0; R.cap = R.mcap = 0; R.multi = 0;
    cmap(p, f, d, len, cid, &R);                     /* counted */
    if (!R.n) return 0;
    R.cap = R.n; R.mcap = R.nm;
    R.r = pd_alloc(p, rg, R.cap * sizeof(Range));
    if (R.nm) R.multi = pd_alloc(p, rg, R.nm * 4);
    if (!R.r || (R.nm && !R.multi)) return 0;
    R.n = R.nm = 0;
    cmap(p, 0, d, len, cid, &R);                     /* filled */
    if (R.n > R.cap) R.n = R.cap;
    if (R.multi) f->multi = R.multi;
    sort(R.r, R.n);
    *count = R.n;
    return R.r;
}

/* ---- fonts --------------------------------------------------------------------------- */
static int has(const char *s, const char *w)
{
    u32 i, k;
    for (i = 0; s[i]; i++) {
        for (k = 0; w[k] && s[i + k] == w[k]; k++) { }
        if (!w[k]) return 1;
    }
    return 0;
}

static int starts(const char *s, const char *w) { while (*w && *s == *w) s++, w++; return !*w; }

static void widths_w(Pdf *p, PdfFont *f, PdfObj *wa, int rg)
{
    Ranges R;
    u32 i, pass;
    if (!wa || wa->type != PDF_ARRAY) return;
    R.r = 0; R.cap = 0;
    for (pass = 0; pass < 2; pass++) {
        R.n = 0;
        for (i = 0; i < wa->n; ) {
            PdfObj *a = pdf_at(p, wa, i), *b = pdf_at(p, wa, i + 1);
            if (!a || a->type != PDF_INT) { i++; continue; }
            if (b && b->type == PDF_ARRAY) {
                u32 k, c = (u32)a->v.i;
                for (k = 0; k < b->n; k++) {
                    s32 wv = pdf_int(pdf_at(p, b, k));
                    if (R.r && R.n && R.n <= R.cap && R.r[R.n - 1].hi == c + k - 1 && (s32)R.r[R.n - 1].to == wv) R.r[R.n - 1].hi++;
                    else add(&R, c + k, c + k, (u32)wv);
                }
                i += 2;
            } else {
                PdfObj *c = pdf_at(p, wa, i + 2);
                if (b && b->type == PDF_INT && c && b->v.i >= a->v.i) add(&R, (u32)a->v.i, (u32)b->v.i, (u32)pdf_int(c));
                i += 3;
            }
        }
        if (pass == 0) {
            if (!R.n) return;
            R.cap = R.n;
            R.r = pd_alloc(p, rg, R.cap * sizeof(Range));
            if (!R.r) return;
        }
    }
    if (R.n > R.cap) R.n = R.cap;
    sort(R.r, R.n);
    f->wid = R.r; f->nwid = R.n;
}

static void font_file(Pdf *p, PdfFont *f, PdfObj *desc)
{
    static const char *const ff[3] = { "FontFile", "FontFile2", "FontFile3" };
    int k;
    for (k = 0; k < 3; k++) {
        PdfObj *r = pd_rawget(desc, ff[k]);
        if (r && r->type == PDF_REF) { f->filenum = r->n; f->filekind = (u8)(k + 1); return; }
    }
}

static int font_bold(Pdf *p, const char *base, PdfObj *desc)
{
    PdfObj *wt = pdf_get(p, desc, "FontWeight");
    if (has(base, "Bold") || has(base, "Black") || has(base, "Heavy") || has(base, "Demi") || has(base, "Semibold")) return 1;
    if (wt && pdf_int(wt) >= 600) return 1;
    return (pdf_int(pdf_get(p, desc, "Flags")) >> 18) & 1;
}

static int enc_name(const PdfObj *o, int def)
{
    if (pdf_isname(o, "WinAnsiEncoding")) return 1;
    if (pdf_isname(o, "MacRomanEncoding")) return 2;
    if (pdf_isname(o, "StandardEncoding")) return 0;
    return def;
}

static void simple(Pdf *p, PdfFont *f, PdfObj *fd, PdfObj *desc, const char *base, int rg)
{
    PdfObj *enc = pdf_get(p, fd, "Encoding"), *wa = pdf_get(p, fd, "Widths"), *diff;
    int flags = pdf_int(pdf_get(p, desc, "Flags")), e = (flags & 4) || f->kind == PDF_FONT_TRUETYPE ? 1 : 0, c;
    s32 first = pdf_int(pdf_get(p, fd, "FirstChar"));
    u32 i;
    f->uni = pd_alloc(p, rg, 256 * 4);
    f->w = pd_alloc(p, rg, 256 * 2);
    if (!f->uni || !f->w) return;
    if (enc && enc->type == PDF_NAME) e = enc_name(enc, e);
    else if (enc && enc->type == PDF_DICT) e = enc_name(pdf_get(p, enc, "BaseEncoding"), f->kind == PDF_FONT_TRUETYPE ? 1 : 0);
    for (c = 0; c < 256; c++) f->uni[c] = pd_enc_uni(e, c);
    if (has(base, "Symbol") || has(base, "Dingbats")) for (c = 0; c < 256; c++) if (f->uni[c] > 0x7F) f->uni[c] = 0;
    diff = enc && enc->type == PDF_DICT ? pdf_get(p, enc, "Differences") : 0;
    if (diff && diff->type == PDF_ARRAY) {
        u32 code = 0;
        for (i = 0; i < diff->n; i++) {
            PdfObj *o = pdf_at(p, diff, i);
            u32 cp[3] = { 0, 0, 0 };
            int k;
            if (!o) continue;
            if (o->type == PDF_INT) { code = (u32)o->v.i; continue; }
            if (o->type != PDF_NAME) continue;
            if (code < 256) {
                k = pd_glyph_uni(o->v.name, cp);
                /* "f_f_i" and the like: the ligature's own character */
                if (k > 1 && cp[0] == 'f')
                    cp[0] = k == 2 ? (cp[1] == 'f' ? 0xFB00 : cp[1] == 'i' ? 0xFB01 : cp[1] == 'l' ? 0xFB02 : 'f')
                          : cp[1] == 'f' && cp[2] == 'i' ? 0xFB03 : cp[1] == 'f' && cp[2] == 'l' ? 0xFB04 : 'f';
                f->uni[code] = k ? cp[0] : 0;
            }
            code++;
        }
    }
    /* widths: as given, else the standard font's */
    for (c = 0; c < 256; c++) f->w[c] = -32768;
    f->dw = pdf_int(pdf_get(p, desc, "MissingWidth"));
    if (wa && wa->type == PDF_ARRAY) {
        for (i = 0; i < wa->n; i++) if (first + (s32)i >= 0 && first + (s32)i < 256) {
            s32 v = pdf_int(pdf_at(p, wa, i));
            f->w[first + i] = (s16)(v > 32767 ? 32767 : v < -32767 ? -32767 : v);
        }
    } else if (!f->type3) {
        for (c = 0; c < 256; c++) {
            u32 u = f->uni[c];
            if (f->std == 3) f->w[c] = 600;
            else if (u >= 32 && u < 127) f->w[c] = (s16)((f->std == 2 ? W_TIMES : W_HELV)[u - 32] * 4);
            else f->w[c] = f->std == 2 ? 500 : 556;
        }
    }
}

PdfFont *pd_font(Pdf *p, PdfObj *raw)
{
    PdfFont *f;
    PdfObj *fd, *desc, *bf, *st, *tu;
    u32 num = raw && raw->type == PDF_REF ? raw->n : 0;
    const char *base;
    int rg = R_PERM;
    for (f = num ? p->fonts : p->pagefonts; f; f = f->next)
        if (num ? f->num == num : f->dict == raw) { f->dict = pdf_resolve(p, raw); return f; }
    fd = pdf_resolve(p, raw);
    if (!fd || fd->type != PDF_DICT) return 0;
    if (!num || (u32)(p->r[R_PERM].hi - p->r[R_PERM].top) < 64 * 1024) rg = R_CACHE, num = 0;
    f = pd_alloc(p, rg, sizeof *f);
    if (!f) return 0;
    {   u8 *z = (u8 *)f; u32 i; for (i = 0; i < sizeof *f; i++) z[i] = 0; }
    f->num = num; f->dict = fd;
    st = pdf_get(p, fd, "Subtype");
    bf = pdf_get(p, fd, "BaseFont");
    base = bf && bf->type == PDF_NAME ? bf->v.name : "";
    if (base[0] && base[1] && base[2] && base[3] && base[4] && base[5] && base[6] == '+') base += 7;   /* a subset's tag */
    f->kind = pdf_isname(st, "Type0") ? PDF_FONT_TYPE0 : pdf_isname(st, "TrueType") ? PDF_FONT_TRUETYPE
            : pdf_isname(st, "Type3") ? PDF_FONT_TYPE3 : PDF_FONT_TYPE1;
    f->type3 = f->kind == PDF_FONT_TYPE3;
    f->std = starts(base, "Times") ? 2 : starts(base, "Courier") ? 3 : 1;
    if (f->kind == PDF_FONT_TYPE0) {
        PdfObj *enc = pdf_get(p, fd, "Encoding"), *dfa = pdf_get(p, fd, "DescendantFonts"), *df = pdf_at(p, dfa, 0);
        desc = pdf_get(p, df, "FontDescriptor");
        if (pdf_isname(enc, "Identity-V")) f->vertical = 1;
        if (enc && enc->type == PDF_NAME && starts(enc->v.name, "Uni") && (has(enc->v.name, "UCS2") || has(enc->v.name, "UTF16")))
            f->ucs2 = 1;
        if (enc && enc->type == PDF_NAME && enc->v.name[enc->v.name[0] ? pd_strlen(enc->v.name) - 1 : 0] == 'V') f->vertical = 1;
        if (enc && enc->type == PDF_STREAM) {
            PdfObj *wm = pdf_get(p, enc, "WMode");
            f->cid = ranges(p, f, enc, 1, rg, &f->ncid);
            if (wm && pdf_int(wm) == 1) f->vertical = 1;
        }
        f->dw = df && pdf_get(p, df, "DW") ? pdf_int(pdf_get(p, df, "DW")) : 1000;
        widths_w(p, f, pdf_get(p, df, "W"), rg);
        font_file(p, f, desc);
    } else {
        PdfObj *fm = pdf_get(p, fd, "FontMatrix");
        desc = pdf_get(p, fd, "FontDescriptor");
        f->fm = PDF_FX(0.001);
        if (f->type3 && fm && fm->type == PDF_ARRAY && fm->n >= 4) f->fm = pdf_fx(&fm->v.a[0]);
        simple(p, f, fd, desc, base, rg);
        font_file(p, f, desc);
    }
    f->bold = (u8)font_bold(p, base, desc);
    tu = pdf_get(p, fd, "ToUnicode");
    if (tu && tu->type == PDF_STREAM) {
        u8 ncs = f->ncs;
        PdfObj *enc = pdf_get(p, fd, "Encoding");
        f->map = ranges(p, f, tu, 0, rg, &f->nmap);
        /* the codes' lengths: the encoding's own CMap says; Identity and the
         * Unicode ones are two bytes; for another named CMap (not built in
         * here) the ToUnicode map's codespace is the best guess */
        if (ncs) f->ncs = ncs;
        else if (f->ucs2 || pdf_isname(enc, "Identity-H") || pdf_isname(enc, "Identity-V")) f->ncs = 0;
    }
    f->next = rg == R_PERM ? p->fonts : p->pagefonts;
    if (rg == R_PERM) p->fonts = f; else p->pagefonts = f;
    return f;
}

PdfFont *pdf_font(Pdf *p, PdfObj *fontdict) { return pd_font(p, fontdict); }
int pdf_font_kind(const PdfFont *f) { return f->kind; }
int pdf_font_bold(const PdfFont *f) { return f->bold; }

u8 *pdf_font_file(Pdf *p, PdfFont *f, u32 *len, int *which, const char **sub)
{
    PdfObj *s = f->filenum ? pdf_load(p, f->filenum) : 0, *st;
    *which = 0;
    if (sub) *sub = 0;
    if (!s || s->type != PDF_STREAM) return 0;
    *which = f->filekind;
    st = pdf_get(p, s, "Subtype");
    if (sub && st && st->type == PDF_NAME) *sub = st->v.name;
    return pdf_stream(p, s, len, 0);
}

/* How many bytes the next code takes: by the codespace ranges, byte by byte. */
static u32 code_len(const PdfFont *f, const u8 *s, u32 left)
{
    u32 k, n;
    if (!f->ncs) return left >= 2 ? 2 : left;
    for (n = 1; n <= 4 && n <= left; n++)
        for (k = 0; k < f->ncs; k++) {
            u32 b;
            if (f->cslen[k] != n) continue;
            for (b = 0; b < n; b++) {
                u32 lo = f->cslo[k] >> (8 * (n - 1 - b)) & 255, hi = f->cshi[k] >> (8 * (n - 1 - b)) & 255;
                if (s[b] < lo || s[b] > hi) break;
            }
            if (b == n) return n;
        }
    /* no range takes it: as long as the shortest range */
    for (n = 4, k = 0; k < f->ncs; k++) if (f->cslen[k] < n) n = f->cslen[k];
    return n <= left ? n : left;
}

static void put_uni(const PdfFont *f, u32 v, PdfGlyph *g)
{
    if (v & 0x80000000u) {
        const u32 *m = f->multi + (v & 0x7FFFFFFF);
        u32 k;
        if (!f->multi) return;
        for (k = 0; k < m[0] && k < 3; k++) g->uni[k] = m[1 + k];
        g->nuni = (u8)k;
    } else if (v) { g->uni[0] = v; g->nuni = 1; }
}

int pdf_font_next(Pdf *p, PdfFont *f, const u8 *s, u32 n, u32 *i, PdfGlyph *g)
{
    Range *r;
    s32 w;
    u32 len, k;
    (void)p;
    if (*i >= n) return 0;
    g->nuni = 0; g->uni[0] = g->uni[1] = g->uni[2] = 0;
    if (f->kind == PDF_FONT_TYPE0) {
        len = code_len(f, s + *i, n - *i);
        if (!len) len = 1;
        for (g->code = 0, k = 0; k < len; k++) g->code = g->code << 8 | s[*i + k];
        g->cid = g->code;
        if (f->ncid) g->cid = (r = find(f->cid, f->ncid, g->code)) != 0 ? r->to + (g->code - r->lo) : 0;
        r = f->nwid ? find(f->wid, f->nwid, g->cid) : 0;
        w = r ? (s32)r->to : f->dw;
    } else {
        len = 1;
        g->code = g->cid = s[*i];
        w = f->w ? f->w[g->code] : -32768;
        if (w == -32768) w = f->dw;
        if (f->uni) put_uni(f, f->uni[g->code], g);
    }
    g->bytes = (u8)len;
    *i += len;
    if (f->nmap && (r = find(f->map, f->nmap, g->code)) != 0) {
        u32 v = r->to;
        g->nuni = 0;
        if (v & 0x80000000u) put_uni(f, v, g);
        else put_uni(f, v + (g->code - r->lo), g);
    } else if (f->kind == PDF_FONT_TYPE0 && f->ucs2) { g->uni[0] = g->code; g->nuni = 1; }
    if (f->type3) g->width = (s32)(((s64)w * f->fm));
    else g->width = w > -32768 && w < 32768 ? (w * 65536 + (w >= 0 ? 500 : -500)) / 1000 : 0;
    return 1;
}
