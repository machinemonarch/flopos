/* ===========================================================================
 * pcic.c -- the PC Card sockets, and what is sitting in them.
 *
 * The 430CDT has two stacked 16-bit 5V PC Card slots.  Sixteen-bit only:
 * the CardBus slots on this family are in the optional port replicator,
 * not in the machine, which settles which of the three cards in the drawer
 * can ever work here.  Toshiba shipped SystemSoft Card and Socket Services
 * with it, and Socket Services only ever spoke to host adapters that look
 * like an Intel 82365SL, so that is what this talks to and what it checks
 * for before it believes anything.
 *
 * The adapter is a pair of ports: write a register number to the index
 * port, read or write the value at the data port.  Each socket gets 0x40
 * registers of its own, so socket n's register r is at n*0x40 + r.  That
 * is the whole interface, and it has not changed since 1990.
 *
 * Nothing here is taken from anybody's driver.  The register numbers and
 * the bit meanings are the published ExCA interface -- facts about a chip,
 * the same way a port number is a fact -- and the code around them is ours.
 *
 * What this file does, and deliberately no more: find the adapter, say
 * what is in each socket, power a card up, and read its CIS so the card
 * can identify itself in its own words.  Driving the card is a separate
 * problem and belongs in a separate file.
 * ===========================================================================
 */
#include "flopos.h"
#include "io.h"

/* ---- the ExCA register set ------------------------------------------- */
#define R_IDENT      0x00                /* chip identity and revision     */
#define R_STATUS     0x01                /* what the socket can see        */
#define R_POWER      0x02                /* Vcc, Vpp, and the buffers      */
#define R_INTCTL     0x03                /* reset, card type, IRQ          */
#define R_CSC        0x04                /* what has changed since asked   */
#define R_CSCINT     0x05
#define R_WINDOWS    0x06                /* which windows are live         */
#define R_IOCTL      0x07
#define R_IO(m)      (0x08 + 4 * (m))    /* two I/O windows                */
#define R_MEM(m)     (0x10 + 8 * (m))    /* five memory windows            */

/* R_STATUS */
#define ST_BVD1      0x01
#define ST_BVD2      0x02
#define ST_CD1       0x04                /* both detects, or no card       */
#define ST_CD2       0x08
#define ST_WRPROT    0x10
#define ST_READY     0x20
#define ST_POWERED   0x40

/* R_POWER */
#define PW_VCC_5V    0x10
#define PW_VCC_3V    0x18
#define PW_VPP_5V    0x04
#define PW_AUTO      0x20
#define PW_OUTPUT    0x80                /* let the buffers drive the card */

/* R_INTCTL.  Reset is active low, so the bit is set to let go of it. */
#define IC_IRQ_MASK  0x0F
#define IC_INTR_ENA  0x10
#define IC_IOCARD    0x20
#define IC_NORESET   0x40

/* R_WINDOWS */
#define WIN_MEM(m)   (0x01 << (m))
#define WIN_IO(m)    (0x40 << (m))

/* The high byte of a memory window's card offset.  REG picks attribute
 * memory -- a separate address space from the card's common memory, where
 * the card keeps its own description. */
#define MO_REG       0x40
#define MO_WRPROT    0x80
#define MW_16BIT     0x80                /* in the start register's high   */

/* Where card attribute memory is made to appear.  Upper memory between the
 * video BIOS and the system BIOS, which on this machine is nothing at all,
 * and we only hold the window open for as long as it takes to read. */
#define CIS_HOST     0x000D0000u
#define CIS_PAGES    0x10                /* 64K, one window's worth        */

static u16 s_index;                      /* 0 until something is found     */
static int s_sockets;
static u8  s_ident[4];

/* ---- talking to it ---------------------------------------------------- */
static u8 pc_get(int sock, int reg)
{
    outb(s_index, (u8)(sock * 0x40 + reg));
    return inb((u16)(s_index + 1));
}

static void pc_set(int sock, int reg, u8 v)
{
    outb(s_index, (u8)(sock * 0x40 + reg));
    outb((u16)(s_index + 1), v);
}

