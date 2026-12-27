/* ===========================================================================
 * stroke.c -- a line with width, turned into a shape and filled.
 *
 * Each subpath is cut into straight pieces in user space (so a matrix
 * that squashes squashes the pen too), then walked down its left side and
 * back up its right, with a join at each corner on the outer side (miter,
 * round or bevel) and through the corner itself on the inner side, and a
 * cap at each end.  A closed subpath gives two rings, one each side.  All
 * of it turns the same way round, so the nonzero rule fills the union.
 * Round joins and caps are whole circles laid over the corner.  Dashes
 * cut the pieces first and each dash is stroked with its caps.
 * ===========================================================================
 */
#include "rpriv.h"
#pragma GCC optimize("Os")       /* small over fast: lines on a page are few; the filler does the work */

#define PLIM (1 << 29)                   /* user positions kept within 8192 units */
#define KAPPA 36195                      /* 0.5523: a quarter circle as a cubic */

typedef struct {
    Raster *r; const RMat *m; const RStroke *s;
    s32 hw, tol;
    s32 *pt; int npt, maxpt;             /* the subpath, cut into straight pieces */
    s32 *pc; int npc;                    /* a dash's points                */
    RPath out;
    int drawn, pieces;
    s32 sum;                             /* the dash pattern's length      */
    s32 dl[16]; int nd;                  /* the dashes, at most 16 of 1024 units each */
} St;

static void emit(St *s)
{
    if (s->out.n) r_fill(s->r, &s->out, s->m, 0);
    rp_init(&s->out, s->out.v, s->out.cap);
}

/* A piece's direction (16.16, length 1) and its left side's offset. */
static void dirn(const St *s, const s32 *a, const s32 *b, s32 *u, s32 *n)
{
    s32 dx = b[0] - a[0], dy = b[1] - a[1];
    s32 len = (s32)r_isqrt((u64)((s64)dx * dx) + (u64)((s64)dy * dy));
    if (!len) { u[0] = R_ONE; u[1] = 0; n[0] = 0; n[1] = s->hw; return; }
    u[0] = muldiv(dx, R_ONE, len); u[1] = muldiv(dy, R_ONE, len);
    n[0] = -muldiv(dy, s->hw, len); n[1] = muldiv(dx, s->hw, len);
}
static void to(St *s, const s32 *p, s32 dx, s32 dy) { rp_line(&s->out, p[0] + dx, p[1] + dy); }

/* At corner P, now at P+n1: on to P+n2, by the join if this is the outer side. */
static void join(St *s, const s32 *P, const s32 *u1, const s32 *n1, const s32 *u2, const s32 *n2)
{
    s64 cr = (s64)u1[0] * u2[1] - (s64)u1[1] * u2[0];
    s32 cs = (s32)(((s64)u1[0] * u2[0] + (s64)u1[1] * u2[1]) >> 16);
    if (cr > 0) { to(s, P, 0, 0); to(s, P, n2[0], n2[1]); return; }          /* inner */
    if (n1[0] == n2[0] && n1[1] == n2[1]) return;
    if (s->s->join == RJ_MITER) {
        s32 one = R_ONE + cs, L = s->s->miter > (100 << 16) ? 100 << 16 : s->s->miter;
        if (one > 0 && (s64)one * (((s64)L * L) >> 16) >= (s64)2 << 32)
            to(s, P, sdiv(n1[0] + n2[0], R_ONE, one), sdiv(n1[1] + n2[1], R_ONE, one));
    }
    to(s, P, n2[0], n2[1]);
}

static void circle(St *s, const s32 *c)
{
    RPath *o = &s->out;
    s32 x = c[0], y = c[1], r = s->hw, k = fmul(r, KAPPA);
    rp_move(o, x + r, y);
    rp_cubic(o, x + r, y - k, x + k, y - r, x, y - r);
    rp_cubic(o, x - k, y - r, x - r, y - k, x - r, y);
    rp_cubic(o, x - r, y + k, x - k, y + r, x, y + r);
    rp_cubic(o, x + k, y + r, x + r, y + k, x + r, y);
    rp_close(o);
}

