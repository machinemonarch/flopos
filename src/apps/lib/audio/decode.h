/* ===========================================================================
 * decode.h -- recordings into samples, one way for every format.
 *
 * A decoder reads bytes from an AudioIn -- a whole file in memory, or as
 * much of a stream as has arrived -- and gives back mono 16-bit samples at
 * the recording's own rate.  A Resampler then brings them to the sound
 * card's rate as the 8-bit samples audio_write wants.
 *
 * Streams: more bytes may be added at the end of an AudioIn between calls.
 * A decoder that runs out in the middle of something returns AUDIO_MORE
 * without having used any of it, and is called again once more has come.
 * ===========================================================================
 */
#ifndef DECODE_H
#define DECODE_H
#include "app.h"

typedef short s16;

typedef struct {
    u8  *buf;                            /* the bytes                        */
    u32  len;                            /* how many there are so far       */
    u32  pos;                            /* how far the decoder has read    */
    int  done;                           /* no more are coming              */
    u32  base;                           /* where buf[0] is in the whole: a player that
                                            moves its window down keeps this   */
    /* An opener's search for where the sound starts, as far as it got
     * with nothing found: where it began in buf, times 4, plus which (1
     * mp3, 2 AAC, 3 Ogg); and where it ran out of bytes.  Asked again as
     * more come, it goes on from there instead of searching every byte
     * again.  hunt to 0 with each new input, and when the bytes move. */
    u32  hunt, hunt_to;
    u32  jump;                           /* set by a decoder: the bytes it wants next are far on,
                                            from here (MP4's); a reader that can may go there */
} AudioIn;

/* Where an opener searching from in->pos may go on from. */
static inline u32 hunt_at(const AudioIn *in, u32 by)
{
    return in->hunt == (in->pos << 2 | by) ? in->hunt_to : in->pos;
}
/* Its search from from ran out of bytes at to. */
static inline void hunt_keep(AudioIn *in, u32 by, u32 from, u32 to)
{
    in->hunt = from << 2 | by;
    in->hunt_to = to;
}

#define AUDIO_END   0                    /* nothing more, ever              */
#define AUDIO_MORE  (-1)                 /* not enough bytes yet            */
#define AUDIO_BAD   (-2)                 /* cannot be read                  */

/* Loud recordings are mastered right up to full scale, and decoding one
 * overshoots it: without a little room the peaks are cut off and crackle.
 * About 3 dB, applied by every decoder that makes its own samples. */
#define AUDIO_HEADROOM 0.7f

typedef struct Decoder {
    const char *kind;                    /* "WAV", "MP3", ...               */
    int   rate;                          /* of the recording                */
    int   channels;
    int   kbps;                          /* 0 if it does not say            */
    /* can_stereo: the decoder can give both sides; the player sets
     * stereo before decoding to have them, left and right by turns
     * (max and the count are then of samples, two to a pair). */
    int   can_stereo, stereo;
    /* A player jumping about in the bytes: jumps from where the samples
     * begin must be whole multiples of this (WAV's frame); 0, the decoder
     * finds its own footing wherever it lands. */
    int   align;
    /* How long it is, where the file says so exactly (an mp3's Xing, Info
     * or VBRI frame, FLAC's STREAMINFO, an MP4's index): ms, 0 not said.
     * Ogg says it only on its last page: the granule there, less skip, at
     * gran_rate a second (gran_rate 0: not Ogg). */
    u32   len_ms, gran_rate, gran_skip;
    /* Up to max samples into out: how many, or AUDIO_END, AUDIO_MORE,
     * AUDIO_BAD. */
    int  (*decode)(struct Decoder *d, AudioIn *in, s16 *out, int max);
    /* Where the file says ms in lies (an MP4's index), the decoder set to
     * go on from there once its bytes are given from that place on; or
     * 0xFFFFFFFF past the end; MP4_WAIT: its index's bytes first
     * (mp4_want), then asked again.  0 here: the player guesses from the
     * length. */
    u32  (*seek)(struct Decoder *d, u32 ms);
} Decoder;

/* What it is, from the first bytes (a few KB is plenty).  1 and d filled
 * in if it is something that can be played; 0 if not; AUDIO_MORE if it
 * cannot tell yet. */
int  audio_detect(AudioIn *in, Decoder *d, const char *ctype);

/* Each format. */
int  wav_open(AudioIn *in, Decoder *d);
int  mp3_open(AudioIn *in, Decoder *d);
int  vorbis_open(AudioIn *in, Decoder *d);
int  flac_open(AudioIn *in, Decoder *d);
int  aac_open(AudioIn *in, Decoder *d);
int  mp4_open(AudioIn *in, Decoder *d);  /* AAC in an MP4 file (.m4a) */

