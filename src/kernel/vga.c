/* ===========================================================================
 * vga.c -- mode 13h: 320x200, 256 colours, one byte per pixel.
 *
 * The BIOS already put the card in mode 13h back in the boot sector, so
 * there is no register programming here at all -- just a back buffer, a
 * retrace wait and a 64000-byte blit.  Everything draws into g_back and
 * appears when vga_present() is called, which keeps the effects free of
 * tearing and lets them read back what they drew last frame.
 *
 * The DAC is six bits per channel, so palette entries run 0..63.
 * ===========================================================================
 */
#include "flopos.h"
#include "io.h"

#define DAC_READ_INDEX  0x3C7
#define DAC_WRITE_INDEX 0x3C8
#define DAC_DATA        0x3C9
#define INPUT_STATUS_1  0x3DA

u8 *g_back;

static u8 s_current[768];                /* what the DAC is holding now    */

/* ---- the big screen ---------------------------------------------------
 * Mode 13h draws 320x200 and the panel has to stretch it to 800x600, by
 * two and a half across and three down.  Neither is a whole number, so a
 * one-pixel line lands on one row of the panel here and two there, and
 * everything looks chewed.
 *
 * At 800x600 nothing is stretched at all.  What changes is where things
 * are drawn: the moving background stays at 320x200, because it is a
 * gradient and nobody can tell it was blown up, and the text is drawn at
 * the full size on top of it, where a letter has four times the pixels to
 * be a letter with.
 *
 * Only exactly 800x600 is taken.  The scaling from 320x200 is then two
 * source pixels to five across and one row to three down, which is a
 * handful of stores and no arithmetic at all per pixel.
 */
static u8  *s_hi;                        /* the 800x600 canvas, when big   */
static u8  *s_hibuf;                     /* allocated once, kept for good  */
static volatile u8 *s_lfb;               /* where the card displays it     */
static u16  s_hmode;
static int  s_composed;          /* the background is already up    */
static u32  s_frames;            /* how many have reached the card  */
static u32  s_worst;             /* the slowest one of them         */
static u32  s_said;              /* when we last mentioned it       */
static u32  s_wholes;            /* whole screens sent, and switches to 800x600 */
#define HI_W 800
#define HI_H 600

/* ---- the 65550's drawing engine ------------------------------------------
 * From C&T's data sheet (65550, rev. 1.5, ch. 12 and appendix E): its
 * registers sit 4 MB past the frame buffer; writing a height into BR08
 * starts a job; BR04 bit 31 says busy.  Used for one thing so far: the
 * background is drawn in 2x2 blocks, so the second row of each pair is
 * mostly the first again -- every other row goes to the card, the engine
 * copies it down inside the card's own memory, and only the pieces of the
 * second rows that differ (where letters are) follow from here.  Half the
 * bytes over the bus, which is the slow part (32 ms for a whole screen). */
static volatile u32 *s_br;               /* its registers, when it is there and works */

/* To the card in 8-byte stores: the FPU's 64-bit whole numbers (exact for
 * every pattern), one bus write where the processor would make two
 * (laptop: a whole screen 3.03 million cycles, not 3.76).  Any place, any
 * length: single bytes up to a 4-byte line and after the last whole 4.
 * The FPU is kept as the caller had it and used from a clean start, so
 * nobody's numbers left in it can turn into wrong pixels. */
