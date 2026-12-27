/* ===========================================================================
 * disk.c -- sectors on and off the floppy, through the machine's own BIOS.
 *
 * Everything goes via a fixed buffer at 0x70000: below the 1MB line so real
 * mode can see it, and far enough from a 64K boundary that the controller's
 * DMA will not wrap in the middle of a transfer.
 *
 * The geometry is the one every 1.44MB floppy has had since 1987 -- 80
 * cylinders, 2 heads, 18 sectors -- and the boot sector already relies on
 * it, so there is no sense discovering it twice.
 *
 * Everything about getting in and out of the BIOS safely -- the interrupt
 * controllers, the timer it reprograms behind our back, the keyboard and
 * serial lines it leaves stranded -- lives in bios_int() now, in bioscall.c,
 * so that no caller can get it wrong by forgetting a step.
 * ===========================================================================
 */
#include "flopos.h"
#include "io.h"

#define SPT   18
#define HEADS 2

static u8 s_last_status;

u8 disk_last_status(void) { return s_last_status; }

/* ---- another floppy ------------------------------------------------------
 * A floppy swapped while FLOPOS runs is noticed by the drive's change line
 * (fdc.c), by the BIOS's "disk changed" (06h) when it does the work, or by
 * fs_check's look at the disk's own first sectors.  From then on nothing
 * is written until what was read of the old floppy has been forgotten: the
 * files' tables re-read (fs.c) and the journal's and the settings' places
 * looked up again (store.c).  Until then, every write is refused. */
int g_swapped;
int disk_swapped(void)
{
    if (!g_swapped) return 0;
    g_swapped = 0;
    fs_forget_floppy();
    if (!disk_is_hard()) store_lost();   /* the journal and settings are on the floppy */
    return 1;
}

/* Started from a hard disk (DECREASEMEHERE put FLOPOS there): the same
 * sectors, counted from the start of FLOPOS's partition, through the IDE
 * ports.  The BIOS's first hard disk is the first channel's master. */
static u32 s_part = 0xFFFFFFFFu, s_plen;  /* where the partition starts, how long; not yet looked */

/* The other drive (fs_use): while fs.c works on it, reads and writes go
 * to the floppy when FLOPOS started from the hard disk, and to the hard
 * disk's first FAT partition when it started from the floppy. */
int g_disk_flip;
#define HARD() (disk_is_hard() ^ g_disk_flip)

static int hd_transfer(u32 lba, int count, int write, u8 *buf)
{
    if (s_part == 0xFFFFFFFFu) {         /* the active FAT partition, from the MBR; from the floppy, the first */
        static u8 mbr[512];
        int i, pass;
        if (!ata_read(0, 0, 1, mbr) || mbr[510] != 0x55 || mbr[511] != 0xAA) return 0;
        for (pass = 0; pass < 2 && s_part == 0xFFFFFFFFu; pass++)
            for (i = 0; i < 4; i++) {
                const u8 *e = mbr + 446 + i * 16;
                if ((e[0] == 0x80 || (pass && !disk_is_hard())) && (e[4] == 0x01 || e[4] == 0x0B || e[4] == 0x0C)) {   /* FAT12, or FAT32 (fs.c) */
                    s_part = (u32)e[8] | ((u32)e[9] << 8) | ((u32)e[10] << 16) | ((u32)e[11] << 24);
                    s_plen = (u32)e[12] | ((u32)e[13] << 8) | ((u32)e[14] << 16) | ((u32)e[15] << 24);
                    break;
                }
            }
        if (s_part == 0xFFFFFFFFu) return 0;
    }
    if (s_plen && (lba >= s_plen || (u32)count > s_plen - lba)) return 0;   /* never past its end */
    return write ? ata_write(0, s_part + lba, count, buf)
                 : ata_read(0, s_part + lba, count, buf);
}

int disk_is_hard(void) { return (BOOTINFO_DRIVE & 0x80) != 0; }

/* After a trip through the BIOS, while the card plays: wait for one tick
 * of FLOPOS's own clock, which stood still meanwhile, so the card's loop
 * is filled and the music player gets its turn before the next trip.
 * Back to back, a program's twenty tracks were one long silence for the
 * clock, and the card played its loop over and over. */
