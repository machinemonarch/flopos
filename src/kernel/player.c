/* ===========================================================================
 * player.c -- the music player's box: a third wall, beside the app's and
 * the script room's.
 *
 * Music plays on whatever app is open, so the player cannot be an app; it
 * reads what comes off discs, so it does not belong in the kernel either.
 * It has 3 MB of its own (src/player/player.h), mapped in 4 KB pages: its
 * code read-only to it, a page that is not there on either side of its
 * stack, the rest its own.  While it runs, the app's memory and the
 * room's are the system's; while they run, the player's is.
 *
 * The timer gives it a turn every few milliseconds while there is music:
 * it runs, asks for what it needs through INT 0x80 (player.h's PX_
 * numbers, every pointer checked here), and stops.  Orders reach it, and
 * how it is going comes back, through one mail page; what comes back is
 * read with care.  It is stopped -- not asked -- if it faults, asks for
 * something that does not exist, or runs past its time; then it is
 * unloaded and loaded afresh when next wanted.
 *
 * The disc is read for it in the background (ata.c's atapi_bg_), a block
 * a tick, so a whole song costs the rest of the machine almost nothing.
 * A file on the floppy or the disk that fits its data (512 KB) is read
 * whole into it first; one on a CD as it plays, the same way as the
 * disc's music; and a bigger one off the floppy or the disk as it plays
 * too, a piece at a time, each read by the system between frames
 * (player_feed: the floppy is read through the BIOS, which the timer
 * cannot call).  A song bigger than its data goes to the script room's
 * memory, lent while no page runs scripts (PX_BIG).
 * ===========================================================================
 */
#include "flopos.h"
#include "inflate.h"
#include "io.h"
#include "../apps/sdk/app.h"
#include "../player/player.h"
#include "../room/room.h"

u32  wall_go(u32 eip, u32 usp, u32 *kesp, u32 *esp0);
void wall_back(u32 kesp, u32 value);
u32 *wall_pdir(void);
u32 *wall_esp0(void);
int  room_leave(void);
void room_back(int was);
extern int g_irq_depth;

#define PDE      (PL_BASE >> 22)         /* the 4 MB the box is in: 8-12 MB */
_Static_assert(PDE == ((PL_END - 1) >> 22), "the box is in one 4 MB page table");
#define PDE_AT   (PDE << 22)
static u32 s_ptk[1024] __attribute__((aligned(4096)));   /* while others run: all the system's */
static u32 s_ptb[1024] __attribute__((aligned(4096)));   /* while it runs: its own pages its    */
static int s_loaded, s_current, s_in_turn, s_owns_card, s_hold;
/* The card is never reset between a pause and going on, nor for a jump:
 * the player's PX_CLOSE parks it (audio_park: faded to silence, playing
 * on), its next PX_OPEN with the same wishes takes it up again.  It is let
 * go for real after 30 s paused, 5 s stopped. */
static u32 s_parked_at, s_open_rate, s_open_how, s_open_flags;
static u32 s_kesp, s_entry, s_ro_end, s_deadline, s_rest;
static u32 s_last_kind, s_last_at, s_last_ms, s_seek_owed;   /* see player_key */
static PlayerNow s_last_pn;              /* how it was when stopped: the HUD's bar says "stopped" with it */
void player_now(PlayerNow *p);
static void order(u32 o, u32 a);
static const char *s_why = "";
static u8 *s_cd;                         /* where the disc's blocks land for it */
#define CD_CAP (16u * 2352u)

#define MAIL ((PlMail *)PL_MAIL)

/* Memory for a big song (PX_BIG): its own pages at PL_BIG while it runs,
 * only as many as it asked for.  A song of up to ROOM_SONG_SIZE has the
 * megabyte kept for it (ROOM_SONG, which the script room never has): those
 * pages are put at PL_BIG, and a page's scripts neither wait for it nor
 * stop it.  A bigger one is lent the room's memory from its start, while
 * no page runs scripts, and stops when one does. */
_Static_assert(PL_BIG == ROOM_BASE && PL_BIG_MAX == ROOM_SIZE && ROOM_BASE % 0x400000u == 0, "the song's memory is the room's");
#define BIG_PDE  (PL_BIG >> 22)
#define BIG_PDES ((PL_BIG_MAX + 0x3FFFFFu) >> 22)
static u32 s_ptw[1024 * BIG_PDES] __attribute__((aligned(4096)));
static u32 s_big;                        /* bytes lent                      */
static u8  s_big_own;                    /* they are ROOM_SONG's, not the room's */
static void big_map(int box)             /* the room, loaded, is set aside for its turn (room_leave): these are as it left them */
{
    u32 i;
    for (i = 0; i < BIG_PDES; i++)
        wall_pdir()[BIG_PDE + i] = box ? ((u32)&s_ptw[i * 1024] | 7u) : ((PL_BIG + (i << 22)) | 0x83u);
}

/* A big file off the floppy or the disk, read as it plays: the player
 * asks (PX_FREAD), the system reads between frames (player_feed), the
 * player takes it (PX_CD_TAKE). */
static int s_inv;                        /* the list is such a file         */
static FsFile s_invf;
static volatile int s_rq;                /* 0 nothing; 1 asked; 2 come; 3 it would not read */
static u32 s_rq_from, s_rq_n;
static u8 *s_fb;                         /* where the piece lands           */

/* The files handed to it (see player_file): the kernel keeps its own copy
 * of the list, and believes only that; the player names a file by its
 * place in it. */
