/* ===========================================================================
 * rerate.c -- music at the rate it was made for, on a card that runs fast.
 *
 * The ESS 688 makes its rates by dividing a 14.31818 MHz crystal: asked
 * for 44,100 a second it plays 44,191.9, and so for 22,050 and 11,025 --
 * 481/480 of the rate, about a twentieth of a semitone sharp.  So the
 * sound driver says the rate asked for, and every 480 frames given it
 * become 481 here (481/480 is the true ratio to a millionth, far inside
 * the crystal's own tolerance).  Asked for 24,000 (music made at 48 kHz,
 * decoded at half) it plays 24,104.7: 230/229 of it, to five millionths,
 * so then every 229 frames become 230, with the same filter.
 *
 * Each frame out falls somewhere between two frames in; its place in
 * 481ths is one of 481, each with its own 16 weights, worked out once: a
 * sinc cut at 22.5 kHz (at 44.1 kHz) shaped by a Kaiser window, flat to
 * 18 kHz.  What it lets through above the original's half-rate comes back
 * a little higher, 92 Hz up: from under 17 kHz 54 dB down or more, at
 * 18 kHz 33, always right beside the sound it comes from, which hides
 * it.  Each place's weights add up to
 * exactly one, so nothing hums at the 92 Hz the places go round.  Places
 * past 240 are those before it backwards, so half the table is kept.
 *
 * Both sides in one multiplication: each frame in is kept as one number,
 * left times 2^34 plus right, the weights as whole numbers (out of K),
 * and the FPU keeps 64 bits, so the sum is the left's sum times 2^34
 * plus the right's, nearly to the last whole: the left's is the sum over
 * 2^34 rounded, and what is left over is the right's.  K is as big as
 * lets the right's sum stay inside 2^33 whatever the music, so it never
 * spills into the left's.  rerate_dot.S does the sums.
 *
 * Floating point (the Makefile builds this file for the FPU, like
 * wizsay.c): the callers are the player's box and the apps, whose
 * floating point is set aside or empty at the call, and the kernel's own
 * feeders, which the box and the FM feeder save it around.  The sums need
 * the FPU's full 64 bits, so rerate_run sets them and puts back what was.
 * ===========================================================================
 */
#include "flopos.h"

#define TAPS 16                          /* rerate_dot.S is written for 16 */
#define PH   rr_places                   /* places between two frames in: frames out per PH - 1 in */
#define HALF rr_half                     /* places kept: 0..PH/2; place p past it is PH - p backwards */
int rr_places = 481, rr_half = 481 / 2 + 1;   /* rerate_dot.S reads them: 481 or 230 */
#define K    125000                      /* a weight of one; 2.085 (the most any place's weights add to,
                                          * signs ignored) x K x 32768 stays under 2^33 */

struct rr_place { s16 w[TAPS - 2]; float mid[2]; };
struct rr_place rr_tab[481 / 2 + 1] __attribute__((aligned(32)));
                                         /* the weights (whole numbers out of K), each place kept: taps 0-6
                                          * and 9-15 in 16 bits, 7 and 8 (past 32,767) as floats; 36 bytes a
                                          * place, not 64, so half the memory reads (8.5 KB, the cache has 8,
                                          * and a read from memory is 66 cycles); rerate_dot.S reads it */
static int    s_ready;
static double s_v[TAPS + RERATE_MAX];    /* the frames in, left x 2^34 + right: the last TAPS - 1, then the new */
static int    s_have;                    /* frames in s_v                    */
static int    s_at;                      /* the frame in s_v each frame out is at or just after */
static int    s_ph;                      /* how far past it, in 481ths       */
static int    s_ch;                      /* 1 or 2                           */

/* The frames out (rerate_dot.S), stereo or mono: from the frame reached
 * until the stop; the frame and place reached left in the state.  How many. */
struct rr_state { const double *v; s32 at, ph, end; s16 *out; };
int rr_loop2(struct rr_state *st);
int rr_loop1(struct rr_state *st);

static double fsin(double x) { double r; __asm__("fsin" : "=t"(r) : "0"(x)); return r; }
static double fsqrt(double x) { double r; __asm__("fsqrt" : "=t"(r) : "0"(x)); return r; }
#define PI 3.14159265358979323846

static double s_inv[40];                /* 1 / (2k): no division in the loop, 39 cycles each on
                                          * the Pentium, and the first track's turn has 100 ms */
