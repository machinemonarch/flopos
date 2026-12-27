/* jpeg.c -- the JPEG decoder (src/apps/lib/jpeg), given damaged pictures:
 * baseline and progressive, every sampling, restart markers, CMYK.  It
 * must refuse them or decode them at the size MODE picks, giving every
 * row exactly once and in order, never reading past the input (copied
 * to a buffer of its exact size) or writing past its work memory (exactly
 * what jpeg_need asked for). */
#include "jpeg.h"
#include <stdlib.h>
#include <string.h>

const char *fuzz_name = "jpeg";
const u32 fuzz_max = 64 * 1024;
void fuzz_fail(const char *why);

static int s_next, s_w, s_bpp;
static u32 s_sum;

static int row(void *ctx, int y, const u8 *px, int w)
{
    int i;
    (void)ctx;
    if (y != s_next++ || w != s_w) fuzz_fail("a row out of turn or of the wrong width");
    for (i = 0; i < w * s_bpp; i += 7) s_sum += px[i];       /* every row readable to its end */
    s_sum += px[w * s_bpp - 1];
    return 0;
}

void fuzz_one(const u8 *data, u32 len, u32 mode)
{
    JpegInfo f;
    u8 *in = malloc(len ? len : 1);
    int scale = (int)(mode & 3), m = mode & 4 ? JPEG_RGB : JPEG_GRAY, r;
    memcpy(in, data, len);
    /* Pictures the caller would turn down: more than 16 million pixels,
     * or 4 million at the size asked for (a 64 KB file can claim 65535 x
     * 65535, and every row of it would come out, grey). */
    if (jpeg_info(in, len, &f) >= 0 && (u64)f.w * f.h <= 16u << 20 &&
        (u64)JPEG_SCALED(f.w, scale) * JPEG_SCALED(f.h, scale) <= 4u << 20) {
        u32 need = jpeg_need(&f, scale, m);
        void *work = need ? malloc(need) : 0;
        if (need && !work) fuzz_fail("jpeg_need asked for more than there is");
        s_next = 0;
        s_w = JPEG_SCALED(f.w, scale);
        s_bpp = m;
        r = jpeg_decode(&f, in, len, scale, m, work, need, row, 0);
        if (r >= 0 && s_next != JPEG_SCALED(f.h, scale)) fuzz_fail("rows missing from a picture said to be decoded");
        if (mode & 8 && need > 16) {     /* too little memory: refused, nothing touched */
            r = jpeg_decode(&f, in, len, scale, m, work, need - 1, row, 0);
            if (r != JPEG_NOMEM) fuzz_fail("decoded in less memory than it asked for");
        }
        free(work);
    }
    free(in);
}
