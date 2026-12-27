/* ===========================================================================
 * ata.c -- hard disks, straight through the IDE ports.
 *
 * The floppy goes through the BIOS (disk.c), because the Toshiba's floppy
 * hangs off a port of its own.  A hard disk is plain IDE on every machine
 * of this age: the 430CDT's sits on the first channel as its master, and
 * QEMU's -hda is the same.  So these are read and written by the ports,
 * with the disk's interrupt turned off and its status asked instead (ATA-4,
 * the PIO commands with 28-bit addresses).  No DMA: Toshiba's manual draws
 * the disk and the CD drive straight on the ISA bus, with no PCI bus and
 * no line from them to the DMA controllers, and lists the CD as PIO.  So
 * PIO as fast as each disk says it can go: READ / WRITE MULTIPLE, a block
 * of sectors per wait (IDENTIFY word 47 gives the most), and reads 32
 * bits a go when the same IDENTIFY comes back that way; either only once
 * the disk's first sectors read the same as the plain way, and the plain
 * way again for good the first time the fast way fails.
 *
 * Four places a disk can be: two channels, a master and a slave on each.
 * A CD drive answers as a packet device: atapi_ below, for iso.c.
 * ===========================================================================
 */
#include "flopos.h"
#include "io.h"

#define ST_BSY  0x80
#define ST_DRQ  0x08
#define ST_ERR  0x01
#define ST_DF   0x20

static const u16 s_base[2] = { 0x1F0, 0x170 };

static u16 base_of(int dev) { return s_base[(dev >> 1) & 1]; }

/* Four reads of the status: the 400 nanoseconds a disk takes to show its
 * new state after being picked. */
static void settle(u16 base)
{
    int i;
    for (i = 0; i < 4; i++) (void)inb((u16)(base + 0x206));
}

/* A wait gone on 30 ms -- a CD drive spinning up (up to seconds), a long
 * seek, a card's cache written out -- draws frames meanwhile (main.c
 * disk_breathe), so the screen does not stand still for it: a drive kept
 * waiting a frame's length loses nothing.  So does a short one with no
 * frame for 100 ms: a run of short commands, each under 30 ms (a CD
 * folder's blocks), stood the screen still 0.9 s on the laptop.  Never a
 * disk from inside them: the music's next piece waits while the channels
 * are claimed (ide_busy), and the background read does not start then.
 * Nothing from the timer's own steps (an interrupt draws nothing). */
static void long_wait(u32 t0)
{
    if (ms_now() - t0 >= 30 || frame_late(100)) disk_breathe(0, 1);
}

/* Until it is no longer busy, and (want_drq) has data to move.  0 on an
 * error or after ms. */
static int wait_for(u16 base, int want_drq, u32 ms)
{
    u32 t0 = ms_now();
    for (;;) {
        u8 st = inb((u16)(base + 7));
        if (!(st & ST_BSY)) {
            if (st & (ST_ERR | ST_DF)) return 0;
            if (!want_drq || (st & ST_DRQ)) return 1;
        }
        if (ms_now() - t0 > ms) return 0;
        long_wait(t0);
    }
}

/* Until it is no longer busy, whatever its last command left in ERR. */
static int not_busy(u16 base, u32 ms)
{
    u32 t0 = ms_now();
    while (inb((u16)(base + 7)) & ST_BSY) {
        if (ms_now() - t0 > ms) return 0;
        long_wait(t0);
    }
    return 1;
}

/* ---- the channels shared with the music read in the background ----
 * A track of a music CD is read a block at a time from the timer (below),
 * so it plays on whatever else happens.  Anything else that talks to a
 * drive first claims the channels: no new background read begins, and
 * one under way is finished first, so the two never meet mid-command. */
static volatile int s_claimed;           /* a command of the foreground's is under way */
static void take(u16 base, u8 *dst, u32 n);
static int s_pio32;                      /* the drive's answers 32 bits a go (atapi_identify finds out) */
static volatile int s_bg_in;             /* the timer is in bg_step this moment */
static int s_bg_state;                   /* 0 idle; 1 PACKET sent, the twelve bytes not yet; 2 its answer coming */
static int bg_step_now(void);

int ide_claim(void)
{
    u32 t0 = ms_now();
    if (s_bg_in) return 0;               /* called from inside the background read itself */
    s_claimed++;
    while (s_bg_state) {
        if (bg_step_now() < 0 || ms_now() - t0 > 20000) break;
        long_wait(t0);
    }
    return 1;
}
void ide_free(void) { if (s_claimed) s_claimed--; }
int  ide_busy(void) { return s_claimed != 0; }

