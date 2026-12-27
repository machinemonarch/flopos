/* ===========================================================================
 * mp3.c -- MPEG audio layers III and II, into mono samples.
 *
 * An mp3 is frames of 1152 samples (576 for the lower rates), each frame
 * a header, some "side information" saying how its bits are spent, and
 * the samples themselves: frequency lines, Huffman-packed and scaled.
 * Undoing that, per granule of 576 lines:
 *
 *   Huffman decode -> requantize (|x|^4/3, times the scale factors)
 *   -> stereo (mid/side back to left/right) -> reorder short blocks
 *   -> alias reduction -> inverse MDCT, overlapped with the last granule
 *   -> the polyphase synthesis filterbank -> 576 samples
 *
 * Built for a 120 MHz Pentium, so with two economies.  Unless stereo is
 * asked for, it is mono: both channels are decoded to subband samples and
 * added before the synthesis, which is the expensive part, so that runs
 * once.  And for 44.1 and 48 kHz
 * recordings it works at half rate: only the lower 16 subbands (under 11 or
 * 12 kHz) are transformed, and the synthesis makes every other sample --
 * 22 kHz out, which is what the Sound Blaster here plays anyway.
 *
 * Floating point, on the FPU, which on a Pentium is much quicker than its
 * integer multiply.  MPEG-1 and the low-rate MPEG-2 and 2.5 are read;
 * intensity stereo is not undone (for mono it changes the level of a few
 * bands at most).  The fixed tables are in mp3tab.h.
 *
 * Layer II (mp2), older and simpler, is read too (see layer2() below): it
 * shares the frame headers and the synthesis filterbank, and nothing else.
 * ===========================================================================
 */
#include "decode.h"
#include "gen/mp3tab.h"
#include "dsp.h"                         /* src/apps/lib/dsp: the fast DCT, quick rounding */
#include "prefix.h"                      /* src/apps/lib/bits: codebooks by table */

void *memcpy(void *d, const void *s, u32 n);

/* ---- maths without a library ---------------------------------------------- */
static double fsin(double x) { double r; __asm__("fsin" : "=t"(r) : "0"(x)); return r; }
static double fcos(double x) { double r; __asm__("fcos" : "=t"(r) : "0"(x)); return r; }
static double fsqrt(double x) { double r; __asm__("fsqrt" : "=t"(r) : "0"(x)); return r; }
#define PI 3.14159265358979323846

/* ---- the fixed tables, worked out once -------------------------------------- */
static float s_pow43[8207];              /* |x|^(4/3)                       */
static float s_pow2q[512];               /* 2^(e/4), e from -400            */
#define POW2Q(e) s_pow2q[(e) + 400 < 0 ? 0 : (e) + 400 > 511 ? 511 : (e) + 400]
static struct { float d4a[18], d4b[9], c9[9][4]; } s_l18;   /* the long transform's (mp3_dct18): */
#define s_d4a s_l18.d4a                  /* scalings 1 / (2 cos ...), and   */
#define s_d4b s_l18.d4b
#define s_c9  s_l18.c9                   /* a 9-point DCT-II's cosines, folded */
static float s_imdct_s[6][12];
static float s_win[4][36];               /* windows by block type           */
static float s_winn[4][18];              /* their second halves turned over (mp3_ola_XY) */
static float s_cs[8], s_ca[8];           /* alias reduction                 */
static float s_sf2[64];                  /* layer II's scale factors: 2^(1 - i/3) */
static int   s_ready;
static int   s_lay;                      /* the last header's layer: 3 or 2 */

/* Huffman: each table decoded by lookup on the next nine bits (prefix.h),
 * not walked a bit at a time.  Tables that share their codes share one. */
static Prefix s_hp[34];
static int    s_hp_ok[34];
static u32    s_hstore[12288];          /* the tables take 10,816 (fixed, so always) */

static void build_codes(void)
{
    static u32 codes[256];
    static u8 lens[256];
    u32 used = 0;
    int t, k, i;
    for (t = 0; t < 34; t++) {
        if (!HTAB[t].codes) continue;
        for (k = 0; k < t; k++)
            if (HTAB[k].codes == HTAB[t].codes && s_hp_ok[k]) { s_hp[t] = s_hp[k]; s_hp_ok[t] = 1; break; }
        if (s_hp_ok[t]) continue;
        for (i = 0; i < 256; i++) lens[i] = 0;
        for (i = 0; i < HTAB[t].n; i++) {
            u32 c = HTAB[t].codes[i];
            codes[c & 0xFF] = (c >> 8) & 0xFFFF;
            lens[c & 0xFF] = (u8)(c >> 24);
        }
        s_hp_ok[t] = prefix_build(&s_hp[t], s_hstore + used, (u32)(sizeof s_hstore / 4) - used, 9, codes, lens, 256, 0);
        if (s_hp_ok[t]) used += s_hp[t].used;
    }
}

/* The signs folded in.  Each value not zero is followed by its sign bit
 * (after its linbits, if it has any); where a code and its signs fit in
 * the nine bits a first-table entry is found by, the entry can say the
 * values with their signs, and the bits for all of it.  Such an entry has
 * HF_SIGNED set, its length the code's and the signs', and the values
 * signed: a pair's x in bits 16-23 and y in 24-31; a quad's four in two
 * bits each from the top (01 one, 11 minus one).  The rest (longer codes,
 * a 15 that linbits follow, no code) stay as prefix.h made them and are
 * read the long way.  Tables sharing codes share entries: the codes and
 * whether there are linbits decide, the same for all that share. */
#define HF_SIGNED 0x80u
static void fold_signs(void)
{
    static const u32 *done[34];
    int t, k, nd = 0;
    for (t = 1; t < 34; t++) {
        u32 *tab = s_hp[t].tab, i;
        int lb = HTAB[t].linbits, same = 0;
        if (!s_hp_ok[t] || s_hp[t].root != 9) continue;
        for (k = 0; k < nd; k++) if (done[k] == tab) same = 1;
        if (same) continue;
        for (k = t + 1; k < 34; k++)     /* every table on these entries: linbits or not alike */
            if (s_hp_ok[k] && s_hp[k].tab == tab && !HTAB[k].linbits != !lb) same = 1;
        if (same) continue;
        done[nd++] = tab;
        for (i = 0; i < 512; i++) {
            u32 e = tab[i], L = e & 0x3F, s = e >> 8, at, n = 0;
            if ((e & PREFIX_SUB) || !L) continue;
            at = 9 - L;                  /* bits of i after the code */
            if (t >= 32) {               /* a quad: four of -1, 0 or 1 */
                u32 f = 0;
                for (k = 0; k < 4; k++)
                    if ((s >> (3 - k)) & 1) {
                        if (at == 0) break;
                        at--;
                        f |= (((i >> at) & 1) ? 3u : 1u) << (30 - 2 * k);
                        n++;
                    }
                if (k < 4) continue;     /* its signs run past the nine */
                tab[i] = f | HF_SIGNED | (L + n);
            } else {
                int v[2], j;
                v[0] = (int)(s >> 4); v[1] = (int)(s & 15);
                if (lb && (v[0] == 15 || v[1] == 15)) continue;
                for (j = 0; j < 2; j++)
                    if (v[j]) {
                        if (at == 0) break;
                        at--;
                        if ((i >> at) & 1) v[j] = -v[j];
                        n++;
                    }
                if (j < 2) continue;
                tab[i] = ((u32)(v[0] & 0xFF) << 16) | ((u32)(v[1] & 0xFF) << 24) | HF_SIGNED | (L + n);
            }
        }
    }
}

static void tables(void)
{
    int i, k;
    if (s_ready) return;
    {   /* x^(4/3) = x * cbrt(x); each cube root by Newton from the one before,
         * two or three steps, one division each: the Pentium takes 39 cycles
         * over a division and the player's turn has 100 ms (forty steps from a
         * guess took 220 ms, the same table to the last bit) */
        double y = 1.0;
        s_pow43[0] = 0.0f; s_pow43[1] = 1.0f;
        for (i = 2; i < 8207; i++) {
            double x = i, prev;
            for (k = 0; k < 8; k++) {
                prev = y;
                y = (2.0 * y + x / (y * y)) * (1.0 / 3.0);
                if (y - prev < 1e-13 * y && prev - y < 1e-13 * y) break;
            }
            s_pow43[i] = (float)(x * y);
        }
    }
    for (i = 0; i < 512; i++) {
        int e = i - 400, q = e >> 2 >= 0 ? e >> 2 : -((-e + 3) >> 2);
        double v = 1.0;
        int f = e - q * 4;               /* 0..3                            */
        static const double frac[4] = { 1.0, 1.189207115002721, 1.414213562373095, 1.681792830507429 };
        v = frac[f];
        while (q > 0) { v *= 2.0; q--; }
        while (q < 0) { v *= 0.5; q++; }
        s_pow2q[i] = (float)v;
    }
    for (k = 0; k < 18; k++) s_d4a[k] = (float)(0.5 / fcos(PI * (2 * k + 1) / 72.0));
    for (k = 0; k < 9; k++) s_d4b[k] = (float)(0.5 / fcos(PI * (2 * k + 1) / 36.0));
    for (i = 0; i < 9; i++)
        for (k = 0; k < 4; k++) s_c9[i][k] = (float)fcos(PI * i * (2 * k + 1) / 18.0);
    for (i = 0; i < 12; i++)
        for (k = 0; k < 6; k++)
            s_imdct_s[k][i] = (float)fcos(PI / 24.0 * (2 * i + 1 + 6) * (2 * k + 1));
    for (i = 0; i < 36; i++) {
        s_win[0][i] = (float)fsin(PI / 36.0 * (i + 0.5));
        s_win[1][i] = i < 18 ? s_win[0][i] : i < 24 ? 1.0f : i < 30 ? (float)fsin(PI / 12.0 * (i - 18 + 0.5)) : 0.0f;
        s_win[3][i] = i < 6 ? 0.0f : i < 12 ? (float)fsin(PI / 12.0 * (i - 6 + 0.5)) : i < 18 ? 1.0f : s_win[0][i];
        s_win[2][i] = i < 12 ? (float)fsin(PI / 12.0 * (i + 0.5)) : 0.0f;
    }
    for (k = 0; k < 4; k++) for (i = 0; i < 18; i++) s_winn[k][i] = -s_win[k][18 + i];
    {
        static const double ci[8] = { -0.6, -0.535, -0.33, -0.185, -0.095, -0.041, -0.0142, -0.0037 };
        for (i = 0; i < 8; i++) {
            double sq = fsqrt(1.0 + ci[i] * ci[i]);
            s_cs[i] = (float)(1.0 / sq);
            s_ca[i] = (float)(ci[i] / sq);
        }
    }
    for (i = 0; i < 64; i++) {
        double v = 2.0;
        for (k = 0; k < i; k++) v *= 0.79370052598409973738;   /* 2^(-1/3) */
        s_sf2[i] = (float)v;
    }
    build_codes();
    fold_signs();
    s_ready = 1;
}

/* ---- the lower rates' scalefactor bands (MPEG-2, 2.5) ------------------------- */
static const u16 SFB_LONG2[6][23] = {
    { 0,6,12,18,24,30,36,44,54,66,80,96,116,140,168,200,238,284,336,396,464,522,576 },   /* 22.05 */
    { 0,6,12,18,24,30,36,44,54,66,80,96,114,136,162,194,232,278,332,394,464,540,576 },   /* 24    */
    { 0,6,12,18,24,30,36,44,54,66,80,96,116,140,168,200,238,284,336,396,464,522,576 },   /* 16    */
    { 0,6,12,18,24,30,36,44,54,66,80,96,116,140,168,200,238,284,336,396,464,522,576 },   /* 11.025 */
    { 0,6,12,18,24,30,36,44,54,66,80,96,116,140,168,200,238,284,336,396,464,522,576 },   /* 12    */
    { 0,12,24,36,48,60,72,88,108,132,160,192,232,280,336,400,476,566,568,570,572,574,576 }, /* 8 */
};
static const u16 SFB_SHORT2[6][14] = {
    { 0,4,8,12,18,24,32,42,56,74,100,132,174,192 },
    { 0,4,8,12,18,26,36,48,62,80,104,136,180,192 },
    { 0,4,8,12,18,26,36,48,62,80,104,134,174,192 },
    { 0,4,8,12,18,26,36,48,62,80,104,134,174,192 },
    { 0,4,8,12,18,26,36,48,62,80,104,134,174,192 },
    { 0,8,16,24,36,52,72,96,124,160,162,164,166,192 },
};
/* How many scalefactors in each of four parts, MPEG-2 (ISO 13818-3). */
static const u8 NR_SFB[6][3][4] = {
    { {6,5,5,5},   {9,9,9,9},    {6,9,9,9}   },
    { {6,5,7,3},   {9,9,12,6},   {6,9,12,6}  },
    { {11,10,0,0}, {18,18,0,0},  {15,18,0,0} },
    { {7,7,7,0},   {12,12,12,0}, {6,15,12,0} },
    { {6,6,6,3},   {12,9,9,6},   {6,12,9,6}  },
    { {8,8,5,0},   {15,12,9,0},  {6,18,9,0}  },
};
static const u8 PRETAB[22] = { 0,0,0,0,0,0,0,0,0,0,0,1,1,1,1,2,2,3,3,3,2,0 };

/* ---- one decoder's state ------------------------------------------------------- */
typedef struct {
    int part23, big_values, global_gain, sfc, window_switching, block_type, mixed;
    int table[3], subblock_gain[3], region0, region1, preflag, sf_scale, count1table;
} Granule;

/* The Pentium's data cache (8 KB, two ways, lines of 32 bytes) takes no
 * line for a write that misses: each such write goes out on the bus by
 * itself.  So the arrays written whole start on a line (LINE), and the
 * lines about to be written are read in first (touch) where what is
 * written is read again soon, or a line is written whole: one line read
 * instead of eight writes on the bus. */
#define LINE __attribute__((aligned(32)))
#define TOUCH(p) ((void)*(const volatile u8 *)(p))
static inline void touch(const void *p, int n)   /* a byte of each line, none outside the n */
{
    const u8 *a = (const u8 *)((unsigned long)p & ~31ul) + 32, *e = (const u8 *)p + n;
    if (n <= 0) return;
    TOUCH(p);
    for (; a < e; a += 32) TOUCH(a);
}

