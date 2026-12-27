/* ===========================================================================
 * pull.c -- a new build over the wire; and, in test and A/B builds only,
 * the checks further down.
 *
 * `pull` takes pieces of a floppy image from the PC (tools/laptop/push.py
 * sends only the sectors that changed), writes each where it belongs, then
 * puts the journal and the settings back wherever the new image keeps them
 * and starts the machine again.  A piece:
 *
 *     'P' 'L'  lba (2 bytes)  n (1 byte, sectors, within one track)
 *     n * 512 bytes  crc32 of what came before it (4 bytes)
 *
 * Each is answered on the wire "[pull] ok LBA" or "[pull] bad LBA" (the PC
 * sends it again); n = 0 ends it.  Nothing for 30 s: back to the shell.
 * ===========================================================================
 */
#include "flopos.h"
#include "io.h"

static u32 crc_add(u32 c, const u8 *p, u32 n)
{
    while (n--) {
        int k;
        c ^= *p++;
        for (k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & -(c & 1));
    }
    return c;
}

static int byte_in(u32 ms)
{
    u32 t0 = ms_now();
    int c;
    while ((c = serial_getc()) < 0) {
        if (ms_now() - t0 > ms) return -1;
        __asm__ __volatile__("sti; hlt");
    }
    return c;
}

void cmd_pull(void)
{
    static u8 buf[18 * 512 + 8];
    u32 pieces = 0, sectors = 0;
    int stay = 0;
    if (!serial_wire_on()) { term_print("The wire is off. wire on first."); term_newline(); return; }
    if (disk_is_hard()) { term_print("pull writes the floppy; this started from the hard disk"); term_newline(); return; }
    player_yield();
    serial_raw(1);
    term_print("Taking a new build over the wire...");
    term_newline();
    screen_now();
    serial_printf("[pull] ready\n");    /* last: the PC sends from here on */
    for (;;) {
        u32 i, len, lba, n, crc, got;
        int c = byte_in(30000);
        if (c < 0) { serial_raw(0); serial_printf("[pull] nothing came; back to the shell\n"); return; }
        if (c != 'P' || byte_in(500) != 'L') continue;
        for (i = 0; i < 3; i++) { if ((c = byte_in(500)) < 0) break; buf[i] = (u8)c; }
        if (c < 0) continue;
        lba = (u32)buf[0] | ((u32)buf[1] << 8); n = buf[2];
        if (n > 18 || (n && (lba % 18) + n > 18) || lba + n > 2880) { serial_printf("[pull] bad %u\n", lba); continue; }
        len = 3 + n * 512 + 4;
        for (i = 3; i < len; i++) { if ((c = byte_in(500)) < 0) break; buf[i] = (u8)c; }
        if (c < 0) { serial_printf("[pull] bad %u: %u of %u bytes, ring lost %u\n", lba, i, len, serial_lost()); continue; }
        crc = ~crc_add(~0u, buf, len - 4);
        got = (u32)buf[len - 4] | ((u32)buf[len - 3] << 8) | ((u32)buf[len - 2] << 16) | ((u32)buf[len - 1] << 24);
        if (crc != got) { serial_printf("[pull] bad %u: crc %x, sent %x, ring lost %u\n", lba, crc, got, serial_lost()); continue; }
        if (!n) { stay = lba == 1; break; }      /* 1: only the player changed */
        if (!disk_write_run(lba, n, buf + 3)) {
            (void)disk_swapped();        /* another floppy: the image goes onto it all the same, sent again */
            serial_printf("[pull] bad %u\n", lba);
            continue;
        }
        pieces++; sectors += n;
        serial_printf("[pull] ok %u\n", lba);
        {
            char line[64];
            fmt_str(line, sizeof line, "  %u sectors written, the last at %u", sectors, lba);
            term_print(line); term_newline(); screen_now();
        }
    }
    fs_forget();
    store_moved();
    if (stay) {
        serial_raw(0);
        player_unload();
        serial_printf("[pull] done: %u pieces, %u sectors; the player loads anew\n", pieces, sectors);
        term_print("All there. The player loads anew when music next plays."); term_newline();
        return;
    }
    serial_printf("[pull] done: %u pieces, %u sectors; starting again\n", pieces, sectors);
    term_print("All there. Starting again..."); term_newline(); screen_now();
    delay_ms(200);
    reboot();
}

#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
/* `cdcheck`: does the CD drive hand music over exactly where it is asked?
 * The same 96 blocks a minute into the second track, read three times: in
 * pieces of 16 as the player does, again so, and in pieces of 7.  A drive
 * that starts each read a little off leaves a jump at every seam -- a pop
 * five times a second; one that misreads now and then differs between the
 * first two.  On the wire and the screen. */
#define CC_N 96
static int memcmp8(const u8 *x, const u8 *y, u32 n) { while (n--) if (*x++ != *y++) return 1; return 0; }
static void cc_say(const char *line) { serial_printf("[cdcheck] %s\n", line); term_print(line); term_newline(); }

static int cc_read(u8 *dst, u32 lba, int piece)
{
    int i, n;
    for (i = 0; i < CC_N; i += n) {
        n = CC_N - i < piece ? CC_N - i : piece;
        if (iso_music(lba + (u32)i, n, dst + (u32)i * 2352) != n) return 0;
    }
    return 1;
}