#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
static u32 s_sent;                       /* bytes over the bus, for the test line */
#endif
static void card_raw(volatile u8 *d, const u8 *s, u32 n)   /* the FPU already saved */
{
#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
    s_sent += n;
#endif
    while (((u32)d & 3) && n) { *d++ = *s++; n--; }
    if (((u32)d & 4) && n >= 4) { *(volatile u32 *)d = *(const u32 *)s; d += 4; s += 4; n -= 4; }
    for (; n >= 8; n -= 8, d += 8, s += 8)
        __asm__ __volatile__("fildll %1\n\tfistpll %0" : "=m"(*(volatile unsigned long long *)d) : "m"(*(const unsigned long long *)s));
    if (n >= 4) { *(volatile u32 *)d = *(const u32 *)s; d += 4; s += 4; n -= 4; }
    while (n) { *d++ = *s++; n--; }
}
static void to_card(volatile void *dst, const void *src, u32 n)
{
    u8 fpu[108];
    __asm__ __volatile__("fnsave %0" : "=m"(fpu));
    card_raw((volatile u8 *)dst, (const u8 *)src, n);
    __asm__ __volatile__("frstor %0" : : "m"(fpu));
}
/* Only what changed goes over the bus.  s_shadow is what the card holds,
 * byte for byte, whenever s_trust says so: the picture is compared with it
 * in 32-byte pieces (in memory, cheap) and only the pieces that differ go
 * to the card (over the bus, dear), pieces side by side as one run.  The
 * moving background shows a new picture every other frame (mood.c draws
 * half of it a frame): then most of the screen changes, and comparing
 * would only add to sending it all.  So a whole screen is first sampled,
 * one piece in 61; if more than half of those changed, all of it goes
 * (and the shadow catches up below, s_pend).  Anything
 * that writes the card some other way clears s_trust, and the next whole
 * screen goes whole. */
static u8 *s_shadow;
static int s_trust, s_whole;             /* s_whole: the last whole screen went whole (test line) */
/* A whole screen sent is not copied into the shadow: the canvas is, byte
 * for byte, what the card holds (s_pend), and the next frame that draws
 * over all of it swaps the two -- half a megabyte not copied each time.
 * Anyone else asking for the canvas gets the copy made first. */
static int s_pend;
void vga_forget(void) { s_trust = 0; s_pend = 0; }
static void settle(void)                 /* the shadow brought up to the card, by copying */
{
    if (s_pend) memcpy32(s_shadow, s_hi, (u32)HI_W * HI_H / 4);
    s_pend = 0;
}
/* The canvas, for someone about to draw over every pixel of it. */
u8 *vga_canvas_fresh(void)
{
    if (s_pend) { u8 *b = s_hibuf; s_hibuf = s_shadow; s_shadow = b; s_hi = s_hibuf; s_pend = 0; }
    return s_hi ? s_hi : g_back;
}

#define PIECES ((u32)HI_W * HI_H / 32)
/* Bytes a..b-1 of the picture (both multiples of 4) to the card. */
static void send_diff(u32 a, u32 b)
{
    const u32 *p = (const u32 *)s_hi;
    u32 *h = (u32 *)s_shadow;
    u32 i = a >> 2, e = b >> 2, run = ~0u, j, k, d;
    u8 fpu[108];
    if (b <= a) return;
    if (!s_shadow) { to_card(s_lfb + a, s_hi + a, b - a); return; }
    if (s_pend) { s_pend = 0; s_trust = 0; }   /* drawn on unasked: the shadow cannot say what changed */
    if (a == 0 && e == 8 * PIECES) {
        u32 n = 0;
        if (s_trust)
            for (i = 0; i < 8 * PIECES; i += 8 * 61) {
                for (d = 0, k = i; k < i + 8; k++) d |= p[k] ^ h[k];
                n += d != 0;
            }
        i = 0;
        s_whole = !s_trust || n > PIECES / 61 / 2;
        if (s_whole) {
            to_card(s_lfb, s_hi, (u32)HI_W * HI_H);
            s_trust = 1;
            s_pend = 1;
            return;
        }
    }
    if (!s_trust) { to_card(s_lfb + a, s_hi + a, b - a); return; }
    __asm__ __volatile__("fnsave %0" : "=m"(fpu));
    for (;;) {
        if (run == ~0u && !(i & 7))      /* the usual case, whole pieces that match: passed over fast */
            for (; e - i >= 8; i += 8)
                if ((p[i] ^ h[i]) | (p[i + 1] ^ h[i + 1]) | (p[i + 2] ^ h[i + 2]) | (p[i + 3] ^ h[i + 3]) |
                    (p[i + 4] ^ h[i + 4]) | (p[i + 5] ^ h[i + 5]) | (p[i + 6] ^ h[i + 6]) | (p[i + 7] ^ h[i + 7])) break;
        if (i >= e) break;
        j = (i | 7) + 1;
        if (j > e) j = e;
        for (d = 0, k = i; k < j; k++) d |= p[k] ^ h[k];
        if (d) {
            for (k = i; k < j; k++) h[k] = p[k];
            if (run == ~0u) run = i;
        } else if (run != ~0u) {
            card_raw(s_lfb + 4 * run, s_hi + 4 * run, 4 * (i - run));
            run = ~0u;
        }
        i = j;
    }
    if (run != ~0u) card_raw(s_lfb + 4 * run, s_hi + 4 * run, 4 * (e - run));
    __asm__ __volatile__("frstor %0" : : "m"(fpu));
}
#undef PIECES