static void breathe(u32 flags)
{
    if (flags & 0x200) audio_breathe();
}

static int transfer(u32 lba, int count, int write)
{
    u32 track    = lba / SPT;
    u32 sector   = lba % SPT + 1;
    u32 head     = track % HEADS;
    u32 cylinder = track / HEADS;
    u32 r, flags;
    int tries;

    if (count < 1 || count > SPT) return 0;
    /* Never from inside a floppy command's wait (its frames, fdc.c): the
     * buffer is the command's, and the BIOS would talk over it; nor from
     * inside a wait on the IDE channels (ata.c). */
    if (fdc_busy() || ide_busy()) return 0;
    if (HARD()) return hd_transfer(lba, count, write, (u8 *)DISK_BUF);
    if (sector + (u32)count - 1 > SPT) return 0;   /* never cross a track  */

    {                                    /* FLOPOS's own way first (fdc.c) */
        int k = fdc_transfer(lba, count, write);
        if (k == 1) { s_last_status = 0; return 1; }
        if (k < 0) { s_last_status = k == -2 ? 0x03 : 0x06; return 0; }   /* locked against writing; another floppy */
    }
    fdc_to_bios();

    flags = irq_save();

    for (tries = 0; tries < 4; tries++) {
        u16 ax = (u16)(((write ? 0x03 : 0x02) << 8) | (count & 0xFF));
        u16 cx = (u16)(((cylinder & 0xFF) << 8) | (sector & 0x3F));
        u16 dx = (u16)(((head & 0xFF) << 8) | (g_disk_flip ? 0 : BOOTINFO_DRIVE));
        /* The last two tries with the card held still: nothing then
         * shares the bus with the floppy, as when no music plays.  The
         * music waits where it was, and goes on after. */
        int hold = tries >= 2 && audio_playing();

        if (hold) audio_hold(1);
        r = bios_int(0x13, ax, 0, cx, dx, DISK_BUF_SEG, 0);
        if (hold) audio_hold(0);

        s_last_status = (u8)((r >> 8) & 0xFF);
        if (!(r & 0x10000)) { fdc_from_bios(1); irq_restore(flags); breathe(flags); return 1; }
        if (s_last_status == 0x06) {     /* the BIOS saw another floppy: never written blind */
            g_swapped = 1;
            if (write) break;
        }

        /* Recalibrate and try again; a drive that has been idle often
         * fails the first seek and succeeds on the second. */
        (void)bios_int(0x13, 0x0000, 0, 0, (u16)(g_disk_flip ? 0 : BOOTINFO_DRIVE), DISK_BUF_SEG, 0);
        irq_restore(flags); breathe(flags); flags = irq_save();
    }

    fdc_from_bios(0);
    irq_restore(flags);
    breathe(flags);
    return 0;
}

int disk_read(u32 lba, int count)  { return transfer(lba, count, 0); }
int disk_write(u32 lba, int count) { return transfer(lba, count, 1); }

/* The floppy's sectors, whichever disk FLOPOS started from: FLOPOS's own
 * way, else the BIOS's (fdc.c's look at the drive). */
int disk_floppy(u32 lba, int count)
{
    int was = g_disk_flip, r;
    g_disk_flip = disk_is_hard();
    r = transfer(lba, count, 0);
    g_disk_flip = was;
    return r;
}

#ifdef FLOPOS_TEST
/* ---- test build only: FLOPOS's floppy reads against the BIOS's ----------
 * `floppycheck`: every track read both ways and compared, whole and from
 * its middle; then the last track written FLOPOS's way, read back the
 * BIOS's, and put back as it was.  One line on the wire. */
static u8 s_ck[SPT * 512], s_orig[SPT * 512];

static int bios_rw(u32 lba, int count, int write)
{
    u32 track = lba / SPT, r;
    u16 ax = (u16)(((write ? 0x03 : 0x02) << 8) | count);
    u16 cx = (u16)((((track / HEADS) & 0xFF) << 8) | (lba % SPT + 1));
    u16 dx = (u16)(((track % HEADS) << 8) | BOOTINFO_DRIVE);
    fdc_to_bios();
    r = bios_int(0x13, ax, 0, cx, dx, DISK_BUF_SEG, 0);
    fdc_from_bios(0);
    return !(r & 0x10000);
}

