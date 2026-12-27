/* ===========================================================================
 * player.c -- the music player, at home in its box.
 *
 * The timer starts pl_main every few milliseconds.  Each turn it takes the
 * kernel's newest order, keeps the music going -- asks for the next blocks
 * of the disc, turns those that have come into what the card plays, hands
 * them over -- says how it is going in the mail page, and stops.  Its
 * variables stay as they were between turns.
 *
 * From the disc to the card: the disc has 44,100 samples a second, 16 bits.
 * A card that takes 16 bits (the 430CDT's ESS 688) plays about 44,200 of
 * them: each is the weighted sum of the 24 disc samples around it
 * (gen/fir.h, s_fir_wide), which finds the sound between two of them.  An
 * 8-bit card plays about 22,700: the same with a filter that keeps only
 * what the slower rate can carry (s_fir), else it folds back down as a
 * whine; then each is rounded to 8 bits with a little noise added first
 * (dither), which turns the grain of so few steps into an even, quiet
 * hiss, pushed a little towards the high end where the ear minds it less.
 *
 * Files: the decoders browzer uses (src/apps/lib/audio), here in the box,
 * read the file's bytes in PL_DATA -- all of it, put there by the kernel,
 * or for a CD a window of it, read ahead as it plays -- and the card's
 * rate is reached as browzer reaches it.  A folder on a CD plays one file
 * after another without a gap.  A jump guesses the place in the bytes
 * from the time (the decoders find their footing where they land); a
 * pause keeps what the card had not yet played, and plays it again first.
 * ===========================================================================
 */
#include "player.h"
#include "gen/fir.h"
#include "decode.h"
#include "tracker.h"


extern char _pl_ro_end[], _pl_image_end[], _pl_bss_end[];
void pl_main(void);

u32 __stack_chk_guard;                   /* set by the kernel before any code runs */

__attribute__((section(".plhdr"), used))
const PlHeader pl_header = {
    { 'F', 'L', 'O', 'P', 'P', 'L', 'A', 'Y' },
    PL_VERSION, PL_BASE,
    (unsigned)_pl_ro_end, (unsigned)_pl_image_end, (unsigned)_pl_bss_end,
    (unsigned)pl_main, (unsigned)&__stack_chk_guard
};

void __stack_chk_fail(void)
{
    __asm__ __volatile__("ud2" :: "a"(0x4B415453u));   /* STACK_SMASHED */
    for (;;) { }
}

void *memset(void *d, int c, __SIZE_TYPE__ n) { u8 *p = d; while (n--) *p++ = (u8)c; return d; }
void *memcpy(void *d, const void *s, __SIZE_TYPE__ n)   /* four bytes at a time: the Pentium's string copy */
{
    void *to = d;
    u32 words = n >> 2, rest = n & 3;
    __asm__ __volatile__("cld; rep movsl; movl %3, %%ecx; rep movsb"
                         : "+D"(d), "+S"(s), "+c"(words) : "g"(rest) : "memory");
    return to;
}
void *memmove(void *d, const void *s, __SIZE_TYPE__ n)
{
    u8 *p = d; const u8 *q = s;
    if (p <= q) return memcpy(d, s, n);              /* forwards is safe */
    p += n; q += n; while (n--) *--p = *--q;
    return d;
}

static u32 ask(u32 n, u32 b, u32 c, u32 d)
{
    u32 r;
    __asm__ __volatile__("int $0x80" : "=a"(r) : "a"(n), "b"(b), "c"(c), "d"(d) : "memory");
    return r;
}

#define M ((PlMail *)PL_MAIL)

static void copy_why(const char *t)
{
    int i;
    for (i = 0; t[i] && i < 63; i++) M->why[i] = t[i];
    M->why[i] = 0;
}

/* ---- the state --------------------------------------------------------- */
#define CHUNK   16                       /* blocks asked for at once        */
#define BLOCK   2352
#define FRAMES  588                      /* a block's frames: left and right */
#define HIST    32                       /* frames kept from before, for the filter */

static int  s_mode;                      /* 0 stopped; 1 read and played here; 2 the drive plays it; 3 files */
static int  s_paused;
static u32  s_n;                         /* tracks */
static u8   s_num[PL_TRACKS];
static u32  s_lba[PL_TRACKS], s_len[PL_TRACKS];
static int  s_cur, s_next;               /* the one heard; the one being read */
static u32  s_cur_from, s_next_from;     /* frames played when each began */
static u32  s_cur_skip;                  /* blocks of the heard one before what was played */
static u32  s_at, s_end;                 /* the next block to ask for; the end of s_next */
static int  s_asked;                     /* blocks on their way */
static int  s_stale;                     /* and no longer wanted (a jump, a pause) */
static u32  s_made;                      /* frames handed to the card */
static u32  s_rate, s_two, s_wide;       /* the card: its rate; stereo; 16 bits */
static u32 bpf(void) { return (s_two ? 2u : 1u) << s_wide; }   /* bytes a frame */
/* A card in 16 bits stereo within half a percent of the music's own rate
 * takes the music's samples as they are: the ESS 688 plays 44,194 a
 * second, a fifth of a percent fast (4 cents, which no ear catches), and
 * the processor does nothing but copy.  A filter to find the samples in
 * between cost the 430CDT a third of its time. */
static int near(u32 r) { return s_wide && s_two && r && (s_rate > r ? s_rate - r : r - s_rate) * 200u < r; }
static int  s_pass;                      /* the disc's samples straight to the card */
/* How long the card's own loop takes to play out, and a little more. */
static u32 loop_ms(void) { return s_rate ? AUDIO_LOOP * 1000u / (s_rate * bpf()) + 150 : 1600; }
static u32  s_pos, s_step;               /* where the next sample played is, 16.16, in s_in's frames */
static u32  s_t0, s_held;                /* the drive playing: since when; ms before that */
static u32  s_dry_at;                    /* all read: when the card's queue was last seen with music */
static u32  s_noise = 0x12345678u;
static float s_el, s_er;                 /* the rounding's last error, each side */
static int  s_play_owed;                 /* the drive's order still to be sent */
static u32  s_owed_lba, s_owed_n;

static s16  s_in[(HIST + CHUNK * FRAMES) * 2];   /* history, then the blocks just come */
static u8   s_out[CHUNK * FRAMES * 4 + 512];  /* in 16 bits stereo, as many frames as came and a few more (44,194) */

static u32 now(void) { return ask(PX_MS, 0, 0, 0); }
#ifdef FLOPOS_AB
static u32 s_tdec;                       /* test builds: when the decoding began */
static inline u32 cyc(void) { u32 lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return lo; }
#endif

/* ---- turning the disc's samples into the card's ----------------------- */
static float noise(void)                 /* -0.5 .. 0.5 */
{
    s_noise = s_noise * 1664525u + 1013904223u;
    return (float)(s32)(s_noise >> 8) / 16777216.0f - 0.5f;
}

/* 16-bit level (as a float) to the card's 8 bits, dithered and shaped. */
static u8 to8(float x, float *err)
{
    float v, d;
    s32 q;
    if (x == 0.0f) { *err = 0; return 128; }   /* the disc's own silence stays silent */
    v = x * (1.0f / 256.0f) - *err * 0.5f;
    d = v + noise() + noise();
    q = d >= 0 ? (s32)(d + 0.5f) : -(s32)(0.5f - d);
    if (q > 127) q = 127;
    if (q < -128) q = -128;
    *err = (float)q - v;
    if (*err > 1.5f) *err = 1.5f;        /* a clipped peak must not ring on */
    if (*err < -1.5f) *err = -1.5f;
    return (u8)(q + 128);
}

static void restart_filter(void)
{
    int i;
    for (i = 0; i < HIST * 2; i++) s_in[i] = 0;
    s_pos = (u32)HIST << 16;
    s_el = s_er = 0;
}

/* 16-bit level (as a float) to the card's 16 bits, low byte first: rounded,
 * nothing added. */
static void to16(u8 *o, float x)
{
    s32 q = x >= 0 ? (s32)(x + 0.5f) : -(s32)(0.5f - x);
    if (q > 32767) q = 32767;
    if (q < -32768) q = -32768;
    o[0] = (u8)q; o[1] = (u8)((u32)q >> 8);
}

/* nf new frames are in s_in after the history: as many samples played as
 * they allow, into s_out.  Bytes made. */
