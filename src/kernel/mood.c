/* ===========================================================================
 * mood.c -- what the place looks like.
 *
 * The background is computed at 80x50 and blown up four times, which costs
 * 4000 pixel evaluations and one pass of 32-bit stores for the whole
 * screen.  Cheap enough to run every frame on a 120MHz Pentium with the
 * whole terminal redrawn on top of it.
 *
 * It is deliberately dark.  Indices 1..63 are the only ones the background
 * ever uses and that ramp tops out around a third brightness, so text in
 * the upper ramps always wins.  The beat from sound.c nudges the ramp up a
 * few steps, which is what makes the room breathe.
 * ===========================================================================
 */
#include "flopos.h"
#include "io.h"

#define MW 80                            /* background grid                */
#define MH 50
#define MSTRIDE (MW + 1)                 /* one extra sample each way, so
                                          * interpolation has something to
                                          * reach towards at the edges     */
/* How bright each place is allowed to get.  Quantisation is the reason
 * this is per-mood rather than one constant: a field that only reaches a
 * third of its ramp lands several indices on the same RGB and bands into
 * visible edges, so every style spans the whole ramp and the ceiling does
 * the dimming instead. */

typedef struct {
    const char *name;
    s16  hue;                            /* brads: 0 red, 341 green, 682 blue */
    s16  hue2;
    u8   style;                          /* 0 plasma 1 bands 2 rings 3 dust,
                                          * 4 sunflower 5 tunnel 6 fractal,
                                          * 7 active matrix */
    u8   ceiling;                        /* brightest this place may get    */
} Mood;

static const Mood s_moods[] = {
    { "STILL",  682, 790, 0, 20 },
    { "WARM",    40,   8, 1, 24 },
    { "DEEP",   400, 330, 2, 22 },
    { "DUSK",   880,  50, 0, 24 },
    { "VOID",   720, 640, 3, 11 },
    { "FIBONACCI", 40, 40, 4, 0 },
    { "TUNNEL", 600, 900, 5,  0 },
    { "FRACTAL",800, 300, 6,  0 },
    { "ACTIVEMATRIXMAN", 853, 853, 7, 0 },   /* for 2.0: "A million psychedelic colors" */
};
#define TURNS(m) ((m)->style >= 4)       /* drawn once; the colours move  */
#define TURN_N 13                        /* steps round their loop        */
#define MOOD_N ((int)(sizeof s_moods / sizeof s_moods[0]))

static int  s_which;
static int  s_deep;
static u16 *s_rad;                       /* radius table for the rings     */
static u8  *s_rowa, *s_rowb;             /* two source rows, interpolated  */
static u8   s_pal[768];

/* Dust, for the VOID. */
#define DUST_N 72
static struct { s16 x, y, vx, vy; u8 c; } s_dust[DUST_N];

static void turn_fill(u8 *rgb, const Mood *m, u32 t, int deep);
static void amm_fill(u8 *rgb, u32 t, int deep);
static void build_palette(u8 *p);

/* A fade under way, over the frames (mood_fade_palette): from what the
 * card had, to s_pal; when it began, or 0. */
#define FADE_MS 200                      /* as twelve of the screen's own refreshes */
static u8  s_fade_from[768];
static u32 s_fade_at;

/* Hue angle to RGB, 0..63 per gun, straight off the sine table. */
static void hue_rgb(int a, int *r, int *g, int *b)
{
    *r = (COS(a)       + 4096) * 63 >> 13;
    *g = (COS(a - 341) + 4096) * 63 >> 13;
    *b = (COS(a - 682) + 4096) * 63 >> 13;
}

static void ramp(u8 *p, int start, int n,
                 int r0, int g0, int b0, int r1, int g1, int b1)
{
    int i, d = n > 1 ? n - 1 : 1;
    for (i = 0; i < n; i++) {
        p[(start + i) * 3 + 0] = (u8)(r0 + ((r1 - r0) * i) / d);
        p[(start + i) * 3 + 1] = (u8)(g0 + ((g1 - g0) * i) / d);
        p[(start + i) * 3 + 2] = (u8)(b0 + ((b1 - b0) * i) / d);
    }
}

void mood_init(void)
{
    int x, y, i;

    s_rad = (u16 *)halloc(MSTRIDE * (MH + 1) * sizeof(u16));
    for (y = 0; y <= MH; y++) {
        for (x = 0; x <= MW; x++) {
            int dx = x - MW / 2;
            int dy = y - MH / 2;
            s_rad[y * MSTRIDE + x] =
                (u16)(isqrt32((u32)(dx * dx + dy * dy)) * 16);
        }
    }
    s_rowa = (u8 *)halloc(SCR_W);
    s_rowb = (u8 *)halloc(SCR_W);

    for (i = 0; i < DUST_N; i++) {
        s_dust[i].x = (s16)rnd_range(0, SCR_W - 1);
        s_dust[i].y = (s16)rnd_range(0, SCR_H - 1);
        s_dust[i].vx = (s16)rnd_range(-2, 2);
        s_dust[i].vy = (s16)rnd_range(-1, 1);
        s_dust[i].c = (u8)(PAL_ACCENT + rnd_range(4, PAL_ACCENT_N - 1));
    }

    s_which = 0;
}

int  mood_get(void)   { return s_which; }
int  mood_deep(void) { return s_deep; }
void mood_set_deep(int on) { s_deep = on ? 1 : 0; }
int  mood_count(void) { return MOOD_N; }

const char *mood_name(int which)
{
    if (which < 0 || which >= MOOD_N) return "?";
    return s_moods[which].name;
}

void mood_set(int which)
{
    s_which = ((which % MOOD_N) + MOOD_N) % MOOD_N;
}

/* The frames' neon: sixteen full colours round the wheel, turned a
 * little further each time it is asked for. */
/* The colours no mood changes. */
static void fixed_colours(u8 *p)
{
    static const u8 c[][4] = {
        { PAL_KEY, 14, 63, 22 },         /* keys: terminal green */
        { PAL_ON, 4, 50, 10 },           /* a setting that is on: a dark neon green */
        { PAL_RED, 63, 12, 14 },
        { PAL_CREAM, 63, 61, 52 },
        { PAL_OLIVE, 36, 30, 8 },
        { PAL_GOLD, 63, 46, 2 },
        { PAL_EMBER, 46, 6, 4 },
        { PAL_GREEN_D, 1, 16, 4 },
        { PAL_CYAN, 4, 63, 63 },
        { PAL_BLUE, 0, 18, 52 },
        { PAL_WHITE, 63, 63, 63 },
        { PAL_FADE, 32, 4, 3 },          /* the HUD's steps, older ever dimmer */
        { PAL_FADE + 1, 20, 2, 2 },
        { PAL_FADE + 2, 3, 36, 7 },
        { PAL_FADE + 3, 2, 25, 5 },
    };
    u32 i;
    for (i = 0; i < sizeof c / sizeof c[0]; i++) {
        p[c[i][0] * 3] = c[i][1]; p[c[i][0] * 3 + 1] = c[i][2]; p[c[i][0] * 3 + 2] = c[i][3];
    }
}

