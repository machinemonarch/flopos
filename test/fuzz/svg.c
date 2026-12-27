/* svg.c -- browzer's SVG pictures (src/apps/browzer/svg.c, drawn with
 * lib/raster's filler and lines), given damaged files: paths of every
 * command, arcs, transforms, <use>, gradients, styles.  It must refuse
 * them or give every row exactly once and in order, never reading past
 * the input (copied to a buffer of its exact size) or writing past its
 * work memory (exactly what svg_need asked for), and never hang. */
#include "app.h"
#include <stdlib.h>
#include <string.h>

const char *fuzz_name = "svg";
const u32 fuzz_max = 64 * 1024;
void fuzz_fail(const char *why);
int svg_size(const u8 *d, u32 n, int *w, int *h);
u32 svg_need(int w, int h);
int svg_draw(const u8 *d, u32 n, int w, int h, u8 *work, u32 room,
             int (*row)(void *ctx, int y, const u8 *px, int w), void *ctx, void (*breathe)(void));

/* browzer's colour reader is css.c's (fuzzed with the whole app): here
 * any #rrggbb, and a name or two */
s32 css_rgb(const char *v, u32 n)
{
    u32 i, c = 0;
    if (n == 3 && !memcmp(v, "red", 3)) return 0xFF0000;
    if (n != 7 || v[0] != '#') return -1;
    for (i = 1; i < 7; i++) c = c << 4 | (u32)((v[i] | 32) % 16);
    return (s32)c;
}

static int s_next, s_w;
static u32 s_sum;

static void breathe(void) { }

static int row(void *ctx, int y, const u8 *px, int w)
{
    int i;
    (void)ctx;
    if (y != s_next++ || w != s_w) fuzz_fail("a row out of turn or of the wrong width");
    for (i = 0; i < w * 3; i += 7) s_sum += px[i];
    s_sum += px[w * 3 - 1];
    return 0;
}

void fuzz_one(const u8 *data, u32 len, u32 mode)
{
    u8 *in = malloc(len ? len : 1);
    int w, h;
    memcpy(in, data, len);
    if (svg_size(in, len, &w, &h)) {
        u32 need;
        u8 *work;
        int dw = mode & 1 ? 160 : 37, dh;    /* at the width a page gives it, as browzer draws it */
        if (w < 1 || h < 1 || w > 30000 || h > 30000) fuzz_fail("a size out of bounds");
        dh = (int)((u32)h * (u32)dw / (u32)w);
        if (dh < 1) dh = 1;
        if (dh > 200) dh = 200;
        need = svg_need(dw, dh);
        work = malloc(need);
        s_next = 0; s_w = dw;
        if (svg_draw(in, len, dw, dh, work, need, row, 0, breathe) && s_next != dh) fuzz_fail("rows missing from a picture said to be drawn");
        if (mode & 2 && svg_draw(in, len, dw, dh, work, need - 1, row, 0, 0)) fuzz_fail("drawn in less memory than it asked for");
        free(work);
    }
    free(in);
}
