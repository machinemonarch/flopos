/* rtest.c -- the raster library on this PC, one drawing at a time, for rastertest.py.
 *
 *   rtest glyph FONT GID PPEM QUARTER OUT.pgm   a glyph through the cache (by number)
 *   rtest gname FONT NAME PPEM OUT.pgm          ... by name (CFF, Type 1)
 *   rtest gcid FONT CID PPEM OUT.pgm            ... by CID (CID-keyed CFF)
 *   rtest look FONT what ARG [ARG]              prints a glyph number: name N, code C, cid C, cmap P E C, adv G
 *   rtest shape SPEC OUT.pgm                    a shape, its coverage (spec: see shape())
 *   rtest page OUT.pgm                          strokes, dashes, clips, text: a picture to look at
 *   rtest std14 FONTNAME TEXT OUT.pgm           the fallback letters, widths printed
 *
 * A PGM carries "# origin X Y": where the glyph's origin falls in it. */
#include "raster.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static u8 *slurp(const char *path, u32 *n)
{
    FILE *f = fopen(path, "rb");
    u8 *b;
    long k;
    if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END); k = ftell(f); fseek(f, 0, SEEK_SET);
    b = malloc((size_t)k + 1);
    *n = (u32)fread(b, 1, (size_t)k, f);
    fclose(f);
    return b;
}
static void pgm(const char *path, const u8 *pix, int w, int h, int ox, int oy)
{
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(2); }
    fprintf(f, "P5\n# origin %d %d\n%d %d\n255\n", ox, oy, w, h);
    fwrite(pix, 1, (size_t)w * h, f);
    fclose(f);
}

static Raster R;
static RGCache C;
static RFont F;
static u8 *s_work;

/* coverage, kept as it comes (no compositing) */
typedef struct { u8 *pix; int w; } Cov;
static void cov_span(void *ctx, int y, int x, int n, const u8 *cov, int c)
{
    Cov *k = ctx;
    int i;
    for (i = 0; i < n; i++) {
        int v = cov ? cov[i] : c, *dummy = 0;
        (void)dummy;
        k->pix[y * k->w + x + i] = (u8)v;
    }
}

static void setup(void)
{
    static u8 rmem[1 << 20], cmem[1 << 20];
    if (r_init(&R, rmem, sizeof rmem) || rg_init(&C, cmem, sizeof cmem)) { puts("FAILED init"); exit(1); }
    s_work = malloc(1 << 20);
}
static void openfont(const char *path)
{
    u32 n;
    u8 *d = slurp(path, &n);
    if (rf_open(&F, d, n, s_work, 1 << 20)) { printf("FAILED open %s\n", path); exit(1); }
}

/* A glyph at PPEM pixels to the em, its origin at (W/4 + quarter/4, H*3/4). */
static void glyph(int gid, double ppem, int quarter, const char *out)
{
    int W = (int)(ppem * 3) + 8, H = (int)(ppem * 3) + 8;
    u8 *pix = calloc((size_t)W * H, 1);
    Cov k = { pix, W };
    RMat t, m;
    t.a = (s32)(ppem * 65536); t.b = 0; t.c = 0; t.d = -(s32)(ppem * 65536);
    t.e = (W / 4) * 65536 + quarter * 16384; t.f = (H * 3 / 4) * 65536;
    rf_matrix(&F, &t, &m);
    R.clip.x0 = R.clip.y0 = 0; R.clip.x1 = W; R.clip.y1 = H; R.clip.mask = 0;
    R.span = cov_span; R.ctx = &k;
    rg_draw(&C, &R, &F, gid, &m);
    rg_draw(&C, &R, &F, gid, &m);                /* the second from the cache: must be the same */
    pgm(out, pix, W, H, W / 4, H * 3 / 4);
    printf("glyph %d hits %u misses %u\n", gid, C.hits, C.misses);
}

/* shapes in device pixels (doubles, y down), filled at 0 rule / 1 even-odd:
 *   rect X Y W H | circle CX CY R | tri X0 Y0 X1 Y1 X2 Y2 | star CX CY R (five points, crossing)
 * the image is 64x64 */
