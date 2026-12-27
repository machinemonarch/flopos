/* ===========================================================================
 * font.c -- which font a file is, TrueType's glyphs, and the standard 14.
 *
 * TrueType outlines are quadratic curves through on- and off-curve points
 * (two off-curve points in a row have an on-curve one halfway between),
 * made cubics here; a composite glyph is other glyphs moved, scaled or
 * turned, at most 8 deep and 256 pieces in all.  Fonts cut down for a PDF
 * may lack every table but glyf, loca and head; what is missing is
 * guessed or done without.  No hinting: on a page of gray, smooth letters
 * read better than snapped ones.
 *
 * A PDF that names one of the standard fourteen without carrying it gets
 * Adobe's widths from gen/tables.h, and letters drawn from FLOPOS's own
 * five-by-eight font, square by square, scaled into each letter's width.
 * ===========================================================================
 */
#include "rpriv.h"
#pragma GCC optimize("Os")       /* small over fast: read once a glyph, the cache keeps the result */
#include "gen/tables.h"

#define TAG(a, b, c, d) ((u32)(a) << 24 | (u32)(b) << 16 | (u32)(c) << 8 | (u32)(d))
static u32 s_ids;

/* ---- numbers in text (CFF's packed reals and PostScript's) -------------
 * Into fixed point with frac bits after the point, saturating. */
s32 r_real(const u8 *d, u32 n, u32 *pos, int frac, int ps)
{
    u64 m = 0, v;
    int ex = 0, ev = 0, eneg = 0, neg = 0, dot = 0, inexp = 0, k = 0, sh;
    for (;;) {
        int nib;
        if (ps) {
            int ch = *pos < n ? d[*pos] : ' ';
            if (ch >= '0' && ch <= '9') nib = ch - '0';
            else if (ch == '.') nib = 10;
            else if (ch == 'e' || ch == 'E') nib = (*pos + 1 < n && d[*pos + 1] == '-') ? 12 : 11;
            else if (ch == '-' && !k) nib = 14;
            else if (ch == '+' && !k) nib = 13;
            else break;
            ++*pos; if (nib == 12) ++*pos;
        } else {
            if (*pos >= n) break;
            nib = (k & 1) ? d[*pos] & 15 : d[*pos] >> 4;
            if (k & 1) ++*pos;
            if (nib == 15) { if (!(k & 1)) ++*pos; break; }
        }
        k++;
        if (nib < 10) {
            if (inexp) { if (ev < 1000) ev = ev * 10 + nib; }
            else if (m < 100000000000000000ull) { m = m * 10 + (u64)nib; if (dot) ex--; }
            else if (!dot) ex++;
        } else if (nib == 10) dot = 1;
        else if (nib == 11) inexp = 1;
        else if (nib == 12) inexp = eneg = 1;
        else if (nib == 14) neg = 1;
    }
    ex += eneg ? -ev : ev;
    /* m * 10^ex * 2^frac: keep m as large as it goes while dividing */
    v = m; sh = frac;
    for (; ex > 0; ex--) { if (v > ((u64)1 << 59)) return neg ? -0x7FFFFFFF : 0x7FFFFFFF; v *= 10; }
    for (; ex < 0; ex++) {
        while (sh > 0 && v < ((u64)1 << 59)) { v <<= 1; sh--; }
        v = r_udiv(v, 10);
    }
    while (sh > 0 && v < ((u64)1 << 62)) { v <<= 1; sh--; }
    if (sh > 0 || v > 0x7FFFFFFF) v = 0x7FFFFFFF;
    return neg ? -(s32)v : (s32)v;
}