static u32  s_fn, s_whole;               /* files; the one whole in PL_DATA, its size */
static u32  s_flba[PL_TRACKS], s_fsize[PL_TRACKS];
static u8   s_fsong[PL_TRACKS];
static char s_fname[PL_TRACKS][48];

const char *player_why(void) { return s_why; }
int player_current(void) { return s_current; }

static void flush(void)
{
    u32 cr3;
    __asm__ __volatile__("movl %%cr3, %0; movl %0, %%cr3" : "=r"(cr3) :: "memory");
}

/* Its memory its own (1), or the system's again (0); the app's the other way. */
static void map(int box)
{
    u32 *pd = wall_pdir(), i;
    for (i = APP_BASE >> 22; i < (APP_BASE + APP_MAX) >> 22; i++) {
        if (box) pd[i] &= ~4u; else pd[i] |= 4u;
    }
    pd[PDE] = box ? ((u32)s_ptb | 7u) : ((u32)s_ptk | 3u);
    if (s_big) big_map(box);
    else if (g_room_lent) {              /* what the app borrowed of the room's (room_more): hidden with the app's own */
        for (i = BIG_PDE; i < BIG_PDE + BIG_PDES; i++) { if (box) pd[i] &= ~4u; else pd[i] |= 4u; }
    }
    flush();
}
u32 player_big(void) { return s_big; }

/* Around every call into the app (wall_call) while the player has its
 * turn: the app's memory back meanwhile. */
int player_leave(void)
{
    if (!s_current) return 0;
    s_current = 0;
    map(0);
    return 1;
}
void player_back(int was)
{
    if (!was) return;
    map(1);
    s_current = 1;
}

static int in_box(u32 at, u32 len, u32 from)
{
    if (at < from || at > PL_END || len > PL_END - at) return 0;
    if (at < PL_GAP1 + 4096u && at + len > PL_GAP1) return 0;
    if (at < PL_GAP2 + 4096u && at + len > PL_GAP2) return 0;
    return 1;
}
static u32 s_bal;
static int in_bal(u32 at, u32 len)       /* what it borrows (PL_BAL): a big song is read into it */
{
    return s_bal && at >= PL_BAL && len <= s_bal && at - PL_BAL <= s_bal - len;
}
static int in_big(u32 at, u32 len)       /* what is lent of the room's (PL_BIG): a big song */
{
    return s_big && at >= PL_BIG && len <= s_big && at - PL_BIG <= s_big - len;
}
static int box_readable(u32 at, u32 len) { return in_box(at, len, PL_BASE) || in_bal(at, len) || in_big(at, len); }
static int box_writable(u32 at, u32 len) { return in_box(at, len, s_ro_end) || in_bal(at, len) || in_big(at, len); }

/* n bytes of the room's memory for a song, while no page runs scripts;
 * 0 gives them back.  Called in its turn, its memory mapped. */
static u32 lend_big(u32 n)
{
    u32 i, from;
    int own;
    if (!n || 0x00100000u + BOOTINFO_EXTKB * 1024u < ROOM_END) n = 0;
    n = n > PL_BIG_MAX ? PL_BIG_MAX : (n + 4095u) & ~4095u;
    own = n <= ROOM_SONG_SIZE;
    if (n && (room_lent() || (!own && room_loaded()))) {   /* the app has the room's memory, that megabyte too; or a page's scripts the rest */
        serial_printf("[player] a big song, %u KB: no memory for it now\n", n >> 10);
        return 1;
    }
    from = own ? ROOM_SONG : PL_BIG;
    if (s_big) big_map(0);               /* the room's own pages again */
    for (i = 0; i < 1024 * BIG_PDES; i++) s_ptw[i] = i * 4096u < n ? (from + i * 4096u) | 7u : 0;
    if (n) { memset32((void *)from, 0, n / 4); big_map(1); }   /* nothing left over from the scripts or the song before */
    flush();
    MAIL->big_len = s_big = n;
    s_big_own = n && own;
    if (n) serial_printf("[player] a big song, %u KB: in %s\n", n >> 10, own ? "its own megabyte" : "the script room's memory");
    return n;
}

/* The song's memory is taken away: the player stops a song that was in it. */
static void big_gone(void)
{
    u32 f = irq_save();
    if (s_big) { big_map(0); flush(); }
    s_big = 0;
    s_big_own = 0;
    if (s_loaded) MAIL->big_len = 0;
    irq_restore(f);
}

/* A page wants the script room: what was lent of it comes back (room.c,
 * before it loads).  A song in its own megabyte is not in the room's way. */
void player_room_back(void)
{
    if (s_big_own) return;
    if (s_big) serial_printf("[player] a page's scripts take the big song's memory\n");
    big_gone();
}

/* Memory to lend it (PL_BAL): the top of the machine's, past the script
 * room's end, which nothing else uses.  Only what the BIOS counted and
 * what answers a test, up to PL_BAL_MAX; seen only from inside the box. */
#define BAL_FROM ROOM_END
static u32 lend(void)
{
    u32 top = 0x00100000u + BOOTINFO_EXTKB * 1024u, n = 0;
    int room = room_leave();             /* the room's tables hide it */
    while (n < PL_BAL_MAX && BAL_FROM + n + 4096u <= top) {
        volatile u32 *p = (volatile u32 *)(BAL_FROM + n);
        p[0] = 0xC0FFEE42u; p[1] = ~0xC0FFEE42u;
        if (p[0] != 0xC0FFEE42u || p[1] != ~0xC0FFEE42u) break;
        memset8((void *)(BAL_FROM + n), 0, 4096);
        n += 4096u;
    }
    room_back(room);
    return n;
}

