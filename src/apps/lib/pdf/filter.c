/* ===========================================================================
 * filter.c -- undoing a stream's filters (ISO 32000-1, 7.4): Flate (with the
 * kernel's inflate) and LZW, both with PNG and TIFF predictors, ASCII85,
 * ASCIIHex and RunLength, one after another.  The image filters (DCT, JPX,
 * CCITT, JBIG2) are left for whoever draws the picture.
 *
 * Each pass writes into the free space above the input and the result is
 * moved down onto it, so a chain of filters needs no more memory than its
 * largest step.  A damaged stream gives what could be read of it.
 * ===========================================================================
 */
#include "pdfint.h"

static const char *const ABBR[] = {
    "AHx", "ASCIIHexDecode", "A85", "ASCII85Decode", "LZW", "LZWDecode", "Fl", "FlateDecode",
    "RL", "RunLengthDecode", "CCF", "CCITTFaxDecode", "DCT", "DCTDecode", 0
};

static s32 parm(Pdf *p, PdfObj *d, const char *k, s32 def)
{
    PdfObj *o = pdf_get(p, d, k);
    return o && o->type == PDF_INT ? o->v.i : def;
}

int pd_plan(Pdf *p, PdfObj *fl, PdfObj *parms, Filt *f, int max, int *crypt)
{
    int n = 0, i, k;
    u32 count = fl && fl->type == PDF_ARRAY ? fl->n : 1;
    *crypt = 0;
    if (!fl) return 0;
    for (i = 0; (u32)i < count && n < max; i++) {
        PdfObj *nm = fl->type == PDF_ARRAY ? pdf_at(p, fl, (u32)i) : fl;
        PdfObj *d = parms && parms->type == PDF_ARRAY ? pdf_at(p, parms, (u32)i) : parms;
        if (!nm || nm->type != PDF_NAME) continue;
        if (pd_streq(nm->v.name, "Crypt")) {
            PdfObj *cn = pdf_get(p, d, "Name");
            if (!cn || pdf_isname(cn, "Identity")) *crypt = 1;
            continue;
        }
        f[n].name = nm->v.name;
        for (k = 0; ABBR[k]; k += 2) if (pd_streq(nm->v.name, ABBR[k])) f[n].name = ABBR[k + 1];
        f[n].pred = parm(p, d, "Predictor", 1);
        f[n].colors = parm(p, d, "Colors", 1);
        f[n].bpc = parm(p, d, "BitsPerComponent", 8);
        f[n].cols = parm(p, d, "Columns", 1);
        f[n].early = parm(p, d, "EarlyChange", 1);
        n++;
    }
    return n;
}

/* ---- Flate ----------------------------------------------------------------- */
static void fill(u8 *d, int v, u32 n) { while (n--) *d++ = (u8)v; }

static int flate(Pdf *p, const u8 *in, u32 n, u8 *out, u32 cap)
{
    int r, k;
    u32 lim, best = 0, head, i, sn = n;
    u8 *tmp;
    const u8 *src = in;
    if (!p->io.inflate || !n) return 0;
    r = p->io.inflate(in, n, out, cap);
    if (r >= 0) return r;
    /* Damaged, cut short, its sum wrong, its header missing or too big for
     * the room: unpacked again with the sum let go, twice over memory filled
     * with 00 and with FF, so where the output stops shows.  With room to
     * spare (or no header) from a copy, its header made good and four bytes
     * more for one cut short. */
    head = (in[0] & 15) == 8 && n > 1 && !(((u32)in[0] << 8 | in[1]) % 31) && !(in[1] & 32) ? 0 : 2;
    if (head || cap / 4 >= n + 8) {
        if (cap < n + 8 + 64) { p->err = PDF_EMEMORY; return 0; }
        tmp = out + cap - (n + 8);
        cap -= n + 8;
        if (head) { tmp[0] = 0x78; tmp[1] = 0x9C; }
        pd_copy(tmp + head, in, n);
        fill(tmp + head + n, 0, 4);
        src = tmp; sn = n + head + 4;
    }
    lim = n < (1u << 22) ? n * 1032 + 1024 : cap;
    if (lim > cap) lim = cap;
    for (k = 0; k < 2; k++) {
        fill(out, k ? 0xFF : 0, lim);
        p->io.inflate(src, sn, out, lim);
        for (i = lim; i > best && out[i - 1] == (k ? 0xFF : 0); i--) { }
        if (i > best) best = i;
    }
    if (best + 258 >= lim && lim == cap) p->err = PDF_EMEMORY;   /* it filled the room (but a copy's length): cut short */
    return (int)best;                /* below best, both passes wrote the same bytes */
}