/* Each disk's fastest way, found by ata_identify_ the first time it is
 * used: sectors a block (1: READ / WRITE SECTORS), reads 32 bits a go. */
static u8 s_known, s_d32, s_block[4];

static void pick(int dev, u32 lba_top)
{
    u16 base = base_of(dev);
    outb((u16)(base + 0x206), 0x02);                       /* no interrupts: we ask */
    outb((u16)(base + 6), (u8)(0xE0 | ((dev & 1) << 4) | (lba_top & 0x0F)));
    settle(base);
}

/* Whatever the picked drive still has to hand over, taken and let go, so
 * it is never left waiting with DRQ set (it would ignore the next
 * command).  At most 128 sectors' worth.  1 if it is clean afterwards. */
static int drain(u16 base)
{
    u32 k;
    u8 st = 0;
    for (k = 0; k < 128u * 256u; k++) {
        st = inb((u16)(base + 7));
        if ((st & (ST_BSY | ST_DRQ)) != ST_DRQ) break;
        (void)inw(base);
    }
    return !(st & (ST_BSY | ST_DRQ));
}

/* After the last word of an answer: no longer busy, nothing more to hand
 * over, no error.  A drive that still has DRQ set gave a different
 * amount than was asked for (a block size it does not keep). */
static int finished(u16 base)
{
    u8 st;
    settle(base);
    if (!wait_for(base, 0, 500)) { drain(base); return 0; }
    st = inb((u16)(base + 7));
    if (st & ST_DRQ) { drain(base); return 0; }
    return 1;
}

/* IDENTIFY (cmd) asked again, 32 bits a go: 1 if the answer is w again,
 * so the controller takes them; 0 if not or anything was odd; -1 no
 * answer.  A controller that splits them reads the sector count register
 * every other word and leaves half the answer behind, which is drained. */
static int same32(u16 base, u8 cmd, const u16 *w)
{
    static u16 w2[256];
    int i;
    if (!not_busy(base, 2000) || (inb((u16)(base + 7)) & ST_DRQ)) { drain(base); return -1; }
    outb((u16)(base + 7), cmd);
    settle(base);
    if (!wait_for(base, 1, 2000)) { drain(base); return -1; }
    insl(base, w2, 128);
    for (i = 0; i < 256 && w[i] == w2[i]; i++) { }
    settle(base);
    if (!drain(base)) return 0;                            /* still busy or still handing over: 16 bits */
    return i == 256;
}

static int xfer(int dev, u32 lba, int count, u8 *buf, int write, int blk, int d32);

/* What is at dev (0..3): a disk with 28-bit addresses, its size in
 * sectors and its name.  0 when nothing usable is there. */
