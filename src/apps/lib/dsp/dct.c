/* ===========================================================================
 * dct.c -- the cosine transform, fast (B. G. Lee, 1984).
 *
 * A DCT-II of n numbers is two of n/2: the sums of the two halves
 * (one folded back on the other) give the even outputs, and their
 * differences, each divided by 2 cos(pi (2k + 1) / 2n), give the odd ones
 * once neighbouring results are added.  All the way down, 32 numbers take
 * 80 multiplications instead of the 1024 of doing it by its definition,
 * each size written out on its own so nothing calls itself.
 * ===========================================================================
 */
#include "dsp.h"

static double fcos(double x) { double r; __asm__("fcos" : "=t"(r) : "0"(x)); return r; }
#define PI 3.14159265358979323846

/* 1 / (2 cos(pi (2k + 1) / 2n)), k < n/2, for n = 2, 4, ... 64 one after
 * another (FAC(lg) the first of n = 2^lg's): the 16-point transform's in
 * two of the cache's lines, not four lines apart */
static float s_fac[64] __attribute__((aligned(32), used));
#define FAC(lg) (s_fac + (1 << ((lg) - 1)) - 1)
static int   s_ready;

static void setup(void)
{
    int lg, k;
    for (lg = 1; lg <= 6; lg++) {
        int n = 1 << lg;
        for (k = 0; k < n / 2; k++) FAC(lg)[k] = (float)(0.5 / fcos(PI * (2 * k + 1) / (2.0 * n)));
    }
    s_ready = 1;
}

/* One size each, so every loop has a known count and nothing recurses:
 * lee(N) halves into two lee(N/2) of the sums and the scaled differences,
 * then interleaves them.  The small ones are written into the larger. */
#define INL static inline __attribute__((always_inline))
INL void lee2(float *x)
{
    float a = x[0], b = x[1];
    x[0] = a + b;
    x[1] = (a - b) * FAC(1)[0];
}
#define LEE(Q, N, H, LG, SUB)                                              \
Q void lee##N(float *x)                                                    \
{                                                                          \
    float t[N];                                                            \
    const float *c = FAC(LG);                                              \
    int k;                                                                 \
    for (k = 0; k < H; k++) {                                              \
        float a = x[k], b = x[N - 1 - k];                                  \
        t[k] = a + b;                                                      \
        t[H + k] = (a - b) * c[k];                                         \
    }                                                                      \
    SUB(t); SUB(t + H);                                                    \
    for (k = 0; k < H - 1; k++) {                                          \
        x[2 * k] = t[k];                                                   \
        x[2 * k + 1] = t[H + k] + t[H + k + 1];                            \
    }                                                                      \
    x[N - 2] = t[H - 1];                                                   \
    x[N - 1] = t[N - 1];                                                   \
}
LEE(INL, 4, 2, 2, lee2)
LEE(INL, 8, 4, 3, lee4)
LEE(static, 16, 8, 4, lee8)
LEE(static, 32, 16, 5, lee16)
LEE(static, 64, 32, 6, lee32)

/* The 16-point transform again, written for the Pentium's FPU (x in %eax):
 * gcc's lee16 above, operation for operation, each value rounded to a float
 * where gcc's code rounds it (a store) and kept at the FPU's precision where
 * gcc's code keeps it, so the results are the same to the bit; only the order
 * is new, so each result is ready (three cycles on) when it is wanted and
 * every FXCH rides free beside the instruction before it.  About 260 cycles
 * a call on the P54C instead of about 635.  Made by
 * test/audiotest/lee16gen.py from the compiled lee16 (see there); 4k(%ecx)
 * is s_fac[k], the stack holds the values rounded on the way. */
