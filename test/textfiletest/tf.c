/* tf.c -- lib/textfile on this PC, for textfiletest.py.
 *
 *   tf table ENC        each byte 0x80..0xFF read in ENC (0 UTF-8, 1 cp1252,
 *                       2 cp437): its Unicode number (0: none), one a line
 *   tf trip ENC < FILE  FILE read and written again: exit 1 if a byte differs
 *   tf guess DOS < FILE the encoding tf_guess gives
 *   tf shown CP         what is drawn for Unicode CP, in hex
 *   tf dos              each byte 0..0xFF of DOS's text: what is drawn for it, in hex
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "textfile.h"

static u8 in[1 << 22], out[3 << 22];

int main(int argc, char **argv)
{
    int enc = argc > 2 ? atoi(argv[2]) : 0;
    if (argc > 1 && !strcmp(argv[1], "table")) {
        int b;
        for (b = 0x80; b < 0x100; b++) {
            u8 x = (u8)b;
            int c;
            tf_get(enc, &x, &x + 1, &c);
            printf("%x\n", c >= TF_RAW && c < TF_RAW + 0x100 ? 0 : tf_unicode(c));
        }
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "trip")) {
        size_t n = fread(in, 1, sizeof in, stdin), i = 0, o = 0;
        while (i < n) {
            int c, k = tf_get(enc, in + i, in + n, &c), m = tf_put(enc, c, out + o);
            if (m <= 0) { printf("no place for %x at %zu\n", c, i); return 1; }
            i += (size_t)k; o += (size_t)m;
        }
        if (o != n || memcmp(in, out, n)) { printf("differs (%zu bytes, %zu back)\n", n, o); return 1; }
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "guess")) {
        size_t n = fread(in, 1, sizeof in, stdin);
        printf("%d\n", tf_guess(in, (u32)n, enc));
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "shown")) {
        printf("%x\n", tf_shown(tf_char((u32)strtoul(argv[2], 0, 16))));
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "dos")) {
        int b, c;
        for (b = 0; b < 0x100; b++) {
            u8 x = (u8)b;
            tf_get(TF_CP437, &x, &x + 1, &c);
            printf("%x\n", c < 32 || (c >= TF_RAW && c < TF_RAW + 0x100) ? 0 : tf_shown(c));
        }
        return 0;
    }
    return 2;
}
