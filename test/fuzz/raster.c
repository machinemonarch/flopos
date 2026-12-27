/* raster.c -- the raster library (src/apps/lib/raster) given garbage fonts and paths.
 *
 * Modes (by MODE's low bits):
 *   0  the input as a font file of whatever kind it says it is: every
 *      lookup, and its first glyphs drawn through the glyph cache
 *   1  the input as a bare CFF, whatever its first bytes say
 *   2  the input as a Type 1 font, whatever its first bytes say
 *   3  the input as a path, a matrix and a pen: filled, stroked (dashes
 *      too) and made a clip, then filled through the clip */
#include "raster.h"
#include "rpriv.h"
#include <stdlib.h>
#include <string.h>

const char *fuzz_name = "raster";
const u32 fuzz_max = 256 * 1024;
extern void fuzz_fail(const char *why);

static u8 s_rmem[512 * 1024], s_cmem[512 * 1024], s_work[512 * 1024 + 32768];
static u8 s_pix[256 * 256], s_mask[256 * 256];
static Raster R;
static RGCache C;

static void sink(void *ctx, int y, int x, int n, const u8 *cov, int c)
{
    int i;
    if (y < 0 || y >= 256 || x < 0 || n <= 0 || x + n > 256) fuzz_fail("a span outside the clip");
    for (i = 0; i < n; i++) s_pix[y * 256 + x + i] |= cov ? cov[i] : (u8)c;
}

static void font(const u8 *data, u32 len, int how)
{
    static s32 buf[16384];
    RFont f;
    RPath p;
    RMat t = { 30 << 16, 0, 0, -30 << 16, 40 << 16, 200 << 16 }, m;
    s32 adv;
    int g, k;
    u8 *copy = malloc(len ? len : 1);         /* exactly the input's size: a read past it is caught */
    memcpy(copy, data, len);
    memset(&f, 0, sizeof f);
    if (how == 0) { if (rf_open(&f, copy, len, s_work, sizeof s_work)) goto out; }
    else {
        f.id = 99;
        f.fm[0] = f.fm[3] = (1 << 30) / 1000;
        if ((how == 1 ? cff_open(&f, copy, len) : t1_open(&f, copy, len, s_work, sizeof s_work)) < 0) goto out;
        f.ok = 1;
    }
    for (k = 0; k < 300; k++) {
        rf_cmap(&f, k % 4, k % 11, (u32)k * 977u);
        rf_by_code(&f, k & 255);
        rf_by_cid(&f, k * 7);
        rf_advance(&f, k);
    }
    rf_by_name(&f, "A"); rf_by_name(&f, "Aacute"); rf_by_name(&f, ".notdef"); rf_by_name(&f, "square");
    rf_matrix(&f, &t, &m);
    for (g = 0; g < f.nglyphs && g < 40; g++) {
        rp_init(&p, buf, 16384);
        rf_outline(&f, g, &p, &adv);
        m.e = (40 << 16) + g * 5000;
        rg_draw(&C, &R, &f, g, &m);
    }
out:
    free(copy);
}

/* a path from bytes: each op a byte, its numbers 2 bytes each (pixels, with fractions) */
static void path(const u8 *d, u32 n)
{
    static s32 buf[8192];
    static s32 dash[8];
    RPath p;
    RMat m;
    RStroke st;
    u32 i = 0;
    int k;
    RClip save;
#define B() (i < n ? d[i++] : 0)
#define N() ((s32)(short)(B() << 8 | B()) << 12)
    m.a = N() + 65536; m.b = N() >> 4; m.c = N() >> 4; m.d = N() + 65536; m.e = N(); m.f = N();
    st.width = N() >> 2; st.miter = N(); st.join = B() % 3; st.cap = B() % 3;
    st.ndash = B() % 6; st.phase = N();
    for (k = 0; k < st.ndash; k++) dash[k] = N() >> (B() & 7);
    st.dash = dash;
    rp_init(&p, buf, 8192);
    while (i < n && i < 800) {
        int op = B() % 5;
        if (op == 0) rp_move(&p, N(), N());
        else if (op == 1) rp_line(&p, N(), N());
        else if (op == 2) rp_cubic(&p, N(), N(), N(), N(), N(), N());
        else if (op == 3) rp_quad(&p, N(), N(), N(), N());
        else rp_close(&p);
    }
    r_fill(&R, &p, &m, d[0] & 1);
    r_stroke(&R, &p, &m, &st);
    save = R.clip;
    if (!r_clip_path(&R, &p, &m, d[0] >> 1 & 1, s_mask, sizeof s_mask)) {
        r_fill(&R, &p, &m, 0);
        r_stroke(&R, &p, &m, &st);
    }
    R.clip = save;
}

void fuzz_one(const u8 *data, u32 len, u32 mode)
{
    static int ready;
    if (!ready) {
        if (r_init(&R, s_rmem, sizeof s_rmem) || rg_init(&C, s_cmem, sizeof s_cmem)) fuzz_fail("init");
        ready = 1;
    }
    R.clip.x0 = R.clip.y0 = 0; R.clip.x1 = R.clip.y1 = 256; R.clip.mask = 0;
    R.span = sink; R.ctx = 0;
    if ((mode & 3) == 3) path(data, len);
    else font(data, len, (int)(mode & 3));
}
