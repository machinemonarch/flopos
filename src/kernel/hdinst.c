/* ===========================================================================
 * hdinst.c -- the hard disks, for DECREASEMEHERE and the inventory.
 *
 * DECREASEMEHERE does the installing itself (src/apps/decreasemehere/
 * install.c): the kernel only lists the disks, and hands that one app
 * whole sectors -- of a hard disk, the one FLOPOS runs from too (Promote
 * me there; the app itself refuses to wipe it), and of the floppy in the
 * drive -- and nothing else.
 * ===========================================================================
 */
#include "flopos.h"
#include "io.h"
#include "gen/version.h"

/* Which FLOPOS this kernel is, where DECREASEMEHERE finds it in KERNEL.BIN
 * on a floppy or a disk: in the front part, which mkimage.py leaves
 * unpacked. */
__attribute__((section(".lowdata"), used)) char g_version_mark[] = "FLOPOS-VERSION " FLOPOS_VERSION;

/* What is at dev, for the list to choose from: its size, its name, and
 * whether anything is written at its start.  The disk FLOPOS runs from
 * is listed too (disk_is_hard: dev 0). */
int hd_probe(int dev, u32 *sectors, char *model, int cap, int *used)
{
    static u8 b[512];
    int i;
    if (dev < 0 || dev > 3) return 0;
    if (!ata_identify(dev, sectors, model, cap)) return 0;
    *used = 0;
    if (ata_read(dev, 0, 1, b)) for (i = 0; i < 512; i++) if (b[i]) { *used = 1; break; }
    return 1;
}

/* n (1..128) whole sectors of hard disk dev from lba, read into buf or
 * written from it.  Written on the disk FLOPOS runs from (Promote me):
 * what fs.c and store.c know of it is read again before they next use it. */
int hd_sectors(int dev, u32 lba, int n, u8 *buf, int write)
{
    int r;
    if (dev < 0 || dev > 3 || n < 1 || n > 128) return 0;
    if (!write) return ata_read(dev, lba, n, buf);
    r = ata_write(dev, lba, n, buf);
    if (dev == 0) { if (disk_is_hard()) { fs_forget_own(); store_lost(); } else fs_forget_card(); }
    return r;
}

/* n (1..128) sectors of the floppy: the one FLOPOS started from, or,
 * started from a hard disk, the one in the drive.  -1 when the drive is
 * empty (looked at with the first sector, the boot sector). */
int hd_floppy(u32 lba, int n, u8 *buf)
{
    int was, r;
    if (n < 1 || n > 128) return 0;
    if (!disk_is_hard()) return disk_read_run(lba, (u32)n, buf);
    if (!lba && !fdc_in()) return -1;
    was = fs_use(1);                     /* disk.c's reads to the floppy (the inventory's other drive) */
    r = disk_read_run(lba, (u32)n, buf);
    fs_use(was);
    return r;
}
