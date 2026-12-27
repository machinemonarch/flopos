/* ===========================================================================
 * decode.c -- telling formats apart, WAV, and bringing samples to the
 * card's rate.
 * ===========================================================================
 */
#include "decode.h"

static int is(const u8 *p, const char *s)
{
    while (*s) if (*p++ != (u8)*s++) return 0;
    return 1;
}

static int ctype_is(const char *c, const char *s)
{
    while (*s) {
        char a = *c++, b = *s++;
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (a != b) return 0;
    }
    return 1;
}

static int detect(AudioIn *in, Decoder *d, const char *ctype);

/* Too slow or too fast a rate is not music, and would not resample sanely. */
int audio_detect(AudioIn *in, Decoder *d, const char *ctype)
{
    int r;
    d->can_stereo = d->stereo = d->align = 0;   /* each decoder says if it can */
    d->len_ms = d->gran_rate = d->gran_skip = 0;
    d->seek = 0;
    r = detect(in, d, ctype);
    if (r == 1 && (d->rate < 4000 || d->rate > 384000)) return 0;
    return r;
}

u32 audio_detect_limit(const AudioIn *in)
{
    const u8 *b = in->buf + in->pos;
    return in->len - in->pos >= 8 && is(b + 4, "ftyp") ? 0xFFFFFFFFu : 65536u;
}

static int detect(AudioIn *in, Decoder *d, const char *ctype)
{
    const u8 *b = in->buf + in->pos;
    u32 n = in->len - in->pos;

    if (n < 12 && !in->done) return AUDIO_MORE;
    if (n >= 12 && is(b, "RIFF") && is(b + 8, "WAVE")) return wav_open(in, d);
    if (n >= 4 && is(b, "OggS")) return vorbis_open(in, d);
    if (n >= 4 && is(b, "fLaC")) return flac_open(in, d);
    if (n >= 8 && is(b + 4, "ftyp")) return mp4_open(in, d);
    /* FLAC with an ID3 tag in front, which some programs put there */
    if (n >= 10 && is(b, "ID3")) {
        u32 t = 10 + ((u32)(b[6] & 127) << 21 | (u32)(b[7] & 127) << 14 | (u32)(b[8] & 127) << 7 | (b[9] & 127));
        if (t + 4 <= n && is(b + t, "fLaC")) { in->pos += t; return flac_open(in, d); }
        /* or AAC, which aac_open steps over the tag for */
        if (t + 2 <= n && b[t] == 0xFF && (b[t + 1] & 0xF6) == 0xF0) return aac_open(in, d);
    }
    /* a FLAC station, joined wherever it is (before mp3: its frames start
     * with bits an mp3 header would too) */
    if (ctype && (ctype_is(ctype, "audio/flac") || ctype_is(ctype, "audio/x-flac")))
        return flac_open(in, d);
    /* AAC in ADTS frames: a sync word like mp3's, but with "layer" 0 -- or
     * the server saying so (audio/aac, audio/aacp, audio/x-aac). */
    if ((n >= 2 && b[0] == 0xFF && (b[1] & 0xF6) == 0xF0) ||
        (ctype && (ctype_is(ctype, "audio/aac") || ctype_is(ctype, "audio/x-aac"))))
        return aac_open(in, d);
    /* mp3: an ID3 tag in front, or a frame header straight away, or the
     * server saying so (radio starts wherever it likes). */
    if ((n >= 3 && is(b, "ID3")) || (n >= 2 && b[0] == 0xFF && (b[1] & 0xE0) == 0xE0) ||
        (ctype && (ctype_is(ctype, "audio/mpeg") || ctype_is(ctype, "audio/mp3"))))
        return mp3_open(in, d);
    return 0;
}

/* ---- WAV ------------------------------------------------------------------
 * RIFF chunks: "fmt " says how the samples are laid out, "data" is them.
 * Plain PCM, 8 or 16 bits (and 24, 32), any number of channels, any rate,
 * mixed down to mono here, or two kept apart in stereo. */
static u32 le32(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static u32 le16(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8); }

static int s_wav_bytes, s_wav_frame;     /* bytes a sample, bytes a frame */
static u32 s_wav_end;                    /* where the samples stop, in the whole (in->base) */

static s32 wav_one(const u8 *p)
{
    if (s_wav_bytes == 1) return ((s32)p[0] - 128) * 256;
    return (s32)(short)le16(p + s_wav_bytes - 2);           /* the top 16 bits */
}

