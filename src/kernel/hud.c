/* ===========================================================================
 * hud.c -- the heads-up display, on ctrl-shift-f10.
 *
 * A panel that rolls down from the top edge, the whole width of the
 * screen, over whatever is on it: a command line on the left, and on the
 * right, behind a divider:
 *   - bars that move with whatever sound is playing
 *   - the battery, as the laptop's power management (APM) reports it
 *   - 'Thunking: how busy the processor is
 *   - 'Membering: how much of the memory is in use
 *   - a brain, turning, coloured by the two together: blue while the
 *     machine is idle, then green, yellow and orange, and red when it is
 *     working as hard as it can
 *   - a command line of its own, which takes the shell's commands
 *
 * ctrl-shift-f10 rolls it down, and its command line has the keys.  esc
 * gives the keys back to whatever had them and leaves it showing.
 * ctrl-shift-f10 again rolls it up.  With gibson on, each way chimes.
 *
 * How busy the processor is comes from the time it spends waiting for its
 * next interrupt (see idle_wait in time.c): FLOPOS halts the processor
 * whenever it has nothing to do, and counts the cycles it spent halted.
 * ===========================================================================
 */
#include "flopos.h"
#include "../apps/sdk/app.h"
#include "../room/room.h"
#include "io.h"
#include "inflate.h"

extern char _bss_end[];

/* Its size, in cells: the screen's width, HUD_H rows; the right PANEL_W
 * cells are the meters'.  What commands said scrolls (pgup, pgdn, the
 * arrows). */
#define HUD_H    16
#define PANEL_W  28
#define MAXW     140                     /* the widest screen, in cells     */
#define IN_MAX   (MAXW - PANEL_W - 4)
#define LOG_N 128                        /* lines kept of what commands said */
#define HUD_LINE 160
static int s_hw = 66, s_hh = HUD_H;
static int s_back;                       /* lines scrolled back             */
static int s_clip;                       /* text stops short of this column */
static int s_roll, s_closing;            /* pixels rolled down; rolling up  */
#define ROLL_MS 140                      /* a whole roll, down or up        */
#define XD      (s_hw - PANEL_W)         /* the divider's column            */
#define OUT_N   (s_hh - 4)               /* lines of what was said, shown   */
#define IN_W    (XD - 4)                 /* the command line's room         */

volatile int g_hud_toggle;               /* ctrl-shift-f10, from the keyboard interrupt */
u32 g_idle_cycles;                       /* halted, waiting: see idle_wait  */

static int s_on, s_keys, s_running;      /* shown; its line has the keys; a command is running */
static int s_px, s_py, s_cw, s_ch;       /* where it is, and a cell, in pixels */
static int s_drawn, s_full;              /* drawn this frame; all of it      */
static int s_covers;                     /* pixel rows it covers, all the way down: 0 rolling */
static u32 s_cost;                       /* its own drawing, cycles, averaged */
static u32 s_tver = 1;                   /* bumped when the meters change: the top only */
static u32 s_ver = 1;                    /* bumped when the words change     */
static u32 s_bver = 1;                   /* bumped when the music's bar changes: its row only */
static u32 s_pver = 1;                   /* bumped when only the command line's colour changes: its row only */

/* What changed in its picture this frame, in pixels: only that is copied
 * onto the screen and sent to the card.  A few rectangles, so the bar's
 * row and the meters' corner are not joined into everything between. */
#define RECTS 4
static int s_nr, s_r[RECTS][4];          /* x0, y0, x1, y1: the ends not included */

static void mark(int x0, int y0, int x1, int y1)
{
    int i, *r;
    for (i = 0; i < s_nr; ) {
        r = s_r[i];
        if (x0 >= r[0] && y0 >= r[1] && x1 <= r[2] && y1 <= r[3]) return;   /* in one already */
        if (r[0] >= x0 && r[1] >= y0 && r[2] <= x1 && r[3] <= y1) {          /* one in it: gone */
            s_nr--; r[0] = s_r[s_nr][0]; r[1] = s_r[s_nr][1]; r[2] = s_r[s_nr][2]; r[3] = s_r[s_nr][3];
            continue;
        }
        i++;
    }
    if (s_nr < RECTS) { r = s_r[s_nr++]; r[0] = x0; r[1] = y0; r[2] = x1; r[3] = y1; return; }
    r = s_r[RECTS - 1];                  /* no room: the last grows round it */
    if (x0 < r[0]) r[0] = x0;
    if (y0 < r[1]) r[1] = y0;
    if (x1 > r[2]) r[2] = x1;
    if (y1 > r[3]) r[3] = y1;
}

/* ---- the music player's bar ---------------------------------------------
 * While music plays, a bar under the HUD, joined into its frame: the
 * buttons, how far the track has got, and its time.  With the HUD's keys
 * and its command line empty, Space pauses, the arrows go to the track
 * before or after, and Shift with them jumps ten seconds. */
void player_now(PlayerNow *p);
int player_last(PlayerNow *p);
static PlayerNow s_pn;
static int s_stopped;                    /* stopped by a key: the bar stays and says so */
static int s_bar_rows;                   /* 2 while it shows (the bar, and the frame's foot), else 0 */
static u32 s_bar_sig;

static void bar_look(void)
{
    u32 sig;
    int rows;
    player_now(&s_pn);
    s_stopped = !s_pn.state && player_last(&s_pn);
    sig = s_pn.state || s_stopped ? (s_pn.state * 7 + s_stopped * 11 + s_pn.track * 131 + s_pn.pos_ms / 1000 * 977 + s_pn.len_ms / 1000 * 31 +
                                     s_pn.kind * 3 + s_pn.about * 13 + (u8)s_pn.name[0] * 5 + (u8)s_pn.name[1] + (u32)audio_volume(0) * 7919 + 1) : 0;
    rows = s_pn.state || s_stopped ? 2 : 0;
    if (rows != s_bar_rows) s_ver++;     /* the frame's foot moves: all of it */
    else if (sig != s_bar_sig) s_bver++; /* the time, a button: its row only  */
    s_bar_sig = sig;
    s_bar_rows = rows;
}

/* ---- 'Thunking and 'Membering ------------------------------------------- */
static u32 s_t0, s_idle0;
static int s_cpu, s_mem, s_load = -1;    /* percent; load: the two together */

static void measure(void)
{
    u32 now, span, idle;
    if (!g_cpu_mhz) return;
    now = tsc32();
    span = now - s_t0;
    if (s_t0 && span < g_cpu_mhz * 500000u) return;   /* twice a second  */
    idle = g_idle_cycles - s_idle0;
    if (s_t0) {
        int busy = 100 - (int)(idle / (span / 100 + 1));
        busy = busy < 0 ? 0 : busy > 100 ? 100 : busy;
        if (busy != s_cpu) { s_cpu = busy; s_tver++; }
    }
    s_t0 = now; s_idle0 = g_idle_cycles;
    {
        u32 total = (BOOTINFO_EXTKB + 1024u) * 1024u;          /* all of it, as the BIOS counted */
        u32 used = heap_used() + app_bytes() + (u32)_bss_end;
        int mem = total ? (int)(used / (total / 100 + 1)) : 0;
        if (mem > 100) mem = 100;
        if (mem != s_mem) { s_mem = mem; s_tver++; }
    }
}

/* ---- the battery ------------------------------------------------------- */
static int s_apm = -1;                   /* -1 not asked yet, 0 none, 1 there */
static int s_batt = -1, s_ac = -1, s_charging;
static u32 s_batt_at;

/* APM's "get power status".  The BIOS may want an interface connected
 * first; then one is, just for the question, and let go again, so that
 * the laptop goes on managing its own power as it always has. */