/* A dot: a subpath of one point (a circle or a square by the cap). */
static void dot(St *s, const s32 *p, const s32 *u)
{
    s32 n[2], a[2];
    if (s->s->cap == RC_ROUND) { circle(s, p); return; }
    if (s->s->cap != RC_SQUARE) return;
    n[0] = -fmul(u[1], s->hw); n[1] = fmul(u[0], s->hw);
    a[0] = fmul(u[0], s->hw); a[1] = fmul(u[1], s->hw);
    rp_move(&s->out, p[0] - a[0] + n[0], p[1] - a[1] + n[1]);
    to(s, p, a[0] + n[0], a[1] + n[1]); to(s, p, a[0] - n[0], a[1] - n[1]);
    to(s, p, -a[0] - n[0], -a[1] - n[1]); rp_close(&s->out);
}

#define PT(i) (p + 2 * (rev ? n - 1 - (i) : (i)))
/* The left side of an open polyline, already at its first point; ends at
 * its last point's offset, the last piece's direction left in u, nn. */
static void side(St *s, const s32 *p, int n, int rev, s32 *u, s32 *nn)
{
    s32 ub[2], nb[2];
    int i;
    dirn(s, PT(0), PT(1), u, nn);
    to(s, PT(0), nn[0], nn[1]);
    for (i = 1; i < n - 1; i++) {
        dirn(s, PT(i), PT(i + 1), ub, nb);
        to(s, PT(i), nn[0], nn[1]);
        join(s, PT(i), u, nn, ub, nb);
        u[0] = ub[0]; u[1] = ub[1]; nn[0] = nb[0]; nn[1] = nb[1];
    }
    to(s, PT(n - 1), nn[0], nn[1]);
}
/* One ring round a closed polyline, its left side. */
static void ring(St *s, const s32 *p, int n, int rev)
{
    s32 ua[2], na[2], ub[2], nb[2];
    int i;
    dirn(s, PT(n - 1), PT(0), ua, na);
    rp_move(&s->out, PT(0)[0] + na[0], PT(0)[1] + na[1]);
    for (i = 0; i < n; i++) {
        dirn(s, PT(i), PT((i + 1) % n), ub, nb);
        join(s, PT(i), ua, na, ub, nb);
        to(s, PT((i + 1) % n), nb[0], nb[1]);
        ua[0] = ub[0]; ua[1] = ub[1]; na[0] = nb[0]; na[1] = nb[1];
    }
    rp_close(&s->out);
}
#undef PT

/* Round joins (and caps): circles where the corner turns enough to show. */
static void rounds(St *s, const s32 *p, int n, int closed)
{
    s32 ua[2], na[2], ub[2], nb[2];
    int i;
    if (s->s->cap == RC_ROUND && !closed) { circle(s, p); circle(s, p + 2 * (n - 1)); }
    if (s->s->join != RJ_ROUND) return;
    for (i = closed ? 0 : 1; i < (closed ? n : n - 1); i++) {
        s32 cs;
        dirn(s, p + 2 * ((i + n - 1) % n), p + 2 * i, ua, na);
        dirn(s, p + 2 * i, p + 2 * ((i + 1) % n), ub, nb);
        cs = (s32)(((s64)ua[0] * ub[0] + (s64)ua[1] * ub[1]) >> 16);
        if (fmul(s->hw, R_ONE - cs) >> 2 > s->tol) circle(s, p + 2 * i);
    }
}

