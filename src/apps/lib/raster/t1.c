/* ===========================================================================
 * t1.c -- Type 1 fonts: PostScript text, an encrypted part, charstrings.
 *
 * The clear text gives the FontMatrix and the Encoding.  After "eexec"
 * the rest is encrypted (in binary or hex, or in PFB's pieces): it is
 * decrypted into the work buffer once, and its Subrs and CharStrings
 * found by their "RD" or "-|" (a count of bytes follows) and decrypted
 * again where they lie, each with its own key.  A charstring draws much
 * as Type 2 does, but starts with its side bearing and width (hsbw), may
 * divide, and calls "other subrs" written in PostScript: of those only
 * flex (two curves drawn as one) is understood, the hint ones are passed
 * over, and an unknown one gives back its own numbers.  seac lays an
 * accent over a base letter, both by StandardEncoding names.
 * ===========================================================================
 */
#include "rpriv.h"
#pragma GCC optimize("Os")       /* small over fast: read once a glyph, the cache keeps the result */

static int ws(int c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == 0; }
static int delim(int c) { return ws(c) || c == '/' || c == '[' || c == ']' || c == '{' || c == '}' || c == '(' || c == ')' || c == '<' || c == '>' || c == '%'; }

/* The next token from s[*p..n): its start and length, 0 at the end. */
static u32 tok(const u8 *s, u32 n, u32 *p, u32 *ts)
{
    u32 i = *p;
    for (;;) {
        while (i < n && ws(s[i])) i++;
        if (i < n && s[i] == '%') { while (i < n && s[i] != '\n' && s[i] != '\r') i++; continue; }
        break;
    }
    *ts = i;
    if (i >= n) { *p = i; return 0; }
    if (s[i] == '(') {                            /* a string, brackets nesting */
        int depth = 0;
        for (; i < n; i++) {
            if (s[i] == '\\') { i++; continue; }
            if (s[i] == '(') depth++;
            if (s[i] == ')' && !--depth) { i++; break; }
        }
    } else if (s[i] == '/') { i++; while (i < n && !delim(s[i])) i++; }
    else if (delim(s[i])) i++;
    else while (i < n && !delim(s[i])) i++;
    *p = i;
    return i - *ts;
}
static int is(const u8 *s, u32 l, const char *w)
{
    u32 i;
    for (i = 0; i < l && w[i] && s[i] == (u8)w[i]; i++) ;
    return i == l && !w[i];
}
static int num(const u8 *s, u32 l, s32 *v)
{
    u32 i = 0;
    s32 x = 0;
    int neg = 0;
    if (l && s[0] == '-') { neg = 1; i = 1; }
    if (i >= l) return 0;
    for (; i < l; i++) { if (s[i] < '0' || s[i] > '9') return 0; if (x < 100000000) x = x * 10 + (s[i] - '0'); }
    *v = neg ? -x : x;
    return 1;
}

/* eexec: r = (c + r) * 52845 + 22719 over the cipher bytes */
typedef struct { u8 *w; u32 m, cap; u16 r; int hex, half, hv; } Dec;
static void dec(Dec *d, const u8 *s, u32 n)
{
    u32 i;
    for (i = 0; i < n; i++) {
        int c = s[i];
        if (d->hex) {
            int v = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
            if (v < 0) continue;
            if (!d->half) { d->hv = v; d->half = 1; continue; }
            d->half = 0; c = d->hv << 4 | v;
        }
        if (d->m < d->cap) d->w[d->m++] = (u8)(c ^ (d->r >> 8));
        d->r = (u16)((c + d->r) * 52845u + 22719u);
    }
}
static void cs_dec(u8 *s, u32 n)
{
    u16 r = 4330;
    u32 i;
    for (i = 0; i < n; i++) { u8 c = s[i]; s[i] = (u8)(c ^ (r >> 8)); r = (u16)((c + r) * 52845u + 22719u); }
}
static int ishex(int c) { return (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'f'); }