/* ---- names --------------------------------------------------------------- */
const char *rf_std_name(int sid)
{
    const char *s = std_names;
    if (sid < 0 || sid > 390) return 0;
    while (sid--) while (*s++) ;
    return s;
}
int r_std_find(const char *name, int len)
{
    const char *s = std_names;
    int sid, i;
    for (sid = 0; sid <= 390; sid++) {
        for (i = 0; i < len && s[i] == name[i]; i++) ;
        if (i == len && !s[i]) return sid;
        while (*s++) ;
    }
    return -1;
}
int rf_std_code(int code) { return code >= 0 && code < 256 ? std_enc[code] : 0; }

/* ---- TrueType -------------------------------------------------------------- */
static int tt_open(RFont *f, const u8 *d, u32 n)
{
    u32 base = rd32(d, n, 0) == TAG('t', 't', 'c', 'f') ? rd32(d, n, 12) : 0, head = 0, maxp = 0, hhea = 0, cff = 0, cffn = 0;
    u32 ver = rd32(d, n, base);
    int nt = (int)rd16(d, n, base + 4), i, upm;
    f->t = d; f->tn = n;
    for (i = 0; i < nt; i++) {
        u32 r = base + 12 + 16 * (u32)i, tag = rd32(d, n, r), off = rd32(d, n, r + 8), len = rd32(d, n, r + 12);
        if (off >= n || r + 16 > n) continue;
        if (len > n - off) len = n - off;
        if (tag == TAG('h', 'e', 'a', 'd')) head = off;
        else if (tag == TAG('m', 'a', 'x', 'p')) maxp = off;
        else if (tag == TAG('h', 'h', 'e', 'a')) hhea = off;
        else if (tag == TAG('l', 'o', 'c', 'a')) { f->loca = off; f->locan = len; }
        else if (tag == TAG('g', 'l', 'y', 'f')) { f->glyf = off; f->glyfn = len; }
        else if (tag == TAG('h', 'm', 't', 'x')) { f->hmtx = off; f->hmtxn = len; }
        else if (tag == TAG('c', 'm', 'a', 'p')) { f->cmap = off; f->cmapn = len; }
        else if (tag == TAG('C', 'F', 'F', ' ')) { cff = off; cffn = len; }
    }
    if (ver == TAG('O', 'T', 'T', 'O') || (cff && !f->glyf)) return cff ? cff_open(f, d + cff, cffn) : -1;
    f->kind = RF_TTF;
    upm = head ? (int)rd16(d, n, head + 18) : 0;
    if (upm < 16 || upm > 16384) upm = 1000;
    f->fm[0] = f->fm[3] = (1 << 30) / upm;
    f->locfmt = head ? (int)rd16(d, n, head + 50) : f->locan > 4 * 65536u;
    f->nglyphs = (int)(f->locan / (f->locfmt ? 4 : 2)) - 1;
    if (maxp && (int)rd16(d, n, maxp + 4) < f->nglyphs) f->nglyphs = (int)rd16(d, n, maxp + 4);
    f->nhm = hhea ? (int)rd16(d, n, hhea + 34) : 0;
    if ((u32)f->nhm * 4 > f->hmtxn) f->nhm = (int)(f->hmtxn / 4);
    if (!f->glyf || f->nglyphs <= 0) return -1;
    return 0;
}

static s32 clamp30(s64 v) { return v > (1 << 30) ? 1 << 30 : v < -(1 << 30) ? -(1 << 30) : (s32)v; }

#define TT_MAX 4096
static s32 tt_x[TT_MAX], tt_y[TT_MAX];
static u8 tt_f[TT_MAX];

