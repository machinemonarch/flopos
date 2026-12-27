/* unpackcheck -- the kernel's own unpacker, built for the PC the build runs on.
 *
 *     unpackcheck PACKED OUT
 *
 * PACKED is a file as the floppy carries it ("FLZ1" or "FLZ2", the size,
 * then the stream).  It is unpacked by src/kernel/inflate.c itself, the
 * very source the kernel is built from (the copy start.S uses, which has
 * no screen to draw between pieces): jumps turned back and checksum
 * checked as the kernel will.  What comes out is written to OUT, for
 * tools/build/mkimage.py to compare with the program as it was built,
 * byte for byte.  Anything the kernel would refuse ends with a line
 * saying why, nothing written, and a failing exit code.
 *
 * The kernel's own headers are for a 32-bit machine with no C library, so
 * the few names inflate.c needs from them are given here, same widths. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FLOPOS_H
#define IO_H
typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned int   u32;
typedef signed int     s32;
typedef unsigned int   usize;
typedef struct FsFile FsFile;            /* named in inflate.h; nothing here uses one */
static inline void memcpy8(void *d, const void *s, usize n) { memcpy(d, s, n); }

#define BOOT_INFLATE
#include "../../src/kernel/inflate.c"

int main(int argc, char **argv)
{
    FILE *f;
    u8 *in, *out;
    long n;
    u32 size;
    int r, kind;
    if (argc != 3) { fprintf(stderr, "usage: unpackcheck PACKED OUT\n"); return 2; }
    if (!(f = fopen(argv[1], "rb"))) { fprintf(stderr, "unpackcheck: cannot read %s\n", argv[1]); return 2; }
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n < 14 || !(in = malloc((size_t)n)) || fread(in, 1, (size_t)n, f) != (size_t)n) { fprintf(stderr, "unpackcheck: %s is too short\n", argv[1]); return 1; }
    fclose(f);
    if (in[0] != 'F' || in[1] != 'L' || in[2] != 'Z' || (in[3] != '1' && in[3] != '2')) { fprintf(stderr, "unpackcheck: %s is not packed\n", argv[1]); return 1; }
    kind = in[3] - '0';
    size = in[4] | ((u32)in[5] << 8) | ((u32)in[6] << 16) | ((u32)in[7] << 24);
    if (size > (64u << 20) || !(out = malloc(size ? size : 1))) { fprintf(stderr, "unpackcheck: %s says it holds %u bytes\n", argv[1], size); return 1; }
    r = kind == 2 ? inflate_jumps(in + 8, (u32)n - 8, out, size) : inflate_zlib(in + 8, (u32)n - 8, out, size);
    if (r != (int)size) {
        fprintf(stderr, "unpackcheck: the kernel would refuse %s (%s)\n", argv[1],
                r == Z_HEAD ? "not a zlib stream" : r == Z_DATA ? "the packed bytes do not unpack" :
                r == Z_SUM ? "the checksum is another" : "it is shorter than it says");
        return 1;
    }
    if (!(f = fopen(argv[2], "wb")) || fwrite(out, 1, size, f) != size || fclose(f)) { fprintf(stderr, "unpackcheck: cannot write %s\n", argv[2]); return 2; }
    return 0;
}
