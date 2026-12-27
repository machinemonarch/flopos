/* ===========================================================================
 * install.c -- FLOPOS onto a hard disk: DECREASEMEHERE's own work, done
 * with whole sectors the kernel hands it (hd_sectors, hd_floppy).
 *
 * The disk gets a new MBR (mbr.S) with one partition, active, from sector
 * 63 to the end of the disk, FAT32 (Microsoft's FAT specification,
 * fatgen103: the cluster size its table gives for the disk's size, 32
 * reserved sectors, the FSInfo sector at 1 and a copy of the boot sector
 * at 6, the top folder a chain of clusters from 2).  Into it goes
 * everything on the floppy FLOPOS started from, folder by folder, the
 * folder entries copied as they are (long names included) with only where
 * each one starts changed, and every file in one piece -- the boot sector
 * (hdboot.S) reads the kernel and Saffran as runs of sectors, and the
 * journal and STATE.BIN are written in place.  A disk under 33 MB is too
 * small for FAT32 and is refused.  28-bit sector numbers (the kernel's
 * ata.c): disks up to 128 GB.
 *
 * What it writes, in order: the MBR and an empty partition first (from
 * then on the old disk is gone), the files, the FATs, the FSInfo sector,
 * the boot sector's copy, and the partition's boot sector last, so a disk
 * whose install was cut short does not boot.
 *
 * A disk that has FLOPOS already can be made new instead (inst_upgrade):
 * what is the user's stays -- the INVENTORY folder, the journal, the
 * settings, the bookmarks and sites, and the documents of floppies older
 * than the inventory, the same things the floppy writer carries over
 * (tools/floppy/keepfiles.sh) -- and the rest comes from the floppy.  The
 * new files go into free room first, while the old ones are still whole;
 * then the FATs, the top folder and the boot sector, last, which points at
 * the new kernel.  Cut short before that, the old FLOPOS still starts.
 * The disk keeps its layout: FAT32, or the 32 MB of FAT12 at sector 63
 * that installers before 1.50 made (16 sectors a cluster, 4083 clusters,
 * two FATs of 12 sectors, 512 entries at the top).  It may be the disk
 * FLOPOS runs from: then the floppy is the one in the drive.
 *
 * The floppy copied from must be FLOPOS's: FAT12 with KERNEL.BIN and
 * SAFFRAN.PIX at the top, the two the boot sector loads (mtools writes its
 * own name into the boot sector, so that says nothing).  Which FLOPOS
 * each one is, the floppy and the disk, is read from
 * the front part of its KERNEL.BIN (the kernel's hdinst.c marks it).
 * ===========================================================================
 */
#include "app.h"
#include "install.h"
#pragma GCC optimize("Os")       /* small over fast: every step waits on a disk */

void *memset(void *d, int c, unsigned n);
void *memcpy(void *d, const void *s, unsigned n);

#define P_START   63u                    /* the partition, on the disk      */
#define O_SIZE    65400u                 /* the old layout: FAT12, 32 MB    */
#define O_SPC     16u
#define O_SPF     12u
#define O_ROOT_N  512u
#define O_ROOT    25u                    /* 1 + 2 FATs of 12                */
#define O_DATA    57u
#define O_CLUSTERS 4083u
#define ROOT_MAX  1024u                  /* a FAT32 top folder's entries, as fs.c reads it */
#define ARENA     (256u * 1024)
#define CHUNK     (64u * 1024)
#define TAB       (32u * 1024)           /* the FAT12 table, the run ends, or FAT32 sectors in hand */
#define FC        (TAB / 512)
#define ENDS_N    (TAB * 8)              /* clusters a new FAT32 can hand out, a bit each */
#define EOC       (d_f32 ? 0x0FFFFFFFu : 0xFFFu)

/* FLOPOS's boot sector for a partition (src/boot/hdboot.S) and the MBR
 * in front of it (mbr.S), as built. */
__asm__(".section .rodata\n"
        "hd_boot: .incbin \"" BLOBS "hdboot.bin\"\n"
        "hd_mbr: .incbin \"" BLOBS "mbr.bin\"\n"
        ".previous");
extern const u8 hd_boot[512], hd_mbr[446];

static const Api *A;
static int rd(int dev, u32 lba, int n, u8 *b) { return A->hd_sectors(dev, lba, n, b, 0); }
static int wr(int dev, u32 lba, int n, const u8 *b) { return A->hd_sectors(dev, lba, n, (u8 *)b, 1); }
static int floppy(u32 lba, u32 n, u8 *b) { return A->hd_floppy(lba, (int)n, b) > 0; }

static int  s_dev;
static void (*s_note)(int stage, int pct);
static const char *s_why = "";
static const char NO_FIT[] = "E no fit enter that disk";
static const char NO_FLOPPY[] = "No floppy dey the drive";
static const char NOT_OURS[] = "This floppy no be FLOPOS floppy";
static char s_line[120];               /* the line down the wire */

/* Where files are copied from: the floppy.  Its layout from its boot
 * sector, its FAT. */
typedef struct { u32 spc, root, rootn, data, maxc; u8 *t; } Src;
static Src s_fl, *S = &s_fl;

/* The disk being written: its layout. */
static int d_f32;
static u32 d_spc, d_res, d_spf, d_data, d_clusters, d_size, d_rootc, d_fsi, d_bk;
#define CL_BYTES  (d_spc * 512)