static void open_line(St *s, const s32 *p, int n)
{
    s32 u0[2], n0[2], u[2], nn[2], e[2];
    int sq = s->s->cap == RC_SQUARE;
    if (s->out.n > s->out.cap - s->out.cap / 4) emit(s);
    dirn(s, p, p + 2, u0, n0);
    e[0] = sq ? fmul(u0[0], s->hw) : 0; e[1] = sq ? fmul(u0[1], s->hw) : 0;
    rp_move(&s->out, p[0] + n0[0] - e[0], p[1] + n0[1] - e[1]);
    side(s, p, n, 0, u, nn);
    if (sq) {
        e[0] = fmul(u[0], s->hw); e[1] = fmul(u[1], s->hw);
        to(s, p + 2 * (n - 1), nn[0] + e[0], nn[1] + e[1]);
        to(s, p + 2 * (n - 1), -nn[0] + e[0], -nn[1] + e[1]);
    }
    side(s, p, n, 1, u, nn);
    if (sq) {
        e[0] = fmul(u0[0], s->hw); e[1] = fmul(u0[1], s->hw);
        to(s, p, -n0[0] - e[0], -n0[1] - e[1]);
    }
    rp_close(&s->out);
    rounds(s, p, n, 0);
}

/* A dash's points, as the walk along the subpath finds them. */
static void dash_pt(St *s, s32 x, s32 y)
{
    if (s->npc && s->pc[2 * s->npc - 2] == x && s->pc[2 * s->npc - 1] == y) return;
    if (s->npc < s->maxpt) { s->pc[2 * s->npc] = x; s->pc[2 * s->npc + 1] = y; s->npc++; }
}
static void dash_end(St *s, const s32 *u)
{
    if (s->npc >= 2) open_line(s, s->pc, s->npc);
    else if (s->npc == 1) dot(s, s->pc, u);
    s->npc = 0;
    s->pieces++;
}

static void dashes(St *s, const s32 *p, int n, int closed)
{
    const RStroke *k = s->s;
    s32 left, ph = k->phase, per = s->sum * (s->nd & 1 ? 2 : 1), u[2] = { R_ONE, 0 }, nn[2];
    int di = 0, on = 1, i;
    ph %= per;
    if (ph < 0) ph += per;
    left = s->dl[0];
    while (ph >= left) { ph -= left; di = (di + 1) % s->nd; on = !on; left = s->dl[di]; }
    left -= ph;
    s->npc = 0;
    if (on) dash_pt(s, p[0], p[1]);
    for (i = 0; i < (closed ? n : n - 1); i++) {
        const s32 *a = p + 2 * i, *b = p + 2 * ((i + 1) % n);
        s32 len = (s32)r_isqrt((u64)((s64)(b[0] - a[0]) * (b[0] - a[0])) + (u64)((s64)(b[1] - a[1]) * (b[1] - a[1]))), pos = 0;
        dirn(s, a, b, u, nn);
        while (len - pos > left) {
            pos += left;
            {
                s32 x = a[0] + muldiv(b[0] - a[0], pos, len), y = a[1] + muldiv(b[1] - a[1], pos, len);
                if (on) { dash_pt(s, x, y); dash_end(s, u); }
                else { s->npc = 0; dash_pt(s, x, y); }
            }
            if (s->pieces > 100000) return;               /* dashes finer than anyone can see */
            on = !on; di = (di + 1) % s->nd; left = s->dl[di];
        }
        left -= len - pos;
        if (on) dash_pt(s, b[0], b[1]);
    }
    if (on) dash_end(s, u);
}

/* A subpath in pt is done: stroke it. */
static void finish(St *s, int closed)
{
    s32 *p = s->pt, u[2] = { R_ONE, 0 };
    int n = s->npt;
    s->npt = 0;
    if (!s->drawn || !n) return;
    s->drawn = 0;
    if (closed && n > 1 && p[0] == p[2 * n - 2] && p[1] == p[2 * n - 1]) n--;
    if (n == 1) { if (s->out.n > s->out.cap / 2) emit(s); dot(s, p, u); return; }
    if (s->sum) { dashes(s, p, n, closed); return; }
    if (!closed) { open_line(s, p, n); return; }
    if (s->out.n > s->out.cap / 2) emit(s);
    ring(s, p, n, 0); ring(s, p, n, 1);
    rounds(s, p, n, 1);
}