static int convert(int nf)
{
    int k = 0, have = HIST + nf, i;
    while ((int)(s_pos >> 16) + FIR_TAPS - FIR_BEFORE <= have) {
        const float *w = (s_wide ? s_fir_wide : s_fir)[(s_pos & 0xFFFF) >> 10];
        const s16 *x = s_in + ((int)(s_pos >> 16) - FIR_BEFORE) * 2;
        float l = 0, r = 0;
        for (i = 0; i < FIR_TAPS; i++) { l += w[i] * (float)x[2 * i]; r += w[i] * (float)x[2 * i + 1]; }
        if (s_wide) {
            if (s_two) { to16(s_out + k, l); to16(s_out + k + 2, r); k += 4; }
            else { to16(s_out + k, (l + r) * 0.5f); k += 2; }
        }
        else if (s_two) { s_out[k++] = to8(l, &s_el); s_out[k++] = to8(r, &s_er); }
        else s_out[k++] = to8((l + r) * 0.5f, &s_el);
        s_pos += s_step;
    }
    for (i = 0; i < HIST * 2; i++) s_in[i] = s_in[nf * 2 + i];     /* the last frames, for next time */
    s_pos -= (u32)nf << 16;
    return k;
}

/* ---- where it is -------------------------------------------------------- */

static u32 heard_ms(void)
{
    if (s_paused || !s_mode) return s_held;
    if (s_mode == 2) return s_held + now() - s_t0;
    {
        u32 behind = (ask(PX_QUEUED, 0, 0, 0) + AUDIO_LOOP) / bpf();   /* queued, and the card's own loop */
        u32 heard = s_made > behind ? s_made - behind : 0, f;
        if (heard < s_cur_from) heard = s_cur_from;
        if (s_next != s_cur && heard >= s_next_from) {   /* the next one has begun */
            s_cur = s_next; s_cur_from = s_next_from; s_cur_skip = 0;
            ask(PX_SAY, (u32)"[player] next track\n", 0, 0);
        }
        f = heard - s_cur_from;
        {
            u32 rt = s_pass ? 44100u : s_rate;   /* passed straight: the disc's own seconds */
            return s_cur_skip * 40 / 3 + f / rt * 1000 + f % rt * 1000 / rt;
        }
    }
}

static void tell(void)
{
    M->title[0] = 0;
    M->state = !s_mode ? 0 : s_paused ? 2 : 1;
    M->kind = s_mode ? 1 : 0;
    M->drive = s_mode == 2;
    if (s_mode) {
        u32 ms = heard_ms(), all = s_len[s_cur] * 40 / 3;
        M->track = s_num[s_cur];
        M->pos_ms = ms < all ? ms : all;
        M->len_ms = all;
        M->about = 0;
    }
}

/* ---- playing ------------------------------------------------------------ */
static u32 s_replay, s_replay_at;       /* a pause's tail still to hand over; where in s_hist */

static void stop(const char *why)
{
    if (s_asked) s_stale = 1;
    if ((s_mode == 1 || s_mode == 3) && !s_paused) ask(PX_CLOSE, 0, 0, 0);
    if (s_mode == 2) { s_play_owed = 1; s_owed_lba = 0; s_owed_n = 0; }
    s_mode = 0; s_paused = 0; s_held = 0; s_replay = 0;
    if (why) copy_why(why);
}

/* The card, for 44.1 kHz stereo in 16 bits: what it manages of that. */
static u32 s_qmax;                       /* bytes queued at most (files)    */
static void qmax_set(void);
static u32  s_crate = 44100;            /* the rate the card is asked for: 44,100; or 22,050 or 24,000, music made at about that: half the DMA */
static u32 take_card(void)
{
    u32 r = ask(PX_OPEN, s_crate, 3u, 0);
    if (!r) return 0;
    s_two = r >> 31;
    s_wide = (r >> 30) & 1;
    s_rate = r & 0x3FFFFFFFu;
    qmax_set();
    return 1;
}

static int open_card(void)
{
    s_crate = 44100;                     /* a disc: 44,100, rerate.c in the kernel */
    if (!take_card()) return 0;
    s_step = ((44100u << 16) + s_rate / 2) / s_rate;
    s_pass = near(44100);
    s_made = 0;
    restart_filter();
    return 1;
}

/* The drive plays it, from `skip` blocks into track t. */
static void by_drive(int t, u32 skip)
{
    s_mode = 2; s_cur = s_next = t;
    s_held = skip * 40 / 3; s_t0 = now();
    s_play_owed = 1; s_owed_lba = s_lba[t] + skip; s_owed_n = s_len[t] - skip;
    ask(PX_SAY, (u32)"[player] the drive plays it\n", 0, 0);
}

/* Track t from `skip` blocks in. */
static void play_from(int t, u32 skip)
{
    if (t < 0 || (u32)t >= s_n) { stop(0); return; }
    if (skip >= s_len[t]) skip = 0;
    if (s_asked) s_stale = 1;
    M->why[0] = 0;
    s_paused = 0;
    if (s_mode == 1) ask(PX_CLOSE, 0, 0, 0);       /* what was queued goes */
    if (s_mode == 2 || !open_card()) { by_drive(t, skip); return; }
    s_mode = 1;
    s_cur = s_next = t; s_cur_skip = skip;
    s_cur_from = s_next_from = 0;
    s_at = s_lba[t] + skip; s_end = s_lba[t] + s_len[t];
    s_dry_at = now();
    {
        static char w[] = "[player] track 00 from 000 s\n";
        u32 sec = skip / 75;
        w[15] = (char)('0' + s_num[t] / 10); w[16] = (char)('0' + s_num[t] % 10);
        w[23] = (char)('0' + sec / 100 % 10); w[24] = (char)('0' + sec / 10 % 10); w[25] = (char)('0' + sec % 10);
        ask(PX_SAY, (u32)w, 0, 0);
    }
}

static void pause_or_go(void)
{
    if (!s_mode) return;
    if (!s_paused) {
        s_held = heard_ms();
        if (s_mode == 1) ask(PX_CLOSE, 0, 0, 0);
        else { s_play_owed = 1; s_owed_lba = 0; s_owed_n = 0; }
        s_paused = 1;
        return;
    }
    s_paused = 0;
    if (s_mode == 1) play_from(s_cur, s_held * 3 / 40);
    else by_drive(s_cur, s_held * 3 / 40);
}

static void seek(s32 ms)
{
    s32 at;
    if (!s_mode) return;
    at = (s32)heard_ms() + ms;
    if (at < 0) at = 0;
    if ((u32)at >= s_len[s_cur] * 40 / 3) { play_from(s_cur + 1, 0); return; }
    s_held = (u32)at;
    if (s_paused) return;
    if (s_mode == 1) play_from(s_cur, (u32)at * 3 / 40);
    else by_drive(s_cur, (u32)at * 3 / 40);
}

/* ---- files -------------------------------------------------------------- */
#define DATA    ((u8 *)PL_DATA)
#define FETCH   (16u * 2048u)            /* asked of the CD at once              */
#define QMAX    262144u                  /* queued at most (~6 s at 22 kHz stereo): what a pause must keep */
#define HIST0   131072u                  /* the card's bytes kept, when no memory was lent */
#define PCM     2304                     /* samples decoded at once                */
#define OUTB    3456                     /* bytes made from them, at most          */

