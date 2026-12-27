/* ===========================================================================
 * audio.c -- recorded sound, through the Sound Blaster's sample player.
 *
 * The FM chip makes notes; this plays samples -- a song from a module, an
 * mp3, the radio.  The Sound Blaster has a DSP that reads 8-bit samples
 * from memory by itself (DMA, channel 1) at a steady rate, and here it is
 * set looping around one 64 KB buffer forever.
 *
 * Nothing waits on the card's interrupt.  Instead the system timer, 250
 * times a second, asks the DMA controller where in the buffer the card is
 * reading now, and fills the part it has just finished with what apps
 * have queued, or silence when nothing is.  That way it does not matter
 * which IRQ the laptop's card was given, and a busy app only has to keep
 * the queue topped up: the queue holds about six seconds.
 *
 * Apps get it through the app interface (audio_open, audio_write, and so
 * on).  8-bit unsigned mono, at whatever rate the card manages nearest to
 * the one asked for.  While it plays, the FM music steps aside.
 *
 * The music player may ask for 16 bits (audio_wide): signed, low byte
 * first, up to 44.1 kHz, without the 8-bit hiss.  The 430CDT's ESS 688
 * does it in its own mode, set by its own registers, still on DMA channel
 * 1; a Sound Blaster 16 (the emulator's) by its 16-bit commands on
 * channel 5.  The loop is then gone round in 0.37 s, so a floppy read
 * through the BIOS is cut to half a track (disk.c, audio_loop_ms).
 *
 * The same card listens, too (audio_listen, audio_heard), though never
 * while it plays: the loop runs the other way, the card writing what it
 * hears into the buffer and the timer taking it out into the queue.  That
 * is how a cassette is read back.
 * ===========================================================================
 */
#include "flopos.h"
#include "io.h"

#define DMA_LEN   65536                  /* the card's loop: AUDIO_LOOP in app.h; ~1.5 s at 22 kHz stereo, so a BIOS floppy read (the clock stopped) ends long before it comes round; 0.37 s in 16 bits */
#define RING_LEN  524288                 /* what apps have queued: ~11 s of CD music */
#define GUARD     512                    /* stay this far behind the card: 2.9 ms in 16-bit stereo */

static u16 s_base;                       /* where the DSP answers, or 0    */
static int s_probed;
static u8  s_ver_hi, s_ver_lo;
static u8 *s_dma;
static u8 *s_ring;
static volatile u32 s_head, s_tail;      /* apps write at head, the timer reads at tail */

/* A copy four bytes at a time (the rest one at a time): the Pentium's data
 * cache takes no line for a write that misses, so each write to the ring or
 * the card's loop goes out on the bus by itself, and a byte at a time is
 * four times the writes. */
static void copy4(void *d, const void *s, u32 n)
{
    u32 w = n >> 2;
    __asm__ __volatile__("cld; rep movsl; movl %3, %%ecx; rep movsb"
                         : "+D"(d), "+S"(s), "+c"(w) : "g"(n & 3) : "memory");
}
static volatile u32 s_fill;              /* where in s_dma the timer writes next */
static volatile int s_on;                /* 1 playing, 2 listening         */
static int s_stereo_want, s_stereo;      /* asked for the next open; playing so */
static int s_hush_go;                    /* ess_go for ess_idle: says nothing */
static int s_wide_want, s_wide;          /* 16 bits: asked for; playing so, 1 the ESS's way, 2 the SB16's */
static u8  s_ess;                        /* an ESS AudioDrive answered          */
/* The 8-bit DMA channel the card reads from: 1, as the BIOS set it, or for
 * the ESS in 16 bits 3 (its setup offers 0, 1 and 3).  The floppy's is 2,
 * and the DMA controller serves the lower number first.  On 1, with music
 * in 16 bits (176 KB a second), the laptop's floppy reads failed: its
 * controller holds a single byte, and the card can keep it waiting past
 * the next one off the disk.  On 3 the floppy always goes first.  Tried
 * once, watched to move, else 1. */
static u8  s_ch = 1;
static int s_ch3 = -1;                   /* -1 not tried; 1 it plays there; 0 it does not */
#ifdef FLOPOS_AB
int g_ab_ch3;                            /* the laptop's A/B test: the ESS on DMA channel 3 */
#else
#define g_ab_ch3 0
#endif
#ifdef FLOPOS_AB
int g_ab_noexact;                         /* the laptop's A/B test for the pops: shell command exact */
#else
#define g_ab_noexact 0
#endif
static u8  s_b2_bios, s_b2_kept;         /* the ESS's channel as the BIOS chose it */
static u8  s_a1;                         /* the ESS's clock divider for the rate */
static u32 s_fsz = 1;                    /* bytes a frame: 1, 2 or 4            */
static u8  s_quiet = 0x80;               /* a silent byte: 0x80, or 0 in 16 bits */
static u32 s_rate;                       /* the card's own, which times everything */
static u32 s_said;                       /* the rate the music is made at: s_rate, or what rerate.c turns into it */
static int s_rer;                        /* rerate.c between: the ESS a hair fast; its places (481, 230), 0 none */
static const u8 *s_hit;                  /* gibson's last hit, and where it went */
static u32 s_hit_at, s_hit_n, s_hit_t;
static u8  s_gib_card, s_opening;       /* the card is gibson's own; a reopen under way */
static u8  s_gib_opening;                /* gibson is opening it: the music plays on */
static u8  s_idling;                     /* held quiet between sounds: the FM music plays on */
static void (*volatile s_feeder)(void);  /* an app's refill routine        */
static volatile int s_feeding;
static int s_source;                     /* listening to: 1 line-in, 0 the microphone */

#ifdef FLOPOS_TEST
/* ---- test build only: a pretend tape ------------------------------------
 * The emulator's card cannot record, so in a test build whatever is played
 * is also kept, and listening plays it back at the speed it was made: the
 * tape app can then be tried whole, saving and reading, with no recorder. */
#define PRETEND_LEN (22050u * 80u)             /* at most; less when the heap has less to give */
static u8 *s_pretend;
static u32 s_pretend_n, s_pretend_at, s_pretend_t0, s_pretend_len;

/* An emulator given far more memory than any FLOPOS machine has (the
 * bench's --mem 256): the tape lies above all that FLOPOS counts or uses,
 * and hours of it fit, enough for the longest backup.  Found by asking
 * the memory itself, four megabytes at a time.  0: there is none. */
#define PRETEND_FAR 0x04000000u                /* 64 MB */
static u32 pretend_far(void)
{
    u32 n = 0;
    while (n < 0x1C000000u) {                  /* 448 MB of tape at most */
        volatile u32 *p = (volatile u32 *)(PRETEND_FAR + n);
        wall_map(PRETEND_FAR + n, 0x400000u);
        p[0] = 0xC0FFEE42u; p[1] = ~0xC0FFEE42u;
        if (p[0] != 0xC0FFEE42u || p[1] != ~0xC0FFEE42u) break;
        n += 0x400000u;
    }
    return n;
}

static void pretend_record(const u8 *p, int n)
{
    int k;
    /* halloc stops the machine when there is no room (browzer, its pages
     * read, leaves less than this): no tape then, rather than no test. */
    if (!s_pretend) {
        u32 room = heap_total() - heap_used(), far = pretend_far();
        if (far) { s_pretend_len = far; s_pretend = (u8 *)PRETEND_FAR; }
        else {
            if (room < 262144u + 22050u * 20u) return;       /* under twenty seconds of it: no tape */
            s_pretend_len = room - 262144u < PRETEND_LEN ? room - 262144u : PRETEND_LEN;
            s_pretend = (u8 *)halloc(s_pretend_len);
        }
        serial_printf("[audio] a pretend tape of %u seconds\n", s_pretend_len / 22050u);
    }
    if (!s_pretend) return;
    for (k = 0; k < n && s_pretend_n < s_pretend_len; k++) s_pretend[s_pretend_n++] = p[k];
}

static void pretend_rewind(void)
{
    s_pretend_at = 0;
    s_pretend_t0 = ms_now();
}

static void pretend_tick(void)
{
    u32 upto = (ms_now() - s_pretend_t0) * (s_rate / 100u) / 10u;
    while (s_pretend_at < upto) {
        u32 next = (s_head + 1) % RING_LEN;
        u8 v = s_pretend_at < s_pretend_n ? s_pretend[s_pretend_at] : 0x80;
        if (next != s_tail) { s_ring[s_head] = v; s_head = next; }
        s_pretend_at++;
    }
}
#endif