static void battery(void)
{
    u32 r;
    u16 bx = 0, cx = 0, dx = 0;
    if (!s_apm) return;
    if (s_apm < 0) {
        s_apm = !(bios_int(0x15, 0x5300, 0x0000, 0, 0, 0, 0) & 0x10000);
        if (!s_apm) return;
    }
    r = bios_int(0x15, 0x530A, 0x0001, 0, 0, 0, 0);
    if ((r & 0x10000) && ((r >> 8) & 0xFF) == 0x03) {          /* not connected */
        (void)bios_int(0x15, 0x5301, 0x0000, 0, 0, 0, 0);
        r = bios_int(0x15, 0x530A, 0x0001, 0, 0, 0, 0);
        bios_regs(&bx, &cx, &dx);
        (void)bios_int(0x15, 0x5304, 0x0000, 0, 0, 0, 0);       /* let go     */
    } else
        bios_regs(&bx, &cx, &dx);
    (void)dx;
    if (r & 0x10000) { s_batt = -1; return; }
    s_ac = (bx >> 8) == 1 ? 1 : (bx >> 8) == 0 ? 0 : -1;
    s_charging = (bx & 0xFF) == 3;
    s_batt = (cx & 0xFF) <= 100 ? (cx & 0xFF) : -1;
}

/* ---- the sound bars ---------------------------------------------------- */
#define BARS 10
static int s_bar[BARS];

/* Ten Goertzel filters, an octave apart from 32 Hz to the card's ceiling
 * (it plays at most 22 kHz, so nothing above 11 kHz exists), over what the
 * card has just played.  Each listens to as many samples as two of its
 * own waves take -- 1024 (46 ms) for the lowest, a handful for the
 * highest -- so a low note is told apart from the next octave up and a
 * high one still answers quickly.  Thirty times a second. */
static void bars(void)
{
    static const u16 hz[BARS] = { 32, 63, 125, 250, 500, 1000, 2000, 4000, 7000, 10500 };
    static u8 buf[1024];
    int k, i, rate = audio_rate_now();
    if (!rate || !audio_peek(buf, (int)sizeof buf)) {
        for (k = 0; k < BARS; k++) if (s_bar[k] > 0) s_bar[k]--;
        return;
    }
    for (k = 0; k < BARS; k++) {
        /* coef: 2 cos(2 pi f / rate), in 2^24ths, at most 2^25.  The sums
         * stay under 2^26 (128 a sample, 1024 samples, gained at most
         * 1 / sin(2 pi f / rate) at 32 Hz), so they are kept in 32 bits and
         * each step is one multiply into 64. */
        s32 s1 = 0, s2 = 0, coef;
        s64 p;
        int lvl = 0, n = 2 * rate / hz[k], ln = 0;
        if (hz[k] * 2 >= (u32)rate) { s_bar[k] = 0; continue; }
        if (n > (int)sizeof buf) n = (int)sizeof buf;
        if (n < 8) n = 8;
        while ((1 << (ln + 1)) <= n) ln++;           /* log2 of the length */
        if ((u32)hz[k] * SINLEN / (u32)rate < 16) {  /* low: the table is too coarse; cos x = 1 - x*x/2 */
            s64 x = (s64)(105414357u / (u32)rate) * hz[k];   /* 2 pi f / rate, in 2^24ths */
            coef = (s32)(2 * (((s64)1 << 24) - ((x * x) >> 25)));
        } else coef = 2 * COS((int)((u32)hz[k] * SINLEN / (u32)rate)) * 4096;
        for (i = (int)sizeof buf - n; i < (int)sizeof buf; i++) {
            s32 s0 = ((s32)buf[i] - 128) + (s32)(((s64)coef * s1) >> 24) - s2;
            s2 = s1; s1 = s0;
        }
        p = (s64)s1 * s1 + (s64)s2 * s2 - (s64)(s32)(((s64)coef * s1) >> 24) * s2;
        while (p > 1) { p >>= 1; lvl++; }            /* doublings: loudness as the ear hears it */
        lvl += 3 - 2 * ln;                           /* the same scale whatever the length */
        if (lvl < 0) lvl = 0;
        if (lvl > 12) lvl = 12;
        if (lvl > s_bar[k]) s_bar[k] = lvl;
        else if (s_bar[k] > 0) s_bar[k]--;
    }
}

/* ---- the processor, caught in the act --------------------------------------
 * Every tick of the clock, while the HUD is shown, where the processor was
 * when the tick came: the address, the instruction's bytes, and whose it
 * is -- the kernel, an app (by its name), or the script room.  Not while
 * the HUD itself is drawn (g_hud_busy), so it never shows itself. */
volatile int g_hud_busy;
/* The looks, one a tick; the panel shows the latest, the processor's real
 * last step before the HUD began to draw (which is mostly the screen's
 * own drawing, as that is what comes just before). */
#define LOOKS 32
typedef struct { u32 eip, ms; u8 code[48]; char who[16]; } Look;
static Look s_look[LOOKS];
static volatile u32 s_seen_n;
/* The kernel's function names (KERNEL.SYM, tools/build/mksym.py), read
 * the first time they are wanted: addresses in order, and names. */
static u32 *s_sym_at;
static const u8 **s_sym_name;
static u32 s_nsym;
static int s_sym_tried;