int g_ab_noblt = 1;                      /* the row-doubling copy is off: on the screen in view it shows each
                                          * odd row wrong for a moment, every frame.  Test builds: command blt */
#define BR(n) (s_br[n])
static int blt_wait(void)
{
    u32 n;
    for (n = 0; n < 4000000u; n++) if (!(BR(4) & 0x80000000u)) return 1;
    return 0;
}
static u8 xr(u8 i) { outb(0x3D6, i); return inb(0x3D7); }
/* Is it the 65550, and does a small fill off the screen read back right? */
static void blt_find(void)
{
    volatile u8 *at = s_lfb + 0x100000;
    int i, ok = 1;
    s_br = 0;
    if (xr(0x00) != 0x2C || xr(0x01) != 0x10 || xr(0x02) != 0xE0 || xr(0x03) != 0x00) return;
    wall_map_io((u32)s_lfb + 0x400000u, 0x20000);
    s_br = (volatile u32 *)(s_lfb + 0x400000);
    outb(0x3D6, 0x20); outb(0x3D7, 0x00);             /* 8 bits a pixel */
    if (!blt_wait()) { s_br = 0; serial_print("[vga] drawing engine stuck busy: not used\n"); return; }
    for (i = 0; i < 64; i++) at[i] = 0;
    BR(1) = 0xA5; BR(0) = 64u << 16; BR(7) = 0x100000;
    BR(4) = 0xF0 | (1u << 18) | (1u << 19);           /* the colour in BR01, no pattern read */
    BR(8) = (1u << 16) | 64u;
    if (!blt_wait()) ok = 0;
    for (i = 0; i < 64; i++) if (at[i] != 0xA5) ok = 0;
    if (!ok) s_br = 0;
    serial_printf("[vga] drawing engine: %s\n", ok ? "found, used" : "did not fill right: not used");
}

/* The whole canvas to the card in half the bytes (see above).  Returns 0
 * when the engine is not to be used. */
static int blt_present(void)
{
    static u32 diff[HI_H / 2];           /* per row pair: which 32-byte pieces differ, a bit each (25) */
    const u8 *c = s_hi;
    volatile u8 *d = s_lfb;
    int y, k;
    if (!s_br || g_ab_noblt || !blt_wait()) return 0;
    s_trust = 0; s_pend = 0;             /* the card is written behind the shadow's back */
    for (y = 0; y < HI_H / 2; y++) {     /* the even rows, and which pieces of the odd ones differ */
        const u32 *e = (const u32 *)(c + 2 * y * HI_W), *o = e + HI_W / 4;
        u32 m = 0;
        for (k = 0; k < HI_W / 32; k++) {
            const u32 *a = e + 8 * k, *b = o + 8 * k;
            if ((a[0] ^ b[0]) | (a[1] ^ b[1]) | (a[2] ^ b[2]) | (a[3] ^ b[3]) |
                (a[4] ^ b[4]) | (a[5] ^ b[5]) | (a[6] ^ b[6]) | (a[7] ^ b[7])) m |= 1u << k;
        }
        diff[y] = m;
        to_card(d + 2 * y * HI_W, e, HI_W);
    }
    BR(0) = (2u * HI_W << 16) | (2u * HI_W);           /* every other row, there and here */
    BR(6) = 0; BR(7) = HI_W; BR(4) = 0xCC;             /* a plain copy from the card's own memory */
    BR(8) = ((u32)(HI_H / 2) << 16) | HI_W;
    if (!blt_wait()) { s_br = 0; serial_print("[vga] drawing engine stopped answering: not used\n"); return 0; }
    for (y = 0; y < HI_H / 2; y++) {
        u32 m = diff[y];
        const u8 *o = c + (2 * y + 1) * HI_W;
        volatile u8 *od = d + (2 * y + 1) * HI_W;
        while (m) {
            int k0 = __builtin_ctz(m), k1 = k0;
            while (k1 < 25 && (m >> k1) & 1) k1++;
            to_card(od + 32 * k0, o + 32 * k0, (u32)(k1 - k0) * 32);
            m &= ~(((1u << (k1 - k0)) - 1) << k0);
        }
    }
    return 1;
}
#undef BR