static u32  s_whole;                     /* the one file whole in DATA: its size; 0 a CD's */
static u8   s_song[PL_TRACKS];           /* a tracker's song                       */
static AudioIn s_ain;                    /* DATA: the file's bytes from s_fbase    */
static Decoder s_dec;
static Resampler s_rs[2];
static int  s_fi;                        /* the file being decoded                 */
static int  s_open;                      /* 0 not yet; 1 a recording; 2 a song     */
static u32 s_trate;                      /* a song's samples a second, as the tracker makes them */
static Rate16 s_r16;                     /* 16 bits: doubled or brought to 44.1 kHz properly (decode.c) */
static int  s_r16on;
static u32  s_fbase, s_fetch;            /* CD: where DATA[0] is in the file; the next to ask for */
static u32  s_data0;                     /* where its samples begin (after the headers) */
static u32  s_skip;                      /* bytes to pass over when they come (a WAV jump) */
static int  s_ixq;                       /* the piece asked for is an M4A's index's (mp4_want) */
static u8  *s_ixto;                      /* where it goes */
static u32  s_ixfrom, s_ixn;
static u32  s_seek_to;                   /* a song's jump under way: to this many samples less 1, a piece a turn */
static u32  s_jump_owed;                 /* a jump to this less 1 ms, waiting on the index (or the file's opening) */
static u32  s_dec_frames;                /* frames decoded from this file (its rate) */
static u32  s_dec_bytes0;                /* where they began, in the file         */
static u32  s_len_cur, s_len_next;       /* the heard file's length, the decoded one's (ms; 0 not known) */
static int  s_about_cur, s_about_next;   /* those lengths guessed, not read in the file */
static u32  s_flen;                      /* the decoded file's length as the file says it (ms; 0 not known) */
static u32  s_floop;                     /* a song: where its loop comes back to (ms; 0xFFFFFFFE: it ends; 0xFFFFFFFF: not yet read) */
static int  s_oggend, s_endq;              /* Ogg: its last page wanted for its length; asked for */
#define ENDB (8u * 2048u)
#define s_endb ((u8 *)s_in)              /* the CD's blocks' room: idle while files play */
_Static_assert(sizeof s_in >= ENDB, "the end read fits");
static u32  s_base_ms;                   /* the heard file's time at s_cur_from    */
static u8  *s_hist;                      /* the card's bytes, by turns: borrowed (PL_BAL), or s_hist0 */
static u32  s_hmask;                     /* its size less 1                        */
static u8   s_hist0[HIST0];
static u32  s_hist_n;                    /* bytes ever written there               */

/* The history in the largest power of two lent; a pause's tail (queued,
 * and the card's own loop) fits it whole. */
static void hist_init(void)
{
    u32 h = 1u << 30;
    if (s_hist) return;
    while (h > M->bal_len) h >>= 1;
    if (h >= 2 * HIST0) { s_hist = (u8 *)PL_BAL; s_hmask = h - 1; }
    else { s_hist = s_hist0; s_hmask = HIST0 - 1; }
}

/* Where a file's bytes go: PL_DATA; for a song bigger than that (a
 * tracker needs all of it at once), the script room's memory, lent for it
 * (PX_BIG) while no page runs scripts.  0: s_nobig says why not. */
static u8  *s_ib = DATA;
static u32  s_icap = PL_DATA_SIZE;
static const char *s_nobig = "";
static int big(int i) { return s_song[i] && !s_whole && s_len[i] > PL_DATA_SIZE; }
static int place(int i)
{
    u32 got;
    if (s_ib != DATA) ask(PX_BIG, 0, 0, 0);
    s_ib = DATA; s_icap = PL_DATA_SIZE;
    if (!big(i)) return 1;
    got = ask(PX_BIG, s_len[i] + FETCH, 0, 0);   /* and room for the last piece read */
    if (got >= s_len[i] + FETCH) { s_ib = (u8 *)PL_BIG; s_icap = got; return 1; }
    if (got > 1) ask(PX_BIG, 0, 0, 0);
    s_nobig = got == 1 ? "That song is too big while a page runs scripts."
            : got ? "That song is too big for the player: it holds 7 MB."
            : "That song is too big for the player: it holds 512 KB.";
    return 0;
}

/* Queued at most: QMAX, twice that in 16 bits stereo (still ~3 s, the
 * kernel's queue nearly full); never more than the history keeps. */
static void qmax_set(void)
{
    s_qmax = bpf() > 2 ? 2 * QMAX : QMAX;
    if (s_qmax > s_hmask + 1 - AUDIO_LOOP) s_qmax = s_hmask + 1 - AUDIO_LOOP;
}
static s16  s_pcm[PCM];
static u8   s_fout[OUTB * 2 + 16];
static int  s_fpass;                     /* the decoded file's samples straight to the card (near) */
static u32  s_frate[2] = { 1, 1 };       /* the heard file's frames a second, the decoded one's */

static void say_file(const char *what, int i)
{
    static char w[] = "[player] ------ file 00\n";
    int k;
    for (k = 0; k < 6; k++) w[9 + k] = what[k] ? what[k] : ' ';
    w[21] = (char)('0' + (i + 1) / 10 % 10); w[22] = (char)('0' + (i + 1) % 10);
    ask(PX_SAY, (u32)w, 0, 0);
}

static u32 rd_file_off(void) { return s_fbase + s_ain.pos; }   /* s_ain.base is s_fbase */

/* The length in ms: as the file says it (a song's: to its loop); else
 * from what the recording says its rate is, else from how far the
 * decoding has gone into the bytes -- those two guesses (*about). */
static u32 guess_len(int *about)
{
    u32 size = s_len[s_fi];
    *about = 0;
    if (s_open == 2) return s_flen;
    if (s_open != 1 || size <= s_data0) return 0;
    if (s_flen) return s_flen;
    if (s_dec.align) return (u32)((float)(size - s_data0) / (float)s_dec.align / (float)s_dec.rate * 1000.0f);   /* WAV: exact */
    *about = 1;
    if (s_dec_frames > (u32)s_dec.rate * 2 && rd_file_off() > s_dec_bytes0 + 4096) {
        float ms = (float)s_dec_frames * 1000.0f / (float)s_dec.rate;
        return (u32)(ms * (float)(size - s_data0) / (float)(rd_file_off() - s_dec_bytes0));
    }
    if (s_dec.kbps > 0) return (u32)((float)(size - s_data0) * 8.0f / (float)s_dec.kbps);
    return 0;
}

/* Ogg: the length from the last page in b (n bytes, the file's end):
 * its granule, the samples up to its end.  0: none there. */
static u32 ogg_len(const u8 *b, u32 n)
{
    u32 i = n >= 27 ? n - 26 : 0;
    while (i--) {
        const u8 *p = b + i;
        if (p[0] == 'O' && p[1] == 'g' && p[2] == 'g' && p[3] == 'S' && !p[4]) {
            u32 lo = (u32)p[6] | (u32)p[7] << 8 | (u32)p[8] << 16 | (u32)p[9] << 24;
            u32 hi = (u32)p[10] | (u32)p[11] << 8 | (u32)p[12] << 16 | (u32)p[13] << 24;
            double g = (double)hi * 4294967296.0 + (double)lo;
            if (hi == 0xFFFFFFFFu && lo == 0xFFFFFFFFu) continue;   /* a page no packet ends on */
            if (!s_dec.gran_rate || g <= (double)s_dec.gran_skip || hi >= 0x10000u) return 0;
            return (u32)((g - (double)s_dec.gran_skip) * 1000.0 / (double)s_dec.gran_rate);
        }
    }
    return 0;
}

/* The card's bytes: handed over, and kept for a pause. */
static void put(const u8 *b, u32 n)
{
    u32 i = 0;
    while (i < n) {                      /* in runs: to the history's end, then from its start */
        u32 at = (s_hist_n + i) & s_hmask, m = n - i;
        if (m > s_hmask + 1 - at) m = s_hmask + 1 - at;
        memcpy(s_hist + at, b + i, m);
        i += m;
    }
    ask(PX_WRITE, (u32)b, n, 0);
    s_hist_n += n;
    s_made += n / bpf();
}

static int file_card(void)
{
    if (!take_card()) return 0;
    s_made = 0;
    return 1;
}

/* File i's bytes: from its start (whole, or the CD's to be read). */
static int  s_regear;                    /* the next file wants the card at another rate: once this one has played */
static void file_bytes(int i, u32 from)
{
    if (s_asked) s_stale = 1;
    s_fi = i;
    s_open = 0;
    s_regear = 0;
    s_dec_frames = 0;
    s_skip = 0;
    s_jump_owed = 0;
    s_seek_to = 0;
    mp4_room(0, 0);                      /* an M4A's index: read from the file as it is wanted */
    s_ain.jump = 0;
    s_ain.buf = s_ib;
    s_ain.base = 0;
    s_ain.hunt = 0;                      /* other bytes: nothing searched yet */
    if (s_whole) { s_fbase = 0; s_ain.len = s_whole; s_ain.pos = from < s_whole ? from : s_whole; s_ain.done = 1; return; }
    s_fbase = s_fetch = from & ~2047u;
    s_ain.base = s_fbase;
    s_ain.len = s_ain.pos = 0;
    s_ain.done = s_fetch >= s_len[i];
}

