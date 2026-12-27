/* ===========================================================================
 * fill.c -- filling a path with smooth edges.
 *
 * The path is carried to the device by its matrix, its curves cut into
 * short straight pieces (halved until each strays less than `tol` from
 * the curve), and each piece walked across the pixels it passes.  In each
 * pixel ("cell") it leaves two numbers: how far it went down (cover) and
 * how much of the pixel lies to its right, twice over (area).  A row is
 * then read left to right, adding up the covers: a pixel's share is the
 * covers before it, less what its own pieces cut off, and between cells
 * it is the same all along, so a page-wide fill costs a few cells a row.
 * Nonzero takes the size of the sum, even-odd folds it.
 *
 * Positions are in 1/256 of a pixel.  What lies left of the clip is
 * pushed onto its edge (it still turns the rows inside on or off), what
 * lies right of it or above or below is dropped.  When the cells run out
 * the rows are done in bands, halved until they fit.
 * ===========================================================================
 */
#include "rpriv.h"

#define LIM (1 << 28)                    /* positions kept within a million pixels */

/* ---- paths -------------------------------------------------------------- */
void rp_init(RPath *p, s32 *buf, int cap)
{
    p->v = buf; p->n = 0; p->cap = cap; p->err = 0;
    p->cx = p->cy = p->sx = p->sy = 0;
}
static s32 *put(RPath *p, int op, int k)
{
    s32 *w;
    if (p->n + k + 1 > p->cap) { p->err = 1; return 0; }
    w = p->v + p->n;
    *w = op;
    p->n += k + 1;
    return w + 1;
}
void rp_move(RPath *p, s32 x, s32 y)
{
    s32 *w;
    if (p->n >= 3 && p->v[p->n - 3] == RP_MOVE) p->n -= 3;     /* a move after a move: the first is nothing */
    if ((w = put(p, RP_MOVE, 2))) { w[0] = x; w[1] = y; }
    p->cx = p->sx = x; p->cy = p->sy = y;
}
void rp_line(RPath *p, s32 x, s32 y)
{
    s32 *w;
    if ((w = put(p, RP_LINE, 2))) { w[0] = x; w[1] = y; }
    p->cx = x; p->cy = y;
}
void rp_cubic(RPath *p, s32 x1, s32 y1, s32 x2, s32 y2, s32 x3, s32 y3)
{
    s32 *w;
    if ((w = put(p, RP_CUBIC, 6))) { w[0] = x1; w[1] = y1; w[2] = x2; w[3] = y2; w[4] = x3; w[5] = y3; }
    p->cx = x3; p->cy = y3;
}
/* A quadratic curve is a cubic whose inner points are two thirds of the
 * way to its one. */
void rp_quad(RPath *p, s32 x1, s32 y1, s32 x2, s32 y2)
{
    s32 dx0 = x1 - p->cx, dy0 = y1 - p->cy, dx1 = x1 - x2, dy1 = y1 - y2;
    rp_cubic(p, p->cx + dx0 - dx0 / 3, p->cy + dy0 - dy0 / 3, x2 + dx1 - dx1 / 3, y2 + dy1 - dy1 / 3, x2, y2);
}
void rp_close(RPath *p)
{
    if (p->n && p->v[p->n - 1] != RP_CLOSE) put(p, RP_CLOSE, 0);
    p->cx = p->sx; p->cy = p->sy;
}
void rp_rect(RPath *p, s32 x, s32 y, s32 w, s32 h)
{
    rp_move(p, x, y); rp_line(p, x + w, y); rp_line(p, x + w, y + h); rp_line(p, x, y + h); rp_close(p);
}
void rm_mul(RMat *o, const RMat *a, const RMat *b)
{
    RMat t;
    t.a = fmul(a->a, b->a) + fmul(a->b, b->c);
    t.b = fmul(a->a, b->b) + fmul(a->b, b->d);
    t.c = fmul(a->c, b->a) + fmul(a->d, b->c);
    t.d = fmul(a->c, b->b) + fmul(a->d, b->d);
    t.e = fmul(a->e, b->a) + fmul(a->f, b->c) + b->e;
    t.f = fmul(a->e, b->b) + fmul(a->f, b->d) + b->f;
    *o = t;
}