void vga_init(void)
{
    g_back = (u8 *)halloc(SCR_PIX + 1024);   /* slack for sloppy writes    */
    memset8(g_back, 0, SCR_PIX);
}

/* Take over whatever the boot sector left on the screen -- Saffran -- as
 * the back buffer and the current palette, so the first frame the kernel
 * draws carries on from him instead of starting from black. */
void vga_adopt(void)
{
    int i;
    memcpy32(g_back, (const void *)VGA_FB, SCR_PIX / 4);
    outb(DAC_READ_INDEX, 0);
    for (i = 0; i < 768; i++) s_current[i] = inb(DAC_DATA);
}

/* Park on the leading edge of vertical retrace.  Two waits: first for any
 * retrace already in progress to end, then for the next one to start, so we
 * always get a full frame of quiet time afterwards.
 *
 * Not every chip drives this bit the way a standard VGA does, especially
 * one feeding an LCD through its own scaler.  A frame is about 14ms, so
 * anything past 100,000 polls -- the far side of 100ms -- means the bit is
 * never going to change, and we stop asking.  Tearing is a far better
 * outcome than spending a fifth of a second a frame waiting for nothing. */
static int s_retrace_ok = 1;
static u32 s_retrace_polls;

void vga_wait_retrace(void)
{
    u32 guard;

    if (!s_retrace_ok) return;

    guard = 0;
    while ((inb(INPUT_STATUS_1) & 0x08) && ++guard < 100000) { }
    if (guard >= 100000) { s_retrace_ok = 0; return; }

    guard = 0;
    while (!(inb(INPUT_STATUS_1) & 0x08) && ++guard < 100000) { }
    if (guard >= 100000) { s_retrace_ok = 0; return; }

    s_retrace_polls = guard;
}

int vga_retrace_works(void) { return s_retrace_ok; }
u32 vga_retrace_polls(void) { return s_retrace_polls; }

int vga_is_big(void)  { return s_hi != 0; }
u8 *vga_canvas(void)  { settle(); return s_hi ? s_hi : g_back; }
int vga_width(void)   { return s_hi ? HI_W : SCR_W; }
int vga_height(void)  { return s_hi ? HI_H : SCR_H; }
int vga_pitch(void)   { return s_hi ? HI_W : SCR_W; }
int vga_scale(void)   { return s_hi ? 2 : 1; }
u16 vga_big_mode(void){ return s_hmode; }
volatile u8 *vga_lfb(void) { return s_hi ? s_lfb : 0; }

/* 320 across becomes 800: every two source pixels become five. */
static void expand_row(u8 *dst, const u8 *src)
{
    int i;
    for (i = 0; i < SCR_W; i += 2) {
        u8 a = src[i], b = src[i + 1];
        dst[0] = a; dst[1] = a; dst[2] = a;
        dst[3] = b; dst[4] = b;
        dst += 5;
    }
}

/* Blow the small buffer up into the big one.  Each source row is expanded
 * once and then copied twice, because 200 into 600 is exactly three. */
