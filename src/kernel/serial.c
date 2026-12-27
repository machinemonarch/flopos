/* ===========================================================================
 * serial.c -- COM1, and the wire out of this machine.
 *
 * The 430CDT's port is 16550 compliant (Toshiba's own spec sheet says so),
 * which means a 16-byte FIFO in both directions.  That matters more than it
 * sounds: without it, every byte sent costs an interrupt or a spin, and
 * mirroring a whole screen of text would be slower than drawing it.
 *
 * The wire is OFF unless the user turned it on (`wire on`, kept with the
 * settings): nothing is sent and nothing that arrives is taken, so a
 * stranger with a cable neither reads the session nor types into it.
 * Until the settings are read at the start nothing is sent either: the
 * first lines wait in a small buffer, and go out only if the wire is on.
 *
 * Two jobs, when it is on:
 *
 *   out   Everything FLOPOS prints to its own terminal also goes down the
 *         wire, so whoever is on the other end sees the session live.
 *
 *   in    Characters arriving from the other end are fed to the line editor
 *         exactly as if they had been typed on the laptop's keyboard, so
 *         the far end can drive the machine.
 *
 * Transmission is polled rather than interrupt-driven. The FIFO holds 16
 * bytes and at 115200 baud drains in about 1.4ms, so the spin is short, and
 * it means output works from anywhere -- including the panic handler, with
 * interrupts off and the rest of the kernel in pieces.  Receiving is on
 * IRQ4, because characters arrive when they feel like it.
 * ===========================================================================
 */
#include "flopos.h"
#include "io.h"

#define COM1 0x3F8

#define REG_DATA  0                      /* when DLAB=0: rx / tx           */
#define REG_IER   1                      /* interrupt enable               */
#define REG_DLL   0                      /* when DLAB=1: divisor low       */
#define REG_DLM   1                      /*              divisor high      */
#define REG_IIR   2                      /* interrupt id / FIFO control    */
#define REG_FCR   2
#define REG_LCR   3                      /* line control                   */
#define REG_MCR   4                      /* modem control                  */
#define REG_LSR   5                      /* line status                    */
#define REG_MSR   6

#define LSR_RX_READY 0x01
#define LSR_TX_EMPTY 0x20

#define RXLEN 2048                       /* pull.c: a piece arrives while the last is written */

static volatile u8  s_rx[RXLEN];
static volatile u16 s_head, s_tail;
static int s_present;
static int s_echo = 1;                   /* mirror the terminal out        */
static u32 s_sent, s_got, s_lost;
static volatile u32 s_esc_ms;            /* when the last Esc byte came    */
static int s_raw;                        /* pull.c: every byte is data */
#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
static int s_wire = 1;                   /* test builds: on from the first line */
#else
static int s_wire = -1;                  /* 1 on, 0 off, -1 not yet known (the settings not read) */
#endif
static u8  s_early[1536];                /* what was said before that */
static u16 s_early_n;
volatile int g_wire_look;                /* Ctrl-\\ from the far end: send it the screen's text */
void serial_raw(int on) { s_raw = on; }
u32 serial_lost(void) { return s_lost; }

static u8 rd(int reg) { return inb((u16)(COM1 + reg)); }
static void wr(int reg, u8 v) { outb((u16)(COM1 + reg), v); }

int serial_present(void) { return s_present; }
u32 serial_sent(void)    { return s_sent; }
u32 serial_received(void){ return s_got; }
int serial_echo(void)    { return s_echo; }

/* ---- bring the port up ------------------------------------------------ */
void serial_init(void)
{
    u8 probe;

    s_head = s_tail = 0;

    /* Is anything there?  The scratch register at offset 7 exists on a
     * real UART and holds whatever you put in it.  On an empty address the
     * read comes back off an open bus and will not match. */
    outb(COM1 + 7, 0x5A);
    io_wait();
    probe = inb(COM1 + 7);
    outb(COM1 + 7, 0xA5);
    io_wait();
    s_present = (probe == 0x5A) && (inb(COM1 + 7) == 0xA5);
    if (!s_present) return;

    wr(REG_IER, 0x00);                   /* no interrupts while we set up  */
    wr(REG_LCR, 0x80);                   /* DLAB: the divisor is visible   */
    wr(REG_DLL, 0x01);                   /* 115200 = 1843200 / 16 / 1      */
    wr(REG_DLM, 0x00);
    wr(REG_LCR, 0x03);                   /* 8 bits, no parity, 1 stop      */
    wr(REG_FCR, 0x47);                   /* FIFOs on, cleared, trigger 4: 12 bytes, 1 ms, of slack (pull.c) */
    wr(REG_MCR, 0x0B);                   /* DTR, RTS, and OUT2 -- without
                                          * OUT2 the IRQ never reaches the
                                          * interrupt controller at all    */
    wr(REG_IER, 0x01);                   /* interrupt when a byte arrives  */

    (void)rd(REG_LSR);                   /* clear any stale status         */
    (void)rd(REG_DATA);
}