static struct {
    int ver, lsf, sr_index, rate, nch, mode, mode_ext, kbps, half, crc, frame_len;
    int main_begin, scfsi[2][4];
    Granule gr[2][2];
    u8  sf_l[2][22];                     /* long-block scalefactors         */
    u8  sf_s[2][13][3];                  /* short, by window                */
    u8  res[4096 + 4];                   /* the bit reservoir, and room to read past it */
    int res_len;
    float xr[2][576] LINE;               /* frequency lines                 */
    float overlap[2][32][18];
    float sb[18][32] LINE;               /* subband samples, both channels (mono) or the left */
    float sb2[18][32] LINE;              /* the right, in stereo            */
    float v[2048] LINE, v2[2048] LINE;   /* the synthesis's history, twice over; v2 the right's */
    int   voff, voff2;
    s16  out[2304] LINE;                 /* a frame's samples, not yet taken: in stereo, left and right by turns */
    int   out_n, out_at, out_st;         /* out_st: out holds pairs        */
    int   want_st, st;                   /* stereo asked for; this frame decoded so */
    const u8 *bits;                      /* main data being read            */
    u32   bitpos, bitend;
    int   nz[2];                         /* lines past this are zero, per channel */
    int   sblim;                         /* subbands this granule needs transformed */
    int   aalim;                         /* and the alias reduction's reach (not cut to half rate) */
    int   xtop;                          /* lines this granule reads after requantizing (XR_HALF or 576) */
    s16  *dst;                           /* the caller's room, while a frame is decoded (or none) */
    int   room, cut;                     /* its size; this frame's samples that go there, the rest to out */
} M LINE;

/* Where this frame's samples at..at+n go: straight to the caller while
 * they fit, else into out, at the same place, to be taken later. */
static inline s16 *dest(int at, int n) { return at + n <= M.cut ? M.dst + at : M.out + at; }

/* At half rate, with no short blocks, the lines from here on are never
 * read: the transform takes 16 subbands, the alias reduction 8 lines into
 * the 17th.  (Short blocks are reordered across that edge first.) */
#define XR_HALF (18 * 16 + 8)

#ifdef FLOPOS_AB
/* Test builds: cycles spent in each stage, for the player's [stages] line. */
unsigned int g_mp3cyc[6];                /* reading and scaling; transforms; synthesis; granules; hot synthesis, its count */
static inline unsigned int cyc(void) { unsigned int lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return lo; }
#define STAGE_AT(v) unsigned int v = cyc()
#define STAGE_ADD(i, v) (g_mp3cyc[i] += cyc() - (v))
#else
#define STAGE_AT(v) (void)0
#define STAGE_ADD(i, v) (void)0
#endif

/* Up to 25 bits at once, with one load (bits.h); the buffers have four
 * zero bytes after their end, and from past the end it reads nothing. */
static inline u32 peekbits(int n)
{
    return (bits_be32(M.bits + (M.bitpos >> 3)) << (M.bitpos & 7)) >> (32 - n);
}

static u32 getbits(int n)
{
    u32 v;
    if (n <= 0) return 0;
    if (M.bitpos >= M.bitend) { M.bitpos += (u32)n; return 0; }
    v = peekbits(n);
    M.bitpos += (u32)n;
    return v;
}

/* ---- frame headers ------------------------------------------------------------ */
static const u16 BITRATE[2][15] = {
    { 0,32,40,48,56,64,80,96,112,128,160,192,224,256,320 },      /* MPEG-1        */
    { 0,8,16,24,32,40,48,56,64,80,96,112,128,144,160 },          /* MPEG-2, 2.5   */
};
static const u16 BITRATE_L2[15] = { 0,32,48,56,64,80,96,112,128,160,192,224,256,320,384 };   /* MPEG-1 layer II */
static const u16 RATES[3][3] = { {44100,48000,32000}, {22050,24000,16000}, {11025,12000,8000} };

/* A layer III or II header at p?  Fills in what it says (and s_lay); the
 * frame's length. */
static int header(const u8 *p, int *ver, int *sri, int *nch, int *kbps)
{
    int v, lay, bri, s;
    if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0) return 0;
    v = (p[1] >> 3) & 3;                 /* 3: MPEG-1, 2: MPEG-2, 0: 2.5    */
    lay = (p[1] >> 1) & 3;               /* 1: layer III, 2: layer II       */
    bri = p[2] >> 4;
    s = (p[2] >> 2) & 3;
    if (v == 1 || (lay != 1 && lay != 2) || bri == 0 || bri == 15 || s == 3) return 0;
    *ver = v == 3 ? 0 : v == 2 ? 1 : 2;
    *sri = s;
    *nch = ((p[3] >> 6) & 3) == 3 ? 1 : 2;
    s_lay = lay == 1 ? 3 : 2;
    if (s_lay == 2) {                    /* 1152 samples a frame, at any rate */
        *kbps = *ver ? BITRATE[1][bri] : BITRATE_L2[bri];
        return 144000 * *kbps / RATES[*ver][s] + ((p[2] >> 1) & 1);
    }
    *kbps = BITRATE[*ver ? 1 : 0][bri];
    return (*ver ? 72000 : 144000) * *kbps / RATES[*ver][s] + ((p[2] >> 1) & 1);
}

/* ---- side information --------------------------------------------------------- */
static void side_info(const u8 *p, int si)
{
    static u8 side[32 + 4];
    int ch, g, ng = M.lsf ? 1 : 2, i;
    touch(&M.main_begin, (int)((u8 *)M.res - (u8 *)&M.main_begin));   /* all written below or soon, all read */
    for (i = 0; i < 36; i++) side[i] = i < si ? p[i] : 0;   /* padded, for reading past */
    M.bits = side; M.bitpos = 0; M.bitend = 32 * 8;
    M.main_begin = (int)getbits(M.lsf ? 8 : 9);
    getbits(M.lsf ? (M.nch == 1 ? 1 : 2) : (M.nch == 1 ? 5 : 3));     /* private */
    if (!M.lsf) for (ch = 0; ch < M.nch; ch++) for (i = 0; i < 4; i++) M.scfsi[ch][i] = (int)getbits(1);
    for (g = 0; g < ng; g++)
        for (ch = 0; ch < M.nch; ch++) {
            Granule *G = &M.gr[g][ch];
            G->part23 = (int)getbits(12);
            G->big_values = (int)getbits(9);
            G->global_gain = (int)getbits(8);
            G->sfc = (int)getbits(M.lsf ? 9 : 4);
            G->window_switching = (int)getbits(1);
            if (G->window_switching) {
                G->block_type = (int)getbits(2);
                G->mixed = (int)getbits(1);
                for (i = 0; i < 2; i++) G->table[i] = (int)getbits(5);
                G->table[2] = 0;
                for (i = 0; i < 3; i++) G->subblock_gain[i] = (int)getbits(3);
                G->region0 = G->block_type == 2 && !G->mixed ? 8 : 7;
                G->region1 = 20 - G->region0;
            } else {
                G->block_type = 0; G->mixed = 0;
                for (i = 0; i < 3; i++) G->table[i] = (int)getbits(5);
                for (i = 0; i < 3; i++) G->subblock_gain[i] = 0;
                G->region0 = (int)getbits(4);
                G->region1 = (int)getbits(3);
            }
            G->preflag = M.lsf ? 0 : (int)getbits(1);
            G->sf_scale = (int)getbits(1);
            G->count1table = (int)getbits(1);
            if (G->big_values > 288) G->big_values = 288;
        }
}

/* ---- scalefactors ---------------------------------------------------------------- */
static void scalefactors1(int g, int ch)
{
    static const u8 slen1[16] = { 0,0,0,0,3,1,1,1,2,2,2,3,3,3,4,4 };
    static const u8 slen2[16] = { 0,1,2,3,0,1,2,3,1,2,3,1,2,3,2,3 };
    Granule *G = &M.gr[g][ch];
    int s1 = slen1[G->sfc], s2 = slen2[G->sfc], sfb, w;

    if (G->window_switching && G->block_type == 2) {
        if (G->mixed) {
            for (sfb = 0; sfb < 8; sfb++) M.sf_l[ch][sfb] = (u8)getbits(s1);
            for (sfb = 3; sfb < 6; sfb++) for (w = 0; w < 3; w++) M.sf_s[ch][sfb][w] = (u8)getbits(s1);
        } else
            for (sfb = 0; sfb < 6; sfb++) for (w = 0; w < 3; w++) M.sf_s[ch][sfb][w] = (u8)getbits(s1);
        for (sfb = 6; sfb < 12; sfb++) for (w = 0; w < 3; w++) M.sf_s[ch][sfb][w] = (u8)getbits(s2);
        for (w = 0; w < 3; w++) M.sf_s[ch][12][w] = 0;
        return;
    }
    {
        static const u8 edge[5] = { 0, 6, 11, 16, 21 };
        int k;
        for (k = 0; k < 4; k++) {
            if (g == 1 && M.scfsi[ch][k]) continue;         /* kept from granule 0 */
            for (sfb = edge[k]; sfb < edge[k + 1]; sfb++) M.sf_l[ch][sfb] = (u8)getbits(k < 2 ? s1 : s2);
        }
        M.sf_l[ch][21] = 0;
    }
}

static void scalefactors2(int ch)
{
    Granule *G = &M.gr[0][ch];
    int sfc = G->sfc, slen[4] = { 0, 0, 0, 0 }, tab, bt, part, k, n = 0;
    u8 vals[40];

    if ((M.mode_ext & 1) && ch == 1) {
        int s = sfc >> 1;
        if (s < 180) { slen[0] = s / 36; slen[1] = (s % 36) / 6; slen[2] = (s % 36) % 6; tab = 3; }
        else if (s < 244) { s -= 180; slen[0] = (s & 63) >> 4; slen[1] = (s & 15) >> 2; slen[2] = s & 3; tab = 4; }
        else { s -= 244; slen[0] = s / 3; slen[1] = s % 3; tab = 5; }
    } else if (sfc < 400) {
        slen[0] = (sfc >> 4) / 5; slen[1] = (sfc >> 4) % 5; slen[2] = (sfc & 15) >> 2; slen[3] = sfc & 3; tab = 0;
    } else if (sfc < 500) {
        sfc -= 400; slen[0] = (sfc >> 2) / 5; slen[1] = (sfc >> 2) % 5; slen[2] = sfc & 3; tab = 1;
    } else {
        sfc -= 500; slen[0] = sfc / 3; slen[1] = sfc % 3; tab = 2; G->preflag = 1;
    }
    bt = G->window_switching && G->block_type == 2 ? (G->mixed ? 2 : 1) : 0;
    for (part = 0; part < 4; part++)
        for (k = 0; k < NR_SFB[tab][bt][part] && n < 40; k++)
            vals[n++] = (u8)getbits(slen[part]);
    while (n < 40) vals[n++] = 0;

    n = 0;
    if (bt == 0) {
        for (k = 0; k < 21; k++) M.sf_l[ch][k] = vals[n++];
        M.sf_l[ch][21] = 0;
    } else {
        int sfb = 0, w;
        if (bt == 2) { for (k = 0; k < 6; k++) M.sf_l[ch][k] = vals[n++]; sfb = 3; }
        for (; sfb < 12; sfb++) for (w = 0; w < 3; w++) M.sf_s[ch][sfb][w] = vals[n++];
        for (w = 0; w < 3; w++) M.sf_s[ch][12][w] = 0;
    }
}

/* ---- Huffman, and putting the numbers back to scale ------------------------------ */

static const u16 *sfb_long(void)  { return M.lsf ? SFB_LONG2[(M.ver - 1) * 3 + M.sr_index] : SFB_LONG1[M.sr_index]; }
static const u16 *sfb_short(void) { return M.lsf ? SFB_SHORT2[(M.ver - 1) * 3 + M.sr_index] : SFB_SHORT1[M.sr_index]; }

/* getbits and huff on the caller's own copy of the place (huffman's), so
 * its long way takes no calls and no trips through M: the same answers and
 * the same steps, past the end too. */
#define INLINE static inline __attribute__((always_inline))
INLINE u32 gbits(u32 *pos, const u8 *buf, u32 bend, int n)
{
    u32 v;
    if (n <= 0) return 0;
    if (*pos >= bend) { *pos += (u32)n; return 0; }
    v = (bits_be32(buf + (*pos >> 3)) << (*pos & 7)) >> (32 - n);
    *pos += (u32)n;
    return v;
}
INLINE int hcode(int t, u32 *pos, const u8 *buf, u32 bend)
{
    const Prefix *hp = &s_hp[t];
    u32 e;
    if (!s_hp_ok[t] || *pos >= bend) return 0;
    e = hp->tab[(bits_be32(buf + (*pos >> 3)) << (*pos & 7)) >> (32 - hp->root)];
    if (e & PREFIX_SUB) {
        *pos += (u32)hp->root;
        e = hp->tab[(e >> 8) + ((bits_be32(buf + (*pos >> 3)) << (*pos & 7)) >> (32 - (int)(e & 0x3F)))];
    }
    if (!(e & 0x3F)) return 0;                      /* a code that is not one */
    *pos += e & 0x3F;
    return (int)(e >> 8);
}