static int wav_decode(Decoder *d, AudioIn *in, s16 *out, int max)
{
    int n = 0, c;
    if (d->stereo) max &= ~1;            /* stereo: whole pairs */
    while (n < max) {
        s32 sum = 0;
        const u8 *p;
        if (in->base + in->pos >= s_wav_end) return n ? n : AUDIO_END;
        if (in->pos + (u32)s_wav_frame > in->len) {
            if (in->done) return n ? n : AUDIO_END;
            return n ? n : AUDIO_MORE;
        }
        p = in->buf + in->pos;
        if (d->stereo) {
            out[n++] = (s16)wav_one(p);
            out[n++] = (s16)wav_one(p + s_wav_bytes);
            in->pos += (u32)s_wav_frame;
            continue;
        }
        for (c = 0; c < d->channels; c++, p += s_wav_bytes) sum += wav_one(p);
        out[n++] = (s16)(sum / d->channels);
        in->pos += (u32)s_wav_frame;
    }
    return n;
}

int wav_open(AudioIn *in, Decoder *d)
{
    u32 at = in->pos + 12, fmt = 0;
    int bits = 0;

    for (;;) {
        u32 size;
        if (at + 8 > in->len) return in->done ? 0 : AUDIO_MORE;
        size = le32(in->buf + at + 4);
        if (is(in->buf + at, "fmt ")) {
            if (at + 8 + 16 > in->len) return in->done ? 0 : AUDIO_MORE;
            fmt = le16(in->buf + at + 8);
            d->channels = (int)le16(in->buf + at + 10);
            d->rate = (int)le32(in->buf + at + 12);
            bits = (int)le16(in->buf + at + 22);
            if (fmt == 0xFFFE && at + 8 + 26 <= in->len) fmt = le16(in->buf + at + 8 + 24);
        } else if (is(in->buf + at, "data")) {
            if (fmt != 1 || d->channels < 1 || d->channels > 8 || d->rate < 1000 ||
                (bits != 8 && bits != 16 && bits != 24 && bits != 32)) return 0;
            s_wav_bytes = bits / 8;
            s_wav_frame = s_wav_bytes * d->channels;
            in->pos = at + 8;
            s_wav_end = size >= 0xFFFFFFF0u - in->base - in->pos ? 0xFFFFFFFFu : in->base + in->pos + size;
            d->kind = "WAV";
            d->can_stereo = d->channels == 2;
            d->align = s_wav_frame;
            d->kbps = d->rate * s_wav_frame * 8 / 1000;
            d->decode = wav_decode;
            return 1;
        }
        at += 8 + size + (size & 1);
        if (at > 64 * 1024 * 1024) return 0;
    }
}

/* ---- the card's rate ---------------------------------------------------------- */
void rs_init(Resampler *r, int from, int to)
{
    int i;
    r->step = (u32)(((double)from / (double)to) * 65536.0);
    r->phase = 0;
    r->prev = 0;
    r->taps = (from + to / 2) / to;
    if (r->taps < 1) r->taps = 1;
    if (r->taps > 8) r->taps = 8;
    r->h = 0; r->sum = 0; r->err = 0;
    r->recip = 65536 / r->taps;          /* a multiply a sample, not a division */
    for (i = 0; i < 8; i++) r->hist[i] = 0;
}

/* Straight lines between the samples it has: plenty, at these rates, for
 * an 8-bit speaker.
 *
 * Down to 8 bits by noise shaping rather than by dropping the low byte:
 * each sample is rounded with the error the last one left added in, so
 * the rounding error comes out as a faint hiss up in the treble instead of
 * as grit on every quiet passage -- which is how an 8-bit card makes
 * music sound crackly. */
static int lines(Resampler *r, const s16 *in, int n, u8 *out)
{
    int k = 0;
    while (n > 0) {
        u32 i = r->phase >> 16;
        s32 a, b, v;
        if ((int)i >= n) { r->phase -= (u32)n << 16; r->prev = in[n - 1]; break; }
        a = i == 0 ? r->prev : in[i - 1];
        b = in[i];
        v = a + (((b - a) * (s32)((r->phase & 0xFFFF) >> 1)) >> 15) + r->err;   /* the fraction in 15 bits: a jump the whole range wide still fits */
        {
            s32 q = (v + 128) >> 8;
            if (q > 127) q = 127;
            if (q < -128) q = -128;
            r->err = v - (q << 8);
            if (r->err > 256) r->err = 256;          /* after clipping, let go */
            if (r->err < -256) r->err = -256;
            out[k++] = (u8)(q + 128);
        }
        r->phase += r->step;
    }
    return k;
}