static u8 s_arena[ARENA], s_chunk[CHUNK], s_tab[TAB], s_flt[8192];
static u32 s_top;                        /* how much of the arena is in use */
static int s_seq;                        /* clusters handed out in a row (a new FAT32), else from the disk's own FAT */
static u32 s_next;                       /* in a row: the next cluster to give out */
static u32 s_took, s_gave;               /* in place: clusters taken, let go (the FSInfo count) */
static u32 s_fcs[FC], s_fct, s_fcl;      /* FAT32 in place: which table sector each slot of s_tab holds */
static u8  s_fcd[FC];
static int s_fcbad;
static u32 s_done, s_all;                /* sectors copied, of all */
static u32 s_fatd, s_fatw;               /* a new FAT32: table sectors written, of all */
static int s_stage;
static u32 s_saf_c, s_saf_n, s_ker_c, s_ker_n;   /* where the boot sector looks */

static u16 g16(const u8 *p) { return (u16)(p[0] | (p[1] << 8)); }
static u32 g32(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static void p16(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
static void p32(u8 *p, u32 v) { p16(p, v); p16(p + 2, v >> 16); }
static void ent_put(u8 *e, u32 c) { p16(e + 26, c); p16(e + 20, d_f32 ? c >> 16 : 0); }
static u32 ent_cl(const u8 *e) { return g16(e + 26) | (d_f32 ? (u32)g16(e + 20) << 16 : 0); }
static u32 c_lba(u32 c) { return d_data + (c - 2) * d_spc; }

static int fail(const char *why) { s_why = why; return 0; }

static u32 sfat(u32 c)
{
    u32 o = c + c / 2, v = (u32)S->t[o] | ((u32)S->t[o + 1] << 8);
    return (c & 1) ? v >> 4 : v & 0xFFF;
}

static int put(u32 lba, u32 n, const u8 *buf)       /* in the partition */
{
    while (n) {
        u32 k = n > 128 ? 128 : n;
        if (!wr(s_dev, P_START + lba, (int)k, buf)) return fail("Hard disk refuse to write");
        lba += k; buf += k * 512; n -= k;
    }
    return 1;
}

static int src_read(u32 lba, u32 n, u8 *buf)        /* n at most 128 */
{
    return floppy(lba, n, buf);
}

static void *take(u32 n)
{
    void *p;
    n = (n + 15) & ~15u;
    if (s_top + n > ARENA) return 0;
    p = s_arena + s_top;
    s_top += n;
    return p;
}

/* ---- the disk's own FAT, made new in place -------------------------------
 * FAT12: the whole table in s_tab, a cluster a word.  FAT32: its sectors
 * read into s_tab's slots as they are asked for, the changed ones kept
 * until write_fats; the top four bits of an entry as they were found. */
static u8 *fc_entry(u32 c)
{
    u32 s = c / 128, i, k;
    if (s_fcs[s_fcl] != s) {
        for (i = 0; i < FC && s_fcs[i] != s; i++) { }
        if (i == FC) {
            for (k = 0; k < FC; k++) { i = s_fct++ % FC; if (!s_fcd[i]) break; }
            if (k == FC) return 0;           /* every slot changed: no room */
            s_fcs[i] = ~0u;
            if (!rd(s_dev, P_START + d_res + s, 1, s_tab + i * 512) &&
                !rd(s_dev, P_START + d_res + d_spf + s, 1, s_tab + i * 512)) return 0;
            s_fcs[i] = s;
        }
        s_fcl = i;
    }
    return s_tab + s_fcl * 512 + c % 128 * 4;
}

static u32 fget(u32 c)
{
    u8 *p;
    if (!d_f32) return ((u16 *)s_tab)[c];
    p = fc_entry(c);
    return p ? g32(p) & 0x0FFFFFFFu : 0x0FFFFFF7u;           /* unreadable: as if bad */
}

static void fset(u32 c, u32 v)
{
    u8 *p;
    if (!d_f32) { ((u16 *)s_tab)[c] = (u16)v; return; }
    if (!(p = fc_entry(c))) { s_fcbad = 1; return; }
    p32(p, (g32(p) & 0xF0000000u) | v);
    s_fcd[s_fcl] = 1;
}

/* n clusters in a row; 0 for none.  In place: the first free run that
 * fits, looking on from the last one given. */
static u32 alloc(u32 n)
{
    u32 first = s_next, c, k, run = 0;
    if (!n) return 0;
    if (s_seq) {
        if (s_next + n > d_clusters + 2 || s_next + n > ENDS_N) return 0;
        s_next += n;
        s_tab[(s_next - 1) >> 3] |= (u8)(1 << ((s_next - 1) & 7));   /* where the run ends */
        return first;
    }
    for (k = 0, c = s_next; k < d_clusters; k++, c++) {
        if (c >= d_clusters + 2) { c = 2; run = 0; }
        if (fget(c)) { run = 0; continue; }
        if (!run) first = c;
        if (++run == n) {
            for (k = 0; k < n; k++) fset(first + k, k + 1 < n ? first + k + 1 : EOC);
            s_took += n;
            s_next = first + n;
            return first;
        }
    }
    return 0;
}

static void free_chain(u32 c)
{
    u32 guard = 0, next;
    while (c >= 2 && c < d_clusters + 2 && guard++ < d_clusters) {
        next = fget(c);
        fset(c, 0);
        s_gave++;
        c = next;
    }
}

/* One bar for the whole job, the files and then a new FAT32's tables:
 * a floppy sector copied counts as FLW written to the disk (an estimate:
 * the floppy reads about 30 KB a second, the disk takes about 1 MB). */
#define FLW 32u
static void tell(int stage)
{
    u32 all = s_all * FLW + s_fatw, done = s_done * FLW + s_fatd;
    if (s_note) s_note(stage, !all ? 0 : done >= all ? 100 : (int)(done * 100 / all));
}

/* A file's clusters, run by run, to dest onwards in one piece, at most
 * max sectors.  How many sectors went. */
static int copy_chain(u32 c, u32 dest_lba, u32 max, u32 *sectors)
{
    u32 guard = 0, at = 0;
    while (c >= 2 && c < S->maxc && guard++ < S->maxc && at < max) {
        u32 run = 1, n, off;
        while (sfat(c + run - 1) == c + run && (run + 1) * S->spc * 512 <= CHUNK) run++;
        n = run * S->spc;
        if (!src_read(S->data + (c - 2) * S->spc, n, s_chunk)) return fail("Floppy refuse to read");
        if (n > max - at) n = max - at;
        for (off = 0; off < n; off += 128)
            if (!put(dest_lba + at + off, n - off > 128 ? 128 : n - off, s_chunk + off * 512)) return 0;
        at += n;
        s_done += run * S->spc;
        tell(s_stage);
        c = sfat(c + run - 1);
    }
    *sectors = at;
    return 1;
}

/* The file being copied, as the floppy names it (NAME.EXT): DECREASEMEHERE
 * shows them going by (inst_now). */
static char s_now[13];
const char *inst_now(void) { return s_now; }

static u32 copy_file(const u8 *e)
{
    u32 size = g32(e + 28), n = (size + CL_BYTES - 1) / CL_BYTES, first, sec;
    {
        int i, k = 0;
        for (i = 0; i < 8 && e[i] != ' '; i++) s_now[k++] = (char)e[i];
        if (e[8] != ' ') { s_now[k++] = '.'; for (i = 8; i < 11 && e[i] != ' '; i++) s_now[k++] = (char)e[i]; }
        s_now[k] = 0;
        tell(s_stage);
    }
    if (!size) return 0;
    if (!(first = alloc(n))) { s_why = NO_FIT; return 0xFFFFFFFFu; }
    if (!copy_chain(g16(e + 26), c_lba(first), (size + 511) / 512, &sec)) return 0xFFFFFFFFu;
    if (sec * 512 < size) { s_why = "A floppy file is shorter than it claims"; return 0xFFFFFFFFu; }
    return first;
}

static int is_name(const u8 *e, const char *n) { int i; for (i = 0; i < 11; i++) if (e[i] != (u8)n[i]) return 0; return 1; }

/* One folder: src 0 is the top one.  Returns where it went, 0xFFFFFFFF
 * if it failed.  A folder in the top one has 0 for its parent, as FAT32
 * wants. */
static u32 copy_dir(u32 src, u32 parent, int depth)
{
    u32 save = s_top, n = 0, live = 0, i, j = 0, first, cl, guard = 0;
    u8 *sb, *db;

    if (depth > 32) { s_why = "Folders go too deep, like a Part 7 film"; return 0xFFFFFFFFu; }
    if (!src) {                                   /* the top one: where it is */
        n = S->rootn;
        if (!(sb = take(n * 32))) goto full;
        if (!src_read(S->root, (n * 32 + 511) / 512, sb)) goto unread;
    } else {
        u32 c = src, k = 0;
        while (c >= 2 && c < S->maxc && guard++ < S->maxc) { k++; c = sfat(c); }
        n = k * S->spc * 16;
        s_done += k * S->spc;                     /* a folder's own sectors count too */
        if (!(sb = take(n * 32))) goto full;
        for (c = src, k = 0; c >= 2 && c < S->maxc && k * S->spc * 16 < n; c = sfat(c), k++)
            if (!src_read(S->data + (c - 2) * S->spc, S->spc, sb + k * S->spc * 512)) goto unread;
    }
    for (i = 0; i < n && sb[i * 32]; i++) if (sb[i * 32] != 0xE5) live++;

    cl = (live * 32 + CL_BYTES - 1) / CL_BYTES;
    if (!cl) cl = 1;
    if (!(first = alloc(cl))) { s_why = NO_FIT; return 0xFFFFFFFFu; }
    if (!(db = take(cl * CL_BYTES))) goto full;
    memset(db, 0, cl * CL_BYTES);

    for (i = 0; i < n && sb[i * 32]; i++) {
        const u8 *e = sb + i * 32;
        u8 *d = db + j * 32;
        u32 at;
        if (e[0] == 0xE5) continue;
        memcpy(d, e, 32);
        j++;
        if (e[11] == 0x0F || (e[11] & 0x08)) continue;          /* a long name's piece, a label */
        if (e[0] == '.') {                                     /* . and .. */
            ent_put(d, e[1] == '.' ? parent : first);
            continue;
        }
        if (e[11] & 0x10) at = copy_dir(g16(e + 26), src ? first : 0, depth + 1);
        else at = copy_file(e);
        if (at == 0xFFFFFFFFu) return at;
        ent_put(d, at);
        if (!src && is_name(e, "SAFFRAN PIX")) { s_saf_c = at; s_saf_n = (g32(e + 28) + 511) / 512; }
        if (!src && is_name(e, "KERNEL  BIN")) { s_ker_c = at; s_ker_n = (g32(e + 28) + 511) / 512; }
    }
    if (!put(c_lba(first), cl * d_spc, db)) return 0xFFFFFFFFu;
    s_top = save;
    return first;
full:
    s_why = "Folders too heavy, even for my head";
    return 0xFFFFFFFFu;
unread:
    s_why = "Floppy refuse to read";
    return 0xFFFFFFFFu;
}

const char *inst_why(void) { return s_why; }

/* The floppy to copy from, from its boot sector: its layout, its FAT,
 * and how many sectors its files take (for the per cent). */
static int src_ready(Src *s, const u8 *sec)
{
    u32 spf = g16(sec + 22), i;
    s->spc = sec[13];
    s->rootn = g16(sec + 17);
    s->root = g16(sec + 14) + sec[16] * spf;
    s->data = s->root + (s->rootn * 32 + 511) / 512;
    if (g16(sec + 11) != 512 || !s->spc || spf > 16 || s->rootn > 512 || g16(sec + 19) <= s->data) return 0;
    s->maxc = (g16(sec + 19) - s->data) / s->spc + 2;
    S = s;
    if (!src_read(g16(sec + 14), spf, s->t)) return 0;
    for (i = 2; i < s->maxc; i++) if (sfat(i)) s_all += s->spc;
    return 1;
}

/* The floppy's layout and FAT; the buffers ready. */
static int floppy_ready(u8 *sec)
{
    int r;
    s_fl.t = s_flt;
    s_top = 0; s_done = s_all = s_fatd = s_fatw = 0;
    s_saf_c = s_ker_c = 0;
    s_took = s_gave = 0;
    s_fcbad = 0; s_fcl = 0;
    memset(s_fcd, 0, sizeof s_fcd);
    memset(s_fcs, 0xFF, sizeof s_fcs);
    memset(s_tab, 0, TAB);
    s_next = 2;
    S = &s_fl;
    if ((r = A->hd_floppy(0, 1, sec)) < 0) return fail(NO_FLOPPY);
    if (!r) return fail("Floppy refuse to read");
    if (!src_ready(&s_fl, sec)) return fail(NOT_OURS);
    return 1;
}

/* ---- which FLOPOS ---------------------------------------------------------
 * The number after "FLOPOS-VERSION " in the first 32 sectors of a
 * KERNEL.BIN; "" when it has none (FLOPOS 1.49 and older). */
static char s_fver[16], s_hver[16];
const char *inst_fver(void) { return s_fver; }
const char *inst_hver(void) { return s_hver; }

static void ver_in(const u8 *b, u32 n, char *out)
{
    static const char m[] = "FLOPOS-VERSION ";
    u32 i, k;
    out[0] = 0;
    for (i = 0; i + sizeof m < n; i++) {
        for (k = 0; m[k] && b[i + k] == (u8)m[k]; k++) { }
        if (m[k]) continue;
        i += k;
        for (k = 0; k < 15 && i + k < n && ((b[i + k] >= '0' && b[i + k] <= '9') || b[i + k] == '.'); k++) out[k] = (char)b[i + k];
        out[k] = 0;
        return;
    }
}

/* a against b: 1 newer, 0 the same or not known, -1 older; no number is
 * older than any. */
int inst_cmp(const char *a, const char *b)
{
    if (!a[0] || !b[0]) return a[0] ? 1 : b[0] ? -1 : 0;
    while (*a || *b) {
        u32 x = 0, y = 0;
        while (*a >= '0' && *a <= '9') x = x * 10 + (u32)(*a++ - '0');
        while (*b >= '0' && *b <= '9') y = y * 10 + (u32)(*b++ - '0');
        if (x != y) return x > y ? 1 : -1;
        if (*a == '.') a++;
        if (*b == '.') b++;
    }
    return 0;
}

static int flopos_on(int dev, u8 *b);

/* The floppy to copy from, looked at before anything is chosen: in the
 * drive, FLOPOS's, and which FLOPOS; with there, which FLOPOS is on disk
 * dev too.  1 it will do; -1 no floppy, -2 not FLOPOS's, 0 it would not
 * read (inst_why). */
int inst_floppy(int dev, int there)
{
    static u8 sec[512];
    u8 *root = s_chunk, *k = s_chunk + 16384;
    u32 i, c, at = 0, guard = 0, ker = ~0u, saf = 0;
    s_why = "";
    s_fver[0] = s_hver[0] = 0;
    if (!floppy_ready(sec)) return s_why == NO_FLOPPY ? -1 : s_why == NOT_OURS ? -2 : 0;
    if (!floppy(S->root, (S->rootn * 32 + 511) / 512, root)) return fail("Floppy refuse to read");
    for (i = 0; i < S->rootn && root[i * 32]; i++) {
        if (root[i * 32 + 11] & 0x18) continue;          /* a folder, a label, a long name's piece */
        if (is_name(root + i * 32, "KERNEL  BIN")) ker = i;
        if (is_name(root + i * 32, "SAFFRAN PIX")) saf = 1;
    }
    if (ker == ~0u || !saf) { fail(NOT_OURS); return -2; }
    for (c = g16(root + ker * 32 + 26); c >= 2 && c < S->maxc && guard++ < S->maxc && at + S->spc <= 32; c = sfat(c), at += S->spc)
        if (!src_read(S->data + (c - 2) * S->spc, S->spc, k + at * 512)) return fail("Floppy refuse to read");
    ver_in(k, at * 512, s_fver);
    if (there && flopos_on(dev, sec)) {                  /* the disk's boot sector says where its kernel is (hdboot.S) */
        u32 kl = g32(sec + 504), kn = g16(sec + 508);
        if (kn > 32) kn = 32;
        if (kn && rd(dev, P_START + kl, (int)kn, k)) ver_in(k, kn * 512, s_hver);
    }
    return 1;
}

/* A new FAT32 from sector 63 to the disk's end: Microsoft's cluster
 * size for that size (fatgen103's table: to 260 MB half a kilobyte, to
 * 8 GB 4 KB, to 16 GB 8 KB, to 32 GB 16 KB, past it 32 KB) and its sum
 * for the table's length.  0 if that is no FAT32: under 32.5 MB, or
 * fewer than 65,525 clusters. */
static int layout32(u32 disk)
{
    u32 t, size = disk - P_START;
    if (disk <= P_START + 66600) return 0;
    d_spc = size <= 532480 ? 1 : size <= 16777216 ? 8 : size <= 33554432 ? 16 : size <= 67108864 ? 32 : 64;
    t = (256 * d_spc + 2) / 2;
    d_f32 = 1; d_size = size; d_res = 32;
    d_spf = (size - 32 + t - 1) / t;
    d_data = 32 + 2 * d_spf;
    if (size <= d_data) return 0;
    d_clusters = (size - d_data) / d_spc;
    return d_clusters >= 65525;
}

/* The partition's boot sector, pointing at the kernel and Saffran: and on
 * FAT32 its copy first. */
static int write_boot(const u8 serial[4])
{
    static u8 sec[512];
    u8 *x = sec + (d_f32 ? 64 : 36);
    memcpy(sec, hd_boot, 512);
    p16(sec + 11, 512); sec[13] = (u8)d_spc; p16(sec + 14, d_res); sec[16] = 2;
    sec[21] = 0xF8; p16(sec + 24, 63); p16(sec + 26, 16); p32(sec + 28, P_START);
    if (d_f32) {
        p32(sec + 32, d_size); p32(sec + 36, d_spf); p32(sec + 44, d_rootc); p16(sec + 48, d_fsi); p16(sec + 50, d_bk);
    } else {
        p16(sec + 17, O_ROOT_N); p16(sec + 19, O_SIZE); p16(sec + 22, O_SPF);
    }
    x[0] = 0x80; x[2] = 0x29;
    memcpy(x + 3, serial, 4);
    memcpy(x + 7, d_f32 ? "FLOPOS     FAT32   " : "FLOPOS     FAT12   ", 19);
    p32(sec + 498, c_lba(s_saf_c)); p16(sec + 502, s_saf_n);    /* where the two files are (hdboot.S) */
    p32(sec + 504, c_lba(s_ker_c)); p16(sec + 508, s_ker_n);
    return (!d_f32 || !d_bk || put(d_bk, 1, sec)) && put(0, 1, sec);
}

/* The FATs.  FAT12: twelve bits a cluster, from s_tab.  FAT32 in place:
 * the sectors changed, the spare copy first.  A new FAT32: the whole of
 * both, each cluster given out pointing at the next and a run's last
 * ending it, the rest free. */
static int write_fats(void)
{
    u8 *b = s_chunk;
    u32 i, s, n, copy, zero = 0;
    if (!d_f32) {
        memset(b, 0, O_SPF * 512);
        for (i = 0; i < 4096 && i < O_SPF * 512 * 2 / 3; i++) {
            u32 o = i + i / 2, v = ((u16 *)s_tab)[i];
            if (i & 1) { b[o] = (u8)((b[o] & 0x0F) | (v << 4)); b[o + 1] = (u8)(v >> 4); }
            else       { b[o] = (u8)v; b[o + 1] = (u8)((b[o + 1] & 0xF0) | ((v >> 8) & 0x0F)); }
        }
        return put(1, O_SPF, b) && put(1 + O_SPF, O_SPF, b);
    }
    if (!s_seq) {
        if (s_fcbad) return fail("Hard disk refuse to read");
        for (copy = 2; copy-- > 0; )
            for (i = 0; i < FC; i++)
                if (s_fcd[i] && !put(d_res + copy * d_spf + s_fcs[i], 1, s_tab + i * 512)) return 0;
        return 1;
    }
    for (s = 0; s < d_spf; s += n) {
        n = d_spf - s > 128 ? 128 : d_spf - s;
        if (!zero) {                                  /* past the clusters given out, one chunk of zeros serves */
            zero = s * 128 >= s_next;
            for (i = 0; i < n * 128; i++) {
                u32 c = s * 128 + i, v = 0;
                if (c < 2) v = c ? 0x0FFFFFFFu : 0x0FFFFFF8u;
                else if (c < s_next) v = (s_tab[c >> 3] >> (c & 7)) & 1 ? 0x0FFFFFFFu : c + 1;
                p32(b + i * 4, v);
            }
        }
        for (copy = 0; copy < 2; copy++) if (!put(d_res + copy * d_spf + s, n, b)) return 0;
        s_fatd = 2 * (s + n);
        tell(6);
    }
    return 1;
}

/* FSInfo (Microsoft's): the free clusters and where to look first; its
 * copy beside the boot sector's. */
static int write_fsi(u32 free, u32 next)
{
    u8 *b = s_chunk;
    memset(b, 0, 512);
    p32(b, 0x41615252u); p32(b + 484, 0x61417272u); p32(b + 488, free); p32(b + 492, next); p32(b + 508, 0xAA550000u);
    return put(d_fsi, 1, b) && (!d_bk || put(d_bk + 1, 1, b));
}

/* The MBR's code; with table, FLOPOS's partition as the only one in it,
 * from 63 for d_size sectors, FAT32 (0x0C), active. */
static int write_mbr(int table)
{
    u8 *b = s_chunk, *e = b + 446;
    if (table) {
        memset(b, 0, 512);
        e[0] = 0x80;                             /* active */
        e[1] = 1; e[2] = 1; e[3] = 0;            /* CHS of 63 */
        e[4] = 0x0C;                             /* FAT32, by LBA */
        e[5] = 254; e[6] = 0xFF; e[7] = 0xFF;    /* its end past what CHS can say */
        p32(e + 8, P_START);
        p32(e + 12, d_size);
        b[510] = 0x55; b[511] = 0xAA;
    } else if (!rd(s_dev, 0, 1, b)) return fail("Hard disk refuse to read");
    memcpy(b, hd_mbr, 446);
    return wr(s_dev, 0, 1, b) ? 1 : fail("Hard disk refuse to write");
}

int inst_install(int dev, void (*note)(int stage, int pct))
{
    static u8 sec[512];
    u32 sectors;
    char model[48];
    int used;

    s_dev = dev; s_note = note; s_why = "";
    if (A->disk_hard() && dev == 0) return fail("I dey run from that disk. Start from floppy");   /* decreasemehere.c says so first */
    if (!A->hd_probe(dev, &sectors, model, sizeof model, &used)) return fail("No disk dey there");
    if (!layout32(sectors)) return fail("That disk small pass 33 MB");
    d_fsi = 1; d_bk = 6;

    /* The floppy's layout. */
    if (!floppy_ready(sec)) return 0;
    s_seq = 1;
    s_fatw = 2 * d_spf;

    /* Flat: the new MBR, an empty partition and no boot sector yet. */
    if (note) note(1, 0);
    if (!write_mbr(1)) return 0;
    memset(s_chunk, 0, 32 * 512);
    if (!put(0, 32, s_chunk)) return 0;

    /* Everything on the floppy, the top folder first at cluster 2. */
    s_stage = 2;
    if (note) note(2, 0);
    d_rootc = copy_dir(0, 0, 0);
    if (d_rootc == 0xFFFFFFFFu) return 0;
    if (!s_saf_c || !s_ker_c) return fail("This floppy no get kernel");

    /* The FATs, FSInfo, and the boot sector, last. */
    if (!write_fats() || !write_fsi(d_clusters - (s_next - 2), s_next)) return 0;
    { u8 r[4]; A->random(r, 4); if (!write_boot(r)) return 0; }
    A->format(s_line, sizeof s_line, "[install] disk %u: FAT32, %u clusters of %u bytes, %u used, kernel at %u\n",
              (u32)dev, d_clusters, CL_BYTES, s_next - 2, c_lba(s_ker_c));
    A->wire(s_line);
    if (note) note(3, 100);
    return 1;
}

/* ---- making it new ------------------------------------------------------- */

/* Whether FLOPOS is on dev, its layout in d_ when it is: 1 the old 32 MB
 * of FAT12, 2 FAT32. */
static int flopos_on(int dev, u8 *b)
{
    u32 size, i;
    if (dev < 0 || dev > 3) return 0;
    if (!rd(dev, 0, 1, b) || g16(b + 510) != 0xAA55) return 0;
    if ((b[446 + 4] != 0x01 && b[446 + 4] != 0x0C) || g32(b + 446 + 8) != P_START) return 0;
    size = g32(b + 446 + 12);
    if (!rd(dev, P_START, 1, b) || g16(b + 11) != 512 || b[16] != 2) return 0;
    for (i = 0; i < 8; i++) if (b[3 + i] != (u8)"FLOPOS  "[i]) return 0;
    if (g16(b + 22)) {
        d_f32 = 0; d_spc = O_SPC; d_res = 1; d_spf = O_SPF; d_data = O_DATA; d_clusters = O_CLUSTERS; d_size = O_SIZE; d_bk = 0;
        return b[13] == O_SPC && g16(b + 14) == 1 && g16(b + 17) == O_ROOT_N && g16(b + 19) == O_SIZE && size >= O_SIZE;
    }
    d_f32 = 1; d_spc = b[13]; d_res = g16(b + 14); d_spf = g32(b + 36); d_size = g32(b + 32);
    d_rootc = g32(b + 44); d_fsi = g16(b + 48); d_bk = g16(b + 50);
    d_data = d_res + 2 * d_spf;
    if (!d_spc || (d_spc & (d_spc - 1)) || g16(b + 17) || g16(b + 40) || d_size > size || d_size <= d_data ||
        !d_fsi || d_fsi >= d_res || d_bk >= d_res || d_bk == d_fsi) return 0;
    d_clusters = (d_size - d_data) / d_spc;
    return d_clusters <= d_spf * 128 - 2 && d_rootc >= 2 && d_rootc < d_clusters + 2 ? 2 : 0;
}

/* Whether FLOPOS is on dev, to be made new (inst_upgrade). */
int inst_flopos(int dev)
{
    static u8 b[512];
    return flopos_on(dev, b) != 0;
}

/* The user's, at the top: kept from the disk. */
static int keep_file(const u8 *e)
{
    static const char *const k[] = { "JOURNAL TXT", "STATE   BIN", "BOOKMARKTXT", "SITES   TXT", "OWL     TXT" };
    u32 i;
    for (i = 0; i < sizeof k / sizeof k[0]; i++) if (is_name(e, k[i])) return 1;
    return 0;
}
static int old_doc(const u8 *e)          /* WRITE1.MD .. WRITE8.MD, from before the inventory */
{
    return e[0] == 'W' && e[1] == 'R' && e[2] == 'I' && e[3] == 'T' && e[4] == 'E' && e[5] >= '1' && e[5] <= '8' &&
           e[6] == ' ' && e[7] == ' ' && e[8] == 'M' && e[9] == 'D' && e[10] == ' ';
}
static int is_inventory(const u8 *e) { return (e[11] & 0x10) && is_name(e, "INVENT~1   "); }
static int real(const u8 *e) { return e[0] && e[0] != 0xE5 && e[11] != 0x0F && !(e[11] & 0x08); }

/* The disk's entry of the same name and kind as the floppy's e (at k), 0
 * for none. */
static const u8 *twin(const u8 *e, const u8 *droot, u32 dn, u32 *k)
{
    for (*k = 0; *k < dn && droot[*k * 32]; ++*k)
        if (real(droot + *k * 32) && is_name(droot + *k * 32, (const char *)e) &&
            ((droot[*k * 32 + 11] ^ e[11]) & 0x10) == 0) return droot + *k * 32;
    return 0;
}

/* Whether the disk's d stays instead of the floppy's e: the user's.  The
 * settings keep at any size from 512 (store.c): an 8 KB one from before
 * 1.49 too. */
static int stays(const u8 *e, const u8 *d)
{
    return d && ((e[11] & 0x10) ? is_inventory(e) :
                 keep_file(e) && (g32(d + 28) == g32(e + 28) || (is_name(e, "STATE   BIN") && g32(d + 28) >= 512)));
}

/* The sectors a floppy file takes, or a folder with all that is in it:
 * what staying on the disk spares the bar. */
static u32 tree(const u8 *e, int depth)
{
    u32 c = g16(e + 26), n = 0, guard = 0, i, save = s_top;
    u8 *b;
    for (; c >= 2 && c < S->maxc && guard++ < S->maxc; c = sfat(c)) {
        n += S->spc;
        if (!(e[11] & 0x10) || depth > 32 || !(b = take(S->spc * 512))) continue;
        if (src_read(S->data + (c - 2) * S->spc, S->spc, b))
            for (i = 0; i < S->spc * 16 && b[i * 32]; i++)
                if (real(b + i * 32) && b[i * 32] != '.') n += tree(b + i * 32, depth + 1);
        s_top = save;
    }
    return n;
}

int inst_upgrade(int dev, void (*note)(int stage, int pct))
{
    static u8 sec[512];
    u8 *droot, *nroot, *sroot, *carried, serial[4];
    u32 i, j = 0, k, c, n, kept = 0, fresh = 0, freed = 0, dn, nmax, nfree = ~0u;

    s_dev = dev; s_note = note; s_why = "";
    if (!flopos_on(dev, sec)) return fail("No FLOPOS dey that disk to promote");
    memcpy(serial, sec + (d_f32 ? 67 : 39), 4);
    if (!floppy_ready(sec)) return 0;
    dn = d_f32 ? ROOT_MAX : O_ROOT_N;
    nmax = dn;
    droot = (u8 *)take(dn * 32);
    nroot = (u8 *)take(ROOT_MAX * 32);
    sroot = (u8 *)take(s_fl.rootn * 32);
    carried = (u8 *)take(dn);
    if (!droot || !nroot || !sroot || !carried) return fail("Memory no reach");
    memset(droot, 0, dn * 32);
    memset(nroot, 0, ROOT_MAX * 32);
    memset(carried, 0, dn);

    /* The disk as it is: its top folder, its FAT (FAT12: all of it), the
     * free count its FSInfo keeps. */
    if (!d_f32) {
        if (!rd(dev, P_START + O_ROOT, O_ROOT_N * 32 / 512, droot) || !rd(dev, P_START + 1, O_SPF, s_chunk))
            return fail("Hard disk refuse to read");
        for (i = 0; i < 4096; i++) {
            u32 o = i + i / 2, v = (u32)s_chunk[o] | ((u32)s_chunk[o + 1] << 8);
            ((u16 *)s_tab)[i] = (u16)((i & 1) ? v >> 4 : v & 0xFFF);
        }
    } else {
        for (n = 0, c = d_rootc, k = 0; c >= 2 && c < d_clusters + 2; c = fget(c)) {
            if (n >= dn || ++k > d_clusters) return fail("Too many files for the top folder");
            if (!rd(dev, P_START + c_lba(c), (int)(d_spc < (dn - n) / 16 ? d_spc : (dn - n) / 16), droot + n * 32))
                return fail("Hard disk refuse to read");
            n += d_spc * 16;
        }
        if (s_fcbad || !rd(dev, P_START + d_fsi, 1, sec)) return fail("Hard disk refuse to read");
        if (g32(sec) == 0x41615252u && g32(sec + 484) == 0x61417272u && g32(sec + 488) <= d_clusters) nfree = g32(sec + 488);
    }
    if (!floppy(s_fl.root, (s_fl.rootn * 32 + 511) / 512, sroot)) return fail("Floppy refuse to read");

    s_seq = 0;
    s_stage = 4;
    for (i = 0; i < s_fl.rootn && sroot[i * 32]; i++)       /* the bar: only what will be copied */
        if (real(sroot + i * 32) && stays(sroot + i * 32, twin(sroot + i * 32, droot, dn, &k))) {
            n = tree(sroot + i * 32, 0);
            s_all = s_all > n ? s_all - n : 0;
        }
    if (note) note(4, 0);

    /* The floppy's top folder, entry by entry, each long name's pieces
     * before it: the user's things from the disk, the rest new. */
    for (i = 0; i < s_fl.rootn && sroot[i * 32]; i++) {
        const u8 *e = sroot + i * 32, *d = 0;
        u8 *out;
        if (e[0] == 0xE5) continue;
        if (j >= nmax) return fail("Too many files for the top folder");
        out = nroot + j * 32;
        if (e[11] == 0x0F || (e[11] & 0x08)) { memcpy(out, e, 32); j++; continue; }   /* a long name's piece, the label */
        d = twin(e, droot, dn, &k);
        if (stays(e, d)) {
            memcpy(out, d, 32);                         /* the user's: as the disk has it */
            carried[k] = 1;
            kept++;
        } else {
            u32 at;
            memcpy(out, e, 32);
            p16(out + 20, 0);
            at = (e[11] & 0x10) ? copy_dir(g16(e + 26), 0, 1) : copy_file(e);
            if (at == 0xFFFFFFFFu) goto short_of_room;   /* nothing of the disk's changed: only free room written */
            ent_put(out, at);
            fresh++;
        }
        if (is_name(out, "SAFFRAN PIX")) { s_saf_c = ent_cl(out); s_saf_n = (g32(out + 28) + 511) / 512; }
        if (is_name(out, "KERNEL  BIN")) { s_ker_c = ent_cl(out); s_ker_n = (g32(out + 28) + 511) / 512; }
        j++;
    }
    if (!s_saf_c || !s_ker_c) return fail("This floppy no get kernel");

    /* The disk's own at the top that the floppy does not replace stay,
     * with their long names: the user's, old documents, anything not
     * known.  What the floppy brought a new one of goes. */
    for (i = 0; i < dn && droot[i * 32]; i++) {
        const u8 *e = droot + i * 32;
        int on_floppy = 0;
        if (!real(e) || carried[i]) continue;
        for (k = 0; k < s_fl.rootn && sroot[k * 32]; k++)
            if (real(sroot + k * 32) && is_name(sroot + k * 32, (const char *)e)) { on_floppy = 1; break; }
        if (on_floppy && !(e[11] & 0x10) && !old_doc(e)) {
            free_chain(ent_cl(e));
            freed++;
            continue;
        }
        for (k = i; k > 0 && droot[(k - 1) * 32 + 11] == 0x0F && droot[(k - 1) * 32] != 0xE5; k--) { }
        if (j + (i - k) + 1 > nmax) return fail("Too many files for the top folder");
        for (; k <= i; k++) { memcpy(nroot + j * 32, droot + k * 32, 32); j++; }
        kept++;
    }

    /* FAT32: the top folder's own chain, more joined on if it grew, while
     * the FAT can still change. */
    n = (j * 32 + CL_BYTES - 1) / CL_BYTES;
    if (!n) n = 1;
    if (d_f32) {
        u32 last = 0, have = 0;
        for (c = d_rootc; c >= 2 && c < d_clusters + 2 && have < n; c = fget(c)) { last = c; have++; }
        if (have < n) {
            if (!(c = alloc(n - have))) goto short_of_room;
            fset(last, c);
        }
    }

    /* Switched over: the FATs, the top folder, FSInfo, the MBR's code (its
     * table as it was), and the boot sector last. */
    if (note) note(5, 100);
    if (!write_fats()) return 0;
    else if (!d_f32) { if (!put(O_ROOT, O_ROOT_N * 32 / 512, nroot)) return 0; }
    else {
        memset(s_chunk, 0, CHUNK);
        for (k = 0, c = d_rootc; c >= 2 && c < d_clusters + 2 && k <= d_clusters; c = fget(c), k++)
            if (!put(c_lba(c), d_spc, (k + 1) * CL_BYTES <= ROOT_MAX * 32 ? nroot + k * CL_BYTES : s_chunk)) return 0;
    }
    if (nfree != ~0u) nfree = nfree - s_took + s_gave;
    if (d_f32 && !write_fsi(nfree, ~0u)) return 0;
    if (!write_mbr(0) || !write_boot(serial)) return 0;
    A->format(s_line, sizeof s_line, "[install] disk %u made new: %u things from the floppy, %u kept, %u old ones gone; kernel at %u\n",
              (u32)dev, fresh, kept, freed, c_lba(s_ker_c));
    A->wire(s_line);
    if (note) note(3, 100);
    return 1;
short_of_room:
    if (s_why == NO_FIT) s_why = "No space reach for that disk";
    return 0;
}


void inst_api(const Api *api) { A = api; }
