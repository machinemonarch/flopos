/* dec.c -- a JPEG through FLOPOS's own decoder (src/apps/lib/jpeg), on this PC.
 *
 *     gcc -O2 -Isrc/apps/sdk -Isrc/apps/lib/jpeg test/jpegtest/dec.c \
 *         src/apps/lib/jpeg/jpeg.c -o build/jpegtest/dec
 *     build/jpegtest/dec FILE SCALE gray|rgb > OUT.pnm
 *
 * Writes the picture as PGM or PPM to standard output, and on standard
 * error the result: "ok WxH", "short WxH" or "FAILED code: why".  jpegtest.py
 * compares the pictures with a reference decoder's. */
#include "jpeg.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static u8 *s_pic;
static int s_w, s_bpp, s_rows;

static int row(void *ctx, int y, const u8 *px, int w)
{
    (void)ctx;
    if (w != s_w || y != s_rows) { fprintf(stderr, "FAILED row %d came as %d (width %d)\n", y, s_rows, w); exit(1); }
    memcpy(s_pic + (size_t)y * w * s_bpp, px, (size_t)w * s_bpp);
    s_rows++;
    return 0;
}

int main(int argc, char **argv)
{
    JpegInfo f;
    FILE *in;
    u8 *data;
    void *work;
    long n;
    int scale, mode, r, h;
    u32 need;
    if (argc < 4 || !(in = fopen(argv[1], "rb"))) { fprintf(stderr, "dec FILE SCALE gray|rgb > OUT.pnm\n"); return 2; }
    scale = atoi(argv[2]);
    mode = strcmp(argv[3], "gray") ? JPEG_RGB : JPEG_GRAY;
    fseek(in, 0, SEEK_END); n = ftell(in); fseek(in, 0, SEEK_SET);
    data = malloc(n ? (size_t)n : 1);          /* exact: a read past the end is caught */
    n = (long)fread(data, 1, (size_t)n, in);
    fclose(in);
    r = jpeg_info(data, (u32)n, &f);
    if (r < 0) { fprintf(stderr, "FAILED %d: %s\n", r, f.why); return 1; }
    need = jpeg_need(&f, scale, mode);
    work = malloc(need);
    s_w = JPEG_SCALED(f.w, scale);
    h = JPEG_SCALED(f.h, scale);
    s_bpp = mode;
    s_pic = malloc((size_t)s_w * h * s_bpp);
    r = jpeg_decode(&f, data, (u32)n, scale, mode, work, need, row, 0);
    if (r < 0) { fprintf(stderr, "FAILED %d: %s\n", r, f.why); return 1; }
    if (s_rows != h) { fprintf(stderr, "FAILED %d rows of %d\n", s_rows, h); return 1; }
    printf("P%d\n%d %d\n255\n", mode == JPEG_GRAY ? 5 : 6, s_w, h);
    fwrite(s_pic, 1, (size_t)s_w * h * s_bpp, stdout);
    fflush(stdout);
    fprintf(stderr, "%s %dx%d need %u\n", r == JPEG_SHORT ? "short" : "ok", s_w, h, need);
    free(data); free(work); free(s_pic);
    return 0;
}