/* Frames' loop of colours: neon, or for a program that asks, 1: red to
 * gold to green and round again, keys yellow with it (maelcum); 2: ice,
 * cyan, teal and blue, a glint of silver, and black (browzer).  The loop
 * turns in the palette, so its shine costs no drawing at all. */
static int s_cool;
void mood_ember(int on)
{
    int was = s_cool;
    s_cool = on;
    g_key_colour = on == 1 ? PAL_BANANA + 6 : PAL_KEY;
    if (was == 3 || on == 3) mood_apply_palette(0);   /* the text's own colours change too */
}

/* 3, a terminal (inventory): every colour a program draws with turns
 * green, by what it is for -- body text a mid green, quiet text darker,
 * what stands out pale and bright, a picked row a dark band, keys and
 * the bar a vivid green.  Red stays red: a warning is still a warning. */
static void terminal_green(u8 *p)
{
    ramp(p, PAL_SHADOW, PAL_SHADOW_N,  0, 0, 0,    0, 6, 2);
    ramp(p, PAL_TEXT,   PAL_TEXT_N,    1, 7, 2,   12, 52, 16);
    ramp(p, PAL_BRIGHT, PAL_BRIGHT_N,  4, 24, 6,  42, 63, 44);
    ramp(p, PAL_ACCENT, PAL_ACCENT_N,  2, 20, 4,  10, 63, 14);
    ramp(p, PAL_GREY,   PAL_GREY_N,    1, 10, 3,   8, 42, 12);
    p[PAL_KEY * 3] = 36; p[PAL_KEY * 3 + 1] = 63; p[PAL_KEY * 3 + 2] = 38;   /* keys: the palest green, so they stand out from the text */
}

/* In a terminal the shell's cursor is hidden behind the window, so its
 * 32 colours become a bar's: green, through yellow, to red (A_RAMP). */
static void bar_ramp(u8 *p)
{
    ramp(p, PAL_CURSOR, 16, 4, 52, 10, 63, 60, 4);
    ramp(p, PAL_CURSOR + 15, 17, 63, 60, 4, 63, 12, 14);
}

static void neon_fill(u8 *rgb, u32 t)
{
    int i, r, g, b;
    for (i = 0; i < PAL_NEON_N; i++) {
        int a = (int)((t >> 4) + (u32)i * (1024 / PAL_NEON_N)) & 1023;
        if (s_cool) {
            static const u8 ember[4][3] = { { 63, 6, 4 }, { 63, 50, 2 }, { 4, 50, 10 }, { 63, 6, 4 } };
            /* mostly cyan, teal and blue; one glint of silver, then black */
            static const u8 ice[9][3] = { { 4, 63, 63 }, { 0, 40, 38 }, { 6, 22, 63 }, { 0, 30, 34 },
                                          { 4, 63, 63 }, { 6, 22, 63 }, { 48, 52, 58 }, { 2, 3, 8 },
                                          { 4, 63, 63 } };
            static const u8 term[5][3] = { { 4, 63, 18 }, { 0, 26, 6 }, { 24, 63, 30 }, { 1, 14, 3 }, { 4, 63, 18 } };
            const u8 (*at)[3] = s_cool == 1 ? ember : s_cool == 3 ? term : ice;
            int n = s_cool == 1 ? 3 : s_cool == 3 ? 4 : 8;
            int seg = a * n >> 10, f = (a * n & 1023) >> 2, k;      /* which stretch, and 0..255 along it */
            for (k = 0; k < 3; k++) rgb[i * 3 + k] = (u8)(at[seg][k] + (at[seg + 1][k] - at[seg][k]) * f / 256);
            continue;
        }
        /* Full strength, unlike the moods' soft hues: twice the swing, cut off at the ends. */
        r = (COS(a) * 2 + 4096) * 63 >> 13;
        g = (COS(a - 341) * 2 + 4096) * 63 >> 13;
        b = (COS(a - 682) * 2 + 4096) * 63 >> 13;
        r = r < 0 ? 0 : r > 63 ? 63 : r; g = g < 0 ? 0 : g > 63 ? 63 : g; b = b < 0 ? 0 : b > 63 ? 63 : b;
        rgb[i * 3] = (u8)r; rgb[i * 3 + 1] = (u8)g; rgb[i * 3 + 2] = (u8)b;
    }
}

static int s_hold;
void mood_hold(int on) { s_hold = on; }

/* An app's own colours in the background's place (owl's greys for a
 * page), while a window of its hides the background: kept here so that
 * nothing turns them back meanwhile; n 0 gives the background its own. */
static u8 s_app_rgb[PAL_MOOD_N * 3], s_app_on;
void mood_app_colours(int first, int n, const u8 *rgb)
{
    if (!n) { if (s_app_on) { s_app_on = 0; mood_apply_palette(0); } return; }
    s_app_on = 1;
    memcpy8(s_app_rgb + (first - PAL_MOOD) * 3, rgb, (usize)n * 3);
    if (s_fade_at) {                     /* a mood's fade under way: these, at both ends of it */
        memcpy8(s_pal + first * 3, rgb, (usize)n * 3);
        memcpy8(s_fade_from + first * 3, rgb, (usize)n * 3);
    }
    vga_set_colours(first, n, rgb);
}

/* The mood's new colours, faded in over the next 200 ms of frames
 * (mood_neon) rather than in twelve refreshes with no frame between, which
 * stood the screen still a fifth of a second.  The frames' neon is left to
 * mood_neon, as it was. */
void mood_fade_palette(void)
{
    vga_get_palette(s_fade_from);
    build_palette(s_pal);
    if (s_app_on) memcpy8(s_pal + PAL_MOOD * 3, s_app_rgb, sizeof s_app_rgb);
    s_fade_at = ms_now() | 1;
}

static int fade_step(u32 now)            /* how far along, 0..256 */
{
    static u8 mix[768];
    u32 f = (now - s_fade_at) * 256u / FADE_MS;
    int i;
    if (f >= 256) f = 256;
    for (i = 0; i < 768; i++) mix[i] = (u8)(s_fade_from[i] + (((int)s_pal[i] - s_fade_from[i]) * (int)f) / 256);
    vga_set_colours(0, PAL_NEON, mix);
    vga_set_colours(PAL_NEON + PAL_NEON_N, 256 - PAL_NEON - PAL_NEON_N, mix + (PAL_NEON + PAL_NEON_N) * 3);
    if (f == 256) s_fade_at = 0;
    return (int)f;
}