static double bessel_i0(double x)        /* the Kaiser window's: sum of ((x/2)^k / k!)^2 */
{
    double s = 1.0, t = 1.0;
    int k;
    for (k = 1; k < 40; k++) {
        t *= x * s_inv[k];
        s += t * t;
        if (t * t < 1e-12 * s) break;
    }
    return s;
}

static void tables(void)
{
    const double fc = 22500.0 / 44100.0 * 2.0;   /* the cut, as a share of the half rate */
    double beta = 5.0, i0b;
    int p, j;
    for (j = 1; j < 40; j++) s_inv[j] = 1.0 / (2.0 * j);
    i0b = 1.0 / bessel_i0(beta);
    for (p = 0; p < HALF; p++) {
        double sum = 0, w[TAPS];
        int c[TAPS], all = 0, big = 0;
        for (j = 0; j < TAPS; j++) {
            /* tap j is the frame (j - 15) past the one this frame out is at;
             * the frame out is p/481 past that one */
            double d = (double)p / (double)PH - (double)(j - TAPS / 2 + 1), r = d / (TAPS / 2.0), v;
            double s = d == 0 ? fc : fsin(PI * fc * d) / (PI * d);
            v = r * r < 1.0 ? bessel_i0(beta * fsqrt(1.0 - r * r)) * i0b : 0.0;
            w[j] = s * v;
            sum += w[j];
        }
        sum = K / sum;
        for (j = 0; j < TAPS; j++) {
            double x = w[j] * sum;
            c[j] = (int)(x < 0 ? x - 0.5 : x + 0.5);
            all += c[j];
            if (c[j] > c[big]) big = j;
        }
        c[big] += K - all;                       /* exactly one, after the rounding */
        for (j = 0; j < TAPS; j++)
            if (j == 7 || j == 8) rr_tab[p].mid[j - 7] = (float)c[j];
            else rr_tab[p].w[j < 7 ? j : j - 2] = (s16)c[j];   /* the most, tap 6's, under 26,000 */
    }
    s_ready = 1;
}

void rerate_start(int channels, int places)
{
    int j;
    places = places == 230 ? 230 : 481;
    if (places != rr_places) { rr_places = places; rr_half = places / 2 + 1; s_ready = 0; }
    if (!s_ready) tables();
    s_ch = channels == 2 ? 2 : 1;
    for (j = 0; j < TAPS - 1; j++) s_v[j] = 0;
    s_have = TAPS - 1;
    s_at = TAPS - 1;                     /* the first frame out sits on the first frame in */
    s_ph = 0;
}

/* n frames in (at most RERATE_MAX), 16 bits, the sides by turns; frames
 * out into out, which has room for n * 481 / 480 + 2.  How many. */
int rerate_run(const s16 *in, int n, s16 *out)
{
    int j, k, ch = s_ch;
    u32 a;
    struct rr_state st;
    unsigned short was, full = 0x037F;   /* 64 bits, to the nearest, nothing trapped */
    if (n > RERATE_MAX) n = RERATE_MAX;
    __asm__ volatile("fnstcw %0" : "=m"(was));
    __asm__ volatile("fldcw %0" : : "m"(full));
    /* s_v's lines read in first: the cache takes no line for a write that
     * misses, so each frame would go out on the bus alone, and the sums
     * read them straight after anyway */
    for (a = (u32)(s_v + s_have) & ~31u; a < (u32)(s_v + s_have + n); a += 32) (void)*(volatile u32 *)a;
    if (ch == 2) for (j = 0; j < n; j++) s_v[s_have + j] = (double)in[2 * j] * 17179869184.0 + (double)in[2 * j + 1];
    else for (j = 0; j < n; j++) s_v[s_have + j] = (double)in[j] * 17179869184.0;
    s_have += n;
    /* a frame out needs the frames up to TAPS/2 past its own; on 480/481
     * of a frame it goes to the next frame in, one place less past it, but
     * once in 481 stays, a whole frame's places less */
    st.v = s_v; st.at = s_at; st.ph = s_ph; st.end = s_have - TAPS / 2; st.out = out;
    k = ch == 2 ? rr_loop2(&st) : rr_loop1(&st);
    s_at = st.at; s_ph = st.ph;
    /* keep the frames still to be reached */
    j = s_at - (TAPS / 2 - 1);
    if (j > 0) {
        int m = s_have - j, i;
        for (i = 0; i < m; i++) s_v[i] = s_v[j + i];
        s_have = m;
        s_at -= j;
    }
    __asm__ volatile("fldcw %0" : : "m"(was));
    return k;
}
