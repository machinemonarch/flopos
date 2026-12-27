/* ===========================================================================
 * cff.c -- CFF fonts (Type 1C, CID-keyed too) and their Type 2 charstrings.
 *
 * A CFF file is a few INDEXes (counted lists of byte strings) and DICTs
 * (numbers, then the key they belong to).  Each glyph is a little program
 * of relative moves, lines and cubic curves, sharing pieces ("subrs", one
 * list global, one per font or per CID font dict) it may call ten deep.
 * Hints are counted (their masks have to be stepped over) and otherwise
 * ignored.  An endchar with four numbers puts an accent on a base letter,
 * both found through the StandardEncoding.  Every offset is checked, the
 * operand stack holds 48, and a glyph runs at most 20000 operators.
 * ===========================================================================
 */
#include "rpriv.h"
#pragma GCC optimize("Os")       /* small over fast: read once a glyph, the cache keeps the result */

typedef struct { u32 off, count, osz, data; } Idx;

static int idx1(const RFont *f, u32 pos, Idx *x, u32 *end)
{
    u32 n = f->n, last;
    x->count = rd16(f->d, n, pos); x->osz = 0; x->off = x->data = 0;
    if (pos + 2 > n) return -1;
    if (!x->count) { if (end) *end = pos + 2; return 0; }
    x->osz = rd8(f->d, n, pos + 2);
    if (x->osz < 1 || x->osz > 4) return -1;
    x->off = pos + 3;
    if ((u64)x->off + (u64)(x->count + 1) * x->osz > n) return -1;
    x->data = x->off + (x->count + 1) * x->osz - 1;
    {
        u32 o = x->off + x->count * x->osz, k;
        for (last = 0, k = 0; k < x->osz; k++) last = last << 8 | f->d[o + k];
    }
    if (last > n - x->data) return -1;
    if (end) *end = x->data + last;
    return 0;
}
/* A broken INDEX reads as an empty one too, so no use of it reaches past */
static int idx(const RFont *f, u32 pos, Idx *x, u32 *end)
{
    if (idx1(f, pos, x, end)) { x->count = 0; return -1; }
    return 0;
}
static u32 ioff(const RFont *f, const Idx *x, u32 i)
{
    u32 v = 0, k, o = x->off + i * x->osz;
    for (k = 0; k < x->osz; k++) v = v << 8 | f->d[o + k];
    return v;
}
static int iget(const RFont *f, const Idx *x, u32 i, u32 *s, u32 *len)
{
    u32 a, b;
    if (i >= x->count) return -1;
    a = ioff(f, x, i); b = ioff(f, x, i + 1);
    if (a < 1 || b < a || b > f->n - x->data) return -1;
    *s = x->data + a; *len = b - a;
    return 0;
}

/* A DICT's numbers for one key (op, 12 x as 1200+x), each 16.16 (frac 16)
 * or as given; how many, or -1 if the key is not there. */
static int dict(const RFont *f, u32 s, u32 e, int op, s32 *v, int max, int frac)
{
    const u8 *d = f->d;
    s32 st[48];
    int sp = 0, i;
    if (e > f->n) e = f->n;
    while (s < e) {
        int b = d[s];
        if (b <= 21) {
            int k = b == 12 ? 1200 + (int)rd8(d, e, s + 1) : b;
            s += b == 12 ? 2 : 1;
            if (k == op) { for (i = 0; i < sp && i < max; i++) v[i] = st[i]; return sp; }
            sp = 0;
            continue;
        }
        if (b == 30) { s++; v[0] = r_real(d, e, &s, frac, 0); }
        else {
            s32 x;
            if (b >= 32 && b <= 246) { x = b - 139; s += 1; }
            else if (b >= 247 && b <= 250) { x = (b - 247) * 256 + (s32)rd8(d, e, s + 1) + 108; s += 2; }
            else if (b >= 251 && b <= 254) { x = -(b - 251) * 256 - (s32)rd8(d, e, s + 1) - 108; s += 2; }
            else if (b == 28) { x = (short)rd16(d, e, s + 1); s += 3; }
            else if (b == 29) { x = (s32)rd32(d, e, s + 1); s += 5; }
            else { s++; continue; }
            v[0] = frac >= 16 ? x << 16 << (frac - 16) : x;
        }
        if (sp < 48) st[sp++] = v[0];
    }
    return -1;
}
static u32 dint(const RFont *f, u32 s, u32 e, int op, u32 dflt)
{
    s32 v[2];
    return dict(f, s, e, op, v, 1, 0) >= 1 ? (u32)v[0] : dflt;
}

