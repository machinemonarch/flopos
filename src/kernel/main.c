/* ===========================================================================
 * main.c -- FLOPOS comes up here.
 *
 * Bring the machine up, then one loop forever: drain the keyboard into the
 * line editor, paint the room, paint the terminal over it, show the frame.
 *
 * There is no idle path on purpose.  The background is always moving, so
 * every frame is a new frame, and the loop runs as fast as the retrace
 * will let it.
 * ===========================================================================
 */
#include "flopos.h"
#include "io.h"

static int s_input_col;

/* ---- where the time goes -------------------------------------------------
 * Guessing at frame cost from a desk is worthless; the only machine whose
 * answer matters is the Toshiba.  So each phase is timed with the cycle
 * counter and kept as a rolling average, and `speed` reads it back out.
 * On a CPU with no TSC these stay zero and the command says so.
 */
#define PERF_ROOM 0
#define PERF_TEXT 1
#define PERF_BLIT 2
#define PERF_WAIT 3
#define PERF_N    4

static u32 s_perf[PERF_N];               /* rolling average, in cycles     */
static u32 s_fps, s_frames, s_fps_at;

/* The perf counters' clock: the cycle counter where there is one, and a
 * steady zero where there is not, so a 486 times everything as free
 * rather than faulting on an instruction it has never heard of. */
static u32 perf_clock(void)
{
    return g_has_tsc ? tsc32() : 0;
}

static void perf_add(int phase, u32 cycles)
{
    /* A cheap exponential average: seven parts old, one part new. */
    s_perf[phase] = s_perf[phase] - (s_perf[phase] >> 3) + (cycles >> 3);
#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
    {   /* test builds: the average of 256 frames on the wire, for before and after */
        static u32 sum[PERF_N], n;            /* a 256th of each: the sum is the average, and never wraps */
        sum[phase] += cycles >> 8;
        if (phase == PERF_BLIT && ++n == 256) {
            serial_printf("[frame] 256 frames, cycles each: background %u, text %u, to the card %u\n",
                          sum[PERF_ROOM], sum[PERF_TEXT], sum[PERF_BLIT]);
            sum[PERF_ROOM] = sum[PERF_TEXT] = sum[PERF_BLIT] = sum[PERF_WAIT] = n = 0;
        }
    }
#endif
}

u32 perf_us(int phase)
{
    if (phase < 0 || phase >= PERF_N || !g_cpu_mhz) return 0;
    return s_perf[phase] / g_cpu_mhz;
}

u32 perf_fps(void) { return s_fps; }

/* Where the shell's prompt ended and the typed line begins.  Recorded
 * after every prompt so the editor always writes to the right column. */
static void after_prompt(void)
{
    s_input_col = term_cursor_col();
}

/* How often the screen is actually pushed to the card.  At 320x200 that
 * is 64000 bytes and may as well be every time round; at 800x600 it is
 * 480000, and thirty times a second is as smooth as anybody can see while
 * leaving the loop free to look at the network and the serial line in
 * between. */
static u32 s_last_frame;
static int s_pumping;                    /* a menu has the keyboard        */

/* At 800x600 a frame every 33 ms, on a steady beat: one drawn late does
 * not push all the later ones back with it. */
static int frame_due(void)
{
    u32 every = vga_is_big() ? 33 : 0, now = ms_now();
    if (now - s_last_frame < every) return 0;
    s_last_frame += every;
    if (now - s_last_frame >= every) s_last_frame = now;    /* far behind: start over */
    return 1;
}

/* What was typed only reaches the terminal's history when a frame draws
 * it, and a line can now arrive and finish between two frames -- all at
 * once down the serial line, or from anybody typing faster than thirty
 * keys a second.  So the line is written in one last time before the
 * newline commits it, or the history keeps a prompt with nothing after. */
static void commit_line(void)
{
    term_input_line(s_input_col, line_text(), line_caret(), C_TEXT);
    term_newline();
}