/* ---- small arithmetic -------------------------------------------------- */
u32 r_isqrt(u64 v)
{
    u64 r = 0, b = (u64)1 << 62;
    while (b > v) b >>= 2;
    while (b) {
        if (v >= r + b) { v -= r + b; r = (r >> 1) + b; } else r >>= 1;
        b >>= 2;
    }
    return (u32)r;
}
u64 r_udiv(u64 n, u64 d)
{
    u64 q = 0, r = 0;
    int i;
    if (!d) return ~(u64)0;
    for (i = 63; i >= 0; i--) {
        r = r << 1 | (n >> i & 1);
        if (r >= d) { r -= d; q |= (u64)1 << i; }
    }
    return q;
}

/* A point to the device, in 1/256 pixel. */
static s32 lim(s64 v) { return v > LIM ? LIM : v < -LIM ? -LIM : (s32)v; }
static void xf(const RMat *m, const s32 *p, s32 *o)
{
    o[0] = lim(((s64)m->a * p[0] + (s64)m->c * p[1] + ((s64)m->e << 16) + (1 << 23)) >> 24);
    o[1] = lim(((s64)m->b * p[0] + (s64)m->d * p[1] + ((s64)m->f << 16) + (1 << 23)) >> 24);
}

/* ---- curves into lines -------------------------------------------------
 * Halved (de Casteljau, in whole numbers) until the larger second
 * difference of the control points says the chord strays under tol:
 * a cubic strays at most 3/4 of it.  At most 16 halvings. */
static s32 mid(s32 a, s32 b) { return (s32)(((s64)a + b) >> 1); }
static s64 dd(s32 a, s32 b, s32 c) { s64 v = (s64)a - 2 * (s64)b + c; return v < 0 ? -v : v; }
static int outside(const s32 *c, const s32 *box)
{
    int k, l = 1, r = 1, t = 1, b = 1;
    for (k = 0; k < 8; k += 2) {
        if (c[k] > box[0]) l = 0;
        if (c[k] < box[1]) r = 0;
        if (c[k + 1] > box[2]) t = 0;
        if (c[k + 1] < box[3]) b = 0;
    }
    return l | r | t | b;
}
/* box (x0, x1, y0, y1) or 0: a piece wholly left, right, above or below it
 * is drawn as its chord, which covers the same there */
void r_flatten(const s32 *p0, s32 tol, const s32 *box, void (*fn)(void *, s32, s32), void *ctx)
{
    s32 st[17 * 8];
    u8 lv[17];
    int sp = 0, i;
    for (i = 0; i < 8; i++) st[i] = p0[i];
    lv[0] = 0;
    for (;;) {
        s32 *c = st + sp * 8;
        s64 d = dd(c[0], c[2], c[4]), e;
        if ((e = dd(c[1], c[3], c[5])) > d) d = e;
        if ((e = dd(c[2], c[4], c[6])) > d) d = e;
        if ((e = dd(c[3], c[5], c[7])) > d) d = e;
        if (lv[sp] >= 16 || d * 3 <= (s64)tol * 4 || (box && outside(c, box))) {
            fn(ctx, c[6], c[7]);
            if (!sp--) return;
            continue;
        }
        {   /* the right half stays at sp, the left goes on top and is done first */
            s32 *l = c + 8, k;
            for (k = 0; k < 2; k++) {
                s32 a = c[k], b = c[2 + k], cc = c[4 + k], d3 = c[6 + k];
                s32 ab = mid(a, b), bc = mid(b, cc), cd = mid(cc, d3), abc = mid(ab, bc), bcd = mid(bc, cd), m = mid(abc, bcd);
                l[k] = a; l[2 + k] = ab; l[4 + k] = abc; l[6 + k] = m;
                c[k] = m; c[2 + k] = bcd; c[4 + k] = cd;
            }
            lv[sp + 1] = ++lv[sp];
            sp++;
        }
    }
}

/* ---- cells ------------------------------------------------------------- */
static void flush(Raster *r)
{
    if ((r->cov | r->area) && r->ex < r->clip.x1) {
        if (r->ncell >= r->maxcell - r->maxcell / 4) r->full = 1;     /* a quarter kept: a row's order, 4 bytes a cell */
        else {
            RCell *c = r->cells + r->ncell;
            int k = r->ey - r->by0;
            c->x = r->ex; c->cover = r->cov; c->area = r->area;
            c->next = r->rows[k]; r->rows[k] = r->ncell++;
        }
    }
    r->cov = r->area = 0;
}
static void add(Raster *r, int ex, int ey, s32 cover, s32 area)
{
    if (ex != r->ex || ey != r->ey) { flush(r); r->ex = ex; r->ey = ey; }
    r->cov += cover; r->area += area;
}