/* A Private DICT at (size, offset): its local subrs and widths. */
static void priv(RFont *f, u32 s, u32 e, u32 *lsub, s32 *nom, s32 *def)
{
    s32 v[2];
    u32 ps, pn;
    *lsub = 0; *nom = *def = 0;
    if (dict(f, s, e, 18, v, 2, 0) < 2) return;
    pn = (u32)v[0]; ps = (u32)v[1];
    if (ps >= f->n || pn > f->n - ps) return;
    if (dict(f, ps, ps + pn, 19, v, 1, 0) >= 1 && v[0] > 0) *lsub = ps + (u32)v[0];
    if (dict(f, ps, ps + pn, 20, v, 1, 16) >= 1) *def = v[0];
    if (dict(f, ps, ps + pn, 21, v, 1, 16) >= 1) *nom = v[0];
}

int cff_open(RFont *f, const u8 *d, u32 n)
{
    Idx x;
    u32 p, ts, tl;
    s32 fm[6];
    int k;
    f->kind = RF_CFF; f->d = d; f->n = n;
    if (n < 4 || d[0] != 1) return -1;
    if (idx(f, d[2], &x, &p) || idx(f, p, &x, &p)) return -1;          /* names, top DICTs */
    if (iget(f, &x, 0, &ts, &tl)) return -1;
    f->str = p;
    if (idx(f, p, &x, &p)) return -1;                                   /* strings */
    f->gsub = p;
    if (idx(f, p, &x, 0)) return -1;
    if (dint(f, ts, ts + tl, 1206, 2) != 2) return -1;                 /* Type 2 charstrings only */
    f->cs = dint(f, ts, ts + tl, 17, 0);
    if (!f->cs || idx(f, f->cs, &x, 0) || !x.count) return -1;
    f->nglyphs = (int)x.count;
    f->charset = dint(f, ts, ts + tl, 15, 0);
    f->enc = dint(f, ts, ts + tl, 16, 0);
    if ((k = dict(f, ts, ts + tl, 1207, fm, 6, 30)) >= 4) for (k = 0; k < 4; k++) f->fm[k] = fm[k];
    f->cid = dict(f, ts, ts + tl, 1230, fm, 3, 0) >= 0;
    if (f->cid) {
        f->fda = dint(f, ts, ts + tl, 1236, 0); f->fds = dint(f, ts, ts + tl, 1237, 0);
        if (!f->fda || idx(f, f->fda, &x, 0) || !x.count) return -1;
        f->nfd = (int)x.count;
    } else priv(f, ts, ts + tl, &f->lsub, &f->nominal, &f->defw);
    if (f->lsub && idx(f, f->lsub, &x, 0)) f->lsub = 0;
    return 0;
}

/* ---- charset and encodings ------------------------------------------- */
/* Walk the charset: a glyph's SID (or CID), or with want_sid the glyph. */
static int charset(RFont *f, int gid, int sid)
{
    const u8 *d = f->d;
    u32 n = f->n, p = f->charset, fmt;
    int g = 1;
    if (sid == 0 || gid == 0) return 0;
    if (f->charset <= 2) {                    /* ISOAdobe (and, wrongly but harmlessly, the expert sets) */
        if (gid > 0) return gid;
        return sid < f->nglyphs ? sid : -1;
    }
    fmt = rd8(d, n, p++);
    while (g < f->nglyphs && p < n) {
        u32 first = rd16(d, n, p), left = fmt == 0 ? 0 : fmt == 1 ? rd8(d, n, p + 2) : rd16(d, n, p + 2);
        p += fmt == 0 ? 2 : fmt == 1 ? 3 : 4;
        if (fmt > 2) return -1;
        if (gid > 0) { if ((u32)(gid - g) <= left) return (int)(first + (u32)(gid - g)); }
        else if ((u32)sid >= first && (u32)sid - first <= left && g + (int)((u32)sid - first) < f->nglyphs)
            return g + (int)((u32)sid - first);
        g += (int)left + 1;
    }
    return -1;
}
int cff_by_cid(RFont *f, int cid)
{
    int g;
    if (!f->cid) return cid >= 0 && cid < f->nglyphs ? cid : 0;
    g = charset(f, -1, cid);
    return g < 0 ? 0 : g;
}
int cff_by_name(RFont *f, const char *name, int len)
{
    int sid = r_std_find(name, len), g;
    if (sid < 0) {                            /* the font's own strings */
        Idx x;
        u32 i, s, l, k;
        if (idx(f, f->str, &x, 0)) return 0;
        for (i = 0; i < x.count; i++) {
            if (iget(f, &x, i, &s, &l) || l != (u32)len) continue;
            for (k = 0; k < l && f->d[s + k] == (u8)name[k]; k++) ;
            if (k == l) { sid = 391 + (int)i; break; }
        }
        if (sid < 0) return 0;
    }
    if (f->cid) return 0;
    g = charset(f, -1, sid);
    return g < 0 ? 0 : g;
}
int cff_by_code(RFont *f, int code)
{
    const u8 *d = f->d;
    u32 n = f->n, p = f->enc, fmt, k, i;
    int g;
    if (f->cid || f->enc == 1) return 0;
    if (f->enc == 0) { g = charset(f, -1, rf_std_code(code)); return g < 0 ? 0 : g; }
    fmt = rd8(d, n, p);
    k = rd8(d, n, p + 1);
    if ((fmt & 0x7F) == 0) {
        for (i = 0; i < k; i++) if ((int)rd8(d, n, p + 2 + i) == code) return (int)i + 1 < f->nglyphs ? (int)i + 1 : 0;
        p += 2 + k;
    } else if ((fmt & 0x7F) == 1) {
        for (g = 1, i = 0; i < k; i++) {
            u32 first = rd8(d, n, p + 2 + 2 * i), left = rd8(d, n, p + 3 + 2 * i);
            if ((u32)code >= first && (u32)code - first <= left) { g += code - (int)first; return g < f->nglyphs ? g : 0; }
            g += (int)left + 1;
        }
        p += 2 + 2 * k;
    } else return 0;
    if (fmt & 0x80)                           /* supplements: more codes for glyphs by SID */
        for (k = rd8(d, n, p), i = 0; i < k; i++)
            if ((int)rd8(d, n, p + 1 + 3 * i) == code) { g = charset(f, -1, (int)rd16(d, n, p + 2 + 3 * i)); return g < 0 ? 0 : g; }
    return 0;
}

