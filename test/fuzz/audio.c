/* audio.c -- the recordings' decoders (src/apps/lib/audio), given garbage.
 * Ways in: whatever audio_detect makes of it, and each decoder told
 * outright that the file is its kind; each as a whole file and as a
 * stream that arrives in pieces (an MP4's index read where it lies, as the
 * player reads it, and jumped about in); each in mono and in stereo. */
#include "decode.h"
#include <stdlib.h>
#include <string.h>

const char *fuzz_name = "audio";
const u32 fuzz_max = 96 * 1024;

static const u8 *s_all;
static u32 s_all_len;

static int serve(void)                   /* the piece of an MP4's index it wants, as the player reads it */
{
    u32 from, n;
    u8 *to = mp4_want(&from, &n);
    if (!to) return 0;
    if (from >= s_all_len) { mp4_got(0); return 1; }
    if (n > s_all_len - from) n = s_all_len - from;
    memcpy(to, s_all + from, n);
    mp4_got(n);
    return 1;
}

void fuzz_one(const u8 *data, u32 len, u32 mode)
{
    static s16 pcm[1152];
    u8 *copy = malloc(len ? len : 1);    /* exactly as long: a read past the end is caught */
    AudioIn in;
    Decoder d;
    int ok, calls, stream = (mode >> 8) & 1;

    memcpy(copy, data, len);
    memset(&d, 0, sizeof d);
    memset(&in, 0, sizeof in);
    mp4_room(0, 0);
    s_all = copy; s_all_len = len;
    in.buf = copy; in.pos = 0; in.base = 0; in.jump = 0;
    in.len = stream ? (len < 3000 ? len : 3000) : len;
    in.done = !stream || in.len == len;

    for (calls = 0; calls < 1000; calls++) {
        switch (mode % 6) {
        case 0:  ok = audio_detect(&in, &d, (mode >> 9) & 1 ? "audio/mpeg" : 0); break;
        case 1:  ok = mp3_open(&in, &d); break;
        case 2:  ok = vorbis_open(&in, &d); break;
        case 3:  ok = flac_open(&in, &d); break;
        case 4:  ok = aac_open(&in, &d); break;
        default: ok = wav_open(&in, &d); break;
        }
        if (ok == AUDIO_MORE && serve()) continue;
        if (ok != AUDIO_MORE || in.done) break;
        in.len += 1 + (mode >> 12) % 4000;
        if (in.len >= len) { in.len = len; in.done = 1; }
    }
    if (ok == 1 && d.decode && ((mode >> 10) & 1))   /* in stereo, where it can be */
        d.stereo = d.can_stereo && d.channels == 2;
    if (ok == 1 && d.decode) {
        for (calls = 0; calls < 400; calls++) {
            int want = 1 + (int)((mode >> 16) + (u32)calls * 37) % 1152;
            int n;
            if (d.seek && calls % 97 == 50) {    /* a jump: the place it gives, from there */
                u32 to, g;
                for (g = 0; g < 100 && (to = d.seek(&d, (mode >> 3) * 7919u % (d.len_ms + 1000))) == MP4_WAIT; g++) serve();
                if (to < in.len) in.pos = to;
            }
            n = d.decode(&d, &in, pcm, (calls & 3) ? 1152 : want);
            if (n == AUDIO_END || n == AUDIO_BAD) break;
            if (n == AUDIO_MORE && serve()) continue;
            if (n == AUDIO_MORE) {
                if (in.done) break;
                in.len += 1 + (mode >> 12) % 4000;
                if (in.len >= len) { in.len = len; in.done = 1; }
            }
        }
    }
    free(copy);
}
