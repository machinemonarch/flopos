/* ===========================================================================
 * gcache.c -- glyphs drawn once, kept, and laid down again.
 *
 * A page of text is a few dozen different letters thousands of times.
 * Each is drawn into a coverage picture the first time it is asked for
 * at a given size, slant and quarter-pixel step across, and kept in a
 * ring: new ones go in at the head, the oldest are dropped at the tail.
 * One used again while it is among the oldest quarter is moved to the
 * head, so whatever the page keeps using stays and whatever it stopped
 * using goes: least recently used, near enough, with no lists to keep.
 * Found again by a hash of everything that went into drawing it.
 * ===========================================================================
 */
#include "rpriv.h"

typedef struct {
    u32 next;                            /* the next in its hash chain, offset+1, 0 none */
    u32 size;                            /* bytes, this header included    */
    u32 font, gid;                       /* font 0: dead (moved)           */
    s32 m[4];
    short x, y;                            /* the picture's top left from the origin pixel */
    u16 w, h;
    u32 sub;
} GEnt;

#define PATHW 16384                      /* words of outline               */
#define BITS 65536                       /* the largest picture kept       */

int rg_init(RGCache *c, void *mem, u32 size)
{
    u8 *m = (u8 *)mem + ((4 - ((unsigned long)mem & 3)) & 3);
    u32 i;
    if (size < 4 * PATHW + BITS + 131072) return -1;
    rp_init(&c->path, (s32 *)m, PATHW); m += 4 * PATHW;
    c->bits = m; c->bitcap = BITS; m += BITS;
    c->mem = m; c->size = (size - (u32)(m - (u8 *)mem)) & ~3u;
    c->head = c->tail = c->end = 0; c->count = c->wrapped = 0;
    for (i = 0; i < 512; i++) c->hash[i] = 0;
    c->hits = c->misses = c->drawn = 0;
    return 0;
}

static u32 hash(u32 font, u32 gid, const s32 *m, u32 sub)
{
    u32 h = font * 0x9E3779B1u ^ gid * 0x85EBCA6Bu ^ (u32)m[0] * 0xC2B2AE35u ^ (u32)m[1] * 31u ^ (u32)m[2] * 17u ^ (u32)m[3] * 0x27D4EB2Fu ^ sub;
    h ^= h >> 15;
    return (h * 0x2C1B3C6Du) >> 23;
}

static void unlink_(RGCache *c, GEnt *e)
{
    u32 *p = &c->hash[hash(e->font, e->gid, e->m, e->sub)], off = (u32)((u8 *)e - c->mem) + 1;
    while (*p) {
        GEnt *q = (GEnt *)(c->mem + *p - 1);
        if (*p == off) { *p = q->next; return; }
        p = &q->next;
    }
}

static void evict(RGCache *c)
{
    GEnt *e = (GEnt *)(c->mem + c->tail);
    if (e->font) unlink_(c, e);
    c->tail += e->size; c->count--;
    if (c->wrapped && c->tail >= c->end) { c->tail = 0; c->wrapped = 0; }
}

static GEnt *alloc(RGCache *c, u32 need)
{
    GEnt *e;
    need = (need + 3) & ~3u;
    if (need > c->size / 2) return 0;
    for (;;) {
        if (!c->count) { c->head = c->tail = 0; c->wrapped = 0; }
        if (!c->wrapped) {
            if (c->size - c->head >= need) break;
            c->end = c->head; c->head = 0; c->wrapped = 1;
            continue;
        }
        if (c->tail - c->head >= need) break;
        evict(c);
    }
    e = (GEnt *)(c->mem + c->head);
    e->size = need;
    c->head += need; c->count++;
    return e;
}

static u32 age(const RGCache *c, const GEnt *e)
{
    u32 p = (u32)((const u8 *)e - c->mem);
    return !c->wrapped || p >= c->tail ? p - c->tail : c->end - c->tail + p;
}

typedef struct { u8 *b; int w; } BitsTo;
static void bits_span(void *ctx, int y, int x, int n, const u8 *cov, int cv)
{
    BitsTo *t = ctx;
    u8 *d = t->b + y * t->w + x;
    if (cov) rcopy8(d, cov, (u32)n); else rfill8(d, cv, (u32)n);
}