void mood_neon(u32 t)
{
    static u32 at;
    const Mood *m = &s_moods[s_which];
    u8 rgb[PAL_NEON_N * 3];
    int f = 256, i;
    if (s_hold) return;
    if (s_fade_at) f = fade_step(ms_now());
    if (TURNS(m) && !s_app_on) {          /* every frame: this is the motion */
        u8 c[PAL_MOOD_N * 3];
        int n = TURN_N * 3;
        turn_fill(c, m, t, s_deep);
        if (m->style == 7) {              /* all forty, faded in from what was there, as the others' colours */
            const u8 *was = s_fade_from + PAL_MOOD * 3;
            n = PAL_MOOD_N;
            if (f < 256) for (i = 0; i < n * 3; i++) c[i] = (u8)(was[i] + ((c[i] - was[i]) * f >> 8));
        }
        vga_set_colours(PAL_MOOD, n, c);
    }
    if (t - at < 66) return;                 /* fifteen times a second */
    at = t;
    neon_fill(rgb, t);
    vga_set_colours(PAL_NEON, PAL_NEON_N, rgb);
}

/* ---- the moods that turn ---------------------------------------------
 * SPIRAL, TUNNEL and FRACTAL are drawn once, and what moves is the
 * palette: the picture costs nothing a frame but a copy, so it is smooth
 * however busy the machine is.  Their forty colours are three levels of
 * thirteen steps round a loop, index = level * 13 + step: a seed's rim,
 * middle and core, the tunnel's far, middle and near, the fractal's
 * distance from the set.  Thirteen, as the sunflower's spirals. */
/* ACTIVEMATRIXMAN, for release 2.0: "Active matrix, man.  A million
 * psychedelic colors."  Its forty colours are one loop round the whole
 * spectrum at full saturation: the hue runs round the
 * loop every eight seconds; bands of light cross it their own way and at
 * their own speed, and a pale sheen a third way; the spectrum squeezes and
 * stretches along the loop; and the beat lifts it and pales it a little.
 * None of these keeps time with another (the hue and the light meet again
 * after 13 minutes, the rest aside), so the same forty colours do not come
 * round again.  Kept near half of full, so the text over it wins. */
static __attribute__((noinline, optimize("Os"))) void amm_fill(u8 *rgb, u32 t, int deep)
{
    int warp = SIN((int)(t / 37)) >> 5, lift = 256 + g_beat / 4, i, k;
    for (i = 0; i < PAL_MOOD_N; i++, rgb += 3) {
        int a = i * 1024 / PAL_MOOD_N;                                   /* the place round the loop */
        int h = (int)((u64)t * 51 >> 8) % 1536 + i * 1536 / PAL_MOOD_N + ((SIN(a + (int)(t / 23)) * warp) >> 12) + 512;
        int v = (32 + ((COS(2 * a - (int)((u64)t * 37 >> 8)) + 4096) * 112 >> 13)) * lift >> 8;
        int pale = COS(3 * a + (int)((u64)t * 29 >> 8)) - 2048;                 /* the sheen: its crests only */
        pale = g_beat / 6 + (pale > 0 ? pale >> 6 : 0);
        for (k = 0; k < 3; k++, h += 1024) {                             /* red, green, blue: a third round each */
            int x = (int)((u32)h % 1536), c = x < 256 ? x : x < 768 ? 255 : x < 1024 ? 1023 - x : 0;   /* up, full, down, off */
            rgb[k] = (u8)((c + ((255 - c) * pale >> 8)) * v >> 8);
        }
        if (deep) { rgb[2] = (u8)(rgb[2] / 2 + rgb[1] / 3); rgb[1] /= 2; rgb[0] /= 4; }   /* drowned, as the others */
        for (k = 0; k < 3; k++) rgb[k] >>= 2;      /* six bits a colour, as the DAC takes */
    }
}

static void turn_fill(u8 *rgb, const Mood *m, u32 t, int deep)
{
    static const u8 lf[3][3] = { { 110, 180, 255 }, { 60, 140, 255 }, { 80, 165, 255 } };
    int lift = 256 + g_beat / 2, lv, ph;

    if (m->style == 7) { amm_fill(rgb, t, deep); return; }

    for (lv = 0; lv < 3; lv++)
        for (ph = 0; ph < TURN_N; ph++) {
            int at = ph * 1024 / TURN_N, r, g, b, w, k = lf[m->style - 4][lv];
            u8 *o = rgb + (lv * TURN_N + ph) * 3;
            if (m->style == 4) {                 /* light running round the arms, the hues turning */
                w = (COS(at - (int)(t / 6)) + 4096) >> 5;              /* 0..256 */
                w = 18 + (w * w >> 8) * 238 / 256;                   /* narrow arms, dark between */
                hue_rgb(500 + at / 3 + (int)(t / 50), &r, &g, &b);    /* teal, blue, violet, rose */
                r = r * w / 360; g = g * w / 360; b = b * w / 360;
            } else if (m->style == 5) {          /* rings rushing out, the hues turning */
                w = (COS(at + (int)(t / 3)) + 4096) >> 5;
                w = 30 + (w * w >> 8) * 226 / 256;
                hue_rgb(at / 4 + (int)(t / 40), &r, &g, &b);
                r = r * w / 512; g = g * w / 512; b = b * w / 512;
            } else {                             /* orange bands round the set, black between */
                w = (COS(at - (int)(t / 8)) + 4096) >> 5;
                w = 10 + (w * w >> 8) * 246 / 256;
                r = 38 * w >> 8; g = 15 * w >> 8; b = 0;               /* dim enough for text to win */
            }
            r = r * k >> 8; g = g * k >> 8; b = b * k >> 8;
            if (deep) { b = b / 2 + g / 3; g = g / 2; r = r / 4; }  /* drowned: colder, darker */
            r = r * lift >> 8; g = g * lift >> 8; b = b * lift >> 8;
            o[0] = (u8)(r > 63 ? 63 : r); o[1] = (u8)(g > 63 ? 63 : g); o[2] = (u8)(b > 63 ? 63 : b);
        }
}

/* The far side of the vortex.
 *
 * Inverting the palette was the obvious thing and it was wrong: the
 * negative of a dark room is a bright one, and bright is the opposite of
 * what is wanted.  This is a different palette rather than a flipped one
 * -- cold, under pressure, almost no light in it, and what light there is
 * arriving from a long way above.  Nothing in here reaches white.
 *
 * The place keeps whichever mood it was in; this drowns it.
 */