/* Ctrl+C: what was typed stays on the screen, marked ^C, and is not done
 * or kept in the history; a fresh prompt follows. */
static void drop_line(void)
{
    term_scroll_home();
    term_input_line(s_input_col, line_text(), line_caret(), C_TEXT);
    term_colour(C_DIM);
    term_print("^C");
    term_newline();
    line_reset();
    shell_prompt();
    after_prompt();
}

void (*g_frame_fx)(u8 *canvas, int w, int h, u32 t);

/* Ctrl+Shift+F5, from anywhere: the screen switched again, for the start
 * where the panel stayed black with everything running behind it.  It
 * works blind -- nothing needs to be seen to press it, and it has cured
 * every black start.  So the start does it once itself, before the gate
 * fades up, while the screen is still black (screen_start).  And once, a
 * moment after the gate has faded up, the colour table and the panel's
 * off switches are looked at again and the whole screen and its colours
 * sent again (vga_recheck). */
volatile int g_screen_again;

/* At 800x600 a frame went to the card whenever it was ready, the panel
 * part way down its own refresh: the top of the screen one picture, the
 * rest the one before, the seam somewhere else each time, and the moods'
 * colours changed part way down too.  Waited for, the refresh's gap comes
 * first, the colours go in it, and the picture after it, top down as the
 * panel draws: the two start together, so whichever is faster stays ahead
 * the whole way, and the refresh shows one picture whole, the last or the
 * new.  So long as the copy (24 ms on the laptop, wire line "ms to send
 * one") takes less than two refreshes, the next shows the new one whole. */
static u32 s_wake_check;                 /* ms_now() to look again at, or 0 */
static int s_start_again;                /* the start's own Ctrl+Shift+F5 still to come */

/* The gate has faded up: the look again a second from now, if the start
 * still has it to come. */
void screen_check_soon(void) { if (s_wake_check) s_wake_check = ms_now() + 1000; }

static void screen_again(const char *who)
{
    int was_big = vga_is_big();
    serial_printf("[vga] %s: the screen switched again\n", who);
    if (was_big) {
        if (!vga_redo_big()) term_set_face(1);   /* 800x600 would not come back: 320x200 */
    } else vga_redo_small();
    term_refresh();
}

/* The gate drawn, its colours still black: what Ctrl+Shift+F5 does, once.
 * The switch takes the panel's power down and up again in its timed steps
 * (FR04, data sheet 15-3: on this machine 29 ms a step down, 3.4 ms up),
 * and vga_go_big waits 400 ms either side of it, so the panel is lit and
 * still before the gate fades up.  Nothing can be seen flicker: every
 * colour is black throughout. */
void screen_start(void)
{
    if (!s_start_again) return;
    s_start_again = 0;
    screen_again("the start");
}

static int s_breathe_ok;                 /* the shell is up: long sums may draw frames */