/* A piece within row ey, its heights fy0..fy1 within the row (0..256),
 * walked across the cells it passes. */
static void piece(Raster *r, int ey, s32 x0, s32 fy0, s32 x1, s32 fy1)
{
    s32 dy = fy1 - fy0, xa = x0, ya = fy0;
    int ex;
    if (!dy) return;
    if (x0 >> 8 == x1 >> 8) { ex = x0 >> 8; add(r, ex, ey, dy, dy * ((x0 & 255) + (x1 & 255))); return; }
    if (x0 < x1) {
        s32 dx = x1 - x0;
        for (ex = x0 >> 8;; ex++) {
            s32 xb = (ex + 1) << 8, yb;
            if (xb >= x1) { add(r, ex, ey, fy1 - ya, (fy1 - ya) * (xa + x1 - 2 * (ex << 8))); return; }
            yb = fy0 + muldiv(xb - x0, dy, dx);
            add(r, ex, ey, yb - ya, (yb - ya) * (xa - (ex << 8) + 256));
            xa = xb; ya = yb;
        }
    } else {
        s32 dx = x0 - x1;
        for (ex = (x0 - 1) >> 8;; ex--) {
            s32 xb = ex << 8, yb;
            if (xb <= x1) { add(r, ex, ey, fy1 - ya, (fy1 - ya) * (xa + x1 - 2 * xb)); return; }
            yb = fy0 + muldiv(x0 - xb, dy, dx);
            add(r, ex, ey, yb - ya, (yb - ya) * (xa - xb));
            xa = xb; ya = yb;
        }
    }
}

/* A line inside the band and the clip, cut at each row it crosses. */
static void cells(Raster *r, s32 x0, s32 y0, s32 x1, s32 y1)
{
    s32 dx = x1 - x0, dy = y1 - y0, xa = x0, ya = y0, yb, xb;
    int row;
    if (!dy) return;
    if (dy > 0) {
        for (row = y0 >> 8, yb = (row + 1) << 8;; row++, yb += 256) {
            if (yb >= y1) { piece(r, row, xa, ya - (row << 8), x1, y1 - (row << 8)); return; }
            xb = x0 + muldiv(yb - y0, dx, dy);
            piece(r, row, xa, ya - (row << 8), xb, 256);
            xa = xb; ya = yb;
        }
    } else {
        for (row = (y0 - 1) >> 8, yb = row << 8;; row--, yb -= 256) {
            if (yb <= y1) { piece(r, row, xa, ya - (row << 8), x1, y1 - (row << 8)); return; }
            xb = x0 + muldiv(yb - y0, dx, dy);
            piece(r, row, xa, ya - (row << 8), xb, 0);
            xa = xb; ya = yb;
        }
    }
}

/* Right of the left edge already: what passes the right edge is dropped. */
static void segr(Raster *r, s32 x0, s32 y0, s32 x1, s32 y1)
{
    s32 R = r->xhi;
    if (x0 >= R && x1 >= R) return;
    if (x0 > R) { y0 += muldiv(R - x0, y1 - y0, x1 - x0); x0 = R; }
    else if (x1 > R) { y1 = y0 + muldiv(R - x0, y1 - y0, x1 - x0); x1 = R; }
    cells(r, x0, y0, x1, y1);
}

