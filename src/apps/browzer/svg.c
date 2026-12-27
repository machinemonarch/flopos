/* ===========================================================================
 * svg.c -- an SVG picture drawn into the pixels a page's picture gets.
 *
 * The file is read once into a table of its elements (where each tag
 * and its id are in the text, its first child, its next sister), then
 * drawn from its root: g, a, svg, use (of an element in the same file,
 * by id), path, rect, circle, ellipse, line, polyline and polygon, each
 * with its transform, fill, stroke, stroke-width, line ends and joins,
 * fill-rule and opacities, as attributes or in style="".  A gradient
 * paints its first stop's colour.  Text, filters, masks, clip paths,
 * patterns, pictures, style sheets, scripts and animation are passed
 * over: nothing here runs or fetches anything the file names.
 *
 * Shapes become paths in pixels (16.16) and go to the raster library's
 * filler and stroker (lib/raster, owl's), which shade every pixel's
 * edge by how much of it is covered; colours are laid over the page's
 * paper in red, green and blue, and the rows then go out as a PNG's do.
 *
 * A hostile file draws the box, never hangs: at most EL_MAX elements,
 * DEPTH deep, DRAWS drawn (a <use> counts again), PATH_W words of path
 * an element, every scale within reason, and AREA times the picture's
 * pixels covered in all.
 * ===========================================================================
 */
#include "raster.h"
#pragma GCC optimize("Os")       /* small over fast: drawn once a picture; the filler does the work */

void *memset(void *d, int c, u32 n);  /* crt.c */
s32 css_rgb(const char *v, u32 n);    /* css.c */

#define EL_MAX  4096
#define DEPTH   32
#define DRAWS   8192
#define PATH_W  (32u << 10)
#define RAST    (192u << 10)
#define AREA    32u
#define PI      3.14159265358979
#define NONE    (-1)
#define KEEP    (-2)

typedef struct { u32 at, end, id; u16 first, next, idh, idn; } El;
typedef struct {
    double m[6];                         /* to the pixels: x' = m0 x + m2 y + m4 */
    s32 fill, stroke;                    /* 0xRRGGBB or NONE */
    double sw, fo, so, op;
    u8 eo, cap, join;
} St;

static const char *S;                    /* the file */
static El *E;
static int NE, s_draws, s_bad, W, H;
static u32 s_area;
static RPath P;
static Raster R;
static const RMat s_one = { R_ONE, 0, 0, R_ONE, 0, 0 };   /* the paths are in pixels already */
static u8 *RGB;
static void (*s_breathe)(void);

static double fsin(double x) { double r; __asm__("fsin" : "=t"(r) : "0"(x)); return r; }
static double fcos(double x) { double r; __asm__("fcos" : "=t"(r) : "0"(x)); return r; }
static double fsqrt(double x) { double r; __asm__("fsqrt" : "=t"(r) : "0"(x)); return r; }
static double fatan2(double y, double x) { double r; __asm__("fpatan" : "=t"(r) : "0"(x), "u"(y) : "st(1)"); return r; }
static double fab(double x) { return x < 0 ? -x : x; }