static int ata_identify_(int dev, u32 *sectors, char *model, int cap);
int ata_identify(int dev, u32 *sectors, char *model, int cap)
{
    int r;
    if (!ide_claim()) return 0;
    r = ata_identify_(dev, sectors, model, cap);
    ide_free();
    return r;
}
static int ata_identify_(int dev, u32 *sectors, char *model, int cap)
{
    static u16 w[256];
    u16 base = base_of(dev);
    int i, n = 0, odd;
    u8 st;

    s_known |= (u8)(1 << dev);
    s_block[dev] = 1; s_d32 &= (u8)~(1 << dev);           /* the plain way until proved otherwise */

    if (inb((u16)(base + 7)) == 0xFF) return 0;            /* nothing on this channel */
    pick(dev, 0);
    if (inb((u16)(base + 7)) == 0xFF) return 0;
    if (!not_busy(base, 2000)) return 0;                   /* a command is only taken when not busy */
    drain(base);                                           /* (the last one's error stays shown till then) */
    outb((u16)(base + 2), 0); outb((u16)(base + 3), 0);
    outb((u16)(base + 4), 0); outb((u16)(base + 5), 0);
    outb((u16)(base + 7), 0xEC);                           /* IDENTIFY DEVICE */
    settle(base);
    st = inb((u16)(base + 7));
    if (st == 0 || st == 0xFF) return 0;
    {
        u32 t0 = ms_now();
        while (inb((u16)(base + 7)) & ST_BSY)
            if (ms_now() - t0 > 2000) return 0;
    }
    if (inb((u16)(base + 4)) || inb((u16)(base + 5))) return 0;   /* a CD drive, or not ATA */
    if (!wait_for(base, 1, 2000)) return 0;
    insw(base, w, 256);
    odd = !finished(base);                                 /* more or less than 512 bytes: trust only the plain way */
    if (!(w[49] & (1u << 9))) return 0;                    /* no LBA: older than this OS cares about */
    *sectors = (u32)w[60] | ((u32)w[61] << 16);
    if (!*sectors) return 0;
    if (!odd) {
        int d32 = same32(base, 0xEC, w) > 0, blk = 1, most = w[47] & 0xFF;
        /* SET MULTIPLE MODE: a power of two, at most 16 and at most what
         * word 47 says (the sizes drives are built around; one may refuse
         * others).
         * Refused (ERR), the plain way: READ SECTORS needs no block size. */
        while (blk * 2 <= most && blk < 16) blk *= 2;
        if (blk > 1) {
            outb((u16)(base + 2), (u8)blk);
            outb((u16)(base + 7), 0xC6);
            settle(base);
            if (!wait_for(base, 0, 2000)) blk = 1;
        }
        /* Proved on the disk itself before it is used: its first blk + 1
         * sectors (a whole block and a short one) read the plain way and
         * the fast way must be the same bytes.  Anything else, the plain
         * way for this disk. */
        if ((blk > 1 || d32) && *sectors > 16) {
            static u8 a[17 * 512], b[17 * 512];
            int cnt = blk + 1, k;
            if (xfer(dev, 0, cnt, a, 0, 1, 0) && xfer(dev, 0, cnt, b, 0, blk, d32)) {
                for (k = 0; k < cnt * 512 && a[k] == b[k]; k++) { }
                if (k == cnt * 512) { s_block[dev] = (u8)blk; if (d32) s_d32 |= (u8)(1 << dev); }
            }
        }
    }
    serial_printf("[hd] disk %d: %u sectors a block, reads %u bits a go\n", dev, (u32)s_block[dev], (s_d32 >> dev) & 1 ? 32u : 16u);
    if (!model) return 1;
    for (i = 27; i <= 46 && n < cap - 2; i++) {            /* the name, two letters a word, swapped */
        model[n++] = (char)(w[i] >> 8);
        model[n++] = (char)(w[i] & 0xFF);
    }
    while (n > 0 && (model[n - 1] == ' ' || !model[n - 1])) n--;
    model[n] = 0;
    for (i = 0; i < n; i++) if ((u8)model[i] < 32 || (u8)model[i] > 126) model[i] = '?';
    return 1;
}

/* count (1..255) sectors from lba, into or out of buf, blk sectors a
 * wait (1: READ / WRITE SECTORS), reads 32 bits a go if d32.  1 when it
 * went; on anything else the drive is left with nothing to hand over. */
static int xfer(int dev, u32 lba, int count, u8 *buf, int write, int blk, int d32)
{
    u16 base = base_of(dev);
    int i, n;
    if (blk < 1) blk = 1;
    if (write) d32 = 0;

    if (count < 1 || count > 255 || lba >= 0x0FFFFFFFu) return 0;
    if (!not_busy(base, 2000)) return 0;                   /* the last command's error does not matter */
    pick(dev, lba >> 24);
    if (!not_busy(base, 2000)) return 0;
    drain(base);
    outb((u16)(base + 2), (u8)count);
    outb((u16)(base + 3), (u8)lba);
    outb((u16)(base + 4), (u8)(lba >> 8));
    outb((u16)(base + 5), (u8)(lba >> 16));
    outb((u16)(base + 7), blk > 1 ? (write ? 0xC5 : 0xC4)  /* WRITE / READ MULTIPLE */
                                  : (write ? 0x30 : 0x20)); /* WRITE / READ SECTORS */
    for (i = 0; i < count; i += n) {                       /* a block a wait; the last may be short */
        n = count - i < blk ? count - i : blk;
        settle(base);
        if (!wait_for(base, 1, 5000)) { drain(base); return 0; }
        if (write)    outsw(base, buf + i * 512, n * 256);
        else if (d32) insl(base, buf + i * 512, n * 128);
        else          insw(base, buf + i * 512, n * 256);
    }
    if (!write) return finished(base);                     /* DRQ still set: it gave more than asked */
    settle(base);
    if (!wait_for(base, 0, 5000)) { drain(base); return 0; }
    if (inb((u16)(base + 7)) & ST_DRQ) { drain(base); return 0; }
    outb((u16)(base + 7), 0xE7);                           /* FLUSH CACHE: on the platter now */
    settle(base);
    if (wait_for(base, 0, 30000)) return 1;
    /* Refused with only ABRT: a drive without the command (it is optional
     * in ATA-4, and many CF cards lack it), so nothing held back to write. */
    return !(inb((u16)(base + 7)) & ST_BSY) && inb((u16)(base + 1)) == 0x04;
}