static int load(void)
{
    FsFile f;
    PlHeader *h = (PlHeader *)PL_BASE;
    u32 i;
    if (s_loaded) return 1;
    if (!wall_on()) { s_why = "This machine cannot keep the player apart from the rest."; return 0; }
    if (BOOTINFO_EXTKB < 11u * 1024u) { s_why = "The player needs 12 MB of memory."; return 0; }
    if (!fs_mount() || !fs_find("PLAYER.BIN", &f)) { s_why = "PLAYER.BIN is not on the floppy."; return 0; }
    if (!s_cd) s_cd = (u8 *)halloc(CD_CAP);
    if (!s_fb) s_fb = (u8 *)halloc(16u * 2048u);
    for (i = 0; i < 1024; i++) s_ptk[i] = (PDE_AT + i * 4096u) | 3u;
    {
        u32 *pd = wall_pdir();
        pd[PDE] = (u32)s_ptk | 3u;
        flush();
    }
    {
        const char *why = "";
        int got = load_packed(&f, (u8 *)PL_BASE, PL_DATA - PL_BASE, &why);
        if (got < (int)sizeof(PlHeader)) { s_why = "PLAYER.BIN did not load."; serial_printf("[player] PLAYER.BIN: %s\n", why); return 0; }
    }
    if (h->magic[0] != 'F' || h->magic[4] != 'P' || h->magic[7] != 'Y' || h->version != PL_VERSION ||
        h->load_addr != PL_BASE || (h->ro_end & 0xFFF) || h->ro_end < PL_BASE || h->ro_end > h->image_end ||
        h->image_end > h->bss_end || h->bss_end > PL_DATA || h->entry < PL_BASE || h->entry >= h->ro_end ||
        h->guard < h->ro_end || h->guard > h->bss_end - 4) {
        s_why = "PLAYER.BIN is not the player.";
        return 0;
    }
    memset8((void *)h->image_end, 0, h->bss_end - h->image_end);
    memset8((void *)PL_MAIL, 0, 4096);
    {
        u32 g;
        rand_bytes((u8 *)&g, 4);
        *(u32 *)h->guard = (g & ~0xFFu) ? (g & ~0xFFu) : 0x2A2A2A00u;
    }
    s_entry = h->entry;
    s_ro_end = h->ro_end;
    s_bal = lend();
    MAIL->bal_len = s_bal;
    for (i = 0; i < 1024; i++) {
        u32 a = PDE_AT + i * 4096u;
        if (a >= PL_BAL && a < PL_BAL + s_bal) s_ptb[i] = (BAL_FROM + (a - PL_BAL)) | 7u;   /* borrowed */
        else if (a < PL_BASE) s_ptb[i] = a | 3u;                  /* the tabs: not its */
        else if (a == PL_GAP1 || a == PL_GAP2) s_ptb[i] = 0;
        else if (a < s_ro_end) s_ptb[i] = a | 5u;                 /* present, user, read-only */
        else s_ptb[i] = a | 7u;
    }
    s_loaded = 1;
    serial_printf("[player] loaded, code read-only to %x, %u kb borrowed\n", s_ro_end, s_bal >> 10);
    return 1;
}

/* A new PLAYER.BIN on the floppy (pull) is loaded at the next music, the
 * old one let go with the card. */
void player_unload(void)
{
    if (s_current) return;
    if (s_owns_card) { s_owns_card = 0; audio_close(); }
    big_gone();
    MAIL->state = 0;
    s_loaded = 0;
}

static void stop(const char *why)
{
    s_why = why;
    serial_printf("[player] stopped: %s\n", why);
    wall_back(s_kesp, 0xFFFFFFFFu);
}

/* ---- its turn ----------------------------------------------------------- */
/* Said on the wire every 10 s while music plays: how much of the
 * processor the player and all interrupts took, the card's longest wait
 * for a fill, how often its queue ran dry, and the longest BIOS call. */
static u32 s_box_us;                     /* microseconds: cycles would wrap in 10 s on a fast clock */
u32 g_cd_cycles;
/* A running cycle count, taken into microseconds a little at a time (it is
 * called often), so that no count over ten seconds ever wraps. */
static void take(u32 cycles, u32 *last, u32 *us)
{
    u32 u = (cycles - *last) / g_cpu_mhz;
    *us += u;
    *last += u * g_cpu_mhz;
}
static void report(void)
{
    static u32 at, irq_last, cd_last, fill_last, irq_us, cd_us, fill_us, conv_last, conv_us;
    u32 now = ms_now(), ms;
    if (!g_cpu_mhz) return;
    take(g_irq_cycles, &irq_last, &irq_us);
    take(g_cd_cycles, &cd_last, &cd_us);
    take(g_fill_cycles, &fill_last, &fill_us);
    take(g_conv_cycles, &conv_last, &conv_us);
    if (!at || !MAIL->state) { at = now; s_box_us = irq_us = cd_us = fill_us = conv_us = 0; g_audio_gap_ms = 0; g_audio_dry = 0; g_bios_long_ms = 0; return; }
    if (now - at < 10000) return;
    ms = now - at;
#ifdef FLOPOS_AB
    hud_prof();                          /* where the processor spent its time, for the PC to name */
#endif
#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
    serial_printf("[player] processor: player %u%% (pitch converter %u%%), CD reads %u%%, card fill %u%%, interrupts in all %u%%; card waited at most %u ms, ran dry %u times; longest BIOS call int %x, %u ms; screen %u frames a second\n",
                  s_box_us / (10u * ms), conv_us / (10u * ms), cd_us / (10u * ms), fill_us / (10u * ms), irq_us / (10u * ms), g_audio_gap_ms, g_audio_dry, g_bios_long_int, g_bios_long_ms, perf_fps());
#else
    (void)conv_us;
    serial_printf("[player] processor: player %u%%, CD reads %u%%, card fill %u%%, interrupts in all %u%%; card waited at most %u ms, ran dry %u times; longest BIOS call int %x, %u ms; screen %u frames a second\n",
                  s_box_us / (10u * ms), cd_us / (10u * ms), fill_us / (10u * ms), irq_us / (10u * ms), g_audio_gap_ms, g_audio_dry, g_bios_long_int, g_bios_long_ms, perf_fps());
#endif
    at = now; s_box_us = irq_us = cd_us = fill_us = conv_us = 0; g_audio_gap_ms = 0; g_audio_dry = 0; g_bios_long_ms = 0;
}