/* ---- finding the adapter ----------------------------------------------
 * An absent adapter floats its data port, which reads back as 0xFF on this
 * bus, and a present one answers register 0 with 0b10xxxxxx -- the top two
 * bits are the part's signature and have been since the 82365SL.  Two
 * sockets per chip, and the pair of chips that a four-socket machine would
 * have sit at consecutive index ports.  We look at the two that were ever
 * used and stop at the first that answers.
 */
static int plausible(u8 id)
{
    return (id & 0xC0) == 0x80 && id != 0xFF;
}

/* The ports an ExCA adapter has ever been found at.  Three, because a
 * machine with four sockets puts the second chip next door, and because a
 * handful of parts were strapped one step further along. */
static const u16 s_cand[] = { 0x3E0, 0x3E2, 0x3E4 };
#define NCAND (int)(sizeof s_cand / sizeof s_cand[0])

/* What every candidate answered, whether or not it was believed.  This is
 * here because the probe runs on a machine I cannot put my hands on, and
 * "nothing found" is not a useful thing to be told from the other end of a
 * serial cable: the bytes are. */
int pcic_scan(u16 *ports, u8 *ids, int max)
{
    u16 save = s_index;
    int i;

    for (i = 0; i < NCAND && i < max; i++) {
        s_index = s_cand[i];
        ports[i] = s_cand[i];
        ids[i] = pc_get(0, R_IDENT);
    }
    s_index = save;
    return i < max ? i : max;
}

int pcic_probe(void)
{
    int c;

    s_index = 0;
    s_sockets = 0;

    for (c = 0; c < NCAND; c++) {
        u8 a, b;
        s_index = s_cand[c];
        a = pc_get(0, R_IDENT);
        b = pc_get(1, R_IDENT);
        if (plausible(a)) {
            s_ident[0] = a;
            s_sockets = 1;
            if (plausible(b)) { s_ident[1] = b; s_sockets = 2; }
            return s_sockets;
        }
    }

    s_index = 0;
    return 0;
}

u16  pcic_port(void)      { return s_index; }
u8   pcic_ident(int sock) { return (sock >= 0 && sock < 4) ? s_ident[sock] : 0; }

/* The identification byte names the part.  The 82365SL's own datasheet
 * describes bits 5:4 as saying whether the socket does I/O as well as
 * memory, but no real part in this family ever populated them -- a genuine
 * 82365SL answers 0x82 or 0x83, which by that reading would be "memory
 * only" while happily running a network card.  So the bits are ignored and
 * the whole byte is matched instead, which is what the values are actually
 * good for.  Anything unrecognised is still spoken to: the register
 * interface is the same, and the raw byte is printed either way. */
const char *pcic_kind(u8 id)
{
    switch (id) {
    case 0x82: case 0x83: return "82365SL";
    case 0x84: case 0x85: return "82365SL, VLSI part";
    case 0x88: case 0x89: return "VG-468";
    case 0x8A:            return "VG-469";
    default:              return "ExCA compatible";
    }
}

int pcic_present(int sock)
{
    u8 st;
    if (!s_index) return 0;
    st = pc_get(sock, R_STATUS);
    return (st & (ST_CD1 | ST_CD2)) == (ST_CD1 | ST_CD2);
}

u8 pcic_status(int sock)
{
    return s_index ? pc_get(sock, R_STATUS) : 0;
}

/* ---- bringing a card up -----------------------------------------------
 * Reset held, power off if it was on, then Vcc, then wait, then let go of
 * reset, then wait again.  The waits are not superstition: the standard
 * gives a card 300ms after power and 20ms after reset before it has to
 * answer for itself, and a card read too early answers with rubbish that
 * looks exactly like a card that is not there.  Starting from power off
 * means a card left configured by an earlier session -- a warm reboot
 * does not cut the socket's power -- comes up fresh rather than half
 * remembering something.
 */
static u8 s_claimed;                     /* sockets a driver is using      */

void pcic_claim(int sock, int on)
{
    if (on) s_claimed |= (u8)(1 << sock);
    else    s_claimed &= (u8)~(1 << sock);
}

int pcic_claimed(int sock) { return (s_claimed >> sock) & 1; }