static void build_deep(u8 *p, const Mood *m)
{
    int i, r, g, b;

    p[0] = 0; p[1] = 1; p[2] = 3;        /* not quite black, even here */

    /* The field barely lifts off black, and what colour it has leans
     * towards the green of water rather than the hue of the room. */
    for (i = 0; i < PAL_MOOD_N; i++) {
        int t = i;
        int a = m->hue + ((m->hue2 - m->hue) * t) / (PAL_MOOD_N - 1);
        int f = (t * 15) / (PAL_MOOD_N - 1);
        hue_rgb(a, &r, &g, &b);
        p[(PAL_MOOD + i) * 3 + 0] = (u8)((r * f) / 200);
        p[(PAL_MOOD + i) * 3 + 1] = (u8)(((g + 40) * f) / 110);
        p[(PAL_MOOD + i) * 3 + 2] = (u8)(((b + 70) * f) / 95);
    }
    if (TURNS(m)) turn_fill(p + PAL_MOOD * 3, m, ms_now(), 1);

    ramp(p, PAL_SHADOW, PAL_SHADOW_N,  0, 0, 1,    1, 4, 6);
    ramp(p, PAL_TEXT,   PAL_TEXT_N,    5, 13, 16,  30, 49, 54);
    ramp(p, PAL_BRIGHT, PAL_BRIGHT_N, 14, 28, 33,  44, 60, 62);
    ramp(p, PAL_ACCENT, PAL_ACCENT_N,  1,  9,  8,  18, 54, 40);
    ramp(p, PAL_PROMPT, PAL_PROMPT_N,  1,  6, 11,  14, 42, 52);
    ramp(p, PAL_CURSOR, PAL_CURSOR_N,  3, 13, 16,  34, 56, 60);
    ramp(p, PAL_GREY,   PAL_GREY_N,    1,  3,  5,  15, 23, 26);
    /* Still yellow down here, just colder and further off. */
    ramp(p, PAL_BANANA, PAL_BANANA_N,  8,  8,  4,  44, 46, 20);
    neon_fill(p + PAL_NEON * 3, ms_now());
    fixed_colours(p);
}

static void build_palette(u8 *p)
{
    const Mood *m = &s_moods[s_which];
    int i, r, g, b;

    if (s_deep) { build_deep(p, m); if (s_cool == 3) bar_ramp(p); return; }

    p[0] = p[1] = p[2] = 0;              /* index 0 is always true black   */
    (void)r; (void)g; (void)b;

    /* The field: black up to the place's colour, blending hue to hue2 and
     * capped well short of the text ramps. */
    for (i = 0; i < PAL_MOOD_N; i++) {
        int t = i;
        int a = m->hue + ((m->hue2 - m->hue) * t) / (PAL_MOOD_N - 1);
        int f = (t * m->ceiling) / (PAL_MOOD_N - 1);
        hue_rgb(a, &r, &g, &b);
        p[(PAL_MOOD + i) * 3 + 0] = (u8)((r * f) / 63);
        p[(PAL_MOOD + i) * 3 + 1] = (u8)((g * f) / 63);
        p[(PAL_MOOD + i) * 3 + 2] = (u8)((b * f) / 63);
    }
    if (TURNS(m)) turn_fill(p + PAL_MOOD * 3, m, ms_now(), 0);

    /* Text is near-neutral on purpose: it has to stay legible whatever the
     * room is doing, so it does not take the place's hue. */
    ramp(p, PAL_SHADOW, PAL_SHADOW_N,  0, 0, 0,   7, 5, 10);
    ramp(p, PAL_TEXT,   PAL_TEXT_N,   10, 11, 13, 55, 56, 58);
    ramp(p, PAL_BRIGHT, PAL_BRIGHT_N, 28, 29, 32, 63, 63, 63);

    hue_rgb(m->hue + 512, &r, &g, &b);   /* the complementary hue          */
    ramp(p, PAL_ACCENT, PAL_ACCENT_N, r / 5, g / 5, b / 5, r, g, b);

    hue_rgb(m->hue, &r, &g, &b);
    ramp(p, PAL_PROMPT, PAL_PROMPT_N, r / 4, g / 4, b / 4, r, g, b);

    hue_rgb(m->hue + 512, &r, &g, &b);
    ramp(p, PAL_CURSOR, PAL_CURSOR_N, r / 3, g / 3, b / 3, 63, 63, 63);

    ramp(p, PAL_GREY, PAL_GREY_N, 6, 6, 8, 34, 34, 38);

    /* Its own ramp, because no part of a mood palette is ever yellow and
     * a banana is not negotiable about this. */
    ramp(p, PAL_BANANA, PAL_BANANA_N, 16, 12, 2, 63, 60, 20);
    ramp(p, PAL_HUD, PAL_HUD_N, 2, 4, 16, 10, 20, 63);
    neon_fill(p + PAL_NEON * 3, ms_now());
    fixed_colours(p);
    if (s_cool == 3) { terminal_green(p); bar_ramp(p); }

}

void mood_build_palette(u8 *out) { build_palette(out); }

void mood_apply_palette(int fade_steps)
{
    s_fade_at = 0;                       /* this one wins over a fade under way */
    build_palette(s_pal);
    if (s_app_on) memcpy8(s_pal + PAL_MOOD * 3, s_app_rgb, sizeof s_app_rgb);
    if (fade_steps > 0) vga_fade_to(s_pal, fade_steps);
    else vga_set_palette(s_pal);
}

/* ---- the field ------------------------------------------------------- */
/* The field at one grid point, as a palette index with eight bits of
 * fraction: the big screen dithers between neighbouring shades, and the
 * fraction is what lets a gradient and its drift be smooth there. */
static int field8(const Mood *m, int x, int y, int ph)
{
    int v, idx;

    switch (m->style) {
    case 1:                              /* slow horizontal bands          */
        v = SIN(y * 30 + ph + (SIN(x * 11 + (ph >> 2)) >> 4));
        idx = ((v + 4096) * 62) >> 5;
        break;

    case 2: {                            /* rings breathing outward        */
        int r = s_rad[y * MSTRIDE + x] >> 4;
        v = SIN(r * 24 - ph * 2) + SIN(r * 9 + ph);
        idx = ((v + 8192) * 31) >> 5;
        break;
    }

    case 3:                              /* almost nothing: the void       */
        /* Low frequencies and a wide spread of indices, because with only
         * a handful of levels this banded into hard diagonal edges. */
        v = SIN(y * 7 + ph / 4)
          + SIN(x * 4 - ph / 6)
          + SIN((x + y) * 3 + ph / 8);
        idx = ((v + 12288) * 21) >> 5;
        break;

    default:                             /* summed sines                   */
        v = SIN(x * 13 + ph)
          + SIN(y * 21 - ph)
          + SIN((x + y) * 9 + (ph >> 1));
        idx = ((v + 12288) * 21) >> 5;
        break;
    }

    if (idx < 0) idx = 0;
    if (idx > ((PAL_MOOD_N - 1) << 8)) idx = (PAL_MOOD_N - 1) << 8;
    return (PAL_MOOD << 8) + idx;
}

static int field(const Mood *m, int x, int y, int ph) { return field8(m, x, y, ph) >> 8; }

/* One row of the field, evaluated at 81 points and stretched smoothly
 * across all 320 pixels.  Interpolating costs a few adds per pixel where
 * evaluating the field costs table lookups and multiplies, so this is far
 * cheaper than computing the field at full width. */