static void draw_frame_body(u32 t)
{
    u32 a, b;
    int covered;

#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
    if (s_breathe_ok) hud_gap_frame(0);
#endif
    if (g_screen_again) { g_screen_again = 0; screen_again("Ctrl+Shift+F5"); }
    if (s_wake_check && (s32)(ms_now() - s_wake_check) >= 0) {
        s_wake_check = 0;
        vga_recheck();
        term_refresh();
    }
    covered = term_win_covers();

    /* Under a window that covers the whole screen nothing can be seen,
     * so nothing is drawn there; see term.c. */
    a = perf_clock();
    if (!covered) {
        if (vga_is_big()) {                 /* drawn at the big screen's own pixels */
            mood_draw_big(vga_canvas_fresh(), vga_width(), vga_height(), t);
            banana_draw_big(vga_canvas(), vga_width(), vga_height(), t);
            vga_keep_composed();
        } else {
            mood_draw(g_back, t);
            banana_draw(g_back, t);          /* over the background, always    */
            vga_compose();                   /* and blown up, if we are big    */
        }
    } else
        vga_keep_composed();
    b = perf_clock(); perf_add(PERF_ROOM, b - a); a = b;

    /* The text goes on last and at the real size, which is the whole point
     * of the bigger screen: the background can be stretched because it is
     * a gradient, and a letter cannot. */
    /* While something else has the keyboard, the line being typed is not
     * the thing being typed into, so it is not drawn. */
    if (!s_pumping) {
        int a, b;
        const char *t;
        int caret;
        if (line_pick(&a, &b)) term_input_pick(a, b);
        t = line_shown(&caret);
        term_input_line(s_input_col, t, caret, C_TEXT);
    }
    term_render(vga_canvas(), t);
    if (g_frame_fx) g_frame_fx(vga_canvas(), vga_width(), vga_height(), t);
    hud_frame(vga_canvas(), t);
    kbpick_frame(vga_canvas(), t);
    b = perf_clock(); perf_add(PERF_TEXT, b - a); a = b;

    vga_wait_retrace();
    b = perf_clock(); perf_add(PERF_WAIT, b - a); a = b;
    mood_neon(ms_now());                 /* the colours in the gap, the picture after */

    /* Over the moving background with the HUD all the way down, under the
     * HUD only what it changed goes to the card: when the card's last
     * frame came from here, and the keyboard picker was not over it then
     * or now. */
    {
        static u32 sent;                     /* vga_wholes() after the last frame from here */
        static int kb_was;
        int y0, y1, hx0, hy0, hx1, hy1, kx0, ky0, kx1, ky1, i, top = hud_cover();
        int kb = kbpick_rect(&kx0, &ky0, &kx1, &ky1);
        if (covered && vga_is_big()) {
            if (term_dirty_rows(&y0, &y1)) vga_present_rows(y0, y1);
            for (i = 0; hud_rect(i, &hx0, &hy0, &hx1, &hy1); i++) vga_present_rect(hx0, hy0, hx1, hy1);
            if (kb) vga_present_rect(kx0, ky0, kx1, ky1);
        } else if (vga_is_big() && top && !kb && !kb_was && vga_wholes() == sent) {
            (void)term_dirty_rows(&y0, &y1);
            vga_present_rows(top, vga_height() - 1);
            for (i = 0; hud_rect(i, &hx0, &hy0, &hx1, &hy1); i++) vga_present_rect(hx0, hy0, hx1, hy1);
        } else {
            (void)term_dirty_rows(&y0, &y1);
            vga_present();
        }
        kb_was = kb;
        sent = vga_wholes();
    }
    b = perf_clock(); perf_add(PERF_BLIT, b - a);

#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
    if (s_breathe_ok) hud_gap_frame(1);
#endif
    s_frames++;
    {
        u32 now = ms_now();
        if (now - s_fps_at >= 1000) {
            s_fps = s_frames * 1000 / (now - s_fps_at);
            s_frames = 0;
            s_fps_at = now;
        }
    }
}

#ifdef FLOPOS_TEST
/* `slowframes` (test builds): the laptop's frames and music in the
 * emulator, whose frames take a few ms -- each frame made 45 ms long, and
 * every 100 ms a turn of the timer's, 20 ms and every eighth 60, as the
 * player's are (a quarter of the machine, now and then a long one) -- so that
 * the waits' frames (disk_breathe, pause_frames) can be timed as the
 * laptop would.  Says yes or no. */
static int s_slow;
static void busy_to(u32 c0, u32 ms) { if (g_cpu_mhz) while (tsc32() - c0 < ms * g_cpu_mhz * 1000u) { } }
void slow_frames(void)
{
    s_slow = !s_slow;
    serial_printf("[frame] the laptop's frames and music: %s\n", s_slow ? "yes" : "no");
}
void slow_tick(void)
{
    static u32 next, n;
    static int in;
    u32 c0;
    if (!s_slow || in || (s32)(ms_now() - next) < 0) return;
    in = 1;
    next = ms_now() + 100;
    c0 = tsc32();
    n++;
    sti();                               /* as the player's turn: others let in */
    busy_to(c0, n % 8 ? 20 : 60);
    cli();
    in = 0;
}
#define SLOW_FRAME(c0) do { if (s_slow) busy_to(c0, 45); } while (0)
#else
#define SLOW_FRAME(c0) do { } while (0)
#endif