void vga_compose(void)
{
    u8 *d;
    int y;

    if (!s_hi) return;
    d = vga_canvas_fresh();              /* every pixel of it, below */
    s_composed = 1;

    for (y = 0; y < SCR_H; y++) {
        expand_row(d, g_back + y * SCR_W);
        memcpy32(d + HI_W, d, HI_W / 4);
        memcpy32(d + 2 * HI_W, d, HI_W / 4);
        d += 3 * HI_W;
    }
}

/* The big picture, back down to 320x200: the vortex photographs the small
 * buffer and swirls that, and at 800x600 the text is not in it -- it was
 * drawn straight onto the big one.  Every fifth-of-two-and-a-halfth pixel
 * is enough for something about to be spun into a whirlpool. */
void vga_shrink(void)
{
    int x, y;
    if (!s_hi) return;
    for (y = 0; y < SCR_H; y++) {
        const u8 *src = s_hi + (y * 3 + 1) * HI_W;
        u8 *dst = g_back + y * SCR_W;
        for (x = 0; x < SCR_W; x++) dst[x] = src[(x * 5) / 2 + 1];
    }
}

/* The three switches every VGA has that can each leave a running screen
 * black: the sequencer's "screen off", the mask on the colour table, and
 * the attribute controller's "video on".  What they were goes down the
 * wire, and then they are put right. */
static void switches(const char *when)
{
    u8 sr1, mask, attr;
    outb(0x3C4, 0x01); sr1 = inb(0x3C5);
    mask = inb(0x3C6);
    (void)inb(INPUT_STATUS_1);           /* 3C0 takes an index next        */
    attr = inb(0x3C0);
    serial_printf("[vga] %s: screen-off %x, colour mask %x, video-on %x\n",
                  when, (u32)(sr1 & 0x20), (u32)mask, (u32)(attr & 0x20));
    if (sr1 & 0x20) { outb(0x3C4, 0x01); outb(0x3C5, (u8)(sr1 & ~0x20)); }
    if (mask != 0xFF) outb(0x3C6, 0xFF);
    (void)inb(INPUT_STATUS_1);
    outb(0x3C0, 0x20);
}

/* A moment after the start, with the gate up.  Now and then the panel
 * has stayed black at the start with everything running behind it, and
 * Ctrl+Shift+F5 has always brought it back.  The wire shows the chip's
 * panel and extension registers the same in a black start as in a lit
 * one, and a test build read the picture back from the card whole at a
 * gate where Ctrl+Shift+F5 was needed, so what is left is what neither
 * says: the colour table.  It is read back and compared with what was written, the switches and
 * the panel's off switches looked at, and then, whatever was found, the
 * whole colour table and a whole screen go to the card again -- what
 * Ctrl+Shift+F5 does, without switching the mode. */
void vga_recheck(void)
{
    int i, bad = 0;
    outb(DAC_READ_INDEX, 0);
    for (i = 0; i < 768; i++) if ((inb(DAC_DATA) ^ s_current[i]) & 63) bad++;
    serial_printf("[vga] the colour table read back: %u of 768 wrong\n", (u32)bad);
    switches("a moment in");
    panel_wake();
    vga_set_palette(s_current);
    s_trust = 0; s_pend = 0;             /* the next frame goes whole */
}

/* Ask the card for 800x600 in 256 colours with the whole screen as one
 * flat stretch of memory.  Returns 0 and changes nothing if it cannot,
 * which leaves everything exactly as it was. */