/* Ready to decode once enough of it is in: 1, 0 not yet, -1 it cannot be. */
static const char *s_unread;             /* why file_open could not */

static void file_start(int i);
#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
/* Test builds: what the file is, once it is opened -- two wire lines
 * (the kernel passes 95 letters a line):
 *   [player] kind MP3 MPEG-1 48000 joint stereo (ext 2), VBR header, 2 ch, 128 kbps
 *   [player] kind tag 512010 (v2.3), frame at 512010; made at 24000; card 24000/24000, as is */
static char *put_s(char *w, const char *t) { while (*t) *w++ = *t++; return w; }
static char *put_u(char *w, u32 x)
{
    char d[12]; int m = 0;
    do { d[m++] = (char)('0' + x % 10); x /= 10; } while (x);
    while (m) *w++ = d[--m];
    return w;
}
static void say_kind(void)
{
    static const char *const mode[4] = { " stereo", " joint stereo", " dual", " mono" };
    char line[200], *w = line;
    const u8 *b = s_ain.buf, *p = s_ain.buf + s_ain.pos;
    u32 tag = 0, at = s_fbase + s_ain.pos;
    w = put_s(w, "[player] kind "); w = put_s(w, s_dec.kind ? s_dec.kind : "?");
    if (!s_fbase && s_ain.len >= 10 && b[0] == 'I' && b[1] == 'D' && b[2] == '3')
        tag = (((u32)(b[6] & 127) << 21) | ((u32)(b[7] & 127) << 14) | ((u32)(b[8] & 127) << 7) | (b[9] & 127)) + 10 + ((b[5] & 0x10) ? 10 : 0);
    if ((s_dec.kind && s_dec.kind[0] == 'M' && s_dec.kind[1] == 'P') && s_ain.len - s_ain.pos >= 4 && p[0] == 0xFF && (p[1] & 0xE0) == 0xE0) {
        static const u32 r[3] = { 44100, 48000, 32000 };
        u32 v = (p[1] >> 3) & 3, sri = (p[2] >> 2) & 3, i, vbr = 0;
        w = put_s(w, v == 3 ? " MPEG-1 " : v == 2 ? " MPEG-2 " : " MPEG-2.5 ");
        w = put_u(w, sri < 3 ? r[sri] >> (v == 3 ? 0 : v == 2 ? 1 : 2) : 0);
        w = put_s(w, mode[p[3] >> 6]);
        if ((p[3] >> 6) == 1) { w = put_s(w, " (ext "); w = put_u(w, (p[3] >> 4) & 3); w = put_s(w, ")"); }
        for (i = 4; i + 4 <= 40 && s_ain.pos + i + 4 <= s_ain.len; i++)
            if ((p[i] == 'X' && p[i + 1] == 'i' && p[i + 2] == 'n' && p[i + 3] == 'g') || (p[i] == 'V' && p[i + 1] == 'B' && p[i + 2] == 'R' && p[i + 3] == 'I')) vbr = 1;
            else if (p[i] == 'I' && p[i + 1] == 'n' && p[i + 2] == 'f' && p[i + 3] == 'o') vbr = 2;
        w = put_s(w, vbr == 1 ? ", VBR header" : vbr == 2 ? ", CBR header" : ", no VBR header");
    }
    w = put_s(w, s_dec.channels == 2 ? ", 2 ch, " : ", 1 ch, ");
    w = put_u(w, (u32)s_dec.kbps); w = put_s(w, " kbps\n");
    *w = 0;
    ask(PX_SAY, (u32)line, 0, 0);
    w = put_s(line, "[player] kind tag ");
    w = put_u(w, tag);
    if (tag) { w = put_s(w, " (v2."); w = put_u(w, b[3]); w = put_s(w, (b[5] & 0x80) ? " unsync" : ""); w = put_s(w, (b[5] & 0x40) ? " ext" : ""); w = put_s(w, ")"); }
    w = put_s(w, ", frame at "); w = put_u(w, at);
    w = put_s(w, "; made at "); w = put_u(w, (u32)s_dec.rate);
    w = put_s(w, "; card "); w = put_u(w, s_crate); w = put_s(w, "/"); w = put_u(w, s_rate);
    w = put_s(w, s_fpass ? ", as is" : s_r16on ? ", filtered" : ", lines");
    *w++ = '\n'; *w = 0;
    ask(PX_SAY, (u32)line, 0, 0);
}
#endif
static int file_open(void)
{
    if (s_regear) {                      /* the last file played out, the card's loop too: this one afresh */
        if (ask(PX_QUEUED, 0, 0, 0)) { s_dry_at = now(); return 0; }
        if (now() - s_dry_at < loop_ms()) return 0;
        file_start(s_fi);
        return 0;
    }
    ask(PX_SLOW, 0, 0, 0);               /* tables, headers and the first frame: this turn may take longer */
    s_unread = "The player cannot read that.";
    if (s_song[s_fi]) {                  /* a song: all of it first */
        if (s_len[s_fi] > s_icap) return -1;
        if (!s_ain.done) return 0;
        /* in 16 bits at half the card's rate, each sample then doubled (file_tend):
         * the mixing, the costly part, as before */
        s_trate = s_wide ? s_rate / 2 : s_rate;
        if (s_fbase || !tracker_load(s_ib, s_ain.len, s_icap, (int)s_trate)) return -1;
        tracker_stereo((int)s_two);          /* left and right, where the card has both */
        s_flen = 0; s_floop = 0xFFFFFFFFu; s_oggend = 0;   /* how long: read from its score as it plays (file_tell) */
        s_frate[s_fi == s_cur ? 0 : 1] = s_rate;
        if (s_fi == s_cur) s_frate[1] = s_rate;
        s_r16on = r16_init(&s_r16, (int)s_rate / 2, (int)s_rate, s_two ? 2 : 1);   /* half rate, doubled */
        s_open = 2;
        return 1;
    }
    if (!s_whole && !s_fbase && s_ain.len >= 10 && s_ain.buf[0] == 'I' && s_ain.buf[1] == 'D' && s_ain.buf[2] == '3') {
        /* a tag in front bigger than what has come (a picture in it: a
         * youtube-dl mp3's can be 500 KB, past half of what is read at
         * once): read on from its end instead */
        const u8 *b = s_ain.buf;
        u32 tag = (((u32)(b[6] & 127) << 21) | ((u32)(b[7] & 127) << 14) | ((u32)(b[8] & 127) << 7) | (b[9] & 127)) + 10 + ((b[5] & 0x10) ? 10 : 0);
        if (tag > s_ain.len && tag < s_len[s_fi]) { file_bytes(s_fi, tag); s_skip = tag - s_fbase; return 0; }
    }
    {
        u32 at = s_ain.pos, f, k;
        int r = audio_detect(&s_ain, &s_dec, "");
        if (!r) {                        /* none of the kinds known at its start: an mp3 with junk in front, looked for further in */
            s_ain.pos = at;
            r = audio_detect(&s_ain, &s_dec, "audio/mpeg");
        }
        if (r == AUDIO_MORE && (mp4_want(&f, &k) || (!s_ain.done && s_ain.len < s_icap / 2))) { s_ain.pos = 0; return 0; }   /* an M4A's index: read where it lies */
        if (r != 1) return -1;
    }
    s_dec.stereo = s_two && s_dec.can_stereo && s_dec.channels == 2;
    {   /* made at 24,000 or less (mp3s at 44.1 or 48 kHz, decoded at half;
         * the lower rates as they are): the card at about half rate, the
         * samples as they are -- 24,000 at 24,000 (48 kHz recordings: the
         * kernel's rerate.c keeps the pitch, as at 22,050), the rest at
         * 22,050 (brought to it, decode.c).  At 44,100 the card's DMA holds
         * the memory bus for every byte, and every memory read waits for
         * it (laptop: 77 cycles a read while it runs, 32 held back; a
         * 48 kHz mp3 there: the player 65-90%, the screen 1-3 frames a
         * second).  The card is taken again only for the file starting
         * now, never under one still playing. */
        u32 want = !(s_wide && s_two) || s_dec.rate > 24000 ? 44100u : s_dec.rate == 24000 ? 24000u : 22050u;
        if (want != s_crate) {
            s_crate = want;
            if (s_fi != s_cur) {         /* the next in a folder: a moment's gap, not the wrong rate */
                s_regear = 1; s_dry_at = now();
                return 0;
            }
            if (!take_card()) return -1;
        }
    }

    rs_init(&s_rs[0], s_dec.rate, (int)s_rate);
    rs_init(&s_rs[1], s_dec.rate, (int)s_rate);
    s_fpass = near((u32)s_dec.rate);
    {   /* the next file straight on at the same rate keeps the filter going: no seam */
        static int was_rate, was_ch;
        int ch = s_dec.stereo ? 2 : 1;
        if (!(s_r16on && s_fi != s_cur && was_rate == s_dec.rate && was_ch == ch))
            s_r16on = !s_fpass && s_wide && r16_init(&s_r16, s_dec.rate, (int)s_rate, ch);
        was_rate = s_dec.rate; was_ch = ch;
    }
    s_frate[s_fi == s_cur ? 0 : 1] = s_fpass ? (u32)s_dec.rate : s_rate;
    if (s_fi == s_cur) s_frate[1] = s_frate[0];
#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
    say_kind();
#endif
    s_data0 = rd_file_off();
    s_dec_bytes0 = s_data0;
    s_flen = s_dec.len_ms;
    s_floop = 0xFFFFFFFFu;
    s_oggend = !s_flen && s_dec.gran_rate;  /* Ogg: its last page says, read in file_fetch */
    if (s_oggend && !s_fbase && s_ain.done) { s_flen = ogg_len(s_ib, s_ain.len); s_oggend = 0; }   /* all of it here */
    s_open = 1;
    return 1;
}

