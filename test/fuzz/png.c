/* png.c -- the PNG reader (src/apps/lib/png), given damaged pictures:
 * every colour type and depth, interlaced, see-through, the packed
 * pixels in several pieces.  It must refuse them or give every row
 * exactly once and in order, never reading past the input (copied to a
 * buffer of its exact size) or writing past its work memory (exactly
 * what png_need asked for).  Deflate is the kernel's own
 * (src/kernel/inflate.c), as A->inflate gives it to an app. */
#include "png.h"
#include <stdlib.h>
#include <string.h>

const char *fuzz_name = "png";
const u32 fuzz_max = 64 * 1024;
void fuzz_fail(const char *why);
int inflate_raw(const u8 *in, u32 n, u8 *out, u32 cap);              /* src/kernel/inflate.c */

static int s_next, s_w, s_nc;
static u32 s_sum;

static void breathe(void) { if (s_next) fuzz_fail("a breath after the first row"); }

static int row(void *ctx, int y, const u8 *px, int w)
{
    int i;
    (void)ctx;
    if (y != s_next++ || w != s_w) fuzz_fail("a row out of turn or of the wrong width");
    for (i = 0; i < w * s_nc; i += 7) s_sum += px[i];        /* every row readable to its end */
    s_sum += px[w * s_nc - 1];
    return 0;
}

void fuzz_one(const u8 *data, u32 len, u32 mode)
{
    static const u8 paper[3] = { 10, 20, 30 };
    PngInfo f;
    u8 *in = malloc(len ? len : 1);
    int nc = mode & 1 ? 3 : 1;
    memcpy(in, data, len);
    if (png_info(in, len, &f)) {
        u32 need = png_need(in, len, nc);
        if (need && need <= 64u << 20) {     /* more than a caller has: a 64 KB file can claim 30000 x 30000 */
            void *work = malloc(need);
            int r;
            s_next = 0;
            s_w = f.w;
            s_nc = nc;
            r = png_decode(in, len, nc, paper, work, need, inflate_raw, row, 0, breathe);
            if (r && s_next != f.h) fuzz_fail("rows missing from a picture said to be decoded");
            if (mode & 2 && png_decode(in, len, nc, paper, work, need - 1, inflate_raw, row, 0, 0))
                fuzz_fail("decoded in less memory than it asked for");
            free(work);
        }
    }
    free(in);
}
