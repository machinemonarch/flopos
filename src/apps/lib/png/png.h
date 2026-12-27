/* ===========================================================================
 * png.h -- PNG pictures into rows of pixels.
 *
 * From the W3C's PNG specification: every colour type and depth (grey,
 * colour, a palette; 1 to 16 bits; with or without alpha or a see-through
 * colour), interlaced ones too.  What is see-through is laid over the
 * paper's colour the caller names.  Rows come out one at a time through
 * a callback, top to bottom.
 *
 *   PngInfo f;
 *   if (png_info(data, len, &f)) {
 *       u32 need = png_need(data, len, 3);
 *       ... find `need` bytes of memory ...
 *       ok = png_decode(data, len, 3, paper, work, need, inflate, row, ctx, 0);
 *   }
 *
 * The file must be whole in memory; nothing is read before `data` or at
 * or past `data + len`.  Deflate is the caller's (the system's own,
 * A->inflate).  Checksums are not looked at: a damaged picture is one
 * that does not unpack to its size.
 * ===========================================================================
 */
#ifndef PNG_H
#define PNG_H
#include "app.h"

typedef struct {
    int w, h;                            /* at most 30000 each              */
    int colour;                          /* 0: greys only                   */
} PngInfo;

/* A row of pixels: y counts from 0 at the top, w pixels of 1 byte (grey)
 * or 3 (red, green, blue).  Return nonzero to stop. */
typedef int (*PngRow)(void *ctx, int y, const u8 *px, int w);
/* Deflate: n bytes from in unpacked into out, at most cap; the bytes made. */
typedef int (*PngInflate)(const u8 *in, u32 n, u8 *out, u32 cap);

/* 1 if these are the first bytes (33 at least) of a PNG this reads, and
 * its size; whether it has colour is known as far as the bytes go. */
int png_info(const u8 *data, u32 len, PngInfo *info);

/* The memory png_decode needs for nc (1 or 3) bytes a pixel; 0 if it is
 * no PNG this reads, or would need more than 2 GB. */
u32 png_need(const u8 *data, u32 len, int nc);

/* Decode, calling `row` for each row in turn.  `paper` is three bytes,
 * the colour under what is see-through.  `work` is png_need bytes, the
 * library's until it returns.  `breathe` (or 0) is called now and then
 * while an interlaced picture is put together, before its first row
 * comes: for the screen and the music.  1 if the whole picture came out. */
int png_decode(const u8 *data, u32 len, int nc, const u8 *paper, void *work, u32 size,
               PngInflate inflate, PngRow row, void *ctx, void (*breathe)(void));

#endif