typedef int __attribute__((may_alias)) Line;   /* a frequency line, as Huffman's whole number */
static void huffman(int g, int ch, u32 end, Line *is)
{
    Granule *G = &M.gr[g][ch];
    const u16 *bl = sfb_long();
    int r1, r2, i = 0, lim = G->big_values * 2;

    if (G->window_switching && G->block_type == 2) { r1 = 3 * sfb_short()[3]; r2 = 576; }
    else if (G->window_switching) { r1 = bl[8]; r2 = 576; }
    else {
        int a = G->region0 + 1, b = G->region0 + G->region1 + 2;
        r1 = bl[a > 22 ? 22 : a];
        r2 = bl[b > 22 ? 22 : b];
    }
    /* the lines written here that requantize reads right after (the pairs
     * and the first quads, up to xtop): a write that misses goes out on
     * the bus alone, cheaper than a line read in for nothing past xtop */
    {
        int n = lim + 32 < M.xtop ? lim + 32 : M.xtop;
        touch(is, 4 * n);
    }
    /* The pairs, region by region: one look in the table for most (the
     * signs folded in), the long way for the rest. */
    {
        const u8 *buf = M.bits;
        u32 pos = M.bitpos, bend = M.bitend;
        int r, stop;
        for (r = 0; r < 3; r++) {
            int t = G->table[r], lb = HTAB[t].linbits;
            const u32 *tab = s_hp[t].tab;
            stop = r == 0 ? r1 : r == 1 ? r2 : lim;
            if (stop > lim) stop = lim;
            if (!s_hp_ok[t]) {           /* no codes (table 0): nothing but zeros, no bits */
                for (; i < stop; i += 2) is[i] = is[i + 1] = 0;
                continue;
            }
            for (; i < stop; i += 2) {
                u32 e;
                if (pos < bend && ((e = tab[(bits_be32(buf + (pos >> 3)) << (pos & 7)) >> 23]) & HF_SIGNED)) {
                    pos += e & 0x3F;
                    is[i] = (s32)(e << 8) >> 24;
                    is[i + 1] = (s32)e >> 24;
                } else {                 /* past the end, a long code, linbits, or no code */
                    int v, x, y;
                    v = hcode(t, &pos, buf, bend); x = v >> 4; y = v & 15;
                    if (lb && x == 15) x += (int)gbits(&pos, buf, bend, lb);
                    if (x && gbits(&pos, buf, bend, 1)) x = -x;
                    if (lb && y == 15) y += (int)gbits(&pos, buf, bend, lb);
                    if (y && gbits(&pos, buf, bend, 1)) y = -y;
                    is[i] = x; is[i + 1] = y;
                }
            }
        }
        /* count1: quads of -1, 0, 1, until this granule's bits run out. */
        {
            const u32 *tab = s_hp[32 + G->count1table].tab;
            while (i + 4 <= 576 && pos < end) {
                u32 e;
                if (pos < bend && ((e = tab[(bits_be32(buf + (pos >> 3)) << (pos & 7)) >> 23]) & HF_SIGNED)) {
                    if (pos + (e & 0x3F) > end) break;          /* ran over: not a quad */
                    pos += e & 0x3F;
                    is[i] = (s32)e >> 30;
                    is[i + 1] = (s32)(e << 2) >> 30;
                    is[i + 2] = (s32)(e << 4) >> 30;
                    is[i + 3] = (s32)(e << 6) >> 30;
                } else {
                    int v, k, q[4];
                    u32 at = pos;
                    v = hcode(32 + G->count1table, &at, buf, bend);
                    q[0] = (v >> 3) & 1; q[1] = (v >> 2) & 1; q[2] = (v >> 1) & 1; q[3] = v & 1;
                    for (k = 0; k < 4; k++) if (q[k] && gbits(&at, buf, bend, 1)) q[k] = -1;
                    if (at > end) break;                        /* ran over: not a quad */
                    for (k = 0; k < 4; k++) is[i + k] = q[k];
                    pos = at;
                }
                i += 4;
            }
        }
    }
    M.nz[ch] = i;
    if (G->window_switching && G->block_type == 2)   /* short blocks requantize all 576; long ones stop at nz */
        for (; i < 576; i++) is[i] = 0;
    M.bitpos = end;
}

static void requantize(int g, int ch, const Line *is)
{
    Granule *G = &M.gr[g][ch];
    const u16 *bl = sfb_long(), *bs = sfb_short();
    float *xr = M.xr[ch];
    int mult = G->sf_scale ? 4 : 2, gg = G->global_gain - 210, i, sfb, w, k;

    touch(xr, 4 * M.xtop);               /* all written (short blocks: xtop is 576), and read next */
    if (G->window_switching && G->block_type == 2) {
        int start = 0;
        i = 0;
        if (G->mixed) {
            for (sfb = 0; sfb < 8 && i < 36; sfb++)
                for (; i < bl[sfb + 1]; i++) {
                    int e = gg - mult * (M.sf_l[ch][sfb] + (G->preflag ? PRETAB[sfb] : 0)), a = is[i] < 0 ? -is[i] : is[i];
                    float v = s_pow43[a > 8206 ? 8206 : a] * POW2Q(e);
                    xr[i] = is[i] < 0 ? -v : v;
                }
            start = 3;
        }
        for (sfb = start; sfb < 13; sfb++) {
            int width = bs[sfb + 1] - bs[sfb];
            for (w = 0; w < 3; w++)
                for (k = 0; k < width && i < 576; k++, i++) {
                    int e = gg - 8 * G->subblock_gain[w] - mult * M.sf_s[ch][sfb][w], a = is[i] < 0 ? -is[i] : is[i];
                    float v = s_pow43[a > 8206 ? 8206 : a] * POW2Q(e);
                    xr[i] = is[i] < 0 ? -v : v;
                }
        }
        for (; i < 576; i++) xr[i] = 0;
        return;
    }
    /* Only up to the last line Huffman gave anything for, and only the
     * lines anything reads (M.xtop); one scale a band, turned
     * over for the lines below zero.  Huffman gives no more than 15 plus
     * 13 bits of linbits, 8206, so no line runs off the table. */
    {
        int top = M.nz[ch], all = M.xtop;
        if (top > all) top = all;
        for (sfb = 0, i = 0; sfb < 22 && i < top; sfb++) {
            float sc[2];
            int e = bl[sfb + 1] < top ? bl[sfb + 1] : top;
            sc[0] = POW2Q(gg - mult * (M.sf_l[ch][sfb] + (G->preflag ? PRETAB[sfb] : 0)));
            sc[1] = -sc[0];
            for (; i < e; i++) {
                int v = is[i], m = v >> 31;
                xr[i] = s_pow43[(v ^ m) - m] * sc[m & 1];
            }
        }
        for (; i < all; i++) xr[i] = 0;
    }
}

/* Short blocks come window by window inside each band; the transform wants
 * them subband by subband. */
static void reorder(int g, int ch)
{
    Granule *G = &M.gr[g][ch];
    const u16 *bs = sfb_short();
    float tmp[576], *xr = M.xr[ch];
    int sfb, w, k, i, start = G->mixed ? 3 : 0, at;
    if (!(G->window_switching && G->block_type == 2)) return;
    at = G->mixed ? 36 : 0;
    i = at;
    for (sfb = start; sfb < 13; sfb++) {
        int width = bs[sfb + 1] - bs[sfb];
        for (w = 0; w < 3; w++)
            for (k = 0; k < width; k++)
                tmp[3 * bs[sfb] + w + 3 * k - (G->mixed ? 0 : 0)] = xr[i++];
    }
    for (i = at; i < 576; i++) xr[i] = tmp[i];
}

/* The alias reduction's butterflies, written for the Pentium's FPU:
 *
 *   mp3_alias(xr, n, cs, ca)
 *
 * across the n edges between subbands from the first on: for each, the 8
 * lines either side, a = xr[18 sb - 1 - i] and b = xr[18 sb + i], become
 * a cs[i] - b ca[i] and b cs[i] + a ca[i], each worked out whole in the
 * FPU and rounded once, as the C version did. */
void mp3_alias(float *xr, int n, const float *cs, const float *ca);
#if defined(__i386__)
__asm__(
"   .macro AL_ONE i\n"
"   flds -4-\\i*4(%esi)\n"            /* a */
"   flds \\i*4(%esi)\n"               /* b, a */
"   fld %st(1)\n"
"   fmuls \\i*4(%edi)\n"              /* a cs, b, a */
"   fld %st(1)\n"
"   fmuls \\i*4(%edx)\n"              /* b ca, a cs, b, a */
"   fsubrp %st, %st(1)\n"               /* a cs - b ca, b, a */
"   fstps -4-\\i*4(%esi)\n"
"   fmuls \\i*4(%edi)\n"              /* b cs, a */
"   fxch %st(1)\n"
"   fmuls \\i*4(%edx)\n"              /* a ca, b cs */
"   faddp %st, %st(1)\n"
"   fstps \\i*4(%esi)\n"
"   .endm\n"
"   .text\n"
"   .balign 16\n"
"   .globl mp3_alias\n"
"   .type mp3_alias, @function\n"
"mp3_alias:\n"
"   pushl %esi\n"
"   pushl %edi\n"
"   movl 12(%esp), %esi\n"
"   movl 16(%esp), %ecx\n"
"   movl 20(%esp), %edi\n"
"   movl 24(%esp), %edx\n"
"   testl %ecx, %ecx\n"
"   jle 2f\n"
"1: addl $72, %esi\n"                   /* the next edge: 18 lines on */
"   AL_ONE 0\n"
"   AL_ONE 1\n"
"   AL_ONE 2\n"
"   AL_ONE 3\n"
"   AL_ONE 4\n"
"   AL_ONE 5\n"
"   AL_ONE 6\n"
"   AL_ONE 7\n"
"   decl %ecx\n"
"   jnz 1b\n"
"2: popl %edi\n"
"   popl %esi\n"
"   ret\n"
"   .size mp3_alias, .-mp3_alias\n"
"   .purgem AL_ONE\n"
);
#else
/* Host builds (the fuzzers on a 64-bit PC): the same sums in C. */
void mp3_alias(float *xr, int n, const float *cs, const float *ca)
{
    int e, i;
    for (e = 1; e <= n; e++)
        for (i = 0; i < 8; i++) {
            float a = xr[18 * e - 1 - i], b = xr[18 * e + i];
            xr[18 * e - 1 - i] = a * cs[i] - b * ca[i];
            xr[18 * e + i] = b * cs[i] + a * ca[i];
        }
}
#endif

/* Mid/side back to left and right, the first n lines of xr[0] (mid) and
 * xr[1] (side, 576 on): (m + s) and (m - s) times 1/sqrt 2, each worked
 * out whole in the FPU and rounded once, as the C version did.
 *
 *   mp3_midside(xr, n) */
void mp3_midside(float *xr, int n);
#if defined(__i386__)
__asm__(
"   .text\n"
"   .balign 16\n"
"   .globl mp3_midside\n"
"   .type mp3_midside, @function\n"
"mp3_midside:\n"
"   movl 4(%esp), %edx\n"
"   movl 8(%esp), %ecx\n"
"   testl %ecx, %ecx\n"
"   jle 2f\n"
"   flds mp3_k_rsqrt2\n"                  /* c */
"1: flds (%edx)\n"                        /* m, c */
"   flds 2304(%edx)\n"                    /* s, m, c */
"   fld %st(1)\n"
"   fadd %st(1), %st\n"                   /* m + s, s, m, c */
"   fmul %st(3), %st\n"
"   fxch %st(2)\n"                        /* m, s, (m + s) c, c */
"   fsubp %st, %st(1)\n"                  /* m - s, (m + s) c, c */
"   fmul %st(2), %st\n"
"   fxch %st(1)\n"
"   fstps (%edx)\n"
"   fstps 2304(%edx)\n"
"   addl $4, %edx\n"
"   decl %ecx\n"
"   jnz 1b\n"
"   fstp %st(0)\n"
"2: ret\n"
"   .size mp3_midside, .-mp3_midside\n"
"   .section .rodata\n"
"   .balign 4\n"
"mp3_k_rsqrt2: .float 0.70710678\n"
"   .text\n"
);
#else
void mp3_midside(float *xr, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        float m = xr[i], s = xr[576 + i];
        xr[i] = (m + s) * 0.70710678f;
        xr[576 + i] = (m - s) * 0.70710678f;
    }
}
#endif

static void antialias(int g, int ch)
{
    Granule *G = &M.gr[g][ch];
    int lim;
    if (G->window_switching && G->block_type == 2 && !G->mixed) return;
    lim = G->window_switching && G->block_type == 2 ? 2 : 32;
    if (M.half && lim > 17) lim = 17;
    if (lim > M.aalim) lim = M.aalim;
    mp3_alias(M.xr[ch], lim - 1, s_cs, s_ca);
}

/* u[i] = sum over k < 18 of X[k] cos(pi / 18 (i + 1/2)(k + 1/2)), the long
 * blocks' DCT-IV.  Divided first by 2 cos(pi (2k + 1) / 72), it is a
 * DCT-II with neighbouring results added (2 cos a cos (2i+1)a = cos 2ia +
 * cos (2i+2)a); that DCT-II of 18 is two of 9, as in Lee's (dct.c).
 * 91 multiplications instead of 324.  Written for the Pentium's FPU:
 *
 *   mp3_dct18(X, u, &s_l18)
 *
 *   a = X[k] d4a[k], b = X[17 - k] d4a[17 - k]; t[k] = a + b and
 *   d[k] = (a - b) d4b[k], for k < 9;
 *   E = dct9(t), O = dct9(d); C[2k] = E[k], C[2k + 1] = O[k] + O[k + 1],
 *   C[16] = E[8], C[17] = O[8]; u[k] = C[k] + C[k + 1], u[17] = C[17].
 *
 * dct9(x): D[i] = sum over k < 9 of x[k] cos(pi i (2k + 1) / 18).  x[k]
 * and x[8 - k] meet the same cosine, the same or turned over as i is even
 * or odd, so they are added (s[k]) or taken apart (d[k]) first: 32
 * multiplications, not 81.  D[0] = s0 + s1 + s2 + s3 + m (m = x[4]); the
 * even D[i] the s[k] times c9[i][k], added in order, then m added (i 4, 8)
 * or taken away (2, 6); the odd ones the d[k] times c9[i][k].
 *
 * Every number the C version kept in an array is rounded to a float where
 * it did (t, d, E, O, C, u, and the s[k], which it kept on the stack as
 * floats), the d[k] are at the FPU's full width as they were there (taken
 * anew from the same two floats where each is used, the same bits), and
 * every sum is added up in the same order: the same samples to the bit.
 * The instructions are in the order test/audiotest/x87resched.py made
 * for the Pentium (nothing waits on a result it can do without), about
 * 554 cycles instead of 861; run it again after any change here. */