/* ---- the DSP ---------------------------------------------------------------- */
/* 1 the ordinary reset; 3 lets an ESS take its own mode after (0xC6). */
static int dsp_reset_as(u16 b, u8 how)
{
    int i;
    outb((u16)(b + 6), how);
    for (i = 0; i < 10; i++) io_wait();          /* at least 3 us          */
    outb((u16)(b + 6), 0);
    for (i = 0; i < 2000; i++) {
        if (inb((u16)(b + 0xE)) & 0x80) return inb((u16)(b + 0xA)) == 0xAA;
        io_wait();
    }
    return 0;
}

static void dsp_w(u8 v)
{
    int t = 20000;
    while ((inb((u16)(s_base + 0xC)) & 0x80) && --t) io_wait();
    outb((u16)(s_base + 0xC), v);
}

static int dsp_r(void)
{
    int t = 20000;
    while (!(inb((u16)(s_base + 0xE)) & 0x80) && --t) io_wait();
    return t ? inb((u16)(s_base + 0xA)) : -1;
}

static int dsp_reset(u16 b) { return dsp_reset_as(b, 1); }

/* An ESS's own registers, in its own mode: written as two DSP bytes,
 * read back through 0xC0. */
static void ess_w(u8 reg, u8 v) { dsp_w(reg); dsp_w(v); }
static u8 ess_r(u8 reg) { int v; dsp_w(0xC0); dsp_w(reg); v = dsp_r(); return (u8)(v < 0 ? 0 : v); }

/* Is there a Sound Blaster, and where?  The usual places, in order. */
static void ess_idle(void);
int audio_probe(void)
{
    static const u16 bases[] = { 0x220, 0x240, 0x260, 0x280 };
    int i;
    if (s_probed) return s_base != 0;
    s_probed = 1;
    for (i = 0; i < 4; i++) {
        if (dsp_reset(bases[i])) {
            int hi, lo;
            s_base = bases[i];
            dsp_w(0xE1);                         /* its version            */
            hi = dsp_r(); lo = dsp_r();
            s_ver_hi = (u8)(hi < 0 ? 0 : hi);
            s_ver_lo = (u8)(lo < 0 ? 0 : lo);
            /* An ESS AudioDrive answers 0xE7 with 0x68 and 0x8n; any other
             * card with nothing (20 ms waited), and a reset puts it right. */
            dsp_w(0xE7);
            hi = dsp_r(); lo = hi < 0 ? -1 : dsp_r();
            s_ess = hi == 0x68 && lo >= 0 && (lo & 0xF0) == 0x80;
            dsp_reset(s_base);
            return 1;
        }
    }
    return 0;
}

/* 16 bits for the next audio_open: signed, low byte first, left and right
 * by turns in stereo, up to 44.1 kHz.  0 if this card has only 8. */
int audio_wide(int on)
{
    if (!audio_probe() || !(s_ess || s_ver_hi >= 4)) return s_wide_want = 0;
    return s_wide_want = on ? 1 : 0;
}


/* How long the card's loop lasts while it plays: what a trip to the BIOS,
 * which stops the clock and so the refilling, must stay well under.  0
 * when nothing plays. */
u32 audio_loop_ms(void) { return s_on == 1 && s_rate ? DMA_LEN * 1000u / (s_rate * s_fsz) : 0; }

/* The CD drive's own wire into the card, turned up: for a drive that
 * plays music by itself. */
void audio_cd_line(void)
{
    if (!audio_probe()) return;
    outb((u16)(s_base + 4), 0x22); outb((u16)(s_base + 5), 0xCC);   /* the whole card */
    outb((u16)(s_base + 4), 0x28); outb((u16)(s_base + 5), 0xCC);   /* the CD's line  */
}
/* Stereo for the next audio_open: left and right samples by turns.  A
 * Sound Blaster Pro (DSP 3) or later has it; 0 if this card hasn't. */
int audio_stereo(int on)
{
    if (!audio_probe() || s_ver_hi < 3) return s_stereo_want = 0;
    return s_stereo_want = on ? 1 : 0;
}

/* Where in s_dma the card is reading now: the DMA controller's current
 * address for channel 1, less where the buffer starts.  Read twice,
 * because the two halves can change between the reads. */
static u32 dma_pos(void)
{
    u32 a, b, start = (u32)s_dma & 0xFFFF;
    int i;
    if (s_wide == 2) {                           /* channel 5 counts words, address bits 1-16 */
        for (i = 0; i < 3; i++) {
            outb(0xD8, 0);
            a = inb(0xC4); a |= (u32)inb(0xC4) << 8;
            outb(0xD8, 0);
            b = inb(0xC4); b |= (u32)inb(0xC4) << 8;
            if (a == b || a + 1 == b) break;
        }
        b = ((b << 1) - ((u32)s_dma & 0x1FFFF)) & 0x1FFFF;
        return b < DMA_LEN ? b : 0;
    }
    /* The address comes a byte at a time while the card moves it on, four
     * bytes a burst: two readings must agree to within a few bytes, or one
     * of them was torn across a carry (256 bytes out -- the fill then wrote
     * over music not yet played, a skip heard as a pop).  If none agree,
     * the last good place stands. */
    for (i = 0; i < 8; i++) {
        u16 port = (u16)(s_ch * 2);
        u32 f = irq_save();                      /* the flip-flop is everyone's: the timer's, the floppy's */
        outb(0x0C, 0);
        a = inb(port); a |= (u32)inb(port) << 8;
        outb(0x0C, 0);
        b = inb(port); b |= (u32)inb(port) << 8;
        irq_restore(f);
        if (b >= a && b - a <= 32) break;
    }
    {
        static u32 last;
        if (i == 8) return last;
        b -= start;
        last = b < DMA_LEN ? b : 0;
        return last;
    }
}

/* gibson's key hit (sound.c), from the timer, at most a millisecond after
 * the key.  It goes in right where the card is about to read, HIT_LEAD
 * samples ahead (the loop below outruns the card many times over), not at
 * the end of what is queued, which is most of a second away.  A new key
 * first takes back what the last hit has not yet played, so each key cuts
 * the one before off.  It plays on gibson's own card, or over an app's
 * music (an app with a refill routine); never into sound an app writes
 * itself, and never while an app has asked for quiet (snd_hush), as
 * maelcum does while a tape runs. */
#define HIT_LEAD 16

static u8 s_hits_ok;                     /* the music player's card: hits go over it too */
static int s_parked;                     /* audio_park: playing silence, kept for the player */
static u8  s_a2;                         /* the ESS's filter clock register while music plays */
static u8  s_a2_parked;                  /* audio_park_still has moved it */
void audio_let_hits(void) { s_hits_ok = 1; }

/* In stereo each sample of the hit goes into both sides of a frame; at
 * 44 kHz (the hits are made for 22) into two frames running. */
static u32 s_hit_rep;
static void hit_add(u32 from, u32 to, int sign)
{
    u32 n = s_hit_rep * (s_stereo ? 2 : 1), k;
    for (; from < to; from++) {
        int h = sign * ((int)s_hit[from] - 128);
        for (k = 0; k < n; k++) {
            if (s_wide) {
                u8 *d = &s_dma[(s_hit_at + (from * n + k) * 2) % DMA_LEN];
                int x = (s16)(d[0] | d[1] << 8) + h * 256;
                if (x > 32767) x = 32767;
                if (x < -32768) x = -32768;
                d[0] = (u8)x; d[1] = (u8)((u32)x >> 8);
            } else {
                u8 *d = &s_dma[(s_hit_at + from * n + k) % DMA_LEN];
                int x = (int)*d + h;
                *d = (u8)(x < 0 ? 0 : x > 255 ? 255 : x);
            }
        }
    }
}

void audio_hit(const u8 *p, u32 n)
{
    u32 at, per;
    if (s_on != 1 || !(s_gib_card || s_feeder || s_hits_ok)) return;
    per = s_fsz * (s_rate > 33000 ? 2 : 1);      /* bytes a sample of the hit takes */
    if (n * per > DMA_LEN / 2) return;
    if (s_parked && s_a2_parked) { ess_w(0xA2, s_a2); s_a2_parked = 0; }   /* through the music's filter (audio_park_still) */
    at = (dma_pos() + HIT_LEAD * s_fsz) % DMA_LEN;
    at &= ~(s_fsz - 1);                  /* on a frame: left stays left */
    /* the last hit's unplayed rest; after 300 ms it has surely played, and
     * the buffer (a third of a second round, or more) must not be mistaken for it */
    if (s_hit && ms_now() - s_hit_t < 300) {
        u32 done = ((at + DMA_LEN - s_hit_at) % DMA_LEN) / per;
        if (done < s_hit_n) hit_add(done, s_hit_n, -1);
    }
    s_hit = p; s_hit_at = at; s_hit_n = n; s_hit_t = ms_now();
    s_hit_rep = s_rate > 33000 ? 2 : 1;
    hit_add(0, n, 1);
}