static int tt_simple(const u8 *g, u32 gn, int nc, const RMat *m, RPath *p)
{
    u32 pos = 10 + 2 * (u32)nc;
    int np, i, c, s = 0;
    s32 v;
    if (!nc) return 0;
    if (pos + 2 > gn) return -1;
    np = (int)rd16(g, gn, pos - 2) + 1;
    if (np > TT_MAX) return -1;
    pos += 2 + rd16(g, gn, pos);
    for (i = 0; i < np;) {
        u8 fl;
        if (pos >= gn) return -1;
        tt_f[i++] = fl = g[pos++];
        if (fl & 8) {
            int rep = (int)rd8(g, gn, pos++);
            while (rep-- && i < np) tt_f[i++] = fl;
        }
    }
    for (c = 0; c < 2; c++) {                    /* x, then y */
        s32 *out = c ? tt_y : tt_x;
        int sh = 2 << c, same = 16 << c;
        for (v = 0, i = 0; i < np; i++) {
            if (tt_f[i] & sh) { s32 dv = (s32)rd8(g, gn, pos++); v += (tt_f[i] & same) ? dv : -dv; }
            else if (!(tt_f[i] & same)) { v += (s32)(short)rd16(g, gn, pos); pos += 2; }
            out[i] = v;
        }
    }
    if (pos > gn + 1) return -1;
    for (i = 0; i < np; i++) {
        s32 x = tt_x[i], y = tt_y[i];
        tt_x[i] = clamp30((s64)m->a * x + (s64)m->c * y + m->e);
        tt_y[i] = clamp30((s64)m->b * x + (s64)m->d * y + m->f);
    }
    for (c = 0; c < nc; c++) {
        int e = (int)rd16(g, gn, 10 + 2 * (u32)c), k, first, last, off = 0;
        s32 sx, sy, qx = 0, qy = 0;
        if (e < s || e >= np) return -1;
        /* start on an on-curve point; if there is none, halfway between two */
        if (tt_f[s] & 1) { sx = tt_x[s]; sy = tt_y[s]; first = s + 1; last = e; }
        else if (tt_f[e] & 1) { sx = tt_x[e]; sy = tt_y[e]; first = s; last = e - 1; }
        else { sx = (tt_x[s] >> 1) + (tt_x[e] >> 1); sy = (tt_y[s] >> 1) + (tt_y[e] >> 1); first = s; last = e; }
        rp_move(p, sx, sy);
        for (k = first; k <= last; k++) {
            s32 x = tt_x[k], y = tt_y[k];
            if (tt_f[k] & 1) { if (off) rp_quad(p, qx, qy, x, y); else rp_line(p, x, y); off = 0; }
            else {
                if (off) rp_quad(p, qx, qy, (qx >> 1) + (x >> 1), (qy >> 1) + (y >> 1));
                qx = x; qy = y; off = 1;
            }
        }
        if (off) rp_quad(p, qx, qy, sx, sy);
        rp_close(p);
        s = e + 1;
    }
    return 0;
}

static int tt_glyph(RFont *f, int gid, int depth, const RMat *m, RPath *p, int *budget)
{
    const u8 *d = f->t;
    u32 n = f->tn, o0, o1, pos = 10, fl;
    const u8 *g;
    u32 gn;
    int nc;
    if (gid < 0 || gid >= f->nglyphs || depth > 8 || --*budget < 0) return -1;
    if (f->locfmt) { o0 = rd32(d, n, f->loca + 4 * (u32)gid); o1 = rd32(d, n, f->loca + 4 * (u32)gid + 4); }
    else { o0 = 2 * rd16(d, n, f->loca + 2 * (u32)gid); o1 = 2 * rd16(d, n, f->loca + 2 * (u32)gid + 2); }
    if (o1 > f->glyfn) o1 = f->glyfn;
    if (o0 + 10 > o1) return 0;
    g = d + f->glyf + o0; gn = o1 - o0;
    nc = (short)rd16(g, gn, 0);
    if (nc >= 0) return tt_simple(g, gn, nc, m, p);
    do {
        RMat cm = { R_ONE, 0, 0, R_ONE, 0, 0 }, t;
        s32 a1, a2;
        int sub, r;
        fl = rd16(g, gn, pos); sub = (int)rd16(g, gn, pos + 2); pos += 4;
        if (fl & 1) { a1 = (short)rd16(g, gn, pos); a2 = (short)rd16(g, gn, pos + 2); pos += 4; }
        else { a1 = (signed char)rd8(g, gn, pos); a2 = (signed char)rd8(g, gn, pos + 1); pos += 2; }
        if (fl & 8) { cm.a = cm.d = (short)rd16(g, gn, pos) << 2; pos += 2; }
        else if (fl & 0x40) { cm.a = (short)rd16(g, gn, pos) << 2; cm.d = (short)rd16(g, gn, pos + 2) << 2; pos += 4; }
        else if (fl & 0x80) {
            cm.a = (short)rd16(g, gn, pos) << 2; cm.b = (short)rd16(g, gn, pos + 2) << 2;
            cm.c = (short)rd16(g, gn, pos + 4) << 2; cm.d = (short)rd16(g, gn, pos + 6) << 2; pos += 8;
        }
        if (!(fl & 2)) a1 = a2 = 0;              /* matched points: not done, laid at the origin */
        if (fl & 0x800) { cm.e = cm.a * a1 + cm.c * a2; cm.f = cm.b * a1 + cm.d * a2; }   /* offsets scaled too */
        else { cm.e = a1 << 16; cm.f = a2 << 16; }
        rm_mul(&t, &cm, m);
        if ((r = tt_glyph(f, sub, depth + 1, &t, p, budget)) < 0) return r;
        if (pos > gn) return -1;
    } while (fl & 0x20);
    return 0;
}