/* The whole frame.  Drawing it is work like any other, and at the shell
 * (the background moving) nearly all of it: the HUD's window on the
 * processor shows it.  Only the HUD's own drawing is hidden (hud_frame). */
static u32 s_frame_no, s_frame_ms, s_frame_end;   /* frames drawn; how long the last one took; when it ended */
static u32 s_frame_peak;                 /* the longest lately: each frame takes an eighth off */
static int s_drawing;                    /* inside one: the waits under it draw none */
static void draw_frame_now(u32 t)
{
    u32 a = ms_now();
#ifdef FLOPOS_TEST
    u32 c0 = g_cpu_mhz ? tsc32() : 0;
#endif
    s_drawing = 1;
    draw_frame_body(t);
    SLOW_FRAME(c0);
    s_drawing = 0;
    s_frame_end = ms_now();
    s_frame_ms = s_frame_end - a;
    s_frame_peak -= s_frame_peak >> 3;
    if (s_frame_ms > s_frame_peak) s_frame_peak = s_frame_ms;
    s_frame_no++;
}

/* For anything that takes over the keyboard for a while -- a menu, a
 * long fetch -- but should leave the machine alive underneath: the
 * network answered, the clock refereed, the screen drawn when a frame is
 * due.  `now` draws one regardless, for putting up a message before
 * something slow starts. */
static u32 s_pump_out;                   /* the cycle counter, when it last returned */

/* Long sums -- the secure handshakes' maths, up to seconds on this
 * machine; unpacking an app; a wait on a name server -- call this as they
 * go: the network is answered and the screen drawn if a frame is due, so
 * the HUD and the background move while they think.  After a frame the sums get
 * as long again as the frame took, never under 15 ms and never over 40:
 * counted from when the frame began, a frame longer than the gap (the
 * moving background with music playing: about 100 ms on the laptop) left
 * the sums one multiplication between frames, and a handshake took a
 * quarter of an hour; with no ceiling, a slow frame (or the music's next
 * piece read off the disk meanwhile) left the screen standing that long
 * again, and two slow ones a second without a frame.  When no frame was
 * due yet, the next look is when one is, 4 to 15 ms on.  Never inside an
 * interrupt or with interrupts off, never inside itself, and only once the
 * shell is up.  (Nothing the network or the screen does uses those sums.)
 * Cheap enough for every few hundred microseconds of work: a look at the
 * clock, most times.
 *
 * Unpacking an app and clearing its memory (busy_share) get more: half as
 * long again as the frame took, up to 70 ms -- three fifths of the
 * machine with the laptop's 45 ms frames.  At the handshakes' share the
 * laptop took 2.1 s to unpack browzer, not the 1.05 s it took with no
 * frames at all. */
static int s_share;                      /* busy_share: the sums' part, in hundredths; 0 the usual half */
int busy_share(int pct) { int was = s_share; s_share = pct; return was; }

void busy_breathe(void)
{
    static u32 next;
    static int in;
    u32 now, f, n0;
    __asm__ __volatile__("pushfl; popl %0" : "=r"(f));
    if (!s_breathe_ok || in || g_irq_depth || !(f & 0x200)) return;
    now = ms_now();
    if ((s32)(now - next) < 0) return;
    in = 1;
    n0 = s_frame_no;
    main_pump(0);
    in = 0;
    now = ms_now();
    if (s_frame_no != n0) {
        u32 work = s_share ? s_frame_ms * (u32)s_share / (u32)(100 - s_share) : s_frame_ms;
        u32 most = s_share ? 70 : 40;
        next = now + (work < 15 ? 15 : work > most ? most : work);
    } else {
        u32 due = s_last_frame + (vga_is_big() ? 33 : 0) - now;
        next = now + ((s32)due < 4 ? 4 : due > 15 ? 15 : due);   /* the clock moves by 4 */
    }
}