static void cc_compare(const char *what, const u8 *a, const u8 *b)
{
    char line[96];
    int i, bad = 0, first = -1, shift = 9999;
    for (i = 0; i < CC_N; i++)
        if (memcmp8(a + (u32)i * 2352, b + (u32)i * 2352, 2352)) { bad++; if (first < 0) first = i; }
    if (first >= 1 && first < CC_N - 1) {          /* where b's block lies in a, within a block either way */
        int s;
        for (s = -588; s <= 588; s++)
            if (!memcmp8(a + (s32)(first * 2352 + s * 4), b + (u32)first * 2352, 256)) { shift = s; break; }
    }
    if (!bad) fmt_str(line, sizeof line, "%s: all %u blocks the same", what, (u32)CC_N);
    else if (shift != 9999) fmt_str(line, sizeof line, "%s: %u of %u blocks differ, the first (%u) %d samples off", what, (u32)bad, (u32)CC_N, (u32)first, shift);
    else fmt_str(line, sizeof line, "%s: %u of %u blocks differ, the first %u, not just moved", what, (u32)bad, (u32)CC_N, (u32)first);
    cc_say(line);
}

void cmd_cdcheck(void)
{
    static u8 *a, *b, *c;
    u8 num[99]; u32 lba[99], len[99];
    int t = iso_music_tracks(num, lba, len, 99), k = t > 1 ? 1 : 0;
    u32 at;
    if (t < 1) { cc_say("no music CD in the drive"); return; }
    if (!a) { a = halloc(CC_N * 2352); b = halloc(CC_N * 2352); c = halloc(CC_N * 2352); }
    if (!a || !b || !c) { cc_say("no memory for it"); return; }
    player_yield();
    at = lba[k] + (len[k] > 75 * 60 + CC_N ? 75 * 60 : 0);
    cc_say("reading the same music three times...");
    if (!cc_read(a, at, 16) || !cc_read(b, at, 16) || !cc_read(c, at, 7)) { cc_say("the CD would not read"); return; }
    cc_compare("pieces of 16, twice", a, b);
    cc_compare("pieces of 16 against 7", a, c);
    {   /* and 32 bits a go from the drive's port, against 16 */
        int was = atapi_pio32(1), ok = cc_read(c, at, 16);
        u32 t0 = ms_now(), t16, t32;
        atapi_pio32(was);
        if (!ok) { cc_say("32 bits a go: the CD would not read"); return; }
        cc_compare("32 bits a go against 16", a, c);
        atapi_pio32(0); t0 = ms_now(); (void)cc_read(c, at, 16); t16 = ms_now() - t0;
        atapi_pio32(1); t0 = ms_now(); (void)cc_read(c, at, 16); t32 = ms_now() - t0;
        atapi_pio32(was);
        { char line[80]; fmt_str(line, sizeof line, "96 blocks: %u ms 16 bits a go, %u ms 32", t16, t32); cc_say(line); }
    }
}

/* `vidprobe`: the C&T 65550's own registers as its data sheet (rev. 1.5,
 * October 1997) names them -- XR08 bus, XR0A mapping, XR0B burst writes,
 * XR20 the drawing engine -- and a whole 800x600 screen copied to the card
 * in 4-byte and 8-byte stores.  (The drawing engine is tried at every
 * start, by vga.c.) */
static u8 xr_r(u8 i) { outb(0x3D6, i); return inb(0x3D7); }
static u32 copy_ms(void)
{
    volatile u8 *lfb = vga_lfb();
    u32 a, k, best = ~0u;
    for (k = 0; k < 3; k++) {
        a = tsc32();
        memcpy32((void *)lfb, vga_canvas(), 800 * 600 / 4);
        a = tsc32() - a;
        if (a < best) best = a;
    }
    return best;
}

/* The screen to the card in eight bytes a store (the FPU's 64-bit whole
 * numbers: exact for every pattern). */
static u32 copy64_cycles(void)
{
    volatile u8 *lfb = vga_lfb();
    const u8 *src = vga_canvas();
    u32 a, k, best = ~0u, f = irq_save();
    for (k = 0; k < 3; k++) {
        u32 n = 800 * 600 / 8;
        const u8 *s = src; volatile u8 *d = lfb;
        a = tsc32();
        while (n--) { __asm__ __volatile__("fildll %1\n\tfistpll %0" : "=m"(*(volatile unsigned long long *)d) : "m"(*(const unsigned long long *)s)); s += 8; d += 8; }
        a = tsc32() - a;
        if (a < best) best = a;
    }
    irq_restore(f);
    return best;
}

void cmd_vidprobe(void)
{
    serial_printf("[chip] 65550: XR08 %x XR0A %x XR0B %x XR20 %x XR00 %x XR01 %x XR02 %x\n",
                  (u32)xr_r(0x08), (u32)xr_r(0x0A), (u32)xr_r(0x0B), (u32)xr_r(0x20),
                  (u32)xr_r(0x00), (u32)xr_r(0x01), (u32)xr_r(0x02));
    if (!vga_lfb()) { serial_printf("[chip] not at 800x600: no copy timed\n"); return; }
    {
        u32 f = irq_save(), c = copy_ms();
        irq_restore(f);
        serial_printf("[chip] a whole screen to the card: %u cycles; in 8-byte stores %u\n", c, copy64_cycles());
    }
    vga_forget();                        /* the copies above went behind its back */
    serial_printf("[chip] vidprobe done\n");
}
#endif