/* The same, to 16 bits, for a card that takes them: nothing to round
 * away, so nothing added. */
static int lines16(Resampler *r, const s16 *in, int n, s16 *out)
{
    int k = 0;
    while (n > 0) {
        u32 i = r->phase >> 16;
        s32 a, b;
        if ((int)i >= n) { r->phase -= (u32)n << 16; r->prev = in[n - 1]; break; }
        a = i == 0 ? r->prev : in[i - 1];
        b = in[i];
        out[k++] = (s16)(a + (((b - a) * (s32)((r->phase & 0xFFFF) >> 1)) >> 15));
        r->phase += r->step;
    }
    return k;
}

static int run(Resampler *r, const s16 *in, int n, u8 *out, s16 *out16)
{
    static s16 f[1024];
    int k = 0;
    if (r->taps < 2) return out16 ? lines16(r, in, n, out16) : lines(r, in, n, out);
    while (n > 0) {                      /* the average of the last few     */
        int m = n < 1024 ? n : 1024, i;
        for (i = 0; i < m; i++) {
            r->sum += in[i] - r->hist[r->h];
            r->hist[r->h] = in[i];
            if (++r->h == r->taps) r->h = 0;
            f[i] = (s16)((r->sum * r->recip) >> 16);
        }
        k += out16 ? lines16(r, f, m, out16 + k) : lines(r, f, m, out + k);
        in += m; n -= m;
    }
    return k;
}

int rs_run(Resampler *r, const s16 *in, int n, u8 *out) { return run(r, in, n, out, 0); }
int rs_run16(Resampler *r, const s16 *in, int n, s16 *out) { return run(r, in, n, 0, out); }

/* ---- 16 bits, done properly ---------------------------------------------------
 * Straight lines between samples (lines16) mirror the treble: doubling
 * 22,050 to 44,100 that way puts a 9 kHz tone's twin at 13 kHz only 5 dB
 * down.  Here instead:
 *
 * Doubling: each new sample between two is the weighted sum of the 24 on
 * either side (a sinc shaped by a Kaiser window, the weights the same on
 * both sides, so a pair is added before it is multiplied); the old samples
 * stay as they are.  Flat to 9.9 kHz, the twins of anything under it 75 dB
 * down.  48,000 to 44,100: each sample out falls at one of 147 places
 * between two in, 16 weights each, cut at 20 kHz -- what comes in here
 * (doubled from 24,000) has nothing above 12 kHz.
 *
 * Both sides in one multiplication, as the kernel's rerate.c does: a frame
 * is one number, left times 2^34 plus right, the weights whole numbers out
 * of K, and the FPU's 64-bit sum comes apart again: the left's is the sum
 * over 2^34 rounded, the rest is the right's.  K leaves the right's sum
 * under 2^33 whatever the music.  The FPU is set to 64 bits around it. */
#define HB_M  24                         /* pairs of weights for a doubled sample */
#define HB_K  131072.0L                  /* the doubling's one: 1.3 x K x 65536 < 2^33 */
#define ST_T  16
#define ST_P  147                        /* 48,000 -> 44,100: 147 out for 160 in */
#define ST_K  65536.0L                   /* 2.1 x K x 32768 < 2^33 */
static float s_hb[HB_M];
static float s_st[ST_P / 2 + 1][ST_T];  /* places 0..73; place p past 73 is 147 - p backwards */
static float s_st8[ST_P / 2 + 1][8];    /* the same, 8 weights, for what was doubled: nothing above 12 kHz */
static int   s_r16_ready;

static double r16_sin(double x) { double r; __asm__("fsin" : "=t"(r) : "0"(x)); return r; }
static double r16_sqrt(double x) { double r; __asm__("fsqrt" : "=t"(r) : "0"(x)); return r; }
/* Without a division in the loop: the Pentium takes 39 cycles over one,
 * and the player's turn has 100 ms for its tables and its first sound. */
