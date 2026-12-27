/* ===========================================================================
 * gif.c -- GIF pictures into rows of pixels (see gif.h).
 *
 * The file is walked past its extensions (one of which may name a
 * see-through colour) to the first picture.  Its pixels are packed with
 * LZW: codes of 3 to 12 bits, each a colour or an earlier code and one
 * more colour, kept as that pair; a code is unwound backwards onto a
 * stack and its colours put where they go in the frame (an interlaced
 * one's rows in their four passes).  Then the canvas goes out a row at a
 * time, the frame in its place on it.
 *
 * Every length is the file's word and is checked against what is there:
 * the palette and each piece of packed pixels end inside the file, a
 * code is never one not yet made (so unwinding always ends, in at most
 * 4096 steps), and no more pixels are kept than the frame has.
 * ===========================================================================
 */
#include "gif.h"
#pragma GCC optimize("Os")       /* small over fast */

#define CODES 4096
#define STACK (CODES + 8)

static u32 le16(const u8 *p) { return (u32)p[0] | (u32)p[1] << 8; }

int gif_info(const u8 *d, u32 n, GifInfo *f)
{
    u32 i = 13, gpal = 0, gn = 0;
    if (n < 13 || d[0] != 'G' || d[1] != 'I' || d[2] != 'F' || d[3] != '8' || (d[4] != '7' && d[4] != '9') || d[5] != 'a') return 0;
    f->w = (int)le16(d + 6); f->h = (int)le16(d + 8);
    f->clear = -1;
    if (d[10] & 0x80) { gn = 2u << (d[10] & 7); gpal = i; i += gn * 3; }
    for (;;) {
        if (i >= n) return 0;
        if (d[i] == 0x21) {                                  /* an extension: its pieces skipped */
            if (n - i >= 8 && d[i + 1] == 0xF9 && d[i + 2] == 4) f->clear = d[i + 3] & 1 ? d[i + 6] : -1;
            for (i += 2; ; ) {
                u32 len;
                if (i >= n) return 0;
                len = d[i];
                i += 1 + len;
                if (!len) break;
            }
        } else if (d[i] == 0x2C) {                           /* the picture */
            u32 flags;
            if (n - i < 11) return 0;
            f->fx = le16(d + i + 1); f->fy = le16(d + i + 3); f->fw = le16(d + i + 5); f->fh = le16(d + i + 7);
            flags = d[i + 9];
            i += 10;
            f->pal = gpal; f->ncol = gn;
            if (flags & 0x80) { f->pal = i; f->ncol = 2u << (flags & 7); i += f->ncol * 3; }
            if (!f->ncol || i >= n || !f->fw || !f->fh) return 0;
            f->laced = (int)(flags >> 6 & 1);
            f->at = i;
            if (!f->w || !f->h) { f->w = (int)(f->fx + f->fw); f->h = (int)(f->fy + f->fh); }
            return 1;
        } else return 0;                                     /* the file's end, or no GIF */
    }
}

u32 gif_need(const GifInfo *f)
{
    unsigned long long need = (unsigned long long)f->fw * f->fh + CODES * 3 + STACK + (u32)f->w * 3 + 8;
    return need > 0x7FFFFFF0ull ? 0 : (u32)need;
}

int gif_decode(const u8 *d, u32 n, const u8 *paper, void *work, u32 size, GifRow row, void *ctx,
               void (*breathe)(void))
{
    static const u8 first[4] = { 0, 4, 2, 1 }, step[4] = { 8, 8, 4, 2 };
    GifInfo f;
    u16 *prefix = (u16 *)work;
    u8 *suffix = (u8 *)work + CODES * 2, *stack = suffix + CODES, *line = stack + STACK, *idx;
    u32 need, p, blk = 0, acc = 0, nb = 0, px = 0, py = 0, got = 0, x, y;
    u32 mcs, clear, next, bits, code, in, last = 0, sp;
    int prev = -1, pass = 0;
    if (!gif_info(d, n, &f) || !(need = gif_need(&f)) || size < need) return 0;
    idx = line + (((u32)f.w * 3 + 3) & ~3u);
    __builtin_memset(idx, f.clear >= 0 ? f.clear : f.ncol < 256 ? (int)f.ncol : 0, f.fw * f.fh);   /* bare until its pixels come */
    mcs = d[f.at];
    if (mcs < 1 || mcs > 8) return 0;
    clear = 1u << mcs; next = clear + 2; bits = mcs + 1;
    for (p = f.at + 1; py < f.fh; ) {
        while (nb < bits) {                                  /* the next code: bytes from the file's pieces, lowest bit first */
            if (!blk) {
                if (p >= n || !(blk = d[p++])) goto done;
            }
            if (p >= n) goto done;
            acc |= (u32)d[p++] << nb;
            nb += 8; blk--;
        }
        code = acc & ((1u << bits) - 1);
        acc >>= bits; nb -= bits;
        if (code == clear) { next = clear + 2; bits = mcs + 1; prev = -1; continue; }
        if (code == clear + 1) break;                        /* the end */
        in = code; sp = 0;
        if (prev < 0) { if (code > clear) break; }           /* the first after a clear: a colour */
        else if (code >= next) {                             /* the one being made now: the last, and its first colour again */
            if (code > next) break;
            stack[sp++] = (u8)last;
            code = (u32)prev;
        }
        while (code > clear) { stack[sp++] = suffix[code]; code = prefix[code]; }
        last = code;
        stack[sp++] = (u8)code;
        if (prev >= 0 && next < CODES) {
            prefix[next] = (u16)prev; suffix[next] = (u8)last;
            if (++next == 1u << bits && bits < 12) bits++;
        }
        prev = (int)in;
        while (sp && py < f.fh) {                            /* its colours, to where they go */
            idx[py * f.fw + px] = stack[--sp];
            if (!(++got & 0x3FFF) && breathe) breathe();
            if (++px < f.fw) continue;
            px = 0;
            if (!f.laced) py++;
            else for (py += step[pass]; py >= f.fh && pass < 3; ) py = first[++pass];
        }
    }
done:
    if (!got) return 0;
    for (y = 0; y < (u32)f.h; y++) {
        for (x = 0; x < (u32)f.w; x++) {
            const u8 *c = paper;
            u32 gx = x - f.fx, gy = y - f.fy;
            if (gx < f.fw && gy < f.fh) {
                u32 i = idx[gy * f.fw + gx];
                if ((int)i != f.clear && i < f.ncol) c = d + f.pal + i * 3;
            }
            line[x * 3] = c[0]; line[x * 3 + 1] = c[1]; line[x * 3 + 2] = c[2];
        }
        if (row(ctx, (int)y, line, f.w)) return 0;
    }
    return 1;
}
