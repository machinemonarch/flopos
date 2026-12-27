/* ===========================================================================
 * flac.c -- FLAC, into mono samples (the FLAC format specification).
 *
 * A FLAC file is "fLaC", some metadata blocks -- the first, STREAMINFO,
 * says the rate, channels and bits a sample; the rest (tags, pictures) are
 * passed over -- and then frames.  A frame is a header, one subframe for
 * each channel, and a checksum.  A subframe is its channel's samples
 * predicted from the ones before (by a fixed polynomial, or by a set of
 * coefficients the encoder chose), plus what the prediction got wrong,
 * Rice coded.  Stereo may come as left and side, side and right, or mid
 * and side, and is put back together first.  Nothing is lost: what comes
 * out is what went in, mixed down to mono, 16 bits.
 *
 * Frames say nothing of their length, so one is decoded from wherever the
 * bytes are, and if they run out half way it is tried again when more have
 * come.  Every frame's checksums are checked; that is also how the next
 * frame is found in a station joined part way.  Ogg FLAC (how stations
 * usually send it) is unwrapped in vorbis.c, which hands its frames here.
 * ===========================================================================
 */
#include "decode.h"

void *memcpy(void *d, const void *s, u32 n);

typedef long long s64;

#define MAXBS 16384                      /* samples a frame; the streamable
                                            subset never goes past it      */
static struct {
    int rate, ch, bps;                   /* STREAMINFO's, for frames that
                                            refer to it                    */
    int more_meta;                       /* another metadata block follows */
    u32 skip;                            /* metadata bytes still to pass   */
    s16 out[2 * MAXBS];                  /* in stereo, left and right by turns */
    int out_n, out_at;
    int two;                             /* stereo asked for               */
} F;

static s32 s_a[MAXBS], s_b[MAXBS];       /* two channels' worth            */

/* ---- checksums --------------------------------------------------------------- */
static u8  s_crc8[256];
static u16 s_crc16[256];

static u8  s_lead[256];                  /* a byte's 0 bits before its first 1 (8: none) */

static void crc_tables(void)
{
    int i, j;
    if (s_crc16[1]) return;
    for (i = 0; i < 256; i++) {
        u32 c8 = (u32)i, c16 = (u32)i << 8;
        for (j = 0; j < 8 && !(i & (0x80 >> j)); j++) { }
        s_lead[i] = (u8)j;
        for (j = 0; j < 8; j++) {
            c8 = (c8 & 0x80) ? (c8 << 1) ^ 0x07 : c8 << 1;
            c16 = (c16 & 0x8000) ? (c16 << 1) ^ 0x8005 : c16 << 1;
        }
        s_crc8[i] = (u8)c8;
        s_crc16[i] = (u16)c16;
    }
}

static u32 crc8(const u8 *p, u32 n)
{
    u32 c = 0;
    while (n--) c = s_crc8[c ^ *p++];
    return c;
}

static u32 crc16(const u8 *p, u32 n)
{
    u32 c = 0;
    while (n--) c = ((c << 8) ^ s_crc16[((c >> 8) ^ *p++) & 0xFF]) & 0xFFFF;
    return c;
}

/* ---- reading bits, most significant first -------------------------------------- */
static const u8 *s_p;
static u32 s_bit, s_end;                 /* in bits                         */
static int s_eof;                        /* ran past the bytes there are    */

static u32 gb(int n)
{
    u32 v = 0;
    if (s_bit + (u32)n > s_end) { s_eof = 1; s_bit = s_end; return 0; }
    if (n > 0 && n <= 25) {                        /* a byte at a time: at most 32 bits in hand */
        const u8 *b = s_p + (s_bit >> 3);
        int have = 8 - (int)(s_bit & 7);
        v = *b & (0xFFu >> (8 - have));
        while (have < n) { v = v << 8 | *++b; have += 8; }
        s_bit += (u32)n;
        return v >> (have - n);
    }
    while (n > 0) {
        int off = (int)(s_bit & 7), avail = 8 - off, take = n < avail ? n : avail;
        v = (v << take) | (((u32)s_p[s_bit >> 3] >> (avail - take)) & ((1u << take) - 1));
        n -= take;
        s_bit += (u32)take;
    }
    return v;
}

