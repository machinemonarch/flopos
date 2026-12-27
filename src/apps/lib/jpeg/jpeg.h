/* ===========================================================================
 * jpeg.h -- JPEG pictures into rows of pixels, at the size they are shown.
 *
 * A scanned book page is 2500x3300 pixels; the screen is 800x600.  Rather
 * than decode every pixel and throw most away, the decoder works at 1/1,
 * 1/2, 1/4 or 1/8 of the size: each 8x8 block of the picture becomes 8x8,
 * 4x4, 2x2 or 1 pixel straight from its lowest frequencies, and the
 * others are never turned into pixels at all.  Rows come out one at a
 * time through a callback, so no picture-sized buffer is needed unless the
 * file is progressive (then its numbers are kept, only as many as the
 * chosen size needs, until the last pass has come in).
 *
 *   JpegInfo f;
 *   if (jpeg_info(data, len, &f) == JPEG_OK) {
 *       int scale = 0;
 *       while (scale < 3 && JPEG_SCALED(f.w, scale) > 800) scale++;
 *       u32 need = jpeg_need(&f, scale, JPEG_GRAY);
 *       ... find `need` bytes of memory (4-byte aligned) ...
 *       r = jpeg_decode(&f, data, len, scale, JPEG_GRAY, work, need, row, ctx);
 *   }
 *
 * Reads baseline, extended (8-bit) and progressive Huffman JPEGs: grey,
 * YCbCr, RGB, and Adobe's CMYK and YCCK; any sampling of 1 to 4 that
 * divides evenly (4:2:0, 4:2:2, 4:4:4, 4:1:1 ...); restart markers.
 * Arithmetic coding, 12-bit samples, lossless and hierarchical files are
 * refused with JPEG_UNSUPPORTED and a reason.  The file must be whole in
 * memory; nothing is read before `data` or at or past `data + len`.
 * ===========================================================================
 */
#ifndef JPEG_H
#define JPEG_H
#include "app.h"

/* What jpeg_info and jpeg_decode return.  JPEG_SHORT: the picture came
 * out, but its data ended early or was damaged (the rest is grey or
 * smeared).  The others below zero mean no picture; info->why says why. */
#define JPEG_OK           0
#define JPEG_SHORT        1
#define JPEG_BAD         -1              /* not a JPEG, or damaged before any picture */
#define JPEG_UNSUPPORTED -2              /* a kind of JPEG this does not read          */
#define JPEG_NOMEM       -3              /* `size` is less than jpeg_need              */
#define JPEG_STOPPED     -4              /* the row callback said stop                 */

/* What each row holds: one byte a pixel (grey; for colour pictures their
 * brightness, and from YCbCr just the Y, the fastest there is), or three
 * (red, green, blue). */
#define JPEG_GRAY 1
#define JPEG_RGB  3

/* A size at a scale (0 = 1/1, 1 = 1/2, 2 = 1/4, 3 = 1/8): rounded up. */
#define JPEG_SCALED(n, scale) (((n) + (1 << (scale)) - 1) >> (scale))

typedef struct {
    int w, h;                            /* the picture's own size          */
    int comps;                           /* 1 grey, 3 colour, 4 CMYK        */
    int progressive;                     /* comes in passes: kept whole until the last */
    const char *why;                     /* when not JPEG_OK: in plain words */
    /* The rest is the library's. */
    int buffered, adobe, transform, hmax, vmax, mcux, mcuy, nscan;
    u8 id[4], hs[4], vs[4], tq[4];
    u8 scan[64][3];                      /* a progressive file's AC passes: component, first, last */
} JpegInfo;

/* A row of pixels: y counts from 0 at the top, w pixels of 1 or 3 bytes.
 * Return nonzero to stop (jpeg_decode then returns JPEG_STOPPED). */
typedef int (*JpegRow)(void *ctx, int y, const u8 *px, int w);

/* The picture's size and kind, from its headers (a progressive file is
 * read through to see its passes). */
int jpeg_info(const u8 *data, u32 len, JpegInfo *info);

/* The memory jpeg_decode needs for this picture at this scale and mode;
 * 0 if it would be more than 2 GB. */
u32 jpeg_need(const JpegInfo *info, int scale, int mode);

/* Decode, calling `row` for each of the JPEG_SCALED(h, scale) rows in
 * turn, each JPEG_SCALED(w, scale) pixels.  `work` is jpeg_need bytes,
 * 4-byte aligned, the library's until it returns.  `info` is filled in
 * afresh from `data` (whatever it held), so it always matches. */
int jpeg_decode(JpegInfo *info, const u8 *data, u32 len, int scale, int mode,
                void *work, u32 size, JpegRow row, void *ctx);

#endif
