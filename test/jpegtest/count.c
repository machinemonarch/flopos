/* count.c -- one JPEG decoded as an app would decode it, built as apps are
 * (32-bit, -O2, tuned for the Pentium, no C library) and run under
 * test/framecheck/steps.c, which counts every instruction by stepping
 * through them.  int3 with 1 in eax starts the count, 9 ends it.  The
 * picture is linked in (PICTURE, from ld -b binary); SCALE and MODE pick
 * the size and grey or colour.  The row callback only looks at its row. */
#include "jpeg.h"

extern const u8 _binary_picture_jpg_start[], _binary_picture_jpg_end[];

static u8 s_work[24u << 20] __attribute__((aligned(16)));
static volatile u32 s_sum;
u32 __stack_chk_guard = 0x5a5a1234;
void __stack_chk_fail(void) { for (;;) ; }
void *memset(void *d, int c, unsigned n) { u8 *p = d; while (n--) *p++ = (u8)c; return d; }
void *memcpy(void *d, const void *s, unsigned n) { u8 *p = d; const u8 *q = s; while (n--) *p++ = *q++; return d; }

#ifdef NATIVE                            /* run at full speed, to be timed */
static void mark(int id) { (void)id; }
#else
static void mark(int id) { __asm__ __volatile__("int3" : : "a"(id) : "memory"); }
#endif

static int row(void *ctx, int y, const u8 *px, int w)
{
    (void)ctx; (void)y;
    s_sum += px[0] + px[w - 1];
    return 0;
}

void _start(void)
{
    JpegInfo f;
    int r;
    mark(1);
    r = jpeg_decode(&f, _binary_picture_jpg_start, (u32)(_binary_picture_jpg_end - _binary_picture_jpg_start),
                    SCALE, MODE, s_work, sizeof s_work, row, 0);
    mark(9);
    __asm__ __volatile__("int $0x80" : : "a"(1), "b"(r < 0));
    for (;;) ;
}