/* gibson wants the card (1) or is done with it (0).  It never takes the
 * card from an app, and closes only a card it opened itself. */
int audio_gibson(int want)
{
    if (!want) { if (s_gib_card) audio_close(); return 0; }
    if (s_on == 1) return 1;                     /* playing already          */
    if (s_on) return 0;                          /* listening to a tape      */
    {
        int keep = s_stereo_want, keep16 = s_wide_want;   /* an app's, asked for just before, are the app's */
        s_stereo_want = 0; s_wide_want = 0;
        s_gib_opening = 1;
        want = audio_open(22050);
        s_gib_opening = 0;
        s_stereo_want = keep; s_wide_want = keep16;
    }
    if (!want) return 0;                         /* no card                  */
    s_gib_card = 1;
    return 1;
}

/* From the timer: fill what the card has just played. */
u32 g_audio_gap_ms, g_audio_dry;
static u32 s_tick_at;
#define FADE 256                         /* frames: 6 ms at 44 kHz, to silence or from it */
#define LEAD 1024                        /* frames ahead of the DMA position the card may have fetched:
                                          * 23 ms; the ESS holds a few, an emulator's card reads in bursts */
static int s_music;                      /* the last fill was music, not silence */
static u32 s_fadein;                     /* frames still to fade in */
static int s_float;                      /* silence all round the loop: music comes in just ahead of the card */
static u32 s_float_end;                  /* ...but after the faded end, while the card is still short of it */
static u32 s_float_wait, s_float_have;   /* when the music waiting last grew (ms), and to what */
static int s_stream;                     /* the player's: music made as it goes, so it waits for enough */
#define START 4096                       /* frames in hand before music starts again: 93 ms, so it goes on */
static void fade_in(u32 at, u32 frames);
static void fade_out_tail(u32 pos);

/* ---- the lift ------------------------------------------------------------
 * The ESS's converter makes a small step each time a 16-bit wave passes
 * zero: on the laptop a quiet 1 kHz tone came out with a square wave's
 * buzz under it, 3, 5, 7 and 11 kHz at -68 to -86 dB, the same whatever
 * the tone's loudness, and gone when the same tone was lifted a little
 * above zero (laptop line-in, hushtest).  So while music plays its 16
 * bits are lifted by LIFT, and quiet music never crosses zero.  The lift
 * comes and goes slowly, a step of one every LIFT_SLOPE frames (93 ms
 * from nothing at 44 kHz), music or silence alike, so it is never a
 * click; the card is shut only after silence, with nothing lifted. */
#define LIFT       512                   /* -36 dB: 1.6% of the headroom    */
#define LIFT_SLOPE 8
static int s_lift, s_lift_n;             /* where it is now; frames to the next step */
#ifdef FLOPOS_AB
int g_ab_nolift;                         /* test builds: shell command lift */
#else
#define g_ab_nolift 0
#endif
static int lift_on(void) { return s_wide == 1 && !g_ab_nolift; }
static int lift_next(int want)           /* this frame's lift, on its way to want */
{
    if (s_lift != want && ++s_lift_n >= LIFT_SLOPE) { s_lift_n = 0; s_lift += s_lift < want ? 1 : -1; }
    return s_lift;
}
/* Frames of silence at `at`: lifted as far as the lift still is. */
static void quiet_fill(u32 at, u32 n)
{
    u32 k, j, ch = s_stereo ? 2 : 1;
    if (!lift_on() || !s_lift) { memset8(s_dma + at, s_quiet, n); return; }
    for (k = 0; k < n; k += s_fsz) {
        int v = lift_next(0);
        for (j = 0; j < ch; j++) { s_dma[at + k + j * 2] = (u8)v; s_dma[at + k + j * 2 + 1] = (u8)((u32)v >> 8); }
    }
}
/* Frames of music just written at `at`: lifted, on the way up to LIFT. */
static void lift_music(u32 at, u32 n)
{
    u32 k, j, ch = s_stereo ? 2 : 1;
    if (!lift_on()) return;
    for (k = 0; k < n; k += s_fsz) {
        int l = lift_next(LIFT);
        for (j = 0; j < ch; j++) {
            u8 *p = s_dma + at + k + j * 2;
            s32 v = (s16)(u16)(p[0] | (p[1] << 8)) + l;
            if (v > 32767) v = 32767;
            p[0] = (u8)v; p[1] = (u8)((u32)v >> 8);
        }
    }
}

void audio_tick(void)
{
    u32 pos, upto;
    if (!s_on) { s_tick_at = 0; return; }
    if (s_on == 1) {                     /* how long since the last fill */
        u32 now = ms_now();
        u32 gap = now - s_tick_at, loop = audio_loop_ms();
        if (s_tick_at && gap > g_audio_gap_ms) g_audio_gap_ms = gap;
        if (s_tick_at && loop && gap >= loop) g_audio_dry++;   /* round the whole loop unfed: old sound again */
        s_tick_at = now;
    }
#ifdef FLOPOS_TEST
    if (s_on == 2) { pretend_tick(); return; }
#endif
    pos = dma_pos();
    if (s_on == 2) {
        /* Listening: take what the card has written since last time.  If
         * nobody has collected for six seconds the newest is dropped. */
        (void)inb((u16)(s_base + 0xE));          /* its interrupt, answered, should it wait on that */
        while (s_fill != pos) {
            u32 next = (s_head + 1) % RING_LEN;
            if (next != s_tail) { s_ring[s_head] = s_dma[s_fill]; s_head = next; }
            s_fill = (s_fill + 1) % DMA_LEN;
        }
        return;
    }
    upto = (pos + DMA_LEN - GUARD) % DMA_LEN;
    if (s_wide == 2) (void)inb((u16)(s_base + 0xF));   /* the SB16's 16-bit interrupt, answered */
    /* Whole frames (left then right, each low byte first, in 16 bits): the
     * queue holds only whole ones, both ends start at 0, and a frame not
     * all come is never taken, so the sides never trade places, nor the
     * two halves of a sample.  In runs, as long as both buffers allow;
     * silence once the queue is empty, the music faded out into it and in
     * again after, so a gap is a gap and not a click.  The fade waits
     * until the card is near the end of what it has (more may come in
     * time, and then nothing was heard), with room for a card that reads
     * in bursts.  In the silence the next music is put just ahead of the
     * card, not a whole loop round, once there is enough to go on with. */
    upto &= ~(s_fsz - 1);
    if (s_float) {
        u32 have = (s_head + RING_LEN - s_tail) % RING_LEN & ~(s_fsz - 1);
        if (have != s_float_have) { s_float_have = have; s_float_wait = ms_now(); }
        if (!have || (have < START * s_fsz && (s32)(ms_now() - s_float_wait) < (s_stream ? 300 : 40))) {   /* music waits for more while more comes; a short sound is all there */
            while (s_fill != upto) {                         /* what it has played, silence again */
                u32 n = (upto > s_fill ? upto : DMA_LEN) - s_fill;
                quiet_fill(s_fill, n);
                s_fill = (s_fill + n) % DMA_LEN;
            }
            return;
        }
        s_float_wait = s_float_have = 0;
        {   /* the card's own place, not the clock's guess: some cards read in bursts */
            u32 ahead = (s_float_end + DMA_LEN - pos) % DMA_LEN / s_fsz;
            s_fill = ahead >= FADE && ahead <= 2 * LEAD + FADE ? s_float_end : ((pos & ~(s_fsz - 1)) + LEAD * s_fsz) % DMA_LEN;
        }
        s_float = 0;
    }
    while (s_fill != upto) {
        u32 n = (upto > s_fill ? upto : DMA_LEN) - s_fill;
        u32 have = (s_head + RING_LEN - s_tail) % RING_LEN;
        have &= ~(s_fsz - 1);
        if (!have) {
            if (s_music) {
                u32 pend = (s_fill + DMA_LEN - pos) % DMA_LEN / s_fsz;
                if (pend > 2 * LEAD + FADE) return;          /* not yet: more may come */
                fade_out_tail(pos);
                s_music = 0; s_fadein = FADE; g_audio_dry++;
                s_float_end = s_fill;
            }
            while (s_fill != upto) {                         /* silence, all the rest round */
                n = (upto > s_fill ? upto : DMA_LEN) - s_fill;
                quiet_fill(s_fill, n);
                s_fill = (s_fill + n) % DMA_LEN;
            }
            s_float = 1;
            return;
        }
        if (n > have) n = have;
        if (n > RING_LEN - s_tail) n = RING_LEN - s_tail;
        copy4(s_dma + s_fill, s_ring + s_tail, n);
        if (s_fadein) fade_in(s_fill, n / s_fsz);
        lift_music(s_fill, n);
        s_music = 1;
        s_tail = (s_tail + n) % RING_LEN;
        s_fill = (s_fill + n) % DMA_LEN;
    }
}