static void syms_load(void)
{
    FsFile f;
    u8 *b, *p, *end;
    u32 n, i, size;
    s_sym_tried = 1;
    if (!fs_find("KERNEL.SYM", &f)) return;
    b = load_whole(&f, 0x20000u, &size);              /* packed on the floppy */
    if (!b || size < 8 || b[0] != 'K' || b[1] != 'S' || b[2] != 'Y' || b[3] != 'M') return;
    n = b[4] | (b[5] << 8) | ((u32)b[6] << 16) | ((u32)b[7] << 24);
    if (n > 8192) return;
    s_sym_at = (u32 *)halloc(n * 4);
    s_sym_name = (const u8 **)halloc(n * 4);
    if (!s_sym_at || !s_sym_name) return;
    for (p = b + 8, end = b + size, i = 0; i < n && p + 5 <= end && p + 5 + p[4] <= end; i++) {
        s_sym_at[i] = p[0] | (p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
        s_sym_name[i] = p + 4;               /* a length byte, then the letters */
        p += 5 + p[4];
    }
    s_nsym = i;
}

/* At boot, while the floppy still spins: the first HUD then opens at once. */
void hud_preload(void) { if (!s_sym_tried) syms_load(); }

/* The kernel function an address is in, into out; 0 if not known. */
static int sym_of(u32 a, char *out, int cap)
{
    u32 lo = 0, hi = s_nsym, k;
    int n;
    if (!s_sym_tried) syms_load();
    if (!s_nsym || a < s_sym_at[0]) return 0;
    while (hi - lo > 1) { u32 mid = (lo + hi) / 2; if (s_sym_at[mid] <= a) lo = mid; else hi = mid; }
    n = s_sym_name[lo][0];
    if (n > cap - 1) n = cap - 1;
    for (k = 0; k < (u32)n; k++) out[k] = (char)s_sym_name[lo][1 + k];
    out[n] = 0;
    return 1;
}

#if defined(FLOPOS_TEST) || defined(FLOPOS_AB)
/* A test build's profile: where each tick found the processor, the HUD's
 * own drawing too; on the wire by kernel function, the player's box, an
 * app or the room.  A FLOPOS_TEST build: every 4 s while the HUD is
 * shown.  A FLOPOS_AB build (the laptop): always sampled, said with the
 * player's processor line while music plays. */
#define PROF 4096
static u32 s_prof[PROF], s_prof_n;
static void prof_report(void)
{
    static u32 at;
    static struct { u32 key, n; } t[40];
    u32 i, k, nt = 0, other = 0, n = s_prof_n < PROF ? s_prof_n : PROF;
    char line[512], fn[32];
    if (ms_now() - at < 4000 || n < 500) return;
    at = ms_now();
    if (!s_sym_tried) syms_load();
    for (i = 0; i < n; i++) {
        u32 a = s_prof[i], key;
        if (a >= 0x900000u && a < 0xC00000u) key = 1;              /* the player's box */
        else if (a >= APP_BASE && a < APP_BASE + APP_MAX) key = 2;
        else if (a >= ROOM_BASE && a < ROOM_END) key = 3;
        else {
            u32 lo = 0, hi = s_nsym;
            if (!s_nsym || a < s_sym_at[0]) key = 4;
            else { while (hi - lo > 1) { u32 mid = (lo + hi) / 2; if (s_sym_at[mid] <= a) lo = mid; else hi = mid; } key = 16 + lo; }
        }
        for (k = 0; k < nt && t[k].key != key; k++) { }
        if (k == nt) { if (nt == 40) { other++; continue; } t[nt].key = key; t[nt].n = 0; nt++; }
        t[k].n++;
    }
    fmt_str(line, sizeof line, "[prof] %u ticks:", n);
    for (i = 0; i < 10; i++) {                   /* the ten largest, largest first */
        u32 best = 0, b = 0;
        for (k = 0; k < nt; k++) if (t[k].n > best) { best = t[k].n; b = k; }
        if (!best) break;
        if (t[b].key == 1) fmt_str(fn, sizeof fn, "player");
        else if (t[b].key == 2) fmt_str(fn, sizeof fn, "app");
        else if (t[b].key == 3) fmt_str(fn, sizeof fn, "room");
        else if (t[b].key == 4) fmt_str(fn, sizeof fn, "low");
        else { u32 m = s_sym_name[t[b].key - 16][0]; if (m > 31) m = 31; for (k = 0; k < m; k++) fn[k] = (char)s_sym_name[t[b].key - 16][1 + k]; fn[m] = 0; }
        fmt_str(line + strlen8(line), sizeof line - strlen8(line), " %s %u%%", fn, best * 100u / n);
        t[b].n = 0;
    }
    serial_print(line); serial_print("\n");
    for (i = k = 0; i < n; i++) {                /* the player's, each place, for the PC to name */
        if (s_prof[i] < 0x900000u || s_prof[i] >= 0xC00000u) continue;
#ifdef FLOPOS_AB
        { static u32 every; if (every++ % 6) continue; }   /* a sixth: the wire is slow */
#endif
        if (!k) fmt_str(line, sizeof line, "[profp]");
        fmt_str(line + strlen8(line), sizeof line - strlen8(line), " %x", s_prof[i] - 0x900000u);
        if (++k == 48) { serial_print(line); serial_print("\n"); k = 0; }
    }
    if (k) { serial_print(line); serial_print("\n"); }
    s_prof_n = 0;
}
#endif

#ifdef FLOPOS_AB
void hud_prof(void) { prof_report(); }
#endif

#if defined(FLOPOS_TEST) || defined(FLOPOS_AB)
/* A test build's frame gaps: from the end of one frame to the start of
 * the next, once the shell is up -- the time the screen stood still.
 * While one has gone on 40 ms, each tick keeps where the processor was;
 * one of 50 ms or more is said on the wire as "[gap] N ms" and 24 of
 * those places, spread out, for the PC to name. */
#define GAPS 512
static u32 s_gap_eip[GAPS], s_gap_n, s_gap_at, s_gap_max;
static void gap_sample(u32 eip)
{
    if (s_gap_at && ms_now() - s_gap_at >= 40) s_gap_eip[s_gap_n++ % GAPS] = eip;
}

void hud_gap_frame(int done)
{
    u32 now = ms_now(), gap = now - s_gap_at, i, n = s_gap_n < GAPS ? s_gap_n : GAPS;
    if (done) { s_gap_n = 0; s_gap_at = now ? now : 1; return; }
    if (s_gap_at && gap >= 50) {
        if (gap > s_gap_max) s_gap_max = gap;
        serial_printf("[gap] %u ms (longest %u):", gap, s_gap_max);
        for (i = 0; i < 24 && i < n; i++) serial_printf(" %x", s_gap_eip[i * n / (n < 24 ? n : 24)]);
        serial_print("\n");
    }
    s_gap_at = 0;                            /* the frame itself is not counted */
}
#endif

void hud_sample(const Regs *r)
{
    u32 i, eip = r->eip;
    Look *l;
#ifdef FLOPOS_AB
    s_prof[s_prof_n++ % PROF] = eip;
#elif defined(FLOPOS_TEST)
    if (s_on) s_prof[s_prof_n++ % PROF] = eip;
#endif
#if defined(FLOPOS_TEST) || defined(FLOPOS_AB)
    gap_sample(eip);
#endif
    if (!s_on || g_hud_busy) return;
    l = &s_look[s_seen_n % LOOKS];
    for (i = 0; i < 48; i++) l->code[i] = ((const u8 *)eip)[i];
    /* Whose, by where the code is: an app's memory is the app's, even when
     * the kernel called into it (the music's refill). */
    if (eip >= ROOM_BASE && eip < ROOM_END) fmt_str(l->who, sizeof l->who, "script room");
    else if (eip >= APP_BASE && eip < APP_BASE + APP_MAX) {
        const AppHeader *h = (const AppHeader *)APP_BASE;
        for (i = 0; i < 15 && h->name[i]; i++) l->who[i] = h->name[i];
        l->who[i] = 0;
    } else fmt_str(l->who, sizeof l->who, "kernel");
    l->eip = eip;
    l->ms = ms_now();
    s_seen_n++;
}

/* ---- the brain ----------------------------------------------------------- */
/* A brain as it looks from outside: two halves side by side with a deep
 * cleft between them from front to back, each half folded, a cerebellum
 * tucked under the back, and the stem below it.  Rings and meridians, so
 * it is a wireframe like the banana.
 *
 * The folds are made two ways, and neither is a spike.  The surface rises
 * and falls in slow swells, never faster than the mesh can follow.  And
 * the lines themselves wander: each corner of the mesh is slid a little
 * along the surface, one way and then the other, so rings and meridians
 * run crooked like the grooves of a brain while the outline stays round. */
#define LAT 7
#define LON 12
#define CLAT 3
#define CLON 10
#define BV (2 * LAT * LON + CLAT * CLON + 2)
#define BE (2 * (LAT * LON + (LAT - 1) * LON) + CLAT * CLON + (CLAT - 1) * CLON + 1)
static s16 s_vx[BV], s_vy[BV], s_vz[BV];
static u16 s_e0[BE], s_e1[BE];
static int s_nv, s_ne, s_built;

/* side: -1 or 1 for a half of the cerebrum, 0 for a plain shape. */
static void ellipsoid(int cx, int cy, int cz, int rx, int ry, int rz, int nlat, int nlon,
                      int lat0, int lat1, int side)
{
    int i, j, first = s_nv;
    for (i = 0; i < nlat; i++) {
        for (j = 0; j < nlon; j++) {
            int th = lat0 + (lat1 - lat0) * i / (nlat - 1);       /* 1024ths of a turn */
            int ph = j * SINLEN / nlon;
            int r = 4096, x, y, z;
            if (side) {
                if (i > 0 && i < nlat - 1) {                       /* the lines wander */
                    ph += (i & 1) ? 26 : -26;
                    th += (j & 1) ? 16 : -16;
                }
                r += (SIN(ph * 2 + 200) * (s32)SIN(th * 5 + j * 90)) >> 15;   /* slow swells */
            }
            x = (int)(((s32)COS(th) * COS(ph) >> 12) * rx >> 12) * r >> 12;
            y = (int)((s32)SIN(th) * ry >> 12) * r >> 12;
            z = (int)(((s32)COS(th) * SIN(ph) >> 12) * rz >> 12) * r >> 12;
            if (side) {
                x = x * (700 - z) / 700;                           /* a little wider at the back */
                x += cx;
                /* The inner wall: neither half crosses the middle, so the
                 * cleft between them stays open from front to back. */
                if (side * x < 2) x = side * 2;
                x -= cx;
            }
            if (y < 0) y = y * 6 / 10;                             /* flat below */
            s_vx[s_nv] = (s16)(cx + x); s_vy[s_nv] = (s16)(cy - y); s_vz[s_nv] = (s16)(cz + z);
            s_nv++;
        }
    }
    for (i = 0; i < nlat; i++)
        for (j = 0; j < nlon; j++) {
            int a = first + i * nlon + j;
            s_e0[s_ne] = (u16)a; s_e1[s_ne] = (u16)(first + i * nlon + (j + 1) % nlon); s_ne++;
            if (i + 1 < nlat) { s_e0[s_ne] = (u16)a; s_e1[s_ne] = (u16)(a + nlon); s_ne++; }
        }
}

static void build(void)
{
    ellipsoid(-21, 0, 0, 27, 40, 60, LAT, LON, -150, 256, -1);     /* the left half  */
    ellipsoid( 21, 0, 0, 27, 40, 60, LAT, LON, -150, 256,  1);     /* the right half */
    ellipsoid(0, 28, -40, 28, 12, 15, CLAT, CLON, -200, 200, 0);   /* the cerebellum */
    s_vx[s_nv] = 0; s_vy[s_nv] = 22; s_vz[s_nv] = -14; s_nv++;     /* the stem      */
    s_vx[s_nv] = 0; s_vy[s_nv] = 50; s_vz[s_nv] = -22; s_nv++;
    s_e0[s_ne] = (u16)(s_nv - 2); s_e1[s_ne] = (u16)(s_nv - 1); s_ne++;
    s_built = 1;
}

/* The colour of the load: blue, green, yellow, orange, red. */
static void colours(void)
{
    static const u8 stop[5][3] = { { 8, 18, 63 }, { 8, 52, 18 }, { 60, 56, 8 }, { 63, 32, 4 }, { 63, 6, 6 } };
    static u32 s_sent_at;
    u8 rgb[PAL_HUD_N * 3];
    int load = (s_cpu + s_mem) / 2, k, seg, f, c[3], i;
    if (load == s_load && ms_now() - s_sent_at < 2000) return;   /* a fade may have overwritten it */
    s_load = load; s_sent_at = ms_now();
    seg = load * 4 / 100; if (seg > 3) seg = 3;
    f = load * 4 - seg * 100;                                       /* 0..100 within it */
    for (i = 0; i < 3; i++) c[i] = stop[seg][i] + (stop[seg + 1][i] - stop[seg][i]) * f / 100;
    for (k = 0; k < PAL_HUD_N; k++)                                 /* far and dim to near and bright */
        for (i = 0; i < 3; i++) rgb[k * 3 + i] = (u8)(c[i] * (2 + k) / (PAL_HUD_N + 1));
    vga_set_colours(PAL_HUD, PAL_HUD_N, rgb);
}

static void line(u8 *dst, int pitch, int x0, int y0, int x1, int y1, u8 col, int bx, int by, int bw, int bh)
{
    int dx = x1 - x0, dy = y1 - y0, sx = dx < 0 ? -1 : 1, sy = dy < 0 ? -1 : 1, err, n;
    /* Both ends in the box: so is every point between, and none is asked. */
    int in = x0 >= bx && x0 < bx + bw && y0 >= by && y0 < by + bh && x1 >= bx && x1 < bx + bw && y1 >= by && y1 < by + bh;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    err = dx - dy;
    n = (dx > dy ? dx : dy) + 1;
    if (n > 400) return;
    while (n--) {
        if (in || (x0 >= bx && x0 < bx + bw && y0 >= by && y0 < by + bh)) dst[y0 * pitch + x0] = col;
        { int e2 = err * 2; if (e2 > -dy) { err -= dy; x0 += sx; } if (e2 < dx) { err += dx; y0 += sy; } }
    }
}

static void brain(u8 *dst, int pitch, int bx, int by, int bw, int bh, u32 t)
{
    static int px[BV], py[BV], pz[BV];
    int i, ay = (int)((t * 3) >> 5) & SINMASK, ax = 60;            /* turning, tipped to show the top */
    int cx = bx + bw / 2, cy = by + bh / 2, scale = bh * 256 / 136;  /* no perspective: no dividing */
    int cy_ = COS(ay), sy_ = SIN(ay), cx_ = COS(ax), sx_ = SIN(ax);
    if (!s_built) build();
    for (i = 0; i < s_nv; i++) {
        int x = s_vx[i], y = s_vy[i], z = s_vz[i], x1, z1, y2, z2;
        x1 = (x * cy_ - z * sy_) >> 12;
        z1 = (x * sy_ + z * cy_) >> 12;
        y2 = (y * cx_ - z1 * sx_) >> 12;
        z2 = (y * sx_ + z1 * cx_) >> 12;
        px[i] = cx + ((x1 * scale) >> 8);
        py[i] = cy + ((y2 * scale) >> 8);
        pz[i] = z2;
    }
    for (i = 0; i < s_ne; i++) {
        int a = s_e0[i], b = s_e1[i], lvl = (PAL_HUD_N - 1) - ((pz[a] + pz[b]) / 2 + 60) * (PAL_HUD_N - 1) / 120;
        if (lvl < 0) lvl = 0;
        if (lvl > PAL_HUD_N - 1) lvl = PAL_HUD_N - 1;
        line(dst, pitch, px[a], py[a], px[b], py[b], (u8)(PAL_HUD + lvl), bx, by, bw, bh);
    }
}

/* ---- its command line ------------------------------------------------- */
static u16  s_in[IN_MAX + 1];            /* characters, wide ones too       */
static int  s_in_len;
static u16  (*s_log)[HUD_LINE + 1];      /* LOG_N lines, from the heap; \1 marks a key */
static u32  s_log_n;                     /* lines ever ended                */
static u16  s_cur[HUD_LINE + 1];
static int  s_cur_len;

static void out_line(void)
{
    u16 *d;
    if (!s_log) s_log = (u16 (*)[HUD_LINE + 1])halloc(LOG_N * (HUD_LINE + 1) * sizeof(u16));
    d = s_log[s_log_n % LOG_N];
    int i;
    for (i = 0; i < s_cur_len; i++) d[i] = s_cur[i];
    d[i] = 0;
    s_log_n++;
    s_cur_len = 0;
    s_back = 0;
    s_ver++;
}

/* What a command prints, while it runs from here (see term_tap).  Lines
 * are kept whole, and broken to the window's width when drawn. */
static void out_char(int c)
{
    if (c == '\r') return;
    if (c == '\n') { out_line(); return; }
    if (c == '\t') c = ' ';
    if (s_cur_len >= HUD_LINE) out_line();
    s_cur[s_cur_len++] = (u16)c;
}

/* A line broken at spaces into pieces of at most w cells (the \1 marks
 * take none): where each begins and how long it is.  Returns how many. */
#define PIECES 8
static int wrap(const u16 *t, int w, int *at, int *len)
{
    int n = 0, i = 0, L = 0;
    while (t[L]) L++;
    if (!L) { at[0] = 0; len[0] = 0; return 1; }
    while (i < L && n < PIECES) {
        int e = i, vis = 0, sp = -1;
        while (e < L && (vis < w || t[e] == 1)) {
            if (t[e] != 1) { if (t[e] == ' ') sp = e; vis++; }
            e++;
        }
        at[n] = i;
        if (e >= L) { len[n++] = L - i; break; }
        if (t[e] == ' ') { len[n++] = e - i; i = e + 1; }
        else if (sp > i) { len[n++] = sp - i; i = sp + 1; }
        else { len[n++] = e - i; i = e; }
    }
    return n;
}

/* How many lines the log takes at w cells, from line `from` on. */
static int log_lines(int w, u32 from)
{
    int at[PIECES], len[PIECES], n = 0;
    u32 first = s_log_n > LOG_N ? s_log_n - LOG_N : 0, i;
    if (from < first) from = first;
    for (i = from; i < s_log_n; i++) n += wrap(s_log[i % LOG_N], w, at, len);
    return n;
}

static void say(const char *t)
{
    int c;
    while ((c = ch_next(&t)) != 0) out_char(c);
    out_char('\n');
}

static void run(void)
{
    char word[16], line[IN_MAX * 4 + 1];
    int i, k = 0, n = 0, screen = 0;
    s_in[s_in_len] = 0;
    for (i = 0; i < s_in_len; i++) n += ch_put(line + n, s_in[i]);
    line[n] = 0;
    for (i = 0; s_in[i] == ' '; i++) { }
    while (s_in[i] && s_in[i] != ' ' && k < (int)sizeof word - 1) word[k++] = s_in[i] < 0x80 ? (char)s_in[i] : '?', i++;
    word[k] = 0;
    if (!k) return;
    screen = app_exists(word) || (word[0] == 'w' && word[1] == 'i' && word[2] == 'z' && word[3] == 'a' &&
                                  word[4] == 'r' && word[5] == 'd' && !word[6]);
    out_char('>'); out_char(' ');
    for (i = 0; s_in[i]; i++) out_char(s_in[i]);
    out_char('\n');
    if (screen && app_active()) {
        say("Not while an app is open.");
    } else if (screen) {
        s_keys = 0;                          /* it takes the screen, and the keys */
        s_in_len = 0;
        shell_submit(line);
        return;
    } else {
        int was = term_muted();
        term_tap(out_char);
        term_mute(1);
        s_running = 1;
        shell_submit(line);
        s_running = 0;
        term_mute(was);
        term_tap(0);
        if (s_cur_len) out_line();
        s_back = 0;
    }
    s_in_len = 0;
}

int hud_takes_keys(void) { return s_on && s_keys && !s_running; }

void hud_key(int ev)
{
    int sc = KEV_SCAN(ev), c;
    if (sc == SC_ESC) { s_in_len = 0; s_back = 0; s_ver++; return; }   /* the line wiped; the keys stay here */
    if (ev & KEV_CTRL) {                  /* the music's keys: Ctrl with space, S, the arrows; the bar shows them */
        if (sc == SC_SPACE) { player_key(PLAYER_PAUSE, 0); return; }
        if (sc == 0x1F) { player_key(PLAYER_STOP, 0); return; }
        if (sc == SC_UP || sc == SC_DOWN) {
            int v = audio_volume(sc == SC_UP ? 1 : -1);
            if (!s_bar_rows) { char t[24]; fmt_str(t, sizeof t, "Volume %d%%.", v); say(t); }
            return;
        }
        if (sc == SC_LEFT || sc == SC_RIGHT) {
            int fwd = sc == SC_RIGHT;
            if (ev & KEV_SHIFT) player_key(PLAYER_SEEK, fwd ? 10000 : -10000);
            else player_key(fwd ? PLAYER_NEXT : PLAYER_PREV, 0);   /* back: the start first, then the one before */
            return;
        }
        return;                           /* no other Ctrl key types anything */
    }
    s_ver++;
    if ((ev & KEV_EXT) && (sc == SC_PGUP || sc == SC_PGDN || sc == SC_UP || sc == SC_DOWN)) {
        int most = log_lines(XD - 2, 0) - OUT_N, by = sc == SC_UP || sc == SC_DOWN ? 1 : OUT_N - 1;
        s_back += sc == SC_PGUP || sc == SC_UP ? by : -by;
        if (s_back > most) s_back = most;
        if (s_back < 0) s_back = 0;
        return;
    }
    if (sc == SC_ENTER) {
        if (keymap_settle())
            for (c = keymap_more(); c; c = keymap_more()) if (s_in_len < IN_MAX) s_in[s_in_len++] = (u16)c;
        run();
        return;
    }
    if (sc == SC_BKSP) { if (s_in_len) s_in_len--; return; }
    for (c = keymap_char(ev); c; c = keymap_more())
        if (c >= 32 && c != 127 && s_in_len < IN_MAX) s_in[s_in_len++] = (u16)c;
}

/* ---- drawing ----------------------------------------------------------- */
static void cell(u8 *dst, int cx, int cy, int c, u8 fg)
{
    term_overlay_cell(dst, s_px + cx * s_cw, s_py + cy * s_ch, c, fg, WIN_PAPER);
}

static void text_n(u8 *dst, int cx, int cy, const char *t, int n, u8 fg, int key)
{
    const char *p = t;
    int c;
    while (n-- && cx < s_clip && (c = ch_next(&p)) != 0) {
        if (c == 1) { key = !key; continue; }            /* a key: green */
        cell(dst, cx++, cy, c, key ? C_KEY : fg);
    }
}

/* The same for a line of the log, which holds characters, not bytes. */
static void text_w(u8 *dst, int cx, int cy, const u16 *t, int n, u8 fg, int key)
{
    u16 chs[HUD_LINE] = { 0 }, order[HUD_LINE];
    u8 col[HUD_LINE];
    int k = 0, v;
    for (; *t && n-- && k < (int)(sizeof chs / sizeof *chs); t++) {
        if (*t == 1) { key = !key; continue; }
        chs[k] = *t; col[k++] = key ? C_KEY : fg;
    }
    if (!bidi_order(chs, k, order)) for (v = 0; v < k; v++) order[v] = (u16)v;
    for (v = 0; v < k && cx < s_clip; v++) {             /* Hebrew: right to left */
        int i = order[v] & ~BIDI_MIRROR;
        cell(dst, cx++, cy, (order[v] & BIDI_MIRROR) ? bidi_mirror(chs[i]) : chs[i], col[i]);
    }
}

static void text(u8 *dst, int cx, int cy, const char *t, u8 fg)
{
    text_n(dst, cx, cy, t, -1, fg, 0);
}

static void toggle(void)
{
    /* Only the command line's colour changes (it has the keys, or not): its
     * row is drawn again, not the whole HUD, which on the laptop made the
     * first frame of the roll the longest. */
    s_pver++;
    if (!s_on || s_closing) {
        if (!s_on) s_roll = 0;
        s_on = 1; s_closing = 0; s_keys = 1; s_batt_at = 0;
        if (!s_log_n) {
            say("Commands, as at here>.");
            say("\1esc\1 wipes the line, \1ctrl-shift-f10\1 closes it.");
        }
    } else {
        if (s_back) s_ver++;                             /* scrolled back: the words move */
        s_closing = 1; s_keys = 0; s_back = 0;           /* it rolls up, then is gone */
        serial_printf("[hud] 'Thunking %u%%, 'Membering: %u%%, battery %d; it took %u us a frame, the text %u, sending %u; %u frames a second\n",
                      (u32)s_cpu, (u32)s_mem, s_batt, g_cpu_mhz ? s_cost / g_cpu_mhz : 0, perf_us(1), perf_us(2), perf_fps());
    }
}

int hud_shown(void) { return s_on && !s_closing; }

/* The buttons, the line of the track, and its time, on row s_hh: a CD's
 * track number by the time, a file's name before the line (or in its
 * place, when how long it is is not known; a "~" before a length guessed:
 * an mp3 that does not count its frames). */
static void bar(u8 *dst)
{
    int y = s_py + s_hh * s_ch, mid = y + s_ch / 2, h = s_ch / 2 | 1, x, i, w, lx, rx, done;
    char t[32];
    u32 p = s_pn.pos_ms / 1000, l = s_pn.len_ms / 1000;
    u8 on = PAL_ON, dim = C_GREY;
    /* |<  : a bar and a triangle pointing left */
    x = s_px + 2 * s_cw;
    term_overlay_fill(dst, x, mid - h / 2, 2, h, on);
    for (i = 0; i <= h / 2; i++) term_overlay_fill(dst, x + 3 + i, mid - i, 1, 2 * i + 1, on);
    /* > or || : play on, or pause */
    x = s_px + 5 * s_cw;
    if (s_pn.state != 1) for (i = 0; i <= h / 2; i++) term_overlay_fill(dst, x + h / 2 - i, mid - i, 1, 2 * i + 1, on);
    else { term_overlay_fill(dst, x, mid - h / 2, 2, h, on); term_overlay_fill(dst, x + 4, mid - h / 2, 2, h, on); }
    /* >| */
    x = s_px + 8 * s_cw;
    for (i = 0; i <= h / 2; i++) term_overlay_fill(dst, x + h / 2 - i, mid - i, 1, 2 * i + 1, on);
    term_overlay_fill(dst, x + h / 2 + 2, mid - h / 2, 2, h, on);
    /* the time, at the right: the track, how far, how long */
    if (s_stopped && s_pn.kind == 2) fmt_str(t, sizeof t, "stopped");
    else if (s_stopped) fmt_str(t, sizeof t, "%02u  stopped", s_pn.track);
    else if (s_pn.kind == 2 && !l) fmt_str(t, sizeof t, "%u:%02u", p / 60, p % 60);
    else if (s_pn.kind == 2) fmt_str(t, sizeof t, "%u:%02u / %s%u:%02u", p / 60, p % 60, s_pn.about ? "~" : "", l / 60, l % 60);
    else fmt_str(t, sizeof t, "%02u  %u:%02u / %u:%02u", s_pn.track, p / 60, p % 60, l / 60, l % 60);
    w = (int)strlen8(t);
    text(dst, s_hw - 2 - w, s_hh, t, C_BRIGHT);
#ifdef FLOPOS_TEST
    {   /* test builds: the time as shown, on the wire when it changes (test/audiotest/postest.py) */
        static char was[32];
        int k = 0;
        while (t[k] && t[k] == was[k]) k++;
        if (t[k] != was[k]) { serial_printf("[bar] %s\n", t); fmt_str(was, sizeof was, "%s", t); }
    }
#endif
    /* the volume, before it: a small bar and its percent */
    {
        int v = audio_volume(0), vx = s_px + (s_hw - 2 - w - 11) * s_cw, vw = 5 * s_cw;
        int sx = vx - 2 * s_cw, q = h / 4 + 1;
        char pc[8];
        /* a loudspeaker: the box, the cone opening right, and a wave if it sounds */
        term_overlay_fill(dst, sx, mid - q / 2 - 1, 3, q + 2, on);
        for (i = 0; i <= h / 2; i++) term_overlay_fill(dst, sx + 3 + i, mid - q / 2 - 1 - i * (h / 2 - q / 2) / (h / 2 ? h / 2 : 1), 1,
                                                       q + 2 + 2 * (i * (h / 2 - q / 2) / (h / 2 ? h / 2 : 1)), on);
        if (v) term_overlay_fill(dst, sx + 3 + h / 2 + 2, mid - q / 2, 1, q + 1, on);
        term_overlay_fill(dst, vx, mid - 2, vw, 4, dim);
        term_overlay_fill(dst, vx, mid - 2, vw * v / 100, 4, on);
        fmt_str(pc, sizeof pc, "%d%%", v);
        text(dst, s_hw - 2 - w - 5, s_hh, pc, C_TEXT);
        w += 14;
    }
    /* the line between */
    lx = s_px + 12 * s_cw; rx = s_px + (s_hw - 4 - w) * s_cw;
    if (s_pn.kind == 2) {                /* the file's name first */
        int room = s_hw - 4 - w - 12, k = 0, c;
        const char *q = s_pn.name;
        if (l) room = room / 3 < 24 ? room / 3 : 24;
        while (k < room && (c = ch_next(&q)) != 0) k++;
        text_n(dst, 12, s_hh, s_pn.name, k, C_TEXT, 0);
        if (!l) return;
        lx = s_px + (12 + k + 2) * s_cw;
    }
    if (rx - lx < 8) return;
    done = s_pn.len_ms ? (int)((u32)(rx - lx) * (s_pn.pos_ms / 1000) / (s_pn.len_ms / 1000 + 1)) : 0;   /* seconds: hundreds of hours fit */
    term_overlay_fill(dst, lx, mid - 1, rx - lx, 2, dim);
    term_overlay_fill(dst, lx, mid - 1, done, 2, on);
    term_overlay_fill(dst, lx + done - 1, mid - 3, 3, 6, C_BRIGHT);
}

/* The music's row on its own, when only its time or a button changed:
 * paper between the frame's sides, and the bar again. */
static void bar_row(u8 *dst)
{
    term_overlay_fill(dst, s_px + s_cw, s_py + s_hh * s_ch, (s_hw - 2) * s_cw, s_ch, WIN_PAPER);
    s_clip = s_hw - 1;
    bar(dst);
}

/* The meters: the sound's bars are drawn at hud_frame's pace, in rows 1
 * to 3; under them the battery, the processor and the memory (columns
 * XD + 2 to XD + 16), and the brain to their right. */
#define METERS_X (XD + 1)                /* the meters' words, cleared in one */
#define METERS_W 17
static void meters(u8 *dst);
static void prompt(u8 *dst);

/* The frame and the words, into dst: drawn again only when one of them
 * changes, into a strip of its own (see hud_frame).  Paper first, all of
 * it at once; then only the cells that are not blank. */
static void paint(u8 *dst)
{
    int x, y;

    term_overlay_fill(dst, s_px, s_py, s_hw * s_cw, (s_hh + s_bar_rows) * s_ch, WIN_PAPER);
    /* The frame: round the whole, a divider before the meters, and on the
     * left a rule above the command line. */
    for (y = 0; y < s_hh; y++)
        for (x = 0; x < s_hw; x++) {
            int top = y == 0, bot = y == s_hh - 1, lft = x == 0, rgt = x == s_hw - 1, mid = x == XD;
            int rule = y == s_hh - 3 && x < XD;
            int up = !top && (lft || rgt || mid), down = (!bot || (s_bar_rows && !mid)) && (lft || rgt || mid);
            int l = (top || bot || rule) && !lft, r = (top || bot || rule) && !rgt && !(rule && mid);
            if (rule && mid) l = 1;
            if (rule && lft) { r = 1; up = down = 1; }
            if (up || down || l || r)
                cell(dst, x, y, CH_FRAME | (up ? FR_UP : 0) | (down ? FR_DOWN : 0) | (l ? FR_LEFT : 0) | (r ? FR_RIGHT : 0), C_GREY);
        }
    if (s_bar_rows) {                     /* the bar's row, and the foot of the frame under it */
        for (x = 0; x < s_hw; x++) {
            int lft = x == 0, rgt = x == s_hw - 1;
            if (lft || rgt) cell(dst, x, s_hh, CH_FRAME | FR_UP | FR_DOWN, C_GREY);
            cell(dst, x, s_hh + 1, CH_FRAME | FR_UP * (lft || rgt) | (lft ? 0 : FR_LEFT) | (rgt ? 0 : FR_RIGHT), C_GREY);
        }
        s_clip = s_hw - 1;
        bar(dst);
    }
    s_clip = s_hw - 1;
    text(dst, 2, 0, " HUD ", C_DIM);
    meters(dst);

    /* What commands said, and the line being typed, on the left. */
    s_clip = XD - 1;
    {
        int at[PIECES], len[PIECES], row = OUT_N - 1, skip = s_back, n, j, m, key;
        u32 first = s_log_n > LOG_N ? s_log_n - LOG_N : 0, i = s_log_n;
        while (s_log && i > first && row >= 0) {
            const u16 *t = s_log[--i % LOG_N];
            n = wrap(t, XD - 2, at, len);
            for (j = n - 1; j >= 0 && row >= 0; j--) {
                if (skip) { skip--; continue; }
                for (m = 0, key = 0; m < at[j]; m++) key ^= t[m] == 1;   /* green carried on */
                text_w(dst, 1, 1 + row, t + at[j], len[j], C_TEXT, key);
                row--;
            }
        }
    }
    if (s_back) text(dst, XD - 16, s_hh - 3, " \1pgup\1 \1pgdn\1 ", C_DIM);
    prompt(dst);
}

/* The line being typed, on the row above the bottom edge, left of the
 * divider: nothing else is drawn there (paint's paper is under it). */
static void prompt(u8 *dst)
{
    int sl = s_in_len > IN_W ? s_in_len - IN_W : 0;   /* a line longer than its room slides left, keeping its end in sight */
    s_clip = XD - 1;
    cell(dst, 1, s_hh - 2, '>', s_keys ? C_ACCENT : C_DIM);
    text_w(dst, 3, s_hh - 2, s_in + sl, s_in_len - sl, s_keys ? C_BRIGHT : C_DIM, 0);
}

/* Its row on its own, when only the line's colour changed. */
static void prompt_row(u8 *dst)
{
    term_overlay_fill(dst, s_cw, (s_hh - 2) * s_ch, (XD - 1) * s_cw, s_ch, WIN_PAPER);
    prompt(dst);
}

static void meters(u8 *dst)
{
    int px = XD + 2;
    char v[24];
    s_clip = s_hw - 1;
    if (s_batt >= 0) {
        fmt_str(v, sizeof v, "battery %u%%", (u32)s_batt);
        text(dst, px, 5, v, C_BRIGHT);
        text(dst, px, 6, s_charging ? "charging" : s_ac == 1 ? "on the mains" : s_ac == 0 ? "on battery" : "", C_DIM);
    } else {
        text(dst, px, 5, "no battery", C_DIM);
        text(dst, px, 6, "reading", C_DIM);
    }
    /* Terminal green, the figures in cyan: fixed colours, not the mood's. */
    text(dst, px, 8, "'Thunking", PAL_ON);
    fmt_str(v, sizeof v, "%u%%", (u32)s_cpu); text(dst, px + 15 - strlen8(v), 8, v, PAL_CYAN);
    text(dst, px, 9, "'Membering:", PAL_ON);
    fmt_str(v, sizeof v, "%u%%", (u32)s_mem); text(dst, px + 15 - strlen8(v), 9, v, PAL_CYAN);
}

static void hud_draw(u8 *dst, u32 t)
{
    static u8 *strip;                        /* all of it, as last drawn    */
    static u32 painted, tpainted, bpainted, ppainted, moved_at;
    int vw = vga_width(), vh = vga_height(), pitch = term_pitch(), k, all, y, fresh;
    int had = s_covers, covers, kept, w4;
    u32 c0;

    s_drawn = 0;
    s_covers = 0;
    s_nr = 0;
    if (g_hud_toggle) { g_hud_toggle = 0; toggle(); }
    if (!s_on) return;
    c0 = g_cpu_mhz ? tsc32() : 0;
    term_cell_size(&s_cw, &s_ch);
    {
        int hw = vw / s_cw, hh = HUD_H;
        if (hw > MAXW) hw = MAXW;
        if (hh * s_ch > vh / 2) hh = vh / 2 / s_ch;          /* the small screen: half of it */
        if (hw != s_hw || hh != s_hh) { s_hw = hw; s_hh = hh; s_ver++; }
    }
    {   /* the music's bar: once, the keys for it said in the HUD's own words */
        static int told;
        int was = s_bar_rows;
        bar_look();
        if (s_bar_rows && !told) { told = 1; say("Music: \1ctrl\1 and \1space\1 pause, \1s\1 stop, \1left right\1 tracks,");
            say("\1ctrl-shift left right\1 10 s, \1ctrl up down\1 volume."); }
        if (was && !s_bar_rows) term_refresh();   /* what it uncovers, drawn again */
    }
    all = (s_hh + s_bar_rows) * s_ch;
    s_px = 0; s_py = 0;
    if (s_roll > all) s_roll = all;

    /* Rolling down or up, by the clock: all of it in ROLL_MS however slow
     * the frames come (a busy machine draws fewer of them; the roll is
     * not slower for it, only coarser). */
    {
        static u32 last;
        u32 now = ms_now(), dt = now - last;
        int step;
        if (!last) dt = 16;                   /* the first frame of a roll */
        if (dt > ROLL_MS) dt = ROLL_MS;
        last = now;
        step = (int)((u32)all * dt / ROLL_MS) + 1;
        if (s_closing) {
            s_roll -= step;
            term_refresh();                   /* what it uncovers, drawn again */
            if (s_roll <= 0) { s_on = 0; s_closing = 0; s_roll = 0; last = 0; return; }
        } else if (s_roll < all) {
            s_roll += step;
            if (s_roll > all) s_roll = all;
        } else last = 0;
    }

    measure();
    if (!s_batt_at || ms_now() - s_batt_at > 30000) { s_batt_at = ms_now() | 1; battery(); s_tver++; }
    colours();

    /* Is it still on the screen as it was put there last frame?  Over a
     * window that covers the screen nothing is drawn under it but what
     * the window changed (term_cover, term_dirty_peek); if anything else
     * put a whole screen up over it, the frame's top line is not there. */
    if (!strip) strip = (u8 *)halloc((u32)pitch * (u32)((HUD_H + 2) * 16 + 16));
    w4 = ((s_hw * s_cw) + 3) & ~3;
    covers = term_win_covers();
    s_full = s_roll < all || had != s_roll || g_frame_fx != 0;
    kept = 0;
    if (covers && !s_full) {
        const u32 *a = (const u32 *)(dst + (s_ch - 1) / 2 * pitch), *b = (const u32 *)(strip + (s_ch - 1) / 2 * pitch);
        for (kept = 1, k = 0; k < w4 / 4 && kept; k++) kept = a[k] == b[k];
        if (!kept) s_full = 1;
    }

    /* Everything is drawn into a strip of its own, and copied to the screen.
     * The words only when they change; the music's row and the meters'
     * numbers when they do; the bars and the brain thirty times a second.
     * What changed is marked, and only that goes onto the screen. */
    fresh = 0;
    if (painted != s_ver) {
        paint(strip); painted = s_ver; tpainted = s_tver; bpainted = s_bver; ppainted = s_pver; fresh = 1;
        mark(0, 0, s_hw * s_cw, all);
    }
    if (ppainted != s_pver) {
        ppainted = s_pver;
        prompt_row(strip); mark(s_cw, (s_hh - 2) * s_ch, XD * s_cw, (s_hh - 1) * s_ch);
    }
    if (bpainted != s_bver) {
        bpainted = s_bver;
        if (s_bar_rows) { bar_row(strip); mark(s_cw, s_hh * s_ch, (s_hw - 1) * s_cw, (s_hh + 1) * s_ch); }
    }
    if (tpainted != s_tver) {
        tpainted = s_tver;
        term_overlay_fill(strip, METERS_X * s_cw, 5 * s_ch, METERS_W * s_cw, 5 * s_ch, WIN_PAPER);
        meters(strip);
        mark(METERS_X * s_cw, 5 * s_ch, (METERS_X + METERS_W) * s_cw, 10 * s_ch);
    }
    if (fresh || ms_now() - moved_at >= 33) {
        int bx = (XD + 2) * s_cw, by = s_ch, bw = (PANEL_W - 3) * s_cw, bh = 3 * s_ch, each = bw / BARS;
        moved_at = ms_now();
        mark(XD * s_cw, s_ch, s_hw * s_cw, s_hh * s_ch);         /* the panel, below its top edge */
        bars();
        term_overlay_fill(strip, bx, by, bw, bh, WIN_PAPER);
        for (k = 0; k < BARS; k++) {
            int h = s_bar[k] * bh / 12;
            if (h < 1) h = 1;
            term_overlay_fill(strip, bx + k * each + 1, by + bh - h, each - 2, h, PAL_ON);
        }
        bx = (s_hw - 10) * s_cw; by = 5 * s_ch;               /* the brain */
        term_overlay_fill(strip, bx, by, 8 * s_cw, 6 * s_ch, WIN_PAPER);
        brain(strip, pitch, bx, by, 8 * s_cw, 6 * s_ch, t);
        if (s_seen_n) {
            /* Under 'Membering, joined into the HUD's own frame: a rule
             * from the divider to the right edge with whose it is let into
             * it, and below, black down to the bottom edge, the processor's
             * last steps, a tick apart, one a line. */
            char ins[40], v[16];
            const char *q;
            u32 eip;
            const Look *lk = &s_look[(s_seen_n - 1) % LOOKS];   /* the latest: the real last step */
            eip = lk->eip;
            int x0 = XD, x1 = s_hw - 1, y0 = 11, x, w = x1 - x0 - 1;
            for (x = x0; x <= x1; x++)
                term_overlay_cell(strip, x * s_cw, y0 * s_ch,
                                  CH_FRAME | FR_LEFT * (x > x0) | FR_RIGHT * (x < x1) | (x == x0 || x == x1 ? FR_UP | FR_DOWN : 0),
                                  C_GREY, WIN_PAPER);
            {                                    /* whose, and how old the look is: honestly */
                char t[64], fn[32];
                u32 age = ms_now() - lk->ms;
                char tail[24];
                int room0 = ((x1 - x0 - 2) * s_cw - 4) / 6, keep;
                fmt_str(tail, sizeof tail, ", replay %u ms", age);
                if (lk->who[0] == 'k' && sym_of(eip, fn, sizeof fn))   /* the kernel: which function of it */
                    fmt_str(t, sizeof t, "kernel: %s", fn);
                else fmt_str(t, sizeof t, "%s", lk->who);
                keep = room0 - (int)strlen8(tail);  /* the name gives way; the replay never does */
                if (keep < 0) keep = 0;
                if ((int)strlen8(t) > keep) t[keep] = 0;
                fmt_str(t + strlen8(t), sizeof t - strlen8(t), "%s", tail);
                /* In the same small letters as the lines: it all fits. */
                int tx = (x0 + 1) * s_cw + 2, n = 0, room = ((x1 - x0 - 2) * s_cw - 4) / 6;
                for (q = t; q[n] && n < room; n++) { }
                term_overlay_fill(strip, tx - 2, y0 * s_ch, n * 6 + 3, s_ch, WIN_PAPER);
                for (x = 0; x < n; x++) term_overlay_tiny(strip, tx + 6 * x, y0 * s_ch + (s_ch - 8) / 2, t[x], PAL_CYAN);   /* apart from the red addresses */
            }
            /* In the large face at one pixel a pixel, so a whole
             * instruction fits a line and several lines fit. */
            {
                int bx = (x0 + 1) * s_cw + 2, by = (y0 + 1) * s_ch;
                int bw = w * s_cw - 3, bh = (s_hh - 1 - y0 - 1) * s_ch, cols = bw / 6, line;
                term_overlay_fill(strip, (x0 + 1) * s_cw, (y0 + 1) * s_ch, w * s_cw, (s_hh - 1 - y0 - 1) * s_ch, 0);
                /* The last steps, one a line: the newest (>) at the top,
                 * each line below a tick older. */
                int lines = bh / 9, have = s_seen_n < LOOKS ? (int)s_seen_n : LOOKS;
                if (lines > have) lines = have;
                for (line = 0; line < lines; line++) {
                    const Look *lx = &s_look[(s_seen_n - 1 - (u32)line) % LOOKS];
                    /* The newest bright, each older one dimmer; at the right,
                     * the bytes the processor read for it, in dark blue. */
                    static const u8 fa[4] = { PAL_RED, PAL_EMBER, PAL_FADE, PAL_FADE + 1 };
                    static const u8 fi[4] = { PAL_ON, PAL_FADE + 2, PAL_FADE + 3, PAL_GREEN_D };
                    u8 ca = fa[line < 3 ? line : 3], ci = fi[line < 3 ? line : 3];
                    char hx[40];
                    int n, k, at;
                    fmt_str(v, sizeof v, "%07x", lx->eip);
                    n = disasm(lx->code, lx->eip, ins, cols - 9 > 39 ? 39 : cols - 9);
                    if (!line) term_overlay_tiny(strip, bx, by, '>', PAL_ON);
                    for (x = 1, q = v; *q; q++) term_overlay_tiny(strip, bx + 6 * x++, by + 9 * line, *q, ca);
                    for (x++, q = ins; *q && x < cols; q++) term_overlay_tiny(strip, bx + 6 * x++, by + 9 * line, *q, ci);
                    for (k = 0, at = 0; k < n && k < 15; k++, at += 2) fmt_str(hx + at, sizeof hx - (u32)at, "%02x", lx->code[k]);
                    hx[at] = 0;
                    if (x + 1 + at > cols) at = 0;     /* all of its bytes, or none: never a piece */
                    hx[at] = 0;
                    for (k = 0; k < at; k++) term_overlay_tiny(strip, bx + 6 * (cols - at + k), by + 9 * line, hx[k], PAL_BLUE);
                }
            }
        }
    }

    /* To the screen.  Rolling, or not where it was left: all of it, its
     * bottom edge s_roll down.  Over the moving background, which is drawn
     * under it every frame, all of it too, in memory; but only what
     * changed goes to the card (hud_rect).  Over a window, only what
     * changed, and the rows the window drew again under it. */
    {
        static int caret_was = -1;
        int caret = s_keys && ((t >> 9) & 1), from = all - s_roll, cx = (3 + (s_in_len > IN_W ? IN_W : s_in_len)) * s_cw, i, ty0, ty1;
        if (caret != caret_was) mark(cx, (s_hh - 1) * s_ch - 3, cx + s_cw, (s_hh - 1) * s_ch - 1);
        caret_was = caret;
        if (s_full || !covers) {
            for (y = 0; y < s_roll; y++)
                memcpy32(dst + y * pitch, strip + (from + y) * pitch, (u32)w4 / 4);
        } else {
            if (term_dirty_peek(&ty0, &ty1) && ty0 < s_roll)
                for (y = ty0; y <= ty1 && y < s_roll; y++) memcpy32(dst + y * pitch, strip + y * pitch, (u32)w4 / 4);
            for (i = 0; i < s_nr; i++) {
                int x0 = s_r[i][0] & ~3, n = ((s_r[i][2] + 3) & ~3) - x0;
                for (y = s_r[i][1]; y < s_r[i][3] && y < s_roll; y++)
                    memcpy32(dst + y * pitch + x0, strip + y * pitch + x0, (u32)n / 4);
            }
        }
        /* The caret, on the screen only. */
        if (caret && s_roll == all)
            term_overlay_fill(dst, cx, (s_hh - 1) * s_ch - 3, s_cw - 1, 2, C_ACCENT);
        if (s_roll == all) s_covers = all;
    }
    s_drawn = 1;
    if (g_cpu_mhz) s_cost = s_cost - (s_cost >> 3) + ((tsc32() - c0) >> 3);
}

/* The rectangles it changed on the screen, one by one, for sending to the
 * card: 0 when there are no more. */
int hud_rect(int i, int *x0, int *y0, int *x1, int *y1)
{
    if (!s_drawn) return 0;
    if (s_full) {
        if (i) return 0;
        *x0 = 0; *y0 = 0; *x1 = s_hw * s_cw - 1; *y1 = s_roll - 1;
        return 1;
    }
    if (i >= s_nr) return 0;
    *x0 = s_r[i][0]; *y0 = s_r[i][1]; *x1 = s_r[i][2] - 1; *y1 = (s_r[i][3] < s_roll ? s_r[i][3] : s_roll) - 1;
    return 1;
}

/* How far down it covers the screen, in pixel rows, while all the way
 * down: nothing under that is seen.  0 while rolling or put away. */
int hud_cover(void) { return s_covers; }

void hud_frame(u8 *dst, u32 t)
{
    g_hud_busy++;                        /* the clock looks away meanwhile */
#if defined(FLOPOS_TEST) && !defined(FLOPOS_AB)
    if (s_on) prof_report();
#endif
    hud_draw(dst, t);
    term_cover(s_covers);                /* the terminal leaves alone what is under it */
    g_hud_busy--;
}