int rf_cmap(RFont *f, int pid, int eid, u32 c)
{
    const u8 *d;
    u32 n, k, i, o, j, g = 0;
    if (f->kind == RF_STD14 || !f->cmap) return -1;
    d = f->t + f->cmap; n = f->cmapn; k = rd16(d, n, 2);
    for (i = 0; i < k && i < n / 8; i++) {
        if ((int)rd16(d, n, 4 + 8 * i) != pid || (int)rd16(d, n, 6 + 8 * i) != eid) continue;
        o = rd32(d, n, 8 + 8 * i);
        switch (rd16(d, n, o)) {
        case 0: g = c < 256 ? rd8(d, n, o + 6 + c) : 0; break;
        case 4: {
            u32 sx2 = rd16(d, n, o + 6) & ~1u, E = o + 14, S = E + sx2 + 2, D = S + sx2, R = D + sx2;
            for (j = 0; j < sx2 && j < n; j += 2)
                if (c <= rd16(d, n, E + j)) {
                    u32 st = rd16(d, n, S + j), ro = rd16(d, n, R + j), dl = rd16(d, n, D + j);
                    if (c < st) break;
                    if (!ro) g = (c + dl) & 0xFFFF;
                    else if ((g = rd16(d, n, R + j + ro + 2 * (c - st)))) g = (g + dl) & 0xFFFF;
                    break;
                }
            break;
        }
        case 6: { u32 fc = rd16(d, n, o + 6); if (c >= fc && c - fc < rd16(d, n, o + 8)) g = rd16(d, n, o + 10 + 2 * (c - fc)); break; }
        case 12:
            for (j = 0; j < rd32(d, n, o + 12) && j < n / 12; j++) {
                u32 e = o + 16 + 12 * j, a = rd32(d, n, e);
                if (c >= a && c <= rd32(d, n, e + 4)) { g = rd32(d, n, e + 8) + (c - a); break; }
            }
            break;
        }
        return g < (u32)f->nglyphs ? (int)g : 0;
    }
    return -1;
}

int rf_advance(RFont *f, int gid)
{
    if (f->kind != RF_TTF || !f->nhm || gid < 0) return -1;
    if (gid >= f->nhm) gid = f->nhm - 1;
    return (int)rd16(f->t, f->tn, f->hmtx + 4 * (u32)gid);
}