static double s_r16_inv[40];             /* 1 / (2k) */
static double r16_i0(double x)
{
    double s = 1.0, t = 1.0;
    int k;
    for (k = 1; k < 40; k++) { t *= x * s_r16_inv[k]; s += t * t; if (t * t < 1e-12 * s) break; }
    return s;
}
static double s_r16_i0b, s_r16_b;
static double r16_kaiser(double r, double beta)
{
    if (beta != s_r16_b) { s_r16_b = beta; s_r16_i0b = 1.0 / r16_i0(beta); }
    return r * r < 1.0 ? r16_i0(beta * r16_sqrt(1.0 - r * r)) * s_r16_i0b : 0.0;
}

/* weights as whole numbers adding up to exactly k */
static void r16_whole(const double *w, int n, double k, float *out, int pairs)
{
    double sum = 0;
    int i, all = 0, big = 0, c[ST_T > HB_M ? ST_T : HB_M];
    for (i = 0; i < n; i++) sum += w[i] * (pairs ? 2 : 1);
    sum = k / sum;
    for (i = 0; i < n; i++) {
        double x = w[i] * sum;
        c[i] = (int)(x < 0 ? x - 0.5 : x + 0.5);
        all += c[i] * (pairs ? 2 : 1);
        if (c[i] > c[big]) big = i;
    }
    c[big] += ((int)k - all) / (pairs ? 2 : 1);
    for (i = 0; i < n; i++) out[i] = (float)c[i];
}

static void r16_tables(void)
{
    const double PI = 3.14159265358979323846;
    double w[ST_T > HB_M ? ST_T : HB_M];
    int m, p, j;
    for (m = 1; m < 40; m++) s_r16_inv[m] = 1.0 / (2.0 * m);
    for (m = 0; m < HB_M; m++) {         /* (m + 1/2) samples away, either side */
        double t = m + 0.5;
        w[m] = r16_sin(PI * t) / (PI * t) * r16_kaiser(t / HB_M, 7.0);
    }
    r16_whole(w, HB_M, (double)HB_K, s_hb, 1);
    for (p = 0; p <= ST_P / 2; p++) {    /* tap j: (j - 7) past the frame reached; out p/147 past it */
        const double fc = 20000.0 / 24000.0;
        for (j = 0; j < ST_T; j++) {
            double d = (double)p / ST_P - (double)(j - ST_T / 2 + 1);
            w[j] = (d == 0 ? fc : r16_sin(PI * fc * d) / (PI * d)) * r16_kaiser(d / (ST_T / 2.0), 5.0);
        }
        r16_whole(w, ST_T, (double)ST_K, s_st[p], 0);
        for (j = 0; j < 8; j++) {        /* cut at 24 kHz: flat to 11.6, its twins 60 dB down past 36 */
            double d = (double)p / ST_P - (double)(j - 3);
            w[j] = (d == 0 ? 1.0 : r16_sin(PI * d) / (PI * d)) * r16_kaiser(d / 4.0, 5.0);
        }
        r16_whole(w, 8, (double)ST_K, s_st8[p], 0);
    }
    s_r16_ready = 1;
}

int r16_init(Rate16 *r, int from, int to, int ch)
{
    int i, j;
    r->ups = 0; r->step = 0;
    if (from * 2 == to) r->ups = 1;
    else if (from * 4 == to) r->ups = 2;
    else if (to == 44100 || to == 22050) {   /* 160 frames for 147: from 48,000 or 24,000, doubled to it first */
        int s = to / 147 * 160;
        r->step = 1;
        r->ups = from == s ? 0 : from * 2 == s ? 1 : from * 4 == s ? 2 : -1;
        if (r->ups < 0) return 0;
    } else return 0;
    if (!s_r16_ready) r16_tables();
    r->ch = ch == 2 ? 2 : 1;
    for (i = 0; i < 2; i++) for (j = 0; j < 48; j++) r->h[i][j] = 0;
    for (j = 0; j < 16; j++) r->sh[j] = 0;
    r->at = ST_T / 2 - 1; r->ph = 0;
    return 1;
}

static s32 r16_round(long double x)
{
    union { float f; s32 i; } u;
    s32 v;
    u.f = (float)(x + 12582912.0L);      /* to the nearest whole (dsp.h) */
    v = u.i - 0x4B400000;
    return v > 32767 ? 32767 : v < -32768 ? -32768 : v;
}

/* a sum of frames times whole weights, apart again: left, right */
static void r16_apart(long double s, long double per, s32 *l, s32 *rt)   /* per: 1/K, no division (39 cycles) */
{
    long double a = (s * 0x1p-34L + 0x1.8p63L) - 0x1.8p63L;
    *l = r16_round(a * per);
    *rt = r16_round((s - a * 0x1p34L) * per);
}

