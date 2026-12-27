/* ===========================================================================
 * fdc.c -- the floppy, spoken to by FLOPOS itself.
 *
 * Through the BIOS, a read stops the whole machine: the clock, and with it
 * the music, which then plays its last third of a second over and over
 * until the read is done.  Here the drive is asked, and while it turns the
 * clock goes on ticking, the card is filled and the keys are heard.
 *
 * The controller is the one every PC has had since the AT: its registers
 * at 0x3F0-0x3F7, its interrupt line 6, its bytes over DMA channel 2.  The
 * 430CDT's (a TC8565, inside Toshiba's own chip) is of the oldest kind,
 * with no queue for its bytes, so only the oldest commands are used:
 * specify, recalibrate, seek, sense, read, write, read ID.  The drive's
 * timings are the ones the BIOS keeps for it (the table behind
 * interrupt 1Eh).
 *
 * A read takes up to a whole cylinder, both sides, in one command (the
 * MT bit: side 0 to its last sector, then side 1 from its first), and
 * starts with whichever asked-for sector comes round next under the
 * head, as READ ID tells; the ones it passed are read after.  A head
 * that has just stepped has missed sector 1 (the step and the settle
 * outlast the gap behind sector 18), and waiting for sector 1 to come
 * round again cost a whole turn, a fifth of a second, on every cylinder.
 * Writes go a side at a time from the first sector asked for, as always.
 * (The commands, MT and READ ID: NEC's uPD765 datasheet.)
 *
 * disk.c asks here first.  When the controller does not answer at all,
 * twice, the BIOS does every read from then on; any other failure goes to
 * the BIOS for that one read.  So a floppy never reads worse than before.
 * ===========================================================================
 */
#include "flopos.h"
#include "io.h"

#define DOR  0x3F2                       /* drive, motor, reset            */
#define MSR  0x3F4                       /* ready for a byte, which way    */
#define DATA 0x3F5
#define CCR  0x3F7                       /* written: the rate; read: disk changed */

#define SPT 18
#define SEC_US 11111u                    /* a sector going by: 18 a turn of 200 ms */
#define BDA ((volatile u8 *)0x400)

static int s_state;                      /* 0 untried; 1 it answers; -1 the BIOS from now on */
static int s_noanswer;                   /* times it gave no answer at all  */
static volatile int s_irq;               /* its interrupt came              */
static int s_ready;                      /* reset, rate and timings given   */
static int s_cyl = -1;                   /* where the head is; -1 not known */
static int s_motor;                      /* turning                         */
static volatile u32 s_used;              /* when it was last asked (ms)     */
static int s_busy;
static u8  s_srt_hut = 0xDF, s_hlt_nd = 0x02, s_gap = 0x1B;   /* the usual 1.44 MB ones */
static u32 s_settle = 15, s_spin = 500;  /* ms */
static int s_nomt, s_mtbad;              /* both sides in one go refused here; times in a row */
static int s_noid;                       /* READ ID went unanswered once: not asked again */
static int s_rested = 1;                 /* the motor has stopped since fdc_rested last asked */
static const char *s_why;                /* what went unanswered last, for the wire */
static u8  s_st0;                        /* the last status a sense gave */
static int s_again;                      /* given back to FLOPOS once after the BIOS read it */

#ifdef FLOPOS_TEST
/* READ ID's answer made up, so that `floppycheck` goes through every way
 * a cylinder can be split. */
static int s_force_q;

/* `floppyturn`: the emulator's floppy, whose disk does not turn, given a
 * turning one's time, so the frames drawn in its waits cost what they
 * would on the laptop: a command's interrupt counts only once its first
 * sector has come round under the head and its last has passed (eighteen
 * a turn of 200 ms), a step takes its time, and READ ID answers with the
 * sector that is passing.  Kept in microseconds by the cycle counter. */
static int s_turn;
static u32 s_turn_due;
static int s_turn_wait;                  /* wait_irq also waits for s_turn_due */
static u32 us_now(void);
#define turn_now us_now
static u32 turn_at(u32 t, int s)         /* when sector s (0-17) next begins, at t or after */
{
    u32 ph = t % 200000u, b = (u32)s * SEC_US;
    return t + (b >= ph ? b - ph : 200000u - ph + b);
}
void fdc_turn(void)                     /* each time: turning; turning, no frames in its waits; neither */
{
    s_turn = (s_turn + 1) % 3;
    serial_printf("[disk] the floppy takes a turning disk's time: %s\n",
                  s_turn == 1 ? "yes" : s_turn == 2 ? "yes, with no frames in its waits" : "no");
}
#define BREATHE(l, late) do { if (s_turn != 2) disk_breathe(l, late); } while (0)