static void field_row(const Mood *m, int sy, int ph, int lift, u8 *out)
{
    int samp[MW + 1];
    int i;

    for (i = 0; i <= MW; i++) {
        int v = field(m, i, sy, ph) + lift;
        if (v > PAL_MOOD + PAL_MOOD_N - 1) v = PAL_MOOD + PAL_MOOD_N - 1;
        samp[i] = v;
    }

    for (i = 0; i < MW; i++) {
        int a = samp[i];
        int d = samp[i + 1] - a;
        u8 *o = out + i * 4;
        o[0] = (u8)a;
        o[1] = (u8)(a + (d >> 2));
        o[2] = (u8)(a + (d >> 1));
        o[3] = (u8)(a + ((d * 3) >> 2));
    }
}

/* ---- the turning moods' pictures ------------------------------------- */
static u8 *s_pic, *s_pbig;               /* the picture; the buffer big enough for 800x300 */
static int s_pw, s_ph, s_pmood = -1, s_prow;
static const u8 s_bay[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };

/* An angle in brads, 0..1023, from a direction: by the octant, and in it
 * the usual close guess at the arctangent. */
static int brad_atan2(int y, int x)
{
    int ax = x < 0 ? -x : x, ay = y < 0 ? -y : y, z, a;
    if (!ax && !ay) return 0;
    if (ay <= ax) { z = (ay << 12) / ax; a = (z * 128 + ((z * (4096 - z)) >> 12) * 45) >> 12; }
    else          { z = (ax << 12) / ay; a = 256 - ((z * 128 + ((z * (4096 - z)) >> 12) * 45) >> 12); }
    if (x < 0) a = 512 - a;
    if (y < 0) a = 1024 - a;
    return a & 1023;
}

/* Index for step ph (8 bits of fraction) at level lv, dithered at (x, y). */
static u8 turn_index(int ph8, int lv8, int x, int y)
{
    int d = s_bay[y & 3][x & 3] * 16 + 8, lv = (lv8 + s_bay[x & 3][y & 3] * 16 + 8 - 128) >> 8;
    int ph = ((ph8 + d) >> 8) % TURN_N;
    if (lv < 0) lv = 0;
    if (lv > 2) lv = 2;
    return (u8)(PAL_MOOD + lv * TURN_N + ph);
}

/* log2 of v, eight bits after the point: the leading bit and a straight
 * line to the next. */
static int log2_8(u32 v)
{
    int n = 31 - __builtin_clz(v | 1);
    return n * 256 + (int)(((v << (31 - n)) >> 23) & 0xFF);
}

/* The sunflower: seeds at the golden angle, each a little further out, as
 * Vogel drew them.  The light follows two golden spirals, the kind that
 * widen by the golden ratio every quarter turn, and turns with them. */
static void pic_sunflower(void)
{
    int W = s_pw, H = s_ph, ay = (W * 3 == H * 4) ? 256 : 213;   /* 320x200's pixels stand tall */
    int R = isqrt32((u32)(W * W / 4 + (H * 256 / ay) * (H * 256 / ay) / 4)) + 4;
    int s8 = R * 256 / 36, rs = (s8 * 82 / 100) >> 8, i, dx, dy;
    if (rs < 2) rs = 2;
    for (i = 0; i < 36 * 36 + 80; i++) {
        int r8 = (s8 * isqrt32((u32)i << 16)) >> 8;             /* 8.8 pixels */
        int a = (int)(((u32)i * 25033u) & 0xFFFF) >> 6;
        int cx = W / 2 + ((r8 * COS(a)) >> 20), cy = H / 2 + ((((r8 * SIN(a)) >> 12) * ay >> 8) >> 8);
        int q8 = (log2_8((u32)r8 + 256) - 8 * 256) * 256 / 178;   /* quarter turns: log to the base phi */
        int ph = ((a * 2 * TURN_N * 256 / 1024 - q8 * 2 * TURN_N / 4 + 128) >> 8) % TURN_N;
        if (ph < 0) ph += TURN_N;
        for (dy = -rs; dy <= rs; dy++) {
            int y = cy + (dy * ay >> 8);
            if (y < 0 || y >= H) continue;
            for (dx = -rs; dx <= rs; dx++) {
                int x = cx + dx, d2 = dx * dx + dy * dy;
                if (x < 0 || x >= W || d2 > rs * rs) continue;
                s_pic[y * W + x] = (u8)(PAL_MOOD + (d2 * 6 < rs * rs ? 2 : d2 * 16 < rs * rs * 9 ? 1 : 0) * TURN_N + ph);
            }
        }
    }
}

/* Flying down a tunnel: depth goes as one over the distance from the
 * middle, twisted once round, and the far end is dark. */
static void pic_tunnel_row(int y)
{
    int W = s_pw, H = s_ph, ay = (W * 3 == H * 4) ? 256 : 213, x;
    int C = 3250 * H / 300, fog = 150 * H / 300, hole = 14 * H / 300;
    u8 *o = s_pic + y * W;
    int dy = ((y - H / 2) * 2 + 1) * 256 / ay;                  /* half pixels, square */
    for (x = 0; x < W; x++) {
        int dx = (x - W / 2) * 2 + 1;
        u32 r16 = (u32)isqrt32((u32)(dx * dx + dy * dy) << 6);   /* the distance, times 16 */
        if ((int)r16 < hole * 16) { o[x] = 0; continue; }
        o[x] = turn_index((int)((u32)C * 4096u / r16) + brad_atan2(dy, dx) * TURN_N / 4,
                          (int)r16 * 3 * 16 / fog, x, y);
    }
}

/* ACTIVEMATRIXMAN's picture: four waves through one another, two
 * straight and two round from points off the middle, the sum wrapped round
 * the colour loop two and a half times.  Measured in half pixels of a
 * 400x300 screen whatever the size, so it is the same picture on all.  At
 * 800x600 it is made 800x300, each point a pixel across and two down
 * (rows_twice): every other point half way between its two neighbours,
 * so it takes no longer to make than 400x300 did. */
static int amm_v(int X, int Y)           /* 8 bits of fraction, 40 loops up */
{
    int ax = X - 240, ay = Y - 190, bx = X - 570, by = Y - 400;
    int r1 = isqrt32((u32)(ax * ax + ay * ay) << 6), r2 = isqrt32((u32)(bx * bx + by * by) << 6);  /* 16ths */
    int v = SIN((X * 5 + Y * 2) >> 1) + SIN((Y * 6 - X * 3) >> 1) + SIN(r1 * 9 >> 4) + SIN(r2 * 7 >> 4);
    return (v + 16384) * 25 / 32 + (PAL_MOOD_N << 8);
}

/* Each point's colour lies between two of the forty; which of the two it
 * shows is chosen so that what one point is off by, the next ones make up
 * (error diffusion, Floyd and Steinberg's weights, every other row from
 * the right).  The two mix finer and with no pattern of squares in it, as
 * the earlier 4x4 grid of two-by-two blocks had. */