/* ---- out -------------------------------------------------------------- */
void serial_putc(int c)
{
    u32 guard = 0;

    if (!s_present) return;

    /* A wide character goes down the wire as UTF-8, so the far end can
     * read it; the one-byte codes go as they are, as they always have. */
    if (c >= CH_WIDE) {
        if (c >= 0x800) {
            serial_putc(0xE0 | (c >> 12));
            serial_putc(0x80 | ((c >> 6) & 0x3F));
        } else {
            serial_putc(0xC0 | (c >> 6));
        }
        serial_putc(0x80 | (c & 0x3F));
        return;
    }

    if (s_wire <= 0) {                   /* off: nothing; not yet known: kept back */
        if (s_wire < 0 && s_early_n < sizeof s_early) s_early[s_early_n++] = (u8)c;
        return;
    }

    /* A dead or unplugged line must never hang the machine, so the wait
     * for room in the FIFO is bounded. */
    while (!(rd(REG_LSR) & LSR_TX_EMPTY))
        if (++guard > 100000) return;

    if (c == '\n') {                     /* the far end expects CRLF       */
        wr(REG_DATA, '\r');
        guard = 0;
        while (!(rd(REG_LSR) & LSR_TX_EMPTY))
            if (++guard > 100000) return;
    }
    wr(REG_DATA, (u8)c);
    s_sent++;
}

/* The wire on or off (`wire on`, `wire off`, and the settings at the
 * start).  Off: no interrupt from the port, whatever had arrived is
 * forgotten, nothing goes out.  On: the first lines, kept back, go out. */
void serial_wire(int on)
{
    u16 i, n = s_early_n;
    if (!s_present) { s_wire = 0; return; }
    s_early_n = 0;
    if (on) {
        int was = s_wire;
        s_wire = 1;
        if (was < 0) for (i = 0; i < n; i++) serial_putc(s_early[i]);
        wr(REG_IER, 0x01);
        return;
    }
    s_wire = 0;
    wr(REG_IER, 0x00);
    s_head = s_tail = 0;
}
int serial_wire_on(void) { return s_wire == 1; }

void serial_print(const char *s)
{
    int c;
    while ((c = ch_next(&s)) != 0) serial_putc(c);
}

void serial_printf(const char *fmt, ...)
{
    char buf[192];
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    fmt_vstr(buf, sizeof buf, fmt, ap);
    __builtin_va_end(ap);
    serial_print(buf);
}

/* ---- in --------------------------------------------------------------- */
void serial_irq(void)
{
    int guard = 0;

    while ((rd(REG_LSR) & LSR_RX_READY) && ++guard < 64) {
        u8 c = rd(REG_DATA);
        if (!s_wire) continue;           /* off: read off the port, and dropped */
#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
        if (c == 0x1C && !s_raw) { g_wire_look = 1; s_got++; continue; }
        if (c == 0x1D && !s_raw) {       /* Ctrl-]: the HUD up or down, as ctrl-shift-f10 (kbd.c) */
            extern volatile int g_hud_toggle;
            g_hud_toggle = 1; s_got++; continue;
        }
#endif
        u16 nxt = (u16)((s_head + 1) % RXLEN);
        if (nxt != s_tail) { s_rx[s_head] = c; s_head = nxt; } else s_lost++;
        if (c == 27) s_esc_ms = ms_now();
        s_got++;
    }
}

/* An Esc waits to be read, next in line (conn.c stops what an app waits
 * for): alone, as ui.c tells it from the start of an arrow key's
 * sequence -- nothing after it for 40 ms, or something that is not one. */
int serial_esc(void)
{
    u16 t = s_tail, nx = (u16)((t + 1) % RXLEN);
    if (t == s_head || s_rx[t] != 27) return 0;
    if (nx == s_head) return ms_now() - s_esc_ms >= 40;
    return s_rx[nx] != '[' && s_rx[nx] != 'O';
}

int serial_getc(void)
{
    int c;
    if (s_tail == s_head) return -1;
    c = s_rx[s_tail];
    s_tail = (u16)((s_tail + 1) % RXLEN);
    return c;
}

/* Same job as kbd_drain: whatever arrived while the BIOS had the machine
 * is read now, which also lowers the line so the next byte is heard. */
void serial_drain(void)
{
    if (s_present) serial_irq();
}