/* One straight piece of the outline, in 1/256 pixel on the device. */
static void seg(Raster *r, s32 x0, s32 y0, s32 x1, s32 y1)
{
    s32 lo = r->ylo, hi = r->yhi, L = r->xlo, ym;
    if (y0 == y1 || (y0 <= lo && y1 <= lo) || (y0 >= hi && y1 >= hi)) return;
    if (y0 < lo) { x0 += muldiv(lo - y0, x1 - x0, y1 - y0); y0 = lo; }
    else if (y0 > hi) { x0 += muldiv(hi - y0, x1 - x0, y1 - y0); y0 = hi; }
    if (y1 < lo) { x1 = x0 + muldiv(lo - y0, x1 - x0, y1 - y0); y1 = lo; }
    else if (y1 > hi) { x1 = x0 + muldiv(hi - y0, x1 - x0, y1 - y0); y1 = hi; }
    if (x0 >= r->xhi && x1 >= r->xhi) return;
    if (x0 <= L && x1 <= L) { cells(r, L, y0, L, y1); return; }
    if (x0 < L) {
        ym = y0 + muldiv(L - x0, y1 - y0, x1 - x0);
        cells(r, L, y0, L, ym); segr(r, L, ym, x1, y1);
    } else if (x1 < L) {
        ym = y0 + muldiv(L - x0, y1 - y0, x1 - x0);
        segr(r, x0, y0, L, ym); cells(r, L, ym, L, y1);
    } else segr(r, x0, y0, x1, y1);
}

static s32 s_px, s_py;                   /* the walk's current point (one walk at a time) */
static void lineto(void *ctx, s32 x, s32 y) { seg((Raster *)ctx, s_px, s_py, x, y); s_px = x; s_py = y; }

/* Every piece of the path, for the band being done. */
static void walk(Raster *r, const RPath *p, const RMat *m)
{
    const s32 *v = p->v;
    s32 q[8], sx = 0, sy = 0;
    int i = 0, n = p->n, open = 0;
    s_px = s_py = 0;
    while (i < n) {
        int op = v[i++];
        if (op == RP_MOVE && i + 2 <= n) {
            if (open) seg(r, s_px, s_py, sx, sy);
            xf(m, v + i, q); i += 2;
            s_px = sx = q[0]; s_py = sy = q[1]; open = 1;
        } else if (op == RP_LINE && i + 2 <= n) {
            xf(m, v + i, q); i += 2;
            lineto(r, q[0], q[1]); open = 1;
        } else if (op == RP_CUBIC && i + 6 <= n) {
            s32 box[4];
            q[0] = s_px; q[1] = s_py;
            xf(m, v + i, q + 2); xf(m, v + i + 2, q + 4); xf(m, v + i + 4, q + 6); i += 6;
            /* pieces wholly outside the band, left or right of the clip: chords do the same */
            box[0] = r->xlo; box[1] = r->xhi; box[2] = r->ylo; box[3] = r->yhi;
            r_flatten(q, r->tol, box, lineto, r);
            open = 1;
        } else if (op == RP_CLOSE) {
            if (open) lineto(r, sx, sy);
        } else return;
    }
    if (open) seg(r, s_px, s_py, sx, sy);
}

/* ---- rows into spans ---------------------------------------------------- */
static int alpha(const Raster *r, s32 v)
{
    if (v < 0) v = -v;
    v >>= 9;
    if (r->eo) {
        v &= 511;
        if (v > 256) v = 512 - v;
    }
    return v > 255 ? 255 : v;
}

/* Through the clip's mask, if it has one, to the caller. */
static void out(Raster *r, int y, int x, int n, const u8 *cov, int c)
{
    const RClip *k = &r->clip;
    if (k->mask) {
        const u8 *m = k->mask + (y - k->my) * k->mw + (x - k->mx);
        u8 *t = r->line2;
        int i, any = 0;
        for (i = 0; i < n; i++) {
            int v = (cov ? cov[i] : c) * m[i] + 128;
            any |= t[i] = (u8)((v + (v >> 8)) >> 8);
        }
        if (!any) return;
        cov = t;
    }
    r->span(r->ctx, y, x, n, cov, c);
}