/* ---- every kind ----------------------------------------------------------- */
int rf_open(RFont *f, const u8 *d, u32 n, u8 *work, u32 wsize)
{
    u32 v = rd32(d, n, 0);
    u8 *z = (u8 *)f;
    u32 i;
    int r;
    for (i = 0; i < sizeof *f; i++) z[i] = 0;
    f->id = ++s_ids ? s_ids : ++s_ids;
    f->fm[0] = f->fm[3] = (1 << 30) / 1000;
    if (v == 0x00010000 || v == TAG('t', 'r', 'u', 'e') || v == TAG('t', 't', 'c', 'f') || v == TAG('O', 'T', 'T', 'O'))
        r = tt_open(f, d, n);
    else if (n > 4 && d[0] == 1 && d[2] >= 4 && d[3] >= 1 && d[3] <= 4) r = cff_open(f, d, n);
    else r = t1_open(f, d, n, work, wsize);
    f->ok = r >= 0;
    return f->ok ? 0 : -1;
}

void rf_std14(RFont *f, int which, int (*glyphfn)(int ch, u8 cols[5]))
{
    u8 *z = (u8 *)f;
    u32 i;
    for (i = 0; i < sizeof *f; i++) z[i] = 0;
    f->id = ++s_ids ? s_ids : ++s_ids;
    f->kind = RF_STD14; f->ok = 1; f->std = which; f->glyphfn = glyphfn;
    f->fm[0] = f->fm[3] = (1 << 30) / 1000;
}

int rf_outline(RFont *f, int gid, RPath *p, s32 *adv)
{
    s32 a = 0;
    int r = -1;
    if (f->ok) switch (f->kind) {
    case RF_TTF: {
        RMat m = { R_ONE, 0, 0, R_ONE, 0, 0 };
        int budget = 256;
        a = rf_advance(f, gid) << 16;
        r = tt_glyph(f, gid, 0, &m, p, &budget);
        break;
    }
    case RF_CFF: r = cff_outline(f, gid, p, &a); break;
    case RF_T1: r = t1_outline(f, gid, p, &a); break;
    case RF_STD14: r = s14_outline(f, gid, p, &a); break;
    }
    if (adv) *adv = a;
    return p->err ? -1 : r;
}

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
int rf_by_name(RFont *f, const char *name)
{
    if (!f->ok) return -1;
    if (f->kind == RF_CFF) return cff_by_name(f, name, slen(name));
    if (f->kind == RF_T1) return t1_by_name(f, name, slen(name));
    return -1;
}
int rf_by_code(RFont *f, int code)
{
    if (!f->ok || code < 0 || code > 255) return -1;
    if (f->kind == RF_CFF) return cff_by_code(f, code);
    if (f->kind == RF_T1) return t1_by_code(f, code);
    return -1;
}
int rf_by_cid(RFont *f, int cid) { return f->ok && f->kind == RF_CFF ? cff_by_cid(f, cid) : -1; }

void rf_matrix(const RFont *f, const RMat *t, RMat *o)
{
    RMat r;
    r.a = (s32)(((s64)f->fm[0] * t->a + (s64)f->fm[1] * t->c) >> 30);
    r.b = (s32)(((s64)f->fm[0] * t->b + (s64)f->fm[1] * t->d) >> 30);
    r.c = (s32)(((s64)f->fm[2] * t->a + (s64)f->fm[3] * t->c) >> 30);
    r.d = (s32)(((s64)f->fm[2] * t->b + (s64)f->fm[3] * t->d) >> 30);
    r.e = t->e; r.f = t->f;
    *o = r;
}