/* ---- reading -------------------------------------------------------------- */
static int ws(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
static int low(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static const char *skip(const char *p, const char *e) { while (p < e && (ws(*p) || *p == ',')) p++; return p; }
static const char *nend(const char *p, const char *e) { while (p < e && !ws(*p) && *p != '=' && *p != '>' && *p != '/') p++; return p; }

/* p..q is the word w, case aside, and a prefix (svg:, xlink:) aside. */
static int is(const char *p, const char *q, const char *w)
{
    const char *c;
    for (c = p; c < q; c++) if (*c == ':') p = c + 1;
    while (p < q && *w && low(*p) == *w) { p++; w++; }
    return p == q && !*w;
}
static int named(int e, const char *w) { const char *p = S + E[e].at; return is(p, nend(p, S + E[e].end), w); }

/* The properties drawing asks after, and which of them an element gives
 * (s_has, by has()): the rest are not looked for, so an element costs a
 * walk over its tag or two, not one a property. */
enum { P_FILL, P_STROKE, P_RULE, P_WIDTH, P_CAP, P_JOIN, P_OP, P_FOP, P_SOP, P_DISPLAY, P_TRANSFORM };
static const char *const s_props[] = { "fill", "stroke", "fill-rule", "stroke-width", "stroke-linecap", "stroke-linejoin",
                                       "opacity", "fill-opacity", "stroke-opacity", "display", "transform", 0 };
static u32 s_has;
static int mark(const char *p, const char *q)
{
    int i;
    for (i = 0; s_props[i]; i++) if (is(p, q, s_props[i])) s_has |= 1u << i;
    return 1;
}

/* An attribute's value, or 0.  w 0: every attribute's name to mark(). */
static const char *attr(int e, const char *w, u32 *len)
{
    const char *end = S + E[e].end, *p = nend(S + E[e].at, end), *q;
    for (;;) {
        int k;
        char qc = 0;
        while (p < end && (ws(*p) || *p == '/' || *p == '"' || *p == '\'')) p++;
        if (p >= end) return 0;
        if ((q = nend(p, end)) == p) { p++; continue; }
        k = w ? is(p, q, w) : !mark(p, q);
        p = q;
        while (p < end && ws(*p)) p++;
        if (p >= end || *p != '=') { if (k) { *len = 0; return p; } continue; }
        for (p++; p < end && ws(*p); p++) { }
        if (p < end && (*p == '"' || *p == '\'')) qc = *p++;
        for (q = p; q < end && (qc ? *q != qc : !ws(*q)); q++) { }
        if (k) { *len = (u32)(q - p); return p; }
        p = q + (q < end);
    }
}

/* A property: from style="" first, then the attribute; trimmed.  w 0:
 * the names given marked (has). */
static const char *prop(int e, const char *w, u32 *len)
{
    u32 n;
    const char *s = attr(e, "style", &n), *se, *q, *v, *ve, *ne;
    if (s)
        for (se = s + n; s < se; s = ve) {
            while (s < se && (ws(*s) || *s == ';')) s++;
            for (q = s; q < se && *q != ':' && *q != ';'; q++) { }
            for (ve = q; ve < se && *ve != ';'; ve++) { }
            if (q >= se || *q != ':') continue;
            for (ne = q; ne > s && ws(ne[-1]); ne--) { }
            if (!w ? mark(s, ne) : !is(s, ne, w)) continue;
            for (v = q + 1; v < ve && ws(*v); v++) { }
            for (q = v; q < ve && *q != '!'; q++) { }      /* !important aside */
            for (ve = q; ve > v && ws(ve[-1]); ve--) { }
            *len = (u32)(ve - v);
            return v;
        }
    if (!(s = attr(e, w, &n))) return 0;
    while (n && ws(*s)) { s++; n--; }
    while (n && ws(s[n - 1])) n--;
    *len = n;
    return s;
}

/* A number at p (spaces and a comma before it passed over), or 0. */
static const char *num(const char *p, const char *e, double *v)
{
    double r = 0;
    int neg = 0, any = 0, ex = 0, d = 0;
    p = skip(p, e);
    if (p < e && (*p == '-' || *p == '+')) neg = *p++ == '-';
    for (; p < e && *p >= '0' && *p <= '9'; p++, any = 1) { if (d++ < 17) r = r * 10 + (*p - '0'); else ex++; }
    if (p < e && *p == '.')
        for (p++; p < e && *p >= '0' && *p <= '9'; p++, any = 1) if (d++ < 17) { r = r * 10 + (*p - '0'); ex--; }
    if (!any) return 0;
    if (p + 1 < e && (*p | 32) == 'e' && (p[1] == '-' || p[1] == '+' || (p[1] >= '0' && p[1] <= '9'))) {
        int sg = 1, x = 0;
        if (*++p == '-' || *p == '+') sg = *p++ == '-' ? -1 : 1;
        for (; p < e && *p >= '0' && *p <= '9'; p++) if (x < 100) x = x * 10 + (*p - '0');
        ex += sg * x;
    }
    if (ex > 30) ex = 30;
    for (; ex > 0; ex--) r *= 10;
    for (; ex < 0 && r; ex++) r /= 10;
    *v = neg ? -r : r;
    return p;
}
static double an(int e, const char *w)
{
    u32 n;
    double v = 0;
    const char *a = attr(e, w, &n);
    if (a) num(a, a + n, &v);
    return v;
}
/* A length in pixels (px, pt, pc, in, cm, mm, em), or -1 (none, or %). */
static double length(int e, const char *w)
{
    static const char u[] = "ptpcincmmmem";
    static const double k[] = { 4.0 / 3, 16, 96, 37.8, 3.78, 16 };
    u32 n;
    int i;
    double v;
    const char *a = attr(e, w, &n), *q;
    if (!a || !(q = num(a, a + n, &v)) || (q < a + n && *q == '%') || v <= 0) return -1;
    for (i = 0; i < 6; i++) if (q + 1 < a + n && low(q[0]) == u[2 * i] && low(q[1]) == u[2 * i + 1]) v *= k[i];
    return v;
}
static int viewbox(int e, double *vb)
{
    u32 n;
    int i;
    const char *a = attr(e, "viewbox", &n), *p = a;
    for (i = 0; p && i < 4; i++) p = num(p, a + n, &vb[i]);
    return p && vb[2] > 0 && vb[3] > 0;
}

/* The file into the table: 1 if its first element is an <svg>. */
static u16 hsh(const char *v, u32 n) { u32 h = n; while (n--) h = h * 31 + (u8)*v++; return (u16)h; }
static u32 past(const char *s, u32 n, u32 i, const char *w)
{
    u32 k;
    for (; i < n; i++) {
        for (k = 0; w[k] && i + k < n && s[i + k] == w[k]; k++) { }
        if (!w[k]) return i + k;
    }
    return n;
}
static int parse(const u8 *d, u32 n, int max)
{
    const char *s = (const char *)d;
    u16 st[DEPTH], lc[DEPTH];
    u32 i = 0, j, len;
    int dep = 0, e;
    S = s; NE = 0;
    while (i + 1 < n) {
        char c = s[i + 1], q = 0;
        const char *v;
        if (s[i] != '<') { i++; continue; }
        if (c == '?') { i = past(s, n, i, "?>"); continue; }
        if (c == '!') { i = past(s, n, i, i + 3 < n && s[i + 2] == '-' && s[i + 3] == '-' ? "-->" : i + 2 < n && s[i + 2] == '[' ? "]]>" : ">"); continue; }
        if (c == '/') { i = past(s, n, i, ">"); if (dep < 2) break; dep--; continue; }
        for (j = i + 1; j < n && (q || s[j] != '>'); j++) { if (q) { if (s[j] == q) q = 0; } else if (s[j] == '"' || s[j] == '\'') q = s[j]; }
        if (j >= n) break;
        if (NE >= max) return max == 1;
        e = NE++;
        E[e].at = i + 1; E[e].end = s[j - 1] == '/' ? j - 1 : j;
        E[e].first = E[e].next = 0;
        if (!e && !named(0, "svg")) return 0;
        if (dep) { if (lc[dep - 1]) E[lc[dep - 1]].next = (u16)e; else E[st[dep - 1]].first = (u16)e; lc[dep - 1] = (u16)e; }
        E[e].id = E[e].idn = E[e].idh = 0;
        if ((v = attr(e, "id", &len)) && len && len < 65536) { E[e].id = (u32)(v - s); E[e].idn = (u16)len; E[e].idh = hsh(v, len); }
        i = j + 1;
        if (s[j - 1] == '/') { if (!dep) break; continue; }
        if (dep >= DEPTH) return 0;
        st[dep] = (u16)e; lc[dep] = 0; dep++;
    }
    return NE > 0;
}
static int byid(const char *v, u32 n)
{
    u16 h = hsh(v, n);
    int e;
    u32 k;
    for (e = 0; e < NE; e++)
        if (E[e].idh == h && E[e].idn == n) {
            for (k = 0; k < n && S[E[e].id + k] == v[k]; k++) { }
            if (k == n) return e;
        }
    return -1;
}

/* ---- styles ---------------------------------------------------------------- */
static void mul(double *m, const double *t)       /* m = m * t: t first */
{
    double r[6];
    r[0] = m[0] * t[0] + m[2] * t[1]; r[1] = m[1] * t[0] + m[3] * t[1];
    r[2] = m[0] * t[2] + m[2] * t[3]; r[3] = m[1] * t[2] + m[3] * t[3];
    r[4] = m[0] * t[4] + m[2] * t[5] + m[4]; r[5] = m[1] * t[4] + m[3] * t[5] + m[5];
    for (int i = 0; i < 6; i++) m[i] = r[i];
}
static void move(double *m, double x, double y, double sx, double sy)
{
    double t[6] = { sx, 0, 0, sy, x, y };
    mul(m, t);
}
/* A viewBox into w by h, its middle in the middle (xMidYMid meet). */
static void view(int e, double *m, double w, double h)
{
    double vb[4], k;
    if (!viewbox(e, vb)) return;
    k = w / vb[2] < h / vb[3] ? w / vb[2] : h / vb[3];
    move(m, (w - vb[2] * k) / 2 - vb[0] * k, (h - vb[3] * k) / 2 - vb[1] * k, k, k);
}

static void transform(const char *p, const char *e, double *m)
{
    static const char *const fn[] = { "matrix", "translate", "scale", "rotate", "skewx", "skewy", 0 };
    while ((p = skip(p, e)) < e) {
        const char *q, *nm = p;
        double a[6] = { 0 }, t[6] = { 1, 0, 0, 1, 0, 0 }, c, s;
        int k = 0, f;
        for (q = p; q < e && *q != '('; q++) { }
        if (q >= e) return;
        for (p = q; p > nm && ws(p[-1]); p--) { }
        for (f = 0; fn[f] && !is(nm, p, fn[f]); f++) { }
        for (p = q + 1; k < 6 && (q = num(p, e, &a[k])); k++) p = q;
        for (; p < e && *p != ')'; p++) { }
        p++;
        if (!k || !fn[f] || (!f && k < 6)) return;
        c = fcos(a[0] * (PI / 180)); s = fsin(a[0] * (PI / 180));
        if (!f) for (k = 0; k < 6; k++) t[k] = a[k];
        else if (f == 1) { t[4] = a[0]; t[5] = a[1]; }
        else if (f == 2) { t[0] = a[0]; t[3] = k > 1 ? a[1] : a[0]; }
        else if (f == 3) { t[0] = t[3] = c; t[1] = s; t[2] = -s; t[4] = a[1] - c * a[1] + s * a[2]; t[5] = a[2] - s * a[1] - c * a[2]; }
        else if (c) t[f == 4 ? 2 : 1] = s / c;
        mul(m, t);
    }
}

static int word(const char *v, u32 n, const char *w) { return is(v, v + n, w); }

/* A paint: 0xRRGGBB, NONE, or KEEP (inherit, or not understood). */
static s32 paint(const char *v, u32 n)
{
    const char *e = v + n, *q;
    int g, c, hops;
    s32 r;
    if (word(v, n, "none")) return NONE;
    if (word(v, n, "currentcolor")) return 0;
    if (n > 5 && low(v[0]) == 'u' && low(v[1]) == 'r' && low(v[2]) == 'l' && v[3] == '(') {
        for (v += 4; v < e && (ws(*v) || *v == '\'' || *v == '"' || *v == '#'); v++) { }
        for (q = v; q < e && *q != ')' && *q != '\'' && *q != '"' && !ws(*q); q++) { }
        for (g = byid(v, (u32)(q - v)), hops = 0; g >= 0 && hops < 4; hops++) {
            if (!named(g, "lineargradient") && !named(g, "radialgradient")) break;
            for (c = E[g].first; c; c = E[c].next)
                if (named(c, "stop")) {
                    if ((v = prop(c, "stop-color", &n)) && (r = css_rgb(v, n)) >= 0) return r;
                    return 0;
                }
            if (!(v = attr(g, "href", &n)) || !n || *v != '#') break;
            g = byid(v + 1, n - 1);
        }
        for (; q < e && *q != ')'; q++) { }
        for (q++; q < e && ws(*q); q++) { }
        if (q >= e) return NONE;
        v = q; n = (u32)(e - q);
        if (word(v, n, "currentcolor")) return 0;
    }
    r = css_rgb(v, n);
    return r < 0 ? KEEP : r;
}

static const char *pr(int e, int k, u32 *len) { return s_has >> k & 1 ? prop(e, s_props[k], len) : 0; }
static void style(int e, St *s)
{
    static const char *const cap[] = { "butt", "round", "square", 0 }, *const join[] = { "miter", "round", "bevel", 0 };
    u32 n;
    s32 c;
    double v;
    int i;
    const char *a;
    s32 *pc[2] = { &s->fill, &s->stroke };
    for (i = 0; i < 2; i++) if ((a = pr(e, P_FILL + i, &n)) && (c = paint(a, n)) != KEEP) *pc[i] = c;
    if ((a = pr(e, P_RULE, &n))) s->eo = word(a, n, "evenodd");
    if ((a = pr(e, P_WIDTH, &n)) && num(a, a + n, &v) && v >= 0) s->sw = v;
    if ((a = pr(e, P_CAP, &n))) for (i = 0; cap[i]; i++) if (word(a, n, cap[i])) s->cap = (u8)i;
    if ((a = pr(e, P_JOIN, &n))) for (i = 0; join[i]; i++) if (word(a, n, join[i])) s->join = (u8)i;
    for (i = 0; i < 3; i++)
        if ((a = pr(e, P_OP + i, &n)) && num(a, a + n, &v)) {
            v = v < 0 ? 0 : v > 1 ? 1 : v;
            if (!i) s->op *= v; else if (i == 1) s->fo = v; else s->so = v;
        }
    if (s_has >> P_TRANSFORM & 1 && (a = attr(e, "transform", &n))) transform(a, a + n, s->m);
}

/* ---- shapes ---------------------------------------------------------------- */
static const double *M;                  /* the shape's matrix */
static s32 fx(double v) { if (!(v > -8000)) v = -8000; if (v > 8000) v = 8000; return (s32)(v * 65536); }
static void pt(double x, double y, s32 *o)
{
    o[0] = fx(M[0] * x + M[2] * y + M[4]);
    o[1] = fx(M[1] * x + M[3] * y + M[5]);
}
static void mv(double x, double y) { s32 o[2]; pt(x, y, o); rp_move(&P, o[0], o[1]); }
static void ln(double x, double y) { s32 o[2]; pt(x, y, o); rp_line(&P, o[0], o[1]); }
static void cu(const double *c)
{
    s32 o[6];
    pt(c[0], c[1], o); pt(c[2], c[3], o + 2); pt(c[4], c[5], o + 4);
    rp_cubic(&P, o[0], o[1], o[2], o[3], o[4], o[5]);
}
/* A quadratic curve from (x, y) as a cubic. */
static void qu(double x, double y, double qx, double qy, double ex, double ey)
{
    double c[6] = { x + (qx - x) * 2 / 3, y + (qy - y) * 2 / 3, ex + (qx - ex) * 2 / 3, ey + (qy - ey) * 2 / 3, ex, ey };
    cu(c);
}
/* An ellipse's arc (radii rx, ry turned by cos cs, sin sn about cx, cy)
 * from angle th on by dt, as cubics of at most a quarter turn. */
static void arcs(double cx, double cy, double rx, double ry, double cs, double sn, double th, double dt)
{
    int n = (int)(fab(dt) / (PI / 2) + 0.999), i, k;
    double d, t, c[6];
    if (n < 1) n = 1;
    if (n > 8) n = 8;
    d = dt / n; t = 4.0 / 3 * fsin(d / 4) / fcos(d / 4);
    for (i = 0; i < n; i++, th += d) {
        double c0 = fcos(th), s0 = fsin(th), c1 = fcos(th + d), s1 = fsin(th + d);
        double p[6] = { c0 - t * s0, s0 + t * c0, c1 + t * s1, s1 - t * c1, c1, s1 };
        for (k = 0; k < 6; k += 2) {
            double x = rx * p[k], y = ry * p[k + 1];
            c[k] = cx + cs * x - sn * y; c[k + 1] = cy + sn * x + cs * y;
        }
        cu(c);
    }
}
/* SVG's arc: a = rx ry angle large sweep x y, from (x1, y1). */
static void arc(double x1, double y1, const double *a)
{
    double rx = fab(a[0]), ry = fab(a[1]), ph = a[2] * (PI / 180), cs = fcos(ph), sn = fsin(ph);
    double dx = (x1 - a[5]) / 2, dy = (y1 - a[6]) / 2, xp = cs * dx + sn * dy, yp = cs * dy - sn * dx, l, c, cx, cy, t1, dt;
    if (!dx && !dy) return;
    if (rx < 1e-9 || ry < 1e-9) { ln(a[5], a[6]); return; }
    l = xp * xp / (rx * rx) + yp * yp / (ry * ry);
    if (l > 1) { l = fsqrt(l); rx *= l; ry *= l; }
    c = rx * rx * yp * yp + ry * ry * xp * xp;
    c = c > 0 ? (rx * rx * ry * ry - c) / c : 0;
    c = c > 0 ? fsqrt(c) : 0;
    if (!a[3] == !a[4]) c = -c;
    cx = c * rx * yp / ry; cy = -c * ry * xp / rx;
    t1 = fatan2((yp - cy) / ry, (xp - cx) / rx);
    dt = fatan2((-yp - cy) / ry, (-xp - cx) / rx) - t1;
    if (!a[4] && dt > 0) dt -= 2 * PI;
    else if (a[4] && dt < 0) dt += 2 * PI;
    arcs(cs * cx - sn * cy + (x1 + a[5]) / 2, sn * cx + cs * cy + (y1 + a[6]) / 2, rx, ry, cs, sn, t1, dt);
}

/* A path's d="..." */
static void path(const char *p, const char *e)
{
    double x = 0, y = 0, sx = 0, sy = 0, qx = 0, qy = 0, a[7];
    int cmd = 0, last = 0;
    for (;;) {
        int C, k, i;
        const char *q;
        if ((p = skip(p, e)) >= e || P.err) return;
        if ((*p | 32) >= 'a' && (*p | 32) <= 'z') cmd = *p++;
        else if ((cmd | 32) == 'z') return;
        C = cmd & ~32;
        if (!P.n && C != 'M') return;
        if (C == 'Z') { rp_close(&P); x = sx; y = sy; last = C; continue; }
        k = C == 'H' || C == 'V' ? 1 : C == 'C' ? 6 : C == 'S' || C == 'Q' ? 4 : C == 'A' ? 7 : C == 'M' || C == 'L' || C == 'T' ? 2 : 0;
        for (i = 0; i < k; i++, p = q) {
            if (C == 'A' && (i == 3 || i == 4)) {
                q = skip(p, e);
                if (q >= e || (*q != '0' && *q != '1')) return;
                a[i] = *q++ - '0';
            } else if (!(q = num(p, e, &a[i]))) return;
        }
        if (!k) return;
        if (cmd & 32) {
            if (C == 'H') a[0] += x;
            else if (C == 'V') a[0] += y;
            else if (C == 'A') { a[5] += x; a[6] += y; }
            else for (i = 0; i < k; i++) a[i] += i & 1 ? y : x;
        }
        if (C == 'H') { a[1] = y; C = 'L'; }
        else if (C == 'V') { a[1] = a[0]; a[0] = x; C = 'L'; }
        if (C == 'M') { mv(a[0], a[1]); sx = a[0]; sy = a[1]; cmd = cmd & 32 ? 'l' : 'L'; }
        else if (C == 'L') ln(a[0], a[1]);
        else if (C == 'C' || C == 'S') {
            if (C == 'S') {
                for (i = 3; i >= 0; i--) a[i + 2] = a[i];
                a[0] = last == 'C' || last == 'S' ? 2 * x - qx : x;
                a[1] = last == 'C' || last == 'S' ? 2 * y - qy : y;
            }
            cu(a); qx = a[2]; qy = a[3]; a[0] = a[4]; a[1] = a[5];
        } else if (C == 'Q' || C == 'T') {
            if (C == 'T') {
                a[2] = a[0]; a[3] = a[1];
                a[0] = last == 'Q' || last == 'T' ? 2 * x - qx : x;
                a[1] = last == 'Q' || last == 'T' ? 2 * y - qy : y;
            }
            qu(x, y, a[0], a[1], a[2], a[3]); qx = a[0]; qy = a[1]; a[0] = a[2]; a[1] = a[3];
        } else { arc(x, y, a); a[0] = a[5]; a[1] = a[6]; }
        x = a[0]; y = a[1]; last = C;
    }
}

static void points(const char *p, const char *e, int closed)
{
    double x, y;
    const char *q;
    while ((q = num(p, e, &x)) && (p = num(q, e, &y)) && !P.err) { if (P.n) ln(x, y); else mv(x, y); }
    if (closed && P.n) rp_close(&P);
}

/* ---- drawing -------------------------------------------------------------- */
typedef struct { int c[3], a; } Ink;
#pragma GCC push_options
#pragma GCC optimize("O2")               /* every pixel goes through here */
static void span(void *ctx, int y, int x, int n, const u8 *cov, int c)
{
    const Ink *k = ctx;
    u8 *d = RGB + ((u32)y * (u32)W + (u32)x) * 3;
    int i, j, a = (c * k->a >> 8) * 257;
    if (!cov && a == 255 * 257) {        /* inside, not see-through: the colour itself (a multiply is 10 clocks) */
        for (i = 0; i < n; i++, d += 3) { d[0] = (u8)k->c[0]; d[1] = (u8)k->c[1]; d[2] = (u8)k->c[2]; }
        return;
    }
    for (i = 0; i < n; i++, d += 3) {
        if (cov) a = (cov[i] * k->a >> 8) * 257;
        if (a) for (j = 0; j < 3; j++) d[j] = (u8)(d[j] + (((k->c[j] - d[j]) * a + 32768) >> 16));
    }
}
#pragma GCC pop_options

static void lay(s32 col, double op, int stroke, const St *s)
{
    static Ink k;
    double det = s->m[0] * s->m[3] - s->m[1] * s->m[2];
    k.c[0] = col >> 16 & 255; k.c[1] = col >> 8 & 255; k.c[2] = col & 255;
    k.a = (int)(op * 256);
    if (k.a <= 0) return;
    R.span = span; R.ctx = &k;
    if (stroke) {
        RStroke t = { fx(s->sw * fsqrt(fab(det))), 4 << 16, s->join, s->cap, 0, 0, 0 };
        if (t.width > 0) r_stroke(&R, &P, &s_one, &t);
    } else r_fill(&R, &P, &s_one, s->eo);
}

enum { K_G, K_A, K_SWITCH, K_SVG, K_SYMBOL, K_USE, K_PATH, K_RECT, K_CIRCLE, K_ELLIPSE, K_LINE, K_POLYLINE, K_POLYGON };
static const char *const s_kind[] = { "g", "a", "switch", "svg", "symbol", "use", "path", "rect", "circle", "ellipse", "line", "polyline", "polygon", 0 };

static void draw(int e, const St *ps, int depth, int used)
{
    St s = *ps;
    int k, c;
    u32 n;
    const char *a;
    double v[4];
    if (s_bad) return;
    if (depth > DEPTH || ++s_draws > DRAWS) { s_bad = 1; return; }
    for (k = 0; s_kind[k] && !named(e, s_kind[k]); k++) { }
    if (!s_kind[k] || (k == K_SYMBOL && !used)) return;
    s_has = 0; prop(e, 0, &n);
    if ((a = pr(e, P_DISPLAY, &n)) && word(a, n, "none")) return;
    if (!(s_draws & 7) && s_breathe) s_breathe();
    style(e, &s);
    if (!(fab(s.m[0]) + fab(s.m[1]) + fab(s.m[2]) + fab(s.m[3]) < 1e5 && fab(s.m[4]) + fab(s.m[5]) < 1e7)) return;
    if (k == K_SVG && e) { move(s.m, an(e, "x"), an(e, "y"), 1, 1); if (length(e, "width") > 0 && length(e, "height") > 0) view(e, s.m, length(e, "width"), length(e, "height")); }
    if (k == K_USE) {
        if (!(a = attr(e, "href", &n)) || n < 2 || *a != '#' || (c = byid(a + 1, n - 1)) < 0) return;
        move(s.m, an(e, "x"), an(e, "y"), 1, 1);
        if (named(c, "symbol") && length(e, "width") > 0 && length(e, "height") > 0) view(c, s.m, length(e, "width"), length(e, "height"));
        draw(c, &s, depth + 1, 1);
        return;
    }
    if (k <= K_SYMBOL) {
        for (c = E[e].first; c && !s_bad; c = E[c].next) draw(c, &s, depth + 1, 0);
        return;
    }
    M = s.m;
    rp_init(&P, P.v, P.cap);
    if (k == K_PATH) { if ((a = attr(e, "d", &n))) path(a, a + n); }
    else if (k == K_RECT) {
        double x = an(e, "x"), y = an(e, "y"), w = an(e, "width"), h = an(e, "height"), rx = an(e, "rx"), ry = an(e, "ry"), X[4], Y[4];
        int i;
        if (w <= 0 || h <= 0) return;
        if (!attr(e, "rx", &n)) rx = ry;
        if (!attr(e, "ry", &n)) ry = rx;
        rx = rx < 0 ? 0 : rx > w / 2 ? w / 2 : rx;
        ry = ry < 0 ? 0 : ry > h / 2 ? h / 2 : ry;
        X[0] = X[1] = x + w - rx; X[2] = X[3] = x + rx; Y[0] = Y[3] = y + ry; Y[1] = Y[2] = y + h - ry;
        mv(x + rx, y);
        for (i = 0; i < 4; i++) {
            double th = (i - 1) * (PI / 2);
            ln(X[i] + rx * fcos(th), Y[i] + ry * fsin(th));
            if (rx > 0 && ry > 0) arcs(X[i], Y[i], rx, ry, 1, 0, th, PI / 2);
        }
        rp_close(&P);
    } else if (k == K_CIRCLE || k == K_ELLIPSE) {
        v[0] = an(e, "cx"); v[1] = an(e, "cy");
        v[2] = an(e, k == K_CIRCLE ? "r" : "rx"); v[3] = k == K_CIRCLE ? v[2] : an(e, "ry");
        if (v[2] <= 0 || v[3] <= 0) return;
        mv(v[0] + v[2], v[1]);
        arcs(v[0], v[1], v[2], v[3], 1, 0, 0, 2 * PI);
        rp_close(&P);
    } else if (k == K_LINE) { mv(an(e, "x1"), an(e, "y1")); ln(an(e, "x2"), an(e, "y2")); }
    else if ((a = attr(e, "points", &n))) points(a, a + n, k == K_POLYGON);
    if (P.err) { s_bad = 1; return; }
    if (!P.n) return;
    {   /* what it may cost: its box (the stroke's half width round it), in pixels */
        s32 x0 = 0x7FFFFFFF, y0 = 0x7FFFFFFF, x1 = -x0, y1 = -y0, hw = fx(s.stroke == NONE ? 0 : s.sw * fsqrt(fab(s.m[0] * s.m[3] - s.m[1] * s.m[2])) / 2);
        int i = 0;
        u32 cost;
        while (i < P.n) {
            int op = P.v[i++], m = op == RP_CUBIC ? 3 : op == RP_CLOSE ? 0 : 1;
            for (; m; m--, i += 2) {
                if (P.v[i] < x0) x0 = P.v[i];
                if (P.v[i] > x1) x1 = P.v[i];
                if (P.v[i + 1] < y0) y0 = P.v[i + 1];
                if (P.v[i + 1] > y1) y1 = P.v[i + 1];
            }
        }
        x0 = (x0 - hw) >> 16; y0 = (y0 - hw) >> 16; x1 = ((x1 + hw) >> 16) + 2; y1 = ((y1 + hw) >> 16) + 2;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > W) x1 = W;
        if (y1 > H) y1 = H;
        cost = x1 > x0 && y1 > y0 ? (u32)(x1 - x0) * (u32)(y1 - y0) : 0;
        if (cost > s_area) { s_bad = 1; return; }
        s_area -= cost;
    }
    if (s.fill != NONE && k != K_LINE) lay(s.fill, s.op * s.fo, 0, &s);
    if (s.stroke != NONE && s.sw > 0) lay(s.stroke, s.op * s.so, 1, &s);
}

/* ---- the calls -------------------------------------------------------------- */
/* Its size as given (width, height, viewBox; 300 by 150 if none): 1 if
 * the file is an SVG picture. */
int svg_size(const u8 *d, u32 n, int *w, int *h)
{
    El one;
    double x, y, vb[4];
    int b;
    E = &one;
    if (!parse(d, n, 1)) return 0;
    x = length(0, "width"); y = length(0, "height"); b = viewbox(0, vb);
    if (x <= 0 && y <= 0) { x = b ? vb[2] : 300; y = b ? vb[3] : 150; }
    else if (x <= 0) x = b ? y * vb[2] / vb[3] : 300;
    else if (y <= 0) y = b ? x * vb[3] / vb[2] : 150;
    if (x > 30000 || y > 30000) { double k = 30000 / (x > y ? x : y); x *= k; y *= k; }
    *w = x < 1 ? 1 : (int)x;
    *h = y < 1 ? 1 : (int)y;
    return 1;
}

u32 svg_need(int w, int h) { return (((u32)w * (u32)h * 3 + 3) & ~3u) + EL_MAX * sizeof(El) + PATH_W * 4 + RAST; }

/* Drawn w by h into work (room bytes, svg_need's), its rows to row(). */
int svg_draw(const u8 *d, u32 n, int w, int h, u8 *work, u32 room,
             int (*row)(void *ctx, int y, const u8 *px, int w), void *ctx, void (*breathe)(void))
{
    u32 pix = ((u32)w * (u32)h * 3 + 3) & ~3u;
    int y, iw, ih;
    double vb[4];
    St s = { { 1, 0, 0, 1, 0, 0 }, 0, NONE, 1, 1, 1, 1, 0, RC_BUTT, RJ_MITER };
    if (room < svg_need(w, h) || !svg_size(d, n, &iw, &ih)) return 0;
    RGB = work; W = w; H = h;
    memset(RGB, 0, pix);                 /* the page's paper, as pic.c's */
    E = (El *)(work + pix);
    if (!parse(d, n, EL_MAX)) return 0;
    rp_init(&P, (s32 *)(E + EL_MAX), PATH_W);
    if (r_init(&R, (u8 *)(E + EL_MAX) + PATH_W * 4, RAST) < 0) return 0;
    r_clip_rect(&R, 0, 0, w, h);
    s_draws = s_bad = 0; s_area = AREA * (u32)w * (u32)h; s_breathe = breathe;
    if (viewbox(0, vb)) view(0, s.m, w, h);
    else move(s.m, 0, 0, (double)w / iw, (double)h / ih);
    draw(0, &s, 0, 0);
    if (s_bad || s_area == AREA * (u32)w * (u32)h) return 0;   /* nothing drawn: its words, or the box */
    for (y = 0; y < h; y++) row(ctx, y, RGB + (u32)y * (u32)w * 3, w);
    return 1;
}