/* Play file i (from its start), the card opened afresh. */
static void file_start(int i)
{
    if (i < 0 || (u32)i >= s_n) { stop(0); return; }
    M->why[0] = 0;
    ask(PX_SLOW, 0, 0, 0);               /* the card opened, a big song's memory moved: past 100 ms on the laptop */
    if (s_mode == 3 && !s_paused) ask(PX_CLOSE, 0, 0, 0);
    s_mode = 3; s_paused = 0; s_replay = 0;
    if (!file_card()) { stop("The sound card is busy."); return; }
    if (!place(i)) { stop(s_nobig); return; }
    s_cur = s_next = i;
    s_cur_from = s_next_from = 0;
    s_base_ms = 0;
    s_len_cur = s_len_next = 0;
    s_about_cur = s_about_next = 0;
    s_dry_at = now();
    file_bytes(i, 0);
    say_file("play  ", i);
}

/* Heard: how far into the heard file, in ms; the next file once it begins. */
static u32 file_heard_ms(void)
{
    u32 behind, heard, f;
    if (s_paused) return s_held;
    behind = (ask(PX_QUEUED, 0, 0, 0) + AUDIO_LOOP) / bpf();
    heard = s_made > behind ? s_made - behind : 0;
    if (heard < s_cur_from) heard = s_cur_from;
    if (s_next != s_cur && heard >= s_next_from) {
        s_cur = s_next; s_cur_from = s_next_from; s_base_ms = 0; s_len_cur = s_len_next; s_about_cur = s_about_next;
        s_frate[0] = s_frate[1];
        say_file("next  ", s_cur);
    }
    f = heard - s_cur_from;
    return s_base_ms + f / s_frate[0] * 1000 + f % s_frate[0] * 1000 / s_frate[0];
}

/* A song's length is read from its score a few rows a turn, beside the
 * playing (tracker.c, tracker_length): 64 rows of 64 channels take about
 * 20 us on the PC (test/audiotest/tracklen.py), a few ms on the laptop
 * (an estimate, not measured); a 4-minute song is known within a second
 * or two of the start. */
#define SCORE_ROWS 64

/* A song that has gone round its loop: where in it, as heard the first
 * time round (the loop from s_floop to its length again and again). */
static u32 song_ms(u32 ms)
{
    if (s_open != 2 || s_fi != s_cur || s_floop >= s_len_cur || ms < s_len_cur) return ms;
    return s_floop + (ms - s_len_cur) % (s_len_cur - s_floop);
}

static void file_tell(void)
{
    u32 ms;
    int k;
    M->state = !s_mode ? 0 : s_paused ? 2 : 1;
    M->kind = 2;
    M->drive = 0;
    if (!s_mode) return;
    ms = file_heard_ms();
    if (s_open == 2 && !s_flen && s_floop == 0xFFFFFFFFu) {   /* a song: SCORE_ROWS more of its score a turn, to its length */
        u32 n, from;
        if (tracker_length(SCORE_ROWS, &n, &from)) {
            s_flen = (u32)((double)n * 1000.0 / (double)s_trate);
            s_floop = !n ? 0 : from == 0xFFFFFFFFu ? 0xFFFFFFFEu : (u32)((double)from * 1000.0 / (double)s_trate);
        }
    }
    {
        int about;
        u32 g = guess_len(&about);
        /* only a change of a second or more (a guess: three, or it wavers
         * after a jump): the HUD draws the bar again for each; read in the
         * file now, after a guess: that at once */
        u32 by = about ? 3000 : 1000;
        if (g && s_next == s_cur && s_fi == s_cur && (g > s_len_cur + by || g + by < s_len_cur || about < s_about_cur || !s_len_cur)) { s_len_cur = g; s_about_cur = about; }
        else if (g && s_fi == s_next && s_next != s_cur) { s_len_next = g; s_about_next = about; }
    }
    ms = song_ms(ms);
    M->track = (u32)s_cur;
    M->len_ms = s_len_cur;
    M->about = s_len_cur ? (u32)s_about_cur : 0;
    M->pos_ms = s_len_cur && ms > s_len_cur ? s_len_cur : ms;
    M->title[0] = 0;
    if (s_open == 2 && s_fi == s_cur) {
        const char *t = tracker_title();
        for (k = 0; t[k] && k < 47; k++) M->title[k] = t[k];
        M->title[k] = 0;
    }
}

/* A jump to ms into the heard file: where in the bytes, guessed from its
 * length; the card's queue thrown away. */
static void file_jump(u32 ms)
{
    u32 len = s_len_cur ? s_len_cur : s_flen, size = s_len[s_cur], to;
    if (s_cur == s_fi && s_open == 2) {  /* a song: played on, or from its start, without sound to there */
        ask(PX_SLOW, 0, 0, 0);
        if (!s_paused) ask(PX_CLOSE, 0, 0, 0);
        if (!file_card()) { stop("The sound card is busy."); return; }
        s_paused = 0; s_replay = 0;
        s_cur_from = s_next_from = 0;
        s_base_ms = ms;
        s_dry_at = now();
        s_seek_to = (u32)((float)ms * (float)s_trate / 1000.0f) + 1;   /* gone to a piece a turn (file_feed) */
        if (s_r16on) r16_init(&s_r16, (int)s_trate, (int)s_rate, s_two ? 2 : 1);   /* the song's sides, as file_open */
        return;
    }
    if (s_cur == s_fi && !s_open) { s_jump_owed = ms + 1; return; }   /* once it is open */
    if (s_cur != s_fi || s_open != 1 || !len) return;
    to = ms >= len ? 0xFFFFFFFFu : s_dec.seek ? s_dec.seek(&s_dec, ms)   /* an M4A: its index says where */
       : s_data0 + (u32)((float)ms / (float)len * (float)(size - s_data0));
    if (to == MP4_WAIT) { s_jump_owed = ms + 1; return; }   /* once the index's piece is read */
    if (to >= size) { if ((u32)s_cur + 1 < s_n) file_start(s_cur + 1); else stop(0); return; }
    if (s_dec.align > 0) to = s_data0 + (to - s_data0) / (u32)s_dec.align * (u32)s_dec.align;
    if (!s_paused) ask(PX_CLOSE, 0, 0, 0);
    if (!file_card()) { stop("The sound card is busy."); return; }
    s_paused = 0; s_replay = 0;
    s_cur_from = s_next_from = 0;
    s_base_ms = ms;
    s_dry_at = now();
    {
        Decoder keep = s_dec;
        file_bytes(s_cur, to);
        s_dec = keep;
        s_open = 1;                      /* the same decoder, on from there */
        if (!s_whole && s_dec.align > 0) s_skip = to - s_fbase;
        s_dec_frames = 0; s_dec_bytes0 = to;
    }
    rs_init(&s_rs[0], s_dec.rate, (int)s_rate);
    rs_init(&s_rs[1], s_dec.rate, (int)s_rate);
    if (s_r16on) r16_init(&s_r16, s_dec.rate, (int)s_rate, s_dec.stereo ? 2 : 1);
}