/* A frame from inside a wait, if one is due and the longest frame lately,
 * and a little more, fits in `left`, what is surely left of the wait.  So
 * a frame never keeps the disk waiting: on the laptop, frames that ran
 * past the end of the floppy's commands took browzer's read from 6.0 to
 * 7.8 s.  (A running average instead lets the slow ones run past: in the
 * emulator, with the laptop's frames, it drew no more and read slower.)
 * Where running late only makes the wait longer, `late` ms with no frame
 * draws one even so (0: never). */
static void wait_frame(u32 left, u32 late)
{
    if ((left > s_frame_peak + 8 || (late && ms_now() - s_frame_end >= late)) && frame_due()) {   /* the clock moves by 4 */
        int was = s_pumping;
        s_pumping = 1;
        draw_frame_now(ms_now());
        s_pumping = was;
    }
}

/* Whether frames may come from inside a wait: never inside an interrupt,
 * with interrupts off or inside a frame, and only once the shell is up. */
static int waits_draw(void)
{
    u32 f;
    __asm__ __volatile__("pushfl; popl %0" : "=r"(f));
    return s_breathe_ok && !s_drawing && !g_irq_depth && (f & 0x200);
}

/* The disks' waits -- the floppy's motor coming up to speed, its head
 * settling, a command's interrupt (fdc.c); the CD drive spinning up or
 * seeking (ata.c, iso.c) -- call this as they go, so the screen and the
 * HUD do not stand still for them: the network is answered, and a frame
 * drawn as wait_frame says.  A file's cylinders in the emulator, whose
 * disk does not turn, are each a step and a settle too short for a frame:
 * those draw after `late`.  Not the music's next piece (player_feed): it
 * may want the drive that is busy, or the floppy's DMA channel and its
 * buffer at 0x70000, so it waits for the first frame after.  Nothing else
 * here touches a disk (the HUD's names are read at boot; settings changed
 * by the network are kept in memory until a save).  Never inside itself. */
void disk_breathe(u32 left, u32 late)
{
    static int in;
    if (in || !waits_draw()) return;
    in = 1;
    if (net_ready()) ip_poll();
    wait_frame(left, late);
    in = 0;
}

/* No frame for ms (and frames may come): for waits made of many short
 * ones, each too short to draw in -- a CD folder's blocks read one after
 * another (ata.c). */
int frame_late(u32 ms)
{
    return s_breathe_ok && !s_drawing && ms_now() - s_frame_end >= ms;
}

/* A wait of at least ms that may be longer -- a PC Card's power coming up
 * (pcic.c, el3.c) -- with frames in it where they fit, or after `late` ms
 * with none (0: only where they fit), so the screen does not stand still
 * for it: browzer bringing the network card up stood it still 1.1 s on
 * the laptop.  Nothing else: not the network (whoever waits may be
 * bringing it up), not the disks.  Where frames may not come (see
 * waits_draw), the plain wait. */
void pause_frames(u32 ms, u32 late)
{
    u32 t0, gone;
    if (!waits_draw()) { delay_ms(ms); return; }
    t0 = ms_now();
    while ((gone = ms_now() - t0) < ms) {
        wait_frame(ms - gone, late);
        if (ms_now() - t0 < ms) idle_wait();
    }
}

#ifdef FLOPOS_TEST
/* For the floppy's waits (fdc.c): frames drawn so far, and the longest
 * lately, to say why a long wait drew none. */
u32 frames_drawn(void) { return s_frame_no; }
u32 frame_peak(void) { return s_frame_peak; }
int frames_may(void) { return waits_draw(); }

/* `pausecheck` (test builds): pause_frames as the PC Card's power-up
 * calls it -- 300 ms, then a second of looks 10 ms apart for a READY that
 * never comes -- how long each took (never less than asked), and the
 * frames in it. */