int vga_go_big(void)
{
    VbeMode m;
    int i;
    u32 r;

    if (s_hi) return 1;
    if (!vbe_probe()) return 0;

    for (i = 0; i < 128; i++) {
        int mode = vbe_mode_at(i);
        if (mode < 0) return 0;
        if (!vbe_mode_info((u16)mode, &m)) continue;
        if (!vbe_is_graphics(&m) || !vbe_has_lfb(&m)) continue;
        if (m.width != HI_W || m.height != HI_H || m.bpp != 8) continue;
        if (m.pitch != HI_W) continue;   /* a padded row would need care   */
        break;
    }
    if (i >= 128) return 0;

    /* halloc does not come back empty-handed, it stops the machine, so
     * the room has to be checked before asking for it.  Half a megabyte is
     * nothing against 32MB and everything against a machine that fell back
     * to conventional memory. */
    /* Allocated once and kept: every trip up and down used to take
     * another half megabyte, and the allocator gives nothing back. */
    if (!s_hibuf) {
        if (heap_total() - heap_used() < HI_W * HI_H + 2048) return 0;
        s_hibuf = (u8 *)halloc(HI_W * HI_H + 1024);
        if (heap_total() - heap_used() >= HI_W * HI_H + (1u << 20)) s_shadow = (u8 *)halloc(HI_W * HI_H + 1024);   /* the same slack: the two swap */
    }
    s_hi = s_hibuf;
    memset8(s_hi, 0, HI_W * HI_H);

    /* Start from the BIOS's own 320x200, freshly set, every time.  The
     * one switch to 800x600 seen to fail -- a black panel with the machine
     * running and frames going out -- came after a long session with the
     * panel stretching 13h up; the ones that worked came straight after a
     * fresh mode set by the BIOS.  So the state the chip is in when it is
     * asked for 800x600 is now always that one, whatever happened before.
     * Stretching is off in it, which is right: at 800x600 the picture is
     * the size of the screen and there is nothing to stretch. */
    bios_int(0x10, 0x0013, 0, 0, 0, 0, 0);
    if (panel_present()) panel_set_wide(0);

    /* Sometimes the glass still came up dark at the start, with everything
     * running behind it.  The best guess: each mode set switches the
     * panel's power off and on again in timed steps, and the second set
     * arrived while the first was still stepping.  So the panel is given
     * time to finish before it is asked again, and what its registers hold
     * before and after goes down the wire, so a dark start can be told
     * from a lit one. */
    delay_ms(400);
    panel_tell("before 800x600");

    /* 0x4000 on the mode number is what asks for the flat stretch. */
    r = bios_int(0x10, 0x4F02, (u16)(m.mode | 0x4000), 0, 0, 0, 0);
    if ((r & 0xFFFF) != 0x004F) {
        s_hi = 0;
        if (panel_present()) panel_set_wide(1);
        return 0;
    }

    wall_map(m.lfb, (u32)m.pitch * m.height);
    s_lfb = (volatile u8 *)m.lfb;
    s_trust = 0; s_pend = 0;             /* a new mode: the card holds nothing we know */
    s_hmode = m.mode;
    s_composed = 0;

    /* Sixteen bytes before half a million.  If the card's memory does not
     * answer, this is where the machine stops, and the wire will have said
     * so -- which is the difference between a bug I can find and a bug I
     * can only speculate about. */
    {
        int i, ok = 1;
        for (i = 0; i < 16; i++) s_lfb[i] = (u8)(i * 17);
        for (i = 0; i < 16; i++) {       /* and black again: else they shine in the corner while the panel settles */
            if (s_lfb[i] != (u8)(i * 17)) ok = 0;
            s_lfb[i] = 0;
        }
        if (!ok) {
            /* Memory that does not hold what was written to it is not a
             * screen.  Back to 13h before anything else trusts it. */
            serial_printf("[vga] frame buffer at %x does not hold data\n",
                          (u32)m.lfb);
            bios_int(0x10, 0x0013, 0, 0, 0, 0, 0);
            s_hi = 0;
            if (panel_present()) panel_set_wide(1);
            vga_set_palette(s_current);
            return 0;
        }
    }
    /* The retrace bit still works in VESA modes on this family; if it ever
     * does not, the first wait times out and stops asking. */
    s_retrace_ok = 1;

    switches("after the switch");
    delay_ms(400);
    panel_wake();                        /* and the panel's own off switches */
    panel_tell("after 800x600");

    vga_set_palette(s_current);          /* the mode change cleared it     */
    blt_find();
    serial_printf("[vga] 800x600, mode %x, frame buffer at %x\n",
                  (u32)m.mode, (u32)m.lfb);
    s_frames = 0;
    s_worst = 0;
    s_said = 0;
    s_wholes++;
    return 1;
}

