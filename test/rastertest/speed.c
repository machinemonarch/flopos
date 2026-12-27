/* speed.c -- the raster library as an app builds it, run on this PC, for
 * test/rastertest/rasterspeed.py to count (test/audiotest/inscount.c).
 *
 * Built with the app's own flags (32 bits, no x87, no C library): it starts
 * itself and reads the font with Linux's system calls, so what is counted
 * is what the laptop would run.
 *
 *     speed text FONT     a page of text: 50 lines of 50 letters (2,500) of
 *                         50 glyphs, 10 pixels high (x-height), into an
 *                         800x600 gray page; the glyph cache cold
 *     speed warm FONT     the same page again, the cache full of it
 *     speed shape         a rectangle with round corners filling the page
 *     speed circle        a circle as high as the page
 * The work counted is in bench_page(); bench_prime() fills the cache first. */
#include "raster.h"

static int sys3(int n, int a, int b, int c)
{
    int r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "b"(a), "c"(b), "d"(c) : "memory");
    return r;
}
#define SYS_EXIT 1
#define SYS_READ 3
#define SYS_OPEN 5

void *memcpy(void *d, const void *s, unsigned n) { u8 *a = d; const u8 *b = s; while (n--) *a++ = *b++; return d; }
void *memset(void *d, int v, unsigned n) { u8 *a = d; while (n--) *a++ = (u8)v; return d; }
unsigned long __stack_chk_guard = 0x5a17c0deu;
void __stack_chk_fail(void) { sys3(SYS_EXIT, 3, 0, 0); for (;;) ; }

#define W 800
#define H 600
static u8 s_file[1 << 20], s_work[64 << 10], s_rmem[256 << 10], s_cmem[512 << 10], s_page[W * H];
static Raster R;
static RGCache C;
static RFont F;
static RGray G = { s_page, W, 0 };

static void text(void)
{
    RMat t = { 20 * 65536 + 32768, 0, 0, -(20 * 65536 + 32768), 0, 0 }, m;   /* 20.5 px to the em: 10 px x-height */
    int line, k;
    for (line = 0; line < 50; line++) {
        s32 x = 30 << 16;
        t.f = (30 + line * 11) << 16;
        for (k = 0; k < 50; k++) {
            int g = 1 + (line * 50 + k) * 7 % 50;
            t.e = x;
            rf_matrix(&F, &t, &m);
            rg_draw(&C, &R, &F, g, &m);
            x += (s32)((s64)rf_advance(&F, g) * t.a / 2048) + 30000;   /* and a little more: quarters of a pixel vary */
        }
    }
}

static void shape(int circle)
{
    static s32 v[256];
    RPath p;
    RMat id = { 65536, 0, 0, 65536, 0, 0 };
    rp_init(&p, v, 256);
    if (circle) {                         /* four quarter curves, kappa 0.5523 */
        s32 cx = 400 << 16, cy = 300 << 16, r = 299 << 16, k = (s32)((s64)r * 36195 >> 16);
        rp_move(&p, cx + r, cy);
        rp_cubic(&p, cx + r, cy + k, cx + k, cy + r, cx, cy + r);
        rp_cubic(&p, cx - k, cy + r, cx - r, cy + k, cx - r, cy);
        rp_cubic(&p, cx - r, cy - k, cx - k, cy - r, cx, cy - r);
        rp_cubic(&p, cx + k, cy - r, cx + r, cy - k, cx + r, cy);
        rp_close(&p);
    } else {
        s32 x0 = 1 << 16, y0 = 1 << 16, x1 = 799 << 16, y1 = 599 << 16, r = 40 << 16, k = (s32)((s64)r * 36195 >> 16);
        rp_move(&p, x0 + r, y0);
        rp_line(&p, x1 - r, y0);
        rp_cubic(&p, x1 - r + k, y0, x1, y0 + r - k, x1, y0 + r);
        rp_line(&p, x1, y1 - r);
        rp_cubic(&p, x1, y1 - r + k, x1 - r + k, y1, x1 - r, y1);
        rp_line(&p, x0 + r, y1);
        rp_cubic(&p, x0 + r - k, y1, x0, y1 - r + k, x0, y1 - r);
        rp_line(&p, x0, y0 + r);
        rp_cubic(&p, x0, y0 + r - k, x0 + r - k, y0, x0 + r, y0);
        rp_close(&p);
    }
    r_fill(&R, &p, &id, 0);
}

static int s_mode;
__attribute__((noinline)) void bench_prime(void) { text(); }
__attribute__((noinline)) void bench_page(void) { if (s_mode < 2) text(); else shape(s_mode == 3); }

static int same(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }

static int run(int argc, char **argv)
{
    int fd, n, got = 0;
    if (argc < 2) return 2;
    s_mode = same(argv[1], "text") ? 0 : same(argv[1], "warm") ? 1 : same(argv[1], "shape") ? 2 : 3;
    if (r_init(&R, s_rmem, sizeof s_rmem) || rg_init(&C, s_cmem, sizeof s_cmem)) return 4;
    R.clip.x1 = W; R.clip.y1 = H;
    R.span = r_gray; R.ctx = &G;
    memset(s_page, 255, sizeof s_page);
    if (s_mode < 2) {
        if (argc < 3 || (fd = sys3(SYS_OPEN, (int)argv[2], 0, 0)) < 0) return 2;
        while ((n = sys3(SYS_READ, fd, (int)(s_file + got), (int)sizeof s_file - got)) > 0) got += n;
        if (rf_open(&F, s_file, (u32)got, s_work, sizeof s_work)) return 5;
    }
    if (s_mode == 1) bench_prime();
    bench_page();
    return C.misses > 400 ? 6 : 0;
}

__attribute__((used)) void start(int *sp) { sys3(SYS_EXIT, run(sp[0], (char **)(sp + 1)), 0, 0); }
u8 speed_stack[65536] __attribute__((aligned(4096)));
__asm__(".globl _start\n_start:\n\tmov %esp, %eax\n\tmov $speed_stack+65536-16, %esp\n\tpush %eax\n\tcall start\n");
