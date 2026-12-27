/* render.c -- play a tracker song on this PC, through FLOPOS's own tracker.
 *
 *   gcc -O1 -I apps -I src/apps/lib/audio -o /tmp/render test/audiotest/render.c src/apps/lib/audio/tracker.c
 *   /tmp/render song.xm out.u8 [rate] [seconds]
 *
 * Writes 8-bit unsigned mono, as the Sound Blaster gets it.  trackercompare.py
 * then holds it up against libopenmpt.  An out name ending .wav gets
 * 16-bit stereo instead, as the player makes it (pantest.py). */
#include "app.h"
#include "tracker.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void le(FILE *o, u32 v, int n) { while (n--) { fputc((int)(v & 255), o); v >>= 8; } }

static void wav_head(FILE *o, int rate, u32 frames)
{
    fwrite("RIFF", 1, 4, o); le(o, 36 + frames * 4, 4); fwrite("WAVEfmt ", 1, 8, o);
    le(o, 16, 4); le(o, 1, 2); le(o, 2, 2); le(o, (u32)rate, 4); le(o, (u32)rate * 4, 4); le(o, 4, 2); le(o, 16, 2);
    fwrite("data", 1, 4, o); le(o, frames * 4, 4);
}

static u8 buf[4 << 20];                  /* the file, and room to unpack IT samples */

int main(int argc, char **argv)
{
    FILE *f, *o;
    u32 n, tot = 0;
    int rate = argc > 3 ? atoi(argv[3]) : 22050, secs = argc > 4 ? atoi(argv[4]) : 40;
    static u8 out[3400];
    static short o16[2 * 1700];
    size_t nl;
    int wav;
    if (argc < 3 || !(f = fopen(argv[1], "rb"))) { fprintf(stderr, "render song out.u8 [rate] [seconds]\n"); return 2; }
    n = (u32)fread(buf, 1, sizeof buf / 2, f);
    fclose(f);
    if (!tracker_load(buf, n, sizeof buf, rate)) { printf("not a song it can play\n"); return 1; }
    printf("%s, %d channels, \"%s\"\n", tracker_kind(), tracker_channels(), tracker_title());
    if (!(o = fopen(argv[2], "wb"))) return 2;
    nl = strlen(argv[2]);
    wav = nl > 4 && !strcmp(argv[2] + nl - 4, ".wav");
    if (wav) {
        tracker_stereo(1);
        wav_head(o, rate, 0);
        while (tot < (u32)rate * (u32)secs) {
            int k = tracker_render16(o16, 1700), j;
            for (j = 0; j < 2 * k; j++) le(o, (u32)(unsigned short)o16[j], 2);
            tot += (u32)k;
            if (k < 1700) { printf("ended after %.1f s\n", tot / (double)rate); break; }
        }
        fseek(o, 0, SEEK_SET);
        wav_head(o, rate, tot);
        fclose(o);
        return 0;
    }
    while (tot < (u32)rate * (u32)secs) {
        int k = tracker_render(out, (int)sizeof out);
        fwrite(out, 1, (size_t)k, o);
        tot += (u32)k;
        if (k < (int)sizeof out) { printf("ended after %.1f s\n", tot / (double)rate); break; }
    }
    fclose(o);
    return 0;
}