/* Paused: what the card had not yet played is kept (s_hist's last
 * s_tail bytes), and played first on going on. */
static u32 s_tail, s_tail_made, s_tail_bpf;

static void file_pause(void)
{
    u32 shift;
    if (!s_paused) {
        u32 q = ask(PX_QUEUED, 0, 0, 0) + AUDIO_LOOP, j;   /* and the card's own loop */
        s_held = file_heard_ms();
        if (q > s_hist_n) q = s_hist_n;
        for (j = 0; j < s_replay; j++)           /* the last tail's rest, after what the card has */
            s_hist[(s_hist_n + j) & s_hmask] = s_hist[(s_replay_at + j) & s_hmask];
        s_hist_n += s_replay; q += s_replay;
        s_made += s_replay / bpf(); s_replay = 0;
        if (q > s_hmask + 1) q = s_hmask + 1;        /* never more than it keeps (each piece is read before written over) */
        s_tail = q - q % bpf();
        s_tail_made = s_made; s_tail_bpf = bpf();
        ask(PX_CLOSE, 0, 0, 0);
        s_paused = 1;
        return;
    }
    if (!file_card()) { stop("The sound card is busy."); return; }
    s_paused = 0;
    if (bpf() != s_tail_bpf) s_tail = 0;        /* the card came back otherwise */
    shift = s_tail_made - s_tail / bpf();             /* frames before the tail, as counted then */
    s_base_ms = s_held; s_cur_from = 0;
    if (s_next != s_cur) s_next_from = s_next_from > shift ? s_next_from - shift : 0;
    s_replay = s_tail; s_replay_at = s_hist_n - s_tail;   /* file_tend hands it over, a piece a turn */
    s_dry_at = now();
}

static void file_order(u32 o, u32 a)
{
    switch (o) {
    case PO_PAUSE: file_pause(); break;
    case PO_STOP:  stop(0); break;
    case PO_NEXT:  if ((u32)s_cur + 1 < s_n) file_start(s_cur + 1); else stop(0); break;
    case PO_PREV:  file_start(file_heard_ms() > 3000 || s_cur == 0 ? s_cur : s_cur - 1); break;
    case PO_SEEK: {                      /* a song: from where it is in its loop, to there in it */
        s32 at = (s32)song_ms(file_heard_ms()) + (s32)a;
        file_jump(song_ms(at < 0 ? 0 : (u32)at));
        break;
    }
    }
}

/* CD: the next piece of the file, read ahead while there is room. */
static int file_fetch(void)
{
    s32 r;
    if (s_whole) return 1;
    if (s_asked && s_endq) {                    /* the file's end, for its length */
        r = (s32)ask(PX_CD_TAKE, (u32)s_endb, ENDB, 0);
        if (r == -2) return 1;
        s_asked = 0; s_endq = 0; s_oggend = 0;    /* once: if it would not read, the guess stays */
        if (r > 0 && s_open == 1) s_flen = ogg_len(s_endb, (u32)r);
    }
    if (s_asked && s_ixq) {                     /* a piece of an M4A's index */
        r = (s32)ask(PX_CD_TAKE, (u32)s_ixto, s_ixn, 0);
        if (r == -2) return 1;
        s_asked = s_ixq = 0;
        if (r == -18) return 1;                  /* not ready: asked again */
        if (r > 0 && (u32)r > s_len[s_fi] - s_ixfrom) r = (s32)(s_len[s_fi] - s_ixfrom);
        mp4_got(r > 0 ? (u32)r : 0);
    }
    if (!s_asked && !s_whole) {
        u32 from, n;
        u8 *to = mp4_want(&from, &n);
        if (to && from >= s_len[s_fi]) mp4_got(0);   /* past its end: not to be had */
        else if (to) {
            if (ask(PX_FREAD, from, n, (u32)s_fi)) { s_asked = s_ixq = 1; s_ixto = to; s_ixfrom = from; s_ixn = n; }
            return 1;
        }
    }
    if (s_asked) {
        r = (s32)ask(PX_CD_TAKE, (u32)(s_ib + s_ain.len), s_icap - s_ain.len, 0);
        if (r == -2) return 1;
        s_asked = 0;
        if (r < 0) {
            int sense = -16 - r;
            if (sense == 2) return 1;            /* not ready: asked again */
            stop(sense == 6 ? "The disc was changed." : sense == 14 ? "The floppy or the disk will not read it." : "The CD will not read.");
            return 0;
        }
        if ((u32)r > s_len[s_fi] - s_fetch) r = (s32)(s_len[s_fi] - s_fetch);
        __asm__ __volatile__("" ::: "memory");
        s_ain.len += (u32)r;
        s_fetch += (u32)r;
        if (s_skip) { u32 k = s_skip < s_ain.len ? s_skip : s_ain.len; s_ain.pos += k; s_skip -= k; }
        if (s_fetch >= s_len[s_fi] || !r) s_ain.done = 1;
    }
    if (s_ain.done && s_oggend && !s_asked && s_open == 1) {   /* all read, but not all kept: the end again */
        u32 size = s_len[s_fi], from = size > ENDB ? (size - ENDB + 2047u) & ~2047u : 0;
        if (!s_fbase) { s_flen = ogg_len(s_ib, s_ain.len); s_oggend = 0; }
        else if (ask(PX_FREAD, from, size - from, (u32)s_fi)) s_asked = s_endq = 1;
    }
    if (s_ain.done || s_asked) return 1;
    if (s_ain.pos > s_icap / 2 && s_open) {              /* keep the unread part */
        u32 left = s_ain.len - s_ain.pos;
        memmove(s_ib, s_ib + s_ain.pos, left);
        s_fbase += s_ain.pos;
        s_ain.base = s_fbase;
        s_ain.len = left; s_ain.pos = 0;
    }
    if (s_icap - s_ain.len >= FETCH && (s_ain.len - s_ain.pos < s_icap / 2 || !s_open)) {
        if (ask(PX_FREAD, s_fetch, FETCH, (u32)s_fi)) s_asked = 1;
    } else if (s_oggend && s_open == 1) {          /* half a buffer in hand: the file's end, once */
        u32 size = s_len[s_fi], from = size > ENDB ? (size - ENDB + 2047u) & ~2047u : 0;
        if (ask(PX_FREAD, from, size - from, (u32)s_fi)) s_asked = s_endq = 1;
    }
    return 1;
}