/* ---- fades ---------------------------------------------------------------
 * A frame at `at` in the loop, times num/den: 16 bits signed, or 8 bits
 * around 128.  Frames never straddle the loop's end. */
static void scale_frame(u32 at, u32 num, u32 den)
{
    u32 j, ch = s_stereo ? 2 : 1;
    for (j = 0; j < ch; j++) {
        if (s_wide) {
            u8 *p = s_dma + at + j * 2;
            s32 c = lift_on() ? s_lift : 0;   /* around the lift, which moves slowly enough to be one here */
            s32 v = (s16)(u16)(p[0] | (p[1] << 8)) - c;
            v = v * (s32)num / (s32)den + c;
            p[0] = (u8)v; p[1] = (u8)((u32)v >> 8);
        } else {
            u8 *p = s_dma + at + j;
            *p = (u8)(((s32)*p - 128) * (s32)num / (s32)den + 128);
        }
    }
}

/* The first frames after a quiet start, from nothing up. */
static void fade_in(u32 at, u32 frames)
{
    while (frames-- && s_fadein) {
        scale_frame(at, FADE - s_fadein, FADE);
        s_fadein--;
        at = (at + s_fsz) % DMA_LEN;
    }
}

/* The music just before s_fill, not yet played, down to nothing: the queue
 * has run out (or the music was paused), and silence follows. */
static void fade_out_tail(u32 pos)
{
    u32 ahead = (s_fill + DMA_LEN - pos) % DMA_LEN / s_fsz, k, n = FADE, at;
    if (ahead <= LEAD) return;
    if (n > ahead - LEAD) n = ahead - LEAD;
    at = (s_fill + DMA_LEN - n * s_fsz) % DMA_LEN;
    for (k = 0; k < n; k++) scale_frame((at + k * s_fsz) % DMA_LEN, n - 1 - k, n);
}

/* Paused, or a jump: the card plays on, but silence, faded into within a
 * few milliseconds; the queue is dropped.  No reset, so no pop: the
 * player's next PX_OPEN takes the card up again where it is. */
void audio_park(void)
{
    u32 f = irq_save(), pos, at, k, rest;
    if (s_on != 1) { irq_restore(f); return; }
    pos = dma_pos() & ~(s_fsz - 1);
    at = (pos + LEAD * s_fsz) % DMA_LEN;         /* what the card has not fetched yet */
    for (k = 0; k < FADE; k++) scale_frame((at + k * s_fsz) % DMA_LEN, FADE - 1 - k, FADE);
    at = (at + FADE * s_fsz) % DMA_LEN;
    s_float = 1; s_float_end = at;               /* the next music after the fade, or just ahead of the card */
    s_fill = (pos + DMA_LEN - GUARD) % DMA_LEN;  /* all round written: the fill keeps silencing what is played */
    rest = (pos + DMA_LEN - at) % DMA_LEN;       /* the rest of the loop, all of it ahead */
    while (rest) {
        u32 m = DMA_LEN - at < rest ? DMA_LEN - at : rest;
        quiet_fill(at, m);
        at = (at + m) % DMA_LEN; rest -= m;
    }
    s_head = s_tail = 0;
    if (s_rer) rerate_start(s_stereo ? 2 : 1, s_rer);   /* what it held goes with the queue */
    s_music = 0; s_fadein = FADE; s_float_wait = s_float_have = 0;
    s_parked = 1;
    irq_restore(f);
}

int audio_parked(void) { return s_on == 1 && s_parked; }

/* Parked a while at 22,096 (an mp3 paused or stopped): the filter's clock
 * goes to a sixth of the crystal's, which the sample clock is a whole
 * multiple of.  At the eighth the music plays through, a 5.5 kHz whistle
 * stood in the silence one start in eight, at -71 dB (laptop line-in);
 * at the sixth, ten pauses: nine at the floor, one with it at -90 dB.
 * Moving the clock makes no click (twelve moves each way, none over the
 * line's own noise).  Only silence may pass the filter there: it is open
 * to 14.5 kHz and would let the music's mirror above 11 kHz through, so
 * audio_unpark puts the music's clock back before any music follows.
 * The player calls this 300 ms into a pause or a stop; a jump is over
 * sooner and never gets here (three jumps, none did).  A key's sound or
 * a chime over the parked card (audio_hit, from the timer) is no silence:
 * it gets the music's clock back first, and the sixth returns once it has
 * played. */
#define PARK_A2 250
void audio_park_still(void)
{
    if (s_on != 1 || !s_parked || s_wide != 1 || s_rate != 22096 || s_a2_parked) return;
    {
        u32 f = irq_save();              /* audio_hit writes the same register */
        if (!s_hit || ms_now() - s_hit_t > s_hit_n / 22 + 300) { ess_w(0xA2, PARK_A2); s_a2_parked = 1; }
        irq_restore(f);
    }
}

/* The player's music, made as it goes: it starts (and starts again after a
 * pause, a jump or a dry spell) only with 93 ms in hand, so the first
 * piece is not played alone. */
void audio_streamed(void)
{
    u32 f = irq_save();
    s_stream = 1;
    if (s_on == 1 && !s_music && !s_float) {
        s_float = 1; s_float_end = dma_pos() & ~(s_fsz - 1);   /* not after it: just ahead of the card */
        s_float_wait = s_float_have = 0;
    }
    irq_restore(f);
}

/* Taken up again after audio_park: its rate, as audio_open says it. */
int audio_unpark(void)
{
    if (!audio_parked()) return 0;
    s_parked = 0;
    if (s_a2_parked) { u32 f = irq_save(); ess_w(0xA2, s_a2); s_a2_parked = 0; irq_restore(f); }   /* the music's filter again */
    return (int)s_said;
}

static void mix(u8 reg, u8 v)
{
    outb((u16)(s_base + 4), reg);
    outb((u16)(s_base + 5), v);
}

/* The volume of everything the card plays from memory (music, apps'
 * sound, gibson), on its own mixer, so it costs the processor nothing:
 * an SB Pro has 8 steps, 0 silent to 7 full; both sides alike. */
static int s_vol = 7;
static u8 vol_reg(void) { u8 n = (u8)(s_vol << 1); return (u8)(n << 4 | n); }
int audio_volume(int by)
{
    s_vol += by;
    if (s_vol < 0) s_vol = 0;
    if (s_vol > 7) s_vol = 7;
    if (by && audio_probe()) { mix(0x04, vol_reg()); if (s_ess) mix(0x14, vol_reg()); }   /* 0x14: the ESS's own, 4 bits a side */
    return s_vol * 100 / 7;
}

/* The buffers, the rate and a fresh DSP, for playing or for listening.
 * Returns the DSP's time constant for the rate, or 0. */
/* Shut in the Sound Blaster's way, the laptop's ESS 688 lets a hum and
 * a buzz 45 dB louder than its silence through to the loudspeaker
 * (recorded from its headphone socket, the mixer's every input turned
 * off made no difference).  Set up in its own mode and stopped, it is
 * as quiet as playing nothing.  So between sounds it is held so. */
static int s_idle;
/* Held, the card still whistled now and then: 11,047 Hz at -83 dB in two
 * or three holds of ten, steady for as long as the hold lasted.  Its
 * clocks beat.  The sample clock, the output filter's clock (a switched
 * filter: the crystal's 7.16 MHz over n, register A2 = 256 - n) and a
 * third inside the chip (the crystal over 7) all come off one crystal,
 * and wherever one is not a whole number of samples long the difference
 * comes out as a tone; how the dividers happen to start decides how
 * loud.  At 44,192 a second (the crystal over 162) with n = 4, half the
 * filter's clock is 20.25 samples: a tone at a quarter of the rate.  The
 * third clock gave 6,312 and 12,625 Hz, a seventh and two sevenths.
 * So the hold ends on clocks that all divide evenly: 28,409 a second
 * (the crystal over 252 = 4 x 9 x 7) and n = 3, written once the card
 * has stopped (before, the filter's change itself left a tone).  Laptop
 * line-in, ten holds of ten after music: all three tones at the floor
 * (the whistle had stood 50 dB over it).  Stepping n moved the tone as
 * the sum says (5: 8,837 Hz; 8: 5,523). */