static int same(const u8 *a, u32 n)
{
    u32 i;
    for (i = 0; i < n; i++) if (a[i] != DISK_BUF[i]) return 0;
    return 1;
}

/* Cylinders: each read the BIOS's way a side at a time, then FLOPOS's
 * way three times -- whole, eighteen from its middle, and a piece that
 * changes with the cylinder -- with READ ID's answer made up so that
 * every split comes up (0: the controller's own). */
static u8 s_cy[SPT * HEADS * 512];

static void cyl_check(u32 *n, u32 *differ, u32 *failed)
{
    u32 c, k;
    for (c = 0; c < 80; c++) {
        if (!bios_rw(c * SPT * HEADS, SPT, 0)) { (*failed)++; continue; }
        memcpy8(s_cy, (const void *)DISK_BUF, SPT * 512);
        if (!bios_rw(c * SPT * HEADS + SPT, SPT, 0)) { (*failed)++; continue; }
        memcpy8(s_cy + SPT * 512, (const void *)DISK_BUF, SPT * 512);
        for (k = 0; k < 3; k++) {
            u32 a = k == 0 ? 0 : k == 1 ? c % SPT : (c * 7) % 35;
            u32 len = k == 0 ? SPT * HEADS : k == 1 ? SPT : 1 + (c * 11) % (SPT * HEADS - a);
            fdc_force((int)((c * (2 * k + 1) + k * 3) % 19));
            (*n)++;
            if (fdc_transfer(c * SPT * HEADS + a, (int)len, 0) != 1) (*failed)++;
            else if (!same(s_cy + a * 512, len * 512)) (*differ)++;
        }
        fdc_force(0);
    }
}

void disk_selfcheck(void)
{
    u32 t, i, differ = 0, failed = 0, wbad = 0, cn = 0, cdiffer = 0, cfailed = 0;
    for (t = 0; t < 80 * HEADS; t++) {
        if (fdc_transfer(t * SPT, SPT, 0) != 1) { failed++; continue; }
        memcpy8(s_ck, (const void *)DISK_BUF, SPT * 512);
        if (fdc_transfer(t * SPT + 4, 9, 0) != 1) failed++;
        else if (!same(s_ck + 4 * 512, 9 * 512)) differ++;
        if (!bios_rw(t * SPT, SPT, 0)) { failed++; continue; }
        if (!same(s_ck, SPT * 512)) differ++;
    }
    cyl_check(&cn, &cdiffer, &cfailed);
    t = 80 * HEADS - 1;                  /* the last track: written, read back, put back */
    if (!bios_rw(t * SPT, SPT, 0)) wbad++;
    memcpy8(s_orig, (const void *)DISK_BUF, SPT * 512);
    for (i = 0; i < SPT * 512; i++) DISK_BUF[i] = (u8)(i * 7 + (i >> 9));
    memcpy8(s_ck, (const void *)DISK_BUF, SPT * 512);
    if (fdc_transfer(t * SPT, SPT, 1) != 1) wbad++;
    if (!bios_rw(t * SPT, SPT, 0) || !same(s_ck, SPT * 512)) wbad++;
    for (i = 0; i < 5 * 512; i++) DISK_BUF[i] = (u8)~i;            /* five from the seventh */
    memcpy8(s_ck + 6 * 512, (const void *)DISK_BUF, 5 * 512);
    if (fdc_transfer(t * SPT + 6, 5, 1) != 1) wbad++;
    if (!bios_rw(t * SPT, SPT, 0) || !same(s_ck, SPT * 512)) wbad++;
    memcpy8((void *)DISK_BUF, s_orig, SPT * 512);
    if (fdc_transfer(t * SPT, SPT, 1) != 1) wbad++;
    if (!bios_rw(t * SPT, SPT, 0) || !same(s_orig, SPT * 512)) wbad++;
    serial_printf("[disk] check: %u tracks read both ways, %u differ, %u failed; %u cylinder reads, %u differ, %u failed; writes %s\n",
                  80u * HEADS, differ, failed, cn, cdiffer, cfailed, wbad ? "WRONG" : "right");
}
#endif