/* ---- Type 2 charstrings ------------------------------------------------- */
typedef struct {
    RFont *f; RPath *p;
    s32 st[48]; int sp;
    s32 x, y, width;
    int stems, wdone, open, ops, seac;
    Idx gs, ls;
    s32 nominal, defw;
} T2;

static int bias(u32 n) { return n < 1240 ? 107 : n < 33900 ? 1131 : 32768; }
static void t2_move(T2 *t, s32 dx, s32 dy)
{
    if (t->open) rp_close(t->p);
    t->x += dx; t->y += dy; t->open = 1;
    rp_move(t->p, t->x, t->y);
}
static void t2_line(T2 *t, s32 dx, s32 dy)
{
    if (!t->open) t2_move(t, 0, 0);
    t->x += dx; t->y += dy;
    rp_line(t->p, t->x, t->y);
}
static void t2_curve(T2 *t, s32 a, s32 b, s32 c, s32 d, s32 e, s32 f)
{
    s32 x1 = t->x + a, y1 = t->y + b, x2 = x1 + c, y2 = y1 + d;
    if (!t->open) t2_move(t, 0, 0);
    t->x = x2 + e; t->y = y2 + f;
    rp_cubic(t->p, x1, y1, x2, y2, t->x, t->y);
}
/* The width rides in front of the first stack-clearing operator's numbers. */
static int t2_w(T2 *t, int extra)
{
    if (t->wdone) return 0;
    t->wdone = 1;
    if (extra) { t->width = t->nominal + t->st[0]; return 1; }
    t->width = t->defw;
    return 0;
}

static int t2_glyph(RFont *f, T2 *t, int gid, s32 ox, s32 oy);

