/* ===========================================================================
 * inflate.c -- programs kept packed on the floppy, unpacked as they load.
 *
 * The build (tools/build/mkimage.py) packs ROOM.BIN and every .APP as
 * "FLZ1", the unpacked size (32 bits), then a zlib stream: deflate (RFC
 * 1951) inside zlib's wrapper (RFC 1950), whose Adler-32 at the end is
 * checked.
 *
 * Where this comes from.  The reading of deflate's codes (need, build,
 * decode, codes, fixed, dynamic) follows puff.c, Mark Adler's small
 * inflate in zlib's contrib/puff, and is an altered version of it, not
 * the original: other names, FLOPOS's memory and checks, frames drawn
 * meanwhile, a quicker copy loop (Copyright (C) 2002-2013 Mark Adler,
 * under the zlib licence in licenses/Zlib-puff.txt).  The wrapper and its
 * checksum, the jumps' way back and the loading are FLOPOS's own.
 *
 * load_packed() reads the file into the top of the program's area and
 * unpacks it from the bottom up: with packed + unpacked no bigger than the
 * area, what is written never reaches what is still to be read.  Anything
 * malformed is refused, never trusted.
 *
 * "FLZ2" is the same with one step more (the kernel's packed part, ROOM.BIN
 * and the apps it pays for; never PLAYER.BIN): the build stored every call and far jump
 * as the place it goes to, and jumps_back() below turns each back into the
 * distance once the program is unpacked.  The checksum at the end of an
 * FLZ2 stream is the finished program's, taken after that step: what runs
 * is what the build made, byte for byte, or it is refused.
 * ===========================================================================
 */
#include "flopos.h"
#include "io.h"
#include "inflate.h"

typedef struct {
    const u8 *in, *in_end;
    u32 bits, nbits;
    u8 *out, *out_start, *out_end;
    int bad;
} Z;

static u32 need(Z *z, u32 n)
{
    u32 v;
    while (z->nbits < n) {
        if (z->in >= z->in_end) { z->bad = 1; return 0; }
        z->bits |= (u32)*z->in++ << z->nbits;
        z->nbits += 8;
    }
    v = z->bits & ((1u << n) - 1);
    z->bits >>= n;
    z->nbits -= n;
    return v;
}

/* A canonical Huffman code: counts per length, symbols by code order. */
typedef struct { u16 count[16], sym[320]; } Huff;

static int build(Huff *h, const u8 *len, u32 n)
{
    u16 offs[16];
    u32 i, left = 1;
    for (i = 0; i < 16; i++) h->count[i] = 0;
    for (i = 0; i < n; i++) h->count[len[i]]++;
    h->count[0] = 0;
    for (i = 1; i < 16; i++) {                    /* not oversubscribed */
        left <<= 1;
        if (h->count[i] > left) return 0;
        left -= h->count[i];
    }
    offs[1] = 0;
    for (i = 1; i < 15; i++) offs[i + 1] = offs[i] + h->count[i];
    for (i = 0; i < n; i++) if (len[i]) h->sym[offs[len[i]]++] = (u16)i;
    return 1;
}