static s32 sgb(int n)
{
    u32 v = gb(n), top;
    if (n >= 32) return (s32)v;
    top = 1u << (n - 1);
    return (s32)(v ^ top) - (s32)top;              /* sign-extended            */
}

/* How many 0 bits before the next 1. */
static u32 unary(void)
{
    u32 q = 0;
    for (;;) {
        u32 byte;
        if (s_bit >= s_end) { s_eof = 1; return 0; }
        byte = ((u32)s_p[s_bit >> 3] << (s_bit & 7)) & 0xFF;
        if (!byte) { q += 8 - (s_bit & 7); s_bit = (s_bit | 7) + 1; continue; }
        while (!(byte & 0x80)) { byte <<= 1; q++; s_bit++; }
        s_bit++;
        return q;
    }
}

/* ---- the frame header -------------------------------------------------------------- */
typedef struct { int bs, rate, ch, assign, bps, len; } Hdr;

static const int s_rates[12] = { 0, 88200, 176400, 192000, 8000, 16000, 22050, 24000, 32000, 44100, 48000, 96000 };
static const int s_sizes[8] = { 0, 8, 12, 0, 16, 20, 24, 0 };

/* 1 and h filled in; 0 if this is not a frame header; -1 if the bytes
 * stop before the header does. */
static int header(const u8 *p, u32 len, Hdr *h)
{
    u32 x, bsc, src, chc, ssc;
    int extra = 0;
    s_p = p; s_bit = 0; s_end = len * 8; s_eof = 0;
    if (gb(15) != 0x7FFC) return s_eof ? -1 : 0;
    gb(1);                                         /* fixed or variable sizes */
    bsc = gb(4); src = gb(4); chc = gb(4); ssc = gb(3);
    if (gb(1) || !bsc || src == 15 || chc > 10 || ssc == 3 || ssc == 7) return s_eof ? -1 : 0;
    x = gb(8);                                     /* the frame's number, UTF-8 style */
    if (x & 0x80) {
        if      ((x & 0xE0) == 0xC0) extra = 1;
        else if ((x & 0xF0) == 0xE0) extra = 2;
        else if ((x & 0xF8) == 0xF0) extra = 3;
        else if ((x & 0xFC) == 0xF8) extra = 4;
        else if ((x & 0xFE) == 0xFC) extra = 5;
        else if (x == 0xFE)          extra = 6;
        else return 0;
    }
    while (extra--) if ((gb(8) & 0xC0) != 0x80) return s_eof ? -1 : 0;
    h->bs = bsc == 1 ? 192 : bsc <= 5 ? 576 << (bsc - 2) : bsc == 6 ? (int)gb(8) + 1 :
            bsc == 7 ? (int)gb(16) + 1 : 256 << (bsc - 8);
    h->rate = src < 12 ? s_rates[src] : src == 12 ? (int)gb(8) * 1000 : src == 13 ? (int)gb(16) : (int)gb(16) * 10;
    if (!src) h->rate = F.rate;
    h->assign = (int)chc;
    h->ch = chc < 8 ? (int)chc + 1 : 2;
    h->bps = ssc ? s_sizes[ssc] : F.bps;
    if (s_eof) return -1;
    h->len = (int)(s_bit >> 3);
    if ((u32)h->len >= len) return -1;
    if (crc8(p, (u32)h->len) != p[h->len]) return 0;
    h->len++;
    if (h->bs > MAXBS || h->bps < 4 || h->bps > 24 || h->rate <= 0) return 0;
    return 1;
}

/* ---- subframes ------------------------------------------------------------------- */
/* Four bytes, the first the highest: one read and bswap (a 486's and the
 * Pentium's, though the build names the 386). */
typedef u32 __attribute__((may_alias, aligned(1))) u32u;
static inline u32 be32(const u8 *b)
{
    u32 v = *(const u32u *)b;
    __asm__("bswap %0" : "+r"(v));
    return v;
}