static int *s_av;                        /* a row's values; what is carried to this row and the next */

static __attribute__((noinline, optimize("Os"))) void pic_amm_row(int y)
{
    int W = s_pw, Y = y * 600 / s_ph, x, i, d = y & 1 ? -1 : 1, *v, *e, *n;
    u8 *o = s_pic + y * W;
    if (!s_av) s_av = (int *)halloc(3 * (800 + 2) * sizeof(int));
    v = s_av; e = v + 800 + 3 + (y & 1) * (800 + 2); n = v + 800 + 3 + !(y & 1) * (800 + 2);
    if (!y) for (x = -1; x <= W; x++) e[x] = 0;
    for (x = -1; x <= W; x++) n[x] = 0;
    for (x = 0; x < W; x += W == 800 ? 2 : 1) v[x] = amm_v(x * 800 / W, Y);
    if (W == 800) { for (x = 1; x < W - 1; x += 2) v[x] = (v[x - 1] + v[x + 1]) >> 1; v[W - 1] = v[W - 2]; }
    for (i = 0, x = d > 0 ? 0 : W - 1; i < W; i++, x += d) {
        int a = v[x] + e[x], q = (a + 128) >> 8, r = a - (q << 8);
        e[x + d] += r * 7 >> 4; n[x - d] += r * 3 >> 4; n[x] += r * 5 >> 4; n[x + d] += r >> 4;
        o[x] = (u8)(PAL_MOOD + q % PAL_MOOD_N);
    }
}

/* The Mandelbrot set, zoomed into for ever.  Each picture is the one
 * before at twice the depth, around one point of Seahorse Valley, worked
 * out a few milliseconds a frame into the second buffer; meanwhile the
 * one finished is shown growing, from its own size to twice it, as the
 * next one comes along -- so the zoom never stops, and only slows where a
 * picture takes longer.  Fixed point with 28 bits after the point, the
 * squares in 64: about twenty doublings, a million times, before the
 * figures run out, and then it starts again from the whole set.
 * Inside is black; outside, how soon a point flew off picks its band. */
#define FZ_MAX    20
#define FZ_TX     (-199620386)            /* -0.743643887 */
#define FZ_TY     35386747                /*  0.131825904 */
static u8 *s_pic2, *s_view;              /* the next picture; what is shown */
static int s_fz, s_frow, s_fdone, s_fbase, s_fmin;

static void frac_row(u8 *out, int y, int z, int W, int H)
{
    s32 step = (s32)((W == 400 ? 2147484 : 2684355) >> z);
    s32 stepy = W == 400 ? step : step * 6 / 5;            /* 320x200's pixels stand tall */
    s32 ci = FZ_TY + (y - H / 2) * stepy;
    int maxit = 64 + 16 * z, x;
    if (maxit > 360) maxit = 360;
    for (x = 0; x < W; x++) {
        s32 cr = FZ_TX + (x - W / 2) * step, zx = 0, zy = 0, ox = 0, oy = 0;
        int n, per = 0, lim = 8;
        for (n = 0; n < maxit; n++) {
            s64 x2 = (s64)zx * zx, y2 = (s64)zy * zy;
            if (x2 + y2 > ((s64)4 << 56)) break;
            zy = (s32)(((s64)zx * zy) >> 27) + ci;
            zx = (s32)((x2 - y2) >> 28) + cr;
            if (zx == ox && zy == oy) { n = maxit; break; }  /* round in a circle: inside */
            if (++per == lim) { per = 0; lim <<= 1; ox = zx; oy = zy; }
        }
        if (n >= maxit) { out[x] = 0; continue; }
        if (n < s_fmin) s_fmin = n;
        {
            int d = n - s_fbase;
            out[x] = (u8)(PAL_MOOD + (d < 4 ? 0 : d < 12 ? 1 : 2) * TURN_N + n % TURN_N);
        }
    }
}

/* The fractal's next few rows, and what to show now. */
static const u8 *frac_work(int W, int H)
{
    u32 t0 = ms_now();
    int f, x, y;
    static int mapx[400], mapy[300];
    if (!s_pic2) { s_pic2 = (u8 *)halloc(400 * 300); s_view = (u8 *)halloc(400 * 300); }
    if (!s_fdone) {                                  /* the first: from the top down */
        while (s_prow < H && ms_now() - t0 < 12) frac_row(s_pic + s_prow * W, s_prow, s_fz, W, H), s_prow++;
        if (s_prow < H) return s_pic;
        s_fdone = 1; s_frow = 0; s_fbase = s_fmin; s_fmin = 1 << 30;
    }
    while (s_frow < H && ms_now() - t0 < 12) frac_row(s_pic2 + s_frow * W, s_frow, s_fz + 1, W, H), s_frow++;
    if (s_frow >= H) {                               /* the next depth is ready: it is the picture now */
        u8 *t = s_pic; s_pic = s_pic2; s_pic2 = t;
        s_frow = 0;
        s_fbase = s_fmin < (1 << 30) ? s_fmin : s_fbase; s_fmin = 1 << 30;
        if (++s_fz >= FZ_MAX) { s_fz = 0; s_fdone = 0; s_prow = 0; s_fbase = 0; return s_pic; }
    }
    f = 256 + 256 * s_frow / H;                      /* how far grown: 1x .. 2x */
    for (x = 0; x < W; x++) mapx[x] = W / 2 + (x - W / 2) * 256 / f;
    for (y = 0; y < H; y++) mapy[y] = (H / 2 + (y - H / 2) * 256 / f) * W;
    for (y = 0; y < H; y++) {
        const u8 *src = s_pic + mapy[y];
        u8 *o = s_view + y * W;
        for (x = 0; x < W; x++) o[x] = src[mapx[x]];
    }
    return s_view;
}

/* Make the picture for this mood and size, a few milliseconds a frame.
 * What to show, which for the fractal is not the picture itself. */
static const u8 *pic_work(int W, int H)
{
    const Mood *m = &s_moods[s_which];
    u32 t0;
    if (!s_pic) s_pic = s_pbig = (u8 *)halloc(800 * 300);
    if (s_pmood != s_which || s_pw != W || s_ph != H) {
        s_pmood = s_which; s_pw = W; s_ph = H; s_prow = 0;
        s_fz = 0; s_fdone = 0; s_fbase = 0; s_fmin = 1 << 30;
        if (s_pic != s_pbig) { s_pic2 = s_pic; s_pic = s_pbig; }   /* the fractal's two change places: the big one back */
        memset8(s_pic, 0, (usize)(W * H));
        if (m->style == 4) { pic_sunflower(); s_prow = H; }
    }
    if (m->style == 6) return frac_work(W, H);
    t0 = ms_now();
    while (s_prow < H && ms_now() - t0 < 12) {
        if (m->style == 7) pic_amm_row(s_prow); else pic_tunnel_row(s_prow);
        s_prow++;
    }
    return s_pic;
}