static void shape(char **a, const char *out)
{
    static s32 buf[4096];
    RPath p;
    RMat id = { 65536, 0, 0, 65536, 0, 0 };
    u8 *pix = calloc(64 * 64, 1);
    Cov k = { pix, 64 };
    int eo = 0;
#define FX(v) ((s32)((v) * 65536.0))
    rp_init(&p, buf, 4096);
    if (!strcmp(a[0], "rect")) rp_rect(&p, FX(atof(a[1])), FX(atof(a[2])), FX(atof(a[3])), FX(atof(a[4])));
    else if (!strcmp(a[0], "circle")) {
        double cx = atof(a[1]), cy = atof(a[2]), r = atof(a[3]), k4 = r * 0.5522847498;
        rp_move(&p, FX(cx + r), FX(cy));
        rp_cubic(&p, FX(cx + r), FX(cy + k4), FX(cx + k4), FX(cy + r), FX(cx), FX(cy + r));
        rp_cubic(&p, FX(cx - k4), FX(cy + r), FX(cx - r), FX(cy + k4), FX(cx - r), FX(cy));
        rp_cubic(&p, FX(cx - r), FX(cy - k4), FX(cx - k4), FX(cy - r), FX(cx), FX(cy - r));
        rp_cubic(&p, FX(cx + k4), FX(cy - r), FX(cx + r), FX(cy - k4), FX(cx + r), FX(cy));
        rp_close(&p);
    } else if (!strcmp(a[0], "tri")) {
        rp_move(&p, FX(atof(a[1])), FX(atof(a[2]))); rp_line(&p, FX(atof(a[3])), FX(atof(a[4])));
        rp_line(&p, FX(atof(a[5])), FX(atof(a[6]))); rp_close(&p);
    } else if (!strcmp(a[0], "star") || !strcmp(a[0], "staro")) {
        double cx = atof(a[1]), cy = atof(a[2]), r = atof(a[3]);
        int i;
        for (i = 0; i < 5; i++) {
            double ang = -3.14159265358979 / 2 + i * 4 * 3.14159265358979 / 5;
            double x = cx + r * __builtin_cos(ang), y = cy + r * __builtin_sin(ang);
            if (i) rp_line(&p, FX(x), FX(y)); else rp_move(&p, FX(x), FX(y));
        }
        rp_close(&p);
        eo = !strcmp(a[0], "staro");
    }
    R.clip.x0 = R.clip.y0 = 0; R.clip.x1 = 64; R.clip.y1 = 64; R.clip.mask = 0;
    R.span = cov_span; R.ctx = &k;
    r_fill(&R, &p, &id, eo);
    pgm(out, pix, 64, 64, 0, 0);
}

/* a picture of everything else, for the eye */
static void page(const char *out)
{
    static s32 buf[1 << 16];
    static u8 mask[400 * 300];
    int W = 400, H = 300, i, j;
    u8 *pix = malloc((size_t)W * H);
    RGray g = { pix, W, 0 };
    RPath p;
    RMat id = { 65536, 0, 0, 65536, 0, 0 }, sq = { 65536 * 2, 0, 0, 65536 / 2, 0, 0 };
    RStroke st = { 8 * 65536, 10 * 65536, RJ_MITER, RC_BUTT, 0, 0, 0 };
    static const s32 dash[] = { 12 * 65536, 6 * 65536, 2 * 65536, 6 * 65536 };
    memset(pix, 255, (size_t)W * H);
    R.clip.x0 = R.clip.y0 = 0; R.clip.x1 = W; R.clip.y1 = H; R.clip.mask = 0;
    R.span = r_gray; R.ctx = &g;
    /* the three joins and caps on a zigzag */
    for (i = 0; i < 3; i++) {
        rp_init(&p, buf, 1 << 16);
        rp_move(&p, FX(20 + i * 130), FX(60)); rp_line(&p, FX(50 + i * 130), FX(20)); rp_line(&p, FX(80 + i * 130), FX(60));
        rp_line(&p, FX(110 + i * 130), FX(30));
        st.join = i; st.cap = i;
        g.gray = 0;
        r_stroke(&R, &p, &id, &st);
    }
    /* a dashed curve with round caps, a thin line, a squashed pen */
    rp_init(&p, buf, 1 << 16);
    rp_move(&p, FX(20), FX(120)); rp_cubic(&p, FX(100), FX(60), FX(200), FX(180), FX(380), FX(100));
    st.width = 4 * 65536; st.cap = RC_ROUND; st.join = RJ_ROUND; st.dash = dash; st.ndash = 4; g.gray = 60;
    r_stroke(&R, &p, &id, &st);
    st.width = 0; st.ndash = 0; g.gray = 0;
    rp_init(&p, buf, 1 << 16);
    rp_move(&p, FX(20), FX(140)); rp_line(&p, FX(380), FX(150));
    r_stroke(&R, &p, &id, &st);
    rp_init(&p, buf, 1 << 16);
    rp_move(&p, FX(10), FX(330)); rp_line(&p, FX(60), FX(370)); rp_line(&p, FX(100), FX(330)); rp_close(&p);
    st.width = 6 * 65536; st.join = RJ_MITER; g.gray = 100;
    r_stroke(&R, &p, &sq, &st);
    /* a clip to a circle, an even-odd star filled through it, then a rectangle in it */
    {
        RClip save = R.clip;
        double cx = 300, cy = 230, r = 60, k4 = r * 0.5522847498;
        rp_init(&p, buf, 1 << 16);
        rp_move(&p, FX(cx + r), FX(cy));
        rp_cubic(&p, FX(cx + r), FX(cy + k4), FX(cx + k4), FX(cy + r), FX(cx), FX(cy + r));
        rp_cubic(&p, FX(cx - k4), FX(cy + r), FX(cx - r), FX(cy + k4), FX(cx - r), FX(cy));
        rp_cubic(&p, FX(cx - r), FX(cy - k4), FX(cx - k4), FX(cy - r), FX(cx), FX(cy - r));
        rp_cubic(&p, FX(cx + k4), FX(cy - r), FX(cx + r), FX(cy - k4), FX(cx + r), FX(cy));
        r_clip_path(&R, &p, &id, 0, mask, sizeof mask);
        rp_init(&p, buf, 1 << 16);
        for (i = 0; i < 5; i++) {
            double ang = -3.14159265358979 / 2 + i * 4 * 3.14159265358979 / 5;
            double x = 300 + 80 * __builtin_cos(ang), y = 230 + 80 * __builtin_sin(ang);
            if (i) rp_line(&p, FX(x), FX(y)); else rp_move(&p, FX(x), FX(y));
        }
        rp_close(&p);
        g.gray = 40;
        r_fill(&R, &p, &id, 1);
        R.clip = save;
    }
    /* text: the font's glyphs along a line, every quarter pixel */
    if (F.ok) {
        RMat t = { 18 * 65536, 0, 0, -18 * 65536, 0, 0 }, m;
        g.gray = 0;
        for (i = 0, j = 0; i < 20; i++) {
            t.e = 20 * 65536 + i * 9 * 65536 + i * 16384; t.f = 200 * 65536;
            rf_matrix(&F, &t, &m);
            rg_draw(&C, &R, &F, 1 + i % (F.nglyphs - 1), &m);
            j++;
        }
    }
    pgm(out, pix, W, H, 0, 0);
}