/* n Rice-coded values into s: each a count of 0 bits ended by a 1, then k
 * bits more.  Most of a FLAC file is these.  Each is read from the four
 * bytes it starts in, its 0 bits counted a byte at a time from a table;
 * read bit by bit, they were over half of all FLAC's work.
 * Near the end of the bytes, and for the rare long one, bit by bit as
 * before.  0 if the bytes ran out (s_eof). */
static int rice(s32 *s, int n, int k)
{
    const u8 *p = s_p;
    u32 pos = s_bit, safe = s_end > 24 ? s_end - 24 : 0;   /* below safe: four bytes there to read */
    s32 *e = s + n;
    while (s < e) {
        u32 w, v, z;
        if (pos < safe && k <= 17 && ((w = be32(p + (pos >> 3)) << (pos & 7)) >> 24)) {
            z = s_lead[w >> 24];                   /* 25 bits in hand: the 1, and k more */
            v = k ? z << k | (w << (z + 1)) >> (32 - k) : z;
            pos += z + 1 + (u32)k;
        } else {
            s_bit = pos;
            v = unary() << k | gb(k);
            if (s_eof) return 0;
            pos = s_bit;
        }
        *s++ = (s32)(v >> 1) ^ -(s32)(v & 1);
    }
    s_bit = pos;
    return 1;
}

static int residual(s32 *s, int bs, int order)
{
    int method = (int)gb(2), pbits = method == 0 ? 4 : method == 1 ? 5 : 0, porder, parts, p, i = order;
    if (!pbits) return 0;
    porder = (int)gb(4);
    parts = 1 << porder;
    if ((bs >> porder) < order || (bs & (parts - 1))) return 0;
    for (p = 0; p < parts; p++) {
        int n = (bs >> porder) - (p ? 0 : order), k = (int)gb(pbits), j;
        if (k == (1 << pbits) - 1) {               /* this part is sent plain */
            int raw = (int)gb(5);
            for (j = 0; j < n; j++) s[i++] = raw ? sgb(raw) : 0;
        } else {
            if (!rice(s + i, n, k)) return 0;
            i += n;
        }
        if (s_eof) return 0;
    }
    return 1;
}

/* The encoder's prediction: each sample on from order is put right by
 * the sum of c[j] times the sample j + 1 before it, shifted down.  The
 * sums are made in the FPU: the Pentium's integer multiply takes 10 cycles
 * and nothing else goes on meanwhile, the FPU starts one a cycle.  Every
 * product and sum is a whole number of at most 2^51 (32 coefficients of 16 bits
 * times samples of 32), which the FPU holds exactly, so the result is the
 * same to the bit: its low 32 bits, where the sum was made in 32 bits
 * (wide 0: the encoder's sums fit them), else all of it. */
static void lpc(s32 *s, int bs, int order, const s32 *c, int shift, int wide)
{
    double k[32];
    unsigned short was, full = 0x037F;   /* 64 bits, to the nearest */
    int i;
    for (i = 0; i < order; i++) k[i] = c[i];
    __asm__ volatile("fnstcw %0" : "=m"(was));
    __asm__ volatile("fldcw %0" : : "m"(full));
    for (i = order; i < bs; i++) {
        const s32 *h = s + i - 1;
        long double acc = 0;
        s64 r;
#define T(n) case n + 1: acc += k[n] * h[-n]; __attribute__((fallthrough));
        switch (order) {
        T(31) T(30) T(29) T(28) T(27) T(26) T(25) T(24) T(23) T(22) T(21) T(20) T(19) T(18) T(17) T(16)
        T(15) T(14) T(13) T(12) T(11) T(10) T(9) T(8) T(7) T(6) T(5) T(4) T(3) T(2) T(1)
        default: acc += k[0] * h[0];
        }
#undef T
        __asm__("fistpll %0" : "=m"(r) : "t"(acc) : "st");
        s[i] += wide ? (s32)(r >> shift) : (s32)(u32)r >> shift;
    }
    __asm__ volatile("fldcw %0" : : "m"(was));
}