int pcic_power_up(int sock, int io_card)
{
    u32 t0;
    int i;

    if (!s_index || !pcic_present(sock)) return 0;

    /* The waits draw frames (main.c pause_frames): nothing in a frame
     * touches the socket. */
    pc_set(sock, R_WINDOWS, 0);                       /* nothing mapped   */
    pc_set(sock, R_INTCTL, 0);                        /* hold it in reset */
    if (pc_get(sock, R_POWER) & PW_OUTPUT) {
        pc_set(sock, R_POWER, 0);
        pause_frames(50, 0);
    }
    pc_set(sock, R_POWER, PW_VCC_5V | PW_OUTPUT);     /* 5V: this machine */
    /* The 300 ms in three, to look for Esc between (conn.c): then the
     * card is not brought up, and whoever asked switches it off again. */
    for (i = 0; i < 3; i++) {
        pause_frames(100, 0);
        if (net_stop_asked()) return 0;
    }

    pc_set(sock, R_INTCTL, (u8)(IC_NORESET | (io_card ? IC_IOCARD : 0)));
    pause_frames(20, 0);

    /* READY goes high when the card has finished thinking about it: up to
     * a second, a look every 10 ms, and a frame when none has come for
     * 60 (READY seen a frame late costs only that). */
    t0 = ms_now();
    for (;;) {
        if (pc_get(sock, R_STATUS) & ST_READY) return 1;
        if (ms_now() - t0 >= 1000 || net_stop_asked()) return 0;
        pause_frames(10, 60);
    }
}

void pcic_power_down(int sock)
{
    if (!s_index) return;
    pc_set(sock, R_WINDOWS, 0);
    pc_set(sock, R_INTCTL, 0);
    pc_set(sock, R_POWER, 0);
}

/* ---- attribute memory -------------------------------------------------
 * A card keeps its own description, and the registers that switch it on,
 * in attribute memory: a separate address space reached by setting one
 * bit in a memory window's offset register.  Only the even addresses in
 * it are wired.
 *
 * Everything here works in card addresses -- the address on the card's
 * own bus -- because that is what the card's description gives.  The
 * configuration register base in a CONFIG tuple is a card address: a
 * 3C589 says 0x10000 and means 0x10000.  The CIS itself is the one thing
 * spoken of in bytes rather than addresses, and its nth byte is at card
 * address 2n, because the odd addresses are not there.
 *
 * An earlier version doubled the configuration register's address as if
 * it were a CIS byte, so the switch-on write went to 0x20000, where there
 * is nothing.  And mapping the window wrote the whole window-enable
 * register, which quietly switched the card's I/O window off every time
 * the switch-on register was touched.  Either alone was enough to leave
 * the card present and silent.
 */
static u32 s_win_card;                   /* card address the window shows */

static void map_attr(int sock, u32 card_addr)
{
    u32 start = CIS_HOST >> 12;
    u32 stop  = (CIS_HOST + (CIS_PAGES << 12) - 1) >> 12;
    s32 delta;
    u8 win;

    s_win_card = card_addr & ~0xFFFFu;   /* 64K of card, 64K aligned      */
    delta = (s32)(s_win_card >> 12) - (s32)start;

    /* Off while it is being moved, so it never points anywhere half-set. */
    win = pc_get(sock, R_WINDOWS);
    pc_set(sock, R_WINDOWS, (u8)(win & ~WIN_MEM(0)));

    pc_set(sock, R_MEM(0) + 0, (u8)(start & 0xFF));
    pc_set(sock, R_MEM(0) + 1, (u8)((start >> 8) & 0x0F));
    pc_set(sock, R_MEM(0) + 2, (u8)(stop & 0xFF));
    pc_set(sock, R_MEM(0) + 3, (u8)((stop >> 8) & 0x0F));
    /* The offset the chip wants is card address minus host address, in
     * pages, truncated to its fourteen bits. */
    pc_set(sock, R_MEM(0) + 4, (u8)(delta & 0xFF));
    pc_set(sock, R_MEM(0) + 5, (u8)(((delta >> 8) & 0x3F) | MO_REG));

    pc_set(sock, R_WINDOWS, (u8)(win | WIN_MEM(0)));
}

/* Only the memory window goes; an I/O window a driver is using stays. */
static void unmap(int sock)
{
    u8 win = pc_get(sock, R_WINDOWS);
    pc_set(sock, R_WINDOWS, (u8)(win & ~WIN_MEM(0)));
}