/* ---- runs of sectors ----------------------------------------------------
 * As many sectors as asked for, a track at a time (a whole cylinder, both
 * tracks, when FLOPOS reads the floppy itself: fdc.c): the BIOS will not cross
 * a track in one call, and each call is a trip through real mode, so a
 * sector at a time would turn sixteen kilobytes into thirty-two of them --
 * slow enough on a real drive to look like a hang. */
static u32 run_limit(u32 lba, u32 left, int read)
{
    u32 in_track = HARD() ? 16 : SPT - (lba % SPT);   /* the hard disk: what the buffer holds */
    /* FLOPOS's own reads: the rest of the cylinder, both sides, at once. */
    if (read && !HARD() && fdc_usable()) in_track = SPT * HEADS - lba % (SPT * HEADS);
    /* While music plays in 16 bits the card goes round its loop in 0.37 s,
     * and the BIOS stops the clock that refills it: a whole track, waited
     * for, can take 0.4 s; half of one at most 0.3 s. */
    if (!HARD() && in_track > SPT / 2 && !fdc_usable()) {   /* FLOPOS's own reads keep the clock going */
        u32 loop = audio_loop_ms();
        if (loop && loop < 600) in_track = SPT / 2;
    }
    if (in_track < left) left = in_track;
    return left;
}

/* bytes from lba on: whole sectors read, only bytes copied to dst, so a
 * file's last part comes in the same command as the rest. */
int disk_read_bytes(u32 lba, u32 bytes, u8 *dst)
{
    while (bytes) {
        u32 n = run_limit(lba, (bytes + 511) / 512, 1), side = SPT - lba % SPT, k;
        /* Both sides refused: a side at a time, the BIOS's way if need be. */
        if (!HARD() && n > side && fdc_transfer(lba, (int)n, 0) != 1) n = side;
        if ((HARD() || n <= side) && !disk_read(lba, (int)n)) return 0;
        k = n * 512 < bytes ? n * 512 : bytes;
        memcpy8(dst, (const void *)DISK_BUF, k);
        dst += k;
        lba += n;
        bytes -= k;
    }
    return 1;
}

int disk_read_run(u32 lba, u32 sectors, u8 *dst) { return disk_read_bytes(lba, sectors * 512, dst); }

/* Up to 255 sectors off the card straight into dst, in one command
 * rather than 16 at a time through the buffer: fewer, bigger trips, for
 * fs.c's look at the whole file table (128 at a time).  The floppy: as
 * disk_read_run. */
int disk_read_long(u32 lba, u32 sectors, u8 *dst)
{
    if (!HARD()) return disk_read_run(lba, sectors, dst);
    return !fdc_busy() && !ide_busy() && hd_transfer(lba, (int)sectors, 0, dst);
}

/* While music plays, the card's DMA shares the controller's turns with
 * the floppy's, and the laptop's floppy controller has no FIFO: a write
 * kept waiting can lay down doubled bytes and still report success (the
 * laptop's journal, 2026-12-06).  So then each piece is read back and
 * compared, and written again if it differs: one more turn of the disk,
 * about 0.2 s a track, only while music plays. */
static int written_right(u32 lba, u32 n, const u8 *src)
{
    u32 i;
    if (HARD() || !audio_playing()) return 1;
    if (!disk_read(lba, (int)n)) return 0;
    for (i = 0; i < n * 512; i++) if (DISK_BUF[i] != src[i]) return 0;
    return 1;
}

int disk_write_run(u32 lba, u32 sectors, const u8 *src)
{
    if (g_swapped) return 0;             /* where to was worked out on the floppy before */
    while (sectors) {
        u32 n = run_limit(lba, sectors, 0);
        int tries;
        for (tries = 0; ; tries++) {
            memcpy8((void *)DISK_BUF, src, n * 512);
            if (!disk_write(lba, (int)n)) return 0;
            if (written_right(lba, n, src)) break;
            serial_printf("[disk] floppy write at %u came back different%s\n", lba, tries < 2 ? ", written again" : "");
            if (tries == 2) return 0;
        }
        src += n * 512;
        lba += n;
        sectors -= n;
    }
    return 1;
}