static int subframe(s32 *s, int bs, int bps)
{
    u32 type;
    int wasted = 0, order, i;
    if (gb(1)) return 0;
    type = gb(6);
    if (gb(1)) { wasted = 1; while (!gb(1)) { if (s_eof) return 0; wasted++; } }
    bps -= wasted;
    if (bps < 1) return 0;

    if (type == 0) {                               /* one value throughout    */
        s32 v = sgb(bps);
        for (i = 0; i < bs; i++) s[i] = v;
    } else if (type == 1) {                        /* the samples as they are */
        for (i = 0; i < bs; i++) s[i] = sgb(bps);
    } else if (type >= 8 && type <= 12) {          /* a fixed polynomial      */
        order = (int)type - 8;
        if (order > bs) return 0;
        for (i = 0; i < order; i++) s[i] = sgb(bps);
        if (!residual(s, bs, order)) return 0;
        switch (order) {
        case 1: for (i = 1; i < bs; i++) s[i] += s[i - 1]; break;
        case 2: for (i = 2; i < bs; i++) s[i] += 2 * s[i - 1] - s[i - 2]; break;
        case 3: for (i = 3; i < bs; i++) s[i] += 3 * (s[i - 1] - s[i - 2]) + s[i - 3]; break;
        case 4: for (i = 4; i < bs; i++) s[i] += 4 * (s[i - 1] + s[i - 3]) - 6 * s[i - 2] - s[i - 4]; break;
        }
    } else if (type >= 32) {                       /* the encoder's coefficients */
        s32 c[32];
        int prec, shift;
        order = (int)type - 31;
        if (order > bs) return 0;
        for (i = 0; i < order; i++) s[i] = sgb(bps);
        prec = (int)gb(4) + 1;
        shift = sgb(5);
        if (prec == 16 || shift < 0) return 0;
        for (i = 0; i < order; i++) c[i] = sgb(prec);
        if (!residual(s, bs, order)) return 0;
        lpc(s, bs, order, c, shift, bps + prec + 5 > 32);
    } else return 0;

    if (wasted) for (i = 0; i < bs; i++) s[i] = (s32)((u32)s[i] << wasted);
    return !s_eof;
}

/* ---- a frame -------------------------------------------------------------------------
 * Its samples (16 bits) into out: mono, or with F.two left and right by
 * turns (a frame of one channel on both sides, of more than two mixed);
 * how many; 0 if it is not a good frame; -1 if the bytes stop part way.
 * *used: its length. */
static s16 to16(s32 v, int bps) { return (s16)(bps > 16 ? v >> (bps - 16) : v * (1 << (16 - bps))); }

