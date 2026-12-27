/* rpriv.h -- what the raster library's own files share, and nobody else. */
#ifndef RPRIV_H
#define RPRIV_H
#include "raster.h"

/* a*b/c with the product in 64 bits; c must not be 0 and the answer must
 * fit in 32 (one multiply and one divide on the Pentium, no library). */
static inline s32 muldiv(s32 a, s32 b, s32 c)
{
#if defined(__i386__)
    s32 q, r;
    __asm__("imull %3\n\tidivl %4" : "=a"(q), "=&d"(r) : "0"(a), "rm"(b), "rm"(c) : "cc");
    return q;
#else
    return (s32)((s64)a * b / c);
#endif
}
/* a*b/c, saturating when the answer would not fit (and 0 for c = 0) */
static inline s32 sdiv(s32 a, s32 b, s32 c)
{
    s64 p = (s64)a * b;
    u64 ap = (u64)(p < 0 ? -p : p), ac = (u64)(c < 0 ? -(s64)c : c);
    if (!c) return 0;
    if (ap >> 30 >= ac) return (p < 0) != (c < 0) ? -0x7FFFFFFF : 0x7FFFFFFF;
    return muldiv(a, b, c);
}
static inline s32 fmul(s32 a, s32 b) { return (s32)(((s64)a * b) >> 16); }
static inline s32 iabs(s32 v) { return v < 0 ? -v : v; }

/* Bytes from a font, big-endian, 0 past the end. */
static inline u32 rd8(const u8 *d, u32 n, u32 o) { return o < n ? d[o] : 0; }
static inline u32 rd16(const u8 *d, u32 n, u32 o) { return o < n && n - o >= 2 ? (u32)d[o] << 8 | d[o + 1] : 0; }
static inline u32 rd32(const u8 *d, u32 n, u32 o)
{
    return o < n && n - o >= 4 ? (u32)d[o] << 24 | (u32)d[o + 1] << 16 | (u32)d[o + 2] << 8 | d[o + 3] : 0;
}

static inline void rfill8(u8 *d, int c, u32 n) { while (n--) *d++ = (u8)c; }
static inline void rcopy8(u8 *d, const u8 *s, u32 n) { while (n--) *d++ = *s++; }

u32  r_isqrt(u64 v);
u64  r_udiv(u64 n, u64 d);                       /* without the C library's helper */
void r_flatten(const s32 *p, s32 tol, const s32 *box, void (*fn)(void *, s32, s32), void *ctx);
int  r_box(const RPath *p, const RMat *m, int box[4]);    /* in pixels; 0 if empty */
void r_fill_at(Raster *r, const RPath *p, const RMat *m, int evenodd, const int box[4]);

/* the font kinds' own */
int  cff_open(RFont *f, const u8 *d, u32 n);
int  cff_outline(RFont *f, int gid, RPath *p, s32 *adv);
int  cff_by_name(RFont *f, const char *name, int len);
int  cff_by_code(RFont *f, int code);
int  cff_by_cid(RFont *f, int cid);
int  t1_open(RFont *f, const u8 *d, u32 n, u8 *w, u32 wn);
int  t1_outline(RFont *f, int gid, RPath *p, s32 *adv);
int  t1_by_name(RFont *f, const char *name, int len);
int  t1_by_code(RFont *f, int code);
int  s14_outline(RFont *f, int ch, RPath *p, s32 *adv);
s32  r_real(const u8 *d, u32 n, u32 *pos, int frac, int ps);  /* a CFF real (ps 0) or a PostScript number */
int  r_std_find(const char *name, int len);      /* a standard string's SID, or -1 */
#endif