static void addpt(void *ctx, s32 x, s32 y)
{
    St *s = ctx;
    x = x > PLIM ? PLIM : x < -PLIM ? -PLIM : x;
    y = y > PLIM ? PLIM : y < -PLIM ? -PLIM : y;
    if (s->npt && s->pt[2 * s->npt - 2] == x && s->pt[2 * s->npt - 1] == y) return;
    if (s->npt == s->maxpt) {                      /* no room: stroke what there is, go on from its end */
        s32 lx = s->pt[2 * s->npt - 2], ly = s->pt[2 * s->npt - 1];
        s->drawn = 1; finish(s, 0);
        s->pt[0] = lx; s->pt[1] = ly; s->npt = 1;
    }
    s->pt[2 * s->npt] = x; s->pt[2 * s->npt + 1] = y; s->npt++;
}

int r_stroke(Raster *r, const RPath *p, const RMat *m, const RStroke *k)
{
    St s;
    s32 sc, q[8], sx = 0, sy = 0, det;
    s64 dt;
    int i = 0, nw = r->nwork;
    s.r = r; s.m = m; s.s = k;
    /* how much the matrix enlarges: the larger column for flatness, the
     * square root of its determinant for the thinnest line */
    sc = iabs(m->a) + iabs(m->b);
    if (iabs(m->c) + iabs(m->d) > sc) sc = iabs(m->c) + iabs(m->d);
    dt = (s64)m->a * m->d - (s64)m->b * m->c;
    det = (s32)r_isqrt((u64)(dt < 0 ? -dt : dt));
    if (!sc || !det) return 0;
    s.tol = sdiv(r->tol << 8, R_ONE, sc);
    if (s.tol < 1) s.tol = 1;
    s.hw = k->width / 2;
    if (s.hw < 0) s.hw = -s.hw;
    if ((s64)s.hw * det < (s64)R_ONE << 15) s.hw = sdiv(R_ONE / 2, R_ONE, det);
    s.sum = 0;
    s.nd = k->ndash < 16 ? k->ndash : 16;
    for (i = 0; i < s.nd; i++) {
        s32 d = k->dash[i];
        if (d < 0) s.sum = -(1 << 30);
        s.sum += s.dl[i] = d > 1 << 26 ? 1 << 26 : d;
    }
    if (s.nd <= 0 || s.sum < s.tol / 4) s.sum = 0;
    s.maxpt = nw / 8;
    s.pt = r->work; s.pc = r->work + 2 * s.maxpt;
    rp_init(&s.out, r->work + 4 * s.maxpt, nw - 4 * s.maxpt);
    s.npt = s.npc = s.drawn = s.pieces = 0;
    for (i = 0; i < p->n;) {
        int op = p->v[i++];
        if (op == RP_MOVE && i + 2 <= p->n) {
            finish(&s, 0);
            sx = p->v[i]; sy = p->v[i + 1]; i += 2;
            addpt(&s, sx, sy);
        } else if (op == RP_LINE && i + 2 <= p->n) {
            if (!s.npt) addpt(&s, sx, sy);
            addpt(&s, p->v[i], p->v[i + 1]); i += 2; s.drawn = 1;
        } else if (op == RP_CUBIC && i + 6 <= p->n) {
            int j;
            if (!s.npt) addpt(&s, sx, sy);
            q[0] = s.pt[2 * s.npt - 2]; q[1] = s.pt[2 * s.npt - 1];
            for (j = 0; j < 6; j++) q[2 + j] = p->v[i + j];
            i += 6;
            r_flatten(q, s.tol, 0, addpt, &s); s.drawn = 1;
        } else if (op == RP_CLOSE) {
            if (!s.npt) addpt(&s, sx, sy);
            s.drawn = 1; finish(&s, 1);
            addpt(&s, sx, sy);
        } else break;
    }
    finish(&s, 0);
    emit(&s);
    return p->err || s.out.err ? -1 : 0;
}