void mood_draw(u8 *dst, u32 t)
{
    const Mood *m = &s_moods[s_which];
    int ph = (int)(t >> (s_deep ? 6 : 4));   /* slower, down there */
    int lift = g_beat >> (s_deep ? 7 : 5);              /* the room breathes with the beat */
    u8 *rowa = s_rowa, *rowb = s_rowb, *swap;
    int sy, w, x, i;

    if (TURNS(m)) { memcpy32(dst, pic_work(SCR_W, SCR_H), SCR_W * SCR_H / 4); return; }

    /* Bilinear, both ways.  Block-replicating 80x50 up to 320x200 left
     * four-pixel squares, and a panel stretching that again by two and a
     * half turned them into ten-pixel squares that visibly stepped as the
     * field drifted.  Interpolating costs about two milliseconds, which
     * comes straight out of the time this loop spent idle waiting for
     * vertical retrace, so it is free in frames per second. */
    field_row(m, 0, ph, lift, rowa);

    for (sy = 0; sy < MH; sy++) {
        u8 *base = dst + (sy * 4) * SCR_W;

        field_row(m, sy + 1, ph, lift, rowb);

        memcpy32(base, rowa, SCR_W / 4);          /* weight 0: exact       */
        for (w = 1; w <= 3; w++) {
            u8 *o = base + w * SCR_W;
            for (x = 0; x < SCR_W; x++) {
                int a = rowa[x];
                o[x] = (u8)(a + (((rowb[x] - a) * w) >> 2));
            }
        }

        swap = rowa; rowa = rowb; rowb = swap;
    }

    if (m->style != 3) return;

    /* Dust drifts at full resolution, one pixel each, so it does not get
     * the blocky four-times treatment the field gets. */
    for (i = 0; i < DUST_N; i++) {
        s_dust[i].x = (s16)(s_dust[i].x + s_dust[i].vx);
        s_dust[i].y = (s16)(s_dust[i].y + s_dust[i].vy);
        if (s_dust[i].x < 0) s_dust[i].x += SCR_W;
        if (s_dust[i].x >= SCR_W) s_dust[i].x -= SCR_W;
        if (s_dust[i].y < 0) s_dust[i].y += SCR_H;
        if (s_dust[i].y >= SCR_H) s_dust[i].y -= SCR_H;
        dst[s_dust[i].y * SCR_W + s_dust[i].x] = s_dust[i].c;
    }
}

/* ---- the big screen ------------------------------------------------------
 * At 800x600 the background is drawn straight onto the big canvas rather
 * than drawn small and stretched two and a half times, which made blocks
 * and, as it drifted, steps.  The same 81x51 points of the field, each
 * with a fraction, are interpolated across the whole screen, and each
 * pixel is nudged by a 4x4 ordered dither before it is cut to a palette
 * index.  The dither reaches across one step of brightness the card can
 * actually show -- the ramp has 47 entries but only about twenty distinct
 * levels -- so neighbouring levels mix into a gradient with no bands, and
 * a band edge that drifts moves by a pixel at a time instead of jumping.
 * About the same work per pixel as stretching did. */
static int *s_sa, *s_sb, *s_line;        /* from the heap, with s_bg: the kernel's own memory is full */

static void field_samples(const Mood *m, int sy, int ph, int lift8, int lo, int hi, int *out)
{
    int i;
    for (i = 0; i <= MW; i++) {
        int v = field8(m, i, sy, ph) + lift8;
        out[i] = v < lo ? lo : v > hi ? hi : v;
    }
}

/* The picture is worked out at half size, 400x300, and kept at half the
 * height, each point already two pixels across: each row is copied onto
 * the canvas twice.  Half the bytes the whole-size picture had to read,
 * and no second copy of each row made first. */
#define BW 400                           /* half of 800x600, the only big screen */
#define BH 300
#define CW (BW / MW)                     /* points of the picture between two of the field's */
#define CH (BH / MH)
typedef char mood_cw_is_five[CW == 5 && MW % 4 == 0 ? 1 : -1];   /* the dither's round, below */

/* Rows to memory 8 bytes a store.  A store that misses the cache is one
 * trip on the bus whatever its size, and the laptop has no second cache,
 * so every store into the canvas is such a trip: 8 bytes a trip is half
 * the trips of 4.  The FPU's 64-bit whole numbers, exact for every
 * pattern, as vga.c's to the card; the caller saves the FPU around them
 * (FPU_SAVE).  Both sides 8-byte aligned, n a multiple of 8.  Test
 * builds: command bg4 goes back to 4 bytes a store, for the laptop's A/B. */
#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
int g_ab_bg4;
#define BG8 (!g_ab_bg4)
#else
#define BG8 1
#endif
#define FPU_SAVE(b)    __asm__ __volatile__("fnsave %0" : "=m"(b))
#define FPU_RESTORE(b) __asm__ __volatile__("frstor %0" : : "m"(b))
typedef unsigned long long q8;
static void copy8(u8 *d, const u8 *s, int n)
{
    for (; n > 0; n -= 8, d += 8, s += 8)
        __asm__ __volatile__("fildll %1\n\tfistpll %0" : "=m"(*(q8 *)d) : "m"(*(const q8 *)s));
}
static void twice8(u8 *d, const u8 *s, int n)    /* the same to d and to d + n */
{
    u8 *e = d + n;
    for (; n > 0; n -= 8, d += 8, e += 8, s += 8)
        __asm__ __volatile__("fildll %2\n\tfld %%st(0)\n\tfistpll %0\n\tfistpll %1"
                             : "=m"(*(q8 *)d), "=m"(*(q8 *)e) : "m"(*(const q8 *)s));
}

static void rows_twice(u8 *dst, const u8 *src)    /* 800x300 to 800x600 */
{
    int y;
    if (BG8) {
        u8 fpu[108];
        FPU_SAVE(fpu);
        for (y = 0; y < BH; y++, src += 2 * BW, dst += 4 * BW) twice8(dst, src, 2 * BW);
        FPU_RESTORE(fpu);
        return;
    }
    for (y = 0; y < BH; y++, src += 2 * BW, dst += 4 * BW) {
        memcpy32(dst, src, 2 * BW / 4);
        memcpy32(dst + 2 * BW, src, 2 * BW / 4);
    }
}

static u8  *s_bg, *s_bgw;                /* the background shown, and the one being worked on (800x300) */
static int  s_bg_half;                   /* which half is worked out next  */
static int *s_ed;                        /* the field's step between two sample rows, per row of the picture */

