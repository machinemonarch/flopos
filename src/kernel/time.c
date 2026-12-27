/* ===========================================================================
 * time.c -- PIT channel 0 as the system heartbeat.
 *
 * 250Hz: fine enough to sequence sixteenth notes at any sane tempo and to
 * time frames in 4ms steps, coarse enough that the interrupt costs nothing
 * on a 120MHz Pentium.  Channel 2 is left alone for the speaker.
 *
 * The chip itself interrupts 1000 times a second, and every fourth of
 * those is the tick.  The other three are for the network card, which
 * holds only a few kilobytes: at 10 Mbit a full one arrives every 1.2 ms,
 * so it is emptied every millisecond, before it can overflow.
 * ===========================================================================
 */
#include "flopos.h"
#include "io.h"

#define PIT_HZ   1193182u
#define PIT_CH0  0x40
#define PIT_CMD  0x43
#define IRQ_HZ   1000                    /* interrupts; a tick every fourth */

volatile u32 g_ticks = 0;

void time_init(void)
{
    u32 div = PIT_HZ / IRQ_HZ;           /* 1193 -> 1000.15 Hz             */

    outb(PIT_CMD, 0x34);                 /* ch0, lo/hi, mode 2 rate gen    */
    outb(PIT_CH0, (u8)(div & 0xFF));
    outb(PIT_CH0, (u8)(div >> 8));
}

/* The tripwire: a known number far down the stack, well below anything
 * the stack should ever reach (it starts at 0x8F000 and grows down; this
 * is 104 KB lower, just above the disk's and the video BIOS's buffers).
 * If it ever changes, something has run wild, and it is better to stop
 * and say so than to carry on over damaged memory.  It prevents nothing;
 * it makes the damage visible. */
#define TRIPWIRE   ((volatile u32 *)0x00075000)
#define TRIP_VALUE 0x57A7CA75u
static int s_trip_set;
u32 g_fill_cycles, g_conv_cycles;   /* and the pitch converter's (audio.c) */
u32 g_fill_cycles_unused;                       /* the card's fill, counted for the wire's [player] line */

static volatile u32 s_irq_tsc;           /* the cycle counter when the timer last interrupted */

void timer_irq(void)
{
    static u32 sub;
    if (g_cpu_mhz) s_irq_tsc = tsc32();  /* the referee's evidence (clock_watch) */
    net_tick();
    snd_key();                           /* gibson: at once, not on the next tick */
    if (++sub < IRQ_HZ / TICK_HZ) return;
    sub = 0;
    g_ticks++;
#ifdef FLOPOS_TEST
    {   /* how often apps knock on the wall's door, once a second */
        extern u32 g_wall_asks;
        static u32 was, n;
        if (++n >= TICK_HZ) { n = 0; if (g_wall_asks != was) serial_printf("[wall] %u asks in a second\n", g_wall_asks - was); was = g_wall_asks; }
    }
#endif
    if (!s_trip_set) { TRIPWIRE[0] = TRIP_VALUE; TRIPWIRE[1] = ~TRIP_VALUE; s_trip_set = 1; }
    else if (TRIPWIRE[0] != TRIP_VALUE || TRIPWIRE[1] != ~TRIP_VALUE) {
        s_trip_set = 0;
        g_panic_note = "The stack ran over its tripwire.";
        __asm__ volatile ("ud2");        /* stop, by way of the crash screen */
    }
    snd_tick();
    fdc_tick();
    {
        u32 c0 = g_cpu_mhz ? tsc32() : 0;
        audio_tick();
        if (g_cpu_mhz) g_fill_cycles += tsc32() - c0;
    }
}

void clock_watch(void);

/* Nothing to do until the next interrupt (a millisecond at most): the
 * processor halts, and the time halted is counted as idle for the HUD. */
void idle_wait(void)
{
    u32 a = g_cpu_mhz ? tsc32() : 0, i0 = g_irq_cycles;
    __asm__ __volatile__("sti; hlt");
    /* Halted, less what the interrupt that ended it did: that was work. */
    if (g_cpu_mhz) g_idle_cycles += (tsc32() - a) - (g_irq_cycles - i0);
}

/* ticks * 4 exactly; at 250Hz one tick is 4ms.
 *
 * Every wait in FLOPOS asks this what time it is, which makes it the one
 * place a stopped clock can be caught without touching every loop that
 * waits.  It only referees when interrupts are meant to be on: with them
 * off -- inside an interrupt handler, or on the way through the BIOS --
 * the tick is supposed to be standing still. */
#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
static u32 s_watch_from;                 /* who asked last: said with a restart */
#endif
u32 ms_now(void)
{
    u32 f;
    __asm__ __volatile__("pushfl; popl %0" : "=r"(f));
#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
    s_watch_from = (u32)__builtin_return_address(0);
#endif
    if (f & 0x200) clock_watch();
    return g_ticks << 2;
}

