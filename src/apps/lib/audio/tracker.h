/* tracker.h -- playing .mod, .xm, .s3m and .it songs (tracker.c). */
#ifndef TRACKER_H
#define TRACKER_H
/* data holds the file in its first len bytes, and has room bytes in all:
 * IT's packed samples are unpacked into what is spare.  The data is
 * changed, and kept, so a file is loaded only once. */
int  tracker_load(u8 *data, u32 len, u32 room, int rate);
void tracker_rate(int rate);                     /* another rate, after loading */
void tracker_seek(unsigned samples);             /* to that many samples in, either way; no sound is made */
int  tracker_seek_some(unsigned samples, unsigned most);   /* the same, at most `most` nearer a call; 1 once there */
int  tracker_render(u8 *out, int n);             /* < n: the song has ended       */
int  tracker_render16(short *out, int n);        /* the same, in 16 bits          */
void tracker_stereo(int on);                     /* after loading: render n frames of left, right */
const char *tracker_title(void);
const char *tracker_kind(void);
int  tracker_channels(void);
int  tracker_position(int *ord, int *nord);      /* -> the row                    */
u32  tracker_samples(void);                     /* made so far                   */
/* After loading, a few rows of the score at a time (rows: how many this
 * call), beside the playing: 1 when it is known -- samples until the song
 * goes round (0: past two hours) and where in them the round starts again
 * (0xFFFFFFFF: it ends instead); 0 not yet. */
int  tracker_length(int rows, u32 *len, u32 *loop_from);
#endif