void mp3_dct18(const float *X, float *u, const void *tabs);
#if defined(__i386__)
__asm__(
"   .text\n"
"   .balign 16\n"
"   .globl mp3_dct18\n"
"   .type mp3_dct18, @function\n"
"mp3_dct18:\n"
"   pushl %esi\n"
"   pushl %edi\n"
"   movl 12(%esp),%esi\n"
"   movl 16(%esp),%edi\n"
"   movl 20(%esp),%edx\n"
"   subl $148,%esp\n"
"   flds 40(%esi)\n"
"   fmuls 40(%edx)\n"
"   flds 28(%esi)\n"
"   fmuls 28(%edx)\n"
"   flds 4(%esi)\n"
"   fmuls 4(%edx)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(2)\n"
"   flds 64(%esi)\n"
"   fmuls 64(%edx)\n"
"   flds 36(%esi)\n"
"   fmuls 36(%edx)\n"
"   fxch %st(2)\n"
"   faddp %st,%st(1)\n"
"   fxch %st(2)\n"
"   fstps 0(%esp)\n"
"   flds 32(%esi)\n"
"   fmuls 32(%edx)\n"
"   fxch %st(2)\n"
"   fstps 4(%esp)\n"
"   flds 0(%esi)\n"
"   fmuls 0(%edx)\n"
"   fxch %st(2)\n"
"   faddp %st,%st(1)\n"
"   flds 68(%esi)\n"
"   fmuls 68(%edx)\n"
"   flds 24(%esi)\n"
"   fmuls 24(%edx)\n"
"   fxch %st(3)\n"
"   faddp %st,%st(1)\n"
"   fxch %st(1)\n"
"   fstps 8(%esp)\n"
"   flds 44(%esi)\n"
"   fmuls 44(%edx)\n"
"   fxch %st(1)\n"
"   fstps 12(%esp)\n"
"   flds 8(%esi)\n"
"   fmuls 8(%edx)\n"
"   fxch %st(2)\n"
"   faddp %st,%st(1)\n"
"   flds 60(%esi)\n"
"   fmuls 60(%edx)\n"
"   flds 12(%esi)\n"
"   fmuls 12(%edx)\n"
"   fxch %st(3)\n"
"   faddp %st,%st(1)\n"
"   fxch %st(1)\n"
"   fstps 16(%esp)\n"
"   flds 56(%esi)\n"
"   fmuls 56(%edx)\n"
"   fxch %st(1)\n"
"   fstps 20(%esp)\n"
"   flds 20(%esi)\n"
"   fmuls 20(%edx)\n"
"   fxch %st(2)\n"
"   faddp %st,%st(1)\n"
"   flds 48(%esi)\n"
"   fmuls 48(%edx)\n"
"   flds 4(%esp)\n"
"   fadds 0(%esp)\n"
"   fxch %st(3)\n"
"   faddp %st,%st(1)\n"
"   fxch %st(1)\n"
"   fstps 24(%esp)\n"
"   flds 12(%esp)\n"
"   fadds 8(%esp)\n"
"   fxch %st(2)\n"
"   fstps 28(%esp)\n"
"   fstps 32(%esp)\n"
"   fstps 36(%esp)\n"
"   flds 56(%esi)\n"
"   fmuls 56(%edx)\n"
"   flds 12(%esi)\n"
"   fmuls 12(%edx)\n"
"   flds 20(%esp)\n"
"   fadds 16(%esp)\n"
"   fxch %st(1)\n"
"   fsubp %st,%st(2)\n"
"   flds 48(%esi)\n"
"   fmuls 48(%edx)\n"
"   fxch %st(1)\n"
"   fstps 40(%esp)\n"
"   flds 20(%esi)\n"
"   fmuls 20(%edx)\n"
"   fxch %st(2)\n"
"   fmuls 84(%edx)\n"
"   fxch %st(2)\n"
"   fsubp %st,%st(1)\n"
"   flds 24(%esp)\n"
"   fadds 32(%esp)\n"
"   fxch %st(1)\n"
"   fmuls 92(%edx)\n"
"   fxch %st(2)\n"
"   fstps 44(%esp)\n"
"   fstps 48(%esp)\n"
"   fstps 52(%esp)\n"
"   flds 8(%esi)\n"
"   fmuls 8(%edx)\n"
"   flds 24(%esi)\n"
"   fmuls 24(%edx)\n"
"   flds 44(%esi)\n"
"   fmuls 44(%edx)\n"
"   flds 60(%esi)\n"
"   fmuls 60(%edx)\n"
"   fxch %st(2)\n"
"   fsubp %st,%st(1)\n"
"   fxch %st(2)\n"
"   fsubp %st,%st(1)\n"
"   fxch %st(1)\n"
"   fmuls 96(%edx)\n"
"   fxch %st(1)\n"
"   fmuls 80(%edx)\n"
"   fxch %st(1)\n"
"   fstps 56(%esp)\n"
"   flds 68(%esi)\n"
"   fmuls 68(%edx)\n"
"   fxch %st(1)\n"
"   fstps 60(%esp)\n"
"   flds 0(%esi)\n"
"   fmuls 0(%edx)\n"
"   flds 60(%esp)\n"
"   fsubs 56(%esp)\n"
"   fxch %st(1)\n"
"   fsubp %st,%st(2)\n"
"   flds 32(%esi)\n"
"   fmuls 32(%edx)\n"
"   flds 36(%esi)\n"
"   fmuls 36(%edx)\n"
"   fxch %st(3)\n"
"   fmuls 72(%edx)\n"
"   fxch %st(1)\n"
"   fsubp %st,%st(3)\n"
"   fxch %st(1)\n"
"   fmuls 132(%edx)\n"
"   fxch %st(2)\n"
"   fmuls 104(%edx)\n"
"   fxch %st(1)\n"
"   fstps 64(%esp)\n"
"   flds 4(%esi)\n"
"   fmuls 4(%edx)\n"
"   fxch %st(1)\n"
"   fstps 68(%esp)\n"
"   flds 64(%esi)\n"
"   fmuls 64(%edx)\n"
"   flds 64(%esp)\n"
"   fsubs 68(%esp)\n"
"   fxch %st(2)\n"
"   fsubp %st,%st(1)\n"
"   flds 40(%esi)\n"
"   fmuls 40(%edx)\n"
"   flds 28(%esi)\n"
"   fmuls 28(%edx)\n"
"   fxch %st(2)\n"
"   fmuls 76(%edx)\n"
"   fxch %st(2)\n"
"   fsubp %st,%st(1)\n"
"   fxch %st(2)\n"
"   fmuls 124(%edx)\n"
"   fxch %st(2)\n"
"   fmuls 100(%edx)\n"
"   fxch %st(1)\n"
"   fstps 72(%esp)\n"
"   fstps 76(%esp)\n"
"   flds 72(%esp)\n"
"   fsubs 76(%esp)\n"
"   flds 44(%esp)\n"
"   fsubs 52(%esp)\n"
"   fxch %st(1)\n"
"   fmuls 128(%edx)\n"
"   flds 64(%esp)\n"
"   fadds 68(%esp)\n"
"   fxch %st(3)\n"
"   faddp %st,%st(1)\n"
"   fxch %st(1)\n"
"   fmuls 136(%edx)\n"
"   flds 72(%esp)\n"
"   fadds 76(%esp)\n"
"   fxch %st(3)\n"
"   fstps 80(%esp)\n"
"   flds 60(%esp)\n"
"   fadds 56(%esp)\n"
"   fxch %st(3)\n"
"   fstps 84(%esp)\n"
"   flds 44(%esp)\n"
"   fadds 52(%esp)\n"
"   fxch %st(3)\n"
"   fstps 88(%esp)\n"
"   flds 80(%esp)\n"
"   fadds 84(%esp)\n"
"   fxch %st(3)\n"
"   fstps 92(%esp)\n"
"   flds 16(%esi)\n"
"   fmuls 16(%edx)\n"
"   fxch %st(3)\n"
"   fadds 88(%esp)\n"
"   fxch %st(4)\n"
"   faddp %st,%st(2)\n"
"   flds 52(%esi)\n"
"   fmuls 52(%edx)\n"
"   fxch %st(4)\n"
"   fadds 92(%esp)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(2)\n"
"   fxch %st(2)\n"
"   fsubp %st,%st(3)\n"
"   flds 36(%esp)\n"
"   fadds 28(%esp)\n"
"   fxch %st(3)\n"
"   fmuls 88(%edx)\n"
"   fxch %st(1)\n"
"   fstps 96(%esp)\n"
"   flds 52(%esi)\n"
"   fmuls 52(%edx)\n"
"   fxch %st(3)\n"
"   fadds 40(%esp)\n"
"   fxch %st(1)\n"
"   fstps 100(%esp)\n"
"   fadds 48(%esp)\n"
"   fxch %st(1)\n"
"   fadds 100(%esp)\n"
"   flds 12(%esp)\n"
"   fsubs 8(%esp)\n"
"   flds 4(%esp)\n"
"   fsubs 0(%esp)\n"
"   fxch %st(1)\n"
"   fmuls 124(%edx)\n"
"   fxch %st(2)\n"
"   fstps 104(%esp)\n"
"   fmuls 128(%edx)\n"
"   flds 20(%esp)\n"
"   fsubs 16(%esp)\n"
"   fxch %st(2)\n"
"   faddp %st,%st(1)\n"
"   flds 16(%esi)\n"
"   fmuls 16(%edx)\n"
"   flds 24(%esp)\n"
"   fsubs 32(%esp)\n"
"   fxch %st(3)\n"
"   fmuls 132(%edx)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(5)\n"
"   fxch %st(2)\n"
"   fmuls 136(%edx)\n"
"   fxch %st(2)\n"
"   faddp %st,%st(1)\n"
"   flds 144(%edx)\n"
"   fmuls 84(%esp)\n"
"   fxch %st(4)\n"
"   fstps 108(%esp)\n"
"   flds 140(%edx)\n"
"   fmuls 80(%esp)\n"
"   fxch %st(2)\n"
"   faddp %st,%st(1)\n"
"   fxch %st(2)\n"
"   fadds 108(%esp)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(3)\n"
"   flds 148(%edx)\n"
"   fmuls 88(%esp)\n"
"   fxch %st(2)\n"
"   fstps 112(%esp)\n"
"   fstps 116(%esp)\n"
"   faddp %st,%st(1)\n"
"   flds 152(%edx)\n"
"   fmuls 92(%esp)\n"
"   flds 140(%edx)\n"
"   fmuls 36(%esp)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(2)\n"
"   flds 144(%edx)\n"
"   fmuls 28(%esp)\n"
"   fxch %st(2)\n"
"   fsubs 100(%esp)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(2)\n"
"   flds 148(%edx)\n"
"   fmuls 40(%esp)\n"
"   fxch %st(1)\n"
"   fstps 120(%esp)\n"
"   faddp %st,%st(1)\n"
"   flds 152(%edx)\n"
"   fmuls 48(%esp)\n"
"   flds 44(%esp)\n"
"   fsubs 52(%esp)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(2)\n"
"   flds 60(%esp)\n"
"   fsubs 56(%esp)\n"
"   fxch %st(1)\n"
"   fmuls 168(%edx)\n"
"   fxch %st(2)\n"
"   fsubs 108(%esp)\n"
"   fxch %st(1)\n"
"   fmuls 164(%edx)\n"
"   flds 72(%esp)\n"
"   fsubs 76(%esp)\n"
"   fxch %st(2)\n"
"   fstps 124(%esp)\n"
"   flds 64(%esp)\n"
"   fsubs 68(%esp)\n"
"   fxch %st(2)\n"
"   fmuls 160(%edx)\n"
"   fxch %st(2)\n"
"   fmuls 156(%edx)\n"
"   flds 96(%esp)\n"
"   fadds 120(%esp)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(3)\n"
"   flds 96(%esp)\n"
"   fadds 104(%esp)\n"
"   fxch %st(2)\n"
"   faddp %st,%st(3)\n"
"   fstps 104(%esp)\n"
"   fstps 96(%esp)\n"
"   flds 24(%esp)\n"
"   fsubs 32(%esp)\n"
"   fxch %st(2)\n"
"   faddp %st,%st(1)\n"
"   flds 20(%esp)\n"
"   fsubs 16(%esp)\n"
"   fxch %st(2)\n"
"   fmuls 168(%edx)\n"
"   fxch %st(1)\n"
"   fstps 128(%esp)\n"
"   flds 12(%esp)\n"
"   fsubs 8(%esp)\n"
"   fxch %st(2)\n"
"   fmuls 164(%edx)\n"
"   flds 4(%esp)\n"
"   fsubs 0(%esp)\n"
"   fxch %st(3)\n"
"   fmuls 156(%edx)\n"
"   fxch %st(3)\n"
"   fmuls 160(%edx)\n"
"   flds 128(%esp)\n"
"   fadds 120(%esp)\n"
"   fxch %st(4)\n"
"   faddp %st,%st(1)\n"
"   flds 112(%esp)\n"
"   fadds 104(%esp)\n"
"   fxch %st(2)\n"
"   faddp %st,%st(1)\n"
"   fxch %st(3)\n"
"   fstps 120(%esp)\n"
"   fstps 8(%edi)\n"
"   faddp %st,%st(1)\n"
"   flds 176(%edx)\n"
"   fmuls 84(%esp)\n"
"   flds 172(%edx)\n"
"   fmuls 80(%esp)\n"
"   fxch %st(2)\n"
"   fstps 132(%esp)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(1)\n"
"   flds 180(%edx)\n"
"   fmuls 88(%esp)\n"
"   flds 184(%edx)\n"
"   fmuls 92(%esp)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(2)\n"
"   flds 120(%esp)\n"
"   fadds 124(%esp)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(2)\n"
"   flds 184(%edx)\n"
"   fmuls 48(%esp)\n"
"   fxch %st(2)\n"
"   fadds 100(%esp)\n"
"   fxch %st(1)\n"
"   fstps 16(%edi)\n"
"   flds 176(%edx)\n"
"   fmuls 28(%esp)\n"
"   fxch %st(1)\n"
"   fstps 136(%esp)\n"
"   flds 172(%edx)\n"
"   fmuls 36(%esp)\n"
"   flds 180(%edx)\n"
"   fmuls 40(%esp)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(2)\n"
"   flds 128(%esp)\n"
"   fadds 136(%esp)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(2)\n"
"   flds 112(%esp)\n"
"   fadds 96(%esp)\n"
"   fxch %st(3)\n"
"   faddp %st,%st(2)\n"
"   fstps 112(%esp)\n"
"   fadds 108(%esp)\n"
"   fxch %st(1)\n"
"   fstps 4(%edi)\n"
"   flds 64(%esp)\n"
"   fsubs 68(%esp)\n"
"   fxch %st(1)\n"
"   fstps 128(%esp)\n"
"   fmuls 188(%edx)\n"
"   flds 72(%esp)\n"
"   fsubs 76(%esp)\n"
"   flds 60(%esp)\n"
"   fsubs 56(%esp)\n"
"   fxch %st(1)\n"
"   fmuls 192(%edx)\n"
"   flds 44(%esp)\n"
"   fsubs 52(%esp)\n"
"   fxch %st(3)\n"
"   faddp %st,%st(1)\n"
"   fxch %st(1)\n"
"   fmuls 196(%edx)\n"
"   fxch %st(2)\n"
"   fmuls 200(%edx)\n"
"   fxch %st(2)\n"
"   faddp %st,%st(1)\n"
"   flds 132(%esp)\n"
"   fadds 112(%esp)\n"
"   fxch %st(2)\n"
"   faddp %st,%st(1)\n"
"   flds 24(%esp)\n"
"   fsubs 32(%esp)\n"
"   fxch %st(2)\n"
"   fstps 24(%edi)\n"
"   fstps 140(%esp)\n"
"   fmuls 200(%edx)\n"
"   flds 12(%esp)\n"
"   fsubs 8(%esp)\n"
"   flds 4(%esp)\n"
"   fsubs 0(%esp)\n"
"   fxch %st(1)\n"
"   fmuls 188(%edx)\n"
"   fxch %st(1)\n"
"   fmuls 192(%edx)\n"
"   flds 20(%esp)\n"
"   fsubs 16(%esp)\n"
"   fxch %st(2)\n"
"   faddp %st,%st(1)\n"
"   fxch %st(1)\n"
"   fmuls 196(%edx)\n"
"   flds 140(%esp)\n"
"   fadds 136(%esp)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(2)\n"
"   flds 216(%edx)\n"
"   fmuls 92(%esp)\n"
"   fxch %st(3)\n"
"   faddp %st,%st(2)\n"
"   fstps 136(%esp)\n"
"   flds 208(%edx)\n"
"   fmuls 84(%esp)\n"
"   fxch %st(1)\n"
"   fstps 144(%esp)\n"
"   flds 204(%edx)\n"
"   fmuls 80(%esp)\n"
"   flds 212(%edx)\n"
"   fmuls 88(%esp)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(2)\n"
"   flds 128(%esp)\n"
"   fadds 136(%esp)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(2)\n"
"   flds 144(%esp)\n"
"   fadds 136(%esp)\n"
"   fxch %st(3)\n"
"   faddp %st,%st(2)\n"
"   fstps 32(%edi)\n"
"   fsubs 100(%esp)\n"
"   fxch %st(1)\n"
"   fstps 36(%edi)\n"
"   flds 204(%edx)\n"
"   fmuls 36(%esp)\n"
"   fxch %st(1)\n"
"   fstps 136(%esp)\n"
"   flds 208(%edx)\n"
"   fmuls 28(%esp)\n"
"   flds 212(%edx)\n"
"   fmuls 40(%esp)\n"
"   fxch %st(2)\n"
"   faddp %st,%st(1)\n"
"   flds 216(%edx)\n"
"   fmuls 48(%esp)\n"
"   fxch %st(2)\n"
"   faddp %st,%st(1)\n"
"   flds 140(%esp)\n"
"   fadds 136(%esp)\n"
"   fxch %st(2)\n"
"   faddp %st,%st(1)\n"
"   flds 44(%esp)\n"
"   fsubs 52(%esp)\n"
"   fxch %st(1)\n"
"   fsubs 108(%esp)\n"
"   fxch %st(2)\n"
"   fstps 52(%esp)\n"
"   fmuls 232(%edx)\n"
"   fxch %st(1)\n"
"   fstps 44(%esp)\n"
"   flds 64(%esp)\n"
"   fsubs 68(%esp)\n"
"   flds 72(%esp)\n"
"   fsubs 76(%esp)\n"
"   fxch %st(1)\n"
"   fmuls 220(%edx)\n"
"   flds 60(%esp)\n"
"   fsubs 56(%esp)\n"
"   fxch %st(2)\n"
"   fmuls 224(%edx)\n"
"   fxch %st(2)\n"
"   fmuls 228(%edx)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(2)\n"
"   flds 144(%esp)\n"
"   fadds 52(%esp)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(2)\n"
"   flds 128(%esp)\n"
"   fadds 112(%esp)\n"
"   fxch %st(3)\n"
"   faddp %st,%st(2)\n"
"   fstps 40(%edi)\n"
"   flds 24(%esp)\n"
"   fsubs 32(%esp)\n"
"   fxch %st(1)\n"
"   fstps 32(%esp)\n"
"   fmuls 232(%edx)\n"
"   fxch %st(1)\n"
"   fstps 28(%edi)\n"
"   flds 12(%esp)\n"
"   fsubs 8(%esp)\n"
"   flds 4(%esp)\n"
"   fsubs 0(%esp)\n"
"   fxch %st(1)\n"
"   fmuls 220(%edx)\n"
"   flds 20(%esp)\n"
"   fsubs 16(%esp)\n"
"   fxch %st(2)\n"
"   fmuls 224(%edx)\n"
"   fxch %st(2)\n"
"   fmuls 228(%edx)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(2)\n"
"   flds 32(%esp)\n"
"   fadds 136(%esp)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(2)\n"
"   flds 248(%edx)\n"
"   fmuls 92(%esp)\n"
"   fxch %st(3)\n"
"   faddp %st,%st(2)\n"
"   fstps 92(%esp)\n"
"   flds 240(%edx)\n"
"   fmuls 84(%esp)\n"
"   fxch %st(1)\n"
"   fstps 84(%esp)\n"
"   flds 236(%edx)\n"
"   fmuls 80(%esp)\n"
"   flds 244(%edx)\n"
"   fmuls 88(%esp)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(2)\n"
"   flds 92(%esp)\n"
"   fadds 44(%esp)\n"
"   fxch %st(1)\n"
"   faddp %st,%st(2)\n"
"   flds 104(%esp)\n"
"   fadds 124(%esp)\n"
"   fxch %st(3)\n"
"   faddp %st,%st(2)\n"
"   fstps 48(%edi)\n"
"   fadds 100(%esp)\n"
"   fxch %st(1)\n"
"   fstps 12(%edi)\n"
"   flds 236(%edx)\n"
"   fmuls 36(%esp)\n"
"   fxch %st(1)\n"
"   fstps 68(%edi)\n"
"   flds 240(%edx)\n"
"   fmuls 28(%esp)\n"
"   flds 244(%edx)\n"
"   fmuls 40(%esp)\n"
"   fxch %st(2)\n"
"   faddp %st,%st(1)\n"
"   flds 248(%edx)\n"
"   fmuls 48(%esp)\n"
"   fxch %st(2)\n"
"   faddp %st,%st(1)\n"
"   flds 32(%esp)\n"
"   fadds 68(%edi)\n"
"   fxch %st(2)\n"
"   faddp %st,%st(1)\n"
"   flds 116(%esp)\n"
"   fadds 96(%esp)\n"
"   fxch %st(1)\n"
"   fadds 108(%esp)\n"
"   fxch %st(2)\n"
"   fstps 108(%esp)\n"
"   fstps 0(%edi)\n"
"   fstps 96(%esp)\n"
"   flds 96(%esp)\n"
"   fadds 108(%esp)\n"
"   flds 68(%edi)\n"
"   fadds 96(%esp)\n"
"   flds 84(%esp)\n"
"   fadds 108(%esp)\n"
"   fxch %st(2)\n"
"   fstps 60(%edi)\n"
"   fstps 64(%edi)\n"
"   fstps 56(%edi)\n"
"   flds 132(%esp)\n"
"   fadds 120(%esp)\n"
"   flds 52(%esp)\n"
"   fadds 44(%esp)\n"
"   flds 84(%esp)\n"
"   fadds 92(%esp)\n"
"   fxch %st(2)\n"
"   fstps 20(%edi)\n"
"   fstps 44(%edi)\n"
"   fstps 52(%edi)\n"
"   addl $148,%esp\n"
"   popl %edi\n"
"   popl %esi\n"
"   ret\n"
"   .size mp3_dct18, .-mp3_dct18\n"
);
#else
static void host_dct9(const float *x, float *D, const float (*c9)[4])
{
    float s0 = x[0] + x[8], s1 = x[1] + x[7], s2 = x[2] + x[6], s3 = x[3] + x[5], m = x[4];
    float d0 = x[0] - x[8], d1 = x[1] - x[7], d2 = x[2] - x[6], d3 = x[3] - x[5];
    int i;
    D[0] = s0 + s1 + s2 + s3 + m;
    for (i = 2; i < 9; i += 2) D[i] = s0 * c9[i][0] + s1 * c9[i][1] + s2 * c9[i][2] + s3 * c9[i][3] + (i & 2 ? -m : m);
    for (i = 1; i < 9; i += 2) D[i] = d0 * c9[i][0] + d1 * c9[i][1] + d2 * c9[i][2] + d3 * c9[i][3];
}
void mp3_dct18(const float *X, float *u, const void *tabs)
{
    const __typeof__(s_l18) *T = tabs;
    float t[9], d[9], E[9], O[9], C[18];
    int k;
    for (k = 0; k < 9; k++) {
        float a = X[k] * T->d4a[k], b = X[17 - k] * T->d4a[17 - k];
        t[k] = a + b;
        d[k] = (a - b) * T->d4b[k];
    }
    host_dct9(t, E, T->c9);
    host_dct9(d, O, T->c9);
    for (k = 0; k < 8; k++) { C[2 * k] = E[k]; C[2 * k + 1] = O[k] + O[k + 1]; }
    C[16] = E[8]; C[17] = O[8];
    for (k = 0; k < 17; k++) u[k] = C[k] + C[k + 1];
    u[17] = C[17];
}
#endif