#define HOLD_A1 228                      /* 795,455 / 28 */
#define HOLD_A2 253
static void ess_go(void);
static u32 get_ready(int rate);
static void ess_idle(void)
{
    u32 i, t;
    if (!s_ess || !s_base || s_on || s_opening) return;   /* not when another sound opens next */
    s_stereo_want = 1; s_wide_want = 1;
    s_idling = 1;
    t = get_ready(44100);
    s_idling = 0;
    if (!t) return;
    s_rer = 0;
    for (i = 0; i < DMA_LEN; i++) s_dma[i] = 0;
    s_hush_go = 1;
    ess_go();
    s_hush_go = 0;
    t = tsc32(); while (tsc32() - t < (g_cpu_mhz ? g_cpu_mhz : 100) * 20000u) io_wait();   /* 20 ms of zeros played */
    ess_w(0xB8, 0x00);                           /* still, in its own mode */
    ess_w(0xA1, HOLD_A1);                        /* and its clocks where they cannot whistle */
    ess_w(0xA2, HOLD_A2);
    if (s_ch == 3) ess_w(0xB2, s_b2_bios);
    outb(0x0A, (u8)(0x04 | s_ch));
    s_ch = 1;
    s_wide = 0; s_fsz = 1; s_quiet = 0x80; s_stereo = 0;
    for (i = 0; i < DMA_LEN; i++) s_dma[i] = 0x80;
    s_idle = 1;
}

/* At boot, once memory is to be had: the card held quiet from the start. */
void audio_still(void)
{
    static int said;
    if (!audio_probe()) return;
    ess_idle();
    if (s_idle && !said) { said = 1; serial_printf("[audio] the ESS held quiet between sounds\n"); }
}

static u32 get_ready(int rate)
{
    u32 tc, i;
    if (!s_dma) {
        u8 *p = (u8 *)halloc(DMA_LEN * 2);
        if (!p) return 0;
        /* Its own 64 KB block, exactly one of the DMA controller's 64 KB
         * pages, which it cannot carry an address across. */
        s_dma = (u8 *)(((u32)p + DMA_LEN - 1) & ~(u32)(DMA_LEN - 1));
        s_ring = (u8 *)halloc(RING_LEN);
        if (!s_ring || (u32)s_dma + DMA_LEN > 0x1000000u) { s_dma = 0; return 0; }
    }
    if (s_idle) { dsp_reset(s_base); s_idle = 0; }   /* out of the quiet hold */
    if (rate < 4000) rate = 4000;
    s_rer = 0;
    s_stereo = s_stereo_want;
    s_stereo_want = 0;
    s_wide = s_wide_want ? (s_ess ? 1 : 2) : 0;
    s_wide_want = 0;
    s_fsz = (s_stereo ? 2u : 1u) << (s_wide ? 1 : 0);
    s_quiet = s_wide ? 0x00 : 0x80;
    if (s_wide) {
        if (rate > 44100) rate = 44100;
        tc = 1;
        s_rate = (u32)rate;                      /* the SB16 takes it exactly */
        if (s_wide == 1) {                       /* the ESS: its 14.31818 MHz crystal over 18 (795,455) above 22 kHz, over 36 under, divided */
            u32 d;
            if (rate > 22000) { d = (795455u + (u32)rate / 2) / (u32)rate; s_a1 = (u8)(256 - d); s_rate = (795455u + d / 2) / d; }
            else { d = (397727u + (u32)rate / 2) / (u32)rate; s_a1 = (u8)(128 - d); s_rate = (397727u + d / 2) / d; }
            /* 44,100, 22,050 and 11,025 come out 481/480 fast, 24,000 230/229: rerate.c makes it up */
            s_rer = g_ab_noexact ? 0 : rate == 24000 ? 230 : rate == 44100 || rate == 22050 || rate == 11025 ? 481 : 0;
        }
#ifdef FLOPOS_TEST_RERATE
        if (s_wide == 2 && (rate == 44100 || rate == 22050 || rate == 11025 || rate == 24000)) {   /* the test build plays the SB16 as fast as the ESS */
            s_rer = rate == 24000 ? 230 : 481;
            s_rate = ((u32)rate * (u32)s_rer + (u32)s_rer / 2) / (u32)(s_rer - 1);
        }
#endif
    } else {
        if (rate > 22050) rate = 22050;          /* the ordinary-speed limit */
        /* In stereo the card takes two bytes a sample: the clock runs twice as fast. */
        tc = 256 - 1000000u / ((u32)rate << s_stereo);
        s_rate = (1000000u / (256 - tc)) >> s_stereo;
    }

    s_said = s_rer ? (u32)rate : s_rate;
    if (s_rer) rerate_start(s_stereo ? 2 : 1, s_rer);
    for (i = 0; i < DMA_LEN; i++) s_dma[i] = s_quiet;
    s_lift = s_lift_n = 0;
    s_head = s_tail = 0;
    s_hit = 0;                                   /* no hit to take back in a fresh buffer */
    s_fill = 0;
    s_float = 0;

    if (!s_gib_opening && !s_idling) snd_fx_begin();   /* the FM music steps aside (not for gibson, nor the quiet hold) */
    dsp_reset(s_base);
    return tc;
}

/* Set the DMA controller looping round the buffer on channel 1. */
/* mode names channel 1; the loop goes on s_ch's.  The flip-flop is the
 * floppy's too (fdc.c): nothing may come between its reset and the bytes. */
static void loop_dma(u8 mode)
{
    u32 a = (u32)s_dma, f = irq_save();
    outb(0x0A, (u8)(0x04 | s_ch));               /* mask the channel       */
    outb(0x08, 0x10);                            /* turn about, not first come: channel 1 below
                                                  * the floppy's 2 once served.  Fixed, the card
                                                  * filling its own store kept 2 waiting, and on the
                                                  * laptop every floppy read came up short */
    outb(0x0C, 0x00);
    outb(0x0B, (u8)((mode & 0xFC) | s_ch));      /* single, auto-init      */
    outb((u16)(s_ch * 2), (u8)a); outb((u16)(s_ch * 2), (u8)(a >> 8));
    outb(s_ch == 3 ? 0x82 : 0x83, (u8)(a >> 16));   /* the page            */
    outb(0x0C, 0x00);
    outb((u16)(s_ch * 2 + 1), (u8)(DMA_LEN - 1)); outb((u16)(s_ch * 2 + 1), (u8)((DMA_LEN - 1) >> 8));
    outb(0x0A, s_ch);                            /* and unmask it          */
    irq_restore(f);
}

/* An SB Pro takes stereo bytes left, right, left... but may start on
 * either side; one silent byte played alone first puts it on the left
 * (Creative's own advice).  Played single-cycle, then waited out: a byte
 * at the slowest rate is a quarter of a millisecond. */
static void first_byte(void)
{
    int t;
    outb(0x0A, 0x05);                            /* mask channel 1         */
    outb(0x0C, 0x00);
    outb(0x0B, 0x49);                            /* single, once, ch 1     */
    outb(0x02, (u8)(u32)s_dma); outb(0x02, (u8)((u32)s_dma >> 8));
    outb(0x83, (u8)((u32)s_dma >> 16));
    outb(0x0C, 0x00);
    outb(0x03, 0); outb(0x03, 0);                /* one byte (s_dma[0], silence) */
    outb(0x0A, 0x01);
    dsp_w(0x14); dsp_w(0); dsp_w(0);             /* 8-bit, single-cycle, one byte */
    for (t = 0; t < 3000; t++) {                 /* until the count runs out */
        u8 lo, hi;
        outb(0x0C, 0x00);
        lo = inb(0x03); hi = inb(0x03);
        if (lo == 0xFF && hi == 0xFF) break;
        io_wait();
    }
    for (t = 0; t < 300; t++) io_wait();         /* and the card has played it */
    (void)inb((u16)(s_base + 0xE));              /* its interrupt, answered */
}

/* The ESS in its own mode, 16 bits: its registers in the order its maker
 * gives, the DMA controller looping on channel 3 (s_ch), else 1. */