void pause_check(void)
{
    u32 t0 = ms_now(), n0 = s_frame_no, a, na;
    pause_frames(300, 0);
    a = ms_now() - t0; na = s_frame_no - n0;
    t0 = ms_now(); n0 = s_frame_no;
    while (ms_now() - t0 < 1000) pause_frames(10, 60);
    serial_printf("[frame] pauses: 300 ms took %u, %u frames; a second of looks took %u, %u frames\n",
                  a, na, ms_now() - t0, s_frame_no - n0);
}
#endif

/* Bye and reboot: Ozzy has the screen from here, so no frame of the
 * shell's comes up over him from inside the last writes. */
void breathe_stop(void) { s_breathe_ok = 0; }

void main_pump(int now)
{
    u32 t;
    /* Called again at once, with nothing done in between: whoever calls
     * is only waiting.  So the machine waits for the next interrupt --
     * a millisecond at most -- and the HUD counts it as idle. */
    if (!now && g_cpu_mhz && tsc32() - s_pump_out < g_cpu_mhz * 40u && !fs_idle()) idle_wait();
    t = ms_now();
    if (net_ready()) ip_poll();
    player_feed();                       /* a big file's next piece, for the music player */
    audio_tell(s_fps);
    s_pumping = 1;
    if (now || frame_due()) draw_frame_now(t);
    s_pumping = 0;
    if (g_cpu_mhz) s_pump_out = tsc32();
}