/* Back to 320x200, which is a safety valve rather than a feature: if the
 * big mode comes out wrong on a panel I cannot see, there has to be a way
 * to say so from the keyboard rather than from the power switch. */
void vga_go_small(void)
{
    if (!s_hi) return;
    bios_int(0x10, 0x0013, 0, 0, 0, 0, 0);
    s_hi = 0;
    s_pend = 0;                          /* nothing to swap in on the small screen */
    if (panel_present()) panel_set_wide(1);   /* 13h needs it again       */
    s_retrace_ok = 1;
    vga_set_palette(s_current);
}

/* Down and straight back up.  If the panel ever comes up black -- the
 * machine running, the picture going out, nothing to see -- asking for
 * 800x600 again is the cure, and this is what `screen big` does when the
 * screen already thinks it is big. */
/* 320x200 set again, stretched as it was: Ctrl+Shift+F5 on the small
 * screen. */
void vga_redo_small(void)
{
    if (s_hi) return;
    bios_int(0x10, 0x0013, 0, 0, 0, 0, 0);
    if (panel_present()) panel_set_wide(panel_wide());
    panel_wake();
    s_retrace_ok = 1;
    vga_set_palette(s_current);
}

int vga_redo_big(void)
{
    vga_go_small();
    return vga_go_big();
}

/* How many whole screens have gone to the card, from anywhere, and new
 * modes: whoever sends only parts can tell that the card still holds
 * what it last sent. */
u32 vga_wholes(void) { return s_wholes; }

void vga_present(void)
{
    s_wholes++;
    if (s_hi) {
        /* Anything that drew into the small buffer and then presented --
         * the boot screen, the arrival, the vortex -- never knew about the
         * big one.  Blow it up for them. */
        if (!s_composed) vga_compose();
        s_composed = 0;

        /* The first three frames each say so before and after.  If the
         * machine dies on the way to the screen, the wire ends mid-pair
         * and names the frame it died on. */
        /* Timed, because a machine too slow for this should say so and
         * step back down rather than crawl.  Three frames is enough to
         * tell.  Two seconds in, the rate goes down the wire once, which
         * is the number worth having from a machine I cannot watch. */
        {
            u32 a = ms_now(), took;

            {
#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
                static u32 cyc, n, f;
                u32 c0 = tsc32();
#endif
                if (!blt_present()) send_diff(0, (u32)HI_W * HI_H);
#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
                cyc += tsc32() - c0;
                f++;
                if (++n == 100) {
                    static u8 *was;                    /* the picture 100 frames ago, then one frame ago */
                    static u32 turn;
                    u32 i, bad = 0, moved = 0;         /* read the card back: is it the picture? */
                    for (i = 0; i < (u32)HI_W * HI_H; i += 4)
                        if (*(volatile u32 *)(s_lfb + i) != *(const u32 *)(s_hi + i)) bad++;
                    serial_printf("[vga] a whole screen to the card: %u cycles, %u bytes (%s), read back: %u wrong\n", cyc / f, s_sent / f,
                                  s_br && !g_ab_noblt ? "with the engine" : s_whole ? "whole: most of it had changed" : s_shadow ? "only what changed" : "processor alone", bad);
                    if (!was) was = halloc((u32)HI_W * HI_H);
                    cyc = n = f = s_sent = 0;
                    if (was) {                         /* every other time: how much changed in ONE frame */
                        if (turn++ & 1) {
                            for (i = 0; i < (u32)HI_W * HI_H; i += 32) {
                                const u32 *x = (const u32 *)(was + i), *y = (const u32 *)(s_hi + i);
                                u32 k, dif = 0;
                                for (k = 0; k < 8; k++) dif |= x[k] ^ y[k];
                                if (dif) moved++;
                            }
                            serial_printf("[vga] changed since the frame before: %u of %u pieces of 32\n",
                                          moved, (u32)HI_W * HI_H / 32);
                        } else { memcpy32(was, s_hi, (u32)HI_W * HI_H / 4); n = 99; }
                    }
                }
#endif
            }
            took = ms_now() - a;
            s_frames++;
            if (s_frames <= 3 && took > s_worst) s_worst = took;

            if (!s_said) s_said = ms_now();
            else if (s_said != 1 && ms_now() - s_said >= 2000) {
                serial_printf("[vga] %u frames in 2 seconds, %u ms to send one\n",
                              s_frames, took);
                s_said = 1;
            }

            if (s_frames == 3 && s_worst > 400) {
                serial_printf("[vga] %u ms a frame is too slow, back to 320x200\n",
                              s_worst);
                vga_go_small();
            }
        }
        return;
    }
    vga_wait_retrace();
    memcpy32((void *)VGA_FB, g_back, SCR_PIX / 4);
}

