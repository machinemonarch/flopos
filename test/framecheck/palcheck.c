/* palcheck.c -- the colours on the card, mood to mood (see framecheck.py
 * --palette).  mood.c and vga.c are the kernel's own; the DAC is a pretend
 * one here.  For each place, deep and not: its colours as the card shows
 * them, then ACTIVEMATRIXMAN a while, then back -- and the place must look
 * exactly as before.  Meanwhile ACTIVEMATRIXMAN must leave the fixed
 * colours (text, keys, HUD, banana) as they were, and no mood may send the
 * DAC more than six bits or touch any register of the 65550's own (its
 * extension and panel registers: the DAC's width and the panel's dither
 * stay as the BIOS set them).  Then an hour of it with music, and how many
 * different colours it showed. */
#include "flopos.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void *halloc(usize bytes) { return calloc(1, bytes ? bytes : 1); }
static u32 s_ms;
u32 ms_now(void) { return s_ms; }
volatile u8 g_beat;
u8 g_key_colour;
void serial_printf(const char *f, ...) { (void)f; }
void serial_print(const char *s) { (void)s; }

/* The pretend card. */
static u8 s_dac[256][3], s_di, s_dk, s_st;
static int s_wide_bad, s_chip_writes;
void outb(u16 port, u8 v)
{
    if (port == 0x3C8) { s_di = v; s_dk = 0; }
    else if (port == 0x3C9) {
        if (v > 63) s_wide_bad++;        /* a six-bit DAC would drop the top */
        s_dac[s_di][s_dk] = v;
        if (++s_dk == 3) { s_dk = 0; s_di++; }
    }
    else if (port == 0x3D0 || port == 0x3D1 || port == 0x3D6 || port == 0x3D7) s_chip_writes++;
}
u8 inb(u16 port)
{
    if (port == 0x3DA) return s_st ^= 8;  /* the retrace comes and goes */
    return 0xFF;
}

/* What the screen shows, six bits a colour. */
static void shown(u8 *out)
{
    int i, k;
    for (i = 0; i < 256; i++)
        for (k = 0; k < 3; k++) out[i * 3 + k] = s_dac[i][k];
}

static void frames(int n)
{
    while (n--) { s_ms += 33; mood_neon(s_ms); }
}

/* The colours at one fixed moment, wherever the clock is. */
#define T0 1000000000u
static void at_t0(u8 *out)
{
    u32 was = s_ms;
    g_beat = 0;
    s_ms = T0; mood_neon(T0);
    shown(out);
    s_ms = was;
}

static int fixed_slot(int i)             /* no mood changes these */
{
    return (i >= PAL_FADE && i < PAL_HUD + PAL_HUD_N) || (i >= PAL_SHADOW && i < PAL_BRIGHT + PAL_BRIGHT_N) ||
           (i >= PAL_GREY && i < 256);
}

int main(void)
{
    static u8 a[768], b[768], m[768];
    int amm = -1, i, deep, place, bad = 0;
    mathx_init();
    mood_init();
    for (i = 0; i < mood_count(); i++) if (!strcmp(mood_name(i), "ACTIVEMATRIXMAN")) amm = i;
    if (amm < 0) { printf("FAILED  no ACTIVEMATRIXMAN\n"); return 1; }
    for (deep = 0; deep < 2; deep++)
        for (place = 0; place < mood_count(); place++) {
            if (place == amm) continue;
            mood_set(place); mood_set_deep(deep); mood_apply_palette(0);
            frames(20);
            at_t0(a);
            mood_set(amm); mood_fade_palette();
            frames(10);                                  /* the fade under way */
            frames(50);
            at_t0(m);
            if (!deep)
                for (i = 0; i < 256; i++)
                    if (fixed_slot(i) && memcmp(a + i * 3, m + i * 3, 3)) {
                        printf("FAILED  %s: colour %d changed in ACTIVEMATRIXMAN\n", mood_name(place), i); bad++; break;
                    }
            mood_set(place); mood_fade_palette();
            frames(30);
            at_t0(b);
            for (i = 0; i < 768; i++)
                if (a[i] != b[i]) {
                    printf("FAILED  %s%s: colour %d not as it was (%d, not %d)\n",
                           mood_name(place), deep ? " deep" : "", i / 3, b[i], a[i]); bad++; break;
                }
        }
    if (s_wide_bad) { printf("FAILED  %d values over 63 sent to the six-bit DAC\n", s_wide_bad); bad++; }
    if (s_chip_writes) { printf("FAILED  %d writes to the 65550's own registers\n", s_chip_writes); bad++; }
    {                                    /* an hour of it, with music */
        u8 *seen = calloc(1, 1u << 21);
        u32 f, n = 0, r = 1, env = 0;
        mood_set(amm); mood_set_deep(0); mood_apply_palette(0);
        for (f = 0; f < 60u * 60 * 30; f++) {   /* a beat: struck at any strength every 8 to 23 frames, dying away */
            r = r * 1103515245u + 12345u;
            if ((r >> 16) % 16 == 0 || env == 0) env = 96 + (r >> 8) % 160;
            else env = env * 7 / 8;
            g_beat = (u8)env;
            frames(1);
            shown(m);
            for (i = PAL_MOOD; i < PAL_MOOD + PAL_MOOD_N; i++) {
                u32 c = (u32)m[i * 3] << 16 | (u32)m[i * 3 + 1] << 8 | m[i * 3 + 2];
                if (!(seen[c >> 3] & (1 << (c & 7)))) { seen[c >> 3] |= (u8)(1 << (c & 7)); n++; }
            }
        }
        printf("        ACTIVEMATRIXMAN, an hour of music: %u different colours\n", n);
    }
    if (bad) return 1;
    printf("ok      %d places, deep and not: back exactly as they were, six bits, the 65550's registers untouched\n", mood_count() - 1);
    return 0;
}