static void sweep(Raster *r)
{
    s32 *ix = (s32 *)(r->cells + r->ncell);
    int k;
    for (k = 0; k < r->by1 - r->by0; k++) {
        int y = r->by0 + k, n = 0, i, gap, prev = 0, run = 0, rn = 0;
        s32 acc = 0;
        for (i = r->rows[k]; i >= 0; i = r->cells[i].next) ix[n++] = i;
        if (!n) continue;
        for (gap = 1; gap < n / 3; gap = gap * 3 + 1) ;
        for (; gap > 0; gap /= 3)                  /* Shell's sort, by x */
            for (i = gap; i < n; i++) {
                s32 t = ix[i], x = r->cells[t].x;
                int j = i;
                while (j >= gap && r->cells[ix[j - gap]].x > x) { ix[j] = ix[j - gap]; j -= gap; }
                ix[j] = t;
            }
        for (i = 0; i < n;) {
            int cx = r->cells[ix[i]].x;
            s32 cv = 0, ar = 0;
            while (i < n && r->cells[ix[i]].x == cx) { cv += r->cells[ix[i]].cover; ar += r->cells[ix[i]].area; i++; }
            if (rn && run + rn != cx) { out(r, y, run, rn, r->line, 0); rn = 0; }
            if (acc && prev + 1 < cx) {
                int a = alpha(r, acc << 9);
                if (a) out(r, y, prev + 1, cx - prev - 1, 0, a);
            }
            if (!rn) run = cx;
            r->line[rn++] = (u8)alpha(r, ((acc + cv) << 9) - ar);
            acc += cv; prev = cx;
        }
        if (rn) out(r, y, run, rn, r->line, 0);
        if (acc && prev + 1 < r->clip.x1) {
            int a = alpha(r, acc << 9);
            if (a) out(r, y, prev + 1, r->clip.x1 - prev - 1, 0, a);
        }
    }
}

/* ---- the calls --------------------------------------------------------- */
int r_init(Raster *r, void *mem, u32 size)
{
    u8 *m = (u8 *)mem + ((4 - ((unsigned long)mem & 3)) & 3);
    u32 rest;
    if (size < 65536) return -1;
    rest = size - (u32)(m - (u8 *)mem);
    r->linecap = 4096; r->line = m; r->line2 = m + 4096; m += 8192;
    r->maxrows = 1024; r->rows = (s32 *)m; m += 4096;
    rest -= 12288;
    r->nwork = (int)(rest / 3 / 4); r->work = (s32 *)m; m += r->nwork * 4;
    r->maxcell = (int)((rest - r->nwork * 4) / sizeof(RCell)); r->cells = (RCell *)m;
    r->clip.x0 = r->clip.y0 = 0; r->clip.x1 = 4096; r->clip.y1 = 4096; r->clip.mask = 0;
    r->tol = 10; r->span = 0; r->ctx = 0;
    return 0;
}

void r_clip_rect(Raster *r, int x0, int y0, int x1, int y1)
{
    RClip *k = &r->clip;
    if (x0 > k->x0) k->x0 = x0;
    if (y0 > k->y0) k->y0 = y0;
    if (x1 < k->x1) k->x1 = x1;
    if (y1 < k->y1) k->y1 = y1;
    if (k->x1 < k->x0) k->x1 = k->x0;
    if (k->y1 < k->y0) k->y1 = k->y0;
}

/* The path's box on the device, in whole pixels, cut to the clip. */
int r_box(const RPath *p, const RMat *m, int box[4])
{
    s32 x0 = LIM, y0 = LIM, x1 = -LIM, y1 = -LIM, q[2];
    int i = 0;
    while (i < p->n) {
        int op = p->v[i++], k = op == RP_CUBIC ? 3 : op == RP_CLOSE ? 0 : 1;
        if (op < RP_MOVE || op > RP_CLOSE || i + 2 * k > p->n) break;
        for (; k; k--, i += 2) {
            xf(m, p->v + i, q);
            if (q[0] < x0) x0 = q[0];
            if (q[0] > x1) x1 = q[0];
            if (q[1] < y0) y0 = q[1];
            if (q[1] > y1) y1 = q[1];
        }
    }
    if (x1 < x0) return 0;
    box[0] = x0 >> 8; box[1] = y0 >> 8; box[2] = (x1 + 255) >> 8; box[3] = (y1 + 255) >> 8;
    return 1;
}