/* What was under a covering window was not drawn this frame: the big
 * picture keeps what it had, and is not blown up again from the small. */
void vga_keep_composed(void) { s_composed = 1; }

/* Only the rows that changed, to the card. */
void vga_present_rows(int y0, int y1)
{
    if (!s_hi) { vga_present(); return; }
    if (y0 < 0) y0 = 0;
    if (y1 >= HI_H) y1 = HI_H - 1;
    s_composed = 0;
    if (y1 < y0) return;
    send_diff((u32)y0 * HI_W, (u32)(y1 + 1) * HI_W);
}

void vga_set_palette(const u8 *pal768)
{
    /* Loading the DAC mid-scanline shows up as speckle on real hardware,
     * so do it in the retrace gap. */
    vga_wait_retrace();
    vga_set_colours(0, 256, pal768);
}

void vga_get_palette(u8 *out768)
{
    int i;
    for (i = 0; i < 768; i++) out768[i] = s_current[i];
}

/* Cross-fade the DAC from wherever it is to a new palette. */
void vga_fade_to(const u8 *pal768, int steps)
{
    static u8 from[768], tmp[768];
    int i, s;

    if (steps < 1) steps = 1;
    for (i = 0; i < 768; i++) from[i] = s_current[i];

    for (s = 1; s <= steps; s++) {
        for (i = 0; i < 768; i++) {
            int a = from[i], b = pal768[i];
            tmp[i] = (u8)(a + ((b - a) * s) / steps);
        }
        vga_set_palette(tmp);
        /* Each step is paced by the screen's own refresh.  Where that
         * cannot be seen, by the clock instead -- otherwise a fade that
         * should take a quarter of a second is over before it is visible. */
        if (!s_retrace_ok) delay_ms(14);
    }
}

void vga_fade_out(int steps)
{
    static u8 black[768];
    int i;
    for (i = 0; i < 768; i++) black[i] = 0;
    vga_fade_to(black, steps);
}

/* A few palette entries, straight to the card, without waiting for the
 * retrace: eight colours are over in microseconds. */
void vga_set_colours(int first, int n, const u8 *rgb)
{
    int i;
    outb(DAC_WRITE_INDEX, (u8)first);
    for (i = 0; i < n * 3; i++) {
        s_current[first * 3 + i] = rgb[i];
        outb(DAC_DATA, rgb[i]);
    }
}

/* Only a rectangle of the canvas to the card: the HUD, over a window
 * that is otherwise unchanged, is a third of the width it would be. */
void vga_present_rect(int x0, int y0, int x1, int y1)
{
    int y;
    if (!s_hi) { vga_present(); return; }
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    x0 &= ~3; x1 |= 3;
    if (x1 >= HI_W) x1 = HI_W - 1;
    if (y1 >= HI_H) y1 = HI_H - 1;
    s_composed = 0;
    for (y = y0; y <= y1; y++)
        send_diff((u32)(y * HI_W + x0), (u32)(y * HI_W + x1 + 1));
}