static void ess_go(void)
{
    u16 n = (u16)(0x10000u - DMA_LEN / 2);       /* the block, half the loop, counted up to 0 */
    u8 b2;
    dsp_reset_as(s_base, 3);
    dsp_w(0xC6);                                 /* its own mode           */
    ess_w(0xA1, s_a1);                           /* the rate               */
    /* Its filter: at 90% of half the rate.  But the filter's clock and the
     * sample clock come off one crystal and whistle where the one is not a
     * whole multiple of the other (ess_idle has the sums): at 44,192 the
     * rule's quarter of the crystal's 7.16 MHz gave an 11 kHz tone at -72 dB
     * in two starts of ten.  A third leaves it at the floor (nine starts of
     * ten; -98 dB in the tenth), the treble the same within half a dB up
     * to 20 kHz (laptop line-in, test tones). */
    s_a2 = (u8)(256 - (s_rate == 44192 ? 3 : 7160000u / (s_rate * 9 / 20 * 82)));
    s_a2_parked = 0;
    ess_w(0xA2, s_a2);
    ess_w(0xB8, 0x04);                           /* auto-init, playing     */
    ess_w(0xA8, (u8)((ess_r(0xA8) & 0xFC) | (s_stereo ? 1 : 2)));
    ess_w(0xB9, 0x02);                           /* four bytes a request   */
    ess_w(0xB6, 0x00);                           /* signed                 */
    ess_w(0xB7, 0x71);
    ess_w(0xB7, s_stereo ? 0xBC : 0xF4);         /* 16 bits, stereo or mono */
    ess_w(0xB1, (u8)((ess_r(0xB1) & 0x0F) | 0x50));
    if (!s_b2_kept) { s_b2_bios = ess_r(0xB2); s_b2_kept = 1; }
    b2 = s_b2_bios;
    b2 = (u8)((b2 & ~0x0C) | 0x08);              /* bits 3-2: 01 channel 0, 10 channel 1, 11 channel 3 */
    s_ch = 1;                                    /* channel 1, where it sounded right; on 3 (ECP's on many laptops) it crackled */
    if (g_ab_ch3 && s_ch3) { b2 |= 0x0C; s_ch = 3; }
    ess_w(0xB2, (u8)((b2 & 0x0F) | 0x50));
    dsp_w(0xD1);                                 /* speaker on             */
    loop_dma(0x59);
    ess_w(0xA4, (u8)n); ess_w(0xA5, (u8)(n >> 8));
    ess_w(0xB8, 0x05);                           /* go                     */
    if (s_ch3 < 0 && s_ch == 3) {              /* the first time on 3: is it reading? */
        u32 c0 = tsc32(), moved = 0, wait = (g_cpu_mhz ? g_cpu_mhz : 100) * 30000u;   /* 30 ms */
        while (tsc32() - c0 < wait) if ((moved = dma_pos()) >= 1024) break;
        s_ch3 = moved >= 1024;
        serial_printf("[audio] ess on DMA channel 3: %s\n", s_ch3 ? "it reads there" : "it does not read there; channel 1");
        if (!s_ch3) { ess_w(0xB8, 0x00); outb(0x0A, 0x07); ess_go(); return; }
    }
    if (!s_hush_go) serial_printf("[audio] ess: 16 bits at %u a second, %s, DMA channel %u; a1 %x b1 %x b2 %x\n", s_rate,
                  s_stereo ? "stereo" : "mono", (u32)s_ch, (u32)s_a1, (u32)ess_r(0xB1), (u32)ess_r(0xB2));
}

/* A Sound Blaster 16: 16 bits on DMA channel 5, which counts in words. */
static void sb16_go(void)
{
    u32 a = (u32)s_dma, words = DMA_LEN / 2, block = words / 2 - 1;
    outb(0xD4, 0x05);                            /* mask channel 5         */
    outb(0xD8, 0x00);
    outb(0xD6, 0x59);                            /* single, auto-init, memory to card */
    outb(0xC4, (u8)(a >> 1)); outb(0xC4, (u8)(a >> 9));
    outb(0x8B, (u8)((a >> 16) & 0xFE));          /* the page: bits 17-23   */
    outb(0xD8, 0x00);
    outb(0xC6, (u8)(words - 1)); outb(0xC6, (u8)((words - 1) >> 8));
    outb(0xD4, 0x01);                            /* and unmask it          */
    dsp_w(0x41); dsp_w((u8)(s_rate >> 8)); dsp_w((u8)s_rate);
    dsp_w(0xB6); dsp_w(s_stereo ? 0x30 : 0x10);  /* 16 bits, auto-init, signed */
    dsp_w((u8)block); dsp_w((u8)(block >> 8));
    serial_printf("[audio] sb16: 16 bits at %u a second, %s\n", s_rate, s_stereo ? "stereo" : "mono");
}

int audio_open(int rate)
{
    u32 tc;

    if (!audio_probe()) return 0;
    s_opening = 1;
    if (s_on) audio_close();
    s_opening = 0;
    s_gib_card = 0;
    s_parked = 0; s_music = 0; s_fadein = FADE;  /* the very first samples, faded in too */
    s_stream = 0;
    tc = get_ready(rate);
    if (!tc) return 0;
    if (s_wide == 1) ess_go();
    else dsp_w(0xD1);                            /* speaker on             */

    /* Mixer, for the cards that have one: samples up, and the master a
     * step below full, so the laptop's own amplifier is not driven into
     * clipping. */
    mix(0x22, 0xCC);
    mix(0x04, vol_reg());                        /* the volume chosen (audio_volume) */
    if (s_ess) mix(0x14, vol_reg());
    if (s_wide) {
        if (s_wide == 2) sb16_go();
        s_on = 1;
        return (int)s_said;
    }

    mix(0x0E, s_stereo ? 0x22 : 0x00);           /* SB Pro: stereo, and its filter off for it */
    if (s_stereo) first_byte();

    loop_dma(0x59);                              /* memory to card         */
    dsp_w(0x40); dsp_w((u8)tc);                  /* the rate               */
    dsp_w(0x48); dsp_w((u8)((DMA_LEN / 2 - 1) & 0xFF)); dsp_w((u8)((DMA_LEN / 2 - 1) >> 8));
    /* Over about 23,000 bytes a second only high-speed mode keeps up;
     * it takes no more commands until the reset that stops it. */
    dsp_w((s_stereo && s_rate * 2 > 23000) ? 0x90 : 0x1C);   /* 8-bit, auto-init, go */
    s_on = 1;
    return (int)s_rate;
}

/* ---- listening -----------------------------------------------------------
 * The card records instead of playing; it cannot do both.  source is 1
 * for the line-in socket, 0 for the microphone.  Returns the rate it got,
 * or 0.  What it hears is also passed on to the loudspeaker, so a tape
 * can be heard while it is read.  audio_close ends it. */
int audio_listen(int rate, int source)
{
    u32 tc;

    if (!audio_probe()) return 0;
    s_opening = 1;
    if (s_on) audio_close();
    s_opening = 0;
    s_gib_card = 0;
    s_wide_want = 0;                             /* it hears in 8 bits     */
    tc = get_ready(rate);
    if (!tc) return 0;
    dsp_w(0xD3);                                 /* its own player: quiet  */

    /* Mixer: which socket, with the card's input filter out of the way
     * (it would dull the tones); that socket up, and the master as for
     * playing. */
    mix(0x0C, source ? 0x26 : 0x20);
    mix(source ? 0x2E : 0x0A, source ? 0xCC : 0x06);
    mix(0x22, 0xCC);

    loop_dma(0x55);                              /* card to memory         */
    dsp_w(0x40); dsp_w((u8)tc);
    dsp_w(0x48); dsp_w((u8)((DMA_LEN / 2 - 1) & 0xFF)); dsp_w((u8)((DMA_LEN / 2 - 1) >> 8));
    dsp_w(0x2C);                                 /* 8-bit, auto-init, listen */
    s_source = source;
#ifdef FLOPOS_TEST
    pretend_rewind();
#endif
    s_on = 2;
    serial_printf("[audio] listening to the %s at %u a second\n", source ? "line-in" : "microphone", s_rate);
    return (int)s_rate;
}

/* What has been heard since the last call, oldest first: up to max. */
int audio_heard(u8 *out, int max)
{
    int n = 0;
    if (s_on != 2) return 0;
    while (n < max && s_tail != s_head) { out[n++] = s_ring[s_tail]; s_tail = (s_tail + 1) % RING_LEN; }
    return n;
}

/* ---- refilling, at interrupt time ---------------------------------------
 * A player cannot rely on being asked for more when it is convenient for
 * it: the app may be drawing, or waiting on the network, for longer than
 * the queue lasts.  So, the way the Mac's Sound Manager did it, the app
 * hands over a refill routine and the timer calls it whenever the queue
 * has room.  It runs after the interrupt is acknowledged, with interrupts
 * back on, so the clock, the keys and the network card carry on around
 * it; never inside itself; and with the floating-point unit's state saved,
 * since decoders use it and so may whatever it interrupted. */
void audio_feeder(void (*fn)(void))
{
    s_feeder = fn;
    if (!fn) s_feeding = 0;              /* an app closed in the middle of a refill */
}

static volatile u32 s_feed_us;           /* spent in the refill, so far: microseconds, so it never wraps */

void audio_deferred(void)
{
    static u8 fpu[128] __attribute__((aligned(16)));
    void (*fn)(void) = s_feeder;
    u32 t0;
    if (!fn || s_feeding || s_on != 1 || audio_space() < 2048) return;
    s_feeding = 1;
    t0 = g_cpu_mhz ? tsc32() : 0;
    __asm__ __volatile__("fnsave %0" : "=m"(fpu));
    __asm__ __volatile__("sti");
    fn();
    __asm__ __volatile__("cli");
    __asm__ __volatile__("frstor %0" : : "m"(fpu));
    if (g_cpu_mhz) s_feed_us += (tsc32() - t0) / g_cpu_mhz;
    s_feeding = 0;
}

