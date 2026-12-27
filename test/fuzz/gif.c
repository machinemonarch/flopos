/* gif.c -- the GIF reader (src/apps/lib/gif), given damaged pictures:
 * the file's palette and the picture's own, interlaced, see-through, a
 * frame smaller than its canvas, a moving one, one cut short.  It must
 * refuse them or give every row exactly once and in order, never reading
 * past the input (copied to a buffer of its exact size) or writing past
 * its work memory (exactly what gif_need asked for). */
#include "gif.h"
#include <stdlib.h>
#include <string.h>

const char *fuzz_name = "gif";
const u32 fuzz_max = 64 * 1024;
void fuzz_fail(const char *why);

static int s_next, s_w;
static u32 s_sum;

static void breathe(void) { if (s_next) fuzz_fail("a breath after the first row"); }

static int row(void *ctx, int y, const u8 *px, int w)
{
    int i;
    (void)ctx;
    if (y != s_next++ || w != s_w) fuzz_fail("a row out of turn or of the wrong width");
    for (i = 0; i < w * 3; i += 7) s_sum += px[i];           /* every row readable to its end */
    s_sum += px[w * 3 - 1];
    return 0;
}

void fuzz_one(const u8 *data, u32 len, u32 mode)
{
    static const u8 paper[3] = { 10, 20, 30 };
    GifInfo f;
    u8 *in = malloc(len ? len : 1);
    memcpy(in, data, len);
    /* Pictures the caller would turn down: a canvas of more than 4 million
     * pixels, or a frame that needs over 64 MB (a 64 KB file can claim
     * 65535 x 65535). */
    if (gif_info(in, len, &f) && (u64)f.w * f.h <= 4u << 20) {
        u32 need = gif_need(&f);
        if (need && need <= 64u << 20) {
            void *work = malloc(need);
            int r;
            s_next = 0;
            s_w = f.w;
            r = gif_decode(in, len, paper, work, need, row, 0, breathe);
            if (r && s_next != f.h) fuzz_fail("rows missing from a picture said to be decoded");
            if (mode & 1 && gif_decode(in, len, paper, work, need - 1, row, 0, 0))
                fuzz_fail("decoded in less memory than it asked for");
            free(work);
        }
    }
    free(in);
}