/* Decoded samples, to the card's rate and bytes. */
static s16 s_side[2][PCM / 2];            /* each side apart (the slower ways, one at a time) */
static union { s16 w[2][OUTB / 2]; u8 b[2][OUTB / 2 + 8]; } s_mo;
static int make(int n)
{
    int k, i;
    if (s_fpass) {                       /* the card's own rate: the samples as they are */
        if (s_dec.stereo) return n * 2;  /* decoded straight into s_fout (file_tend) */
        {
            s16 *d = (s16 *)s_fout;
            for (i = 0; i < n; i++) d[2 * i] = d[2 * i + 1] = s_pcm[i];   /* one side on both */
            return n * 4;
        }
    }
    if (s_wide && s_r16on) {             /* 16 bits, properly: both sides at once, in small pieces */
        int per = s_dec.stereo ? 2 : 1, fr = n / per;
        s16 *o = (s16 *)s_fout;
        k = 0;
        for (i = 0; i < fr; i += R16_MAX) k += r16_run(&s_r16, s_pcm + i * per, fr - i < R16_MAX ? fr - i : R16_MAX, o + 2 * k);
        if (!s_two) { for (i = 0; i < k; i++) o[i] = (s16)(((s32)o[2 * i] + o[2 * i + 1]) >> 1); return k * 2; }
        return k * 4;
    }
    if (s_wide) {                        /* 16 bits: each side, then low byte first by turns */
        s16 (*side)[PCM / 2] = s_side, (*o)[OUTB / 2] = s_mo.w;
        u32 ch = s_two ? 2 : 1;
        if (s_dec.stereo) {
            int kr;
            for (i = 0; i < n / 2; i++) { side[0][i] = s_pcm[2 * i]; side[1][i] = s_pcm[2 * i + 1]; }
            k = rs_run16(&s_rs[0], side[0], n / 2, o[0]);
            kr = rs_run16(&s_rs[1], side[1], n / 2, o[1]);
            if (kr < k) k = kr;
        } else {
            k = rs_run16(&s_rs[0], s_pcm, n, o[0]);
            for (i = 0; i < k; i++) o[1][i] = o[0][i];      /* one side on both */
        }
        for (i = 0; i < k; i++) {
            u8 *d = s_fout + (u32)i * 2 * ch;
            d[0] = (u8)o[0][i]; d[1] = (u8)((u16)o[0][i] >> 8);
            if (ch == 2) { d[2] = (u8)o[1][i]; d[3] = (u8)((u16)o[1][i] >> 8); }
        }
        return k * 2 * (int)ch;
    }
    if (s_dec.stereo) {                  /* each side, then by turns again */
        s16 (*side)[PCM / 2] = s_side;
        u8 (*o2)[OUTB / 2 + 8] = s_mo.b;
        int kr;
        for (i = 0; i < n / 2; i++) { side[0][i] = s_pcm[2 * i]; side[1][i] = s_pcm[2 * i + 1]; }
        k = rs_run(&s_rs[0], side[0], n / 2, o2[0]);
        kr = rs_run(&s_rs[1], side[1], n / 2, o2[1]);
        if (kr < k) k = kr;
        for (i = 0; i < k; i++) { s_fout[2 * i] = o2[0][i]; s_fout[2 * i + 1] = o2[1][i]; }
        return 2 * k;
    }
    k = rs_run(&s_rs[0], s_pcm, n, s_two ? s_fout + OUTB : s_fout);
    if (s_two) for (i = 0; i < k; i++) s_fout[2 * i] = s_fout[2 * i + 1] = s_fout[OUTB + i];   /* one side on both */
    return s_two ? 2 * k : k;
}

/* This file decoded to its end: the next, straight on; or the last played out. */
static void file_end(void)
{
    if ((u32)s_fi + 1 < s_n && s_next == s_cur && (big(s_fi + 1) || s_ib != DATA)) {
        if (ask(PX_QUEUED, 0, 0, 0)) { s_dry_at = now(); return; }   /* the lent memory changes: once this has played */
        file_start(s_fi + 1);
        return;
    }
    if ((u32)s_fi + 1 < s_n && s_next == s_cur) {
        s_next = s_fi + 1;
        s_next_from = s_made;
        s_len_next = 0;
        file_bytes(s_next, 0);
        return;
    }
    if (s_next != s_cur) return;                 /* the next has not begun to be heard */
    if (ask(PX_QUEUED, 0, 0, 0)) s_dry_at = now();
    else if (now() - s_dry_at > loop_ms()) stop(0);
}

static void file_tend(void)
{
    u32 t0 = now();
    if (s_asked && s_stale) {                    /* let what is no longer wanted arrive */
        if ((s32)ask(PX_CD_TAKE, (u32)s_in, sizeof s_in, 0) == -2) return;
        s_asked = 0; s_stale = 0; s_endq = 0; s_ixq = 0;
    }
    if (s_mode != 3 || (s_paused && !s_jump_owed)) return;   /* a jump owed: on, as a jump plays on */
    while (s_replay && ask(PX_SPACE, 0, 0, 0) >= OUTB && now() - t0 < 4) {   /* a pause's tail first */
        u32 n = s_replay < OUTB ? s_replay : OUTB, j;
        for (j = 0; j < n; j++) s_fout[j] = s_hist[(s_replay_at + j) & s_hmask];
        put(s_fout, n);                          /* written s_tail ahead of the reading: never over it */
        s_replay_at += n; s_replay -= n;
    }
    if (s_replay) return;
    if (!file_fetch()) return;
    if (!s_open) {
        int r = file_open();
        if (!r) return;
        if (r < 0) {
            say_file("unread", s_fi);
            if ((u32)s_fi + 1 < s_n) { if (s_fi == s_cur) file_start(s_fi + 1); else file_bytes(s_fi + 1, 0); }
            else if (s_fi == s_cur) stop(s_unread);
            else s_n = (u32)s_fi;                 /* the one before is the last */
            return;
        }
    }
    if (s_jump_owed) {                           /* a jump waiting on its piece of the index: again */
        u32 ms = s_jump_owed - 1;
        s_jump_owed = 0;
        file_jump(ms);
        return;
    }
    if (s_seek_to) {                             /* a song's jump: a quarter second of it at a time, 30 ms a turn */
        s_dry_at = now();                        /* silent meanwhile: not a song that has ended */
        while (!tracker_seek_some(s_seek_to - 1, s_trate / 4 + 1))
            if (now() - t0 >= 30) return;
        s_seek_to = 0;
    }
    while (ask(PX_QUEUED, 0, 0, 0) < s_qmax && ask(PX_SPACE, 0, 0, 0) >= OUTB * 2 && now() - t0 < 4) {
        int n, k;
        if (s_open == 2 && s_wide && s_r16on) {  /* a song, in 16 bits: made at half rate, doubled properly */
            static s16 t16[OUTB / 4 + 4];
            int h = (int)((OUTB - 16) / bpf()) / 2, got = 0, i;
            s16 *o = (s16 *)s_fout;
            n = tracker_render16(t16, h);
            for (i = 0; i < n; i += R16_MAX) got += r16_run(&s_r16, t16 + (i << s_two), n - i < R16_MAX ? n - i : R16_MAX, o + 2 * got);
            if (!s_two) for (i = 0; i < got; i++) o[i] = o[2 * i];
            put(s_fout, (u32)got * bpf());
            if (n < h) { file_end(); return; }
            continue;
        }
        if (s_open == 2) {                       /* a song: the tracker plays it at the card's rate */
            n = tracker_render(s_fout, OUTB / 2);       /* frames: left and right, where the card has both */
            put(s_fout, (u32)n << s_two);
            if (n < OUTB / 2) { file_end(); return; }
            continue;
        }
        {
            /* no more than s_fout has room for, however slow the recording */
            int per = s_dec.stereo ? 2 : 1;
            u32 fr = s_wide ? (OUTB - 16) / bpf() : OUTB / 2 - 4;   /* frames s_fout takes */
            int want = (int)(fr * (u32)s_dec.rate / s_rate) * per;
            if (want > PCM) want = PCM;
#ifdef FLOPOS_AB
            s_tdec = cyc();
            ask(PX_PMC, 0, 0, 0);
#endif
            /* the card's own rate, in stereo: straight where the card takes them */
            n = s_dec.decode(&s_dec, &s_ain, s_fpass && s_dec.stereo ? (s16 *)s_fout : s_pcm, want);
        }
        if (n == AUDIO_MORE && s_ain.jump) {     /* an M4A's next block far on (past its index): read from there */
            Decoder keep = s_dec;
            file_bytes(s_fi, s_ain.jump);
            s_dec = keep; s_open = 1;
            return;
        }
        {
            u32 f, k;
            if (n == AUDIO_MORE && (!s_ain.done || mp4_want(&f, &k))) return;   /* the disc, or an M4A's index, has not caught up */
        }
        if (n <= 0) { file_end(); return; }
        s_dec_frames += (u32)n / (s_dec.stereo ? 2u : 1u);
#ifdef FLOPOS_AB
        {   /* test builds: where a second of music's cycles go, every 10 s of it */
            extern unsigned int g_mp3cyc[6];
            static u32 sec, dec, mk, wr, frames;
            u32 a0, a, b, c;
            static u32 rs_hot, rs_hotn, every;
            ask(PX_PMC, 1, 0, 0);
            a = a0 = cyc();
            if (s_r16on && !(++every & 63)) {   /* the resampling again, hot, its state put back */
                static Rate16 keep;
                u32 best = ~0u, r, h0;
                keep = s_r16;
                for (r = 0; r < 3; r++) {
                    s_r16 = keep;
                    h0 = cyc(); (void)make(n); h0 = cyc() - h0;
                    if (r && h0 < best) best = h0;
                }
                s_r16 = keep;
                rs_hot += best / ((u32)n / (s_dec.stereo ? 2u : 1u)); rs_hotn++;
                a = cyc();
            }
            ask(PX_PMC, 2, 0, 0);
            a = cyc();
            k = make(n);
            b = cyc();
            ask(PX_PMC, 3, 0, 0);
            ask(PX_PMC, 4, 0, 0);
            c = cyc();
            put(s_fout, (u32)k);
            ask(PX_PMC, 5, 0, 0);
            c = cyc() - c + b;
            dec += a0 - s_tdec; mk += b - a; wr += c - b;
            frames += (u32)n / (s_dec.stereo ? 2u : 1u);
            if (frames >= (u32)s_dec.rate * 10) {
                static const char *const name[6] = { "[stages] kc/s dec ", " rd ", " xf ", " syn ", " rs ", " card " };
                char w[220];
                u32 per = frames / (u32)s_dec.rate, v[6], i, n = 0;   /* seconds of music */
                v[0] = dec; v[1] = g_mp3cyc[0]; v[2] = g_mp3cyc[1]; v[3] = g_mp3cyc[2]; v[4] = mk; v[5] = wr;
                for (i = 0; i < 6; i++) {
                    const char *t = name[i];
                    char d[12]; int m = 0; u32 x = v[i] / per / 1000;
                    while (*t) w[n++] = *t++;
                    do { d[m++] = (char)('0' + x % 10); x /= 10; } while (x);
                    while (m) w[n++] = d[--m];
                }
                w[n++] = '\n'; w[n] = 0;
                ask(PX_SAY, (u32)w, 0, 0);
                ask(PX_PMC, 255, per, 0);
                {   /* hot against in play: a granule's synthesis, a frame's resampling */
                    static const char *const nm[4] = { "[hot] syn/granule play ", " hot ", " rs/frame play ", " hot " };
                    u32 hv[4];
                    hv[0] = g_mp3cyc[3] ? g_mp3cyc[2] / g_mp3cyc[3] : 0; hv[1] = g_mp3cyc[5] ? g_mp3cyc[4] / g_mp3cyc[5] : 0;
                    hv[2] = mk / frames; hv[3] = rs_hotn ? rs_hot / rs_hotn : 0;
                    n = 0;
                    for (i = 0; i < 4; i++) {
                        const char *t = nm[i];
                        char d[12]; int m = 0; u32 x = hv[i];
                        while (*t) w[n++] = *t++;
                        do { d[m++] = (char)('0' + x % 10); x /= 10; } while (x);
                        while (m) w[n++] = d[--m];
                    }
                    w[n++] = '\n'; w[n] = 0;
                    rs_hot = rs_hotn = 0; g_mp3cyc[3] = g_mp3cyc[4] = g_mp3cyc[5] = 0;
                }
                ask(PX_SAY, (u32)w, 0, 0);
                dec = mk = wr = frames = 0; g_mp3cyc[0] = g_mp3cyc[1] = g_mp3cyc[2] = 0; (void)sec;
            }
        }
#else
        k = make(n);
        put(s_fout, (u32)k);
#endif
    }
}