/* A subband's 18 new samples into S: z (or, z null, nothing) plus what
 * overlaps from before, and the second half of z kept for next time.  The
 * odd samples of odd subbands turned over (frequency inversion).  The first
 * channel into S puts its samples there, the second adds to them, so S
 * needs no clearing between granules. */
static inline __attribute__((always_inline)) void overlap_add(float (*S)[32], int sb, float *ov, const float *z, int first)
{
    int i;
    if (!z) {
        for (i = 0; i < 18; i += 2) {
            float a = ov[i], b = ov[i + 1];
            ov[i] = 0; ov[i + 1] = 0;
            if (sb & 1) b = -b;
            if (first) { S[i][sb] = a; S[i + 1][sb] = b; }
            else { S[i][sb] += a; S[i + 1][sb] += b; }
        }
        return;
    }
    for (i = 0; i < 18; i += 2) {
        float a = z[i] + ov[i], b = z[i + 1] + ov[i + 1];
        ov[i] = z[i + 18]; ov[i + 1] = z[i + 19];
        if (sb & 1) b = -b;
        if (first) { S[i][sb] = a; S[i + 1][sb] = b; }
        else { S[i][sb] += a; S[i + 1][sb] += b; }
    }
}

/* The same for a long block, from u (the DCT-IV, dct4_18) and the window
 * w, written for the Pentium's FPU:
 *
 *   mp3_ola_XY(u, w, wn, ov, s)      X: f (first into S) or a (adds),
 *                                    Y: e (even subband) or o (odd)
 *
 * z[i] = u[i + 9] w[i] below 9, -u[26 - i] w[i] up to 17; z[18 + i] =
 * -u[8 - i] w[18 + i] below 9, -u[i - 9] w[18 + i] after, by wn[i], the
 * window's second half turned over (the same product, to the bit).  S gets
 * z[i] + ov[i] (each z rounded to a float first, as the C version stores
 * it), turned over at odd i of odd subbands; ov[i] becomes z[18 + i]; s is
 * S's column, a sample every 128 bytes.  A minus sign on z[i] is a
 * subtraction (ov - r is -r + ov, the same sum).  Each sample's last steps
 * ride beside the next one's products, so no result is waited on. */