static int t1_find(RFont *f, const u8 *name, int len);

int t1_open(RFont *f, const u8 *d, u32 n, u8 *w, u32 wn)
{
    u32 cs = 0, cl = 0, p, ts, l, i, room;
    s32 v, n1 = -1, n2 = -1, lenIV = 4;
    u32 nm = 0, nml = 0;
    int sect = 0, nsub = 0, ng = 0, maxg = 0;
    Dec x;
    f->kind = RF_T1; f->d = d; f->n = n;
    if (!w || wn < 4096) return -1;
    x.w = w; x.m = 0; x.cap = wn - 2048; x.r = 55665; x.hex = x.half = 0;
    if (n > 6 && d[0] == 0x80 && d[1] == 1) {    /* PFB: pieces of clear text and binary */
        u32 q = 0;
        while (q + 6 <= n && d[q] == 0x80 && (d[q + 1] == 1 || d[q + 1] == 2)) {
            u32 len = d[q + 2] | d[q + 3] << 8 | d[q + 4] << 16 | (u32)d[q + 5] << 24;
            if (len > n - q - 6) len = n - q - 6;
            if (d[q + 1] == 1 && !cl) { cs = q + 6; cl = len; }
            else if (d[q + 1] == 2) dec(&x, d + q + 6, len);
            q += 6 + len;
        }
    } else {
        for (p = 0; p + 5 <= n; p++) if (d[p] == 'e' && is(d + p, 5, "eexec")) break;
        if (p + 5 > n) return -1;
        cl = p + 5; p += 5;
        while (p < n && ws(d[p])) p++;
        x.hex = p + 4 <= n && ishex(d[p]) && ishex(d[p + 1]) && ishex(d[p + 2]) && ishex(d[p + 3]);
        dec(&x, d + p, n - p);
    }
    if (x.m < 8) return -1;
    f->w = w; f->wn = x.m;
    room = (wn - ((x.m + 3) & ~3u)) / 4;
    f->t1enc = (u32 *)(w + ((x.m + 3) & ~3u));
    room -= 256;
    /* the clear part: the matrix and the encoding */
    f->fm[0] = f->fm[3] = (1 << 30) / 1000;
    for (p = cs; (l = tok(d, cs + cl, &p, &ts));) {
        if (is(d + ts, l, "/FontMatrix")) {
            s32 m[4];
            int k;
            tok(d, cs + cl, &p, &ts);                  /* [ */
            for (k = 0; k < 4; k++) { while (p < cs + cl && ws(d[p])) p++; m[k] = r_real(d, cs + cl, &p, 30, 1); }
            for (k = 0; k < 4; k++) f->fm[k] = m[k];
        } else if (is(d + ts, l, "/Encoding")) {
            l = tok(d, cs + cl, &p, &ts);
            if (is(d + ts, l, "StandardEncoding")) continue;
            for (i = 0; i < 256; i++) f->t1enc[i] = 0;
            while ((l = tok(d, cs + cl, &p, &ts)) && !is(d + ts, l, "readonly") && !is(d + ts, l, "def")) {
                s32 code;
                if (!is(d + ts, l, "dup")) continue;
                l = tok(d, cs + cl, &p, &ts);
                if (!num(d + ts, l, &code)) continue;
                l = tok(d, cs + cl, &p, &ts);
                if (code >= 0 && code < 256 && l > 1 && d[ts] == '/') f->t1enc[code] = ts + 2;
            }
            goto have_enc;
        }
    }
    f->t1enc = 0; room += 256;
have_enc:
    f->subr = (u32 *)(w + ((x.m + 3) & ~3u)) + (f->t1enc ? 256 : 0);
    /* the decrypted part, past its four random bytes */
    for (p = 4; (l = tok(w, x.m, &p, &ts));) {
        if (is(w + ts, l, "/lenIV")) {
            l = tok(w, x.m, &p, &ts);
            if (num(w + ts, l, &v)) lenIV = v;
        } else if (is(w + ts, l, "/Subrs") || is(w + ts, l, "/CharStrings")) {
            int sub = w[ts + 1] == 'S';
            l = tok(w, x.m, &p, &ts);
            if (!num(w + ts, l, &v) || v < 0) v = 0;
            if (sub && !sect) {
                if ((u32)v * 2 > room) v = (s32)(room / 2);
                nsub = v; room -= 2 * (u32)v;
                for (i = 0; i < 2 * (u32)v; i++) f->subr[i] = 0;
                f->glyph = f->subr + 2 * nsub;
                sect = 1;
            } else if (!sub) {
                if (!sect) f->glyph = f->subr;
                if ((u32)v * 4 > room) v = (s32)(room / 4);
                maxg = v; sect = 2;
            }
            n1 = n2 = -1;
        } else if ((is(w + ts, l, "RD") || is(w + ts, l, "-|")) && n1 >= 0) {
            u32 at = p + 1, len = (u32)n1;
            if (at > x.m || len > x.m - at) break;
            if (lenIV >= 0) {
                cs_dec(w + at, len);
                if ((u32)lenIV > len) len = (u32)lenIV;
                at += (u32)lenIV; len -= (u32)lenIV;
            }
            if (sect == 1 && n2 >= 0 && n2 < nsub) { f->subr[2 * n2] = at; f->subr[2 * n2 + 1] = len; }
            else if (sect == 2 && ng < maxg && nml) {
                f->glyph[4 * ng] = nm; f->glyph[4 * ng + 1] = nml; f->glyph[4 * ng + 2] = at; f->glyph[4 * ng + 3] = len; ng++;
            }
            p = at + len;
            n1 = n2 = -1; nml = 0;
        } else if (num(w + ts, l, &v)) { n2 = n1; n1 = v; }
        else if (w[ts] == '/') { nm = ts + 1; nml = l - 1; n1 = n2 = -1; }
    }
    f->nsubr = nsub; f->nglyphs = ng;
    /* .notdef first, so glyph 0 is the missing one as in the other kinds */
    if ((sect = t1_find(f, (const u8 *)".notdef", 7)) > 0)
        for (i = 0; i < 4; i++) { u32 tmp = f->glyph[i]; f->glyph[i] = f->glyph[4 * sect + i]; f->glyph[4 * sect + i] = tmp; }
    return ng ? 0 : -1;
}

