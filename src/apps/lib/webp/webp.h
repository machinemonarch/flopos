/* ===========================================================================
 * webp.h -- WebP pictures into rows of pixels.
 *
 * From the WebP specification (RFC 9649) and the VP8 one (RFC 6386):
 * lossy pictures (VP8), lossless ones (VP8L), and the extended file with
 * its see-through layer (ALPH, raw or packed, with its filtering) laid
 * over the paper's colour the caller names.  A moving picture shows its
 * first frame, in its place on the canvas, the rest of the canvas paper.
 * Colour profiles and notes about the picture are passed over.  Rows come
 * out one at a time through a callback, top to bottom, three bytes a
 * pixel (red, green, blue).
 *
 *   WebpInfo f;
 *   if (webp_info(data, len, &f)) {
 *       u32 need = webp_need(&f);
 *       ... find at least `need` bytes of memory ...
 *       ok = webp_decode(data, len, paper, work, room, row, ctx, 0);
 *   }
 *
 * The file must be whole in memory; nothing is read before `data` or at
 * or past `data + len`, and nothing is written but in `work`.
 * ===========================================================================
 */
#ifndef WEBP_H
#define WEBP_H
#include "app.h"

typedef struct {
    int w, h;                            /* the canvas                      */
    /* The rest is the library's: the frame, where its bytes are. */
    u32 fx, fy, fw, fh;                  /* the frame on the canvas         */
    u32 at, n;                           /* its VP8 or VP8L bytes           */
    u32 aat, an;                         /* its see-through layer's (an 0: none) */
    int lossless, packed;                /* packed: the layer is lossless-coded */
} WebpInfo;

/* A row of pixels: y counts from 0 at the top, w pixels of 3 bytes.
 * Return nonzero to stop. */
typedef int (*WebpRow)(void *ctx, int y, const u8 *px, int w);

/* 1 if this is a WebP with a picture in it this reads, and its size. */
int webp_info(const u8 *data, u32 len, WebpInfo *info);

/* The least memory webp_decode needs; 0 if it would be more than 2 GB.
 * A lossless picture's codes take what they take: more room than this
 * lets one with many of them come out. */
u32 webp_need(const WebpInfo *info);

/* Decode, calling `row` for each row in turn.  `paper` is three bytes,
 * the colour under what is see-through.  `work` is `size` bytes (at least
 * webp_need), 4-byte aligned, the library's until it returns.  `breathe`
 * (or 0) is called now and then while the pixels are unpacked: for the
 * screen and the music.  1 if the whole picture came out; 0 if it is
 * damaged; -1 if it needs more memory than `size`. */
int webp_decode(const u8 *data, u32 len, const u8 *paper, void *work, u32 size, WebpRow row, void *ctx,
                void (*breathe)(void));

#endif
