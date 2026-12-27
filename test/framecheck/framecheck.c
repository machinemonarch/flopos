/* framecheck.c -- the moving background and the way to the card, on this
 * PC, frame by frame (see framecheck.py).  mood.c and vga.c are the kernel's own;
 * the card is a buffer here.  Frames as the main loop makes them: the
 * background, something drawn over it that moves, blinks and stays, then
 * sent the ways the main loop sends (whole, rows under the HUD, a window
 * covering all of it).  Every frame prints what the card holds (a hash)
 * and what the background drew, so two builds can be compared line for
 * line.  Every place, deep or not, beat or none, is visited. */
#include "flopos.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef OLD
#define vga_canvas_fresh vga_canvas      /* before the swap existed */
#endif
#ifndef PLACES
#define PLACES mood_count()              /* or the first few, as REV had them */
#endif

void hx_setup(u8 *hi, u8 *shadow, u8 *lfb);   /* vga_h.c */
int  hx_bad(void);

/* What the kernel would have given. */
void *halloc(usize bytes) { return calloc(1, bytes ? bytes : 1); }
static u32 s_ms;
u32 ms_now(void) { return s_ms++; }      /* a millisecond a call: pic_work's 12 ms slices stay small */
volatile u8 g_beat;
void serial_printf(const char *f, ...) { (void)f; }
void serial_print(const char *s) { (void)s; }

static u64 hash(const u8 *p, u32 n)
{
    u64 h = 1469598103934665603ull;
    u32 i;
    for (i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

static void box(u8 *c, int x0, int y0, int w, int h, u8 col)
{
    int x, y;
    for (y = y0; y < y0 + h; y++)
        for (x = x0; x < x0 + w; x++)
            if (x >= 0 && x < 800 && y >= 0 && y < 600) c[y * 800 + x] = col;
}

/* Letters, more or less: a few pixels of each cell, the same every frame. */
static void text(u8 *c, int rows)
{
    int r, k;
    for (r = 0; r < rows; r++)
        for (k = 0; k < 96; k++)
            if ((r * 7 + k * 3) % 5) box(c, 8 + k * 8 + (k % 3), 16 * r + 4 + (k & 3), 3, 7, (u8)(70 + k % 40));
}

int main(int argc, char **argv)
{
    int frames = argc > 1 ? atoi(argv[1]) : 1200, f, bad = 0;
    u8 *hi = calloc(1, 800 * 600 + 1024), *sh = calloc(1, 800 * 600 + 1024), *lfb = calloc(1, 800 * 600);
    mathx_init();
    mood_init();
    vga_init();
    hx_setup(hi, sh, lfb);
    for (f = 0; f < frames; f++) {
        u32 t = (u32)f * 33 + (u32)(f % 5) * 3;
        int place = (f / 75) % PLACES, covered = f % 150 >= 140, hud = f % 50 >= 44;
        u8 *c;
        u64 bg = 0;
        if (f % 75 == 0) { mood_set(place); mood_set_deep((f / 600) & 1); }
        g_beat = (u8)(f % 40 < 20 ? 0 : (f * 37) & 0xFF);
        if (f % 150 == 100) {                                   /* the small screen, blown up (the vortex, the arrival) */
            memset(g_back, (int)(f & 63), SCR_PIX);
            box(g_back, 10 + f % 50, 20, 30, 30, 77);
            vga_present();
            bad += hx_bad();
        }
        if (!covered) {
            c = vga_canvas_fresh();
            mood_draw_big(c, 800, 600, t);
            bg = hash(c, 800 * 600);
            vga_keep_composed();
        }
        c = vga_canvas();
        if (!covered) {
            text(c, 30 + (f / 9) % 7);                          /* lines come and go */
            if ((f / 8) & 1) box(c, 600, 500, 8, 16, 90);       /* the caret blinks */
            box(c, (f * 5) % 780, 300 + (f % 17), 20, 20, 100); /* something moves */
            if (hud) box(c, 0, 0, 800, 120, (u8)(110 + (f & 3)));
        } else box(c, 40, 40 + (f % 10) * 20, 700, 20, (u8)(120 + f % 9));   /* a window, a row at a time */
        if (covered) vga_present_rows(40, 260);
        else if (hud) { vga_present_rows(120, 599); vga_present_rect(100, 10, 300, 40); }
        else vga_present();
        bad += hx_bad();
        if (f % 61 == 7) { vga_keep_composed(); vga_present(); bad += hx_bad(); }   /* sent again, nothing drawn */
        printf("%d %016llx %016llx\n", f, (unsigned long long)hash(lfb, 800 * 600), (unsigned long long)bg);
    }
    printf("shadow wrong after %d frames\n", bad);
    return 0;
}