/* ---- the standard fourteen --------------------------------------------- */
static int has(const char *s, const char *w)
{
    int i, j;
    for (i = 0; s[i]; i++) {
        for (j = 0; w[j] && s[i + j]; j++) {
            int a = s[i + j], b = w[j];
            if (a >= 'A' && a <= 'Z') a += 32;
            if (a != b) break;
        }
        if (!w[j]) return 1;
    }
    return 0;
}
int rs14_find(const char *b)
{
    int i, st;
    if (!b) return -1;
    for (i = 0; i < 6 && b[i] >= 'A' && b[i] <= 'Z'; i++) ;
    if (i == 6 && b[6] == '+') b += 7;                         /* a subset's tag */
    if (has(b, "symbol")) return 12;
    if (has(b, "dingbat")) return 13;
    st = (has(b, "bold") || has(b, "black") || has(b, "heavy") || has(b, "semibold") || has(b, "demi"))
       + 2 * (has(b, "italic") || has(b, "oblique") || has(b, "slant"));
    if (has(b, "courier") || has(b, "mono") || has(b, "typewriter")) return st;
    if ((has(b, "times") || has(b, "roman") || has(b, "serif") || has(b, "georgia") || has(b, "garamond")
         || has(b, "book") || has(b, "minion") || has(b, "palatino") || has(b, "cambria")) && !has(b, "sans"))
        return 8 + st;
    return 4 + st;
}

int rs14_width(int w, u32 ch)
{
    int lo = 0, hi = (int)(sizeof s14_uni / sizeof *s14_uni) - 1, ix;
    if (w == 12 || w == 13) {
        if (ch < 32 || ch > 255) return -1;
        ix = (w == 12 ? s14_sym : s14_zap)[ch - 32];
        return ix ? s14_pal[ix] : -1;
    }
    if (w < 0 || w > 11) return -1;
    while (lo <= hi) {
        int m = (lo + hi) >> 1;
        if (s14_uni[m] == ch) {
            if (w < 4) return 600;
            ix = s14_lat[(w - 4) * (int)(sizeof s14_uni / sizeof *s14_uni) + m];
            return ix ? s14_pal[ix] : -1;
        }
        if (s14_uni[m] < ch) lo = m + 1; else hi = m - 1;
    }
    return -1;
}

/* A letter of FLOPOS's own font as squares: seven rows to the capitals'
 * height (700 of 1000), the eighth below the line; columns as wide as a
 * row is high (bolder for bold), squeezed into a narrow letter, centred
 * in its width, and leaned for italic. */
int s14_outline(RFont *f, int ch, RPath *p, s32 *adv)
{
    u8 col[5];
    int w = rs14_width(f->std, (u32)ch), c, c0 = 5, c1 = -1, r, cw, x0, fc;
    int bold = f->std == 1 || f->std == 3 || f->std == 5 || f->std == 7 || f->std == 9 || f->std == 11;
    int lean = f->std == 2 || f->std == 3 || f->std == 6 || f->std == 7 || f->std == 10 || f->std == 11;
    if (w < 0) w = 500;
    *adv = w << 16;
    fc = ch < 0x80 ? ch : a_from_unicode((u32)ch);
    if (!f->glyphfn || fc <= 0 || !f->glyphfn(fc, col)) return 0;
    for (c = 0; c < 5; c++) if (col[c]) { if (c < c0) c0 = c; c1 = c; }
    if (c1 < 0) return 0;
    cw = bold ? 115 : 92;
    if ((c1 - c0 + 1) * cw > w * 9 / 10) cw = w * 9 / 10 / (c1 - c0 + 1);
    x0 = (w - (c1 - c0 + 1) * cw) / 2;
    for (c = c0; c <= c1; c++)
        for (r = 0; r < 8; r++)
            if (col[c] >> r & 1) {
                s32 xa = (x0 + (c - c0) * cw) << 16, xb = xa + ((cw + (bold ? cw / 4 : 0)) << 16);
                s32 ya = (600 - 100 * r) << 16, yb = ya + (100 << 16), la = lean ? ya / 5 : 0, lb = lean ? yb / 5 : 0;
                rp_move(p, xa + la, ya); rp_line(p, xb + la, ya); rp_line(p, xb + lb, yb); rp_line(p, xa + lb, yb); rp_close(p);
            }
    return 0;
}