static int t2_run(T2 *t, const u8 *d, u32 len, int depth)
{
    s32 *s = t->st;
    u32 i = 0;
    int b, k, r;
    if (depth > 10) return -1;
    while (i < len) {
        if (--t->ops < 0) return -1;
        b = d[i++];
        if (b >= 32 || b == 28 || b == 255) {
            s32 v;
            if (b <= 246 && b >= 32) v = (b - 139) << 16;
            else if (b <= 250 && b >= 247) { if (i >= len) return -1; v = ((b - 247) * 256 + d[i++] + 108) << 16; }
            else if (b <= 254 && b >= 251) { if (i >= len) return -1; v = (-(b - 251) * 256 - d[i++] - 108) << 16; }
            else if (b == 28) { if (i + 2 > len) return -1; v = (s32)(short)(d[i] << 8 | d[i + 1]) << 16; i += 2; }
            else { if (i + 4 > len) return -1; v = (s32)((u32)d[i] << 24 | (u32)d[i + 1] << 16 | (u32)d[i + 2] << 8 | d[i + 3]); i += 4; }
            if (t->sp >= 48) return -1;
            s[t->sp++] = v;
            continue;
        }
        k = 0;                                    /* where this operator's numbers start */
        switch (b) {
        case 1: case 3: case 18: case 23:         /* stems */
            k = t2_w(t, t->sp & 1);
            t->stems += (t->sp - k) / 2;
            break;
        case 19: case 20:                         /* hintmask, cntrmask: an implied vstem, then the mask */
            k = t2_w(t, t->sp & 1);
            t->stems += (t->sp - k) / 2;
            i += (u32)(t->stems + 7) / 8;
            break;
        case 21: k = t2_w(t, t->sp > 2); if (t->sp - k >= 2) t2_move(t, s[k], s[k + 1]); break;
        case 22: k = t2_w(t, t->sp > 1); if (t->sp - k >= 1) t2_move(t, s[k], 0); break;
        case 4: k = t2_w(t, t->sp > 1); if (t->sp - k >= 1) t2_move(t, 0, s[k]); break;
        case 5: for (; k + 2 <= t->sp; k += 2) t2_line(t, s[k], s[k + 1]); break;
        case 6: case 7: {
            int h = b == 6;
            for (; k < t->sp; k++, h = !h) t2_line(t, h ? s[k] : 0, h ? 0 : s[k]);
            break;
        }
        case 8: for (; k + 6 <= t->sp; k += 6) t2_curve(t, s[k], s[k + 1], s[k + 2], s[k + 3], s[k + 4], s[k + 5]); break;
        case 24:
            for (; t->sp - k >= 8; k += 6) t2_curve(t, s[k], s[k + 1], s[k + 2], s[k + 3], s[k + 4], s[k + 5]);
            if (t->sp - k >= 2) t2_line(t, s[k], s[k + 1]);
            break;
        case 25:
            for (; t->sp - k > 6 && t->sp - k >= 2; k += 2) t2_line(t, s[k], s[k + 1]);
            if (t->sp - k >= 6) t2_curve(t, s[k], s[k + 1], s[k + 2], s[k + 3], s[k + 4], s[k + 5]);
            break;
        case 26: case 27: {                       /* vvcurveto, hhcurveto */
            s32 e = 0;
            if (t->sp & 1) e = s[k++];
            for (; k + 4 <= t->sp; k += 4, e = 0)
                if (b == 26) t2_curve(t, e, s[k], s[k + 1], s[k + 2], 0, s[k + 3]);
                else t2_curve(t, s[k], e, s[k + 1], s[k + 2], s[k + 3], 0);
            break;
        }
        case 30: case 31: {                       /* vhcurveto, hvcurveto */
            int v = b == 30;
            for (; t->sp - k >= 4; v = !v) {
                s32 l = t->sp - k == 5 ? s[k + 4] : 0;
                if (v) t2_curve(t, 0, s[k], s[k + 1], s[k + 2], s[k + 3], l);
                else t2_curve(t, s[k], 0, s[k + 1], s[k + 2], l, s[k + 3]);
                k += t->sp - k == 5 ? 5 : 4;
            }
            break;
        }
        case 10: case 29: {                       /* callsubr, callgsubr */
            Idx *x = b == 10 ? &t->ls : &t->gs;
            u32 ss, sl;
            int n;
            if (!t->sp) return -1;
            n = (s[--t->sp] >> 16) + bias(x->count);
            if (n < 0 || iget(t->f, x, (u32)n, &ss, &sl)) return -1;
            if ((r = t2_run(t, t->f->d + ss, sl, depth + 1))) return r;
            continue;
        }
        case 11: return 0;                        /* return */
        case 14:                                  /* endchar, perhaps an accented letter */
            k = t2_w(t, t->sp == 1 || t->sp == 5);
            if (t->open) { rp_close(t->p); t->open = 0; }
            if (t->sp - k >= 4 && !t->seac) {
                s32 ax = s[k], ay = s[k + 1];
                int bc = charset(t->f, -1, rf_std_code(s[k + 2] >> 16)), ac = charset(t->f, -1, rf_std_code(s[k + 3] >> 16));
                t->seac = 1;
                if (bc <= 0 || ac <= 0 || t2_glyph(t->f, t, bc, 0, 0) < 0 || t2_glyph(t->f, t, ac, ax, ay) < 0) return -1;
            }
            return 1;
        case 12: {
            int e = i < len ? d[i++] : -1;
            switch (e) {
            case 35: if (t->sp >= 13) { t2_curve(t, s[0], s[1], s[2], s[3], s[4], s[5]); t2_curve(t, s[6], s[7], s[8], s[9], s[10], s[11]); } break;
            case 34: if (t->sp >= 7) { t2_curve(t, s[0], 0, s[1], s[2], s[3], 0); t2_curve(t, s[4], 0, s[5], -s[2], s[6], 0); } break;
            case 36: if (t->sp >= 9) { t2_curve(t, s[0], s[1], s[2], s[3], s[4], 0); t2_curve(t, s[5], 0, s[6], s[7], s[8], -(s[1] + s[3] + s[7])); } break;
            case 37: if (t->sp >= 11) {
                s32 dx = s[0] + s[2] + s[4] + s[6] + s[8], dy = s[1] + s[3] + s[5] + s[7] + s[9];
                t2_curve(t, s[0], s[1], s[2], s[3], s[4], s[5]);
                if (iabs(dx) > iabs(dy)) t2_curve(t, s[6], s[7], s[8], s[9], s[10], -dy);
                else t2_curve(t, s[6], s[7], s[8], s[9], -dx, s[10]);
            } break;
            /* the arithmetic, which nobody uses but which must not go wrong */
            case 9: if (t->sp >= 1) { s[t->sp - 1] = iabs(s[t->sp - 1]); } continue;
            case 14: if (t->sp >= 1) { s[t->sp - 1] = -s[t->sp - 1]; } continue;
            case 10: case 11: case 24: case 12:
                if (t->sp >= 2) {
                    s32 p = s[t->sp - 2], q = s[t->sp - 1];
                    t->sp--;
                    s[t->sp - 1] = e == 10 ? p + q : e == 11 ? p - q : e == 24 ? fmul(p, q) : sdiv(p, R_ONE, q);
                }
                continue;
            case 18: if (t->sp) t->sp--; continue;
            case 27: if (t->sp >= 1 && t->sp < 48) { s[t->sp] = s[t->sp - 1]; t->sp++; } continue;
            case 28: if (t->sp >= 2) { s32 q = s[t->sp - 1]; s[t->sp - 1] = s[t->sp - 2]; s[t->sp - 2] = q; } continue;
            default: break;
            }
            break;
        }
        default: break;
        }
        t->sp = 0;
    }
    return 0;
}