/* `floppyline`: the change line not looked at, as on a drive without one,
 * so that the check by the disk's own sectors (fs_check) is what tells. */
static int s_noline;
void fdc_noline(void)
{
    s_noline = !s_noline;
    serial_printf("[disk] the change line is %s\n", s_noline ? "ignored" : "looked at");
}

/* `floppymute`: FLOPOS's own reads and writes unanswered, as on the
 * laptop started from its card, so that the BIOS's way is what reads;
 * asked again, only until the BIOS has read the floppy once. */
static int s_mute;
void fdc_mute(void)
{
    s_mute = (s_mute + 1) % 3;
    serial_printf("[disk] the floppy controller is %s\n", !s_mute ? "heard" : s_mute == 1 ? "mute" : "mute until the BIOS reads");
}
#else
#define BREATHE(l, late) disk_breathe(l, late)
#endif

/* ---- where the disk is in its turn -------------------------------------
 * A command's wait counted only its own sectors, 11 ms each, as if the
 * first came round at once.  It does when READ ID chose it, but a read of
 * one sector right behind the one before had just missed it and waited
 * the whole turn: 196 ms on the laptop, with no frame, the wait thought
 * over in 11.  So the last moment a sector was known to begin under the
 * head is kept -- the one after a command's last, as its interrupt comes;
 * the one whose ID READ ID has just read -- and from it, when an asked-for
 * sector comes round.  The disk turns at 300 a minute, 1.5% either way
 * (TEAC's FD-05HF), so the guess is held 3 ms and a fiftieth of the time
 * since short, and not made 3 s on or once the motor has stopped.  The
 * clock: microseconds, by the cycle counter. */
static u32 s_us, s_us_tsc;
static u32 us_now(void)
{
    u32 d = tsc32() - s_us_tsc, us = g_cpu_mhz ? d / g_cpu_mhz : 0;
    s_us_tsc += us * g_cpu_mhz;
    s_us += us;
    return s_us;
}
static volatile u32 s_irq_tsc;           /* when the controller's interrupt came */
static u32 irq_us(void)
{
    u32 now = us_now();
    return g_cpu_mhz ? now - (tsc32() - s_irq_tsc) / g_cpu_mhz : now;
}
static int s_rot_i = -1;                 /* the sector (0-17) that began at s_rot_at; -1 not known */
static u32 s_rot_at;
static void rot_mark(int i, u32 at) { s_rot_i = i % SPT; s_rot_at = at; }

/* ms surely to go before sector x (0-35) begins under the head; 0 not
 * known, or too near to tell whether it comes now or a turn on. */
static u32 rot_wait(int x)
{
    u32 el, off, w, m;
    if (s_rot_i < 0 || !g_cpu_mhz) return 0;
    el = us_now() - s_rot_at;
    if (el > 3000000u) return 0;
    off = (u32)((x % SPT - s_rot_i + SPT) % SPT) * SEC_US;
    w = (off + 200000u - el % 200000u) % 200000u;
    m = 3000u + el / 50u;
    return w > m && w + m < 200000u ? (w - m) / 1000u : 0;
}

/* A read split in two (`once`) has its second command given by the
 * interrupt that ends the first, so it is never late, whatever the
 * processor is doing then -- a frame, most likely.  Given in the gap
 * behind sector 18 (12 ms) or between two others, a moment late would
 * cost a whole turn of the disk, a fifth of a second. */
static volatile int s_chain;             /* 1 armed; 2 the second is under way; -1 the first failed; -2 no answer */
static u8  s_chain_cmd[9];
static u32 s_chain_off, s_chain_n;
static u8  s_chain_res[7];               /* the first command's results */
static void dma(u32 off, u32 n, int write);
static int dma_done(void);
static int read_ok(const u8 *r);

/* The controller's bytes from inside its interrupt: no clock to time out
 * by there, so a count (an ISA read is about a microsecond). */