void mood_draw_big(u8 *dst, int W, int H, u32 t)
{
    static const u8 bayer[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
    const Mood *m = &s_moods[s_which];
    static int ph, lift8;                 /* one moment for both halves      */
    int levels = s_deep ? 15 : m->ceiling;
    int amp = ((PAL_MOOD_N - 1) << 8) / (levels > 0 ? levels : 1);
    int lo, hi, sy, sy0, sy1, py, i, k;
    int off[4][4];
    int *sa, *sb, *swap;
    u32 line[2 * BW / 4] __attribute__((aligned(8)));   /* one row of the picture, made here in the cache */
    u8 fpu[108];
    const int b8 = BG8;                   /* read once: the FPU saved and given back alike */

    if (W != 2 * BW || H != 2 * BH) return;
    if (m->style == 7) { rows_twice(dst, pic_work(2 * BW, BH)); return; }   /* made 800x300 */
    if (TURNS(m)) {                       /* the picture, each point two by two */
        const u8 *pic = pic_work(BW, BH);
        int y, x;
        if (b8) {                         /* the row made in the cache, then both to the canvas */
            FPU_SAVE(fpu);
            for (y = 0; y < BH; y++, pic += BW, dst += 4 * BW) {
                for (x = 0; x < BW; x += 2)
                    line[x >> 1] = ((u32)pic[x] | ((u32)pic[x + 1] << 16)) * 0x101u;
                twice8(dst, (const u8 *)line, 2 * BW);
            }
            FPU_RESTORE(fpu);
            return;
        }
        for (y = 0; y < BH; y++, pic += BW, dst += 4 * BW) {
            for (x = 0; x < BW; x += 2)          /* the row, and a copy kept in the cache for the next */
                ((u32 *)dst)[x >> 1] = line[x >> 1] = ((u32)pic[x] | ((u32)pic[x + 1] << 16)) * 0x101u;
            memcpy32(dst + 2 * BW, line, 2 * BW / 4);
        }
        return;
    }
    if (!s_bg) {
        s_bg = (u8 *)halloc(2 * BW * BH);
        memset8(s_bg, PAL_MOOD, 2 * BW * BH);
        s_bgw = (u8 *)halloc(2 * BW * BH);
        memset8(s_bgw, PAL_MOOD, 2 * BW * BH);
        s_sa = (int *)halloc(4 * (MW + 1) * sizeof(int));
        s_sb = s_sa + MW + 1;
        s_line = s_sb + MW + 1;
        s_ed = s_line + MW + 1;
    }
    sa = s_sa; sb = s_sb;
    if (amp > 3 * 256) amp = 3 * 256;
    for (i = 0; i < 4; i++)
        for (k = 0; k < 4; k++) off[i][k] = ((bayer[i][k] * 16 + 8 - 128) * amp) >> 8;
    lo = (PAL_MOOD << 8) + amp / 2;
    hi = ((PAL_MOOD + PAL_MOOD_N) << 8) - 1 - amp / 2;

    /* Half the rows a frame, top then bottom, into the picture not shown
     * yet; it is shown when both halves are in.  Showing each half as it
     * was done tore the screen across the middle on the Toshiba, where a
     * frame is long enough to see the two halves a moment apart.  It halves
     * the work.  Each value is a 2x2 block on the screen, too fine to see at
     * 800x600 once dithered.  Down a row the field moves by the same step
     * each time and across by a fifth of the gap, and the step is added,
     * not multiplied again: the same figures, the multiplies out. */
    if (!s_bg_half) {                     /* the top half: a new moment     */
        ph = (int)(t >> (s_deep ? 6 : 4));
        lift8 = (g_beat << 8) >> (s_deep ? 7 : 5);
    }
    sy0 = s_bg_half ? MH / 2 : 0;
    sy1 = s_bg_half ? MH : MH / 2;
    s_bg_half = !s_bg_half;
    if (b8) FPU_SAVE(fpu);
    field_samples(m, sy0, ph, lift8, lo, hi, sa);
    for (sy = sy0; sy < sy1; sy++) {
        field_samples(m, sy + 1, ph, lift8, lo, hi, sb);
        for (i = 0; i <= MW; i++) { s_ed[i] = (sb[i] - sa[i]) * (65536 / CH); s_line[i] = 0; }
        for (py = 0; py < CH; py++) {
            int y = sy * CH + py, prev = sa[0] + (s_line[0] >> 16);
            int o0 = off[y & 3][0], o1 = off[y & 3][1], o2 = off[y & 3][2], o3 = off[y & 3][3];
            u16 *l = (u16 *)line;
            s_line[0] += s_ed[0];
            /* The values, straight lines between points, dithered, each
             * one two pixels: five to a stretch, so four stretches bring
             * the dither round. */
#define PX(k, a) { u32 w = (u32)(v + a) >> 8; l[k] = (u16)(w | w << 8); }   /* lo and hi keep w in 1..40 */
#define SEG(a, b, c, d, e) { int v = prev, nx = sa[i] + (s_line[i] >> 16), dv = ((nx - v) * (65536 / CW)) >> 16; \
                             s_line[i] += s_ed[i]; i++; prev = nx; \
                             PX(0, a) v += dv; PX(1, b) v += dv; PX(2, c) v += dv; PX(3, d) v += dv; PX(4, e) l += 5; }
            for (i = 1; i <= MW; ) { SEG(o0, o1, o2, o3, o0) SEG(o1, o2, o3, o0, o1) SEG(o2, o3, o0, o1, o2) SEG(o3, o0, o1, o2, o3) }
#undef SEG
#undef PX
            if (b8) copy8(s_bgw + y * 2 * BW, (const u8 *)line, 2 * BW);
            else memcpy32(s_bgw + y * 2 * BW, line, 2 * BW / 4);
        }
        swap = sa; sa = sb; sb = swap;
    }
    if (b8) FPU_RESTORE(fpu);
    if (!s_bg_half) { u8 *b = s_bg; s_bg = s_bgw; s_bgw = b; }    /* both halves in */
    rows_twice(dst, s_bg);

    if (m->style != 3) return;
    for (i = 0; i < DUST_N; i++) {                        /* dust: a speck, two pixels across */
        int x = s_dust[i].x * W / SCR_W, y = s_dust[i].y * H / SCR_H;
        s_dust[i].x = (s16)(s_dust[i].x + s_dust[i].vx);
        s_dust[i].y = (s16)(s_dust[i].y + s_dust[i].vy);
        if (s_dust[i].x < 0) s_dust[i].x += SCR_W;
        if (s_dust[i].x >= SCR_W) s_dust[i].x -= SCR_W;
        if (s_dust[i].y < 0) s_dust[i].y += SCR_H;
        if (s_dust[i].y >= SCR_H) s_dust[i].y -= SCR_H;
        if (x >= 0 && x + 1 < W && y >= 0 && y + 1 < H) {
            dst[y * W + x] = dst[y * W + x + 1] = s_dust[i].c;
            dst[(y + 1) * W + x] = dst[(y + 1) * W + x + 1] = s_dust[i].c;
        }
    }
}
