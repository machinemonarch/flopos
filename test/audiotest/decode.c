/* decode.c -- a recording through FLOPOS's own decoders, on this PC.
 *
 *     gcc -O2 -Isrc/apps/sdk -Isrc/apps/lib/audio -Isrc/apps/lib/bits -Isrc/apps/lib/dsp \
 *         test/audiotest/decode.c src/apps/lib/audio/{aac,decode,flac,mp3,mp4,opus,vorbis}.c \
 *         src/apps/lib/bits/prefix.c src/apps/lib/dsp/{dct,mdct}.c -lm -o build/audiotest/decode
 *     build/audiotest/decode [--stereo] [--pieces N] FILE > OUT.raw
 *
 * Writes mono 16-bit samples at the recording's rate (as FLOPOS plays
 * them, before the card's resampling) to standard output, and what it
 * found on standard error: the kind, the rate, and how loud it came out.
 * Compare with a reference decoder (see trackercompare.py and the notes there).
 * --pieces N: the file handed over N bytes at a time, as a stream comes,
 * from the first look at it on, and as the player does, an mp3 looked
 * for further in when its start says nothing; the samples must be the
 * same as whole. */
#include "decode.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

int main(int argc, char **argv)
{
    static s16 out[8192];
    AudioIn in;
    Decoder d;
    FILE *f;
    long n;
    double sum = 0;
    unsigned long total = 0;
    int k, i, peak = 0, r;
    u32 all, piece = 0;

    int two = argc > 2 && !strcmp(argv[1], "--stereo");   /* left and right by turns, where the decoder can */
    if (two) argv++, argc--;
    if (argc > 3 && !strcmp(argv[1], "--pieces")) { piece = (u32)atoi(argv[2]); argv += 2; }
    if (argc < 2 || !(f = fopen(argv[1], "rb"))) { fprintf(stderr, "decode [--stereo] [--pieces N] FILE > OUT.raw\n"); return 2; }
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    memset(&in, 0, sizeof in);
    in.buf = malloc((size_t)n + 64);
    all = (u32)fread(in.buf, 1, (size_t)n, f);
    memset(in.buf + all, 0, 64);
    in.len = piece && piece < all ? piece : all;
    in.pos = 0; in.done = in.len == all; in.base = 0;
    fclose(f);
    memset(&d, 0, sizeof d);
    {   /* room for a long MP4's index, as browzer lends it (1 MB) */
        static u8 room[1u << 20];
        mp4_room(room, sizeof room);
    }
    for (;;) {
        in.pos = 0;
        r = audio_detect(&in, &d, "");
        if (!r && piece) { in.pos = 0; r = audio_detect(&in, &d, "audio/mpeg"); }   /* as the player */
        if (r != AUDIO_MORE || in.done) break;
        in.len = all - in.len > piece ? in.len + piece : all;
        in.done = in.len == all;
    }
    if (r != 1) { fprintf(stderr, "FAILED: not something FLOPOS plays\n"); return 1; }
    d.stereo = two && d.can_stereo && d.channels == 2;
    while ((k = d.decode(&d, &in, out, 8192)) > 0 || (k == AUDIO_MORE && !in.done)) {
        if (k == AUDIO_MORE) {
            in.len = all - in.len > piece ? in.len + piece : all;
            in.done = in.len == all;
            continue;
        }
        fwrite(out, sizeof *out, (size_t)k, stdout);
        for (i = 0; i < k; i++) { sum += (double)out[i] * out[i]; if (abs(out[i]) > peak) peak = abs(out[i]); }
        total += (unsigned long)k;
    }
    fprintf(stderr, "%s, %d Hz, %d channels: %lu samples, loudness %.0f, peak %d%s\n", d.kind, d.rate, d.channels,
            total, total ? sqrt(sum / total) : 0.0, peak, k == AUDIO_BAD ? " (stopped: could not be read)" : "");
    return k == AUDIO_BAD;
}