/* ---- the clock, and keeping it honest -----------------------------------
 * Everything that waits in FLOPOS waits on the tick.  That made a stopped
 * timer the worst failure the machine could have: not a crash with a
 * message, but every delay, every frame and every timeout waiting forever
 * for a tick that was never coming.  The cycle counter keeps running no
 * matter what the interrupt controllers are doing, so it is the referee:
 * if it says the timer has not interrupted for a tenth of a second while
 * interrupts were on, the timer is restarted rather than believed.
 *
 * Judged by the interrupt, not by the tick.  The tick is every fourth
 * interrupt, and time with interrupts held off (by our own code, or by the
 * laptop's BIOS behind our back) is lost, not owed: when interrupts come
 * on again, only one is waiting, however long it was.  So after any
 * stretch of a tenth of a second with them off, the tick had stood still
 * that long and, three times in four, still did after the one interrupt:
 * a running timer was "restarted", the keys typed meanwhile thrown away,
 * several times a second while the laptop brought the network card up or
 * did a secure handshake with music playing. */
static u32 s_restarts;
u32 clock_restarts(void) { return s_restarts; }

/* Time the BIOS had the machine, which our tick never saw. */
void clock_credit_cycles(u32 cycles)
{
    if (!g_cpu_mhz) return;
    g_ticks += cycles / (g_cpu_mhz * (1000000u / TICK_HZ));
}

/* After the BIOS had the machine: the controllers were set up afresh,
 * which forgets an interrupt already waiting, and the next comes within a
 * millisecond -- from now, not from before the call. */
void clock_rebase(void)
{
    if (g_cpu_mhz) s_irq_tsc = tsc32();
}

/* Put the timer and the interrupt controllers back the way the kernel
 * wants them, and say so down the wire -- this should never be needed,
 * and if it ever is, that is worth knowing. */
void clock_restart(void)
{
    u32 f = irq_save();
#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
    u8 isr, irr, imr;
    u32 gap = g_cpu_mhz ? (tsc32() - s_irq_tsc) / (g_cpu_mhz * 1000u) : 0;
    outb(0x20, 0x0B); isr = inb(0x20);   /* in service */
    outb(0x20, 0x0A); irr = inb(0x20);   /* asked for */
    imr = inb(0x21);
#endif

    pic_to_kernel();
    time_init();
    kbd_drain();
    serial_drain();
    clock_rebase();
    s_restarts++;
    irq_restore(f);

    serial_print("[clock] the timer had stopped; it has been restarted\n");
#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
    serial_printf("[clock] no timer interrupt for %u ms; in service %x, asked %x, masked %x, depth %d, from %x\n",
                  gap, isr, irr, imr, g_irq_depth, s_watch_from);
#endif
}

/* Called from anything that asks the time, only while interrupts are on.
 * The timer interrupts every millisecond; a hundred milliseconds of cycles
 * with none means it has stopped, not that it is running late.  The two
 * are read with interrupts held off, so nothing comes between them (the
 * sound's refill asks the time from inside the timer's own interrupt); a
 * stale answer is asked again with interrupts let in first, because a
 * pause by the BIOS in the middle (its own time, taken behind our back)
 * leaves the timer's interrupt waiting, and it is taken then. */
void clock_watch(void)
{
    u32 lim, last, now;
    int look;

    if (!g_cpu_mhz) return;
    lim = g_cpu_mhz * 100000u;
    for (look = 0; look < 2; look++) {
        u32 f = irq_save();              /* the two read together; interrupts let in between looks */
        last = s_irq_tsc;
        now = tsc32();
        if (!last) s_irq_tsc = last = now;        /* the counter only just measured */
        irq_restore(f);
        if (now - last <= lim) return;
    }
    clock_restart();
}

/* Waits on the tick, refereed by the cycle counter.  If the tick has not
 * arrived when the counter says the whole wait is over and then some, the
 * wait ends anyway, and the referee says whether the timer stopped: a
 * delay that is a little long is a nuisance, and one that never ends is
 * the whole machine. */
/* For waits on hardware, which may run inside an interrupt, where the
 * tick stands still: whether `us` microseconds have passed since `start`
 * (tsc32()), by the cycle counter.  On a processor without one, by the
 * number of turns taken instead (`turn`), about one bus read each, which
 * is near enough a microsecond on the ISA bus. */
int spun(u32 start, u32 turn, u32 us)
{
    if (g_cpu_mhz) return tsc32() - start >= us * g_cpu_mhz;
    return turn >= us;
}

void delay_ms(u32 ms)
{
    u32 target = g_ticks + (ms + 3) / 4;

    if (g_cpu_mhz) {
        u32 per_ms = g_cpu_mhz * 1000u;
        u32 start = tsc32();
        u32 left = ms + 20;

        u32 f;

        __asm__ __volatile__("pushfl; popl %0" : "=r"(f));
        while ((s32)(g_ticks - target) < 0) {
            if (tsc32() - start >= per_ms) {
                start += per_ms;
                /* Over by the cycle counter.  With interrupts off the tick
                 * could not come; with them on it may have lost time, which
                 * is not a stop: the referee decides. */
                if (!--left) { if (f & 0x200) clock_watch(); return; }
            }
        }
        return;
    }

    /* No cycle counter on a 486, so nothing to referee with: trust the
     * tick, which with every BIOS call going through bios_int() is now
     * safe to trust. */
    while ((s32)(g_ticks - target) < 0) idle_wait();
}