void r_fill_at(Raster *r, const RPath *p, const RMat *m, int evenodd, const int bx[4])
{
    int X0 = bx[0], Y0 = bx[1], X1 = bx[2], Y1 = bx[3], y, h;
    if (X0 < r->clip.x0) X0 = r->clip.x0;
    if (Y0 < r->clip.y0) Y0 = r->clip.y0;
    if (X1 > r->clip.x1) X1 = r->clip.x1;
    if (Y1 > r->clip.y1) Y1 = r->clip.y1;
    if (X1 <= X0 || Y1 <= Y0 || !r->span) return;
    r->eo = evenodd;
    r->xlo = X0 << 8; r->xhi = r->clip.x1 << 8;       /* the clip's edge: a side on the box's edge must stay */
    h = Y1 - Y0 < r->maxrows ? Y1 - Y0 : r->maxrows;
    for (y = Y0; y < Y1;) {
        int e = y + h < Y1 ? y + h : Y1, k;
        r->by0 = y; r->by1 = e; r->ylo = y << 8; r->yhi = e << 8;
        r->ncell = 0; r->full = 0; r->ex = 0x7FFFFFFF; r->ey = 0; r->cov = r->area = 0;
        for (k = 0; k < e - y; k++) r->rows[k] = -1;
        walk(r, p, m);
        flush(r);
        if (r->full && h > 1) { h = (h + 1) >> 1; continue; }
        sweep(r);
        y = e;
    }
}

int r_fill(Raster *r, const RPath *p, const RMat *m, int evenodd)
{
    int bx[4];
    if (r_box(p, m, bx)) r_fill_at(r, p, m, evenodd, bx);
    return p->err ? -1 : 0;
}

typedef struct { u8 *buf; int x0, y0, w; } MaskTo;
static void mask_span(void *ctx, int y, int x, int n, const u8 *cov, int c)
{
    MaskTo *t = ctx;
    u8 *d = t->buf + (y - t->y0) * t->w + (x - t->x0);
    if (cov) rcopy8(d, cov, (u32)n); else rfill8(d, c, (u32)n);
}

int r_clip_path(Raster *r, const RPath *p, const RMat *m, int evenodd, u8 *buf, u32 cap)
{
    int bx[4];
    RSpanFn fn = r->span;
    void *ctx = r->ctx;
    MaskTo t;
    if (!r_box(p, m, bx)) { r->clip.x1 = r->clip.x0; r->clip.y1 = r->clip.y0; return 0; }
    if (bx[0] < r->clip.x0) bx[0] = r->clip.x0;
    if (bx[1] < r->clip.y0) bx[1] = r->clip.y0;
    if (bx[2] > r->clip.x1) bx[2] = r->clip.x1;
    if (bx[3] > r->clip.y1) bx[3] = r->clip.y1;
    if (bx[2] <= bx[0] || bx[3] <= bx[1]) { r->clip.x1 = r->clip.x0; r->clip.y1 = r->clip.y0; return 0; }
    if ((u32)(bx[2] - bx[0]) * (u32)(bx[3] - bx[1]) > cap) return -1;
    t.buf = buf; t.x0 = bx[0]; t.y0 = bx[1]; t.w = bx[2] - bx[0];
    rfill8(buf, 0, (u32)t.w * (u32)(bx[3] - bx[1]));
    r->span = mask_span; r->ctx = &t;
    r_fill_at(r, p, m, evenodd, bx);
    r->span = fn; r->ctx = ctx;
    r->clip.x0 = bx[0]; r->clip.y0 = bx[1]; r->clip.x1 = bx[2]; r->clip.y1 = bx[3];
    r->clip.mask = buf; r->clip.mx = bx[0]; r->clip.my = bx[1]; r->clip.mw = t.w;
    return 0;
}

void r_blit(Raster *r, const u8 *cov, int stride, int x, int y, int w, int h)
{
    int x0 = x > r->clip.x0 ? x : r->clip.x0, x1 = x + w < r->clip.x1 ? x + w : r->clip.x1;
    int y0 = y > r->clip.y0 ? y : r->clip.y0, y1 = y + h < r->clip.y1 ? y + h : r->clip.y1;
    if (x1 <= x0 || !r->span) return;
    for (; y0 < y1; y0++) out(r, y0, x0, x1 - x0, cov + (y0 - y) * stride + (x0 - x), 0);
}

/* gray over the page: d + (g - d) * a / 255 */
void r_gray(void *ctx, int y, int x, int n, const u8 *cov, int c)
{
    RGray *g = ctx;
    u8 *d = g->pix + y * g->stride + x;
    int gv = g->gray, i;
    if (!cov && c >= 255) { rfill8(d, gv, (u32)n); return; }
    for (i = 0; i < n; i++) {
        int a = cov ? cov[i] : c;
        if (a) d[i] = (u8)(d[i] + (((gv - d[i]) * a * 257 + 32768) >> 16));
    }
}