void mp3_ola_fe(const float *u, const float *w, const float *wn, float *ov, float *s);
void mp3_ola_fo(const float *u, const float *w, const float *wn, float *ov, float *s);
void mp3_ola_ae(const float *u, const float *w, const float *wn, float *ov, float *s);
void mp3_ola_ao(const float *u, const float *w, const float *wn, float *ov, float *s);
#if defined(__i386__)
__asm__(
/* sample i's products: z[i] rounded into the slot T(i), z[18 + i] into
 * ov[i], whose old value is left on the stack */
"   .macro OLA_ONE i\n"
"   .if \\i < 9\n"
"   flds (\\i+9)*4(%esi)\n"
"   fmuls \\i*4(%edi)\n"
"   flds (8-\\i)*4(%esi)\n"
"   .else\n"
"   flds (26-\\i)*4(%esi)\n"
"   fmuls \\i*4(%edi)\n"
"   flds (\\i-9)*4(%esi)\n"
"   .endif\n"
"   fmuls \\i*4(%edx)\n"
"   fxch %st(1)\n"
"   fstps (\\i&1)*4(%esp)\n"
"   flds \\i*4(%ebx)\n"
"   fxch %st(1)\n"
"   fstps \\i*4(%ebx)\n"
"   .endm\n"
/* sample i out: the old ov[i] on top, z[i] in T(i) */
"   .macro OLA_OUT i, first, odd\n"
"   .if \\i < 9\n"
"   fadds (\\i&1)*4(%esp)\n"
"   .else\n"
"   fsubs (\\i&1)*4(%esp)\n"
"   .endif\n"
"   .if \\odd && (\\i & 1)\n"
"   fchs\n"
"   .endif\n"
"   .if !\\first\n"
"   fadds \\i*128(%ecx)\n"
"   .endif\n"
"   fstps \\i*128(%ecx)\n"
"   .endm\n"
"   .macro OLA_FN name, first, odd\n"
"   .text\n"
"   .balign 16\n"
"   .globl \\name\n"
"   .type \\name, @function\n"
"\\name:\n"
"   pushl %ebx\n"
"   pushl %esi\n"
"   pushl %edi\n"
"   subl $8, %esp\n"
"   movl 24(%esp), %esi\n"
"   movl 28(%esp), %edi\n"
"   movl 32(%esp), %edx\n"
"   movl 36(%esp), %ebx\n"
"   movl 40(%esp), %ecx\n"
"   OLA_ONE 0\n"
"   .irp i, 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17\n"
"   OLA_ONE \\i\n"
"   fxch %st(1)\n"
"   OLA_OUT (\\i-1), \\first, \\odd\n"
"   .endr\n"
"   OLA_OUT 17, \\first, \\odd\n"
"   addl $8, %esp\n"
"   popl %edi\n"
"   popl %esi\n"
"   popl %ebx\n"
"   ret\n"
"   .size \\name, .-\\name\n"
"   .endm\n"
"   OLA_FN mp3_ola_fe, 1, 0\n"
"   OLA_FN mp3_ola_fo, 1, 1\n"
"   OLA_FN mp3_ola_ae, 0, 0\n"
"   OLA_FN mp3_ola_ao, 0, 1\n"
"   .purgem OLA_ONE\n"
"   .purgem OLA_OUT\n"
"   .purgem OLA_FN\n"
);
#else
static void host_ola(const float *u, const float *w, const float *wn, float *ov, float *s, int first, int odd)
{
    float z[36];
    int i;
    for (i = 0; i < 9; i++) z[i] = u[i + 9] * w[i];
    for (i = 9; i < 18; i++) z[i] = -u[26 - i] * w[i];
    for (i = 0; i < 9; i++) z[18 + i] = u[8 - i] * wn[i];
    for (i = 9; i < 18; i++) z[18 + i] = u[i - 9] * wn[i];
    for (i = 0; i < 18; i++) {
        float v = z[i] + ov[i];
        ov[i] = z[18 + i];
        if (odd && (i & 1)) v = -v;
        s[i * 32] = first ? v : s[i * 32] + v;
    }
}
void mp3_ola_fe(const float *u, const float *w, const float *wn, float *ov, float *s) { host_ola(u, w, wn, ov, s, 1, 0); }
void mp3_ola_fo(const float *u, const float *w, const float *wn, float *ov, float *s) { host_ola(u, w, wn, ov, s, 1, 1); }
void mp3_ola_ae(const float *u, const float *w, const float *wn, float *ov, float *s) { host_ola(u, w, wn, ov, s, 0, 0); }
void mp3_ola_ao(const float *u, const float *w, const float *wn, float *ov, float *s) { host_ola(u, w, wn, ov, s, 0, 1); }
#endif

/* Inverse MDCT, windowed and overlapped: 18 new time samples per subband,
 * into the subband buffer (mono: both channels added there). */
static void imdct(int g, int ch)
{
    Granule *G = &M.gr[g][ch];
    float *xr = M.xr[ch];
    int sb, i, k, w, nsb = M.half ? 16 : 32, first = ch == 0 || M.st;
    float (*S)[32] = M.st && ch ? M.sb2 : M.sb;   /* stereo: each its own; mono: added together */

    if (first)                           /* written a column at a time, all of it */
        for (i = 0; i < 18; i++) for (k = 0; k < nsb; k += 8) TOUCH(&S[i][k]);
    for (sb = 0; sb < nsb; sb++) {
        float z[36];
        const float *X = xr + 18 * sb;
        float *ov = M.overlap[ch][sb];
        if (sb >= M.sblim) {             /* silent: only what overlaps from before */
            if (first) overlap_add(S, sb, ov, 0, 1); else overlap_add(S, sb, ov, 0, 0);
            continue;
        }
        int bt = G->window_switching && G->mixed && sb < 2 ? 0 : G->block_type;
        if (bt == 2) {
            for (i = 0; i < 36; i++) z[i] = 0;
            for (w = 0; w < 3; w++)
                for (i = 0; i < 12; i++) {
                    float s = 0;
                    for (k = 0; k < 6; k++) s += X[w + 3 * k] * s_imdct_s[k][i];
                    z[6 * w + i + 6] += s * s_win[2][i];
                }
        } else {
            /* The 36-point inverse MDCT is an 18-point DCT-IV read out
             * from its middle, carried on past its ends by the DCT-IV's
             * own symmetries (as in mdct.c): z[i] is u[i + 9], then
             * -u[26 - i], then -u[i - 27] (mp3_ola_XY). */
            float u[18];
            mp3_dct18(X, u, &s_l18);
            (first ? (sb & 1 ? mp3_ola_fo : mp3_ola_fe) : (sb & 1 ? mp3_ola_ao : mp3_ola_ae))
                (u, s_win[bt], s_winn[bt], ov, &S[0][sb]);
            continue;
        }
        if (first) overlap_add(S, sb, ov, z, 1); else overlap_add(S, sb, ov, z, 0);
    }
}

/* Half rate: the lower 16 subbands -> every other sample.  Those samples
 * read only the even places of the history, which come from the even
 * results of the 32-point cosine transform; with the upper 16 inputs
 * nothing, those are a 16-point transform of the lower 16 (Lee's first
 * step, dct.c).  So a 16-point transform a slot, half the history kept
 * (32 a slot, w[m] = v[2m]), and the window read straight through. */
static struct {
    u8    cold[32];                      /* the page's first line: the cache set the stack guard has */
    float dh[16][16];                    /* each sample's 16 window taps, in the order read */
    float scale, round;                  /* the samples' scale; 1.5 x 2^23, dsp_round's */
} s_syn __attribute__((aligned(4096)));  /* at a page's start: in the cache's sets 1-33, never where
                                          * the stack's top is (the player's box starts it under a
                                          * page), nor the guard (a page's first line, in both builds) */
#define s_dh s_syn.dh

/* One slot of it, after the transform, written for the Pentium's FPU:
 *
 *   mp3_half_slot(Y, w, out, stride, s_dh)
 *
 * puts Y into the history at w (and again 512 on: w[m] = Y[8 + m] below 8,
 * nothing at 8, then -Y[24 - m] and -Y[m - 24]), then makes the 16 samples,
 * sample j the sum over i < 8 of w[j + 64i] d[2i] + w[j + 64i + 48] d[2i + 1]
 * (d = s_dh[j]), times scale, rounded (the float after it; both right after
 * s_dh) and held to 16 bits, every stride-th place of out.  Each sum is added up in exactly the C version's order,
 * in the FPU's 64-bit precision, so the samples are the same to the bit.
 * Two samples at once: their products and sums take turns, so each result
 * is ready (three cycles on) when it is wanted and every FXCH rides free
 * beside the instruction before it -- 12 cycles for 4 of the 256 products a
 * slot; and a pair's sums are scaled and rounded while the next pair's
 * first six products are made, so neither waits.  The history is moved as integers, the minus signs by the sign bit
 * (what FCHS does), two words a cycle. */
void mp3_half_slot(const float *Y, float *w, s16 *out, int stride, const float *dh);
#if defined(__i386__)
__asm__(
"   .text\n"
"   .balign 16\n"
"   .globl mp3_half_slot\n"
"   .type mp3_half_slot, @function\n"
/* the history: two words at a time, from Y[a] and Y[b] to w[j] and w[k] */
"   .macro HS_TWO j, a, k, b, neg\n"
"   movl \\a*4(%esi), %eax\n"
"   movl \\b*4(%esi), %edx\n"
"   .if \\neg\n"
"   xorl %ecx, %eax\n"
"   xorl %ecx, %edx\n"
"   .endif\n"
"   movl %eax, \\j*4(%edi)\n"
"   movl %edx, \\k*4(%edi)\n"
"   movl %eax, 2048+\\j*4(%edi)\n"
"   movl %edx, 2048+\\k*4(%edi)\n"
"   .endm\n"
/* a step of two sums: the four products of step i; the stack holds the last
 * step's second pair of products, then the two sums: x, y, s0, s1 */
"   .macro HS_FIRST i\n"                  /* p = w[j] d[2i] and q = w[j + 48] d[2i + 1]; s0 += p + q */
"   flds 256*\\i(%esi)\n"
"   fmuls 8*\\i(%edi)\n"
"   fxch %st(1)\n"
"   faddp %st, %st(2)\n"                  /* t1 = x + y: p, t1, s0, s1 */
"   flds 256*\\i+192(%esi)\n"
"   fmuls 8*\\i+4(%edi)\n"
"   fxch %st(2)\n"
"   faddp %st, %st(4)\n"                  /* s1 += t1: p, q, s0, s1 */
"   .endm\n"
"   .macro HS_SECOND i\n"                 /* r and u, sample j + 1's; t0 = p + q, s0 += t0 */
"   flds 256*\\i+4(%esi)\n"
"   fmuls 64+8*\\i(%edi)\n"
"   fxch %st(1)\n"
"   faddp %st, %st(2)\n"                  /* r, t0, s0, s1 */
"   flds 256*\\i+196(%esi)\n"
"   fmuls 68+8*\\i(%edi)\n"
"   fxch %st(2)\n"
"   faddp %st, %st(3)\n"                  /* r, u, s0, s1 */
"   .endm\n"
/* two samples out: the floats at (%esp) and 4(%esp), rounded already, held to 16 bits */
"   .macro HS_OUT2\n"
"   movl (%esp), %eax\n"
"   movl 4(%esp), %ecx\n"
"   subl $0x4B400000, %eax\n"
"   subl $0x4B400000, %ecx\n"
"   cmpl $32767, %eax\n"
"   jg 7f\n"
"   cmpl $-32768, %eax\n"
"   jl 8f\n"
"3: cmpl $32767, %ecx\n"
"   jg 5f\n"
"   cmpl $-32768, %ecx\n"
"   jl 6f\n"
"4: movw %ax, (%ebx)\n"
"   movw %cx, (%ebx,%ebp)\n"
"   leal (%ebx,%ebp,2), %ebx\n"
"   .subsection 1\n"                      /* the clipping, out of the way */
"7: movl $32767, %eax\n"
"   jmp 3b\n"
"8: movl $-32768, %eax\n"
"   jmp 3b\n"
"5: movl $32767, %ecx\n"
"   jmp 4b\n"
"6: movl $-32768, %ecx\n"
"   jmp 4b\n"
"   .previous\n"
"   .endm\n"
"mp3_half_slot:\n"
"   pushl %ebp\n"
"   pushl %ebx\n"
"   pushl %esi\n"
"   pushl %edi\n"
"   subl $8, %esp\n"                      /* two floats on their way out */
"   movl 28(%esp), %esi\n"                /* Y */
"   movl 32(%esp), %edi\n"                /* w */
"   movl $0x80000000, %ecx\n"
"   HS_TWO 0,8, 1,9, 0\n"
"   HS_TWO 2,10, 3,11, 0\n"
"   HS_TWO 4,12, 5,13, 0\n"
"   HS_TWO 6,14, 7,15, 0\n"
"   HS_TWO 9,15, 10,14, 1\n"
"   HS_TWO 11,13, 12,12, 1\n"
"   HS_TWO 13,11, 14,10, 1\n"
"   HS_TWO 15,9, 16,8, 1\n"
"   HS_TWO 17,7, 18,6, 1\n"
"   HS_TWO 19,5, 20,4, 1\n"
"   HS_TWO 21,3, 22,2, 1\n"
"   HS_TWO 23,1, 24,0, 1\n"
"   HS_TWO 25,1, 26,2, 1\n"
"   HS_TWO 27,3, 28,4, 1\n"
"   HS_TWO 29,5, 30,6, 1\n"
"   movl 7*4(%esi), %eax\n"
"   xorl %ecx, %eax\n"
"   movl $0, 8*4(%edi)\n"
"   movl %eax, 31*4(%edi)\n"
"   movl $0, 2048+8*4(%edi)\n"
"   movl %eax, 2048+31*4(%edi)\n"
"   movl %edi, %esi\n"                    /* w + j */
"   movl 36(%esp), %ebx\n"                /* out */
"   movl 40(%esp), %ebp\n"
"   addl %ebp, %ebp\n"                    /* stride, in bytes */
"   movl 44(%esp), %edi\n"                /* s_dh[j] */
"   leal 1024(%edi), %edx\n"              /* the end of s_dh: the scale, then the rounding number */
/* step 0: no sums yet; p + q is s0 */
"   flds (%esi)\n"
"   fmuls (%edi)\n"
"   flds 192(%esi)\n"
"   fmuls 4(%edi)\n"
"   flds 4(%esi)\n"
"   fmuls 64(%edi)\n"
"   fxch %st(1)\n"
"   faddp %st, %st(2)\n"                  /* r, s0 */
"   flds 196(%esi)\n"
"   fmuls 68(%edi)\n"                     /* u, r, s0 */
/* step 1: r + u is s1 */
"   flds 256(%esi)\n"
"   fmuls 8(%edi)\n"
"   fxch %st(2)\n"
"   faddp %st, %st(1)\n"                  /* s1, p, s0 */
"   fxch %st(2)\n"                        /* s0, p, s1 */
"   flds 256+192(%esi)\n"
"   fmuls 12(%edi)\n"
"   fxch %st(1)\n"
"   fxch %st(2)\n"                        /* p, q, s0, s1 */
"   leal 128(%edi), %eax\n"
"   cmpl %edx, %eax\n"                    /* equal: these two the last (the FPU's work leaves the flags be) */
"1:\n"
"   HS_SECOND 1\n"
"   HS_FIRST 2\n"
"   HS_SECOND 2\n"
"   HS_FIRST 3\n"
"   HS_SECOND 3\n"
"   HS_FIRST 4\n"
"   HS_SECOND 4\n"
"   HS_FIRST 5\n"
"   HS_SECOND 5\n"
"   HS_FIRST 6\n"
"   HS_SECOND 6\n"
"   HS_FIRST 7\n"
"   HS_SECOND 7\n"
"   je 2f\n"
/* the last r + u into s1, both sums scaled and rounded as dsp_round does,
 * while the next two samples' steps 0 and 1 (8 and 128 on) are made */
"   flds 8(%esi)\n"
"   fmuls 128(%edi)\n"                    /* p0, r, u, s0, s1 */
"   fxch %st(1)\n"
"   faddp %st, %st(2)\n"                  /* p0, t1, s0, s1 */
"   flds 200(%esi)\n"
"   fmuls 132(%edi)\n"                    /* q0, p0, t1, s0, s1 */
"   fxch %st(3)\n"
"   fmuls (%edx)\n"                       /* s0 x scale, p0, t1, q0, s1 */
"   fxch %st(2)\n"
"   faddp %st, %st(4)\n"                  /* p0, s0 x scale, q0, s1 */
"   flds 12(%esi)\n"
"   fmuls 192(%edi)\n"                    /* r0, p0, s0 x scale, q0, s1 */
"   fxch %st(2)\n"
"   fadds 4(%edx)\n"                      /* a, p0, r0, q0, s1 */
"   fxch %st(4)\n"
"   fmuls (%edx)\n"                       /* s1 x scale, p0, r0, q0, a */
"   fxch %st(1)\n"
"   faddp %st, %st(3)\n"                  /* s1 x scale, r0, s0', a */
"   flds 204(%esi)\n"
"   fmuls 196(%edi)\n"                    /* u0, s1 x scale, r0, s0', a */
"   fxch %st(4)\n"
"   fstps (%esp)\n"                       /* s1 x scale, r0, s0', u0 */
"   fadds 4(%edx)\n"                      /* b, r0, s0', u0 */
"   flds 264(%esi)\n"
"   fmuls 136(%edi)\n"                    /* p1, b, r0, s0', u0 */
"   fxch %st(2)\n"
"   faddp %st, %st(4)\n"                  /* b, p1, s0', s1' */
"   fstps 4(%esp)\n"                      /* p1, s0', s1' */
"   flds 456(%esi)\n"
"   fmuls 140(%edi)\n"
"   fxch %st(1)\n"                        /* p, q, s0, s1 */
"   addl $8, %esi\n"
"   addl $128, %edi\n"
"   HS_OUT2\n"
"   leal 128(%edi), %eax\n"
"   cmpl %edx, %eax\n"
"   jmp 1b\n"
/* the last two: their sums alone */
"2: faddp %st, %st(1)\n"                  /* t1, s0, s1 */
"   fxch %st(1)\n"
"   fmuls (%edx)\n"
"   fxch %st(1)\n"
"   faddp %st, %st(2)\n"                  /* s0 x scale, s1 */
"   fadds 4(%edx)\n"
"   fxch %st(1)\n"
"   fmuls (%edx)\n"
"   fxch %st(1)\n"
"   fstps (%esp)\n"
"   fadds 4(%edx)\n"
"   fstps 4(%esp)\n"
"   HS_OUT2\n"
"   addl $8, %esp\n"
"   popl %edi\n"
"   popl %esi\n"
"   popl %ebx\n"
"   popl %ebp\n"
"   ret\n"
"   .size mp3_half_slot, .-mp3_half_slot\n"
"   .purgem HS_TWO\n"
"   .purgem HS_FIRST\n"
"   .purgem HS_SECOND\n"
"   .purgem HS_OUT2\n"
);
#else
void mp3_half_slot(const float *Y, float *w, s16 *out, int stride, const float *dh)
{
    float scale = dh[256];                       /* right after the taps (s_syn) */
    int i, j, n = 0;
    for (j = 0; j < 8; j++) w[j] = Y[8 + j];
    w[8] = 0;
    for (j = 9; j < 24; j++) w[j] = -Y[24 - j];
    for (j = 24; j < 32; j++) w[j] = -Y[j - 24];
    for (j = 0; j < 32; j++) w[512 + j] = w[j];
    for (j = 0; j < 16; j++) {
        const float *a = w + j, *d = dh + 16 * j;
        float s = 0;
        int o;
        for (i = 0; i < 8; i++, a += 64, d += 2) s += a[0] * d[0] + a[48] * d[1];
        o = dsp_round(s * scale);
        out[n] = (s16)(o > 32767 ? 32767 : o < -32768 ? -32768 : o);
        n += stride;
    }
}
#endif