static int rw(int dev, u32 lba, int count, u8 *buf, int write)
{
    int blk = s_block[dev & 3], d32 = (s_d32 >> (dev & 3)) & 1;
    return xfer(dev, lba, count, buf, write, blk, d32);
}

static int rw_claimed(int dev, u32 lba, int count, u8 *buf, int write)
{
    int r, d = dev & 3;
    if (!ide_claim()) return 0;
    if (!(s_known & (1 << d))) { u32 sz; (void)ata_identify_(d, &sz, 0, 0); }
    r = rw(dev, lba, count, buf, write);
    if (!r && (s_block[d] > 1 || ((s_d32 >> d) & 1))) {
        /* The fast way failed (a disk that forgot its block size after a
         * reset refuses MULTIPLE, for one): the plain way from now on. */
        s_block[d] = 1; s_d32 &= (u8)~(1 << d);
        serial_printf("[hd] disk %d: a sector a wait, 16 bits a go, from now on\n", d);
        r = rw(dev, lba, count, buf, write);
    }
    ide_free();
    audio_breathe();                     /* the CD's music, read in the background, gets its turn */
    return r;
}
int ata_read(int dev, u32 lba, int count, u8 *buf)        { return rw_claimed(dev, lba, count, buf, 0); }
u32 g_ata_writes;                        /* writes to a hard disk so far: fs.c's look ahead holds only while none came */
int ata_write(int dev, u32 lba, int count, const u8 *buf) { g_ata_writes++; return rw_claimed(dev, lba, count, (u8 *)buf, 1); }

/* ---- CD drives: ATAPI, commands sent as twelve-byte packets ------
 * After IDENTIFY DEVICE a packet drive refuses, leaving 14h EBh in the
 * address registers; IDENTIFY PACKET DEVICE (A1h) then gives its name.
 * A packet is PACKET (A0h), the drive asks for the twelve bytes (DRQ),
 * and then hands over data in pieces, each piece's length in the address
 * registers, until it drops DRQ.  Polled, interrupts off, as above. */

/* dev 0..3: a CD drive there?  Its name into model. */
static int atapi_identify_(int dev, char *model, int cap);
int atapi_identify(int dev, char *model, int cap)
{
    int r;
    if (!ide_claim()) return 0;
    r = atapi_identify_(dev, model, cap);
    ide_free();
    return r;
}
static int atapi_identify_(int dev, char *model, int cap)
{
    static u16 w[256];
    u16 base = base_of(dev);
    int i, n = 0;
    u32 t0;

    if (inb((u16)(base + 7)) == 0xFF) return 0;
    outb((u16)(base + 0x206), 0x02);
    outb((u16)(base + 6), (u8)(0xA0 | ((dev & 1) << 4)));
    settle(base);
    if (inb((u16)(base + 7)) == 0xFF) return 0;
    if (!not_busy(base, 2000)) return 0;
    drain(base);
    outb((u16)(base + 7), 0xEC);                           /* a disk would answer this */
    settle(base);
    t0 = ms_now();
    while (inb((u16)(base + 7)) & ST_BSY) if (ms_now() - t0 > 2000) return 0;
    if (inb((u16)(base + 4)) != 0x14 || inb((u16)(base + 5)) != 0xEB) {
        settle(base);
        drain(base);                                       /* a hard disk answered: its answer taken, so it is ready again */
        return 0;
    }
    outb((u16)(base + 7), 0xA1);                           /* IDENTIFY PACKET DEVICE */
    settle(base);
    if (!wait_for(base, 1, 2000)) { drain(base); return 0; }
    insw(base, w, 256);
    settle(base);
    (void)not_busy(base, 500);
    if (!drain(base)) return 0;                            /* still busy: no drive to trust */
    if (((w[0] >> 8) & 0x1F) != 5) return 0;              /* 5: a CD or DVD drive */
    if ((i = same32(base, 0xA1, w)) >= 0) {             /* the drive's answers in half the trips */
        s_pio32 = i;
        serial_printf("[cd] its answers %s\n", s_pio32 ? "32 bits a go" : "16 bits a go (32 came out wrong)");
    }
    for (i = 27; i <= 46 && n < cap - 2; i++) {
        model[n++] = (char)(w[i] >> 8);
        model[n++] = (char)(w[i] & 0xFF);
    }
    while (n > 0 && (model[n - 1] == ' ' || !model[n - 1])) n--;
    model[n] = 0;
    for (i = 0; i < n; i++) if ((u8)model[i] < 32 || (u8)model[i] > 126) model[i] = '?';
    return 1;
}