/* ---- LZW ---------------------------------------------------------------------- */
static int lzw(const u8 *in, u32 n, u8 *out, u32 cap, int early)
{
    /* the table sits at the top of the space given */
    u16 *pre, *len;
    u8 *suf;
    u32 bits = 9, next = 258, acc = 0, nb = 0, o = 0, i = 0;
    s32 prev = -1;
    if (cap < 4096 * 5 + 16) return 0;
    cap = (cap - 4096 * 5) & ~3u;
    pre = (u16 *)(out + cap); len = pre + 4096; suf = (u8 *)(len + 4096);
    for (;;) {
        u32 code, l, k, c;
        while (nb < bits) { if (i >= n) return (int)o; acc = acc << 8 | in[i++]; nb += 8; }
        code = (acc >> (nb - bits)) & ((1u << bits) - 1);
        nb -= bits;
        if (code == 256) { bits = 9; next = 258; prev = -1; continue; }
        if (code == 257) break;
        if (prev < 0) {
            if (code > 255 || o >= cap) break;
            out[o++] = (u8)code; prev = (s32)code;
            continue;
        }
        if (code > next || (code == next && next >= 4096)) break;
        /* the string for code (or for prev and its own first byte) */
        l = code < 256 ? 1 : code < next ? len[code] : (prev < 256 ? 1u : len[prev]) + 1;
        if (o + l > cap) break;
        if (code == next) {
            c = (u32)prev;
            k = l - 1;
        } else { c = code; k = l; }
        while (k > 1) { out[o + k - 1] = suf[c]; c = pre[c]; k--; }
        out[o] = (u8)c;
        if (code == next) out[o + l - 1] = out[o];
        if (next < 4096) {
            pre[next] = (u16)prev; suf[next] = out[o];
            len[next] = (u16)((prev < 256 ? 1 : len[prev]) + 1);
            next++;
            if (next + (u32)early >= (1u << bits) && bits < 12) bits++;
        }
        o += l;
        prev = (s32)code;
    }
    return (int)o;
}

/* ---- the ASCII ones and RunLength --------------------------------------------------- */
static int white(int c) { return c == 0 || c == 9 || c == 10 || c == 12 || c == 13 || c == 32; }

static int a85(const u8 *in, u32 n, u8 *out, u32 cap)
{
    u32 v = 0, k = 0, o = 0, i, j;
    for (i = 0; i < n; i++) {
        int c = in[i];
        if (white(c)) continue;
        if (c == '~') break;
        if (c == 'z' && !k) { for (j = 0; j < 4 && o < cap; j++) out[o++] = 0; continue; }
        if (c < '!' || c > 'u') continue;
        v = v * 85 + (u32)(c - '!');
        if (++k == 5) {
            for (j = 0; j < 4 && o < cap; j++) out[o++] = (u8)(v >> (24 - 8 * j));
            v = k = 0;
        }
    }
    if (k > 1) {
        u32 m = k;
        while (k < 5) { v = v * 85 + 84; k++; }
        for (j = 0; j + 1 < m && o < cap; j++) out[o++] = (u8)(v >> (24 - 8 * j));
    }
    return (int)o;
}

static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c |= 32;
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static int ahx(const u8 *in, u32 n, u8 *out, u32 cap)
{
    u32 o = 0, i;
    int hi = -1;
    for (i = 0; i < n && in[i] != '>'; i++) {
        int v = hexval(in[i]);
        if (v < 0) continue;
        if (hi < 0) hi = v;
        else { if (o < cap) out[o++] = (u8)(hi << 4 | v); hi = -1; }
    }
    if (hi >= 0 && o < cap) out[o++] = (u8)(hi << 4);
    return (int)o;
}

