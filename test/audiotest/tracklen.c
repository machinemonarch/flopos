/* tracklen.c -- how long FLOPOS's tracker says a song is (tracker_length),
 * read a few rows at a time beside the playing, as the player does; and
 * that the playing is not changed by it.  Built and run by tracklen.py:
 *   tracklen SONG RATE ROWS
 *     ->  "len_ms loop_ms total_us slice_us calls same"
 * loop_ms -1: the song ends; total_us, slice_us: all of it and the longest
 * call, on this PC (the quickest of three); same: 1 if 20 s of the song
 * played with the length read between its pieces is the same, sample for
 * sample, as played alone. */
#include "app.h"
#include "tracker.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static u8 buf[8 << 20], file[8 << 20];   /* the song, and room to unpack IT samples */
static short a16[2 * 22050 * 20], b16[2 * 22050 * 20];

static long us_since(struct timespec *a)
{
    struct timespec b;
    clock_gettime(CLOCK_MONOTONIC, &b);
    return (long)((b.tv_sec - a->tv_sec) * 1000000 + (b.tv_nsec - a->tv_nsec) / 1000);
}

static int load(u32 n, int rate)
{
    memcpy(buf, file, n);
    if (!tracker_load(buf, n, sizeof buf, rate)) return 0;
    tracker_stereo(1);
    return 1;
}

int main(int argc, char **argv)
{
    FILE *f;
    u32 n, len = 0, from = 0, i, frames;
    int rate = argc > 2 ? atoi(argv[2]) : 22050, rows = argc > 3 ? atoi(argv[3]) : 64, k, calls = 0;
    long total = 0, slice = 0;
    struct timespec t;
    if (argc < 2 || !(f = fopen(argv[1], "rb"))) return 2;
    n = (u32)fread(file, 1, sizeof file, f);
    fclose(f);
    for (k = 0; k < 3; k++) {            /* the quickest of three: the PC's own hiccups left out */
        long all = 0, most = 0, us;
        if (!load(n, rate)) { printf("unread\n"); return 1; }
        calls = 0;
        for (;;) {
            int done;
            clock_gettime(CLOCK_MONOTONIC, &t);
            done = tracker_length(rows, &len, &from);
            us = us_since(&t);
            all += us; if (us > most) most = us;
            calls++;
            if (done) break;
        }
        if (!k || all < total) total = all;
        if (!k || most < slice) slice = most;
    }
    frames = (u32)rate * 20;
    if (frames > sizeof a16 / 4) frames = sizeof a16 / 4;
    load(n, rate);
    for (i = 0; i < frames; i += 430) tracker_render16(a16 + 2 * i, (int)(frames - i < 430 ? frames - i : 430));
    load(n, rate);
    for (i = 0; i < frames; i += 430) {
        u32 l2, f2;
        tracker_length(rows, &l2, &f2);  /* between the pieces, as the player's turns */
        tracker_render16(b16 + 2 * i, (int)(frames - i < 430 ? frames - i : 430));
    }
    printf("%.0f %.0f %ld %ld %d %d\n", len * 1000.0 / rate, from == 0xFFFFFFFFu ? -1.0 : from * 1000.0 / rate,
           total, slice, calls, !memcmp(a16, b16, (size_t)frames * 4));
    return 0;
}