static int decode(Z *z, const Huff *h)
{
    int code = 0, first = 0, index = 0, len;
    for (len = 1; len < 16; len++) {
        int count;
        code |= (int)need(z, 1);
        if (z->bad) return -1;
        count = h->count[len];
        if (code - count < first) return h->sym[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    z->bad = 1;
    return -1;
}

/* Unpacking browzer was most of a second without a frame in the emulator:
 * the screen and the network have a turn every 4 KB made.  Not in the
 * boot's own copy, which runs before there is anything to draw. */
#ifdef BOOT_INFLATE
#define breathe(z) ((void)0)
#else
static u8 *s_breathe_at;
static int s_quiet;                      /* 1: no frames in it (load_packed's second try) */
#define breathe(z) do { if ((z)->out >= s_breathe_at) { s_breathe_at = (z)->out + 4096; if (!s_quiet) busy_breathe(); } } while (0)
#endif

static const u16 LBASE[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
static const u8  LEXTRA[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
static const u16 DBASE[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
static const u8  DEXTRA[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };

static int codes(Z *z, const Huff *lit, const Huff *dist)
{
    for (;;) {
        int s = decode(z, lit);
        breathe(z);
        if (s < 0) return 0;
        if (s < 256) {
            if (z->out >= z->out_end) return 0;
            *z->out++ = (u8)s;
        } else if (s == 256) {
            return 1;
        } else {
            u32 len, d;
            s -= 257;
            if (s >= 29) return 0;
            len = LBASE[s] + need(z, LEXTRA[s]);
            s = decode(z, dist);
            if (s < 0 || s >= 30) return 0;
            d = DBASE[s] + need(z, DEXTRA[s]);
            if (z->bad || d > (u32)(z->out - z->out_start) || len > (u32)(z->out_end - z->out)) return 0;
            {   /* The place written to is kept in hand: asked of z for every
                 * byte, it was fetched and put back each time (a byte
                 * written might have been z's own, for all the compiler
                 * knows).  The same bytes in the same order. */
                u8 *o = z->out;
                while (len--) { *o = o[-(int)d]; o++; }
                z->out = o;
            }
        }
    }
}

static int fixed(Z *z)
{
    static Huff lit, dist;
    static int made;
    if (!made) {
        u8 l[288];
        u32 i;
        for (i = 0; i < 144; i++) l[i] = 8;
        for (; i < 256; i++) l[i] = 9;
        for (; i < 280; i++) l[i] = 7;
        for (; i < 288; i++) l[i] = 8;
        build(&lit, l, 288);
        for (i = 0; i < 30; i++) l[i] = 5;
        build(&dist, l, 30);
        made = 1;
    }
    return codes(z, &lit, &dist);
}

static int dynamic(Z *z)
{
    static const u8 order[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
    static Huff lit, dist, cl;
    u8 lens[320];
    u32 nlen = need(z, 5) + 257, ndist = need(z, 5) + 1, ncode = need(z, 4) + 4, i;
    if (z->bad || nlen > 286 || ndist > 30) return 0;
    for (i = 0; i < 19; i++) lens[order[i]] = i < ncode ? (u8)need(z, 3) : 0;
    if (z->bad || !build(&cl, lens, 19)) return 0;
    for (i = 0; i < nlen + ndist; ) {
        int s = decode(z, &cl);
        u32 rep, v;
        if (s < 0) return 0;
        if (s < 16) { lens[i++] = (u8)s; continue; }
        if (s == 16) { if (!i) return 0; v = lens[i - 1]; rep = 3 + need(z, 2); }
        else if (s == 17) { v = 0; rep = 3 + need(z, 3); }
        else { v = 0; rep = 11 + need(z, 7); }
        if (z->bad || i + rep > nlen + ndist) return 0;
        while (rep--) lens[i++] = (u8)v;
    }
    if (!lens[256]) return 0;                          /* no end of block */
    if (!build(&lit, lens, nlen) || !build(&dist, lens + nlen, ndist)) return 0;
    return codes(z, &lit, &dist);
}

/* A deflate stream of n bytes into out (cap bytes); the bytes made, or -1.
 * The code tables are kept in one place, so an unpack started from a
 * frame while another one breathes would spoil the first: refused, never
 * mixed.  (None is today: frames only draw, poll the network and feed the
 * player; every unpack is started by the shell, an app or the boot.) */
static int deflated_one(const u8 *in, u32 n, u8 *out, u32 cap);
#ifndef BOOT_INFLATE
static int s_busy;
static u32 s_fail_at;                    /* how far the last one that failed got: bytes made */
#endif
static int deflated(const u8 *in, u32 n, u8 *out, u32 cap)
{
#ifdef BOOT_INFLATE
    return deflated_one(in, n, out, cap);
#else
    int r;
    if (s_busy) return -2;
    s_busy = 1;
    r = deflated_one(in, n, out, cap);
    s_busy = 0;
    return r;
#endif
}

/* An app ended from inside a frame drawn during its own unpack (owl's
 * pieces of a book) never came back out of it: then the unpacker would
 * stay "busy" and refuse every program after.  The shell calls this when
 * an app is over, when no unpack can be under way. */
#ifndef BOOT_INFLATE
void inflate_idle(void) { s_busy = 0; s_quiet = 0; }
#endif
static int blocks(Z *z)
{
    u32 last;
    do {
        u32 type;
        last = need(z, 1);
        type = need(z, 2);
        if (z->bad) return 0;
        if (type == 0) {                                /* stored */
            u32 len;
            z->bits = z->nbits = 0;                     /* to the byte */
            if (z->in_end - z->in < 4) return 0;
            len = z->in[0] | (z->in[1] << 8);
            if ((len ^ 0xFFFF) != (u32)(z->in[2] | (z->in[3] << 8))) return 0;
            z->in += 4;
            if ((u32)(z->in_end - z->in) < len || (u32)(z->out_end - z->out) < len) return 0;
            memcpy8(z->out, z->in, len);
            z->in += len; z->out += len;
        } else if (type == 1) { if (!fixed(z)) return 0; }
        else if (type == 2) { if (!dynamic(z)) return 0; }
        else return 0;
    } while (!last);
    return 1;
}

static int deflated_one(const u8 *in, u32 n, u8 *out, u32 cap)
{
    Z z;
    z.in = in; z.in_end = in + n; z.bits = z.nbits = 0; z.bad = 0;
    z.out = z.out_start = out; z.out_end = out + cap;
#ifndef BOOT_INFLATE
    s_breathe_at = out;
    if (!blocks(&z)) { s_fail_at = (u32)(z.out - out); return -1; }
#else
    if (!blocks(&z)) return -1;
#endif
    return (int)(z.out - out);
}

/* What apps unpack with (a zip's or a PDF's pieces): no wrapper, no sum. */
#ifndef BOOT_INFLATE
int inflate_raw(const u8 *in, u32 n, u8 *out, u32 cap) { int r = deflated(in, n, out, cap); return r < 0 ? -1 : r; }
#endif

/* ---- jumps turned back ----------------------------------------------------
 * A call or a far jump holds the distance to where it goes (E8, E9 and
 * 0F 80..8F, each followed by 32 bits), so fifty calls of one routine are
 * fifty different numbers.  The build (tools/build/mkimage.py, jumps_there)
 * stores the place instead, counted from the program's first byte: fifty
 * times the same four bytes, which pack smaller.  This is the way back,
 * over the n bytes at b once they are unpacked, written for FLOPOS from
 * that description.
 *
 * It reads and writes inside b[0..n) only: an instruction byte is looked
 * at where its four bytes still fit before the end.  The bytes it decides
 * by are never ones it has changed (it steps over the four it rewrites),
 * so it takes the same steps the build took.  With end the offset just
 * past the four bytes, the build turned a distance d in [-end, n) into
 *      d + end      (0 .. n-1: a place inside the program)   if d < n - end
 *      d - n        (-end .. -1: the rest, kept apart)       otherwise
 * and left every other value alone; here each goes back.  n is under 2 GB
 * (the callers' areas are megabytes), so the two ranges never meet. */
typedef u32 __attribute__((may_alias, aligned(1))) u32_any;   /* four bytes read as one number, wherever they lie */
#define FOUR(at) (*(u32_any *)(at))

/* Four bytes at once: which of them could begin a call or a jump (E8, E9,
 * 0F)?  e has a zero byte where x has E8 or E9, f where it has 0F, and
 * (v - 0x01010101) & ~v & 0x80808080 marks zero bytes: never one missed,
 * and the lowest mark always a true one.  Most words have none. */
static inline u32 marks(u32 x)
{
    u32 e = (x | 0x01010101u) ^ 0xE9E9E9E9u, f = x ^ 0x0F0F0F0Fu;
    return (((e - 0x01010101u) & ~e) | ((f - 0x01010101u) & ~f)) & 0x80808080u;
}

static __attribute__((noinline)) void jumps_back(u8 *b, u32 n)
{
    u8 *p = b, *last;
    if (n < 5 || n > 0x7FFFFFFFu) return;
    last = b + n - 4;                    /* an instruction byte before this has its four bytes inside */
    while (p < last) {
        u32 m = marks(FOUR(p)), c, end, w;                /* its four bytes are inside: p < last */
        if (!m) { p += 4; continue; }                     /* none of the four: stepped over */
        if (!(m & 0x8080u)) { p += 2; m >>= 16; }         /* to the first marked byte */
        if (!(m & 0x80u)) p++;
        if (p >= last) break;
        c = *p++;
        if (c - 0xE8u > 1u) {            /* not a call (E8) or a jump (E9) */
            if (c != 0x0F || p >= last || (*p & 0xF0) != 0x80) continue;
            p++;                         /* 0F 8x: a jump on a condition */
        }
        end = (u32)(p - b) + 4;
        w = FOUR(p);
        if (w < n) w -= end;                              /* a place: back to the distance */
        else if (0u - w <= end) w += n;                   /* -end .. -1 */
        else { p += 4; continue; }                        /* neither: as it was */
        FOUR(p) = w;
        p += 4;
    }
}

/* A zlib stream of n bytes into out (cap bytes); the bytes made, or why
 * not: Z_HEAD not zlib's wrapper, Z_BUSY another unpack under way, Z_DATA
 * the packed bytes do not unpack, Z_SUM they unpack to something else.
 * jumps: an FLZ2 program, its jumps turned back before the sum is taken
 * (the sum the build wrote is the finished program's). */
static int unzlib(const u8 *in, u32 n, u8 *out, u32 cap, int jumps)
{
    u32 a = 1, b = 0, i, sum;
    int made;
    if (n < 6 || (in[0] & 15) != 8 || ((in[0] << 8) | in[1]) % 31 || (in[1] & 32)) return Z_HEAD;
    if ((made = deflated(in + 2, n - 6, out, cap)) < 0) return made == -2 ? Z_BUSY : Z_DATA;
    if (jumps) jumps_back(out, (u32)made);
    /* Adler-32: the sums kept below 2^32 for 5552 bytes at a time (zlib's
     * own bound), and only then taken modulo, not two divisions a byte. */
    for (i = 0; i < (u32)made; ) {
        u32 end = (u32)made - i > 5552 ? i + 5552 : (u32)made;
        for (; i + 4 <= end; i += 4) {   /* four to a turn: the turning itself was a third of the work */
            a += out[i]; b += a; a += out[i + 1]; b += a; a += out[i + 2]; b += a; a += out[i + 3]; b += a;
        }
        for (; i < end; i++) { a += out[i]; b += a; }
        a %= 65521; b %= 65521;
#ifndef BOOT_INFLATE
        if (!s_quiet) busy_breathe();
#endif
    }
    sum = ((u32)in[n - 4] << 24) | ((u32)in[n - 3] << 16) | ((u32)in[n - 2] << 8) | in[n - 1];
    return sum == ((b << 16) | a) ? made : Z_SUM;
}

int inflate_zlib(const u8 *in, u32 n, u8 *out, u32 cap) { return unzlib(in, n, out, cap, 0); }
int inflate_jumps(const u8 *in, u32 n, u8 *out, u32 cap) { return unzlib(in, n, out, cap, 1); }

#ifndef BOOT_INFLATE
void *memmove(void *d, const void *s, usize n);

/* 0 a plain file; 1 packed ("FLZ1"); 2 packed, its jumps to be turned back ("FLZ2"). */
static int packed(const u8 *b, u32 n) { return n >= 8 && b[0] == 'F' && b[1] == 'L' && b[2] == 'Z' && (b[3] == '1' || b[3] == '2') ? b[3] - '0' : 0; }

/* Unpacking, timed on the wire in test builds.  quiet: no frames in it. */
static int unpack(const u8 *in, u32 n, u8 *out, u32 size, int quiet, int kind)
{
    int was = busy_share(60), r;         /* three fifths of the machine beside the frames */
#ifdef FLOPOS_TEST
    u32 t0 = ms_now();
#endif
    s_quiet = quiet;
    r = unzlib(in, n, out, size, kind == 2);
    s_quiet = 0;
#ifdef FLOPOS_TEST
    serial_printf("[disk] unpacked %u KB in %u ms\n", size >> 10, ms_now() - t0);
#endif
    busy_share(was);
    return r;
}

/* A data file (OZZY.PIX, ROOTS.DAT), packed or plain, whole into memory of
 * its own: what it holds unpacked, its size in *len, or 0.  The file is
 * read once (its first eight bytes on their own cost the floppy a turn):
 * packed, it is unpacked behind itself and moved down into its place, and
 * the rest given straight back. */
u8 *load_whole(const FsFile *f, u32 max, u32 *len)
{
    u8 *tmp, *out;
    u32 size;
    int kind;
    if (f->size < 8 || f->size > max) return 0;
    tmp = (u8 *)halloc(f->size);
    if (fs_read(f, tmp, f->size) != (int)f->size) return 0;
    if (!(kind = packed(tmp, f->size))) { *len = f->size; return tmp; }
    size = tmp[4] | ((u32)tmp[5] << 8) | ((u32)tmp[6] << 16) | ((u32)tmp[7] << 24);
    if (f->size < 14 || size > max) { hgive_back(tmp, f->size); return 0; }
    out = (u8 *)halloc(size);
    if (unpack(tmp + 8, f->size - 8, out, size, 0, kind) != (int)size) {
        hgive_back(out, size);
        hgive_back(tmp, f->size);
        return 0;
    }
    memmove(tmp, out, size);
    hgive_back(tmp + ((size + 15) & ~15u), (f->size + 15) & ~15u);
    *len = size;
    return tmp;
}

#ifdef FLOPOS_TEST
/* `unpackspoil`: the next program's first copy as read gets a byte
 * turned over in its middle, as if something had written there while it
 * unpacked: the second read and unpack must still load it. */
static int s_spoil;
void unpack_spoil(void) { s_spoil = 1; }
#endif

/* A program file into dest (room bytes there): packed or plain, read once
 * into the top.  Its size unpacked, or -1 with *why.
 *
 * "It is damaged" only when it is: an unpack that fails is never taken at
 * its word.  The file is read a second time, below the first copy, and
 * unpacked again with no frames drawn in between.  If that works, it
 * loads.  If the two reads differ, the disk is what failed, and it says
 * so.  Only the same bytes twice that do not unpack are a damaged file. */
int load_packed(const FsFile *f, u8 *dest, u32 room, const char **why)
{
    u32 size, at2;
    u8 *at;
    u32 same;
    int r, r2, kind;
    if (f->size > room) { *why = "too big"; return -1; }
    at = dest + ((room - f->size) & ~3u);              /* the top: unpacking never reaches it */
    if (fs_read(f, at, f->size) != (int)f->size) { *why = "the floppy would not give it up"; return -1; }
    if (!(kind = packed(at, f->size))) {                /* plain: down to its place */
        memmove(dest, at, f->size);
        return (int)f->size;
    }
    size = at[4] | ((u32)at[5] << 8) | ((u32)at[6] << 16) | ((u32)at[7] << 24);
    if (f->size < 14 || size + 4 > room || f->size > room - size - 4) { *why = "too big"; return -1; }
#ifdef FLOPOS_TEST
    if (s_spoil) { s_spoil = 0; at[f->size / 2] ^= 0xFF; }
#endif
    r = unpack(at + 8, f->size - 8, dest, size, 0, kind);
    if (r == (int)size) return r;
    /* The second copy goes under the first, still clear of what the
     * unpack writes: or, with no room for two, over the first. */
    at2 = (u32)(at - dest) >= size + f->size + 8 ? ((u32)(at - dest) - f->size) & ~3u : (u32)(at - dest);
    if (fs_read(f, dest + at2, f->size) != (int)f->size) { *why = "the floppy would not give it up"; return -1; }
    for (same = 0; same < f->size && (dest + at2 == at || dest[at2 + same] == at[same]); same++) { }
    r2 = unpack(dest + at2 + 8, f->size - 8, dest, size, 1, kind);
#ifdef FLOPOS_TEST
    /* why the first failed (inflate.h's Z_), at which byte made; the second
     * read's first byte unlike the first's (the size: none); the second */
    serial_printf("[disk] unpack %d at %u; reads alike to %u of %u; again %d\n", r, s_fail_at, same, f->size, r2);
#endif
    if (r2 == (int)size) return r2;
    *why = r2 == Z_BUSY ? "another was unpacking" : same < f->size ? "the disk read it differently twice" : "it is damaged";
    return -1;
}
#endif