static double r16_one(s32 l, s32 rt) { return (double)l * 17179869184.0 + (double)rt; }

/* doubling: x holds the last 2M - 1 frames then n new; out gets 2n */
static int r16_double(double *h, const double *in, int n, double *out)
{
    static double x[2 * HB_M + 4 * R16_MAX];
    int i, m;
    for (i = 0; i < 2 * HB_M - 1; i++) x[i] = h[i];
    for (i = 0; i < n; i++) x[2 * HB_M - 1 + i] = in[i];
    for (i = 0; i < n; i++) {
        const double *c = x + i + HB_M - 1;      /* the frame this pair starts on */
        long double s = 0;
        s32 l, rt;
#pragma GCC unroll 24
        for (m = 0; m < HB_M; m++) s += (long double)s_hb[m] * ((long double)c[-m] + c[m + 1]);
        r16_apart(s, 1.0L / HB_K, &l, &rt);
        out[2 * i] = c[0];
        out[2 * i + 1] = r16_one(l, rt);
    }
    for (i = 0; i < 2 * HB_M - 1; i++) h[i] = x[n + i];
    return 2 * n;
}

int r16_run(Rate16 *r, const s16 *in, int n, s16 *out)
{
    static double a[4 * R16_MAX], b[4 * R16_MAX];
    static double x[ST_T + 4 * R16_MAX];
    unsigned short was, full = 0x037F;   /* 64 bits, to the nearest, nothing trapped */
    double *v = a;
    int i, k = 0;
    if (n > R16_MAX) n = R16_MAX;
    __asm__ volatile("fnstcw %0" : "=m"(was));
    __asm__ volatile("fldcw %0" : : "m"(full));
    for (i = 0; i < n; i++) a[i] = r->ch == 2 ? r16_one(in[2 * i], in[2 * i + 1]) : r16_one(in[i], in[i]);
    if (r->ups >= 1) { n = r16_double(r->h[0], a, n, b); v = b; }
    if (r->ups >= 2) { n = r16_double(r->h[1], b, n, a); v = a; }
    if (!r->step) {
        for (i = 0; i < n; i++) {
            s32 l, rt;
            r16_apart(v[i], 1.0L, &l, &rt);   /* whole already: times one */
            out[2 * i] = (s16)l; out[2 * i + 1] = (s16)rt;
        }
        k = n;
    } else {                             /* 48,000 -> 44,100, or 24,000 -> 22,050 */
        int have = ST_T - 1 + n, at = r->at, ph = r->ph, j;
        for (i = 0; i < ST_T - 1; i++) x[i] = r->sh[i];
        for (i = 0; i < n; i++) x[ST_T - 1 + i] = v[i];
        while (at + ST_T / 2 < have) {
            const double *f = x + at - (ST_T / 2 - 1);
            long double s = 0;
            s32 l, rt;
            if (r->ups) {                        /* doubled: 8 weights do, on the middle 8 */
                const float *c = ph <= ST_P / 2 ? s_st8[ph] : s_st8[ST_P - ph] + 7;
                const int dir = ph <= ST_P / 2 ? 1 : -1;
#pragma GCC unroll 8
                for (j = 0; j < 8; j++) s += (long double)c[j * dir] * f[4 + j];
            } else if (ph <= ST_P / 2) {
                const float *c = s_st[ph];
#pragma GCC unroll 16
                for (j = 0; j < ST_T; j++) s += (long double)c[j] * f[j];
            } else {
                const float *c = s_st[ST_P - ph] + ST_T - 1;
#pragma GCC unroll 16
                for (j = 0; j < ST_T; j++) s += (long double)c[-j] * f[j];
            }
            r16_apart(s, 1.0L / ST_K, &l, &rt);
            out[2 * k] = (s16)l; out[2 * k + 1] = (s16)rt;
            k++;
            ph += 160 - ST_P; at++;              /* 160/147 of a frame on */
            if (ph >= ST_P) { ph -= ST_P; at++; }
        }
        j = have - (ST_T - 1);                   /* keep the last 15: the first still to be reached among them */
        for (i = 0; i < ST_T - 1; i++) r->sh[i] = x[j + i];
        r->at = at - j; r->ph = ph;
    }
    __asm__ volatile("fldcw %0" : : "m"(was));
    return k;
}