static int t1_find(RFont *f, const u8 *name, int len)
{
    int i, k;
    for (i = 0; i < f->nglyphs; i++) {
        const u8 *s = f->w + f->glyph[4 * i];
        if ((int)f->glyph[4 * i + 1] != len) continue;
        for (k = 0; k < len && s[k] == name[k]; k++) ;
        if (k == len) return i;
    }
    return -1;
}
int t1_by_name(RFont *f, const char *name, int len)
{
    int g = t1_find(f, (const u8 *)name, len);
    return g < 0 ? 0 : g;
}
static int std_glyph(RFont *f, int code)
{
    const char *s = rf_std_name(rf_std_code(code));
    int l = 0;
    if (!s || !rf_std_code(code)) return -1;
    while (s[l]) l++;
    return t1_find(f, (const u8 *)s, l);
}
int t1_by_code(RFont *f, int code)
{
    int g = -1;
    u32 l = 0, at;
    if (!f->t1enc) g = std_glyph(f, code);
    else if (f->t1enc[code]) {
        at = f->t1enc[code] - 1;
        while (at + l < f->n && !delim(f->d[at + l])) l++;
        g = t1_find(f, f->d + at, (int)l);
    }
    return g < 0 ? 0 : g;
}

/* ---- charstrings -------------------------------------------------------- */
typedef struct {
    RFont *f; RPath *p;
    s64 st[24]; int sp;
    s32 ps[24]; int psp;
    s32 x, y, ox, oy, sbx, wx, fp[14], fsx, fsy;
    int open, flex, nflex, ops, seac, flexed;
} T1;