/* One packet to dev; up to max bytes of what comes back into buf (the
 * rest read and let go).  The bytes, or -1 with the drive's sense key in
 * *sense (2 not ready: no disc, or still spinning up; 6 the disc was
 * changed; -1 some other error), 0 there if it did not answer in time. */
static int atapi_packet_(int dev, const u8 *pkt, u8 *buf, u32 max, int *sense, u32 ms);
int atapi_packet(int dev, const u8 *pkt, u8 *buf, u32 max, int *sense, u32 ms)
{
    int r;
    *sense = 0;
    if (!ide_claim()) return -1;
    r = atapi_packet_(dev, pkt, buf, max, sense, ms);
    ide_free();
    return r;
}
static int atapi_packet_(int dev, const u8 *pkt, u8 *buf, u32 max, int *sense, u32 ms)
{
    u16 base = base_of(dev), word;
    u32 got = 0, n, i, piece;
    u8 st;

    *sense = 0;
    /* Not busy is enough: the last packet's error stays shown until this one. */
    if (!not_busy(base, 2000)) return -1;
    outb((u16)(base + 0x206), 0x02);
    outb((u16)(base + 6), (u8)(0xA0 | ((dev & 1) << 4)));
    settle(base);
    if (!not_busy(base, 2000)) return -1;
    outb((u16)(base + 1), 0);                              /* PIO, not DMA */
    piece = max && max % 2352 == 0 ? 2352 : 2048;          /* pieces of a block: music's, or files' */
    outb((u16)(base + 4), (u8)piece);
    outb((u16)(base + 5), (u8)(piece >> 8));
    outb((u16)(base + 7), 0xA0);                           /* PACKET */
    settle(base);
    if (!wait_for(base, 1, 2000)) goto failed;
    outsw(base, pkt, 6);
    for (;;) {
        u32 t0 = ms_now();
        settle(base);
        while ((st = inb((u16)(base + 7))) & ST_BSY) {
            if (ms_now() - t0 > ms) return -1;
            long_wait(t0);               /* spinning up: seconds */
        }
        if (st & ST_ERR) goto failed;
        if (!(st & ST_DRQ)) return (int)got;
        n = (u32)inb((u16)(base + 4)) | ((u32)inb((u16)(base + 5)) << 8);
        if (!n || n > 0xFFFE) return -1;
        if (!(n & 1) && got + n <= max) { take(base, buf + got, n); got += n; continue; }
        for (i = 0; i < n; i += 2) {
            word = inw(base);
            if (got + 1 < max) { buf[got] = (u8)word; buf[got + 1] = (u8)(word >> 8); got += 2; }
            else if (got < max) buf[got++] = (u8)word;
        }
    }
failed:
    *sense = inb((u16)(base + 1)) >> 4;                    /* the error register: its sense key */
    if (!*sense) *sense = -1;
    return -1;
}

/* ---- in the background, from the timer --------------------------------
 * One packet at a time, never waited on: each step looks at the drive and
 * does what is ready -- sends the twelve bytes once it asks for them,
 * takes one piece of the answer -- and returns.  A block of music is one
 * piece, so a step costs about what reading 2352 bytes costs, and the
 * seconds a drive takes to spin up cost nothing. */
static int s_bg_dev;
static u8  s_bg_pkt[12];
static u8 *s_bg_out;
static u32 s_bg_max, s_bg_got, s_bg_t0;
static int s_bg_result = -2, s_bg_sense;  /* -2 under way; else bytes, or -1 */

static void bg_end(int result, int sense)
{
    s_bg_state = 0;
    s_bg_result = result;
    s_bg_sense = sense;
}