static int frame(const u8 *p, u32 len, s16 *out, u32 *used)
{
    Hdr h;
    int r = header(p, len, &h), c, i, side, two;
    if (r != 1) return r;
    two = F.two && h.ch == 2;            /* the sides kept apart */
    s_bit = (u32)h.len * 8;
    for (c = 0; c < h.ch; c++) {
        side = (h.assign == 8 && c == 1) || (h.assign == 9 && c == 0) || (h.assign == 10 && c == 1);
        if (!subframe(c ? s_b : s_a, h.bs, h.bps + side)) return s_eof ? -1 : 0;
        if (c && h.assign < 8 && !two) for (i = 0; i < h.bs; i++) s_a[i] += s_b[i];
    }
    s_bit = (s_bit + 7) & ~7u;
    if ((s_bit >> 3) + 2 > len) return -1;
    i = (int)(s_bit >> 3);
    if (crc16(p, (u32)i) != ((u32)p[i] << 8 | p[i + 1])) return 0;
    *used = (u32)i + 2;

    if (two && h.bps >= 16) {            /* as most come: a loop for each way of keeping the sides */
        const s32 *a = s_a, *b = s_b;
        s16 *o = out;
        int sh = h.bps - 16;             /* 24 bits: the top 16 */
#define SIDES(PRE, L, R) \
        if (sh) for (i = h.bs; i > 0; i--, a++, b++, o += 2) { PRE; o[0] = (s16)((L) >> sh); o[1] = (s16)((R) >> sh); } \
        else    for (i = h.bs; i > 0; i--, a++, b++, o += 2) { PRE; o[0] = (s16)(L); o[1] = (s16)(R); }
        if (h.assign == 8)       { SIDES((void)0, *a, *a - *b) }                  /* left, side */
        else if (h.assign == 9)  { SIDES((void)0, *a + *b, *b) }                  /* side, right */
        else if (h.assign == 10) { SIDES(s32 m = (s32)((u32)*a << 1) | (*b & 1),  /* mid, side */
                                         (m + *b) >> 1, (m - *b) >> 1) }
        else                     { SIDES((void)0, *a, *b) }
#undef SIDES
        return 2 * h.bs;
    }
    if (two) {                           /* left and right, each its own */
        for (i = 0; i < h.bs; i++) {
            s32 l = s_a[i], rr = s_b[i];
            if (h.assign == 8) rr = l - rr;                    /* left, side */
            else if (h.assign == 9) l = l + rr;                /* side, right */
            else if (h.assign == 10) {                         /* mid, side */
                s32 m = (s32)((u32)s_a[i] << 1) | (s_b[i] & 1);
                l = (m + s_b[i]) >> 1; rr = (m - s_b[i]) >> 1;
            }
            out[2 * i] = to16(l, h.bps);
            out[2 * i + 1] = to16(rr, h.bps);
        }
        return 2 * h.bs;
    }
    /* left and right, added */
    if (h.assign == 8)      for (i = 0; i < h.bs; i++) s_a[i] = 2 * s_a[i] - s_b[i];
    else if (h.assign == 9) for (i = 0; i < h.bs; i++) s_a[i] = s_a[i] + 2 * s_b[i];
    else if (h.assign == 10)
        for (i = 0; i < h.bs; i++) {
            s32 m = (s32)((u32)s_a[i] << 1) | (s_b[i] & 1);
            s_a[i] = ((m + s_b[i]) >> 1) + ((m - s_b[i]) >> 1);
        }
    if (F.two) {                         /* one channel (or many), on both sides */
        for (i = h.bs - 1; i >= 0; i--) out[2 * i] = out[2 * i + 1] = to16(s_a[i] / h.ch, h.bps);
        return 2 * h.bs;
    }
    for (i = 0; i < h.bs; i++) out[i] = to16(s_a[i] / h.ch, h.bps);
    return h.bs;
}

/* ---- the file, or a station --------------------------------------------------------- */
static u32 s_cut_at = ~0u, s_cut_a;     /* where a frame was cut off (in the whole); the bytes to wait for */

static int flac_decode(Decoder *d, AudioIn *in, s16 *out, int max)
{
    int n = 0;
    F.two = d->stereo;
    if (d->stereo) max &= ~1;            /* stereo: whole pairs */
    while (n < max) {
        u32 a = in->len - in->pos, used = 0;
        int r;
        if (F.out_at < F.out_n) {
            int k = F.out_n - F.out_at < max - n ? F.out_n - F.out_at : max - n;
            memcpy(out + n, F.out + F.out_at, (u32)k * 2);
            n += k; F.out_at += k;
            continue;
        }
        if (F.skip) {                              /* tags, pictures, ...     */
            u32 t = a < F.skip ? a : F.skip;
            in->pos += t; F.skip -= t;
            if (F.skip) return n ? n : in->done ? AUDIO_END : AUDIO_MORE;
            continue;
        }
        if (F.more_meta) {
            const u8 *b = in->buf + in->pos;
            if (a < 4) return n ? n : in->done ? AUDIO_END : AUDIO_MORE;
            F.more_meta = !(b[0] & 0x80);
            F.skip = (u32)b[1] << 16 | (u32)b[2] << 8 | b[3];
            in->pos += 4;
            continue;
        }
        if (a < 2) return n ? n : in->done ? AUDIO_END : AUDIO_MORE;
        /* A frame cut off here last time: tried again once twice the
         * bytes are in (or all, or 128 KB), not at every few that come
         * (a stream in small pieces cost the square of a frame's size). */
        if (in->base + in->pos == s_cut_at && a < s_cut_a && a < 128 * 1024 && !in->done)
            return n ? n : AUDIO_MORE;
        r = frame(in->buf + in->pos, a, F.out, &used);
        if (r > 0) { in->pos += used; F.out_n = r; F.out_at = 0; continue; }
        if (r < 0 && !in->done && a < 128 * 1024) {
            s_cut_at = in->base + in->pos;
            s_cut_a = a + a;
            return n ? n : AUDIO_MORE;
        }
        /* Not a frame here, or one cut off: on to the next place one could start. */
        in->pos++;
        while (in->pos + 1 < in->len && !(in->buf[in->pos] == 0xFF && (in->buf[in->pos + 1] & 0xFE) == 0xF8))
            in->pos++;
        if (in->done && in->pos + 1 >= in->len) in->pos = in->len;
    }
    return n;
}