#if !defined(__i386__)
#define lee16f lee16                     /* host builds (the fuzzers on a 64-bit PC): gcc's own */
#else
void lee16f(float *x) __attribute__((regparm(1)));
__asm__(
"   .text\n"
"   .balign 16\n"
"lee16f:\n"
"   movl $s_fac,%ecx\n"
"   subl $88,%esp\n"
"   flds 4(%eax)\n"
"   fsubs 56(%eax)\n"
"   flds 24(%eax)\n"
"   fsubs 36(%eax)\n"
"   fxch %st(1)\n"
"   fmuls 32(%ecx)\n"
"   flds 8(%eax)\n"
"   fsubs 52(%eax)\n"
"   fxch %st(2)\n"
"   fmuls 52(%ecx)\n"
"   fxch %st(1)\n"
"   fstps 0(%esp)\n"
"   flds 20(%eax)\n"
"   fsubs 40(%eax)\n"
"   fxch %st(2)\n"
"   fmuls 36(%ecx)\n"
"   fxch %st(1)\n"
"   fstps 4(%esp)\n"
"   flds 0(%eax)\n"
"   fsubs 60(%eax)\n"
"   fxch %st(2)\n"
"   fmuls 48(%ecx)\n"
"   fxch %st(1)\n"
"   fstps 8(%esp)\n"
"   flds 12(%eax)\n"
"   fsubs 48(%eax)\n"
"   fxch %st(2)\n"
"   fmuls 28(%ecx)\n"
"   fxch %st(1)\n"
"   fstps 12(%esp)\n"
"   flds 16(%eax)\n"
"   fsubs 44(%eax)\n"
"   fxch %st(2)\n"
"   fmuls 40(%ecx)\n"
"   fxch %st(1)\n"
"   fstps 16(%esp)\n"
"   flds 28(%eax)\n"
"   fsubs 32(%eax)\n"
"   fxch %st(2)\n"
"   fmuls 44(%ecx)\n"
"   fxch %st(1)\n"
"   fstps 20(%esp)\n"
"   fxch %st(1)\n"
"   fmuls 56(%ecx)\n"
"   fxch %st(1)\n"
"   fstps 24(%esp)\n"
"   flds 0(%esp)\n"
"   fsubs 4(%esp)\n"
"   fxch %st(1)\n"
"   fstps 28(%esp)\n"
"   flds 8(%esp)\n"
"   fsubs 12(%esp)\n"
"   fxch %st(1)\n"
"   fmuls 16(%ecx)\n"
"   flds 48(%eax)\n"
"   fadds 12(%eax)\n"
"   fxch %st(2)\n"
"   fmuls 20(%ecx)\n"
"   fxch %st(1)\n"
"   fstps 32(%esp)\n"
"   flds 16(%esp)\n"
"   fsubs 28(%esp)\n"
"   fxch %st(2)\n"
"   fstps 36(%esp)\n"
"   fstps 40(%esp)\n"
"   fmuls 12(%ecx)\n"
"   flds 20(%esp)\n"
"   fsubs 24(%esp)\n"
"   flds 44(%eax)\n"
"   fadds 16(%eax)\n"
"   fxch %st(1)\n"
"   fmuls 24(%ecx)\n"
"   fxch %st(2)\n"
"   fstps 44(%esp)\n"
"   flds 0(%eax)\n"
"   fadds 60(%eax)\n"
"   fxch %st(1)\n"
"   fstps 48(%esp)\n"
"   flds 28(%eax)\n"
"   fadds 32(%eax)\n"
"   fxch %st(1)\n"
"   fstps 52(%esp)\n"
"   flds 40(%eax)\n"
"   fadds 20(%eax)\n"
"   fxch %st(1)\n"
"   fstps 56(%esp)\n"
"   flds 24(%eax)\n"
"   fadds 36(%eax)\n"
"   fxch %st(1)\n"
"   fstps 60(%esp)\n"
"   flds 4(%eax)\n"
"   fadds 56(%eax)\n"
"   fxch %st(1)\n"
"   fstps 64(%esp)\n"
"   flds 52(%eax)\n"
"   fadds 8(%eax)\n"
"   fxch %st(1)\n"
"   fstps 68(%esp)\n"
"   flds 52(%esp)\n"
"   fsubs 56(%esp)\n"
"   fxch %st(1)\n"
"   fstps 72(%esp)\n"
"   flds 36(%esp)\n"
"   fsubs 48(%esp)\n"
"   fxch %st(2)\n"
"   fstps 76(%esp)\n"
"   fmuls 12(%ecx)\n"
"   fxch %st(1)\n"
"   fmuls 24(%ecx)\n"
"   flds 68(%esp)\n"
"   fsubs 64(%esp)\n"
"   fxch %st(2)\n"
"   fstps 80(%esp)\n"
"   fstps 84(%esp)\n"
"   fmuls 16(%ecx)\n"
"   flds 72(%esp)\n"
"   fsubs 60(%esp)\n"
"   flds 28(%esp)\n"
"   fadds 16(%esp)\n"
"   fxch %st(1)\n"
"   fmuls 20(%ecx)\n"
"   fxch %st(2)\n"
"   fstps 16(%esp)\n"
"   flds 20(%esp)\n"
"   fadds 24(%esp)\n"
"   fxch %st(1)\n"
"   fstps 24(%esp)\n"
"   flds 32(%esp)\n"
"   fsubs 40(%esp)\n"
"   fxch %st(1)\n"
"   fstps 20(%esp)\n"
"   flds 12(%esp)\n"
"   fadds 8(%esp)\n"
"   fxch %st(1)\n"
"   fmuls 8(%ecx)\n"
"   fxch %st(2)\n"
"   fstps 8(%esp)\n"
"   flds 4(%esp)\n"
"   fadds 0(%esp)\n"
"   fxch %st(1)\n"
"   fstps 0(%esp)\n"
"   flds 44(%esp)\n"
"   fsubs 76(%esp)\n"
"   fxch %st(1)\n"
"   fstps 4(%esp)\n"
"   fmuls 4(%ecx)\n"
"   flds 24(%esp)\n"
"   fsubs 20(%esp)\n"
"   flds 4(%esp)\n"
"   fsubs 0(%esp)\n"
"   fxch %st(1)\n"
"   fmuls 4(%ecx)\n"
"   flds 48(%esp)\n"
"   fadds 36(%esp)\n"
"   fxch %st(2)\n"
"   fmuls 8(%ecx)\n"
"   fxch %st(1)\n"
"   fsts 36(%esp)\n"
"   flds 52(%esp)\n"
"   fadds 56(%esp)\n"
"   fxch %st(3)\n"
"   fstps 56(%esp)\n"
"   fsub %st(1),%st\n"
"   fxch %st(1)\n"
"   fstps 52(%esp)\n"
"   flds 60(%esp)\n"
"   fadds 72(%esp)\n"
"   fxch %st(2)\n"
"   fstps 72(%esp)\n"
"   fmuls 0(%ecx)\n"
"   flds 68(%esp)\n"
"   fadds 64(%esp)\n"
"   fxch %st(2)\n"
"   fstps 64(%esp)\n"
"   fsts 68(%esp)\n"
"   flds 16(%esp)\n"
"   fsubs 8(%esp)\n"
"   fxch %st(2)\n"
"   fstps 60(%esp)\n"
"   flds 80(%esp)\n"
"   fsubs 84(%esp)\n"
"   fxch %st(2)\n"
"   fmuls 8(%ecx)\n"
"   fld %st(3)\n"
"   fsub %st(5),%st\n"
"   fxch %st(3)\n"
"   fmuls 4(%ecx)\n"
"   fxch %st(4)\n"
"   faddp %st,%st(5)\n"
"   fxch %st(2)\n"
"   fmuls 0(%ecx)\n"
"   flds 32(%esp)\n"
"   fadds 40(%esp)\n"
"   fxch %st(5)\n"
"   fadd %st(1),%st\n"
"   fxch %st(1)\n"
"   fsts 60(%eax)\n"
"   fxch %st(5)\n"
"   fsts 40(%esp)\n"
"   flds 44(%esp)\n"
"   fadds 76(%esp)\n"
"   fxch %st(1)\n"
"   fsubr %st(1),%st\n"
"   fxch %st(1)\n"
"   fadds 40(%esp)\n"
"   fxch %st(1)\n"
"   fmuls 0(%ecx)\n"
"   fxch %st(1)\n"
"   fadd %st(2),%st\n"
"   fxch %st(2)\n"
"   fadd %st(1),%st\n"
"   fxch %st(6)\n"
"   faddp %st,%st(1)\n"
"   fxch %st(1)\n"
"   fstps 40(%esp)\n"
"   flds 0(%esp)\n"
"   fadds 4(%esp)\n"
"   fxch %st(5)\n"
"   fstps 4(%esp)\n"
"   fstps 0(%esp)\n"
"   flds 72(%esp)\n"
"   fsubs 56(%esp)\n"
"   fxch %st(4)\n"
"   fsts 76(%esp)\n"
"   flds 60(%esp)\n"
"   fsubs 64(%esp)\n"
"   fxch %st(5)\n"
"   fmuls 4(%ecx)\n"
"   fxch %st(5)\n"
"   fmuls 8(%ecx)\n"
"   flds 20(%esp)\n"
"   fadds 24(%esp)\n"
"   fxch %st(1)\n"
"   fsts 24(%esp)\n"
"   fsubr %st(6),%st\n"
"   fxch %st(1)\n"
"   fsts 20(%esp)\n"
"   faddp %st,%st(2)\n"
"   fmuls 0(%ecx)\n"
"   fxch %st(5)\n"
"   fadds 24(%esp)\n"
"   fxch %st(1)\n"
"   fadds 40(%esp)\n"
"   fxch %st(1)\n"
"   fadd %st(5),%st\n"
"   fxch %st(5)\n"
"   fstps 48(%eax)\n"
"   fstps 4(%eax)\n"
"   fld %st(2)\n"
"   fsub %st(2),%st\n"
"   fxch %st(3)\n"
"   faddp %st,%st(2)\n"
"   fxch %st(3)\n"
"   fstps 16(%eax)\n"
"   flds 16(%esp)\n"
"   fadds 8(%esp)\n"
"   fxch %st(2)\n"
"   fmuls 0(%ecx)\n"
"   flds 80(%esp)\n"
"   fadds 84(%esp)\n"
"   fxch %st(2)\n"
"   fadd %st(1),%st\n"
"   fxch %st(1)\n"
"   fsts 56(%eax)\n"
"   flds 20(%esp)\n"
"   fsubs 76(%esp)\n"
"   fmuls 0(%ecx)\n"
"   flds 60(%esp)\n"
"   fadds 64(%esp)\n"
"   fxch %st(1)\n"
"   fstps 64(%esp)\n"
"   fstps 60(%esp)\n"
"   flds 36(%esp)\n"
"   fadds 52(%esp)\n"
"   fxch %st(5)\n"
"   faddp %st,%st(5)\n"
"   flds 72(%esp)\n"
"   fadds 56(%esp)\n"
"   fxch %st(5)\n"
"   fstps 56(%esp)\n"
"   fld %st(2)\n"
"   fsub %st(4),%st\n"
"   fxch %st(5)\n"
"   fstps 72(%esp)\n"
"   fxch %st(2)\n"
"   faddp %st,%st(3)\n"
"   fxch %st(3)\n"
"   fmuls 0(%ecx)\n"
"   flds 72(%esp)\n"
"   fsubs 60(%esp)\n"
"   fxch %st(3)\n"
"   fadd %st(4),%st\n"
"   fxch %st(2)\n"
"   fadd %st(1),%st\n"
"   fxch %st(3)\n"
"   fmuls 0(%ecx)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(4)\n"
"   fxch %st(1)\n"
"   fstps 8(%eax)\n"
"   flds 56(%esp)\n"
"   fadds 4(%esp)\n"
"   fxch %st(1)\n"
"   fstps 32(%eax)\n"
"   flds 64(%esp)\n"
"   fadds 4(%esp)\n"
"   fxch %st(1)\n"
"   fstps 20(%eax)\n"
"   flds 64(%esp)\n"
"   fadds 0(%esp)\n"
"   fxch %st(1)\n"
"   fstps 28(%eax)\n"
"   flds 56(%esp)\n"
"   fadds 40(%esp)\n"
"   fxch %st(1)\n"
"   fstps 36(%eax)\n"
"   flds 68(%esp)\n"
"   fadds 0(%esp)\n"
"   fxch %st(2)\n"
"   fstps 40(%eax)\n"
"   fstps 12(%eax)\n"
"   flds 60(%eax)\n"
"   fadds 68(%esp)\n"
"   fxch %st(2)\n"
"   fstps 24(%eax)\n"
"   fstps 44(%eax)\n"
"   flds 72(%esp)\n"
"   fadds 60(%esp)\n"
"   fxch %st(1)\n"
"   fstps 52(%eax)\n"
"   fstps 0(%eax)\n"
"   addl $88,%esp\n"
"   ret\n"
"   .size lee16f, .-lee16f\n"
);
#endif

void dsp_dct2(float *x, int n)
{
    if (!s_ready) setup();
    switch (n) {
    case 2:  lee2(x); break;
    case 4:  lee4(x); break;
    case 8:  lee8(x); break;
    case 16: lee16f(x); break;
    case 32: lee32(x); break;
    case 64: lee64(x); break;
    }
}