/* How many bytes audio_detect may want before it can tell: a few KB for
 * most, but an MP4 stream's index comes first and can be hundreds of KB. */
u32  audio_detect_limit(const AudioIn *in);

/* MP4 (mp4.c).  A file that can be read anywhere has its index read a
 * piece at a time: when mp4_open, decode or seek wants a piece,
 * mp4_want says where (a multiple of 2048), how many bytes and where they
 * go; mp4_got how many came (0: they would not), and the call is made
 * again.  A stream read once instead lends memory for its index, copied
 * whole (mp4_room; 0 for a file).  mp4_room also begins each new file.
 * The boxes and the sound track's description, for others that read MP4
 * (browzer's HLS). */
#define MP4_WAIT 0xFFFFFFFEu
typedef struct { int mp3, prof, sfi, ch; u32 track; } Mp4Sound;
void      mp4_room(u8 *room, u32 cap);
u8       *mp4_want(u32 *from, u32 *n);
void      mp4_got(u32 n);
/* A stream with its index after the samples: when mp4_open said 0 for
 * that, mp4_later gives where the samples end (the index lies after them;
 * 0 if it was not that) and *samples where they begin.  The bytes from
 * there to the end, all of them, go to mp4_index (with memory lent); its
 * 1 has d ready for the samples, given from their start. */
u32       mp4_later(u32 *samples);
int       mp4_index(AudioIn *in, Decoder *d);
const u8 *mp4_box(const u8 *p, u32 n, u32 *at, const char *t, u32 *len, const u8 **type);
const u8 *mp4_in(const u8 *p, u32 n, const char *t, u32 *len);
int       mp4_sound(const u8 *trak, u32 n, Mp4Sound *s);   /* 1 if it is sound that can be played */

/* Opus (opus.c), for vorbis.c's Ogg: set up (half: at 24 kHz), then a
 * packet at a time into out (room for 120 ms; with two, left and right by
 * turns, twice that); opus_playable says if a
 * packet is one it reads (CELT), not speech (SILK, hybrid: silence). */
#ifndef OPUS_HALF
#define OPUS_HALF 1                      /* Opus at 24 kHz; 0 (48 kHz) only to check it against libopus */
#endif
void opus_start(int half);
int  opus_packet(const u8 *p, int n, s16 *out, int two);
int  opus_playable(const u8 *p, int n);

/* AAC's bare blocks (aac.c), for mp4.c: set up from the rate index and
 * channels; one block in (with two, out in stereo); its samples out. */
int  aac_raw_open(int sri, int ch, Decoder *d);
int  aac_rate(int sri);                  /* the rate index's samples a second */
int  aac_raw(const u8 *p, u32 len, int two);
int  aac_take(s16 *out, int max);
void aac_raw_flush(void);              /* after a jump: nothing of the blocks before */

/* Ogg carries FLAC too: vorbis.c reads the Ogg pages and hands flac.c the
 * STREAMINFO block's 34 bytes (the rate, or 0 if it cannot be played), then
 * one frame at a time (how many samples it gave, or 0; with two, left and
 * right by turns, so out needs room for twice a frame). */
int  flac_info(const u8 *streaminfo, int *channels);
int  flac_one(const u8 *frame, u32 len, s16 *out, int two);

/* From the recording's rate to the card's, as 8-bit unsigned.  From twice
 * the card's rate or more, neighbouring samples are averaged first, so
 * what is too high to play does not fold back down as noise. */
typedef struct { u32 step, phase; s16 prev; int taps, h; s32 sum, recip, err; s16 hist[8]; } Resampler;
void rs_init(Resampler *r, int from, int to);
int  rs_run16(Resampler *r, const s16 *in, int n, s16 *out);   /* as rs_run, out in 16 bits */
int  rs_run(Resampler *r, const s16 *in, int n, u8 *out);   /* out: n * to / from + 2 room */

/* 16 bits, both sides at once, without the straight lines' mirrored
 * treble (decode.c): a half-rate decoder's or the tracker's samples
 * doubled by a proper filter (22,050 -> 44,100, 24,000 -> 48,000, twice
 * for 11,025 and 12,000), and 48,000 brought to 44,100 (and 24,000 to
 * 22,050: 12,000 doubled, for a card at 22,050).  r16_init says
 * whether it takes from -> to; ch 1 or 2 in, out always the same count
 * of sides.  r16_run: n frames in (at most R16_MAX, a small piece, so
 * its buffers fit the player's box), frames out into out, which has room
 * for n * to / from + 4. */
#define R16_MAX 32
typedef struct { int ch, ups, step, at, ph; double h[2][48]; double sh[16]; } Rate16;
int  r16_init(Rate16 *r, int from, int to, int ch);
int  r16_run(Rate16 *r, const s16 *in, int n, s16 *out);

#endif