static void put(RGCache *c, GEnt *e, u32 h)
{
    e->next = c->hash[h];
    c->hash[h] = (u32)((u8 *)e - c->mem) + 1;
}

void rg_draw(RGCache *c, Raster *r, RFont *f, int gid, const RMat *m)
{
    s32 key[4] = { m->a, m->b, m->c, m->d };
    u32 sub = (u32)(m->e >> 14) & 3, h = hash(f->id, (u32)gid, key, sub), o;
    int X = m->e >> 16, Y = (m->f + 32768) >> 16, bx[4], w, hh;
    GEnt *e;
    RMat gm;
    s32 adv;
    for (o = c->hash[h]; o; o = e->next) {
        e = (GEnt *)(c->mem + o - 1);
        if (e->font == f->id && e->gid == (u32)gid && e->sub == sub && e->m[0] == key[0] && e->m[1] == key[1]
            && e->m[2] == key[2] && e->m[3] == key[3]) {
            c->hits++;
            if (age(c, e) < c->size / 4) {           /* among the oldest: to the head */
                u32 n = (u32)e->w * e->h;
                GEnt t = *e, *ne;
                rcopy8(c->bits, (u8 *)(e + 1), n);
                unlink_(c, e); e->font = 0;
                if ((ne = alloc(c, sizeof(GEnt) + n))) {
                    u32 sz = ne->size;
                    *ne = t; ne->size = sz;
                    rcopy8((u8 *)(ne + 1), c->bits, n);
                    put(c, ne, h);
                    e = ne;
                } else { r_blit(r, c->bits, t.w, X + t.x, Y + t.y, t.w, t.h); return; }
            }
            r_blit(r, (u8 *)(e + 1), e->w, X + e->x, Y + e->y, e->w, e->h);
            return;
        }
    }
    c->misses++;
    rp_init(&c->path, c->path.v, c->path.cap);
    if (rf_outline(f, gid, &c->path, &adv) < 0 && !c->path.n) return;
    gm.a = m->a; gm.b = m->b; gm.c = m->c; gm.d = m->d; gm.e = (s32)sub << 14; gm.f = 0;
    if (!r_box(&c->path, &gm, bx)) bx[0] = bx[1] = bx[2] = bx[3] = 0;
    w = bx[2] - bx[0]; hh = bx[3] - bx[1];
    if (w > 4096 || hh > 4096 || (u32)w * (u32)hh > c->bitcap || bx[0] < -32768 || bx[1] < -32768 || bx[0] > 32767 || bx[1] > 32767) {   /* too big to keep: straight to the page */
        gm.e = m->e; gm.f = Y << 16;
        r_fill(r, &c->path, &gm, 0);
        return;
    }
    {
        RClip k = r->clip;
        RSpanFn fn = r->span;
        void *ctx = r->ctx;
        BitsTo t;
        int cb[4] = { 0, 0, w, hh };
        rfill8(c->bits, 0, (u32)w * (u32)hh);
        t.b = c->bits; t.w = w;
        r->clip.x0 = r->clip.y0 = 0; r->clip.x1 = w; r->clip.y1 = hh; r->clip.mask = 0;
        r->span = bits_span; r->ctx = &t;
        gm.e -= bx[0] << 16; gm.f -= bx[1] << 16;
        if (w && hh) r_fill_at(r, &c->path, &gm, 0, cb);
        r->clip = k; r->span = fn; r->ctx = ctx;
        c->drawn++;
    }
    if ((e = alloc(c, sizeof(GEnt) + (u32)w * (u32)hh))) {
        e->font = f->id; e->gid = (u32)gid; e->sub = sub;
        e->m[0] = key[0]; e->m[1] = key[1]; e->m[2] = key[2]; e->m[3] = key[3];
        e->x = (short)bx[0]; e->y = (short)bx[1]; e->w = (u16)w; e->h = (u16)hh;
        rcopy8((u8 *)(e + 1), c->bits, (u32)w * (u32)hh);
        put(c, e, h);
    }
    if (w && hh) r_blit(r, c->bits, w, X + bx[0], Y + bx[1], w, hh);
}