/* Twice a minute while sound plays, down the serial wire: what share of
 * the machine the refill took, and how many frames the screen drew a
 * second -- the two numbers that say whether playing costs the screen
 * anything.  Nothing when the refill took next to nothing, as it does
 * when a program decodes for itself.  From the main loop, not the
 * interrupt. */
void audio_tell(u32 fps)
{
    static u32 at, us0;
    u32 now = ms_now(), pm;
    if (s_on != 1 || !g_cpu_mhz) { at = 0; return; }
    if (!at) { at = now; us0 = s_feed_us; return; }
    if (now - at < 30000) return;
    pm = (s_feed_us - us0) / (now - at);       /* thousandths */
    if (pm) serial_printf("[audio] decoding took %u.%u%% of the machine; the screen drew %u frames a second\n", pm / 10u, pm % 10u, fps);
    at = now;
    us0 = s_feed_us;
}

int audio_space(void)
{
    u32 used = (s_head + RING_LEN - s_tail) % RING_LEN, room = RING_LEN - 1 - used;
    if (s_rer && s_on == 1) {            /* what may be written: 480 frames for 481 kept (229 for 230), and a few to spare */
        u32 fr = room / s_fsz * (u32)(s_rer - 1) / (u32)s_rer;
        room = fr > 4 ? (fr - 4) * s_fsz : 0;
    }
    return (int)room;
}

int audio_playing(void) { return s_on == 1; }

/* Between two trips to a disk (the BIOS's floppy, which stops FLOPOS's
 * clock; an IDE disk, which holds the cable the CD's music comes down),
 * while the card plays: let the clock tick and the music player refill,
 * until 32 KB are queued (half a second, in 16 bits) or the queue stops
 * growing (paused, or at its end).  Loading and installing get a little
 * slower while music plays; the music does not stop. */
void audio_breathe(void)
{
    u32 f, t, was, t0 = ms_now(), want = s_rate * s_fsz / 2;
    int still = 0;
    __asm__ __volatile__("pushfl; popl %0" : "=r"(f));
    if (!(f & 0x200) || s_on != 1 || g_irq_depth) return;
    if (want < 32768) want = 32768;
    t = g_ticks;
    while (g_ticks == t && ms_now() - t0 < 50) __asm__ __volatile__("sti; hlt");
    was = (u32)audio_queued();
    while ((u32)audio_queued() < want && still < 3 && ms_now() - t0 < 400) {
        t = g_ticks;
        while (g_ticks == t) __asm__ __volatile__("sti; hlt");
        if ((u32)audio_queued() > was) { was = (u32)audio_queued(); still = 0; } else still++;
    }
}

int audio_queued(void) { return (int)((s_head + RING_LEN - s_tail) % RING_LEN); }
u32 audio_queued_ms(void) { return s_on == 1 && s_rate ? (u32)audio_queued() / s_fsz * 1000u / s_rate : 0; }

/* The card's channel held still (1) or let go (0): it plays nothing new
 * meanwhile and goes on from the same place. */
void audio_hold(int on)
{
    if (s_on != 1) return;
    if (s_wide == 2) outb(0xD4, (u8)(on ? 0x05 : 0x01));
    else outb(0x0A, (u8)((on ? 0x04 : 0x00) | s_ch));
}

static void ring_put(const u8 *p, int n)
{
    int k = 0;
    while (k < n) {                              /* in runs: to the ring's end, then from its start */
        u32 m = (u32)(n - k);
        if (m > RING_LEN - s_head) m = RING_LEN - s_head;
        copy4(s_ring + s_head, p + k, m);
        k += (int)m;
        s_head = (s_head + m) % RING_LEN;
    }
}

int audio_write(const u8 *p, int n)
{
    int k = 0, room = audio_space();
    if (s_on != 1) return 0;
    if (n > room) n = room;
    n &= ~(int)(s_fsz - 1);                      /* whole frames only */
    if (s_rer) {                                 /* 480 frames in, 481 to the ring (rerate.c) */
        static s16 out[2 * (RERATE_MAX * 481 / 480 + 2)];
        int ch = s_stereo ? 2 : 1;
        while (k < n) {
            int fr = (n - k) / (int)s_fsz, got;
            /* straight into the ring when the most it can make fits before
             * the ring's end (nothing reads past s_head until it moves) */
            s16 *o = RING_LEN - s_head >= sizeof out ? (s16 *)(s_ring + s_head) : out;
            if (fr > RERATE_MAX) fr = RERATE_MAX;
#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
            u32 c0 = tsc32();
#endif
            got = rerate_run((const s16 *)(p + k), fr, o);
#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
            g_conv_cycles += tsc32() - c0;
#endif
            if (o == out) ring_put((const u8 *)out, got * ch * 2);
            else s_head = (s_head + (u32)(got * ch * 2)) % RING_LEN;
            k += fr * (int)s_fsz;
        }
        return n;
    }
#ifdef FLOPOS_TEST
    if (!s_wide) pretend_record(p, n);
#endif
    ring_put(p, n);
    return n;
}

void audio_close(void)
{
    int was = s_on, gib = s_gib_card;
    s_feeder = 0;
    s_gib_card = 0;
    s_hits_ok = 0;
    s_parked = 0;
    if (s_on) {
        u32 i;
        s_on = 0;
        if (s_wide == 1) {
            ess_w(0xB8, 0x00);                   /* the ESS stops; the reset below ends its mode */
            if (s_ch == 3) ess_w(0xB2, s_b2_bios);   /* the BIOS's channel again, for 8 bits */
            outb(0x0A, (u8)(0x04 | s_ch));       /* mask its channel       */
            s_ch = 1;
        } else if (s_wide == 2) {
            dsp_w(0xD5);                         /* 16 bits: pause         */
            dsp_w(0xD9);                         /* and leave auto-init    */
            dsp_w(0xD3);                         /* speaker off            */
            outb(0xD4, 0x05);                    /* mask channel 5         */
        } else {
            dsp_w(0xD0);                         /* pause                  */
            dsp_w(0xDA);                         /* and leave auto-init    */
            dsp_w(0xD3);                         /* speaker off            */
            if (was == 2) mix(s_source ? 0x2E : 0x0A, 0x00);   /* the socket: out of the loudspeaker again */
            outb(0x0A, 0x05);                    /* mask channel 1         */
        }
        dsp_reset(s_base);
        if (s_wide) {                            /* 8 bits again: its silence, for the HUD's bars */
            s_wide = 0; s_fsz = 1; s_quiet = 0x80;
            for (i = 0; i < DMA_LEN; i++) s_dma[i] = 0x80;
        }
        if (s_stereo) { mix(0x0E, 0x00); s_stereo = 0; }   /* mono again, for gibson and the next */
        s_fsz = 1;
        s_head = s_tail = 0;
        if (!gib) snd_fx_end();                  /* gibson never stopped the music */
        ess_idle();
    }
    /* An app has let go of the card: if gibson is on, it takes it back. */
    if (!s_opening && snd_gibson(-1)) audio_gibson(1);
}

/* `dsp`: is it there, and does it take samples at the rate it says?  Plays
 * half a second of two notes and measures how far the card got. */
void audio_report(void)
{
    enum { TONE = 11025 };
    static u8 *tone;                     /* from the heap: low memory is short */
    u32 i, t0, el, start, moved = 0, last;
    int rate;

    if (!audio_probe()) {
        term_print("no sample player answers at 220, 240, 260 or 280");
        term_newline();
        return;
    }
    term_printf("sound blaster dsp at %x, version %u.%02u", (u32)s_base, (u32)s_ver_hi, (u32)s_ver_lo);
    term_newline();
    if (s_ess || s_ver_hi >= 4) {
        term_print(s_ess ? "an ESS AudioDrive: music in 16 bits, 44.1 kHz" : "music in 16 bits, 44.1 kHz");
        term_newline();
    }
    if (!tone) tone = (u8 *)halloc(TONE);
    rate = tone ? audio_open(11025) : 0;
    if (!rate) { term_print("but it would not start"); term_newline(); return; }
    for (i = 0; i < TONE; i++) {                        /* a fifth, softly    */
        int p = (int)((i < TONE / 2 ? 440u : 660u) * i * SINLEN / (u32)rate);
        tone[i] = (u8)(128 + (SIN(p) >> 7));
    }
    audio_write(tone, TONE);
    start = last = dma_pos();
    t0 = ms_now();
    while ((el = ms_now() - t0) < 1100) {
        u32 p = dma_pos();
        moved += (p + DMA_LEN - last) % DMA_LEN;
        last = p;
        delay_ms(5);
    }
    audio_close();
    (void)start;
    term_printf("asked for %u a second; it took %u bytes in %u ms (%u a second)",
                (u32)rate, moved, el, el ? moved * 1000 / el : 0);
    term_newline();
}

