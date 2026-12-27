/* stereo -- a tone in the left ear, then the right, three times.  Esc or
 * Ctrl-C stops. */
#include "app.h"

static const Api *A;
static u8 s_buf[1024];

static int stop(void)
{
    int m = 0, k = A->key(&m);
    return k == K_ESC || ((m & M_CTRL) && (k == 'c' || k == 'C'));
}

/* One second of a tone on one side (0 left, 1 right). */
static int side(int rate, int right)
{
    int left = rate, i, n, half = rate / 880;
    u32 k = 0;
    while (left > 0) {
        int m;
        if (stop()) return 0;
        n = A->audio_space() / 2;
        if (n > rate / 4 - A->audio_queued() / 2) n = rate / 4 - A->audio_queued() / 2;   /* words in time with the sound */
        if (n < 0) n = 0;
        if (n > (int)sizeof s_buf / 2) n = sizeof s_buf / 2;
        if (n > left) n = left;
        for (i = 0; i < n; i++, k++) {
            u8 v = (k / half) & 1 ? 200 : 56;
            s_buf[i * 2]     = right ? 128 : v;
            s_buf[i * 2 + 1] = right ? v : 128;
        }
        m = A->audio_write(s_buf, n * 2);
        left -= m / 2;
        A->pump(0);
    }
    return 1;
}

int app_main(const Api *api, int argc, char **argv)
{
    int rate, r;
    (void)argc; (void)argv;
    A = api;
    if (!A->audio_stereo(1)) { A->print("stereo: this card plays mono only"); A->newline(); return 0; }
    rate = A->audio_open(22050);
    if (!rate) { A->print("stereo: no sound card answered"); A->newline(); return 0; }
    for (r = 0; r < 3; r++) {
        A->print("left");  A->newline(); if (!side(rate, 0)) break;
        A->print("right"); A->newline(); if (!side(rate, 1)) break;
    }
    while (A->audio_queued() > 0 && !stop()) A->pump(0);
    A->audio_close();
    return 0;
}