static int s_slow;                       /* this turn opened a file (PX_SLOW): the wire hears how long */
static void turn(void)
{
    static u8 fpu[108] __attribute__((aligned(16)));
    u32 t0 = ms_now();
    u32 keep_esp0, r, *st, c0;
    int room, depth = g_irq_depth;
    room = room_leave();
    __asm__ __volatile__("fnsave %0" : "=m"(fpu));
    map(1);
    s_current = 1;
    s_deadline = ms_now() + 100;
    st = (u32 *)(PL_GAP2 - 16u);
    st[0] = 0;
    keep_esp0 = *wall_esp0();
    c0 = g_cpu_mhz ? tsc32() : 0;
    r = wall_go(s_entry, (u32)st, &s_kesp, wall_esp0());
    if (g_cpu_mhz) s_box_us += (tsc32() - c0) / g_cpu_mhz;
    if (s_slow) { u32 ms = ms_now() - t0; s_slow = 0; if (ms >= 5) serial_printf("[player] opening a file took %u ms\n", ms); }
    *wall_esp0() = keep_esp0;
    s_current = 0;
    map(0);
    __asm__ __volatile__("frstor %0" : : "m"(fpu));
    g_irq_depth = depth;
    room_back(room);
    if (r == 0xFFFFFFFFu) {              /* stopped: the music with it */
        big_gone();                      /* what it was lent */
        s_loaded = 0;
        if (s_owns_card) { s_owns_card = 0; audio_close(); }
        MAIL->state = 0;
    }
}

/* From the timer, after the interrupt is acknowledged, interrupts on: the
 * disc's next piece, and while there is music, the player's turn. */
void player_deferred(void)
{
    static u32 last, last_end, took;
    u32 now;
    if (s_in_turn) return;
    s_in_turn = 1;
    sti();                               /* the clock, the keys and the network carry on around it */
    {
        u32 c0 = g_cpu_mhz ? tsc32() : 0;
        atapi_bg_step();
        if (g_cpu_mhz) g_cd_cycles += tsc32() - c0;
    }
    if (s_loaded) report();
    if (s_owns_card && audio_parked() && ms_now() - s_parked_at > 300u) audio_park_still();   /* a pause or a stop, not a jump */
    if (s_owns_card && audio_parked() && ms_now() - s_parked_at > (MAIL->state == 2 ? 30000u : 5000u)) {
        s_owns_card = 0;                 /* parked long enough: let go for real */
        audio_close();
    }
    if (s_seek_owed && s_loaded && MAIL->order_n == MAIL->done_n && MAIL->state) {
        order(PO_SEEK, s_seek_owed);     /* the start is taken: now the jump to where it stopped */
        s_seek_owed = 0;
    }
    if (s_loaded && !s_hold) {
        now = ms_now();
        if (MAIL->state || MAIL->order_n != MAIL->done_n) s_rest = 40;   /* a few turns more after it stops */
        /* With more than a second in hand, a rest after each turn, so a
         * refill (a new file, a jump) leaves the screen its share: half the
         * processor at most, a fifth past two seconds.  Under a second the
         * music comes first, but the screen still gets a fifth: a rest of a
         * quarter of the last turn -- a decoder slower than the music must
         * not leave the machine standing still. */
        u32 q = s_owns_card ? audio_queued_ms() : 0;
        u32 rest = took / 4 ? took / 4 : 1;
        if (s_rest && (q > 1000 ? now - last_end >= (q > 2000 ? 16u : 4u) : now - last >= 4 && now - last_end >= rest)) {
            last = now;
            if (!MAIL->state && MAIL->order_n == MAIL->done_n) s_rest--;
            turn();
            last_end = ms_now();
            took = last_end - now;
        }
    }
    cli();
    s_in_turn = 0;
}

/* From the timer: a player that has run past its time is stopped. */
void player_tick(Regs *r)
{
    if (s_current && (r->cs & 3) == 3 && (s32)(ms_now() - s_deadline) > 0) stop("it ran past its time");
}

/* ---- what it asks for ------------------------------------------------------ */
#ifdef FLOPOS_AB
int g_ab_full44;                         /* shell command full44 */
#endif
#ifdef FLOPOS_AB
/* Test builds: the Pentium's two event counters (Intel's developer manual,
 * vol. 3B, 18.23.1 and table 19-38: CESR is model register 0x11, CTR0 and
 * CTR1 0x12 and 0x13), added up over the player's stages -- decoding (0),
 * making the card's samples (1), handing them over (2) -- and said with the
 * [stages] line, a second's worth; then the next pair of events. */
