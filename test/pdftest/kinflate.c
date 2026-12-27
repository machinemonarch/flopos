/* kinflate.c -- the kernel's inflate (src/kernel/inflate.c) for the PDF
 * test on this PC: what owl gets through the app table, linked straight in. */
#include "flopos.h"
#include "inflate.h"
#include <stdlib.h>

int fs_read(const FsFile *f, u8 *b, u32 m) { (void)f; (void)b; (void)m; return -1; }
void *halloc(usize n) { return malloc(n ? n : 1); }
void hgive_back(void *p, usize n) { (void)p; (void)n; }
void busy_breathe(void) { }             /* no screen here */
int busy_share(int pct) { (void)pct; return 0; }
