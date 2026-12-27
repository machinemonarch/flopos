/* seektest.c -- a tracker song fast-forwarded or rewound, against the
 * same song simply played on, through the player's own steps: the
 * tracker at half the card's rate, in 16-bit stereo, then doubled to
 * the card's rate by r16 (player.c, file_tend and file_jump).
 *
 * Built and run by seektest.py; by hand:
 *   gcc -m32 -O1 -w -Isrc/apps/sdk -Isrc/apps/lib/audio -Isrc/apps/lib/bits -Isrc/apps/lib/dsp \
 *       test/audiotest/seektest.c src/apps/lib/audio/{tracker,aac,decode,flac,mp3,mp4,opus,vorbis}.c \
 *       src/apps/lib/bits/prefix.c src/apps/lib/dsp/{dct,mdct}.c -lm -o build/seektest/seektest
 *   build/seektest/seektest SONG AT_MS SECS CH [PIECE]
 *
 * Plays SONG on to AT_MS and SECS past it (the reference); then again,
 * a second played and a jump to AT_MS (forwards), and once more, played
 * to AT_MS + 2 s and a jump back to AT_MS (a rewind).  CH is the sides
 * the doubler is told after a jump (1 is what file_jump said before the
 * fix, 2 the song's own).  Prints, for each jump, how many of the
 * tracker's frames after it match the reference exactly, and how far
 * the card's sound is from the reference, in dB below it (the first
 * 5 ms after the jump left out: the doubler starts empty).  With PIECE
 * the jump is made as the music player makes it, at most PIECE samples a
 * call (tracker_seek_some; the player's piece is a quarter second). */
#include "decode.h"
#include "tracker.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define RATE 22050                       /* the tracker's: the card's 44,100 halved */
#define H    430                         /* frames a turn, as file_tend asks: ((OUTB - 16) / 4) / 2 */

static u8 song[4 << 20], buf[4 << 20];
static u32 song_n, piece;

/* Plays from the start; at frame `jump_at` (if any) jumps to `to`.
 * Keeps `keep` tracker frames, and the doubled ones, from frame `to`
 * of the song (counted as played: after the jump, the jump's target). */
static int play(u32 jump_at, u32 to, int ch, u32 keep, s16 *trk, s16 *card)
{
    Rate16 r;
    static s16 t[2 * H], o[4 * H + 16];
    u32 at = 0, got = 0, cgot = 0;
    int jumped = jump_at == 0;
    memcpy(buf, song, song_n);
    if (!tracker_load(buf, song_n, sizeof buf, RATE)) return 0;
    tracker_stereo(1);
    r16_init(&r, RATE, 2 * RATE, 2);
    while (got < keep) {
        int n, i, k = 0;
        if (!jumped && at >= jump_at) {
            if (piece) while (!tracker_seek_some(to, piece)) ;
            else tracker_seek(to);
            r16_init(&r, RATE, 2 * RATE, ch);   /* as file_jump does */
            at = to; jumped = 1;
        }
        n = tracker_render16(t, H);
        if (n <= 0) break;
        for (i = 0; i < n; i += R16_MAX) k += r16_run(&r, t + 2 * i, n - i < R16_MAX ? n - i : R16_MAX, o + 2 * k);
        for (i = 0; i < n && got < keep; i++)
            if (jumped && at + (u32)i >= to) { trk[2 * got] = t[2 * i]; trk[2 * got + 1] = t[2 * i + 1]; got++; }
        for (i = 0; i < k && cgot < 2 * keep; i++)     /* the card's: two for each of the tracker's */
            if (jumped && 2 * at + (u32)i >= 2 * to) { card[2 * cgot] = o[2 * i]; card[2 * cgot + 1] = o[2 * i + 1]; cgot++; }
        at += (u32)n;
    }
    return (int)got;
}

static void judge(const char *what, const s16 *rt, const s16 *rc, const s16 *t, const s16 *c, u32 n)
{
    u32 i, same = 0;
    double sig = 0, err = 0;
    for (i = 0; i < n; i++) same += t[2 * i] == rt[2 * i] && t[2 * i + 1] == rt[2 * i + 1];
    for (i = 200; i < 2 * n; i++) {      /* past the doubler's first 5 ms */
        double a = rc[2 * i], b = rc[2 * i + 1];
        sig += a * a + b * b;
        err += (c[2 * i] - a) * (c[2 * i] - a) + (c[2 * i + 1] - b) * (c[2 * i + 1] - b);
    }
    printf("%s: %u of %u frames the same; %.1f dB below\n", what, same, n,
           err > 0 ? 10 * log10(sig / err) : 999.0);
}

int main(int argc, char **argv)
{
    FILE *f;
    u32 to, keep;
    int ch;
    static s16 rt[2 * 30 * RATE], rc[4 * 30 * RATE], t[2 * 30 * RATE], c[4 * 30 * RATE];
    if (argc < 5 || !(f = fopen(argv[1], "rb"))) { fprintf(stderr, "seektest SONG AT_MS SECS CH\n"); return 2; }
    song_n = (u32)fread(song, 1, sizeof song / 2, f);
    fclose(f);
    to = (u32)(atof(argv[2]) * RATE / 1000);
    keep = (u32)atoi(argv[3]) * RATE;
    ch = atoi(argv[4]);
    piece = argc > 5 ? (u32)atoi(argv[5]) : 0;
    if (keep > 30 * RATE || to < RATE) { fprintf(stderr, "SECS up to 30, AT_MS from 1000\n"); return 2; }
    if (play(0, to, 2, keep, rt, rc) != (int)keep) { printf("the song is shorter\n"); return 1; }
    memset(t, 0, sizeof t); memset(c, 0, sizeof c);
    play(RATE, to, ch, keep, t, c);
    judge("forwards", rt, rc, t, c, keep);
    memset(t, 0, sizeof t); memset(c, 0, sizeof c);
    play(to + 2 * RATE, to, ch, keep, t, c);
    judge("back", rt, rc, t, c, keep);
    return 0;
}