void kmain(void)
{
    static u8 black[768];
    u32 t;

    /* --- the machine ---------------------------------------------------- */
    /* Saffran is on the screen already: the boot sector put him there
     * while it loaded us.  These first few are over in a millisecond,
     * before there is a clock to tell them by, so they are told just
     * after, in the order they happened. */
    heap_init();
    mathx_init();
    vga_init();
    vga_adopt();
    cpu_detect();
    idt_init();
    wall_init();                         /* paging on; apps will be kept to their own memory */
    time_init();
    irq_enable();

    boot_begin();
    {
        extern char _image_bytes[];
        u32 kb = ((u32)_image_bytes + 1023u) / 1024u;
        boot_step("Hauling Saffran and %u KB off the wobbly disc...", kb);
    }
    boot_step("Forgot where I placed stuff.");
    if (BOOTINFO_EXTKB) boot_result("found %u MB", (BOOTINFO_EXTKB + 1024u + 512u) / 1024u);
    else                boot_result("640 KB, all low");
    boot_step("Bending sine-noodles into perfect circles...");
    boot_step("Lifting Saffran off the glass onto a fresh canvas...");
    boot_step("Questioning Normalcy");
    {
        char name[16];
        int i;
        for (i = 0; g_cpu_name[i] && i < 15; i++) name[i] = g_cpu_name[i];
        name[i] = 0;
        if (name[0]) boot_result("%s", name);
    }
    boot_step("Weighing the Sympathetic with the Para-Sympathetic.");
    boot_step("Aligning the realm to the beat of the crystal...");

    /* From here, each line is told before its step runs. */
    boot_step("Tuning an ear to the clatter of Swedish runes...");
    kbd_init();

    boot_step("Stringing a whisper-wire out the back...");
    serial_init();
    if (serial_present()) irq_unmask(4);
    if (serial_present()) {
        serial_print("\n--- FLOPOS is awake and talking. Type here to drive it. ---\n");
        boot_result("COM1");
    } else
        boot_result("no wire");

    boot_step("Negotiating with the silicone...");
    cpu_measure_mhz();                   /* needs the timer running        */
    if (g_cpu_mhz) boot_result("%u MHz", g_cpu_mhz);
    {   /* for the wire: bit 30 set would mean the caches are off, everything slow */
        u32 cr0;
        __asm__ __volatile__("movl %%cr0, %0" : "=r"(cr0));
        serial_printf("[cpu] cr0 %x\n", cr0);
    }
#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
    {   /* the loop start.S timed before anything, and here */
        u32 a, b, n, k;
        for (k = 0; k < 2; k++) {
            __asm__ __volatile__("rdtsc" : "=a"(a) :: "edx");
            n = 1000;
            __asm__ __volatile__("1: decl %0\n\tjnz 1b" : "+r"(n));
            __asm__ __volatile__("rdtsc" : "=a"(b) :: "edx");
        }
        serial_printf("[cpu] 1000 turns of a 2-instruction loop: %u cycles at the very start, %u now (1000 = cached)\n",
                      *(volatile u32 *)0x5F0, b - a);
    }
#endif
    {
        /* The stack's canary (idt.c), from the random pool once it has
         * something in it.  Here in kmain, which never returns, so no
         * function waiting to check the old value is left on the stack. */
        extern u32 __stack_chk_guard;
        u32 g;
        (void)rand_health();
        rand_bytes((u8 *)&g, 4);
        __stack_chk_guard = (g & ~0xFFu) ? (g & ~0xFFu) : 0x2A2A2A00u;
    }

    boot_step("Schnipskiing the Schnoodlz");
    snd_init();
    audio_still();                               /* the card held quiet from the start (audio.c ess_idle) */
    boot_result(snd_has_fm() ? "FM choir" : "the beeper");

    /* Pull the journal and whatever has been taught off the disk.  This
     * spins the drive for a moment, which is the first honest sign that
     * the machine remembers anything. */
    boot_step("Flippely-Flopping");
    store_init();
    if (store_keys_get()) keymap_set(store_keys_get());
    {
        u32 b;                           /* the shell's choices, as left */
        if (store_prefs_get(&b)) {
            if ((b & 1) && snd_enabled()) snd_toggle();
            if (b & 2) snd_gibson(1);
            if (b & 4) term_quirks(0);
            if ((b >> 8) & 255) snd_set_pattern((int)((b >> 8) & 255) - 1);
            if ((b >> 16) & 255) mood_set((int)((b >> 16) & 255) - 1);
        }
#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
        serial_wire(1);                  /* test builds are driven over it */
#else
        serial_wire(store_prefs_get(&b) && (b & 8));   /* off unless `wire on` was kept */
#endif
    }
    if (rtc_lost_power() || !rtc_battery_ok()) {
        boot_step("The clock dozed off without its battery...");
        boot_result(rtc_battery_ok() ? "it lost its power while unplugged" : "its battery is flat");
        if (store_ready())
            store_journal_printf("the clock %s", rtc_battery_ok() ? "had lost its power while switched off"
                                                                  : "reports its battery flat");
    }
    if (store_ready() && clock_from_goodbye()) {
        boot_step("Winding the clock forward to our last goodbye...");
        boot_result("near enough");
    }
    if (store_ready()) {
        u8 h, mi, se, mo, da; u16 yr;
        if (rtc_read(&h, &mi, &se, &yr, &mo, &da))
            store_journal_printf("--- awake %u-%02u-%02u %02u:%02u, boot %u",
                                 yr, mo, da, h, mi, store_boots());
        else
            store_journal_printf("--- awake, boot %u", store_boots());
        boot_result("boot %u", store_boots());
    } else
        boot_result("nothing kept");

    /* His way with words is a quarter of a megabyte on the floppy, read
     * once, here, so that no answer ever waits for the drive. */
    boot_step("Pouring the wizard his morning tea...");
    if (wizsay_init()) {
        boot_result("he is humming");
        leave_load();
        /* the gate's riddle, written here, so the gate comes straight up */
        boot_step("The wizard chews his quill over a riddle...");
        boot_result(wizard_think() ? "he has one" : "he borrowed one");
    } else {
        boot_result("he is sleeping in");
        leave_load();
    }
    hud_preload();                       /* the HUD's names, while the drive still spins */

    /* --- the environment ------------------------------------------------ */
    /* panel_init reads and keeps the old register values first, so `wide`
     * can still put the panel back exactly as it was found. */
    boot_step("Searching for stuff...");
    panel_init();
    boot_result(panel_present() ? "a flat panel" : "no panel");
    if (panel_present()) {
        boot_step("Coaxing the glass to fill its frame...");
        panel_set_wide(1);
    }

    boot_step("Inking the little letters...");
    term_init();
    boot_step("Schnoodling the Schnabbleyblobs.");
    mood_init();
    boot_step("Memorising every word I know...");
    line_init();
    shell_init();

    /* The panel's own 800x600, from the shell's first frame.  This once
     * froze the machine solid, and the reason is understood now: the
     * video BIOS switches interrupts on, a timer tick landed inside it on
     * a vector meant for something else, and the clock stopped.  Every
     * BIOS call goes through bios_int() now, which cannot let that happen,
     * and a stopped clock is caught and restarted by ms_now() even if
     * something else ever manages it.
     *
     * Holding Shift while it boots keeps 320x200, because the one thing
     * that cannot be fixed from this end is a panel nobody here can see.
     * The BIOS's own record of the shift keys is used rather than ours:
     * a key held since power-on was pressed before our keyboard driver
     * existed, so only the BIOS saw it go down.
     *
     * Saffran stays up across the switch: the screen blanks for a moment,
     * then he comes back at the new size with his own colours. */
    {
        int shift = (*(volatile u8 *)0x417 & 0x03) ||
                    kbd_down(0x2A) || kbd_down(0x36);
        if (shift) {
            boot_step("A finger on Shift. Staying small and chunky.");
            serial_print("[vga] shift held: staying at 320x200\n");
        } else {
            boot_step("Begging the glass for 480,000 lights...");
            if (vga_go_big()) { term_set_face(3); boot_result("800x600"); s_wake_check = ms_now() + 3000; s_start_again = 1; }
            else              boot_result("it said no");
        }
    }
    boot_step("Being generally cool.");
    boot_end();

    /* Then the wizard, up out of the dark.  Nobody reaches the shell --
     * cyberdelia -- without answering his riddle, and every answer is the
     * right one.  He leaves the palette as the mood's own. */
    vga_set_palette(black);
    wizard_gate(0);

    shell_banner();
    shell_prompt();
    after_prompt();
    draw_frame_now(0);
    mood_apply_palette(28);
    s_breathe_ok = 1;

    /* --- and then just this --------------------------------------------- */
    for (;;) {
        int ev;

        t = ms_now();

        /* Anything that arrived on the wire.  Cheap when there is nothing
         * there, which is almost always, and it means the machine answers
         * when something asks after it rather than only when we ask. */
        if (net_ready()) ip_poll();
        player_feed();

        /* Characters from the serial line are treated exactly as if they
         * had been typed here, so the far end can drive the machine. */
        {
            int sc;
            while ((sc = serial_getc()) >= 0) {
                int r = line_inject(sc);
                if (r == 2) { drop_line(); continue; }
                if (r) {
                    term_scroll_home();
                    commit_line();
                    shell_submit(line_text());
                    line_reset();
                    shell_prompt();
                    after_prompt();
                }
            }
        }

        while ((ev = kbd_event()) >= 0) {
            int sc = KEV_SCAN(ev);

            if (sc == SC_PGUP) { term_scroll_view(+(term_rows() - 2)); continue; }
            if (sc == SC_PGDN) { term_scroll_view(-(term_rows() - 2)); continue; }

            /* Any other key means you are done looking back: snap to the
             * bottom so what you type is where you can see it. */
            term_scroll_home();

            int r = line_key(ev);
            if (r == 2) { drop_line(); continue; }
            if (r) {                      /* Enter: the line is finished    */
                term_scroll_home();
                commit_line();
                shell_submit(line_text());
                line_reset();
                shell_prompt();
                after_prompt();
            }
        }

        if (frame_due()) draw_frame_now(t);
        else if (!fs_idle()) idle_wait();   /* nothing to do: the card's table looked over, or wait */
    }
}
