/* inflate.c -- the kernel's unpacker (src/kernel/inflate.c), given damaged
 * packed programs: it must refuse them or unpack them, and never read or
 * write past either buffer.  Undamaged ones must come back whole (their
 * Adler-32 is checked as they unpack).  Each input is unpacked twice, the
 * second time with another unpack (its own code tables) tried from inside
 * every breath, as a frame would: the first must come out the same.  Then
 * once more as a program whose jumps were stored as places ("FLZ2"): the
 * turning back must stay inside what was unpacked, and only a program whose
 * checksum fits afterwards may pass. */
#include "flopos.h"
#include "inflate.h"
#include <stdlib.h>
#include <string.h>

const char *fuzz_name = "inflate";
const u32 fuzz_max = 64 * 1024;
void fuzz_fail(const char *why);

static int s_nest;

void fuzz_one(const u8 *data, u32 len, u32 mode)
{
    u32 cap = mode & 1 ? 256 * 1024 : 4096;        /* room enough, or too little */
    u8 *in = malloc(len ? len : 1), *out = malloc(cap), *again = malloc(cap);   /* exact, so a step past is caught */
    int r1, r2;
    memcpy(in, data, len);
    memset(out, 0, cap); memset(again, 0, cap);
    s_nest = 0;
    r1 = inflate_zlib(in, len, out, cap);
    s_nest = 1;
    r2 = inflate_zlib(in, len, again, cap);
    s_nest = 0;
    if (r1 != r2 || (r1 > 0 && memcmp(out, again, (usize)r1))) fuzz_fail("an unpack from inside a breath changed the one breathing");
    {   /* jumps turned back: nothing past the bytes made is touched */
        int r3;
        memset(again, 0xA5, cap);
        r3 = inflate_jumps(in, len, again, cap);
        if (r3 > (int)cap) fuzz_fail("more unpacked than there was room for");
        if (r1 >= 0 && (u32)r1 < cap) { u32 i; for (i = (u32)r1; i < cap; i++) if (again[i] != 0xA5) fuzz_fail("the turning back wrote past the program"); }
    }
    free(in); free(out); free(again);
}

int fs_read(const FsFile *f, u8 *b, u32 m) { (void)f; (void)b; (void)m; return -1; }   /* load_packed and load_whole are not fuzzed here */
void *halloc(usize n) { return malloc(n ? n : 1); }
void hgive_back(void *p, usize n) { (void)p; (void)n; }
void busy_breathe(void)                     /* no screen here: a frame that tries to unpack */
{
    static const u8 dyn[] = {                /* 890 bytes of counted sheep, one block with codes of its own */
        0x5d,0xd2,0x49,0x0a,0xc3,0x30,0x10,0x44,0xd1,0xab,0xe8,0x00,0x59,0xb8,0xa7,0x0c,0xf8,0x3c,0x86,0x2c,0x0d,0xd9,0xc4,0x3e,
        0x7d,0x42,0x82,0x4d,0xd7,0x5f,0x7e,0x10,0xc5,0x43,0xd2,0x34,0x5e,0xcf,0x65,0x59,0x2f,0xe3,0xbd,0xed,0xfb,0x36,0x0f,0x3b,
        0xfa,0x9f,0x7e,0xe4,0xaf,0xe2,0xac,0x6f,0xe4,0x79,0x72,0x1e,0x85,0x95,0xab,0xae,0xdc,0x64,0xe5,0xde,0x57,0x1e,0x6d,0xc5,
        0x26,0x62,0xa0,0x31,0xe5,0x98,0x78,0xac,0x83,0x8c,0x22,0x03,0xc9,0xd4,0x64,0x82,0xb2,0xae,0x72,0xaa,0x9c,0x77,0xa4,0x2a,
        0x17,0x95,0x77,0x95,0x53,0xe5,0x50,0xb9,0xaa,0x5c,0x54,0xde,0x55,0x41,0x55,0x40,0x15,0x78,0x3a,0x51,0x45,0x57,0x05,0x55,
        0x01,0x55,0xa8,0x2a,0x44,0x15,0x5d,0x95,0x54,0x25,0x54,0xa9,0xaa,0xd4,0x1f,0xd5,0x55,0x49,0x55,0x42,0x95,0xaa,0x4a,0x51,
        0x65,0x57,0x15,0x55,0x05,0x55,0xa9,0xaa,0x44,0x55,0xf2,0xd1,0xa9,0x2a,0xa8,0x4a,0x55,0x25,0xaa,0xea,0xaa,0x0f };
    static u8 o[1024];
    static int in;                           /* as busy_breathe: never a breath inside a breath */
    if (s_nest && !in) { in = 1; (void)inflate_raw(dyn, sizeof dyn, o, sizeof o); in = 0; }
}
int busy_share(int pct) { (void)pct; return 0; }
