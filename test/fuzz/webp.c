/* webp.c -- the WebP reader (src/apps/lib/webp), given damaged pictures:
 * lossy ones with and without a see-through layer (raw and packed, each
 * filtering), lossless ones with every transform, a palette and pixels
 * bundled, a moving one, one cut short.  It must refuse them or give
 * every row exactly once and in order, never reading past the input
 * (copied to a buffer of its exact size) or writing past its work memory
 * (exactly what webp_need asked for, or, as browzer gives it, more). */
#include "webp.h"
#include <stdlib.h>
#include <string.h>

const char *fuzz_name = "webp";
const u32 fuzz_max = 64 * 1024;
void fuzz_fail(const char *why);

static int s_next, s_w;
static u32 s_sum;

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
    WebpInfo f;
    u8 *in = malloc(len ? len : 1);
    memcpy(in, data, len);
    /* Pictures the caller would turn down: a canvas of more than 4 million
     * pixels, or one that needs over 64 MB (a 64 KB file can claim
     * 16384 x 16384). */
    if (webp_info(in, len, &f) && (u64)f.w * f.h <= 4u << 20) {
        u32 need = webp_need(&f), size = need + (mode & 1 ? 1u << 20 : 0);
        if (need && need <= 64u << 20) {
            void *work = malloc(size);
            int r;
            s_next = 0;
            s_w = f.w;
            r = webp_decode(in, len, paper, work, size, row, 0, 0);
            if (r == 1 && s_next != f.h) fuzz_fail("rows missing from a picture said to be decoded");
            if (r < -1 || r > 1) fuzz_fail("an answer that is none of 1, 0, -1");
            if (mode & 2 && webp_decode(in, len, paper, work, need - 1, row, 0, 0))
                fuzz_fail("decoded in less memory than it asked for");
            free(work);
        }
    }
    free(in);
}
