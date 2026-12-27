/* meta.c -- the inventory's look inside a file (src/apps/inventory/meta.c),
 * given garbage files under every name it knows. */
#include "app.h"
#include "meta.h"
#include <stdlib.h>
#include <string.h>

const char *fuzz_name = "meta";
const u32 fuzz_max = 512 * 1024;
void fuzz_fail(const char *why);

static const u8 *s_d;
static u32 s_n, s_calls, s_stop_at;

/* The reader, as the inventory's: blocks from multiples of 2048, fewer
 * bytes at the end; with some modes it says stop part of the way. */
static int rd(u32 at, u8 *buf, u32 n)
{
    if (at & 2047) fuzz_fail("a read not at a multiple of 2048");
    if (n != 4096) fuzz_fail("a read of other than 4096");
    if (s_stop_at && ++s_calls >= s_stop_at) return -1;
    if (at >= s_n) return 0;
    if (n > s_n - at) n = s_n - at;
    memcpy(buf, s_d + at, n);
    return (int)n;
}

void fuzz_one(const u8 *data, u32 len, u32 mode)
{
    static const char *const names[] = { "a.mp3", "a.ogg", "a.opus", "a.flac", "a.wav", "a.aac", "a.m4a", "a.mod", "a.xm",
                                         "a.s3m", "a.it", "a.png", "a.pdf", "a.txt", "a.md", "a.jpg", "a" };
    u32 cap = (mode >> 5) % 3 == 0 ? 600 : (mode >> 5) % 3 == 1 ? 16 : 1 + (mode >> 7) % 40, size = len, i;
    char *out = malloc(cap);
    int r;
    s_d = data;
    s_n = len;
    s_calls = 0;
    s_stop_at = (mode >> 9) & 1 ? 1 + (mode >> 10) % 8 : 0;
    if ((mode >> 13) & 1) size = len + (mode >> 14) % 100000;        /* the size said is not the bytes there */
    r = meta_describe(names[mode % (sizeof names / sizeof *names)], size, rd, out, cap);
    if (r < -1 || r > 1) fuzz_fail("an answer that is not -1, 0 or 1");
    for (i = 0; i < cap && out[i]; i++)
        if ((u8)out[i] < 0x20 && out[i] != '\n' && out[i] != A_CH_WIDE_ESC) fuzz_fail("a control character in what is said");
    if (i == cap) fuzz_fail("what is said has no end inside its room");
    free(out);
}