static int byte_now(u8 *b, int give)
{
    u32 k;
    for (k = 0; k < 20000; k++) {
        u8 m = (u8)(inb(MSR) & 0xC0);
        if (m == (give ? 0xC0 : 0x80)) {
            if (give) *b = inb(DATA); else outb(DATA, *b);
            return 1;
        }
    }
    return 0;
}

void fdc_irq(void)
{
    int i;
    s_irq_tsc = tsc32();
    if (s_chain == 1) {
        for (i = 0; i < 7; i++) if (!byte_now(&s_chain_res[i], 1)) { s_chain = -2; s_irq = 1; return; }
        if (!read_ok(s_chain_res) || !dma_done()) { s_chain = -1; s_irq = 1; return; }
        dma(s_chain_off, s_chain_n * 512u, 0);
        for (i = 0; i < 9; i++) if (!byte_now(&s_chain_cmd[i], 0)) { s_chain = -2; s_irq = 1; return; }
        s_chain = 2;                     /* its own interrupt ends the wait */
        return;
    }
    s_irq = 1;
}

/* The BIOS's own table for the drive, if it is the 1.44 MB one. */
static void timings(void)
{
    u32 v = *(volatile u32 *)0x78;       /* interrupt 1Eh: segment and offset */
    const volatile u8 *t = (const volatile u8 *)(((v >> 16) << 4) + (v & 0xFFFF));
    if (t[3] != 2 || t[4] != SPT) return;
    s_srt_hut = t[0];
    s_hlt_nd = (u8)(t[1] & 0xFE);        /* bit 0 clear: by DMA */
    if (t[5]) s_gap = t[5];
    if (t[9] >= 8 && t[9] <= 50) s_settle = t[9];
    if (t[10] >= 2 && t[10] <= 8) s_spin = (u32)t[10] * 125u;
}

/* Waiting: the clock keeps the card filled meanwhile, and frames are
 * drawn (main.c disk_breathe): the screen and the HUD move while the motor
 * comes up to speed and the disk turns under a command, and the network
 * is answered.  A frame only where it surely fits before the wait's end,
 * so the disk never waits on one; between commands -- a step and a settle,
 * about 20 ms -- only after `late` ms with none (150).  Nothing in it
 * touches a disk: the music's next piece (player_feed) waits until this
 * command is done (s_busy), since it would want the floppy, or its DMA
 * channel and the buffer at 0x70000, which this command has. */
#ifdef FLOPOS_TEST
/* A wait of 150 ms or more that drew no frame where frames may come:
 * which, and why (test builds; the HUD's [gap] lines say only where). */
static void no_frames(const char *what, u32 t0, u32 n0, u32 sure, u32 late)
{
    u32 gone = ms_now() - t0;
    if (gone >= 150 && frames_drawn() == n0 && s_turn != 2 && frames_may())
        serial_printf("[disk] %s: %u ms, no frame (sure %u ms, late %u, longest frame %u ms)\n",
                      what, gone, sure, late, frame_peak());
}
#define NO_FRAMES(w, t0, n0, s, l) no_frames(w, t0, n0, s, l)
#else
#define NO_FRAMES(w, t0, n0, s, l) do { } while (0)
#endif

static void pause_ms(u32 ms, u32 late)
{
    u32 t0 = ms_now(), gone;
#ifdef FLOPOS_TEST
    u32 n0 = frames_drawn();
#endif
    while ((gone = ms_now() - t0) < ms) {
        BREATHE(ms - gone, late);
        if (ms_now() - t0 < ms) __asm__ __volatile__("sti; hlt");
    }
    NO_FRAMES("a pause", t0, n0, ms, late);
}

static int send(u8 b)
{
    u32 t0 = ms_now();
    while ((inb(MSR) & 0xC0) != 0x80)    /* ready, and taking */
        if (ms_now() - t0 > 100) return 0;
    outb(DATA, b);
    return 1;
}

static int get(u8 *b)
{
    u32 t0 = ms_now();
    while ((inb(MSR) & 0xC0) != 0xC0)    /* ready, and giving */
        if (ms_now() - t0 > 100) return 0;
    *b = inb(DATA);
    return 1;
}

/* Up to ms for the controller's interrupt; frames where they fit in the
 * `sure` ms of it surely still to come, or after `late` as in pause_ms. */