static void t1_pt(T1 *t) { if (!t->open) { rp_move(t->p, t->x, t->y); t->open = 1; } }
static void t1_move(T1 *t, s32 dx, s32 dy)
{
    t->x += dx; t->y += dy;
    if (t->flex) { if (t->nflex < 7) { t->fp[2 * t->nflex] = t->x; t->fp[2 * t->nflex + 1] = t->y; } t->nflex++; return; }
    if (t->open) rp_close(t->p);
    t->open = 0;
}
static void t1_line(T1 *t, s32 dx, s32 dy) { t1_pt(t); t->x += dx; t->y += dy; rp_line(t->p, t->x, t->y); }
static void t1_curve(T1 *t, s32 a, s32 b, s32 c, s32 d, s32 e, s32 f)
{
    s32 x1 = t->x + a, y1 = t->y + b, x2 = x1 + c, y2 = y1 + d;
    t1_pt(t);
    t->x = x2 + e; t->y = y2 + f;
    rp_cubic(t->p, x1, y1, x2, y2, t->x, t->y);
}

static int t1_glyph(T1 *t, int gid, s32 ox, s32 oy);

static int t1_run(T1 *t, const u8 *d, u32 len, int depth)
{
    s64 *s = t->st;
    u32 i = 0;
    int b, r;
#define A(k) ((s32)s[k])
    if (depth > 10) return -1;
    while (i < len) {
        if (--t->ops < 0) return -1;
        b = d[i++];
        if (b >= 32) {
            s64 v;
            if (b <= 246) v = b - 139;
            else if (b <= 250) { if (i >= len) return -1; v = (b - 247) * 256 + d[i++] + 108; }
            else if (b <= 254) { if (i >= len) return -1; v = -(b - 251) * 256 - d[i++] - 108; }
            else { if (i + 4 > len) return -1; v = (s32)((u32)d[i] << 24 | (u32)d[i + 1] << 16 | (u32)d[i + 2] << 8 | d[i + 3]); i += 4; }
            if (t->sp >= 24) return -1;
            s[t->sp++] = v << 16;
            continue;
        }
        switch (b) {
        case 13: if (t->sp >= 2) { t->sbx = A(0); t->wx = A(1); t->x = t->ox + A(0); t->y = t->oy; } break;   /* hsbw */
        case 9: if (t->open) { rp_close(t->p); t->open = 0; } break;
        case 21: if (t->sp >= 2) t1_move(t, A(0), A(1)); break;
        case 22: if (t->sp >= 1) t1_move(t, A(0), 0); break;
        case 4: if (t->sp >= 1) t1_move(t, 0, A(0)); break;
        case 5: if (t->sp >= 2) t1_line(t, A(0), A(1)); break;
        case 6: if (t->sp >= 1) t1_line(t, A(0), 0); break;
        case 7: if (t->sp >= 1) t1_line(t, 0, A(0)); break;
        case 8: if (t->sp >= 6) t1_curve(t, A(0), A(1), A(2), A(3), A(4), A(5)); break;
        case 30: if (t->sp >= 4) t1_curve(t, 0, A(0), A(1), A(2), A(3), 0); break;
        case 31: if (t->sp >= 4) t1_curve(t, A(0), 0, A(1), A(2), 0, A(3)); break;
        case 10: {                                /* callsubr */
            int k;
            if (!t->sp) return -1;
            k = (int)(s[--t->sp] >> 16);
            if (k < 0 || k >= t->f->nsubr || !t->f->subr[2 * k]) return -1;
            if ((r = t1_run(t, t->f->w + t->f->subr[2 * k], t->f->subr[2 * k + 1], depth + 1))) return r;
            continue;
        }
        case 11: return 0;
        case 14: if (t->open) { rp_close(t->p); t->open = 0; } return 1;
        case 12: {
            int e = i < len ? d[i++] : -1;
            switch (e) {
            case 7: if (t->sp >= 4) { t->sbx = A(0); t->wx = A(2); t->x = t->ox + A(0); t->y = t->oy + A(1); } break;  /* sbw */
            case 6: if (t->sp >= 5 && !t->seac) {           /* seac */
                s32 asb = A(0), ax = A(1), ay = A(2), sb = t->sbx, wx = t->wx;
                int bc = std_glyph(t->f, (int)(s[3] >> 16)), ac = std_glyph(t->f, (int)(s[4] >> 16));
                t->seac = 1;
                if (bc < 0 || ac < 0 || t1_glyph(t, bc, t->ox, t->oy) < 0 || t1_glyph(t, ac, t->ox + ax - asb + sb, t->oy + ay) < 0) return -1;
                t->sbx = sb; t->wx = wx;
                return 1;
            }
            break;
            case 12: if (t->sp >= 2) {                     /* div */
                s64 a = s[t->sp - 2], q = s[t->sp - 1];
                u64 ua = (u64)(a < 0 ? -a : a), uq = (u64)(q < 0 ? -q : q), r64;
                if (ua > ((u64)1 << 46)) ua = (u64)1 << 46;
                r64 = r_udiv(ua << 16, uq);
                if (r64 > 0x7FFFFFFF) r64 = 0x7FFFFFFF;
                t->sp--;
                s[t->sp - 1] = (a < 0) != (q < 0) ? -(s64)r64 : (s64)r64;
            }
            continue;
            case 16: {                                     /* callothersubr */
                int k, m;
                if (t->sp < 2) return -1;
                k = (int)(s[--t->sp] >> 16); m = (int)(s[--t->sp] >> 16);
                if (m < 0 || m > t->sp) return -1;
                t->psp = 0;
                if (k == 1) { t->flex = 1; t->nflex = 0; t->fsx = t->x; t->fsy = t->y; }
                else if (k == 0 && t->flex) {
                    t->flex = 0;
                    if (t->nflex == 7) {
                        if (!t->open) { rp_move(t->p, t->fsx, t->fsy); t->open = 1; }
                        rp_cubic(t->p, t->fp[2], t->fp[3], t->fp[4], t->fp[5], t->fp[6], t->fp[7]);
                        rp_cubic(t->p, t->fp[8], t->fp[9], t->fp[10], t->fp[11], t->fp[12], t->fp[13]);
                        t->x = t->fp[12]; t->y = t->fp[13];
                    }
                    t->flexed = 1;
                } else if (k == 3) { t->ps[t->psp++] = 3 << 16; t->sp -= m; continue; }
                while (m-- > 0) t->ps[t->psp++] = (s32)s[--t->sp];       /* given back, first on top */
                continue;
            }
            case 17: if (t->sp < 24) s[t->sp++] = t->psp ? t->ps[--t->psp] : 0; continue;   /* pop */
            case 33: if (t->sp >= 2 && !t->flexed) { t->x = t->ox + A(0); t->y = t->oy + A(1); } t->flexed = 0; break;
            default: break;
            }
            break;
        }
        default: break;
        }
        t->sp = 0;
    }
#undef A
    return 0;
}

static int t1_glyph(T1 *t, int gid, s32 ox, s32 oy)
{
    int r;
    if (gid < 0 || gid >= t->f->nglyphs) return -1;
    t->ox = t->x = ox; t->oy = t->y = oy; t->sp = t->psp = 0; t->open = t->flex = 0;
    r = t1_run(t, t->f->w + t->f->glyph[4 * gid + 2], t->f->glyph[4 * gid + 3], 0);
    if (t->open) { rp_close(t->p); t->open = 0; }
    return r < 0 ? -1 : 0;
}

int t1_outline(RFont *f, int gid, RPath *p, s32 *adv)
{
    T1 t;
    u8 *z = (u8 *)&t;
    u32 i;
    int r;
    for (i = 0; i < sizeof t; i++) z[i] = 0;
    t.f = f; t.p = p; t.ops = 20000;
    r = t1_glyph(&t, gid, 0, 0);
    *adv = t.wx;
    return r;
}