static int rle(const u8 *in, u32 n, u8 *out, u32 cap)
{
    u32 o = 0, i = 0, k;
    while (i < n) {
        u32 c = in[i++];
        if (c == 128) break;
        if (c < 128) { for (k = 0; k <= c && i < n && o < cap; k++) out[o++] = in[i++]; }
        else if (i < n) { u8 b = in[i++]; for (k = 0; k < 257 - c && o < cap; k++) out[o++] = b; }
    }
    return (int)o;
}

/* ---- predictors, in place ------------------------------------------------------------- */
static u32 predict(u8 *b, u32 n, const Filt *f)
{
    u32 colors = f->colors < 1 || f->colors > 32 ? 1 : (u32)f->colors;
    u32 bpc = f->bpc < 1 || f->bpc > 16 ? 8 : (u32)f->bpc;
    u32 cols = f->cols < 1 || f->cols > 1000000 ? 1 : (u32)f->cols;
    u32 bpp = (colors * bpc + 7) / 8, row = (colors * bpc * cols + 7) / 8, r, j;
    if (f->pred == 2) {                                     /* TIFF */
        if (bpc == 8)
            for (r = 0; r + row <= n; r += row)
                for (j = colors; j < row; j++) b[r + j] = (u8)(b[r + j] + b[r + j - colors]);
        else if (bpc == 16)
            for (r = 0; r + row <= n; r += row)
                for (j = 2 * colors; j + 1 < row; j += 2) {
                    u32 v = ((u32)b[r + j] << 8 | b[r + j + 1]) + ((u32)b[r + j - 2 * colors] << 8 | b[r + j - 2 * colors + 1]);
                    b[r + j] = (u8)(v >> 8); b[r + j + 1] = (u8)v;
                }
        return n;
    }
    if (f->pred < 10) return n;
    {                                                       /* PNG: a type byte before each row */
        u32 o = 0, i = 0;
        while (i < n) {
            u32 type = b[i++], have = n - i < row ? n - i : row;
            u8 *up = o >= row ? b + o - row : 0;
            for (j = 0; j < have; j++) {
                u32 x = b[i + j], a = j >= bpp ? b[o + j - bpp] : 0, u = up ? up[j] : 0,
                    c = up && j >= bpp ? up[j - bpp] : 0;
                switch (type) {
                case 1: x += a; break;
                case 2: x += u; break;
                case 3: x += (a + u) >> 1; break;
                case 4: {
                    s32 pa = (s32)u - (s32)c, pb = (s32)a - (s32)c, pc = pa + pb;
                    if (pa < 0) pa = -pa;
                    if (pb < 0) pb = -pb;
                    if (pc < 0) pc = -pc;
                    x += pa <= pb && pa <= pc ? a : pb <= pc ? u : c;
                    break;
                }
                }
                b[o + j] = (u8)x;
            }
            i += have; o += have;
        }
        return o;
    }
}

u8 *pd_unfilter(Pdf *p, u8 *buf, u32 *len, const Filt *f, int nf, const char **left)
{
    Region *g = &p->r[R_CACHE];
    int i;
    for (i = 0; i < nf; i++) {
        const char *nm = f[i].name;
        u8 *out = g->top;
        u32 cap = (u32)(g->hi - out);
        int m;
        if (cap < 16) { p->err = PDF_EMEMORY; return 0; }
        cap -= 4;
        if (pd_streq(nm, "FlateDecode")) m = flate(p, buf, *len, out, cap);
        else if (pd_streq(nm, "LZWDecode")) m = lzw(buf, *len, out, cap, f[i].early ? 1 : 0);
        else if (pd_streq(nm, "ASCII85Decode")) m = a85(buf, *len, out, cap);
        else if (pd_streq(nm, "ASCIIHexDecode")) m = ahx(buf, *len, out, cap);
        else if (pd_streq(nm, "RunLengthDecode")) m = rle(buf, *len, out, cap);
        else { if (left) *left = nm; break; }
        if (m < 0) m = 0;
        if (f[i].pred > 1 && (nm[0] == 'F' || nm[0] == 'L')) m = (int)predict(out, (u32)m, &f[i]);
        pd_copy(buf, out, (u32)m);
        *len = (u32)m;
        g->top = buf + pd_round((u32)m + 1);
    }
    return buf;
}