static volatile u8 *attr_at(u32 card_addr)
{
    return (volatile u8 *)(CIS_HOST + (card_addr - s_win_card));
}

static u8 attr_byte(u32 n)               /* the nth byte of the CIS        */
{
    return *attr_at(n * 2);
}

/* The CIS as bytes, for when it is the interpretation that is in doubt and
 * not the reading.  The card must already be powered. */
int pcic_cis_read(int sock, u32 n, u8 *buf, int len)
{
    int i;

    if (!s_index || !pcic_present(sock)) return 0;

    map_attr(sock, n * 2);
    for (i = 0; i < len; i++) {
        u32 a = (n + (u32)i) * 2;
        if (a - s_win_card >= 0x10000u) map_attr(sock, a);
        buf[i] = *attr_at(a);
    }
    unmap(sock);
    return len;
}

/* One byte of attribute memory, by card address.  This is how a card is
 * switched on: putting the index of one of its configurations into its
 * configuration option register is what makes it stop being a lump and
 * start decoding addresses. */
void pcic_attr_write(int sock, u32 card_addr, u8 val)
{
    if (!s_index || !pcic_present(sock)) return;
    map_attr(sock, card_addr);
    *attr_at(card_addr) = val;
    unmap(sock);
}

u8 pcic_attr_read(int sock, u32 card_addr)
{
    u8 v;
    if (!s_index || !pcic_present(sock)) return 0xFF;
    map_attr(sock, card_addr);
    v = *attr_at(card_addr);
    unmap(sock);
    return v;
}

/* Give the card a stretch of the machine's I/O addresses.  The card
 * decodes only the few lowest address lines it was built for; the window
 * decides which part of the address space those land in. */
int pcic_map_io(int sock, u16 base, int len)
{
    u16 stop = (u16)(base + len - 1);
    u8 win;

    if (!s_index || !pcic_present(sock)) return 0;

    pc_set(sock, R_IO(0) + 0, (u8)(base & 0xFF));
    pc_set(sock, R_IO(0) + 1, (u8)(base >> 8));
    pc_set(sock, R_IO(0) + 2, (u8)(stop & 0xFF));
    pc_set(sock, R_IO(0) + 3, (u8)(stop >> 8));

    /* Sixteen bits wide.  The card's CONFIG entry says it does both
     * eight and sixteen, and the EtherLink's FIFO is meant to be read a
     * word at a time. */
    pc_set(sock, R_IOCTL, 0x01);

    win = pc_get(sock, R_WINDOWS);
    pc_set(sock, R_WINDOWS, (u8)(win | WIN_IO(0)));
    return 1;
}

/* Which interrupt line the socket should pull.  Zero means none, which is
 * what polling wants. */
void pcic_set_irq(int sock, int irq)
{
    u8 v = pc_get(sock, R_INTCTL);
    v = (u8)((v & ~IC_IRQ_MASK) | (irq & IC_IRQ_MASK));
    if (irq) v |= IC_INTR_ENA;
    else     v &= (u8)~IC_INTR_ENA;
    pc_set(sock, R_INTCTL, v);
}

/* Walk the tuple chain, handing each one to the caller.  A tuple is a code
 * byte, a length byte, and that many bytes of body; 0xFF ends the chain and
 * 0x00 is padding.  The cap on the walk is there because a card that is
 * half seated reads as an endless run of one value and would otherwise
 * take the machine with it. */
int pcic_cis_walk(int sock, CisFn fn, void *ctx)
{
    u32 off = 0;
    int n = 0;
    u8 body[CIS_MAX_BODY];

    if (!s_index || !pcic_present(sock)) return -1;

    map_attr(sock, 0);

    while (n < 64 && off < 0x800) {
        u8 code = attr_byte(off++);
        u8 len, i;

        if (code == 0xFF) break;             /* the end of the chain       */
        if (code == 0x00) continue;          /* padding                    */

        len = attr_byte(off++);
        if (len == 0xFF) break;

        for (i = 0; i < len && i < CIS_MAX_BODY; i++)
            body[i] = attr_byte(off + i);
        off += len;

        n++;
        if (fn && fn(code, body, len > CIS_MAX_BODY ? CIS_MAX_BODY : len, ctx))
            break;
    }

    unmap(sock);
    return n;
}