static int wait_irq(u32 ms, u32 sure, u32 late)
{
    u32 t0 = ms_now(), gone;
#ifdef FLOPOS_TEST
    u32 n0 = frames_drawn();
    while (!s_irq || (s_turn_wait && (s32)(turn_now() - s_turn_due) < 0)) {
#else
    while (!s_irq) {
#endif
        gone = ms_now() - t0;
        if (gone > ms) break;
        if (gone < sure || late) BREATHE(gone < sure ? sure - gone : 0, late);
        if (!s_irq) __asm__ __volatile__("sti; hlt");
    }
#ifdef FLOPOS_TEST
    s_turn_wait = 0;
#endif
    NO_FRAMES("an interrupt's wait", t0, n0, sure, late);
    if (!s_irq) return 0;
    s_irq = 0;
    return 1;
}

static int sense(u8 *st0, u8 *pcn)
{
    return send(0x08) && get(st0) && get(pcn) && ((s_st0 = *st0), 1);
}

/* The motor, and where the BIOS keeps track of it, so that a trip through
 * the BIOS afterwards finds the drive as it is. */
static void motor(int on)
{
    outb(DOR, (u8)(on ? 0x1C : 0x0C));   /* drive 0, DMA and interrupt on, not reset */
    BDA[0x3F] = (u8)(on ? (BDA[0x3F] | 0x01) : (BDA[0x3F] & 0xF0));
    BDA[0x40] = on ? 37 : 0;             /* the BIOS's own count to switching it off */
    s_motor = on;
    s_rested |= !on;                     /* stood still: a disk may have been swapped unseen (fs_check) */
    s_rot_i = -1;                        /* stopped, or coming up to speed: where it is, not known */
}

static int spin(void)
{
    s_used = ms_now();
    if (s_motor) return 1;
    motor(1);
    pause_ms(s_spin, 150);
    return 1;
}

/* The controller's 16-byte store turned on (CONFIGURE), so a sector's
 * bytes may wait for the DMA up to 10 bytes' time -- 160 us -- not one.
 * Without it the card's DMA, on channel 1, ahead of the floppy's 2, left
 * every read short ("overrun") while music played; the BIOS then read at
 * 1.6 s a time and the card went round its loop unfed.  A controller that
 * does not know the command says so in one byte (the laptop's: there the
 * DMA controller's turn-about, audio.c loop_dma, keeps the floppy fed). */
static void fifo_on(void)
{
    static int said;
    u32 t0;
    u8 st;
    if (!send(0x13)) return;
    t0 = ms_now();
    while (!(inb(MSR) & 0x80)) if (ms_now() - t0 > 100) return;
    if (inb(MSR) & 0x40) {               /* wants to give: "invalid", no FIFO here */
        (void)get(&st);
        if (!said++) serial_printf("[disk] the floppy controller has no FIFO\n");
        return;
    }
    if (send(0x00) && send(0x1A) && send(0x00) && !said++)   /* FIFO on, no polling, threshold 10 */
        serial_printf("[disk] the floppy controller's FIFO is on\n");
}

static int reset(void)
{
    int i;
    u8 st0, pcn;
    irq_unmask(6);
    s_irq = 0;
    outb(DOR, (u8)(s_motor ? 0x18 : 0x08));    /* held in reset */
    for (i = 0; i < 8; i++) io_wait();
    outb(DOR, (u8)(s_motor ? 0x1C : 0x0C));
    if (!wait_irq(500, 0, 0)) return 0;
    for (i = 0; i < 4; i++) if (!sense(&st0, &pcn)) return 0;   /* one for each drive it could have */
    outb(CCR, 0x00);                     /* 500 kbit a second: 1.44 MB */
    if (!send(0x03) || !send(s_srt_hut) || !send(s_hlt_nd)) return 0;
    fifo_on();
    s_cyl = -1;
    s_ready = 1;
    BDA[0x3E] &= 0xFE;                   /* the BIOS: drive 0 to be recalibrated before its next trip */
    return 1;
}

/* To track 0: an 80-track drive may need two, the controller stepping 77
 * at most each time. */
static int recalibrate(void)
{
    int k;
    u8 st0, pcn;
    for (k = 0; k < 2; k++) {
        s_irq = 0;
        if (!send(0x07) || !send(0x00)) return 0;
        if (!wait_irq(3000, 0, 150) || !sense(&st0, &pcn)) return 0;   /* from where, not known */
        if (!(st0 & 0xC0) && pcn == 0) { s_cyl = 0; return 1; }
    }
    return -1;
}

static int seek(int cyl, int head)
{
    u8 st0, pcn;
    u32 steps = (u32)(cyl > s_cyl ? cyl - s_cyl : s_cyl - cyl);
    if (s_cyl == cyl) return 1;
    s_irq = 0;
    if (!send(0x0F) || !send((u8)(head << 2)) || !send((u8)cyl)) return 0;
    /* a step takes 16 - SRT ms at 500 kbit a second (NEC's uPD765 datasheet) */
#ifdef FLOPOS_TEST
    if (s_turn) { s_turn_due = turn_now() + steps * (16u - (s_srt_hut >> 4)) * 1000u; s_turn_wait = 1; }
#endif
    if (!wait_irq(3000, steps * (16u - (s_srt_hut >> 4)), 150) || !sense(&st0, &pcn)) return 0;
    if ((st0 & 0xC0) || pcn != cyl) { s_cyl = -1; return -1; }
    s_cyl = cyl;
    pause_ms(s_settle, 150);             /* the head, still swaying */
    return 1;
}

/* DMA channel 2: n bytes at DISK_BUF + off, into memory (read) or out of
 * it.  A whole cylinder is 18 KB: 0x70000 to 0x74800, inside one 64 KB
 * page, as the channel needs. */
static void dma(u32 off, u32 n, int write)
{
    u32 a = (u32)DISK_BUF + off, f = irq_save();   /* the flip-flop is the card's too */
    outb(0x0A, 0x06);                    /* mask channel 2 */
    outb(0x0C, 0x00);
    outb(0x0B, (u8)(write ? 0x4A : 0x46));   /* single, once, out of / into memory */
    outb(0x04, (u8)a); outb(0x04, (u8)(a >> 8));
    outb(0x81, (u8)(a >> 16));
    outb(0x0C, 0x00);
    outb(0x05, (u8)(n - 1)); outb(0x05, (u8)((n - 1) >> 8));
    outb(0x0A, 0x02);                    /* unmask */
    irq_restore(f);
}

/* All of it moved: the channel's count has run out (0xFFFF). */
static int dma_done(void)
{
    u32 f = irq_save();
    u8 lo, hi;
    outb(0x0C, 0x00);
    lo = inb(0x05); hi = inb(0x05);
    irq_restore(f);
    return lo == 0xFF && hi == 0xFF;
}

/* A data command's nine bytes: n sectors from x (0-35 across the
 * cylinder: side 0's eighteen, then side 1's).  A read that starts on
 * side 0 and goes past its end carries on into side 1 by itself (MT). */
static void command_bytes(u8 *c, int cyl, int x, int n, int write)
{
    int head = x / SPT, mt = !write && x < SPT && x + n > SPT;
    c[0] = (u8)(write ? 0x45 : mt ? 0xE6 : 0x66);   /* MFM; a read passes over deleted sectors */
    c[1] = (u8)(head << 2); c[2] = (u8)cyl; c[3] = (u8)head; c[4] = (u8)(x % SPT + 1);
    c[5] = 2; c[6] = SPT; c[7] = s_gap; c[8] = 0xFF;
}

/* Done with every byte moved -- or stopped at the track's end, the count
 * and the track run out together. */
static int read_ok(const u8 *r)
{
    return ((r[0] & 0xC0) == 0 && !r[1] && !r[2]) || ((r[0] & 0xC0) == 0x40 && r[1] == 0x80 && !r[2]);
}

static int said_no(const u8 *r, int cyl, const u8 *c, int write)
{
    serial_printf("[disk] floppy %s at %d/%d/%d: %x %x %x\n", write ? "write" : "read",
                  cyl, (int)c[3], (int)c[4], (u32)r[0], (u32)r[1], (u32)r[2]);
    return 0;
}

/* One command: n sectors from x into DISK_BUF + off; then, for a read
 * with n2, n2 more from x2 into DISK_BUF + off2, given by the interrupt
 * (s_chain).  1 done; 0 the disk said no; -1 no answer; -2 locked against
 * writing. */
static int command(int cyl, int x, int n, int write, u32 off, int x2, int n2, u32 off2)
{
    u8 r[7], c[9];
    int i;
    u32 sure, at;
    command_bytes(c, cyl, x, n, write);
    if (n2) {
        command_bytes(s_chain_cmd, cyl, x2, n2, 0);
        s_chain_off = off2; s_chain_n = (u32)n2;
    }
    dma(off, (u32)n * 512u, write);
    s_irq = 0;
    s_chain = n2 ? 1 : 0;
    for (i = 0; i < 9; i++) if (!send(c[i])) { s_chain = 0; return -1; }
    /* A sector goes by in 11.1 ms, 18 a turn of 200: the wait is the turn
     * to the first (rot_wait), its sectors, and for a second command the
     * ones gone by between.  Frames during a read only: a read that came
     * short says so and is read again, while a write kept waiting for its
     * bytes can say nothing (disk.c). */
    sure = write ? 0 : rot_wait(x) + (u32)(n + n2 + (n2 ? (x2 % SPT - (x + n) % SPT + SPT) % SPT : 0)) * 11u;
#ifdef FLOPOS_TEST
    if (s_turn) {
        u32 t = turn_now();
        s_turn_due = turn_at(t, x % SPT) + (u32)n * SEC_US;
        if (n2) s_turn_due = turn_at(s_turn_due, x2 % SPT) + (u32)n2 * SEC_US;
        s_turn_wait = 1;
    }
#endif
    i = wait_irq(2000 + (n2 ? 1000u : 0u), sure, 0);
    if (s_chain == -1) { s_chain = 0; return said_no(s_chain_res, cyl, c, 0); }
    if (s_chain == -2 || s_chain == 1) i = 0;   /* no answer, or not even to the first */
    s_chain = 0;
    if (!i) return -1;
    at = irq_us();                       /* done: the sector after its last has just begun */
#ifdef FLOPOS_TEST
    if (s_turn) at = s_turn_due;
#endif
    for (i = 0; i < 7; i++) if (!get(&r[i])) return -1;
    if (r[1] & 0x02) return -2;
    if (read_ok(r) && dma_done()) { rot_mark(n2 ? x2 + n2 : x + n, at); return 1; }
    return said_no(r, cyl, n2 ? s_chain_cmd : c, write);
}

/* The number of the sector whose ID has just gone under the head (READ
 * ID); 0 not known; -1 the controller did not answer. */
static int under_head(int cyl, int head)
{
    u8 r[7];
    int i;
#ifdef FLOPOS_TEST
    if (s_force_q) return s_force_q;
#endif
    if (s_noid) return 0;
#ifdef FLOPOS_TEST
    if (s_turn) {                        /* the next sector's ID, as it comes round */
        u32 t = turn_now(), k = (t % 200000u + SEC_US - 1) / SEC_US % SPT, due = turn_at(t, (int)k) + 400;
        while ((s32)(turn_now() - due) < 0) { }
        rot_mark((int)k, due - 400);
        return (int)k + 1;
    }
#endif
    s_irq = 0;
    if (!send(0x4A) || !send((u8)(head << 2)) || !wait_irq(1000, 0, 0)) return -1;   /* the read must follow at once */
    for (i = 0; i < 7; i++) if (!get(&r[i])) return -1;
    if ((r[0] & 0xC0) || r[3] != cyl || r[6] != 2 || r[5] < 1 || r[5] > SPT) return 0;
    rot_mark(r[5] - 1, irq_us());        /* its ID just read: that sector has begun */
    return r[5];
}

/* One try at sectors a to a+count-1 of a cylinder (0-35, never both
 * sides for a write), into DISK_BUF + off in their order.  A read begins
 * with the asked-for sector that comes round next and fetches the ones
 * before it afterwards, the controller told where to put each.  Not when
 * that second command would have to be given in the 1.6 ms between two
 * sectors (exactly eighteen asked for, starting mid-side): missed, it
 * would cost a turn.  Behind sector 18 there are 12 ms.  Same results as
 * `command`. */
static int once(int cyl, int a, int count, int write, u32 off)
{
    int x = a, b = a + count;
    /* Not answered, or the head not where it was sent (no track 0 seen):
     * the drive or the controller, not the disk. */
    s_why = "reset";
    if (!s_ready && !reset()) return -1;
    s_why = "recalibrate";
    if (s_cyl < 0 && recalibrate() <= 0) return -1;
    s_why = "seek";
    if (seek(cyl, a / SPT) <= 0) return -1;
    s_why = write ? "write" : "read";
#ifdef FLOPOS_TEST
    if (s_mute) return -1;
#endif
    if (!write && count > 1) {
        int q = under_head(cyl, a / SPT), n = q % SPT;   /* n: the next one round, 0-17 */
        if (q < 0) {
            s_noid = 1;
            serial_printf("[disk] the floppy controller did not answer READ ID: reads start at their first sector\n");
            return -1;
        }
        if (q && (a % SPT != b % SPT || b % SPT == 0)) {
            if (n > a && n < b) x = n;
            else if (SPT + n > a && SPT + n < b) x = SPT + n;
        }
    }
    if (x == a) return command(cyl, a, count, write, off, 0, 0, 0);
    return command(cyl, x, b - x, 0, off + (u32)(x - a) * 512u, a, x - a, off);
}

int fdc_busy(void) { return s_busy; }

int fdc_usable(void)
{
    u32 f;
    __asm__ __volatile__("pushfl; popl %0" : "=r"(f));
    return s_state >= 0 && (f & 0x200) && !g_irq_depth && (BOOTINFO_DRIVE == 0 || disk_is_hard());
}

/* Up to three tries.  Both sides in one go that fails is tried again a
 * side at a time; when that is what works twice running, the controller
 * gets one side a command from then on. */
static int attempt(int cyl, int a, int count, int write)
{
    int tries, r = 0, cross = !write && a < SPT && a + count > SPT;
    for (tries = 0; tries < 3; tries++) {
        if (cross && (s_nomt || tries)) {
            r = once(cyl, a, SPT - a, 0, 0);
            if (r == 1) r = once(cyl, SPT, a + count - SPT, 0, (u32)(SPT - a) * 512u);
            if (r == 1 && !s_nomt && ++s_mtbad >= 2) {
                s_nomt = 1;
                serial_printf("[disk] the floppy controller reads one side at a time\n");
            }
        } else {
            r = once(cyl, a, count, write, 0);
            if (r == 1 && cross) s_mtbad = 0;
        }
        if (r == 1 || r == -2) break;
        if (r == -1 && ++s_noanswer >= 2) {
            s_state = -1;
            serial_printf("[disk] the floppy controller does not answer FLOPOS (%s, %x): the BIOS reads it from now on\n",
                          s_why, (u32)s_st0);
            break;
        }
        s_cyl = -1;                      /* to track 0 and back again */
        if (tries == 1 || r == -1) s_ready = 0;   /* and the controller started afresh */
    }
    return r;
}

/* The disk-changed line: bit 7 of the register at 0x3F7 (DIR, Intel's
 * 82077AA datasheet), read with the drive selected and its motor on (DOR
 * 1Ch).  The drive sets it when the disk comes out and holds it until the
 * head steps with a disk in.  Set: the head is stepped once, so it is
 * clear again for next time; 1. */
static int line(void)
{
#ifdef FLOPOS_TEST
    if (s_noline) return 0;
#endif
    if (!(inb(CCR) & 0x80)) return 0;
    if (s_ready || reset()) {
        if (s_cyl < 0) (void)recalibrate();
        (void)seek(s_cyl ? 0 : 1, 0);
    }
    return 1;
}

int fdc_rested(void) { int r = s_rested; s_rested = 0; return r; }

/* count sectors from lba, through DISK_BUF: a read within one cylinder
 * (both sides, up to 36), a write within one side.  1 done; 0 not done
 * here (the BIOS may try, a side at a time); -2 locked against writing;
 * -3 a write not done: another floppy is in the drive. */
int fdc_transfer(u32 lba, int count, int write)
{
    int cyl = (int)(lba / (2 * SPT)), a = (int)(lba % (2 * SPT)), r;
    if (count < 1 || a + count > 2 * SPT || (write && a / SPT != (a + count - 1) / SPT)) return 0;
    if (!fdc_usable() || s_busy) return 0;
    s_busy = 1;
    if (!s_state) timings();
    spin();
    /* Another floppy since the last command: what was read of the old one
     * must not be written by (disk.c).  Not this write, then. */
    if (line()) {
        g_swapped = 1;
        if (write) { s_busy = 0; return -3; }
    }
    r = attempt(cyl, a, count, write);
    if (r == 1) {
        if (!s_state) serial_printf("[disk] the floppy, read by FLOPOS itself: motor %u ms, settle %u ms, step %x\n",
                                    s_spin, s_settle, (u32)s_srt_hut);
        s_state = 1; s_noanswer = 0;
    } else s_cyl = -1, s_ready = 0;     /* the BIOS may have it next */
    s_used = ms_now();
    s_busy = 0;
    return r == 1 ? 1 : r == -2 ? -2 : 0;
}

#ifdef FLOPOS_TEST
void fdc_force(int q) { s_force_q = q; }
#endif

/* Is there a floppy in the drive?  Its change line says "changed" until
 * the head has stepped with a disk in, so it is stepped once and asked
 * again.  -1: not known here, the controller not answering or the BIOS's
 * now (fdc_in and fdc_space then read the first sector to tell). */
static int disk_in(void)
{
    int in;
    if (!fdc_usable() || s_busy) return -1;
    s_busy = 1;
    if (!s_state) timings();
    spin();
    in = s_ready || reset() ? 1 : -1;
    if (in > 0 && line()) { g_swapped = 1; in = !(inb(CCR) & 0x80); }   /* a floppy the inventory reads (fs_use) */
    s_used = ms_now();
    s_busy = 0;
    return in;
}

int fdc_in(void) { int r = disk_in(); return r >= 0 ? r : disk_floppy(0, 1); }

/* A floppy's room, while FLOPOS runs from the hard disk: its FAT12 read
 * and the free clusters counted, in sectors.  0 when there is none to read. */
int fdc_space(u32 *free_s, u32 *total_s)
{
    const u8 *b = (const u8 *)DISK_BUF;
    static u8 fat[9 * 512];
    u32 spc, res, nfat, rootn, sectors, spf, data, clusters, c, n = 0;
    if (!disk_in() || !disk_floppy(0, 1)) return 0;
    if (b[11] != 0 || b[12] != 2) return 0;                     /* 512 bytes a sector */
    spc = b[13]; res = (u32)b[14] | ((u32)b[15] << 8); nfat = b[16];
    rootn = (u32)b[17] | ((u32)b[18] << 8); sectors = (u32)b[19] | ((u32)b[20] << 8);
    spf = (u32)b[22] | ((u32)b[23] << 8);
    if (!spc || res < 1 || !nfat || !spf || spf > 9 || res + spf > SPT || sectors < res + nfat * spf) return 0;
    if (!disk_floppy(res, (int)spf)) return 0;
    memcpy8(fat, b, spf * 512);
    data = res + nfat * spf + (rootn * 32 + 511) / 512;
    clusters = (sectors - data) / spc;
    if (clusters + 2 > spf * 512 * 2 / 3) clusters = spf * 512 * 2 / 3 - 2;
    for (c = 2; c < clusters + 2; c++) {
        u32 o = c + c / 2, v = (u32)fat[o] | ((u32)fat[o + 1] << 8);
        if (!((c & 1) ? v >> 4 : v & 0xFFF)) n++;
    }
    *free_s = n * spc;
    *total_s = clusters * spc;
    return 1;
}

/* From the timer: the motor off once it has stood idle two seconds. */
void fdc_tick(void)
{
    if (s_motor && !s_busy && ms_now() - s_used > 2000) motor(0);
}

/* Before a trip through the BIOS: it starts the drive its own way. */
void fdc_to_bios(void)
{
    if (s_motor) motor(0);
    s_cyl = -1;
    s_ready = 0;
    BDA[0x3E] &= 0xFE;
}

/* After one: it left the motor turning, and its clock, which would have
 * stopped it, stands still now; ours does that.  It read the floppy
 * where FLOPOS's own commands went unanswered: the BIOS may have woken
 * the drive in its own way (Toshiba's, not written down), so FLOPOS
 * tries once more. */
void fdc_from_bios(int ok)
{
    s_motor = 1;
    s_used = ms_now();
    s_cyl = -1;
    s_ready = 0;
    if (ok && s_state < 0 && !s_again++) s_state = s_noanswer = s_noid = 0;
#ifdef FLOPOS_TEST
    if (ok && s_mute == 2) s_mute = 0;
#endif
}