static int std_glyph(int ch, u8 cols[5])
{
    /* a stand-in for the system's font: a box with a bar, and a gap for space */
    int i;
    if (ch == ' ') return 0;
    for (i = 0; i < 5; i++) cols[i] = (u8)(i == 0 || i == 4 ? 0x7E : (0x42 | (ch & 1 ? 0x08 : 0x10)));
    return 1;
}

int main(int argc, char **argv)
{
    setup();
    if (argc >= 7 && !strcmp(argv[1], "glyph")) { openfont(argv[2]); glyph(atoi(argv[3]), atof(argv[4]), atoi(argv[5]), argv[6]); return 0; }
    if (argc >= 6 && !strcmp(argv[1], "gname")) { openfont(argv[2]); glyph(rf_by_name(&F, argv[3]), atof(argv[4]), 0, argv[5]); return 0; }
    if (argc >= 6 && !strcmp(argv[1], "gcid")) { openfont(argv[2]); glyph(rf_by_cid(&F, atoi(argv[3])), atof(argv[4]), 0, argv[5]); return 0; }
    if (argc >= 5 && !strcmp(argv[1], "look")) {
        openfont(argv[2]);
        if (!strcmp(argv[3], "name")) printf("%d\n", rf_by_name(&F, argv[4]));
        else if (!strcmp(argv[3], "code")) printf("%d\n", rf_by_code(&F, atoi(argv[4])));
        else if (!strcmp(argv[3], "cid")) printf("%d\n", rf_by_cid(&F, atoi(argv[4])));
        else if (!strcmp(argv[3], "cmap") && argc >= 7) printf("%d\n", rf_cmap(&F, atoi(argv[4]), atoi(argv[5]), (u32)strtoul(argv[6], 0, 0)));
        else if (!strcmp(argv[3], "adv")) {
            static s32 buf[1 << 16];
            RPath p;
            s32 adv;
            rp_init(&p, buf, 1 << 16);
            rf_outline(&F, atoi(argv[4]), &p, &adv);
            printf("%d %d\n", adv >> 16, rf_advance(&F, atoi(argv[4])));
        } else if (!strcmp(argv[3], "kind")) printf("%d %d\n", F.kind, F.nglyphs);
        return 0;
    }
    if (argc >= 4 && !strcmp(argv[1], "shape")) { shape(argv + 2, argv[argc - 1]); return 0; }
    if (argc >= 3 && !strcmp(argv[1], "page")) { if (argc >= 4) openfont(argv[3]); page(argv[2]); return 0; }
    if (argc >= 5 && !strcmp(argv[1], "std14")) {
        int w = rs14_find(argv[2]), i, x = 4 * 65536, W = 600, H = 40;
        u8 *pix = malloc((size_t)W * H);
        RGray g = { pix, W, 0 };
        RMat t = { 20 * 65536, 0, 0, -20 * 65536, 0, 30 * 65536 }, m;
        memset(pix, 255, (size_t)W * H);
        rf_std14(&F, w, std_glyph);
        R.clip.x0 = R.clip.y0 = 0; R.clip.x1 = W; R.clip.y1 = H; R.clip.mask = 0;
        R.span = r_gray; R.ctx = &g;
        printf("font %d widths", w);
        for (i = 0; argv[3][i]; i++) {
            int ch = (u8)argv[3][i], wd = rs14_width(w, (u32)ch);
            printf(" %d", wd);
            t.e = x; rf_matrix(&F, &t, &m);
            rg_draw(&C, &R, &F, ch, &m);
            x += wd * 20 * 65536 / 1000;
        }
        printf("\n");
        pgm(argv[4], pix, W, H, 0, 0);
        return 0;
    }
    fprintf(stderr, "usage: see rtest.c\n");
    return 2;
}