int flac_info(const u8 *si, int *channels)
{
    crc_tables();
    F.rate = (int)((u32)si[10] << 12 | (u32)si[11] << 4 | si[12] >> 4);
    F.ch = ((si[12] >> 1) & 7) + 1;
    F.bps = ((si[12] & 1) << 4 | si[13] >> 4) + 1;
    F.out_n = F.out_at = 0;
    *channels = F.ch;
    return F.bps >= 4 && F.bps <= 24 ? F.rate : 0;
}

int flac_one(const u8 *p, u32 len, s16 *out, int two)
{
    u32 used;
    F.two = two;
    int r = frame(p, len, out, &used);
    return r > 0 ? r : 0;
}

/* "fLaC" and STREAMINFO; or, from a station that is already under way,
 * the first frame header to be found, which says enough itself. */
int flac_open(AudioIn *in, Decoder *d)
{
    const u8 *b = in->buf + in->pos;
    u32 a = in->len - in->pos, i;
    crc_tables();
    F.skip = 0; F.out_n = F.out_at = 0;
    s_cut_at = ~0u;                      /* no frame waited on yet */
    if (a >= 4 && b[0] == 'f' && b[1] == 'L' && b[2] == 'a' && b[3] == 'C') {
        if (a < 8 + 34) return in->done ? 0 : AUDIO_MORE;
        if ((b[4] & 0x7F) != 0 || !flac_info(b + 8, &d->channels)) return 0;
        d->kbps = 0;
        {   /* STREAMINFO's samples in all: 36 bits, 0 if the encoder did not know */
            double all = (double)(b[8 + 13] & 0x0F) * 4294967296.0 +
                         (double)((u32)b[8 + 14] << 24 | (u32)b[8 + 15] << 16 | (u32)b[8 + 16] << 8 | b[8 + 17]);
            if (all > 0 && F.rate) d->len_ms = (u32)(all * 1000.0 / (double)F.rate);
        }
        if (in->done && !(b[8 + 13] & 0x0F)) {     /* a whole file: its size and length */
            u32 secs = ((u32)b[8 + 14] << 24 | (u32)b[8 + 15] << 16 | (u32)b[8 + 16] << 8 | b[8 + 17]) / (u32)F.rate;
            if (secs) d->kbps = (int)(a / 125 / secs);
        }
        in->pos += 4;
        F.more_meta = 1;
    } else {
        Hdr h;
        F.rate = 0; F.bps = 0;
        for (i = 0; i + 16 <= a; i++)
            if (b[i] == 0xFF && (b[i + 1] & 0xFE) == 0xF8 && header(b + i, a - i, &h) == 1) break;
        if (i + 16 > a) return in->done || a > 16384 ? 0 : AUDIO_MORE;
        F.rate = h.rate; F.ch = h.ch; F.bps = h.bps;
        d->kbps = 0;
        in->pos += i;
        F.more_meta = 0;
    }
    d->kind = "FLAC";
    d->rate = F.rate;
    d->channels = F.ch;
    d->can_stereo = F.ch == 2;
    d->decode = flac_decode;
    return 1;
}