static const struct { u8 e0, e1; u8 c0, c1; const char *n0, *n1; } s_pmc[] = {
    { 0x1A, 0x03, 3, 3, "read-stall-clk", "read-miss" },     /* 0x18-0x1A count clocks of themselves */
    { 0x19, 0x04, 3, 3, "wbuf-stall-clk", "write-miss" },
    { 0x18, 0x1B, 3, 3, "bus-clk", "em-write-stall" },
    { 0x16, 0x17, 3, 3, "instr", "v-pipe" },
    { 0x22, 0x15, 3, 3, "flops", "flushes" },
    { 0x12, 0x13, 3, 3, "branches", "btb-hits" },
    { 0x0A, 0x1F, 3, 3, "bank-conflict", "agi" },
};
static u32 s_pmc_at, s_pmc_on, s_pmc_from[3][2], s_pmc_sum[3][2];
static void pmc_set(void)
{
    u32 v = s_pmc[s_pmc_at].e0 | ((u32)s_pmc[s_pmc_at].c0 << 6) | ((u32)s_pmc[s_pmc_at].e1 << 16) | ((u32)s_pmc[s_pmc_at].c1 << 22);
    __asm__ __volatile__("wrmsr" :: "a"(0u), "d"(0u), "c"(0x11));
    __asm__ __volatile__("wrmsr" :: "a"(0u), "d"(0u), "c"(0x12));
    __asm__ __volatile__("wrmsr" :: "a"(0u), "d"(0u), "c"(0x13));
    __asm__ __volatile__("wrmsr" :: "a"(v), "d"(0u), "c"(0x11));
    s_pmc_on = 1;
}
static u32 pmc_read(u32 which)
{
    u32 lo, hi;
    __asm__ __volatile__("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0x12 + which));
    return lo;
}
static void pmc_ask(u32 b, u32 secs)
{
    u32 i, k;
    if (!s_pmc_on) pmc_set();
    if (b == 255) {
        if (!secs) secs = 1;
        serial_printf("[pmc] a second: %s / %s  dec %u / %u  make %u / %u  card %u / %u\n",
                      s_pmc[s_pmc_at].n0, s_pmc[s_pmc_at].n1,
                      s_pmc_sum[0][0] / secs, s_pmc_sum[0][1] / secs, s_pmc_sum[1][0] / secs,
                      s_pmc_sum[1][1] / secs, s_pmc_sum[2][0] / secs, s_pmc_sum[2][1] / secs);
        for (i = 0; i < 3; i++) for (k = 0; k < 2; k++) s_pmc_sum[i][k] = 0;
        s_pmc_at = (s_pmc_at + 1) % (sizeof s_pmc / sizeof s_pmc[0]);
        pmc_set();
        return;
    }
    i = b >> 1;
    if (i > 2) return;
    for (k = 0; k < 2; k++) {
        u32 c = pmc_read(k);
        if (b & 1) s_pmc_sum[i][k] += c - s_pmc_from[i][k];
        else s_pmc_from[i][k] = c;
    }
}
#endif

int player_trap(Regs *r)
{
    if (r->vector == 0x81) stop("it answered a call nobody made");
    if (r->vector != 0x80) return 0;
    switch (r->eax) {
    case PX_DONE: wall_back(s_kesp, 0); return 1;
    case PX_MS: r->eax = ms_now(); return 1;
    case PX_SLOW:                        /* a file being opened: its tables and first frame, once */
        if ((s32)(ms_now() + 600 - s_deadline) > 0) s_deadline = ms_now() + 600;
        s_slow = 1;
        return 1;
    case PX_OPEN: {
        int st, wd;
        if (s_owns_card && audio_parked() && r->ebx == s_open_rate && r->ecx == s_open_how) {
            r->eax = (u32)audio_unpark() | s_open_flags;   /* as it was opened */
            return 1;
        }
        s_open_rate = r->ebx; s_open_how = r->ecx;
        app_audio_yield();               /* the app's sound stops: the music was asked for */
        st = audio_stereo((r->ecx & 1) ? 1 : 0);
        wd = audio_wide((r->ecx & 2) ? 1 : 0);
#ifdef FLOPOS_AB
        if (g_ab_full44 && r->ebx == 22050) r->ebx = 44100;   /* the A/B: the player doubles it */
#endif
        r->eax = (u32)audio_open((int)(r->ebx >= 4000 && r->ebx <= 44100 ? r->ebx : 22050));
        if (r->eax) {
            s_owns_card = 1; audio_let_hits(); audio_streamed();
            if (st) r->eax |= 0x80000000u;
            if (wd) r->eax |= 0x40000000u;
            s_open_flags = r->eax & 0xC0000000u;
        }
        return 1;
    }
    case PX_CLOSE: if (s_owns_card) { audio_park(); s_parked_at = ms_now(); } return 1;
    case PX_SPACE: r->eax = s_owns_card ? (u32)audio_space() : 0; return 1;
    case PX_QUEUED: r->eax = s_owns_card ? (u32)audio_queued() : 0; return 1;
    case PX_WRITE:
        if (!box_readable(r->ebx, r->ecx) || r->ecx > 0x20000u) stop("it pointed outside its own memory");
        r->eax = s_owns_card ? (u32)audio_write((const u8 *)r->ebx, (int)r->ecx) : 0;
        return 1;
    case PX_CD_READ:
        r->eax = r->ecx >= 1 && r->ecx <= 16 ? (u32)iso_bg_music(r->ebx, (int)r->ecx, s_cd) : 0;
        return 1;
    case PX_BIG: r->eax = lend_big(r->ebx); return 1;
    case PX_CD_TAKE: {
        int sense, got;
        if (s_inv) {                     /* a big file off the floppy or the disk */
            got = s_rq == 1 ? -2 : s_rq == 2 ? (int)s_rq_n : s_rq == 3 ? -30 : 0;
            if (got == -2 || got == -30) { r->eax = (u32)got; if (got == -30) s_rq = 0; return 1; }
            s_rq = 0;
            if ((u32)got > r->ecx) got = (int)r->ecx;
            if (!box_writable(r->ebx, (u32)got)) stop("it pointed outside its own memory");
            memcpy8((void *)r->ebx, s_fb, (u32)got);
            r->eax = (u32)got;
            return 1;
        }
        got = iso_bg_result(&sense);
        if (got == -2) { r->eax = (u32)-2; return 1; }
        if (got < 0) { r->eax = (u32)(-16 - (sense > 0 && sense < 16 ? sense : 15)); return 1; }
        if ((u32)got > r->ecx) got = (int)r->ecx;
        if ((u32)got > CD_CAP) got = (int)CD_CAP;
        if (!box_writable(r->ebx, (u32)got)) stop("it pointed outside its own memory");
        memcpy8((void *)r->ebx, s_cd, (u32)got);
        r->eax = (u32)got;
        return 1;
    }
    case PX_CD_PLAY: r->eax = (u32)iso_bg_play(r->ebx, r->ecx); return 1;
    case PX_FREAD: {                     /* a CD file's bytes, of the list the kernel keeps */
        u32 i = r->edx, from = r->ebx, n = r->ecx;
        r->eax = 0;
        if (i >= s_fn || s_whole || (from & 2047) || from >= s_fsize[i] || !n || n > 16u * 2048u) return 1;
        if (n > s_fsize[i] - from) n = s_fsize[i] - from;
        if (s_inv) {                     /* read between frames: player_feed */
            if (s_rq == 1) return 1;
            s_rq_from = from; s_rq_n = n; s_rq = 1;
            r->eax = 1;
            return 1;
        }
        r->eax = (u32)iso_bg_data(s_flba[i] + from / 2048u, (int)((n + 2047u) / 2048u), s_cd);
        return 1;
    }
#ifdef FLOPOS_AB
    case PX_PMC: pmc_ask(r->ebx, r->ecx); return 1;
#endif
    case PX_SAY: {
        char line[96];
        u32 i;
        for (i = 0; i < sizeof line - 1 && box_readable(r->ebx + i, 1) && ((const char *)r->ebx)[i]; i++)
            line[i] = ((const char *)r->ebx)[i];
        line[i] = 0;
        serial_print(line);
        return 1;
    }
    }
    stop("it asked for something that does not exist");
    return 1;
}

void player_fault(Regs *r, const char *what)
{
    u32 cr2;
    __asm__ __volatile__("movl %%cr2, %0" : "=r"(cr2));
    serial_printf("[player] fault: %s at %x, reaching for %x\n", what, r->eip, cr2);
    stop(r->vector == 14 ? "it reached outside its own memory" :
         r->vector == 6 && r->eax == STACK_SMASHED ? "its stack was overrun" :
         "it tried something only the system may do");
}

/* ---- for apps and the HUD ------------------------------------------------- */
static u32 s_ever_kind;                  /* what played last, 1 a CD, 2 files: play starts it again from the first */
static void order(u32 o, u32 a)
{
    if (o == PO_CD || o == PO_FILE) { s_last_kind = 0; s_ever_kind = o == PO_CD ? 1 : 2; }   /* something new plays: the old stop is forgotten */
    MAIL->order = o;
    MAIL->a = a;
    MAIL->order_n++;
}

/* The disc's tracks from the one at path ("CD:Track 03.cda") on.  0: why. */
int player_cd(const char *path)
{
    static u8 num[PL_TRACKS];
    static u32 lba[PL_TRACKS], len[PL_TRACKS];
    u32 at, n;
    int k, i;
    s_why = "";
    if (!iso_path(path) || !iso_track(iso_path(path), &at, &n)) { s_why = iso_why(); return 0; }
    k = iso_music_tracks(num, lba, len, PL_TRACKS);
    for (i = 0; i < k && lba[i] != at; i++) { }
    if (i >= k) { s_why = "That is not a track of music."; return 0; }
    if (!load()) return 0;
    {
        u32 f = irq_save();
        u32 t;
        MAIL->ntracks = (u32)k;
        for (t = 0; t < (u32)k; t++) { MAIL->num[t] = num[t]; MAIL->lba[t] = lba[t]; MAIL->len[t] = len[t]; }
        order(PO_CD, (u32)i);
        irq_restore(f);
    }
    return 1;
}

/* ---- files ------------------------------------------------------------------- */

static int same_end(const char *name, const char *ext)
{
    int a = (int)strlen8(name), b = (int)strlen8(ext), i;
    if (a <= b || name[a - b - 1] != '.') return 0;
    for (i = 0; i < b; i++) {
        char c = name[a - b + i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c != ext[i]) return 0;
    }
    return 1;
}

/* What the player plays, by its name: 2 a tracker's song, 1 a recording, 0 neither. */
static int playable(const char *name)
{
    static const char *const rec[] = { "mp3", "mp2", "mpa", "ogg", "oga", "opus", "flac", "fla", "wav", "aac", "m4a" };
    static const char *const song[] = { "mod", "xm", "s3m", "it" };
    u32 i;
    for (i = 0; i < sizeof song / sizeof *song; i++) if (same_end(name, song[i])) return 2;
    for (i = 0; i < sizeof rec / sizeof *rec; i++) if (same_end(name, rec[i])) return 1;
    return 0;
}

static int eq(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static void keep_name(int i, const char *name)
{
    int k;
    for (k = 0; name[k] && k < 47; k++) s_fname[i][k] = name[k];
    s_fname[i][k] = 0;
}

static const char *last_part(const char *path)
{
    const char *n = path, *p;
    for (p = path; *p; p++) if (*p == '/' || *p == ':') n = p + 1;
    return n;
}

/* The order, once the list is in place. */
static void hand_over(u32 at)
{
    u32 f = irq_save(), t;
    s_rq = 0;                            /* what was asked of the last list is not wanted */
    MAIL->ntracks = s_fn;
    MAIL->whole_len = s_whole;
    for (t = 0; t < s_fn; t++) { MAIL->lba[t] = s_flba[t]; MAIL->len[t] = s_fsize[t]; MAIL->song[t] = s_fsong[t]; }
    order(PO_FILE, at);
    s_hold = 0;
    irq_restore(f);
}

/* A whole file into the player's data.  The player is held meanwhile: its
 * data is about to change under it. */
static int take_whole(const char *name, int kind, u32 n)
{
    if (n > PL_DATA_SIZE && !s_inv) { s_why = "That is too big for the player: it holds 512 KB."; return 0; }
    if (!load()) return 0;
    s_hold = 1;
    s_fn = 1; s_whole = s_inv ? 0 : n;   /* a big file off the floppy or the disk: read as it plays */
    s_flba[0] = 0; s_fsize[0] = n; s_fsong[0] = (u8)(kind == 2);
    keep_name(0, name);
    return 1;
}

/* The folder's music, and where each file is on the disc, from the one
 * walk through the folder: looked up by name one by one afterwards, each
 * a walk from the top again, they stood the screen still 0.9 s on the
 * laptop for a folder of 16. */
static char s_cd_dir[INV_PATH + 4];
static char s_cd_names[PL_TRACKS][64];
static u32  s_cd_lba[PL_TRACKS], s_cd_size[PL_TRACKS];
static int  s_cd_n, s_cd_at;             /* s_cd_at: the one asked for (s_cd_want) */
static const char *s_cd_want;

static void cd_one(const FsItem *it, void *ctx)
{
    int k;
    (void)ctx;
    if (it->folder || s_cd_n >= PL_TRACKS || !playable(it->name)) return;
    if (eq(it->name, s_cd_want)) s_cd_at = s_cd_n;
    for (k = 0; it->name[k] && k < 63; k++) s_cd_names[s_cd_n][k] = it->name[k];   /* (shown cut, as keep_name's) */
    s_cd_names[s_cd_n][k] = 0;
    s_cd_lba[s_cd_n] = iso_listed();
    s_cd_size[s_cd_n] = it->size;
    s_cd_n++;
}

/* A recording or a song: from either drive's inventory (drive: 0 the one
 * FLOPOS started from, 1 the other, as fs_use) whole, or from a CD with
 * the others in its folder after it.  0: why. */
static int s_inv_drv;                    /* the drive the big file is read from */
int player_file(const char *path, int drive)
{
    const char *name = last_part(path);
    int kind = playable(name), i, at = -1;
    s_why = "";
    if (!kind) { s_why = "That is not something the player plays."; return 0; }
    if (!iso_path(path)) {
        FsItem it;
        int was = fs_use(drive), ok;
        ok = inv_stat(path, &it);
        if (ok && it.size > PL_DATA_SIZE) ok = inv_open(path, &s_invf);
        fs_use(was);
        if (!ok) { s_why = *inv_why() ? inv_why() : "There is nothing by that name."; return 0; }
        s_inv = it.size > PL_DATA_SIZE;  /* bigger than its data: read as it plays */
        s_inv_drv = drive;
        if (!take_whole(name, kind, it.size)) return 0;
        if (s_inv) { hand_over(0); return 1; }
        was = fs_use(drive);
        ok = inv_read(path, (u8 *)PL_DATA, PL_DATA_SIZE) == (int)it.size;
        fs_use(was);
        if (!ok) {
            s_why = "It will not read.";
            s_fn = 0;
            hand_over(0);                /* nothing: it stops */
            return 0;
        }
        hand_over(0);
        return 1;
    }
    /* The CD: the folder's music, in the disc's order. */
    {
        int k = (int)(name - path), j;
        if (k > INV_PATH) return 0;
        for (j = 0; j < k; j++) s_cd_dir[j] = path[j];
        s_cd_dir[k] = 0;
        s_cd_n = 0;
        s_cd_want = name; s_cd_at = -1;
        if (inv_list(s_cd_dir, cd_one, 0) < 0) { s_why = iso_why(); return 0; }
    }
    if (!load()) return 0;
    s_hold = 1;
    s_fn = 0; s_whole = 0; s_inv = 0;
    for (i = 0; i < s_cd_n; i++) {
        if (!s_cd_lba[i] || !s_cd_size[i]) continue;
        if (at < 0 && i == s_cd_at) at = (int)s_fn;
        s_flba[s_fn] = s_cd_lba[i]; s_fsize[s_fn] = s_cd_size[i]; s_fsong[s_fn] = (u8)(playable(s_cd_names[i]) == 2);
        keep_name((int)s_fn, s_cd_names[i]);
        s_fn++;
    }
    if (at < 0) { s_why = *iso_why() ? iso_why() : "That is not on the disc."; s_fn = 0; s_hold = 0; return 0; }
    hand_over((u32)at);
    return 1;
}

/* One already in memory (browzer's): copied into the player's data. */
int player_bytes(const u8 *p, u32 n, const char *name)
{
    int kind = playable(name);
    s_why = "";
    s_inv = 0;
    if (!take_whole(*name ? name : "a song", kind ? kind : 1, n)) return 0;
    memcpy8((void *)PL_DATA, p, n);
    hand_over(0);
    return 1;
}

/* Between frames (main.c): the piece of a big file the player asked for,
 * off the floppy, the disk or a CD.  Not while a floppy command or one on
 * the IDE channels is in flight (frames are drawn in their waits): asked
 * for again by the next frame after it. */
void player_feed(void)
{
    static int in;
    int ok, was;
    if (s_rq != 1 || !s_inv || in || fdc_busy() || ide_busy() || g_disk_flip) return;
    in = 1;
    was = fs_use(s_inv_drv);             /* the drive it is on: FLOPOS's own, or the other */
    ok = fs_read_at(&s_invf, s_rq_from, s_fb, s_rq_n);
    fs_use(was);
    if (s_rq == 1) s_rq = ok ? 2 : 3;
    in = 0;
}

/* PO_PAUSE, PO_STOP, PO_NEXT, PO_PREV, PO_SEEK (a: ms, signed). */
/* What a stop left off, so that pause-or-play starts it again there: a
 * CD track's place in the list or a file's, and how far in.  The jump
 * waits until the player has taken the start (one order at a time). */
void player_key(int o, int a)
{
    u32 f;
    if (!s_loaded || o < PO_PAUSE || o > PO_SEEK) return;
    f = irq_save();
    if (o == PO_PAUSE && !MAIL->state && s_last_kind) {     /* stopped: from where it stopped */
        order(s_last_kind == 1 ? PO_CD : PO_FILE, s_last_at);
        s_seek_owed = s_last_ms > 1000 ? s_last_ms : 0;
        s_last_kind = 0;
        s_rest = 40;
    } else if (o == PO_PAUSE && !MAIL->state && s_ever_kind) {   /* played to the end: from the first */
        order(s_ever_kind == 1 ? PO_CD : PO_FILE, 0);
        s_seek_owed = 0;
        s_rest = 40;
    } else if (o == PO_STOP && !MAIL->state) {
        s_last_kind = 0;                 /* stop again: the bar goes */
    } else if (MAIL->state) {
        u32 t = 0, n = MAIL->ntracks < PL_TRACKS ? MAIL->ntracks : PL_TRACKS, kind = MAIL->kind == 2 ? 2 : MAIL->kind ? 1 : 0;
        int past = 0;
        if (kind == 1) while (t < n && MAIL->num[t] != MAIL->track) t++;
        else t = MAIL->track;
        if (o == PO_NEXT && t + 1 >= n) { o = PO_STOP; past = 1; }   /* next after the last: a stop, and play starts the first */
        if (o == PO_STOP) {
            player_now(&s_last_pn);
            s_last_kind = kind;
            s_last_at = past ? 0 : kind == 1 ? (t < n ? t : 0) : MAIL->track;
            s_last_ms = past ? 0 : MAIL->pos_ms;
            a = 0;
        }
        order((u32)o, (u32)a);
    }
    irq_restore(f);
}

/* How it is going, read with care: the player writes it. */
void player_now(PlayerNow *p)
{
    u32 i;
    memset8(p, 0, sizeof *p);
    if (!s_loaded) {
        if (*s_why) for (i = 0; s_why[i] && i < sizeof p->why - 1; i++) p->why[i] = s_why[i];
        return;
    }
    p->state = MAIL->state <= 2 ? MAIL->state : 0;
    p->track = MAIL->track <= 99 ? MAIL->track : 0;
    p->len_ms = MAIL->len_ms;            /* any: an M4A of 4 GB can last a thousand hours */
    p->pos_ms = !p->len_ms || MAIL->pos_ms <= p->len_ms ? MAIL->pos_ms : p->len_ms;   /* len 0: not known */
    p->drive = MAIL->drive ? 1 : 0;
    p->about = p->len_ms && MAIL->about ? 1 : 0;
    for (i = 0; i < sizeof p->why - 1 && MAIL->why[i]; i++) p->why[i] = (u8)MAIL->why[i] >= 32 && (u8)MAIL->why[i] < 127 ? MAIL->why[i] : '?';
    p->why[i] = 0;
    p->kind = MAIL->kind == 2 ? 2 : MAIL->kind ? 1 : 0;
    if (p->kind == 2) {                  /* the player's word for its title, else the file's name */
        p->track = MAIL->track < s_fn ? MAIL->track : 0;
        for (i = 0; i < sizeof p->name - 1 && MAIL->title[i]; i++)
            p->name[i] = (u8)MAIL->title[i] >= 32 && (u8)MAIL->title[i] < 127 ? MAIL->title[i] : '?';
        p->name[i] = 0;
        if (!p->name[0] && p->track < s_fn)
            for (i = 0; s_fname[p->track][i]; i++) p->name[i] = (u8)s_fname[p->track][i] < 32 ? '?' : s_fname[p->track][i];
    }
}

/* Stopped by a key, so that Ctrl-Space plays on from there: how it was
 * then (state 0).  0: nothing to play on. */
int player_last(PlayerNow *p)
{
    if (!s_loaded || !s_last_kind || MAIL->state) return 0;
    memcpy8(p, &s_last_pn, sizeof *p);
    p->state = 0;
    return 1;
}

/* An app wants the card: the music stops for it. */
void player_yield(void)
{
    if (!s_loaded) return;
    if (MAIL->state) player_key(PO_STOP, 0);
    if (s_owns_card) { s_owns_card = 0; audio_close(); }   /* playing, or parked after it */
}