static void order(void)
{
    static const char *const said[] = { "", "[player] a disc\n", "[player] pause or play on\n", "[player] stop\n",
                                        "[player] next\n", "[player] back\n", "[player] jump\n", "[player] files\n" };
    u32 o = M->order, a = M->a, i;
    M->done_n = M->order_n;
    if (o >= 1 && o <= PO_FILE) ask(PX_SAY, (u32)said[o], 0, 0);
    if (o == PO_FILE) {
        stop(0);
        s_n = M->ntracks <= PL_TRACKS ? M->ntracks : 0;
        s_whole = M->whole_len <= PL_DATA_SIZE ? M->whole_len : 0;
        if (s_whole && s_n > 1) s_n = 1;
        for (i = 0; i < s_n; i++) { s_lba[i] = M->lba[i]; s_len[i] = M->len[i]; s_song[i] = M->song[i] != 0; }
        if (a < s_n) file_start((int)a);
        return;
    }
    if (s_mode == 3 && o >= PO_PAUSE && o <= PO_SEEK) { file_order(o, a); return; }
    switch (o) {
    case PO_CD:
        stop(0);
        s_n = M->ntracks <= PL_TRACKS ? M->ntracks : 0;
        for (i = 0; i < s_n; i++) { s_num[i] = M->num[i]; s_lba[i] = M->lba[i]; s_len[i] = M->len[i]; }
        if (a < s_n) play_from((int)a, 0);
        break;
    case PO_PAUSE: pause_or_go(); break;
    case PO_STOP:  stop(0); break;
    case PO_NEXT:  if (s_mode) { if ((u32)s_cur + 1 < s_n) play_from(s_cur + 1, 0); else stop(0); } break;
    case PO_PREV:
        if (!s_mode) break;
        if (heard_ms() > 3000 || s_cur == 0) play_from(s_cur, 0);
        else play_from(s_cur - 1, 0);
        break;
    case PO_SEEK:  seek((s32)a); break;
    }
}

/* Read ahead while the card has room; on to the next track at the end of
 * one; stop once the last has played out. */
static void tend(void)
{
    s32 r;
    if (s_mode == 2) {
        if (!s_paused && s_held + (now() - s_t0) >= s_len[s_cur] * 40 / 3) {
            if ((u32)s_cur + 1 < s_n) by_drive(s_cur + 1, 0); else stop(0);
        }
        return;
    }
    if (s_asked && s_stale) {                        /* let what is no longer wanted arrive */
        if ((s32)ask(PX_CD_TAKE, (u32)(s_in + HIST * 2), CHUNK * BLOCK, 0) == -2) return;
        s_asked = 0; s_stale = 0;
    }
    if (s_mode != 1 || s_paused) return;
    if (s_asked) {
        r = (s32)ask(PX_CD_TAKE, (u32)(s_in + HIST * 2), CHUNK * BLOCK, 0);
        if (r == -2) return;                         /* still coming */
        if (r >= 0 && r < s_asked * BLOCK) { s_asked = 0; return; }   /* short: asked again */
        if (r < 0) {
            int sense = -16 - r;
            s_asked = 0;
            if (sense == 2) return;                  /* not ready: asked again next turn */
            if (sense == 5) { u32 at = heard_ms(); ask(PX_CLOSE, 0, 0, 0); by_drive(s_cur, at * 3 / 40); return; }
            stop(sense == 6 ? "The disc was changed." : "The CD will not read.");
            return;
        }
        {
            int nf = r / 4, k;
            s_at += (u32)s_asked;
            s_asked = 0;
            if (s_pass) {                            /* the disc's own bytes are the card's */
                ask(PX_WRITE, (u32)(s_in + HIST * 2), (u32)nf * 4u, 0);
                s_made += (u32)nf;
            } else {
                k = convert(nf);
                ask(PX_WRITE, (u32)s_out, (u32)k, 0);   /* it fits: room was asked for first */
                s_made += (u32)k / bpf();
            }
        }
    }
    if (s_at >= s_end) {                             /* this one read: the next, straight on */
        if (s_next == s_cur && (u32)s_next + 1 < s_n) {
            s_next++;
            s_next_from = s_made;
            s_at = s_lba[s_next]; s_end = s_at + s_len[s_next];
        }
        if (s_at >= s_end) {                         /* all read: stop once the card has played it out */
            if (ask(PX_QUEUED, 0, 0, 0)) s_dry_at = now();
            else if (now() - s_dry_at > loop_ms()) stop(0);
            return;
        }
    }
    if (ask(PX_SPACE, 0, 0, 0) < (CHUNK * FRAMES * s_rate / 44100 + 8) * bpf()) return;
    {
        u32 n = s_end - s_at < CHUNK ? s_end - s_at : CHUNK;
        if (ask(PX_CD_READ, s_at, n, 0)) s_asked = (int)n;
    }
}

void pl_main(void)
{
    hist_init();
    if (s_ib != DATA && !M->big_len) {   /* a page took the song's memory back for its scripts */
        s_ib = DATA; s_icap = PL_DATA_SIZE;
        if (s_mode == 3) stop("The song stopped: a page needed the memory.");
    }
    if (M->order_n != M->done_n) order();
    if (s_play_owed && ask(PX_CD_PLAY, s_owed_lba, s_owed_n, 0)) s_play_owed = 0;
    if (s_mode == 3) file_tend(); else tend();
    if (s_mode == 3) file_tell(); else tell();
    ask(PX_DONE, 0, 0, 0);
    for (;;) { }
}