/* The n samples the card has just played: what can be heard this moment,
 * one a frame (both sides together), 8-bit unsigned however it plays.
 * For the HUD's bars.  0 while the card is closed. */
int audio_peek(u8 *out, int n)
{
    u32 at;
    int i;
    if (!s_dma || !s_rate || (u32)n * s_fsz > DMA_LEN) return 0;
    at = (dma_pos() & ~(s_fsz - 1)) + DMA_LEN - (u32)n * s_fsz;
    for (i = 0; i < n; i++, at += s_fsz) {
        const u8 *f = &s_dma[at % DMA_LEN];
        int v;
        if (s_wide) { v = (s8)f[1]; if (s_stereo) v = (v + (s8)f[3]) >> 1; v += 128; }
        else { v = f[0]; if (s_stereo) v = (v + f[1]) >> 1; }
        out[i] = (u8)v;
    }
    return 1;
}

int audio_rate_now(void) { return s_dma ? (int)s_rate : 0; }

#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
/* The card's 16-bit stereo, for the PC to record and measure: a 1 kHz
 * tone on the left alone, the right alone, then both, 2 s each. */
void audio_tone16(void)
{
    static s16 *b;
    u32 acc = 0, step, i;
    int rate, part;
    player_yield();
    audio_stereo(1); audio_wide(1);
    rate = audio_open(44100);
    if (!rate || !s_wide || !s_stereo) { serial_printf("[tone16] no 16-bit stereo here\n"); if (rate) audio_close(); return; }
    if (!b) b = (s16 *)halloc(4096 * 4);
    step = 1000u * SINLEN * 256u / (u32)rate;
    serial_printf("[tone16] left, right, both: 1000 Hz, %d a second\n", rate);
    for (part = 0; part < 3; part++) {
        u32 left = (u32)rate * 2u;
        while (left) {
            u32 k = left > 4096 ? 4096 : left;
            for (i = 0; i < k; i++) {
                s16 v = (s16)(SIN(acc >> 8) >> 1);
                acc += step;
                b[2 * i] = part != 1 ? v : 0;
                b[2 * i + 1] = part != 0 ? v : 0;
            }
            while (audio_space() < (int)(k * 4)) main_pump(0);
            audio_write((const u8 *)b, (int)(k * 4));
            left -= k;
        }
    }
    while (audio_queued()) main_pump(0);
    { u32 t = ms_now(); while (ms_now() - t < 400) main_pump(0); }
    audio_close();
    serial_printf("[tone16] done\n");
}

static u8 mix_r(u8 reg)
{
    outb((u16)(s_base + 4), reg);
    return inb((u16)(s_base + 5));
}

/* Which of the mixer's inputs hums with the card shut, for the PC to
 * record: its settings said, then one input after another turned to
 * nothing, 3 s each, then all as they were. */
void audio_mixtest(void)
{
    static const u8 reg[] = { 0x04, 0x0A, 0x0C, 0x0E, 0x14, 0x1A, 0x1C, 0x22, 0x26, 0x28, 0x2E, 0x32, 0x36, 0x38, 0x3A, 0x3C, 0x3E };
    static const u8 grp[][3] = { { 0x0A, 0x1A, 0 }, { 0x28, 0x38, 0 }, { 0x2E, 0x3E, 0 }, { 0x26, 0x36, 0 }, { 0x3C, 0x3A, 0 }, { 0x22, 0x32, 0 } };
    static const char *name[] = { "microphone", "CD line", "line in", "FM", "speaker and aux B", "master" };
    u8 was[sizeof reg];
    unsigned i, g, k;
    player_yield();
    if (!audio_probe()) { serial_printf("[mixtest] no card\n"); return; }
    for (i = 0; i < sizeof reg; i++) { was[i] = mix_r(reg[i]); serial_printf("[mixtest] %x = %x\n", (u32)reg[i], (u32)was[i]); }
    serial_printf("[mixtest] all as they are\n");
    { u32 t = ms_now(); while (ms_now() - t < 3000) main_pump(0); }
    for (g = 0; g < sizeof grp / sizeof grp[0]; g++) {
        for (k = 0; grp[g][k]; k++) mix(grp[g][k], 0);
        serial_printf("[mixtest] %s off too\n", name[g]);
        { u32 t = ms_now(); while (ms_now() - t < 3000) main_pump(0); }
    }
    for (i = 0; i < sizeof reg; i++) mix(reg[i], was[i]);
    serial_printf("[mixtest] all back; card reset, speaker on\n");
    dsp_reset(s_base); dsp_w(0xD1);
    { u32 t = ms_now(); while (ms_now() - t < 3000) main_pump(0); }
    serial_printf("[mixtest] card open, nothing queued\n");
    audio_stereo(1); audio_wide(1);
    if (audio_open(44100)) {
        u32 t = ms_now(); while (ms_now() - t < 3000) main_pump(0);
        audio_close();
    }
    serial_printf("[mixtest] ess mode, no DMA\n");
    dsp_reset_as(s_base, 3); dsp_w(0xC6); dsp_w(0xD1);
    { u32 t = ms_now(); while (ms_now() - t < 3000) main_pump(0); }
    dsp_reset(s_base);
    serial_printf("[mixtest] card open, then its DMA stopped\n");
    audio_stereo(1); audio_wide(1);
    if (audio_open(44100)) {
        u32 t = ms_now(); while (ms_now() - t < 300) main_pump(0);
        ess_w(0xB8, 0x00);
        t = ms_now(); while (ms_now() - t < 2700) main_pump(0);
        audio_close();
    }
    serial_printf("[mixtest] card open, 8000 mono\n");
    audio_stereo(0); audio_wide(1);
    if (audio_open(8000)) {
        u32 t = ms_now(); while (ms_now() - t < 3000) main_pump(0);
        audio_close();
    }
    serial_printf("[mixtest] card shut again\n");
    { u32 t = ms_now(); while (ms_now() - t < 3000) main_pump(0); }
    serial_printf("[mixtest] done\n");
}

/* How quiet the card plays, for the PC to record: 3 s with the card shut,
 * 3 s of zeros, then a 1 kHz tone at 1/16, 1/128 and 1/1024 of full
 * (-24, -42, -60 dB), 3 s each, then one fading from 1/8 to nothing.  An
 * 8-bit card has 256 steps: 1/1024 vanishes there and 1/128 turns square. */
void audio_quiet(void)
{
    static s16 *b;
    static const int amp[7] = { 0, 2048, 256, 32, 4096, 256, 32 };
    static const char *name[7] = { "zeros", "tone 1/16", "tone 1/128", "tone 1/1024", "fade", "mixer full: tone 1/128", "mixer full: tone 1/1024" };
    u32 acc = 0, step, i, n = 0;
    int rate, part;
    player_yield();
    serial_printf("[quiet] card off\n");
    { u32 t = ms_now(); while (ms_now() - t < 3000) main_pump(0); }
    audio_stereo(1); audio_wide(1);
    rate = audio_open(44100);
    if (!rate || !s_wide || !s_stereo) { serial_printf("[quiet] no 16-bit stereo here\n"); if (rate) audio_close(); return; }
    if (!b) b = (s16 *)halloc(4096 * 4);
    step = 1000u * SINLEN * 256u / (u32)rate;
    for (part = 0; part < 7; part++) {
        u32 total = (u32)rate * (part == 4 ? 4u : 3u), left = total;
        if (part == 5) { mix(0x22, 0xFF); mix(0x04, 0xFF); mix(0x14, 0xFF); }
        serial_printf("[quiet] %s\n", name[part]);
        while (left) {
            u32 k = left > 4096 ? 4096 : left;
            for (i = 0; i < k; i++, n++) {
                int a = amp[part];
                s16 v;
                if (part == 4) a = (int)((u32)a * (left - i) / total);
                v = (s16)((SIN(acc >> 8) * a) >> 15);
                acc += step;
                b[2 * i] = b[2 * i + 1] = v;
            }
            while (audio_space() < (int)(k * 4)) main_pump(0);
            audio_write((const u8 *)b, (int)(k * 4));
            left -= k;
        }
    }
    while (audio_queued()) main_pump(0);
    { u32 t = ms_now(); while (ms_now() - t < 400) main_pump(0); }
    audio_close();
    mix(0x22, 0xCC); mix(0x04, vol_reg()); mix(0x14, vol_reg());
    serial_printf("[quiet] done\n");
    (void)n;
}
#endif