/* A CID font's glyph: which of its font dicts it uses. */
static void fd_of(RFont *f, T2 *t, int gid)
{
    const u8 *d = f->d;
    u32 n = f->n, p = f->fds, s, l, lsub, i, nr;
    int fd = 0;
    Idx x;
    if (rd8(d, n, p) == 0) fd = (int)rd8(d, n, p + 1 + (u32)gid);
    else if (rd8(d, n, p) == 3)
        for (nr = rd16(d, n, p + 1), i = 0; i < nr && i < n; i++)
            if ((u32)gid >= rd16(d, n, p + 3 + 3 * i) && (u32)gid < rd16(d, n, p + 6 + 3 * i)) { fd = (int)rd8(d, n, p + 5 + 3 * i); break; }
    t->ls.count = 0;
    if (idx(f, f->fda, &x, 0) || iget(f, &x, (u32)fd, &s, &l)) return;
    priv(f, s, s + l, &lsub, &t->nominal, &t->defw);
    if (lsub) idx(f, lsub, &t->ls, 0);
}

static int t2_glyph(RFont *f, T2 *t, int gid, s32 ox, s32 oy)
{
    Idx cs;
    u32 s, l;
    s32 wd = t->width;
    int r, had = t->wdone;
    if (gid < 0 || idx(f, f->cs, &cs, 0) || iget(f, &cs, (u32)gid, &s, &l)) return -1;
    if (f->cid) fd_of(f, t, gid);
    t->x = ox; t->y = oy; t->sp = 0; t->stems = 0; t->open = 0;
    t->wdone = 0;                             /* each charstring may carry a width; an accent's parts' are not its */
    r = t2_run(t, f->d + s, l, 0);
    if (had) { t->wdone = 1; t->width = wd; }
    if (t->open) { rp_close(t->p); t->open = 0; }
    return r < 0 ? -1 : 0;
}

int cff_outline(RFont *f, int gid, RPath *p, s32 *adv)
{
    T2 t;
    u8 *z = (u8 *)&t;
    u32 i;
    int r;
    for (i = 0; i < sizeof t; i++) z[i] = 0;
    t.f = f; t.p = p; t.ops = 20000;
    if (idx(f, f->gsub, &t.gs, 0)) t.gs.count = 0;
    t.nominal = f->nominal; t.defw = f->defw;
    if (f->lsub) idx(f, f->lsub, &t.ls, 0);
    r = t2_glyph(f, &t, gid, 0, 0);
    *adv = t.wdone ? t.width : t.defw;
    return r;
}
