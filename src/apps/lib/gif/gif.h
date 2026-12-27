/* ===========================================================================
 * gif.h -- GIF pictures into rows of pixels.
 *
 * From CompuServe's GIF89a specification: the first picture in the file
 * (a moving one shows its first frame), with the file's palette or its
 * own, interlaced or not, laid on the file's canvas.  What is see-through
 * and what the frame leaves bare is the paper's colour the caller names.
 * Rows come out one at a time through a callback, top to bottom, three
 * bytes a pixel (red, green, blue).
 *
 *   GifInfo f;
 *   if (gif_info(data, len, &f)) {
 *       u32 need = gif_need(&f);
 *       ... find `need` bytes of memory ...
 *       ok = gif_decode(data, len, paper, work, need, row, ctx, 0);
 *   }
 *
 * The file must be whole in memory; nothing is read before `data` or at
 * or past `data + len`.
 * ===========================================================================
 */
#ifndef GIF_H
#define GIF_H
#include "app.h"

typedef struct {
    int w, h;                            /* the canvas                      */
    /* The rest is the library's: the frame, its colours, its packed pixels. */
    u32 fx, fy, fw, fh, pal, ncol, at;
    int laced, clear;                    /* clear: the see-through colour, or -1 */
} GifInfo;

/* A row of pixels: y counts from 0 at the top, w pixels of 3 bytes.
 * Return nonzero to stop. */
typedef int (*GifRow)(void *ctx, int y, const u8 *px, int w);

/* 1 if this is a GIF with a picture in it, and its size. */
int gif_info(const u8 *data, u32 len, GifInfo *info);

/* The memory gif_decode needs; 0 if it would be more than 2 GB. */
u32 gif_need(const GifInfo *info);

/* Decode, calling `row` for each row in turn.  `paper` is three bytes,
 * the colour under what is see-through.  `work` is gif_need bytes,
 * 4-byte aligned, the library's until it returns.  `breathe` (or 0) is
 * called now and then while the pixels are unpacked, before the first
 * row comes: for the screen and the music.  1 if the picture came out
 * (one cut short is bare where its pixels are missing). */
int gif_decode(const u8 *data, u32 len, const u8 *paper, void *work, u32 size, GifRow row, void *ctx,
               void (*breathe)(void));

#endif