/* A piece of the drive's answer, straight into memory: the string
 * instruction, not a word at a time through C (CD music took a fifth of
 * the laptop that way).  32 bits a go if asked (atapi_pio32): only a
 * controller that decodes them gets it right, which cdcheck finds out. */
int atapi_pio32(int on) { int was = s_pio32; if (on >= 0) s_pio32 = on; return was; }
static void take(u16 base, u8 *dst, u32 n)
{
    if (s_pio32 && !(n & 3)) insl(base, dst, (int)(n / 4));
    else insw(base, dst, (int)(n / 2));
}

/* 1 while it goes on, 0 done, -1 the drive is gone quiet. */
static int bg_step_now(void)
{
    u16 base = base_of(s_bg_dev), word;
    u32 n, i;
    u8 st;
    if (!s_bg_state) return 0;
    st = inb((u16)(base + 7));
    if (st == 0xFF) { bg_end(-1, 0); return -1; }
    if (st & ST_BSY) {
        if (ms_now() - s_bg_t0 > (s_bg_state == 1 ? 2000u : 20000u)) { bg_end(-1, 0); return -1; }
        return 1;
    }
    if (st & ST_ERR) {
        int sk = inb((u16)(base + 1)) >> 4;
        bg_end(-1, sk ? sk : -1);
        return 0;
    }
    if (s_bg_state == 1) {               /* it wants the twelve bytes */
        if (!(st & ST_DRQ)) {
            if (ms_now() - s_bg_t0 > 2000) { bg_end(-1, 0); return -1; }
            return 1;
        }
        outsw(base, s_bg_pkt, 6);
        s_bg_state = 2;
        s_bg_t0 = ms_now();
        return 1;
    }
    if (!(st & ST_DRQ)) { bg_end((int)s_bg_got, 0); return 0; }   /* all of it */
    n = (u32)inb((u16)(base + 4)) | ((u32)inb((u16)(base + 5)) << 8);
    if (!n || n > 0xFFFE) { bg_end(-1, 0); return -1; }
    if (!(n & 1) && s_bg_got + n <= s_bg_max) {
        take(base, s_bg_out + s_bg_got, n);
        s_bg_got += n;
        s_bg_t0 = ms_now();
        return 1;
    }
    for (i = 0; i < n; i += 2) {
        word = inw(base);
        if (s_bg_got + 1 < s_bg_max) { s_bg_out[s_bg_got] = (u8)word; s_bg_out[s_bg_got + 1] = (u8)(word >> 8); s_bg_got += 2; }
        else if (s_bg_got < s_bg_max) s_bg_out[s_bg_got++] = (u8)word;
    }
    s_bg_t0 = ms_now();
    return 1;
}

/* A packet to dev, its answer (up to max bytes) into out, in the
 * background.  1 when it began; 0 when the channels are busy. */
int atapi_bg_start(int dev, const u8 *pkt, u8 *out, u32 max)
{
    u16 base = base_of(dev);
    u32 piece, i;
    if (s_claimed || s_bg_state || s_bg_in) return 0;
    if (inb((u16)(base + 7)) & ST_BSY) return 0;
    outb((u16)(base + 0x206), 0x02);
    outb((u16)(base + 6), (u8)(0xA0 | ((dev & 1) << 4)));
    settle(base);
    if (inb((u16)(base + 7)) & ST_BSY) return 0;
    for (i = 0; i < 12; i++) s_bg_pkt[i] = pkt[i];
    s_bg_dev = dev; s_bg_out = out; s_bg_max = max; s_bg_got = 0;
    s_bg_result = -2; s_bg_sense = 0;
    outb((u16)(base + 1), 0);
    piece = max && max % 2352 == 0 ? 2352 : 2048;
    outb((u16)(base + 4), (u8)piece);
    outb((u16)(base + 5), (u8)(piece >> 8));
    outb((u16)(base + 7), 0xA0);
    s_bg_state = 1;
    s_bg_t0 = ms_now();
    return 1;
}

/* -2 still going; else the bytes that came, or -1 (*sense as atapi_packet's). */
int atapi_bg_result(int *sense)
{
    *sense = s_bg_sense;
    return s_bg_state ? -2 : s_bg_result;
}

/* From the timer: a step, unless the foreground has the channels. */
void atapi_bg_step(void)
{
    if (s_claimed || s_bg_in || !s_bg_state) return;
    s_bg_in = 1;
    (void)bg_step_now();
    s_bg_in = 0;
}