static void synth_half(int at, int side, float (*sbs)[32], float *hist, int *voff, int stride, float scale)
{
    static int ready;
    int slot, i, j;
    s_syn.scale = scale;
    if (!ready) {
        for (j = 0; j < 16; j++)
            for (i = 0; i < 8; i++) { s_dh[j][2 * i] = SYNTH_D[2 * j + 64 * i]; s_dh[j][2 * i + 1] = SYNTH_D[2 * j + 32 + 64 * i]; }
        s_syn.round = 12582912.0f;
        ready = 1;
    }
    for (slot = 0; slot < 18; slot++) {
        float *Y = sbs[slot];            /* in place: the subband samples are made again each granule */
        dsp_dct2(Y, 16);                 /* Y[j]: the 32-point transform's X[2j] */
        *voff = (*voff - 32) & 511;
        /* the history's new lines (both copies; on lines, as M is): read
         * in the next slots anyway.  Not the samples': the card's stage
         * reads them too late to find them, so a line read in for them
         * (66 cycles) costs more than their writes going out alone (7) */
        s16 *o = dest(at + slot * 16 * stride, 16 * stride) + side;
        {
            const float *w = hist + *voff;
            TOUCH(w); TOUCH(w + 8); TOUCH(w + 16); TOUCH(w + 24);
            TOUCH(w + 512); TOUCH(w + 520); TOUCH(w + 528); TOUCH(w + 536);
        }
        /* v[2m] = X[16 + 2m], -X[48 - 2m], -X[2m - 48], twice over (as below) */
        mp3_half_slot(Y, hist + *voff, o, stride, s_dh[0]);
    }
}

/* The polyphase synthesis: 32 subband samples -> 32 samples, or with half
 * set, the lower 16 -> 16 samples (every other one). */
static void synth_one(int at, int side, float (*sbs)[32], float *hist, int *voff, int stride, int sum_of)
{
    int slot, i, k, nsb = M.half ? 16 : 32, step = M.half ? 2 : 1, n = 0;
    float scale = 32768.0f * AUDIO_HEADROOM / (float)sum_of;
    s16 *out;
    if (M.half) { synth_half(at, side, sbs, hist, voff, stride, scale); return; }
    out = dest(at, 576 * stride) + side;
    for (slot = 0; slot < 18; slot++) {
        float *v, X[32];
        const float *S = sbs[slot];
        *voff = (*voff - 64) & 1023;
        v = hist + *voff;
        /* The matrixing -- 64 sums over k of cos((16 + i)(2k + 1) pi/64) S[k]
         * -- is one 32-point cosine transform X laid out by its symmetries:
         * v[i] is X[16 + i] below 16, nothing at 16, -X[48 - i] up to 47 and
         * -X[i - 48] after.  80 multiplications instead of 2048. */
        for (k = 0; k < nsb; k++) X[k] = S[k];
        for (; k < 32; k++) X[k] = 0;
        dsp_dct2(X, 32);
        for (i = 0; i < 16; i++) v[i] = X[16 + i];
        v[16] = 0;
        for (i = 17; i < 48; i++) v[i] = -X[48 - i];
        for (i = 48; i < 64; i++) v[i] = -X[i - 48];
        /* The history is kept twice over, so the window below reads it in
         * one straight run from voff, with no wrapping round. */
        for (i = 0; i < 64; i++) hist[*voff + 1024 + i] = v[i];
        for (k = 0; k < 32; k += step) {
            const float *a = hist + *voff + k, *d = SYNTH_D + k;
            float s = 0;
            int o;
            for (i = 0; i < 8; i++, a += 128, d += 64) s += a[0] * d[0] + a[96] * d[32];
            o = dsp_round(s * scale);
            out[n] = (s16)(o > 32767 ? 32767 : o < -32768 ? -32768 : o);
            n += stride;
        }
    }
}

/* Mono: both channels were added into sb, and are synthesised once (the
 * economy).  Stereo: each side its own, left and right by turns in out. */
static void synth(int at)                /* the granule whose first sample is this frame's at-th */
{
    if (!M.st) { synth_one(at, 0, M.sb, M.v, &M.voff, 1, M.nch); return; }
    synth_one(at, 0, M.sb, M.v, &M.voff, 2, 1);
    synth_one(at, 1, M.sb2, M.v2, &M.voff2, 2, 1);
}

/* ---- layer II ------------------------------------------------------------------------
 * No Huffman codes and no transform: each subband (up to 30 of the 32) is
 * given a few bits a sample by its "allocation", read first, then scale
 * factors for each third of the frame, then twelve groups of three samples
 * a subband, which go straight into the synthesis.  Which allocations a
 * subband may have depends on the subband and on one of five tables,
 * chosen by the rate and the bitrate a channel (ISO 11172-3 tables B.2a-d,
 * and 13818-3's for the lower rates).  Above `bound', joint stereo sends
 * one set of samples for both channels, each with its own scale factors. */
typedef struct { u8 nbal, q[15]; } L2Class;    /* bits in the allocation; the quantisations it picks */
static const L2Class L2C[8] = {
    { 4, { 0,2,4,5,6,7,8,9,10,11,12,13,14,15,16 } },   /* MPEG-1, the lowest subbands */
    { 4, { 0,1,2,3,4,5,6,7,8,9,10,11,12,13,16 } },
    { 3, { 0,1,2,3,4,5,16 } },
    { 2, { 0,1,16 } },
    { 4, { 0,1,3,4,5,6,7,8,9,10,11,12,13,14,15 } },   /* MPEG-1 at low bitrates */
    { 3, { 0,1,3,4,5,6,7 } },
    { 4, { 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14 } },    /* the lower rates (MPEG-2) */
    { 2, { 0,1,3 } },
};
static const u8 L2_TABLE[5][30] = {      /* each subband's class, by table */
    { 0,0,0,1,1,1,1,1,1,1,1,2,2,2,2,2,2,2,2,2,2,2,2,3,3,3,3 },
    { 0,0,0,1,1,1,1,1,1,1,1,2,2,2,2,2,2,2,2,2,2,2,2,3,3,3,3,3,3,3 },
    { 4,4,5,5,5,5,5,5 },
    { 4,4,5,5,5,5,5,5,5,5,5,5 },
    { 6,6,6,6,5,5,5,5,5,5,5,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7 },
};
static const u8  L2_LIMIT[5] = { 27, 30, 8, 12, 30 };
static const u16 L2_LEVELS[17] = { 3,5,7,9,15,31,63,127,255,511,1023,2047,4095,8191,16383,32767,65535 };
static const u8  L2_BITS[17] = { 5,7,3,10,4,5,6,7,8,9,10,11,12,13,14,15,16 };   /* 3, 5 and 9 come three to a code */

/* Three samples of a subband, as fractions of its scale: (2v - (levels-1)) / levels. */
static void l2_samples(int q, float f[3])
{
    int lev = L2_LEVELS[q], k;
    float inv = 1.0f / (float)lev;
    if (q == 0 || q == 1 || q == 3) {
        u32 c = getbits(L2_BITS[q]);
        for (k = 0; k < 3; k++) { int v = (int)(c % (u32)lev); c /= (u32)lev; f[k] = (float)(2 * v - (lev - 1)) * inv; }
    } else
        for (k = 0; k < 3; k++) f[k] = (float)(2 * (int)getbits(L2_BITS[q]) - (lev - 1)) * inv;
}

static int layer2(const u8 *frame, int len)
{
    static u8 alloc[2][32], scfsi[2][32], sfi[2][32][3];
    static u8 p[1729 + 4];                   /* the frame, with the four zero bytes the bit reader looks past */
    int t, lim, bound, ch, sb, gr, nch = M.nch, nsb = M.half ? 16 : 32;

    if (M.lsf) t = 4;
    else {
        int per = M.kbps / nch, rate = RATES[0][M.sr_index];
        t = per <= 48 ? (rate == 32000 ? 3 : 2) : per <= 80 ? 0 : rate == 48000 ? 0 : 1;
    }
    if (len > 1729) return 2;
    for (sb = 0; sb < len; sb++) p[sb] = frame[sb];
    p[len] = p[len + 1] = p[len + 2] = p[len + 3] = 0;
    lim = L2_LIMIT[t];
    bound = nch == 2 && M.mode == 1 ? 4 + M.mode_ext * 4 : lim;
    if (bound > lim) bound = lim;
    M.bits = p;
    M.bitpos = (u32)(4 + (M.crc ? 2 : 0)) * 8;
    M.bitend = (u32)len * 8;

    for (sb = 0; sb < lim; sb++) {
        int nb = L2C[L2_TABLE[t][sb]].nbal;
        if (sb < bound) for (ch = 0; ch < nch; ch++) alloc[ch][sb] = (u8)getbits(nb);
        else alloc[0][sb] = alloc[1][sb] = (u8)getbits(nb);
    }
    for (sb = 0; sb < lim; sb++)
        for (ch = 0; ch < nch; ch++) if (alloc[ch][sb]) scfsi[ch][sb] = (u8)getbits(2);
    for (sb = 0; sb < lim; sb++)
        for (ch = 0; ch < nch; ch++) {
            u8 *f = sfi[ch][sb];
            if (!alloc[ch][sb]) continue;
            switch (scfsi[ch][sb]) {
            case 0: f[0] = (u8)getbits(6); f[1] = (u8)getbits(6); f[2] = (u8)getbits(6); break;
            case 1: f[0] = f[1] = (u8)getbits(6); f[2] = (u8)getbits(6); break;
            case 2: f[0] = f[1] = f[2] = (u8)getbits(6); break;
            default: f[0] = (u8)getbits(6); f[1] = f[2] = (u8)getbits(6); break;
            }
        }

    M.st = 0;
    {   /* its samples are added up in sb, from nothing (an mp3 frame leaves it full) */
        int i, j;
        for (i = 0; i < 18; i++) for (j = 0; j < 32; j++) M.sb[i][j] = 0;
    }
    for (gr = 0; gr < 12; gr++) {
        int part = gr >> 2, slot = (gr % 6) * 3, k;
        for (sb = 0; sb < lim; sb++) {
            const L2Class *c = &L2C[L2_TABLE[t][sb]];
            float f[3];
            for (ch = 0; ch < nch; ch++) {
                float sc;
                if (!alloc[ch][sb]) continue;
                if (ch == 0 || sb < bound) l2_samples(c->q[alloc[ch][sb] - 1], f);   /* above bound: the same samples */
                if (sb >= nsb) continue;         /* read, but above what half rate keeps */
                sc = s_sf2[sfi[ch][sb][part] & 63];
                for (k = 0; k < 3; k++) M.sb[slot + k][sb] += f[k] * sc;
            }
        }
        if (gr % 6 == 5) {
            int i, j;
            synth((gr / 6) * (M.half ? 288 : 576));
            for (i = 0; i < 18; i++) for (j = 0; j < 32; j++) M.sb[i][j] = 0;
        }
    }
    M.out_n = 2 * (M.half ? 288 : 576);
    M.out_st = 0;                        /* layer II stays mono */
    M.out_at = 0;
    return 1;
}

