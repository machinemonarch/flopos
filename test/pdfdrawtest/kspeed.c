/* kspeed.c -- what the kernel's inflate (src/kernel/inflate.c) needs, for
 * test/pdfdrawtest/speed.c, built as an app is: no file system, no screen. */
#include "flopos.h"
#include "inflate.h"

int fs_read(const FsFile *f, u8 *b, u32 m) { (void)f; (void)b; (void)m; return -1; }
void *halloc(usize n) { (void)n; return 0; }
void hgive_back(void *p, usize n) { (void)p; (void)n; }
void busy_breathe(void) { }
int busy_share(int pct) { (void)pct; return 0; }
