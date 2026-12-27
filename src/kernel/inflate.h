/* inflate.h -- packed programs on the floppy (inflate.c). */
#ifndef INFLATE_H
#define INFLATE_H
#include "flopos.h"
/* inflate_zlib's answers when it did not unpack (see inflate.c). */
#define Z_HEAD (-1)
#define Z_BUSY (-2)
#define Z_DATA (-3)
#define Z_SUM  (-4)
int inflate_zlib(const u8 *in, u32 n, u8 *out, u32 cap);
int inflate_jumps(const u8 *in, u32 n, u8 *out, u32 cap);  /* the same, its jumps turned back (FLZ2) */
int inflate_raw(const u8 *in, u32 n, u8 *out, u32 cap);   /* bare deflate, for apps */
void inflate_idle(void);                 /* an app is over: no unpack is under way */
u8 *load_whole(const FsFile *f, u32 max, u32 *len);
int load_packed(const FsFile *f, u8 *dest, u32 room, const char **why);
#endif
