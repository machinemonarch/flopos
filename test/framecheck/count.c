/* count.c -- frames at the shell, built as the kernel builds (32-bit,
 * -O2, tuned for the Pentium) and run under steps.c, which counts every
 * instruction (each turn of a rep counted) by stepping through them.  The
 * phases are marked with int3: 1 the background, 2 the letters over it,
 * 3 the way to the card, 0 not counted.  No C library: nothing here is
 * counted that the kernel would not run. */
#include "flopos.h"

#ifdef OLD
#define vga_canvas_fresh vga_canvas
#endif

void hx_setup(u8 *hi, u8 *shadow, u8 *lfb);

static u8 s_heap[4u << 20] __attribute__((aligned(16)));
static u32 s_used;
void *halloc(usize n) { void *p = s_heap + s_used; s_used += (n + 15) & ~15u; return p; }
u32 ms_now(void) { static u32 m; return m++; }
volatile u8 g_beat;
void serial_printf(const char *f, ...) { (void)f; }
void serial_print(const char *s) { (void)s; }
u32 __stack_chk_guard = 0x5a5a1234;
void __stack_chk_fail(void) { for (;;) ; }
void *memset(void *d, int c, unsigned n) { u8 *p = d; while (n--) *p++ = (u8)c; return d; }
void *memcpy(void *d, const void *s, unsigned n) { u8 *p = d; const u8 *q = s; while (n--) *p++ = *q++; return d; }

static void mark(int id) { __asm__ __volatile__("int3" : : "a"(id) : "memory"); }

static void box(u8 *c, int x0, int y0, int w, int h, u8 col)
{
    int x, y;
    for (y = y0; y < y0 + h; y++)
        for (x = x0; x < x0 + w; x++) c[y * 800 + x] = col;
}

static u8 s_hi[800 * 600 + 1024], s_sh[800 * 600 + 1024], s_lfb[800 * 600];

void _start(void)
{
    int f, r, k, place = PLACE;
    mathx_init();
    mood_init();
    hx_setup(s_hi, s_sh, s_lfb);
    mood_set(place);
    for (f = 0; f < 4 + FRAMES; f++) {
        u8 *c;
        u32 t = (u32)f * 33;
        if (place >= 5 && f == 0) {                         /* the turning places: their picture made first */
            int n;
            for (n = 0; n < 400; n++) mood_draw_big(vga_canvas_fresh(), 800, 600, t);
        }
        mark(f < 4 ? 0 : 1);
        mood_draw_big(vga_canvas_fresh(), 800, 600, t);
        vga_keep_composed();
        mark(f < 4 ? 0 : 2);
        c = vga_canvas();
        for (r = 0; r < 30; r++)                             /* a screen of letters, the caret blinking */
            for (k = 0; k < 96; k++)
                if ((r * 7 + k * 3) % 5) box(c, 8 + k * 8 + (k % 3), 16 * r + 4 + (k & 3), 3, 7, (u8)(70 + k % 40));
        if ((f / 8) & 1) box(c, 600, 500, 8, 16, 90);
        mark(f < 4 ? 0 : 3);
        vga_present();
        mark(0);
    }
    mark(9);
    __asm__ __volatile__("int $0x80" : : "a"(1), "b"(0));
    for (;;) ;
}
