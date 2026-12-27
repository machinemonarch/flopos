/* vga.c as the kernel has it, and a way in for framecheck.c: the canvas,
 * the shadow and the card set by hand, as vga_go_big would. */
#include "vga.c"

void hx_setup(u8 *hi, u8 *shadow, u8 *lfb)
{
    s_hibuf = s_hi = hi;
    s_shadow = shadow;
    s_lfb = lfb;
    s_trust = 0;
}

/* After a frame: does the shadow say truly what the card holds?  (Or,
 * while a whole screen waits to be swapped in, the canvas.)  1 if not. */
int hx_bad(void)
{
    const u8 *says = s_shadow;
    u32 i;
#ifndef OLD
    if (s_pend) says = s_hi;
#endif
    if (!s_trust) return 0;
    for (i = 0; i < HI_W * HI_H; i++) if (says[i] != s_lfb[i]) return 1;
    return 0;
}