/* ---- a frame ---------------------------------------------------------------------- */
static int skip_id3(AudioIn *in)
{
    const u8 *b = in->buf + in->pos;
    u32 size;
    if (in->len - in->pos < 10) return in->done ? 0 : AUDIO_MORE;
    if (!(b[0] == 'I' && b[1] == 'D' && b[2] == '3')) return 0;
    size = ((u32)(b[6] & 127) << 21) | ((u32)(b[7] & 127) << 14) | ((u32)(b[8] & 127) << 7) | (b[9] & 127);
    size += 10 + ((b[5] & 0x10) ? 10 : 0);
    if (in->len - in->pos < size) {
        if (in->done) { in->pos = in->len; return 0; }
        return AUDIO_MORE;
    }
    in->pos += size;
    return 1;
}

/* Find the next frame that looks real -- and, when the bytes are there, is
 * followed by another of the same kind. */
static int sync(AudioIn *in)
{
    for (;;) {
        int ver, sri, nch, kbps, len, v2, s2, n2, k2;
        const u8 *p;
        if (in->pos >= in->len || in->len - in->pos < 4) return in->done ? AUDIO_END : AUDIO_MORE;
        p = in->buf + in->pos;
        if (p[0] == 'I' && p[1] == 'D' && p[2] == '3') {
            int r = skip_id3(in);
            if (r == AUDIO_MORE) return r;
            if (r || in->buf + in->pos != p) continue;      /* past it, or a tag that ran off the end */
        }
        len = header(p, &ver, &sri, &nch, &kbps);
        if (len >= 21) {
            if (in->len - in->pos >= (u32)len + 4) {
                int lay = s_lay;
                if (header(p + len, &v2, &s2, &n2, &k2) && v2 == ver && s2 == sri && s_lay == lay) { s_lay = lay; return len; }
                s_lay = lay;
            } else if (in->done || M.frame_len) {
                return len;                                 /* the last, or known */
            } else
                return AUDIO_MORE;
        }
        in->pos++;
    }
}

static int frame(AudioIn *in)
{
    int len = sync(in), ver, sri, nch, kbps, si, g, ch, ng, avail;
    const u8 *p;
    u32 start;

    M.cut = 0;
    if (len <= 0) return len;
    if (in->len - in->pos < (u32)len) return in->done ? AUDIO_END : AUDIO_MORE;
    p = in->buf + in->pos;
    header(p, &ver, &sri, &nch, &kbps);
    M.ver = ver; M.lsf = ver != 0; M.sr_index = sri; M.nch = nch; M.kbps = kbps;
    M.mode = (p[3] >> 6) & 3; M.mode_ext = (p[3] >> 4) & 3;
    M.crc = !(p[1] & 1);
    M.frame_len = len;
    if (s_lay == 2) { in->pos += (u32)len; return layer2(p, len); }
    si = M.lsf ? (nch == 1 ? 9 : 17) : (nch == 1 ? 17 : 32);
    if (4 + (M.crc ? 2 : 0) + si > len) { in->pos += (u32)len; return 2; }   /* skipped */
    side_info(p + 4 + (M.crc ? 2 : 0), si);

    /* The main data: this frame's, after what earlier frames left in the
     * reservoir; where it starts is main_begin bytes back. */
    avail = M.res_len;
    {
        int body = len - 4 - (M.crc ? 2 : 0) - si, k;
        const u8 *b = p + 4 + (M.crc ? 2 : 0) + si;
        if (M.res_len + body > (int)sizeof M.res - 4) {   /* the 4 after it: zeros, never over res_len */
            int keep = 512;
            for (k = 0; k < keep; k++) M.res[k] = M.res[M.res_len - keep + k];
            M.res_len = keep;
            avail = keep;
        }
        touch(M.res + M.res_len, body);  /* read by Huffman from here on */
        memcpy(M.res + M.res_len, b, (u32)body);
        M.res_len += body;
        for (k = 0; k < 4; k++) M.res[M.res_len + k] = 0;
    }
    in->pos += (u32)len;
    ng = M.lsf ? 1 : 2;
    if (M.main_begin > avail) {                     /* the start of a stream */
        M.out_n = ng * (M.half ? 288 : 576);
        for (g = 0; g < M.out_n; g++) M.out[g] = 0;
        M.out_at = 0;
        return 1;
    }
    M.st = M.want_st && M.nch == 2;      /* stereo decoded only when asked, and there are two */
    /* Straight to the caller as far as it has room (not a mono frame it
     * wants on both sides): whole slots at half rate, whole granules else;
     * no copy after. */
    if (M.dst && (M.st || !M.want_st)) {
        int tot = ng * (M.half ? 288 : 576) * (M.st ? 2 : 1), unit = (M.half ? 16 : 576) * (M.st ? 2 : 1);
        M.cut = M.room < tot ? M.room : tot;
        M.cut -= M.cut % unit;
    }
    M.bits = M.res;
    M.bitend = (u32)M.res_len * 8;
    start = (u32)(avail - M.main_begin) * 8;
    M.bitpos = start;
    for (g = 0; g < ng; g++) {
        STAGE_AT(t0);
        M.xtop = M.half ? XR_HALF : 576;
        for (ch = 0; ch < M.nch; ch++)
            if (M.gr[g][ch].window_switching && M.gr[g][ch].block_type == 2) M.xtop = 576;
        for (ch = 0; ch < M.nch; ch++) {
            u32 part_start = M.bitpos;
            if (M.lsf) scalefactors2(ch); else scalefactors1(g, ch);
            /* Huffman's whole numbers go into the channel's own lines and
             * are requantized there, each read before it is written: no
             * array of their own to come in from memory every granule */
            Line *is = (Line *)M.xr[ch];
            huffman(g, ch, part_start + (u32)M.gr[g][ch].part23, is);
            requantize(g, ch, is);
        }
        /* Above the last line with anything in it, in every channel, the
         * spectrum is silent, and so are those subbands after the
         * transform: they need none (but one, which the alias reduction
         * reaches into).  Short blocks move lines about, so not then. */
        {
            int nzmax = 0, shortb = 0, nsb = M.half ? 16 : 32;
            for (ch = 0; ch < M.nch; ch++) {
                if (M.nz[ch] > nzmax) nzmax = M.nz[ch];
                if (M.gr[g][ch].window_switching && M.gr[g][ch].block_type == 2) shortb = 1;
            }
            M.aalim = shortb ? 32 : (nzmax + 17) / 18 + 1;
            M.sblim = M.aalim > nsb ? nsb : M.aalim;
            if (shortb) M.nz[0] = M.nz[1] = 576;
            else M.nz[0] = M.nz[1] = nzmax;
        }
        /* Mid/side back to left/right -- for mono, only their sum counts. */
        if (M.nch == 2 && M.mode == 1 && (M.mode_ext & 2)) {
            mp3_midside(M.xr[0], M.nz[0] < M.xtop ? M.nz[0] : M.xtop);
        }
        STAGE_ADD(0, t0);
        {
            STAGE_AT(t1);
            for (ch = 0; ch < M.nch; ch++) {
                reorder(g, ch);
                antialias(g, ch);
                imdct(g, ch);
            }
            STAGE_ADD(1, t1);
        }
        {
            STAGE_AT(t2);
#ifdef FLOPOS_AB
            /* once in 64 granules: the synthesis run twice more first, from
             * the same place (it writes the same history again), the last
             * runs with its data still in the cache: the cost hot.  Each
             * run starts from copies of the subband samples (transformed
             * in place) and of the history (a granule's 18 slots go round
             * more than its 16, so a run overwrites what the next would
             * read: before, every 64th granule came out wrong in test
             * builds). */
            static int every;
            static float keep[2][18][32], keepv[2][2048];
            int vo = M.voff, vo2 = M.voff2, r, i, j;
            if (!(++every & 63)) {
                unsigned int best = ~0u;
                for (i = 0; i < 18; i++) for (j = 0; j < 32; j++) { keep[0][i][j] = M.sb[i][j]; keep[1][i][j] = M.sb2[i][j]; }
                for (i = 0; i < 2048; i++) { keepv[0][i] = M.v[i]; keepv[1][i] = M.v2[i]; }
                for (r = 0; r < 3; r++) {
                    unsigned int h0;
                    M.voff = vo; M.voff2 = vo2;
                    for (i = 0; i < 18; i++) for (j = 0; j < 32; j++) { M.sb[i][j] = keep[0][i][j]; M.sb2[i][j] = keep[1][i][j]; }
                    for (i = 0; i < 2048; i++) { M.v[i] = keepv[0][i]; M.v2[i] = keepv[1][i]; }
                    h0 = cyc();
                    synth(g * (M.half ? 288 : 576) * (M.st ? 2 : 1));
                    h0 = cyc() - h0;
                    if (r && h0 < best) best = h0;
                }
                M.voff = vo; M.voff2 = vo2;
                for (i = 0; i < 18; i++) for (j = 0; j < 32; j++) { M.sb[i][j] = keep[0][i][j]; M.sb2[i][j] = keep[1][i][j]; }
                for (i = 0; i < 2048; i++) { M.v[i] = keepv[0][i]; M.v2[i] = keepv[1][i]; }
                g_mp3cyc[4] += best; g_mp3cyc[5]++;
                t2 = cyc();
            }
#endif
            synth(g * (M.half ? 288 : 576) * (M.st ? 2 : 1));
            STAGE_ADD(2, t2);
#ifdef FLOPOS_AB
            g_mp3cyc[3]++;
#endif
        }
    }
    M.out_n = ng * (M.half ? 288 : 576) * (M.st ? 2 : 1);
    M.out_st = M.st;
    M.out_at = M.cut;                    /* the samples before it went straight to the caller */
    return 1;
}

static int mp3_decode(Decoder *d, AudioIn *in, s16 *out, int max)
{
    int n = 0;
    M.want_st = d->stereo;
    if (d->stereo) max &= ~1;            /* stereo: whole pairs */
    while (n < max) {
        if (M.out_at < M.out_n) {
            if (!d->stereo || M.out_st) {
                int k = M.out_n - M.out_at;
                const s16 *s = M.out + M.out_at;
                s16 *o = out + n;
                if (k > max - n) k = max - n;
                touch(o, 2 * k);         /* written whole: the caller's lines read in */
                M.out_at += k; n += k;
                if (!(((u32)o ^ (u32)s) & 2)) {          /* two at a time, once both are on four bytes */
                    typedef u32 __attribute__((may_alias)) two16;
                    if (k && ((u32)o & 2)) { *o++ = *s++; k--; }
                    for (; k >= 2; k -= 2, o += 2, s += 2) *(two16 *)o = *(const two16 *)s;
                }
                while (k--) *o++ = *s++;
            } else                       /* a mono frame, in stereo: on both sides */
                while (n < max && M.out_at < M.out_n) { out[n++] = M.out[M.out_at]; out[n++] = M.out[M.out_at++]; }
            continue;
        }
        {
            int r;
            M.dst = out + n; M.room = max - n;
            r = frame(in);
            M.dst = 0;
            if (r == AUDIO_MORE || r == AUDIO_END) return n ? n : r;
            if (r < 0) return n ? n : AUDIO_BAD;
            n += M.cut;                  /* made where they belong */
            M.cut = 0;
        }
    }
    return n;
}

int mp3_open(AudioIn *in, Decoder *d)
{
    int r, ver, sri, nch, kbps;
    u32 keep = in->pos;
    tables();
    M.frame_len = 0;                     /* (sync: no frame known yet) */
    in->pos = hunt_at(in, 1);            /* what an earlier try searched, not again */
    r = sync(in);
    if (r <= 0) {
        if (r != AUDIO_MORE) return 0;
        hunt_keep(in, 1, keep, in->pos);
        in->pos = keep;
        return AUDIO_MORE;
    }
    {   /* found: all else afresh (not on every try: it is big) */
        int i;
        for (i = 0; i < (int)sizeof M; i++) ((u8 *)&M)[i] = 0;
    }
    header(in->buf + in->pos, &ver, &sri, &nch, &kbps);
    M.half = RATES[ver][sri] >= 32000;
    d->kind = s_lay == 2 ? "MP2" : "MP3";
    d->rate = RATES[ver][sri] / (M.half ? 2 : 1);
    d->channels = nch;
    d->kbps = kbps;
    d->decode = mp3_decode;
    d->can_stereo = nch == 2;
    {   /* the first frame may be a silent one that counts the rest: "Xing"
         * (VBR) or "Info" (CBR) after the side info, its frames if flag 1
         * says so; or Fraunhofer's "VBRI" 32 bytes in, its frames at +14 */
        const u8 *p = in->buf + in->pos;
        u32 a = in->len - in->pos, i, frames = 0;
        for (i = 4; i + 12 <= a && i <= 36 && !frames; i++) {
            const u8 *x = p + i;
            if (((x[0] == 'X' && x[1] == 'i' && x[2] == 'n' && x[3] == 'g') || (x[0] == 'I' && x[1] == 'n' && x[2] == 'f' && x[3] == 'o')) && (x[7] & 1))
                frames = (u32)x[8] << 24 | (u32)x[9] << 16 | (u32)x[10] << 8 | x[11];
            else if (i == 36 && i + 18 <= a && x[0] == 'V' && x[1] == 'B' && x[2] == 'R' && x[3] == 'I')
                frames = (u32)x[14] << 24 | (u32)x[15] << 16 | (u32)x[16] << 8 | x[17];
        }
        if (frames) d->len_ms = (u32)((double)frames * (s_lay == 2 || !ver ? 1152.0 : 576.0) * 1000.0 / (double)RATES[ver][sri]);
    }
    return 1;
}
