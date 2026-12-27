/* ===========================================================================
 * fs.c -- files on the floppy, by name.
 *
 * Until now FLOPOS only knew where its own few files were because the
 * build wrote their addresses into the kernel.  Programs that are not
 * part of the kernel need finding the ordinary way: read the floppy's
 * directory, find the name, follow the file allocation table from cluster
 * to cluster.  FAT12, the format every 1.44MB floppy has used since DOS,
 * so a file copied onto this disk from any other computer is found too.
 *
 * The floppy has two parts, and they are treated differently.
 *
 * The system's own files sit in the top folder, where the build put them.
 * They are only read, or rewritten in place inside their own clusters
 * (fs_write_inplace): nothing about their size or where they live ever
 * changes, and the top folder itself is never written.
 *
 * Everything that is yours lives in one folder, INVENTORY, and below it.
 * There FLOPOS does the whole of FAT12: makes files and folders, grows
 * and shrinks them, renames, moves and removes them (the inv_ calls).
 * Every path they take is followed down from that folder and cannot leave
 * it.  Any other computer sees an ordinary folder of ordinary files.
 *
 * Writing goes in an order that a power cut cannot turn into a damaged
 * disk: a file's new contents first, into clusters nothing uses; then the
 * allocation table, its spare copy before the one in use; then the
 * folder's entry, which is the moment the change becomes true; and only
 * then are the old contents let go.  Cut anywhere, a file is whole, old
 * or new.  The worst left behind is a few clusters marked used that
 * nothing owns, which any disk checker returns.  (One exception, told
 * plainly in docs/user-guide/inventory.md: with less room free than the
 * new copy needs, the old one has to give way first.)  A move, cut
 * between its new entry and the old one's going, is finished at the next
 * mount (heal).
 * ===========================================================================
 */
#ifdef FS_HOST                           /* built for this PC, by test/fstest */
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32;
typedef struct { u32 first, size; } FsFile;
typedef struct { char name[1024]; u8 folder; u16 date, time; u32 size; } FsItem;
int   disk_read_run(u32 lba, u32 sectors, u8 *dst);
int   disk_read_bytes(u32 lba, u32 bytes, u8 *dst);
int   disk_write_run(u32 lba, u32 sectors, const u8 *src);
int   disk_read_long(u32 lba, u32 sectors, u8 *dst);
void *halloc(u32 bytes);
void  hgive_back(void *p, u32 bytes);
u32   heap_used(void);
u32   heap_total(void);
static u32 g_ata_writes;                 /* no hard disk written here */
int   rtc_read(u8 *hour, u8 *min, u8 *sec, u16 *year, u8 *month, u8 *day);
static void memcpy8(void *d, const void *s, u32 n) { u8 *a = d; const u8 *b = s; while (n--) *a++ = *b++; }
static const char *iso_path(const char *p) { (void)p; return 0; }          /* no CD here */
static int iso_stat(const char *p, FsItem *it) { (void)p; (void)it; return 0; }
static int iso_list(const char *p, void (*fn)(const FsItem *, void *), void *c) { (void)p; (void)fn; (void)c; return -1; }
static int iso_read(const char *p, u8 *b, u32 m) { (void)p; (void)b; (void)m; return -1; }
static const char *iso_why(void) { return ""; }
static int iso_track(const char *p, u32 *l, u32 *n) { (void)p; (void)l; (void)n; return 0; }
static int iso_music(u32 l, int n, u8 *o) { (void)l; (void)n; (void)o; return -1; }
static int iso_play(u32 l, u32 n) { (void)l; (void)n; return 0; }
static int iso_extent(const char *p, u32 *l, u32 *n) { (void)p; (void)l; (void)n; return 0; }
static int iso_size(u32 *b, u32 *t, u32 *s) { (void)b; (void)t; (void)s; return 0; }
static int iso_blocks(u32 l, u32 n, u8 *o) { (void)l; (void)n; (void)o; return 0; }
static u32 iso_gen(void) { return 0; }
static int s_on;                         /* one disk here */
static int player_cd(const char *p) { (void)p; return 0; }
static const char *player_why(void) { return ""; }
static int player_file(const char *path, int drive) { (void)path; (void)drive; return 0; }
static int disk_swapped(void) { return 0; }                                /* one disk, never swapped */
#define fs_check() ((void)0)
#else
#include "flopos.h"
#include "io.h"
#endif

/* Everything known of a disk, in one place: the one in use (V), and the
 * other drive's, kept aside (fs_use).  Its names are the ones the code
 * below always had. */
#define FAT_SECS 16                      /* a floppy's FAT is 9 sectors    */
#define FC_N 16
#define MARKS 64                         /* fs_read_at's places in one file */
static struct Vol {
    int mounted;
    u32 spc, fat_lba, root_lba, root_n, data_lba, clusters;
    u8 *fat;                             /* the whole first FAT            */
    u8 *root;                            /* the whole root directory       */
    u8 boot[512];
    u32 fats, spf;                       /* how many copies of the FAT, and how long each */
    u8 *spare;                           /* room for the second copy, when it is checked */
    u8 fat_dirty[FAT_SECS];              /* changed in memory, not yet on the disk */
    u8 fat_mend[FAT_SECS];               /* unreadable in the first copy; taken from the spare */
    int checked;                         /* the two copies have been made to agree */
    u32 inv;                             /* the inventory folder's first cluster, 0: none */
    int due;                             /* a move may wait to be finished (heal) */
    u32 have_spf, have_root;             /* what the buffers were made for  */
    int f32;                             /* the disk is FAT32 (fat32 below) */
    u8 fc[FC_N][512];                    /* FAT32: sectors of the table in hand */
    u32 fc_at[FC_N];                     /* which, counted in the table; ~0 none */
    u8 fc_dirty[FC_N];
    u32 fc_turn;
    int fc_bad;                          /* a change was lost: the next flush refuses */
    u32 free, hint;                      /* free clusters, every one; where to look first */
    int pre;                             /* FAT32, the look ahead (fs_idle): 0 not begun, 1 going, 2 done, 3 it found something */
    u32 pre_at, pre_free, pre_w;         /* sectors looked at, free clusters in them, g_ata_writes when it began */
    u32 fsi;                             /* the FSInfo sector, 0: none to keep */
    u8 fsi_sec[512];
    u8 sec[512];                         /* one sector of a folder, in hand */
    u32 sec_lba;                         /* which; ~0 none (set at each mount) */
    /* The file last read a piece at a time (fs_read_at): its cluster
     * number k * mk_step for k below mk_n, so a piece deep in a long file
     * is found from the nearest one, not from its start.  mk_first 0:
     * none (at each mount, and whenever the table changes). */
    u32 mk_first, mk_step, mk_n, mk_c[MARKS];
} V, s_vol2;
#define s_mounted   V.mounted
#define s_spc       V.spc
#define s_fat_lba   V.fat_lba
#define s_root_lba  V.root_lba
#define s_root_n    V.root_n
#define s_data_lba  V.data_lba
#define s_clusters  V.clusters
#define s_fat       V.fat
#define s_root      V.root
#define s_boot      V.boot
#define s_fats      V.fats
#define s_spf       V.spf
#define s_spare     V.spare
#define s_fat_dirty V.fat_dirty
#define s_fat_mend  V.fat_mend
#define s_checked   V.checked
#define s_inv       V.inv
#define s_have_spf  V.have_spf
#define s_have_root V.have_root
#define s_f32       V.f32
#define s_fc        V.fc
#define s_fc_at     V.fc_at
#define s_fc_dirty  V.fc_dirty
#define s_fc_turn   V.fc_turn
#define s_fc_bad    V.fc_bad
#define s_free      V.free
#define s_hint      V.hint
#define s_fsi       V.fsi
#define s_fsi_sec   V.fsi_sec
#define s_sec       V.sec
#define s_sec_lba   V.sec_lba
static const char *s_why = "";

static u16 get16(const u8 *p) { return (u16)(p[0] | (p[1] << 8)); }
static u32 get32(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static void put16(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
static void put32(u8 *p, u32 v) { put16(p, v); put16(p + 2, v >> 16); }

#define EOC (s_f32 ? 0x0FFFFFFFu : 0xFFFu)   /* the end of a chain, as written */
/* Where an entry's first cluster is: the low half at 26, and on FAT32
 * the high half at 20 (on FAT12 that word is always 0). */
static u32 ent_cl(const u8 *e) { return get16(e + 26) | (s_f32 ? (u32)get16(e + 20) << 16 : 0); }
static void ent_put(u8 *e, u32 c) { put16(e + 26, c); put16(e + 20, s_f32 ? c >> 16 : 0); }
static int f32_mount(void);
static int s_copy_open;                  /* clusters taken in memory, the copy not yet listed */
static u32 s_gen;                        /* mounts and changes so far, on either drive (inv_read_at) */
static int heal(void);
/* Another floppy noticed (disk.c): forgotten here, but not in the middle
 * of a copy, whose writes the swap stops anyway (disk_write_run). */
static int swapped(void) { return s_copy_open ? 0 : disk_swapped(); }

/* The layout comes from the floppy's own boot sector, not from what a
 * 1.44MB disk is supposed to look like. */
int fs_mount(void)
{
    u32 reserved, fats, spf, total, i;

    (void)swapped();                     /* another floppy: its own tables, read afresh */
    if (s_mounted) return 1;
    s_gen++;                             /* inv_read_at's file looked up again */
    s_sec_lba = ~0u;
    V.mk_first = 0;
    if (!disk_read_run(0, 1, s_boot)) return 0;
    if (get16(s_boot + 11) != 512) return 0;
    s_f32 = 0;
    if (!get16(s_boot + 17) && !get16(s_boot + 22)) {    /* no fixed top folder, no small FAT: FAT32 */
        if (!f32_mount()) return 0;
        goto top;
    }
    s_spc = s_boot[13];
    reserved = get16(s_boot + 14);
    fats = s_boot[16];
    s_root_n = get16(s_boot + 17);
    total = get16(s_boot + 19);
    spf = get16(s_boot + 22);
    /* A floppy changed on another computer can say anything here: only
     * what a FAT12 floppy can be, and never more than the buffers were
     * first made for (the floppy may be swapped while FLOPOS runs). */
    if (!s_spc || s_spc > 64 || !reserved || !fats || fats > 2 || !spf || spf > FAT_SECS ||
        !s_root_n || s_root_n > 512 || !total) return 0;

    s_fat_lba = reserved;
    s_root_lba = reserved + fats * spf;
    s_data_lba = s_root_lba + (s_root_n * 32 + 511) / 512;
    if (total <= s_data_lba) return 0;
    s_clusters = (total - s_data_lba) / s_spc;
    if (s_clusters > 4084) return 0;     /* FAT16, by the count alone: its table is not FAT12's */
    if (s_clusters > spf * 512 * 2 / 3 - 2) s_clusters = spf * 512 * 2 / 3 - 2;   /* what the table can hold */

    s_fats = fats; s_spf = spf;
    if (!s_fat) {
        s_fat = (u8 *)halloc(spf * 512);
        s_spare = (u8 *)halloc(spf * 512);
        s_root = (u8 *)halloc(((s_root_n * 32 + 511) / 512) * 512);
        if (!s_fat || !s_spare || !s_root) { s_fat = 0; return 0; }
        s_have_spf = spf; s_have_root = s_root_n;
    }
    if (spf > s_have_spf || s_root_n > s_have_root) return 0;
    for (i = 0; i < FAT_SECS; i++) s_fat_dirty[i] = 0;
    if (!disk_read_run(s_fat_lba, spf, s_fat)) {
        /* A sector of the table will not read: a write to it was cut
         * short.  The spare copy is written first, so it has that sector
         * whole. */
        if (fats < 2) return 0;
        for (i = 0; i < spf; i++) {
            if (disk_read_run(s_fat_lba + i, 1, s_fat + i * 512)) continue;
            if (!disk_read_run(s_fat_lba + spf + i, 1, s_fat + i * 512)) return 0;
            s_fat_mend[i] = 1;
            s_checked = 0;
        }
    }
    if (!disk_read_run(s_root_lba, (s_root_n * 32 + 511) / 512, s_root)) return 0;

    /* The folder that is yours: INVENTORY, under the short name every
     * FAT12 reader sees it by. */
top:
    s_inv = 0;
    for (i = 0; i < s_root_n; i++) {
        const u8 *e = s_root + i * 32;
        static const char inv[] = "INVENT";
        u32 k;
        if (e[0] == 0x00) break;
        if (e[0] == 0xE5 || (e[11] & 0x18) != 0x10) continue;
        for (k = 0; k < 6 && e[k] == (u8)inv[k]; k++) { }
        if (k == 6) { s_inv = ent_cl(e); break; }
    }
    if (s_inv < 2 || s_inv >= s_clusters + 2) s_inv = 0;
    s_mounted = V.due = 1;
    if (!s_copy_open) heal();            /* a move cut short, finished */
    return 1;
}

static int  cl_ok(u32 c) { return c >= 2 && c < s_clusters + 2; }
static u32  cl_lba(u32 c) { return s_data_lba + (c - 2) * s_spc; }

/* ===========================================================================
 * FAT32, for a CF card, from Microsoft's FAT specification (FAT: General
 * Overview of On-Disk Format, 1.03).  The same folders, entries and long
 * names as FAT12; what differs is here.  A cluster's entry in the table
 * is four bytes, of which the top four bits are kept as they were found.
 * The top folder is a chain of clusters like any other (BPB_RootClus).
 * The table can be megabytes, so it is not held whole: FC_N of its
 * sectors are kept in hand, and changed ones go to the disk at each
 * flush, the spare copy before the one in use, as on FAT12.  How many
 * clusters are free, and where to look for the next, is kept in the FSInfo
 * sector, written after the table; at the first change of a session the
 * whole table is read, both copies made to agree, and the count made
 * right again, so a power cut costs at most a wrong count until then.
 * ===========================================================================
 */
static u32 next_cluster(u32 c);

static int f32_flush(void)
{
    u32 copy, i;
    if (s_fc_bad) return 0;
    for (copy = s_fats; copy-- > 0; )
        for (i = 0; i < FC_N; i++)
            if (s_fc_dirty[i] && !disk_write_run(s_fat_lba + copy * s_spf + s_fc_at[i], 1, s_fc[i])) return 0;
    for (i = 0; i < FC_N; i++) s_fc_dirty[i] = 0;
    if (!s_fsi || (get32(s_fsi_sec + 488) == s_free && get32(s_fsi_sec + 492) == s_hint)) return 1;
    put32(s_fsi_sec + 488, s_free);
    put32(s_fsi_sec + 492, s_hint);
    return disk_write_run(s_fsi, 1, s_fsi_sec);
}

/* The slot holding cluster c's entry, read in if need be; -1 if it will
 * not read from either copy.  With every slot changed, they go to the
 * disk first, as a flush would: never anything but what a flush writes. */
static int f32_slot(u32 c)
{
    u32 s = c / 128, i;
    for (i = 0; i < FC_N; i++) if (s_fc_at[i] == s) return (int)i;
    for (i = 0; i < FC_N && s_fc_dirty[s_fc_turn]; i++) s_fc_turn = (s_fc_turn + 1) % FC_N;
    if (s_fc_dirty[s_fc_turn] && !f32_flush()) return -1;
    i = s_fc_turn;
    s_fc_turn = (s_fc_turn + 1) % FC_N;
    s_fc_at[i] = ~0u;
    if (!disk_read_run(s_fat_lba + s, 1, s_fc[i]) &&
        (s_fats < 2 || !disk_read_run(s_fat_lba + s_spf + s, 1, s_fc[i]))) return -1;
    s_fc_at[i] = s;
    return (int)i;
}

static u32 f32_get(u32 c)
{
    int i = f32_slot(c);
    return i < 0 ? 0x0FFFFFF7u : get32(s_fc[i] + c % 128 * 4) & 0x0FFFFFFFu;   /* unreadable: as if bad */
}

static void f32_set(u32 c, u32 v)
{
    int i = f32_slot(c);
    u8 *p;
    u32 old;
    if (i < 0) { s_fc_bad = 1; return; }
    p = s_fc[i] + c % 128 * 4;
    old = get32(p) & 0x0FFFFFFFu;
    if (!old && v) { s_free--; s_hint = c < s_clusters ? c + 1 : 2; }
    else if (old && !v) s_free++;
    put32(p, (get32(p) & 0xF0000000u) | (v & 0x0FFFFFFFu));
    s_fc_dirty[i] = 1;
}

/* The whole table, a piece at a time: free clusters counted; and with
 * fix, a sector of the one in use that will not read taken from the spare
 * and written back, and the spare made like the one in use wherever they
 * differ.  The one in use wins: the folders, written after it, agree with
 * it.  An 8 GB card's table is 15,000 sectors a copy, so the pieces are
 * 64 KB of each, in room borrowed from the heap and given back (kept for
 * the next time if something was handed out after it meanwhile); with the
 * heap nearly full, 4 KB through the slots. */
#define SCAN_N 128
static u8 *s_scan;
static int f32_scan(int fix)
{
    u32 s, k, j, n, free = 0, sp = s_fat_lba + s_spf, used = heap_used(), m = FC_N / 2, big = SCAN_N * 1024;
    u8 *a = s_scan, *b;
    int r = 0;
    if (!a && heap_total() - used >= big + 262144u) a = (u8 *)halloc(big);
    if (a) m = SCAN_N; else a = s_fc[0];
    b = a + m * 512;
    for (k = 0; k < FC_N; k++) { s_fc_at[k] = ~0u; s_fc_dirty[k] = 0; }
    for (s = 0; s < s_spf; s += n) {
        n = s_spf - s < m ? s_spf - s : m;
        if (!disk_read_long(s_fat_lba + s, n, a))
            for (k = 0; k < n; k++) {
                if (disk_read_run(s_fat_lba + s + k, 1, a + k * 512)) continue;
                if (s_fats < 2 || !disk_read_run(sp + s + k, 1, a + k * 512)) goto out;
                if (fix && !disk_write_run(s_fat_lba + s + k, 1, a + k * 512)) goto out;
            }
        if (fix && s_fats > 1) {
            int have = disk_read_long(sp + s, n, b);
            for (k = 0; k < n; k++) {
                for (j = 0; have && j < 512 && a[k * 512 + j] == b[k * 512 + j]; j++) { }
                if (j < 512 && !disk_write_run(sp + s + k, 1, a + k * 512)) goto out;
            }
        }
        for (j = 0; j < n * 128; j++) {
            u32 c = s * 128 + j;
            if (c >= 2 && c < s_clusters + 2 && !(get32(a + j * 4) & 0x0FFFFFFFu)) free++;
        }
    }
    s_free = free;
    if (s_hint < 2 || s_hint >= s_clusters + 2) s_hint = 2;
    r = 1;
out:
    if (m == SCAN_N && !s_scan) { hgive_back(a, big); if (heap_used() != used) s_scan = a; }
    return r;
}

/* The look the first change makes (f32_scan with fix), taken ahead in
 * spare time (fs_idle), a piece at a time: both copies of the table read
 * and compared, the free clusters counted.  It counts only while nothing
 * has been written to a hard disk since it began (a write: begun again),
 * and only if both copies read and matched throughout; anything else and
 * the first change looks at the whole table itself, as before.  1: a
 * piece done. */
#define PRE_N 8
static u8 *s_pre_buf;
static u32 s_pre_top;                    /* heap_used() just after it was taken */
static void pre_give_back(void)          /* only if nothing was taken after it */
{
    if (s_pre_buf && heap_used() == s_pre_top) { hgive_back(s_pre_buf, 2 * PRE_N * 512); s_pre_buf = 0; }
}
static int pre_piece(void)
{
    u32 s = V.pre_at, n = s_spf - s < PRE_N ? s_spf - s : PRE_N, j;
    u8 *a = s_pre_buf, *b = a + PRE_N * 512;
    if (V.pre_w != g_ata_writes) { V.pre = 0; return 0; }    /* written meanwhile: begun again later */
    if (!disk_read_long(s_fat_lba + s, n, a) ||
        (s_fats > 1 && !disk_read_long(s_fat_lba + s_spf + s, n, b))) { V.pre = 3; return 0; }
    for (j = 0; s_fats > 1 && j < n * 128; j++)
        if (((u32 *)a)[j] != ((u32 *)b)[j]) { V.pre = 3; return 0; }
    for (j = 0; j < n * 128; j++) {
        u32 c = s * 128 + j;
        if (c >= 2 && c < s_clusters + 2 && !(get32(a + j * 4) & 0x0FFFFFFFu)) V.pre_free++;
    }
    V.pre_at = s + n;
    if (V.pre_at >= s_spf) V.pre = 2;
    return 1;
}

static int f32_mount(void)
{
    u32 reserved = get16(s_boot + 14), fats = s_boot[16], total = get32(s_boot + 32), spf = get32(s_boot + 36);
    u32 flags = get16(s_boot + 40), n, c, k;
    s_spc = s_boot[13];
    if (!s_spc || s_spc > 64 || (s_spc & (s_spc - 1)) || !reserved || !fats || fats > 2 || !spf ||
        spf > 0x200000u || get16(s_boot + 42)) return 0;    /* version 0.0 only */
    s_fat_lba = reserved; s_fats = fats; s_spf = spf;
    if (flags & 0x80) {                  /* mirroring off: only the active copy is used */
        if ((flags & 15) >= fats) return 0;
        s_fat_lba += (flags & 15) * spf;
        s_fats = 1;
    }
    s_data_lba = reserved + fats * spf;
    if (total <= s_data_lba) return 0;
    s_clusters = (total - s_data_lba) / s_spc;
    if (s_clusters > spf * 128 - 2) s_clusters = spf * 128 - 2;   /* what the table can hold */
    if (s_clusters > 0x0FFFFFF5u) s_clusters = 0x0FFFFFF5u;       /* the highest a cluster may be numbered */
    if (s_clusters < 65525) return 0;    /* fewer is FAT12 or FAT16, by the count alone */
    s_f32 = 1;
    s_fc_bad = 0;
    V.pre = 0;
    for (k = 0; k < FC_N; k++) { s_fc_at[k] = ~0u; s_fc_dirty[k] = 0; }
    s_fsi = get16(s_boot + 48);
    if (s_fsi && s_fsi < reserved && disk_read_run(s_fsi, 1, s_fsi_sec) && get32(s_fsi_sec) == 0x41615252u &&
        get32(s_fsi_sec + 484) == 0x61417272u && get32(s_fsi_sec + 508) == 0xAA550000u) {
        s_free = get32(s_fsi_sec + 488);
        s_hint = get32(s_fsi_sec + 492);
    } else { s_fsi = 0; s_free = ~0u; }
    if (s_free > s_clusters && !f32_scan(0)) return 0;          /* not known: counted */
    if (s_hint < 2 || s_hint >= s_clusters + 2) s_hint = 2;
    /* The top folder, as much of it as the buffer holds: only read here,
     * as on FAT12, for the system's files and INVENTORY. */
    if (!s_root) { s_root = (u8 *)halloc(1024 * 32); if (!s_root) return 0; s_have_root = 1024; }
    for (n = 0, c = get32(s_boot + 44), k = 0; cl_ok(c) && k++ <= s_clusters; c = next_cluster(c)) {
        u32 take = (s_have_root - n) / 16;
        if (take > s_spc) take = s_spc;
        if (!take) break;
        if (!disk_read_run(cl_lba(c), take, s_root + n * 32)) return 0;
        n += take * 16;
    }
    s_root_n = n;
    return n != 0;
}

static u32 next_cluster(u32 c)
{
    u32 off = c + c / 2, v;
    if (s_f32) return f32_get(c);
    v = get16(s_fat + off);
    return (c & 1) ? v >> 4 : v & 0xFFF;
}

/* "scribe.app" -> "SCRIBE  APP" */
static int to83(const char *name, char out[11])
{
    int i = 0, n;
    for (n = 0; n < 11; n++) out[n] = ' ';
    for (n = 0; name[i] && name[i] != '.' && n < 8; i++, n++)
        out[n] = (name[i] >= 'a' && name[i] <= 'z') ? (char)(name[i] - 32) : name[i];
    if (name[i] && name[i] != '.') return 0;            /* name too long  */
    if (name[i] == '.') i++;
    for (n = 8; name[i] && n < 11; i++, n++)
        out[n] = (name[i] >= 'a' && name[i] <= 'z') ? (char)(name[i] - 32) : name[i];
    return name[i] == 0;
}

int fs_find(const char *name, FsFile *f)
{
    char want[11];
    u32 i;
    int k;

    if (!fs_mount() || !to83(name, want)) return 0;
    for (i = 0; i < s_root_n; i++) {
        const u8 *e = s_root + i * 32;
        if (e[0] == 0x00) break;                         /* end of the list */
        if (e[0] == 0xE5) continue;                      /* deleted         */
        if (e[11] & 0x18) continue;                      /* label or folder */
        for (k = 0; k < 11 && e[k] == (u8)want[k]; k++) { }
        if (k < 11) continue;
        f->first = ent_cl(e);
        f->size = get32(e + 28);
        return 1;
    }
    return 0;
}

/* Where a top-folder file lies, if it is in one piece and a whole number
 * of sectors long: what store.c writes in place.  0 otherwise. */
int fs_one_piece(const char *name, u32 *lba, u32 *sectors)
{
    FsFile f;
    u32 c, n, i;
    if (!fs_find(name, &f) || !f.size || f.size % 512 || !cl_ok(f.first)) return 0;
    n = (f.size + s_spc * 512 - 1) / (s_spc * 512);
    for (c = f.first, i = 1; i < n; i++, c++)
        if (next_cluster(c) != c + 1 || !cl_ok(c + 1)) return 0;
    *lba = cl_lba(f.first);
    *sectors = f.size / 512;
    return 1;
}

/* The floppy's own number, from its boot sector (writefloppy.sh gives
 * each floppy it writes a new one).  0: the sector has none. */
u32 fs_serial(void)
{
    if (!fs_mount() || s_f32 || s_boot[38] != 0x29) return 0;
    return get32(s_boot + 39);
}

/* Visit every file, for listings. */
/* Is this (first cluster, size) a file in the top folder, no longer than
 * the file really is?  What an app hands back is checked with this. */
int fs_is_file(const FsFile *f)
{
    u32 i;
    if (!fs_mount()) return 0;
    for (i = 0; i < s_root_n; i++) {
        const u8 *e = s_root + i * 32;
        if (e[0] == 0x00) break;
        if (e[0] == 0xE5 || (e[11] & 0x18)) continue;
        if (ent_cl(e) == f->first && f->size <= get32(e + 28)) return 1;
    }
    return 0;
}

void fs_each(void (*fn)(const char *name, u32 size, void *ctx), void *ctx)
{
    u32 i;
    if (!fs_mount()) return;
    for (i = 0; i < s_root_n; i++) {
        const u8 *e = s_root + i * 32;
        char name[13];
        int k, n = 0;
        if (e[0] == 0x00) break;
        if (e[0] == 0xE5 || (e[11] & 0x18)) continue;
        for (k = 0; k < 8 && e[k] != ' '; k++) name[n++] = (char)e[k];
        if (e[8] != ' ') {
            name[n++] = '.';
            for (k = 8; k < 11 && e[k] != ' '; k++) name[n++] = (char)e[k];
        }
        name[n] = 0;
        fn(name, get32(e + 28), ctx);
    }
}

/* Walk the file's chain a run of consecutive clusters at a time, so a file
 * that is all in one piece -- every file on a disk this build made -- is
 * a handful of cylinder reads, its last part in the same one as the rest
 * (a command for it alone came a sector late and waited a whole turn).
 * `write` chooses which way the data goes. */
static u32 s_skip;                       /* sectors of the first cluster passed over (fs_read_at) */
static int walk(const FsFile *f, u8 *buf, u32 bytes, int write)
{
    u32 c = f->first, done = 0, guard = 0, per = s_spc * 512, skip = s_skip;

    s_skip = 0;
    while (done < bytes) {
        u32 start = c, run = 1, lba, sectors, take;
        if (c < 2 || c >= s_clusters + 2) return 0;
        while (done + run * per - skip * 512 < bytes && next_cluster(c) == c + 1 && cl_ok(c + 1) && (run < 64 || !write)) {
            c++;
            run++;
        }
        lba = s_data_lba + (start - 2) * s_spc + skip;
        sectors = run * s_spc - skip;
        skip = 0;
        take = sectors * 512;
        if (take > bytes - done && !write) {
            /* The last piece: only what buf holds is copied out. */
            return disk_read_bytes(lba, bytes - done, buf + done);
        }
        if (take > bytes - done) {
            /* The last piece: a whole number of sectors, the last one
             * padded, so nothing past the end of buf is read. */
            static u8 tail[512];
            u32 full = (bytes - done) / 512, rest = (bytes - done) % 512;
            if (full) {
                if (!disk_write_run(lba, full, buf + done)) return 0;
                done += full * 512;
                lba += full;
            }
            if (rest) {
                u32 k;
                for (k = 0; k < 512; k++) tail[k] = k < rest ? buf[done + k] : 0;
                if (!disk_write_run(lba, 1, tail)) return 0;
                done += rest;
            }
            break;
        }
        if (write ? !disk_write_run(lba, sectors, buf + done)
                  : !disk_read_run(lba, sectors, buf + done)) return 0;
        done += take;
        c = next_cluster(c);
        if (++guard > s_clusters) return 0;
        if (!cl_ok(c) && done < bytes) return 0;         /* chain too short */
    }
    return 1;
}

int fs_read(const FsFile *f, u8 *buf, u32 max)
{
    u32 n = f->size < max ? f->size : max;
    if (!fs_mount()) return -1;
    if (n == 0) return 0;
    return walk(f, buf, n, 0) ? (int)n : -1;
}

/* n bytes of the file from `from` on (a multiple of 512), for one read a
 * piece at a time (the music player's, owl's): the chain followed to
 * there from the nearest place marked on the way before.  1 if they came. */
int fs_read_at(const FsFile *f, u32 from, u8 *buf, u32 n)
{
    FsFile g = *f;
    u32 per = s_spc * 512, k, want, i;
    if (!fs_mount() || (from & 511) || from > f->size || n > f->size - from) return 0;
    if (V.mk_first != f->first) {
        V.mk_first = f->first; V.mk_n = 1; V.mk_c[0] = f->first;
        V.mk_step = f->size / per / MARKS + 1;
    }
    want = from / per;
    i = want / V.mk_step;
    if (i >= V.mk_n) i = V.mk_n - 1;
    g.first = V.mk_c[i];
    for (k = i * V.mk_step; k < want; ) {
        if (!cl_ok(g.first)) return 0;
        g.first = next_cluster(g.first);
        if (!(++k % V.mk_step) && k / V.mk_step == V.mk_n && V.mk_n < MARKS) V.mk_c[V.mk_n++] = g.first;
    }
    s_skip = from % per / 512;
    return !n || walk(&g, buf, n, 0);
}

/* Exactly the file's size, into exactly the file's clusters.  Callers pad
 * their data to f->size first. */
int fs_write_inplace(const FsFile *f, const u8 *buf)
{
    if (!fs_mount() || f->size == 0) return 0;
    return walk(f, (u8 *)buf, f->size, 1);
}

/* ===========================================================================
 * The inventory: the whole of FAT12, inside one folder.
 * ===========================================================================
 */
const char *inv_why(void) { return s_why; }
static int no(const char *why) { s_why = why; return 0; }

static int s_io;                         /* the floppy failed to read       */

/* The floppy was written underneath (pull.c), or swapped (disk.c): read
 * it all again. */
void fs_forget(void) { s_mounted = 0; s_checked = 0; s_sec_lba = ~0u; }

#ifndef FS_HOST
/* Before a write.  The drive's change line tells of a swap (fdc.c), but a
 * drive may have none, or say nothing: so once the motor has stood still
 * since the last look, the floppy's boot sector and first FAT are read
 * again (one command, on the cylinder the FAT is written to anyway) and
 * compared with the ones held.  Every file's place follows from those.
 * Another floppy: nothing of the old one's is believed (disk.c). */
static int s_on;                         /* the drive in V: 0 FLOPOS's own, 1 the other */
static int s_look;                       /* inv_drive: look now, whether or not the motor stopped */
void fs_check(void)
{
    u32 i, n = s_spf + 1;               /* a FAT12 floppy's at most 17: within the first track */
    if (s_on == disk_is_hard() && s_mounted && s_fat_lba == 1 && (fdc_rested() | s_look) && disk_read(0, (int)n))
        for (i = 0; i < n * 512; i++)
            if (DISK_BUF[i] != (i < 512 ? s_boot[i] : s_fat[i - 512])) { g_swapped = 1; break; }
    (void)swapped();
}

/* ---- the other drive ----------------------------------------------------
 * The inventory shows the drive FLOPOS did not start from too: the hard
 * disk's FAT partition when it started from the floppy, the floppy when it
 * started from the hard disk.  The same code works on it: what is known of
 * each disk is swapped into V for the length of a call (apps.c), and
 * disk.c's reads and writes then go to that drive. */
int fs_use(int d)
{
    int was = s_on;
    u32 *a = (u32 *)&V, *b = (u32 *)&s_vol2, i, t;
    if (d == s_on) return was;
    for (i = 0; i < sizeof V / 4; i++) { t = a[i]; a[i] = b[i]; b[i] = t; }
    s_on = d;
    g_disk_flip = d;
    return was;
}

/* Another floppy (disk.c): the floppy's tables forgotten, in V or aside. */
static u32 s_swaps;                      /* floppies swapped so far */
void fs_forget_floppy(void)
{
    s_swaps++;
    if (s_on == disk_is_hard()) fs_forget();
    else s_vol2.mounted = s_vol2.checked = 0;
}

/* The disk FLOPOS runs from was written underneath (DECREASEMEHERE's
 * Promote me): its tables forgotten, in V or aside. */
void fs_forget_own(void)
{
    if (s_on == 0) fs_forget();
    else s_vol2.mounted = s_vol2.checked = 0;
}

/* Drive d looked at, a swap noticed: how many floppies have been swapped
 * so far (a swap still to be dealt with counts), -1 when it cannot be
 * read.  d | 2: the floppy's first sectors read now (before a write).
 * Not while a copy waits on the app: its tables stand. */
int inv_drive(int d)
{
    int was = fs_use(d & 1), r;
    s_look = d >> 1;
    if (!s_copy_open) fs_check();
    s_look = 0;
    r = fs_mount() ? (int)(s_swaps + (g_swapped != 0)) : (no("It will not read."), -1);
    fs_use(was);
    return r;
}
#endif

/* Something went wrong halfway: forget what was changed in memory and
 * believe the floppy again. */
static int bail(const char *why)
{
    s_mounted = 0;
    s_checked = 0;                       /* a write may have reached one copy of the table only */
    s_sec_lba = ~0u;
    return no(why);
}

static int sec_load(u32 lba)
{
    if (s_sec_lba == lba) return 1;
    s_sec_lba = ~0u;
    if (!disk_read_run(lba, 1, s_sec)) { s_io = 1; return 0; }
    s_sec_lba = lba;
    return 1;
}

static int sec_save(void) { return disk_write_run(s_sec_lba, 1, s_sec); }

/* ---- the allocation table -------------------------------------------------- */

static void fat_set(u32 c, u32 v)
{
    u32 off = c + c / 2;
    V.mk_first = 0;                      /* a chain may have changed */
    if (s_f32) { f32_set(c, v); return; }
    if (c & 1) { s_fat[off] = (u8)((s_fat[off] & 0x0F) | (v << 4)); s_fat[off + 1] = (u8)(v >> 4); }
    else       { s_fat[off] = (u8)v; s_fat[off + 1] = (u8)((s_fat[off + 1] & 0xF0) | ((v >> 8) & 0x0F)); }
    s_fat_dirty[off / 512] = 1;
    s_fat_dirty[(off + 1) / 512] = 1;
}

/* What changed, onto the floppy: the spare copy first, the one in use last. */
static int fat_flush(void)
{
    u32 copy, i;
    if (s_f32) return f32_flush();
    for (copy = s_fats; copy-- > 0; )
        for (i = 0; i < s_spf; i++)
            if (s_fat_dirty[i] && !disk_write_run(s_fat_lba + copy * s_spf + i, 1, s_fat + i * 512))
                return 0;
    for (i = 0; i < FAT_SECS; i++) s_fat_dirty[i] = 0;
    return 1;
}

/* The very last cluster is never given out.  It is a good cluster, but
 * some readers (mtools among them) take a chain that reaches it for a
 * damaged disk, and the floppy has to read anywhere. */
static u32 fat_free(void)
{
    u32 c, n = 0;
    if (s_f32) return s_free - (next_cluster(s_clusters + 1) == 0);
    for (c = 2; c <= s_clusters; c++) n += next_cluster(c) == 0;
    return n;
}

static u32 chain_len(u32 c)
{
    u32 n = 0;
    while (cl_ok(c) && n <= s_clusters) { n++; c = next_cluster(c); }
    return n;
}

static void chain_free(u32 c)
{
    u32 n = 0;
    while (cl_ok(c) && n++ <= s_clusters) {
        u32 next = next_cluster(c);
        fat_set(c, 0);
        c = next;
    }
}

/* n free clusters, linked into a chain: the lowest there are, so a file
 * on a fresh disk is in one piece.  The caller has counted that there are
 * enough. */
static u32 chain_alloc(u32 n)
{
    u32 c, first = 0, prev = 0, k, at = s_f32 && s_hint <= s_clusters ? s_hint : 2;   /* FAT32: from where FSInfo says */
    for (k = 0; k < s_clusters - 1 && n; k++) {       /* not the last cluster: mtools refuses a chain into it */
        c = at + k <= s_clusters ? at + k : at + k - (s_clusters - 1);
        if (next_cluster(c)) continue;
        if (prev) fat_set(prev, c); else first = c;
        fat_set(c, EOC);
        prev = c;
        n--;
    }
    return first;
}

static int sec_same(u32 i)
{
    u32 k;
    for (k = 0; k < 512 && s_spare[i * 512 + k] == s_fat[i * 512 + k]; k++) { }
    return k == 512;
}

/* An entry of the table can lie across two sectors, and a cut between
 * them leaves it half old, half new: a number that points anywhere.  The
 * copies are written spare first, each from its first changed sector up,
 * so a cut while the one in use was being written shows as its sector k
 * already like the spare's and k+1 not yet: then the spare's entry is the
 * whole one.  Any other difference, the one in use is whole. */
static int mend_tears(void)
{
    u32 k, c;
    for (k = 0; k + 1 < s_spf; k++) {
        u32 b = (k + 1) * 512 - 1;               /* the last byte of sector k */
        for (c = b * 2 / 3 - 1; c <= b * 2 / 3 + 1 && c + c / 2 != b; c++) { }
        if (c + c / 2 != b || !sec_same(k) || sec_same(k + 1)) continue;
        {
            u32 v = get16(s_spare + b);
            fat_set(c, (c & 1) ? v >> 4 : v & 0xFFF);
        }
        if (!disk_write_run(s_fat_lba + k + 1, 1, s_fat + (k + 1) * 512)) return 0;
    }
    for (k = 0; k < FAT_SECS; k++) s_fat_dirty[k] = 0;
    return 1;
}

/* Before the first change of a session: is there an inventory, and do the
 * two copies of the table agree?  If a write was once cut short between
 * them, the one in use wins (after mend_tears): it matches the folders,
 * which are written after it.  The spare is put right from its last
 * sector down, so that a cut here never looks like a cut in the one in
 * use. */
static int s_piping;                     /* inv_pipe is waiting on the app: nothing else is written */
static int ready(void)
{
    u32 i;
    if (s_piping) return no("A copy is going.");
    s_gen++;                             /* a change coming: inv_read_at's file looked up again */
    s_io = 0;
    s_sec_lba = ~0u;
    fs_check();
    if (!fs_mount()) return no("The floppy will not read.");
    if (!s_inv) return no("This floppy has no inventory folder.");
    if (V.due && !heal()) return no("The floppy would not take it.");
    if (s_checked) return 1;
    if (s_f32) {
#ifdef FLOPOS_AB
        u32 t0 = ms_now(), had = V.pre == 2 ? s_spf : V.pre == 1 ? V.pre_at : 0;
#endif
        while (V.pre == 1 && pre_piece()) { }    /* begun in spare time: the rest now */
        if (V.pre == 2 && V.pre_w == g_ata_writes) {
            s_free = V.pre_free;                 /* both copies the same throughout: all f32_scan would do */
            if (s_hint < 2 || s_hint >= s_clusters + 2) s_hint = 2;
        } else if (!f32_scan(1)) return no("The floppy would not take it.");
#ifdef FLOPOS_AB
        serial_printf("[fs] first change: %u of %u sectors of the table looked at ahead, %s; %u ms\n",
                      had, s_spf, V.pre == 2 ? "the rest now" : "all again now", ms_now() - t0);
#endif
        V.pre = 0;
        pre_give_back();
        if (!f32_flush()) return no("The floppy would not take it.");
        s_checked = 1;
        return 1;
    }
    if (s_fats > 1) {
        int have = disk_read_run(s_fat_lba + s_spf, s_spf, s_spare);
        if (have && !mend_tears()) return no("The floppy would not take it.");
        for (i = s_spf; i-- > 0; ) {
            if (have && sec_same(i)) continue;
            if (!disk_write_run(s_fat_lba + s_spf + i, 1, s_fat + i * 512)) return no("The floppy would not take it.");
        }
    }
    for (i = 0; i < s_spf; i++)
        if (s_fat_mend[i]) {
            if (!disk_write_run(s_fat_lba + i, 1, s_fat + i * 512)) return no("The floppy would not take it.");
            s_fat_mend[i] = 0;
        }
    s_checked = 1;
    return 1;
}

#ifndef FS_HOST
/* Spare time (main.c, between frames): the card's table looked over ahead
 * of the first change, a piece a call, so a first copy starts at once.
 * Only a card already in use (mounted) and FAT32, never while a disk is
 * busy or a copy goes; 8 KB of the heap for it, given back when done. */
int fs_idle(void)
{
    static int in;
    int d = 1 - disk_is_hard(), was, did;
    struct Vol *v = d == s_on ? &V : &s_vol2;
    if (in || s_piping || fdc_busy() || ide_busy() || !v->mounted || !v->f32 || v->checked || v->pre > 1)
        return 0;
    if (!s_pre_buf) {
        if (heap_total() - heap_used() < 2 * PRE_N * 512 + 262144u) return 0;
        s_pre_buf = (u8 *)halloc(2 * PRE_N * 512);
        if (!s_pre_buf) return 0;
        s_pre_top = heap_used();
    }
    in = 1;
    was = fs_use(d);
    if (!V.pre) { V.pre = 1; V.pre_at = V.pre_free = 0; V.pre_w = g_ata_writes; }
    did = pre_piece();
#ifdef FLOPOS_AB
    if (V.pre == 2) serial_printf("[fs] the card's table looked at ahead: %u sectors, both copies the same\n", s_spf);
#endif
    if (V.pre > 1) pre_give_back();
    fs_use(was);
    in = 0;
    return did;
}

/* Full Delulu wrote the card while FLOPOS runs from the floppy: what is
 * known of the card is read again before it is next used, as for the
 * disk FLOPOS runs from (fs_forget_own). */
void fs_forget_card(void)
{
    if (s_on == 1) fs_forget();
    else s_vol2.mounted = s_vol2.checked = 0;
}
#endif

/* ---- long names ----------------------------------------------------------------
 * A name that is not eight letters, a dot and three -- or has small
 * letters, spaces, å -- is kept as Windows 95 keeps one (VFAT): its letters
 * in entries of their own, thirteen to an entry, just before the ordinary
 * entry, which carries a short stand-in (HOLIDA~1.TXT) and a checksum of
 * it in each of the long name's entries.  A computer that knows only short
 * names skips them; one that knows long names checks the sum, so a long
 * name left behind by a cut belongs to nothing and is passed over.
 *
 * Names are FLOPOS strings: a byte below 0x80 is itself, 0x80..0xFF the
 * font's codes (å is 0x86, é is 0xE9), 0x1F and three bytes a wide
 * character by its Unicode number.  On the disk they are Unicode. */
#define LFN_MAX 255                      /* letters in a long name: FAT's most */
#define ENTS 21                          /* the entries a name takes at most: 20 parts and its own */

typedef struct {
    char s83[11];                        /* as a short name, if it is one   */
    int  is83;                           /* it fits eight-dot-three at all  */
    int  upper;                          /* ... and needs no long name to keep its look */
    u16  lng[LFN_MAX + 1];
    int  nl;
} Name;

static int nm_next(const char **ps, const char *end)
{
    const u8 *p = (const u8 *)*ps;
    int c;
    if (*ps >= end || !p[0]) return 0;
    c = p[0];
    if (c == 0x1F && *ps + 4 <= end && (p[1] & 0x80) && (p[2] & 0x80) && (p[3] & 0x80)) {
        *ps += 4;
        return ((p[1] & 0x7F) << 14) | ((p[2] & 0x7F) << 7) | (p[3] & 0x7F);
    }
    *ps += 1;
    return c;
}

static int nm_put(char *d, int c)
{
    if (c < 0x100) { d[0] = (char)c; return 1; }
    d[0] = 0x1F;
    d[1] = (char)(0x80 | ((c >> 14) & 0x7F));
    d[2] = (char)(0x80 | ((c >> 7) & 0x7F));
    d[3] = (char)(0x80 | (c & 0x7F));
    return 4;
}

/* The font's codes to Unicode and back (as app.h's a_unicode). */
static u32 uni_of(int c)
{
    static const u16 moved[6] = { 0xA1, 0xA3, 0x20AC, 0xA7, 0xA8, 0xB0 };
    if (c >= 0x100) return c < 0x10000 ? (u32)c : 0;   /* past one UTF-16 unit: not kept */
    switch (c) {
    case 0x80: return 0xC5; case 0x81: return 0xC4; case 0x82: return 0xD6;
    case 0x86: return 0xE5; case 0x87: return 0xE4; case 0x88: return 0xF6;
    }
    if (c >= 0x8A && c <= 0x8F) return moved[c - 0x8A];
    if (c >= 0x20 && c < 0x7F) return (u32)c;
    if (c >= 0xB4) return (u32)c;
    return 0;
}

static int of_uni(u32 cp)
{
    switch (cp) {
    case 0xC5: return 0x80; case 0xC4: return 0x81; case 0xD6: return 0x82;
    case 0xE5: return 0x86; case 0xE4: return 0x87; case 0xF6: return 0x88;
    case 0xA1: return 0x8A; case 0xA3: return 0x8B; case 0x20AC: return 0x8C;
    case 0xA7: return 0x8D; case 0xA8: return 0x8E; case 0xB0: return 0x8F;
    }
    if (cp >= 0x20 && cp < 0x7F) return (int)cp;
    if (cp >= 0xB4 && cp <= 0xFF) return (int)cp;
    if (cp >= 0x100 && cp < 0x10000) return (int)cp;
    return '_';                          /* nothing this machine can write */
}

/* A Unicode letter as a FLOPOS string's bytes (iso.c's names): how many. */
int fs_letter(char *d, u32 cp) { return nm_put(d, of_uni(cp)); }

/* Big and small the same, for finding: Latin, Latin-1 and Cyrillic. */
static u16 fold(u16 c)
{
    if (c >= 'a' && c <= 'z') return (u16)(c - 32);
    if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return (u16)(c - 32);
    if (c >= 0x430 && c <= 0x44F) return (u16)(c - 32);
    if (c >= 0x450 && c <= 0x45F) return (u16)(c - 80);
    return c;
}

static u8 sfn_sum(const u8 *e)
{
    u8 sum = 0;
    int k;
    for (k = 0; k < 11; k++) sum = (u8)(((sum & 1) << 7) + (sum >> 1) + e[k]);
    return sum;
}

/* A long name being read, an entry at a time, from the end of it. */
typedef struct { u16 n[LFN_MAX + 1]; int nl, next, ok; u8 sum; u32 start; } LfnRead;

static void lfn_take(LfnRead *l, const u8 *e, u32 ord)
{
    static const u8 at[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    int k = e[0] & 0x3F, j;
    if (e[0] & 0x40) {                   /* the end of the name, which comes first */
        l->ok = k >= 1 && k <= 20;
        l->sum = e[13];
        l->start = ord;
        l->nl = k * 13;                  /* unless a 0 ends it sooner */
    } else if (!l->ok || k != l->next || e[13] != l->sum) { l->ok = 0; return; }
    if (!l->ok) return;
    l->next = k - 1;
    for (j = 0; j < 13; j++) {
        int i = (k - 1) * 13 + j;
        u16 c = get16(e + at[j]);
        if ((e[0] & 0x40) && c == 0x0000 && i < l->nl) l->nl = i;
        if (i >= l->nl) continue;
        if (i >= LFN_MAX) { l->ok = 0; return; }   /* longer than this machine keeps: the short name is used */
        l->n[i] = c;
    }
}

/* The long name that goes with this short entry, if one does. */
static int lfn_for(LfnRead *l, const u8 *e)
{
    int ok = l->ok && l->next == 0 && l->sum == sfn_sum(e) && l->nl > 0;
    l->ok = 0;
    return ok;
}

/* ---- folders --------------------------------------------------------------- */
typedef struct { u32 c, s, i, ord, guard; int going; } DirIt;

/* The next entry of a folder, in s_sec; 0 at the end of its clusters, or
 * if the floppy fails (s_io). */
static u8 *dir_next(DirIt *it)
{
    if (it->going) {
        it->ord++;
        if (++it->i == 16) {
            it->i = 0;
            if (++it->s == s_spc) {
                it->s = 0;
                it->c = next_cluster(it->c);
                if (++it->guard > s_clusters) return 0;
            }
        }
    }
    it->going = 1;
    if (!cl_ok(it->c) || !sec_load(cl_lba(it->c) + it->s)) return 0;
    return s_sec + it->i * 32;
}

static void dir_begin(DirIt *it, u32 c)
{
    it->c = c; it->s = it->i = it->ord = it->guard = 0; it->going = 0;
}

/* Where an entry is, and the entry.  lfn is where its long name begins,
 * just before it (the entry itself if it has none); ln its long name. */
typedef struct { u32 lba, idx, ord, lfn; u8 e[32]; u16 ln[LFN_MAX + 1]; int nl; } Slot;

static int same_long(const u16 *a, int na, const u16 *b, int nb)
{
    int k;
    if (na != nb) return 0;
    for (k = 0; k < na; k++) if (fold(a[k]) != fold(b[k])) return 0;
    return 1;
}

/* An entry by its short name, or by its long one in either case. */
static int dir_find(u32 dirc, const Name *want, Slot *out)
{
    DirIt it;
    LfnRead l;
    u8 *e;
    u32 run = ~0u;
    int k, has;
    l.ok = 0;
    dir_begin(&it, dirc);
    while ((e = dir_next(&it))) {
        if (e[0] == 0x00) break;
        if (e[0] == 0xE5) { run = ~0u; l.ok = 0; continue; }
        if ((e[11] & 0x3F) == 0x0F) { if (run == ~0u) run = it.ord; lfn_take(&l, e, it.ord); continue; }
        has = lfn_for(&l, e);
        for (k = 0; k < 11 && e[k] == (u8)want->s83[k]; k++) { }
        if (!(e[11] & 0x08) && ((want->is83 && k == 11) || (has && same_long(l.n, l.nl, want->lng, want->nl)))) {
            out->lba = s_sec_lba; out->idx = it.i; out->ord = it.ord;
            out->lfn = run != ~0u ? run : it.ord;
            memcpy8(out->e, e, 32);
            out->nl = has ? l.nl : 0;
            for (k = 0; k < out->nl; k++) out->ln[k] = l.n[k];
            return 1;
        }
        run = ~0u;
    }
    return 0;
}

/* Is there an entry with this short name?  For making stand-ins. */
static int short_taken(u32 dirc, const char s83[11])
{
    Name n;
    Slot sl;
    int k;
    for (k = 0; k < 11; k++) n.s83[k] = s83[k];
    n.is83 = 1; n.nl = 0;
    return dir_find(dirc, &n, &sl);
}

static int dir_strike(u32 dirc, u32 from, u32 to);

/* need free entries in a row in a folder, all in one sector, so that they
 * go onto the floppy in one write; the folder grows if they are not
 * there.  A name too long for one sector (over 195 letters) runs on into
 * the next: its parts are written first and the entry itself last
 * (dir_put), so a cut between leaves only parts that belong to nothing.
 * End marks left before them become free entries first, or the entries
 * would come after the end.  out->ord is the first of them. */
static int dir_room(u32 dirc, u32 need, Slot *out)
{
    DirIt it;
    u8 *e;
    u32 last = dirc, c, j, k, run = 0, first = 0, ord = 0, end = ~0u, ncl;
    dir_begin(&it, dirc);
    while ((e = dir_next(&it))) {
        last = it.c;
        ord = it.ord + 1;
        if (!it.i && need <= 16) run = 0;
        if (!e[0] && end == ~0u) end = it.ord;
        if (e[0] == 0x00 || e[0] == 0xE5) {
            if (!run++) first = it.ord;
            if (run == need) {
                out->ord = first;
                if (end < first && !dir_strike(dirc, end, first - 1)) return bail("The floppy would not take it.");
                return 1;
            }
        } else run = 0;
    }
    if (s_io) return bail("The floppy will not read.");
    if (end < ord && !dir_strike(dirc, end, ord - 1)) return bail("The floppy would not take it.");
    ncl = (need + 16 * s_spc - 1) / (16 * s_spc);
    if (fat_free() < ncl) return no("There is no room left on the floppy.");
    c = chain_alloc(ncl);
    for (k = 0; k < 512; k++) s_sec[k] = 0;
    for (j = c, k = 0; k < ncl * s_spc; k++) {
        if (k && !(k % s_spc)) j = next_cluster(j);
        s_sec_lba = cl_lba(j) + k % s_spc;
        if (!sec_save()) return bail("The floppy would not take it.");
    }
    /* The new clusters taken first, then linked on, each its own write: in
     * one, a cut could link the folder to a cluster still marked free,
     * which the next file would be given. */
    if (!fat_flush()) return bail("The floppy would not take it.");
    fat_set(last, c);
    if (!fat_flush()) return bail("The floppy would not take it.");
    out->ord = ord;                              /* at the start of the new clusters */
    return 1;
}

static int slot_put(const Slot *s)
{
    if (!sec_load(s->lba)) return 0;
    memcpy8(s_sec + s->idx * 32, s->e, 32);
    return sec_save();
}

/* n entries into a folder from entry `from` on, all in one sector
 * (dir_room): one write, so a cut leaves the name whole or not at all. */
static int dir_put(u32 dirc, u32 from, const u8 (*ents)[32], u32 n)
{
    DirIt it;
    u8 *e;
    dir_begin(&it, dirc);
    while ((e = dir_next(&it))) {
        if (it.ord >= from + n) break;
        if (it.ord < from) continue;
        memcpy8(e, ents[it.ord - from], 32);
        if (it.i == 15 || it.ord == from + n - 1) { if (!sec_save()) return 0; }
    }
    return !s_io;
}

/* Strike out entries from..to of a folder: the entry and any long name.
 * The sector with the entry itself goes first, then those before it, a
 * write each: a name another machine spread over two sectors may leave
 * parts that belong to nothing, passed over, but never the file under
 * its short name alone. */
static int dir_strike(u32 dirc, u32 from, u32 to)
{
    DirIt it;
    u8 *e;
    u32 lo = to & ~15u;
    if (lo < from) lo = from;
    dir_begin(&it, dirc);
    while ((e = dir_next(&it))) {
        if (it.ord < lo) continue;
        e[0] = 0xE5;
        if (it.ord == to) return sec_save() && (lo == from || dir_strike(dirc, from, lo - 1));
    }
    return 0;
}

/* The date and time, the way FAT12 keeps them. */
static void stamp(u8 *e, int made)
{
    u8 h = 0, mi = 0, se = 0, mo = 1, da = 1;
    u16 yr = 1980;
    u32 d, t;
    if (!rtc_read(&h, &mi, &se, &yr, &mo, &da) || yr < 1980 || yr > 2107) { yr = 1980; mo = 1; da = 1; h = mi = se = 0; }
    d = ((u32)(yr - 1980) << 9) | ((u32)mo << 5) | da;
    t = ((u32)h << 11) | ((u32)mi << 5) | (se / 2);
    if (made) { put16(e + 14, t); put16(e + 16, d); }
    put16(e + 18, d);
    put16(e + 22, t); put16(e + 24, d);
}

/* ---- moves, finished -------------------------------------------------------
 * A move or a rename puts the new entry in before the old one goes.
 * Cut between, the thing would be listed twice,
 * one copy under two names, and removing either would free the other's.
 * So first the inventory's own "." entry takes a note, in the dates no one
 * reads there: the folder and place of the old entry, and the folder and
 * place of the new one.  It is cleared once the old is gone.  At the next mount,
 * and before any change, a note found is finished (heal). */
#define NOTE 0xA0000000u                  /* in the top of both folders' numbers: a year past 2059 */
static int note(u32 of, u32 oo, u32 nf, u32 no)
{
    u8 *e = s_sec;
    if (!sec_load(cl_lba(s_inv))) return 0;
    if (e[0] != '.') return 1;               /* no "." to note in: as before */
    put16(e + 12, no);
    if (nf) { put32(e + 14, of | NOTE); put16(e + 18, oo); put32(e + 22, nf | NOTE); }
    else stamp(e, 1);
    return sec_save();
}

/* A file's or folder's entry at place ord of a folder, and where the long
 * name just before it begins (~0: none); 0 if there is none there. */
static u8 *ent_at(u32 dirc, u32 ord, u32 *run)
{
    DirIt it;
    u8 *e;
    *run = ~0u;
    dir_begin(&it, dirc);
    while ((e = dir_next(&it)) && e[0] && it.ord < ord)
        *run = e[0] != 0xE5 && (e[11] & 0x3F) == 0x0F ? (*run == ~0u ? it.ord : *run) : ~0u;
    return e && e[0] && e[0] != 0xE5 && e[0] != '.' && (e[11] & 0x3F) != 0x0F ? e : 0;
}

/* The entry at place oo of folder of goes if the one at place no of
 * folder nf is the same in all but its name: a moved folder's ".." set to
 * nf first. */
static int finish(u32 of, u32 oo, u32 nf, u32 no)
{
    u8 *e, old[32];
    u32 run, k;
    if (!(e = ent_at(of, oo, &run))) return !s_io;           /* gone already */
    memcpy8(old, e, 32);
    if (!(e = ent_at(nf, no, &k))) return !s_io;             /* the new one never came: the old stays */
    for (k = 11; k < 32 && e[k] == old[k]; k++) { }
    if (k < 32) return 1;
    if ((old[11] & 0x10) && of != nf) {
        if (!sec_load(cl_lba(ent_cl(old)))) return 0;
        ent_put(s_sec + 32, nf);
        if (!sec_save()) return 0;
    }
    return dir_strike(of, run == ~0u ? oo : run, oo);
}

static int heal(void)
{
    u8 *e = s_sec;
    s_io = 0;
    if (s_inv) {
        if (!sec_load(cl_lba(s_inv))) return 0;
        if (e[0] == '.' && (get32(e + 14) & get32(e + 22)) >> 28 == NOTE >> 28 &&
            (!finish(get32(e + 14) & ~NOTE, get16(e + 18), get32(e + 22) & ~NOTE, get16(e + 12)) || !note(0, 0, 0, 0))) return 0;
    }
    V.due = 0;
    return 1;
}

/* ---- names and paths ---------------------------------------------------------- */
/* One name of a path, as the eleven letters FAT12 keeps: up to eight, a
 * dot, up to three.  Letters, digits and the signs FAT12 allows in a
 * short name, so a file another computer put here can be reached; no
 * spaces, and nothing that begins with a dot, so no path can climb out.
 * Not the names Windows keeps for its devices (CON, NUL, COM1...): it
 * could not open such a file. */
static int sfn_char(char c)
{
    static const char signs[] = "!#$%&'()-@^_`{}~";
    int k;
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return 1;
    for (k = 0; signs[k]; k++) if (c == signs[k]) return 1;
    return 0;
}

static int name83(const char *s, int len, char out[11])
{
    static const char dev[][5] = { "CON ", "PRN ", "AUX ", "NUL ", "COM", "LPT" };
    int i = 0, n, k;
    for (n = 0; n < 11; n++) out[n] = ' ';
    for (n = 0; i < len && s[i] != '.'; i++, n++) {
        char c = s[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (n >= 8 || !sfn_char(c)) return 0;
        out[n] = c;
    }
    if (!n) return 0;
    if (i < len) {
        i++;                                     /* the dot                */
        if (i == len) return 0;
        for (n = 8; i < len; i++, n++) {
            char c = s[i];
            if (c >= 'a' && c <= 'z') c = (char)(c - 32);
            if (n >= 11 || !sfn_char(c)) return 0;
            out[n] = c;
        }
    }
    for (k = 0; k < 6; k++) {
        if (out[0] != dev[k][0] || out[1] != dev[k][1] || out[2] != dev[k][2]) continue;
        if (k < 4 ? out[3] == ' ' : (out[3] >= '1' && out[3] <= '9' && out[4] == ' ')) return 0;
    }
    return 1;
}

/* One name of a path, read: as a short name if it is one, and in Unicode
 * for the long.  0 if it can be neither: nothing in it, more than
 * LFN_MAX letters, a sign Windows will not have in a name (\ / : * ? " < >
 * |), a start with a dot (no path climbs out), an end in a dot or a
 * space, or one of Windows's device names (CON, NUL, COM1...). */
static int name_read(const char *p, int len, Name *n)
{
    static const char bad[] = "\\/:*?\"<>|";
    static const char dev[][5] = { "CON", "PRN", "AUX", "NUL", "COM", "LPT" };
    const char *q = p, *end = p + len;
    char base[5];
    int c, k, nb = 0, lower = 0;
    n->nl = 0;
    while ((c = nm_next(&q, end)) != 0) {
        u32 u = uni_of(c);
        if (!u || u < 0x20 || n->nl >= LFN_MAX) return 0;
        for (k = 0; bad[k]; k++) if (u == (u8)bad[k]) return 0;
        if (c >= 'a' && c <= 'z') lower = 1;
        n->lng[n->nl++] = (u16)u;
    }
    if (!n->nl || n->lng[0] == '.' || n->lng[n->nl - 1] == '.' || n->lng[n->nl - 1] == ' ') return 0;
    for (k = 0; k < n->nl && n->lng[k] != '.' && nb < 4; k++) base[nb++] = (char)fold(n->lng[k]);
    if (k == n->nl || n->lng[k] == '.') {
        for (k = 0; k < 6; k++) {
            if (base[0] != dev[k][0] || nb < 3 || base[1] != dev[k][1] || base[2] != dev[k][2]) continue;
            if (k < 4 ? nb == 3 : (nb == 4 && base[3] >= '1' && base[3] <= '9')) return 0;
        }
    }
    n->is83 = name83(p, len, n->s83);
    n->upper = n->is83 && !lower;
    return 1;
}

/* A short stand-in for a long name: its letters that a short name may
 * have, in capitals, six of them, ~ and a number no other entry in the
 * folder has; and up to three after its last dot. */
static int stand_in(u32 dirc, const Name *n, char out[11])
{
    char b[8], x[3];
    int nb = 0, nx = 0, dot = -1, k, num;
    for (k = 0; k < n->nl; k++) if (n->lng[k] == '.') dot = k;
    for (k = 0; k < (dot < 0 ? n->nl : dot) && nb < 8; k++) {
        u16 c = fold(n->lng[k]);
        if (c == ' ' || c == '.') continue;
        b[nb++] = c < 0x80 && sfn_char((char)c) ? (char)c : '_';
    }
    if (!nb) b[nb++] = '_';
    for (k = dot + 1; dot >= 0 && k < n->nl && nx < 3; k++) {
        u16 c = fold(n->lng[k]);
        if (c == ' ') continue;
        x[nx++] = c < 0x80 && sfn_char((char)c) ? (char)c : '_';
    }
    for (num = 1; num < 1000000; num++) {
        char d[8];
        int nd = 0, t = num, keep;
        while (t) { d[nd++] = (char)('0' + t % 10); t /= 10; }
        keep = nb < 7 - nd ? nb : 7 - nd;
        for (k = 0; k < 11; k++) out[k] = ' ';
        for (k = 0; k < keep; k++) out[k] = b[k];
        out[keep] = '~';
        for (k = 0; k < nd; k++) out[keep + 1 + k] = d[nd - 1 - k];
        for (k = 0; k < nx; k++) out[8 + k] = x[k];
        if (!short_taken(dirc, out)) return !s_io;
    }
    return 0;
}

/* The entries a new thing takes: its long name's parts (if the name needs
 * one), last part first, and then e, its ordinary entry, which gets the
 * short name.  How many, or 0. */
static u32 entries_for(u32 dirc, const Name *n, const u8 e[32], u8 (*out)[32])
{
    static const u8 at[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    char s83[11];
    u32 parts, k, j;
    u8 sum;
    if (n->upper) parts = 0;
    else {
        if (!stand_in(dirc, n, s83)) return 0;
        parts = ((u32)n->nl + 12) / 13;
    }
    memcpy8(out[parts], e, 32);
    memcpy8(out[parts], parts ? s83 : n->s83, 11);
    sum = sfn_sum(out[parts]);
    for (k = 1; k <= parts; k++) {               /* part k sits at parts - k */
        u8 *p = out[parts - k];
        for (j = 0; j < 32; j++) p[j] = 0;
        p[0] = (u8)(k | (k == parts ? 0x40 : 0));
        p[11] = 0x0F;
        p[13] = sum;
        for (j = 0; j < 13; j++) {
            u32 i = (k - 1) * 13 + j;
            put16(p + at[j], i < (u32)n->nl ? n->lng[i] : i == (u32)n->nl ? 0x0000 : 0xFFFF);
        }
    }
    return parts + 1;
}

/* Follow a path down from the inventory.  1: it is there (slot); 0: it is
 * not, but the folder it would be in is (parent, last); 2: the path is the
 * inventory itself; -1: no such folder on the way, or not a name. */
static u32 s_depth;                      /* how many names the last path had */
static int follow(const char *path, u32 *parent, Name *last, Slot *slot)
{
    u32 dir = s_inv, depth = 0;
    const char *p = path;
    for (;;) {
        int len = 0, more;
        while (*p == '/' || *p == '\\') p++;
        if (!*p) { *parent = dir; return depth ? -1 : 2; }
        while (p[len] && p[len] != '/' && p[len] != '\\') len++;
        if (!name_read(p, len, last)) { no("Not a name the floppy can keep."); return -1; }
        p += len;
        while (*p == '/' || *p == '\\') p++;
        more = *p != 0;
        *parent = dir;
        if (++depth > 8) { no("That is too many folders deep."); return -1; }
        s_depth = depth;
        if (!dir_find(dir, last, slot)) {
            if (s_io) { bail("The floppy will not read."); return -1; }
            if (more) { no("There is no such folder."); return -1; }
            return 0;
        }
        if (!more) return 1;
        if (!(slot->e[11] & 0x10)) { no("That is a file, not a folder."); return -1; }
        dir = ent_cl(slot->e);
        if (!cl_ok(dir)) { no("That folder is damaged."); return -1; }
    }
}

static void item_of(const u8 *e, const u16 *ln, int nl, FsItem *it)
{
    int k, n = 0;
    /* The long name, if it has one (255 letters at 4 bytes fit); its short
     * one if a letter of it cannot be written here, so that what is shown
     * can always be opened. */
    for (k = 0; k < nl; k++) {
        int c = of_uni(ln[k]);
        if (c == '_' && ln[k] != '_') { n = 0; break; }
        n += nm_put(it->name + n, c);
    }
    if (!n) {
        for (k = 0; k < 8 && e[k] != ' '; k++) it->name[n++] = (char)e[k];
        if (e[8] != ' ') {
            it->name[n++] = '.';
            for (k = 8; k < 11 && e[k] != ' '; k++) it->name[n++] = (char)e[k];
        }
    }
    it->name[n] = 0;
    it->folder = (e[11] & 0x10) != 0;
    it->size = it->folder ? 0 : get32(e + 28);
    it->time = get16(e + 22);
    it->date = get16(e + 24);
}

/* How many levels of folders there are inside this one: 0 if it holds
 * only files.  Paths go eight names deep and no further, so that nothing
 * can be put where it could not be reached again. */
static u32 s_budget;                     /* entries levels_below may still look at */
static u32 levels_below(u32 c, u32 level)
{
    DirIt it;
    u8 *e;
    u32 most = 0;
    if (level > 8) return 99;
    dir_begin(&it, c);
    while ((e = dir_next(&it))) {
        u32 sub, n;
        if (!s_budget--) return 99;              /* folders that lead back into each other */
        if (e[0] == 0x00) break;
        if (e[0] == 0xE5 || e[0] == '.' || (e[11] & 0x18) != 0x10) continue;
        sub = ent_cl(e);
        n = cl_ok(sub) ? 1 + levels_below(sub, level + 1) : 1;
        if (n > most) most = n;
    }
    return most;
}

/* ---- what apps and the shell call ------------------------------------------- */
int inv_stat(const char *path, FsItem *it)
{
    Slot s;
    u32 parent;
    Name last;
    if (iso_path(path)) { int r = iso_stat(iso_path(path), it); s_why = iso_why(); return r > 0; }
    s_io = 0; s_sec_lba = ~0u; s_why = "";
    if (!fs_mount() || !s_inv) return no("This floppy has no inventory folder.");
    if (follow(path, &parent, &last, &s) != 1) return 0;
    item_of(s.e, s.ln, s.nl, it);
    return 1;
}

/* Everything in a folder ("" is the inventory itself), in the order the
 * floppy has it.  How many, or -1 if there is no such folder. */
int inv_list(const char *dir, void (*fn)(const FsItem *it, void *ctx), void *ctx)
{
    static Slot s;
    DirIt it;
    static FsItem item;
    static LfnRead l;
    u32 parent, c;
    Name last;
    u8 *e;
    int r, n = 0;

    if (iso_path(dir)) { r = iso_list(iso_path(dir), fn, ctx); s_why = iso_why(); return r; }
    s_io = 0; s_sec_lba = ~0u; s_why = "";
    if (!fs_mount() || !s_inv) { no("This floppy has no inventory folder."); return -1; }
    r = follow(dir, &parent, &last, &s);
    if (r == 2) c = s_inv;
    else if (r == 1 && (s.e[11] & 0x10)) c = ent_cl(s.e);
    else { if (r >= 0) no("There is no such folder."); return -1; }
    l.ok = 0;
    dir_begin(&it, c);
    while ((e = dir_next(&it))) {
        int has;
        if (e[0] == 0x00) break;
        if (e[0] == 0xE5) { l.ok = 0; continue; }
        if ((e[11] & 0x3F) == 0x0F) { lfn_take(&l, e, it.ord); continue; }
        has = lfn_for(&l, e);
        if (e[0] == '.' || (e[11] & 0x08)) continue;
        item_of(e, l.n, has ? l.nl : 0, &item);
        fn(&item, ctx);
        n++;
    }
    return n;
}

/* A file's bytes, up to max.  How many, or -1. */
/* A file in the inventory, by its path: where it starts and how long. */
int inv_open(const char *path, FsFile *f)
{
    Slot s;
    u32 parent;
    Name last;
    s_io = 0; s_sec_lba = ~0u; s_why = "";
    if (!fs_mount() || !s_inv) return no("This floppy has no inventory folder.");
    if (follow(path, &parent, &last, &s) != 1) return *s_why ? 0 : no("There is nothing by that name.");
    if (s.e[11] & 0x10) return no("That is a folder.");
    f->first = ent_cl(s.e);
    f->size = get32(s.e + 28);
    return 1;
}

int inv_read(const char *path, u8 *buf, u32 max)
{
    FsFile f;
    if (iso_path(path)) { int r = iso_read(iso_path(path), buf, max); s_why = iso_why(); return r; }
    if (!inv_open(path, &f)) return -1;
    if (fs_read(&f, buf, max) < 0) { no("The floppy will not read it."); return -1; }
    return (int)(f.size < max ? f.size : max);
}

/* Where a file is, on the CD (its first block) or a disk: the last one
 * asked for is remembered, so that a copy's next piece is not looked up
 * again (a CD's folder read for each 32 KB sent its drive back and
 * forth).  By its path, its drive, and the disc or the disk as it was
 * then: a change, a mount or a new disc forgets it.  1, or 0. */
#define RA_NOW (disc ? iso_gen() : s_gen * 2 + (u32)s_on)
static int __attribute__((noinline)) ra_find(const char *path, const char *disc, FsFile *f)
{
    static char was[1024];
    static FsFile k;
    static u32 key;                      /* 0: none */
    u32 i, hit = 1;
    for (i = 0; i < sizeof was; i++) {
        hit &= was[i] == path[i];
        was[i] = path[i];
        if (!path[i]) break;
    }
    if (!disc) (void)fs_mount();         /* another floppy noticed: s_gen moves on */
    if (hit && key == RA_NOW) { *f = k; return 1; }
    key = 0;
    if (disc ? !iso_extent(disc, &f->first, &f->size) : !inv_open(path, f)) return 0;
    k = *f;
    if (i < sizeof was) key = RA_NOW;
    return 1;
}

/* n bytes of a file, in the inventory or on a CD, from `from` on (a
 * multiple of 2048; buf holds n rounded up to one): what the inventory
 * shows of a file without reading it all, and a copy's every piece.  How
 * many came (fewer at its end), or -1. */
int inv_read_at(const char *path, u32 from, u8 *buf, u32 n)
{
    FsFile f;
    const char *disc = iso_path(path);
    u32 k, b;
    if (from & 2047) return -1;
    s_why = "";
    if (!ra_find(path, disc, &f)) { if (disc) s_why = iso_why(); return -1; }
    if (from >= f.size) return 0;
    if (n > f.size - from) n = f.size - from;
    if (!disc) return fs_read_at(&f, from, buf, n) ? (int)n : (no("The floppy will not read it."), -1);
    for (k = 0; k < n; k += b * 2048) {
        b = (n - k + 2047) / 2048;
        if (b > 16) b = 16;
        if (!iso_blocks(f.first + (from + k) / 2048, b, buf + k)) return no(*iso_why() ? iso_why() : "The CD will not read."), -1;
    }
    return (int)n;
}

/* Free and in all, in sectors of 512 bytes: a FAT32 card holds more than
 * 4 GB, which no count of bytes reaches (clusters times their sectors
 * never pass the disk's own count of sectors).  0 when not there. */
u32 inv_spc(void) { return fs_mount() && s_inv ? s_spc : 0; }   /* a cluster, in sectors */
int inv_space(u32 *free_s, u32 *total_s)
{
    *free_s = *total_s = 0;
    if (!fs_mount() || !s_inv) return 0;
    *free_s = fat_free() * s_spc;
    *total_s = s_clusters * s_spc;
    return 1;
}

/* In bytes, at most 4 GB less a byte. */
u32 sec_bytes(u32 s) { return s > 0x7FFFFFu ? 0xFFFFFFFFu : s * 512; }
u32 inv_room(void) { u32 f, t; inv_space(&f, &t); return sec_bytes(f); }
u32 inv_size(void) { u32 f, t; inv_space(&f, &t); return sec_bytes(t); }

/* Make the file, or replace it, with these n bytes. */
/* A new file's entry: name `last` in the folder `parent`, its chain from
 * `first`, n bytes.  s: from the follow that did not find it. */
static int add_file(u32 parent, const Name *last, u32 first, u32 n, Slot *s)
{
    static u8 ents[ENTS][32];
    u32 ne, k;
    u8 e[32];
    for (k = 0; k < 32; k++) e[k] = 0;
    e[11] = 0x20;
    stamp(e, 1);
    ent_put(e, first);
    put32(e + 28, n);
    ne = entries_for(parent, last, e, ents);
    if (!ne || !dir_room(parent, ne, s)) {
        const char *why = *s_why ? s_why : "The floppy will not read.";
        chain_free(first);
        if (s_mounted) fat_flush();
        return no(why);
    }
    if (!dir_put(parent, s->ord, (const u8 (*)[32])ents, ne)) return bail("The floppy would not take it.");
    return 1;
}

int inv_write(const char *path, const u8 *buf, u32 n)
{
    Slot s;
    FsFile f;
    u32 parent, per, need, room, oldc = 0, oldn = 0;
    Name last;
    int r;
    if (iso_path(path)) return no("A CD can only be read.");

    if (!ready()) return 0;
    s_why = "";
    r = follow(path, &parent, &last, &s);
    if (r < 0) return 0;
    if (r == 2) return no("That is the inventory itself.");
    if (r == 1 && (s.e[11] & 0x10)) return no("There is a folder by that name.");
    if (r == 1 && (s.e[11] & 0x01)) return no("That file is marked not to be changed.");
    per = s_spc * 512;
    need = (n + per - 1) / per;
    room = fat_free();
    if (r == 1) { oldc = ent_cl(s.e); oldn = chain_len(oldc); }
    if (need > room) {
        if (need > room + oldn) return no("There is not room on the floppy for that.");
        chain_free(oldc);                        /* so tight that the old copy has to give way first */
        oldc = 0;
    }
    f.first = chain_alloc(need);
    f.size = n;
    if (n && !walk(&f, (u8 *)buf, n, 1)) return bail("The floppy would not take it.");
    if (!fat_flush()) return bail("The floppy would not take it.");
    if (r == 0) {
        if (!add_file(parent, &last, f.first, n, &s)) return 0;
    } else {
        stamp(s.e, 0);
        ent_put(s.e, f.first);
        put32(s.e + 28, n);
        if (!slot_put(&s)) return bail("The floppy would not take it.");
    }
    if (oldc) {
        chain_free(oldc);
        if (!fat_flush()) return bail("The floppy would not take it.");
    }
    return 1;
}

int inv_mkdir(const char *path)
{
    Slot s;
    u32 parent, c, k;
    Name last;
    int r;
    if (iso_path(path)) return no("A CD can only be read.");

    if (!ready()) return 0;
    s_why = "";
    r = follow(path, &parent, &last, &s);
    if (r < 0) return 0;
    if (r) return no("There is already something by that name.");
    for (k = 0; k < (u32)last.nl; k++) if (last.lng[k] == '.') return no("A folder's name has no dot in it.");
    if (s_depth > 7) return no("That is too many folders deep.");
    if (!fat_free()) return no("There is no room left on the floppy.");
    c = chain_alloc(1);
    for (k = 0; k < 512; k++) s_sec[k] = 0;
    for (k = s_spc; k-- > 0; ) {                 /* the first sector last: it holds . and .. */
        s_sec_lba = cl_lba(c) + k;
        if (k == 0) {
            for (r = 0; r < 11; r++) s_sec[r] = s_sec[32 + r] = ' ';
            s_sec[0] = s_sec[32] = s_sec[33] = '.';
            s_sec[11] = s_sec[32 + 11] = 0x10;
            ent_put(s_sec, c);
            ent_put(s_sec + 32, parent);
            stamp(s_sec, 1);
            stamp(s_sec + 32, 1);
        }
        if (!sec_save()) return bail("The floppy would not take it.");
    }
    if (!fat_flush()) return bail("The floppy would not take it.");
    {
        static u8 ents[ENTS][32];
        u8 e[32];
        u32 ne;
        for (k = 0; k < 32; k++) e[k] = 0;
        e[11] = 0x10;
        stamp(e, 1);
        ent_put(e, c);
        ne = entries_for(parent, &last, e, ents);
        if (!ne || !dir_room(parent, ne, &s)) {
            const char *why = *s_why ? s_why : "The floppy will not read.";
            chain_free(c);
            if (s_mounted) fat_flush();
            return no(why);
        }
        if (!dir_put(parent, s.ord, (const u8 (*)[32])ents, ne)) return bail("The floppy would not take it.");
    }
    return 1;
}

/* A file, or a folder with nothing in it. */
int inv_remove(const char *path)
{
    Slot s;
    DirIt it;
    u32 parent, c;
    Name last;
    u8 *e;
    int r;
    if (iso_path(path)) return no("A CD can only be read.");

    if (!ready()) return 0;
    s_why = "";
    r = follow(path, &parent, &last, &s);
    if (r < 0) return 0;
    if (r == 2) return no("That is the inventory itself.");
    if (r == 0) return no("There is nothing by that name.");
    if (s.e[11] & 0x01) return no("That is marked not to be changed.");
    c = ent_cl(s.e);
    if (s.e[11] & 0x10) {
        dir_begin(&it, c);
        while ((e = dir_next(&it))) {
            if (e[0] == 0x00) break;
            if (e[0] != 0xE5 && e[0] != '.') return no("That folder still has things in it.");
        }
        if (s_io) return bail("The floppy will not read.");
    }
    if (!dir_strike(parent, s.lfn, s.ord)) return bail("The floppy would not take it.");
    chain_free(c);
    if (!fat_flush()) return bail("The floppy would not take it.");
    return 1;
}

/* A file off the CD onto the floppy, as `to`: the disc keeps it. */
/* ---- copies --------------------------------------------------------------
 * A file, or a folder with all in it, from the inventory or a CD to a new
 * name in the inventory; a piece at a time, so a big file needs no memory
 * of its size. */
#define CP_CHUNK 32768u
#define CP_PATH  1024                    /* app.h's INV_PATH */
static u8 *s_cp;
static void (*s_cnote)(const char *name, int pct);
static u8 *s_pipe_buf;                    /* from == 0: the bytes come from here (inv_pipe) */
static u32 s_pipe_size;
static int (*s_pipe_fill)(u32 n);

static int copy_file(const char *from, const char *to)
{
    static Slot a, b;
    static FsItem it;
    Name la, lb;
    FsFile f;
    u32 pa, pb, lba = 0, size = s_pipe_size, per, need, done = 0, cs = 0, cd, first;
    const char *disc = from ? iso_path(from) : 0;
    int grow = !from && size == ~0u;      /* piped, its length not known: the chain grows as it comes */
    u8 *cp;
    int r;
    if (disc) {
        if (iso_stat(disc, &it) != 1) return no(*iso_why() ? iso_why() : "The CD will not read.");
        if (!iso_extent(disc, &lba, &size)) return no(iso_why());
    }
    if (!ready()) return 0;
    s_why = "";
    if (from && !disc) {
        r = follow(from, &pa, &la, &a);
        if (r < 0) return 0;
        if (r != 1) return no("There is nothing by that name.");
        cs = ent_cl(a.e); size = get32(a.e + 28);
    }
    r = follow(to, &pb, &lb, &b);
    if (r < 0) return 0;
    if (r) return no("There is already something by that name there.");
    per = s_spc * 512; need = grow ? 0 : size / per + (size % per != 0);
    if (need > fat_free()) return no("There is not room on the disk for that.");
    if (!s_cp) s_cp = (u8 *)halloc(CP_CHUNK);
    cp = from ? s_cp : s_pipe_buf;
    first = cd = chain_alloc(need);
    s_copy_open = 1;
    while (done < size) {
        u32 n = size - done > CP_CHUNK ? CP_CHUNK : size - done, k;
        const char *bad = 0;
        if (!from) {
            s_piping = 1;
            r = s_pipe_fill(n);
            s_piping = 0;
            if (grow && r >= 0 && r <= (int)n) {      /* fewer than n: the end */
                if (r < (int)n) size = done + (u32)r;
                n = (u32)r;
                need = (n + per - 1) / per;
                if (done > ~0u - 2 * CP_CHUNK) bad = "Over 4 GB, more than a file can be.";
                else if (need > fat_free()) bad = "The disk ran out of room.";
                else if (need) { k = chain_alloc(need); if (first) fat_set(cd, k); else first = k; cd = k; }
            } else if (r != (int)n) bad = *s_why ? s_why : "It will not read.";
        } else if (disc) {
            if (!iso_blocks(lba + done / 2048, (n + 2047) / 2048, s_cp)) bad = "The CD will not read.";
        } else {
            f.first = cs; f.size = n;
            if (!walk(&f, s_cp, n, 0)) bad = "It will not read.";
        }
        if (!bad && n) {
            f.first = cd; f.size = n;
            if (!walk(&f, cp, n, 1)) bad = "It would not be written.";
        }
        if (bad) { s_copy_open = 0; chain_free(first); if (s_mounted) fat_flush(); return no(bad); }
        done += n;
        if (done < size)                       /* growing: to this piece's last cluster, which the next hangs on */
            for (k = (u32)grow; k < (grow ? need : CP_CHUNK / per); k++) { cd = next_cluster(cd); if (from && !disc) cs = next_cluster(cs); }
        if (s_cnote) s_cnote(to, grow ? 0 : (int)((done >> 4) * 100 / ((size >> 4) ? size >> 4 : 1)));
    }
    s_copy_open = 0;
    if (!fat_flush()) return bail("It would not be written.");
    return add_file(pb, &lb, first, size, &b);
}

struct cp_pick { int want, at, got; FsItem it; };
static void cp_pick(const FsItem *it, void *ctx)
{
    struct cp_pick *p = (struct cp_pick *)ctx;
    if (p->at++ == p->want) { p->it = *it; p->got = 1; }
}

static char s_cpf[CP_PATH], s_cpt[CP_PATH];
static int copy_tree(int depth)
{
    static struct cp_pick p;
    static FsItem st;
    int i;
    if (inv_stat(s_cpf, &st) != 1) return no("There is nothing by that name.");
    if (!st.folder) return copy_file(s_cpf, s_cpt);
    if (depth > 7) return no("That is too many folders deep.");
    if (!inv_mkdir(s_cpt)) return 0;
    for (i = 0; ; i++) {
        int lf = 0, lt = 0, k;
        p.want = i; p.at = 0; p.got = 0;
        if (inv_list(s_cpf, cp_pick, &p) < 0) return 0;
        if (!p.got) return 1;
        while (s_cpf[lf]) lf++;
        while (s_cpt[lt]) lt++;
        for (k = 0; p.it.name[k]; k++) { }
        if (lf + 1 + k >= CP_PATH || lt + 1 + k >= CP_PATH) return no("That is too many folders deep.");
        {
            int add = lf && s_cpf[lf - 1] != ':', j;
            if (add) s_cpf[lf] = '/';
            for (j = 0; j <= k; j++) s_cpf[lf + add + j] = p.it.name[j];
            s_cpt[lt] = '/';
            for (j = 0; j <= k; j++) s_cpt[lt + 1 + j] = p.it.name[j];
        }
        if (!copy_tree(depth + 1)) return 0;
        s_cpf[lf] = 0; s_cpt[lt] = 0;
    }
}

static int up_c(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }
int inv_copy(const char *from, const char *to, void (*note)(const char *name, int pct))
{
    int i, r;
    if (iso_path(to)) return no("A CD can only be read.");
    for (i = 0; from[i] && up_c(from[i]) == up_c(to[i]); i++) { }
    if (!from[i] && (to[i] == '/' || !to[i])) return no(to[i] ? "A folder cannot go inside itself." : "It is already here.");
    for (i = 0; i < CP_PATH - 1 && from[i]; i++) s_cpf[i] = from[i];
    s_cpf[i] = 0;
    for (i = 0; i < CP_PATH - 1 && to[i]; i++) s_cpt[i] = to[i];
    s_cpt[i] = 0;
    s_cnote = note;
    r = copy_tree(0);
    s_cnote = 0;
    return r;
}

/* A file from elsewhere (the inventory's other drive, the web) into the
 * inventory as `to`, size bytes: fill(n) puts the next n of them (32 KB,
 * the last fewer) in buf and says n.  size ~0u: not known; fill says how
 * many came, fewer than n only at the end, and the disk is taken a piece
 * at a time till it is full.  Written as a copy is, so a cut or a refusal
 * leaves nothing behind. */
int inv_pipe(const char *to, u32 size, u8 *buf, int (*fill)(u32 n), void (*note)(const char *name, int pct))
{
    int r;
    if (iso_path(to)) return no("A CD can only be read.");
    if (s_piping) return no("A copy is going.");
    s_pipe_buf = buf; s_pipe_size = size; s_pipe_fill = fill; s_cnote = note;
    r = copy_file(0, to);
    s_pipe_size = 0; s_cnote = 0;
    return r;
}

/* The app whose copy it was is gone, stopped inside its fill or note: the
 * clusters taken for it, never written to the table, are let go by
 * reading the table again. */
void inv_copy_end(void)
{
    s_piping = 0; s_pipe_size = 0; s_cnote = 0;
#ifndef FS_HOST
    fs_use(0);
#endif
    if (s_copy_open) { s_copy_open = 0; fs_forget(); s_vol2.mounted = s_vol2.checked = 0; }
}

/* Music on the CD (iso.c), its reasons kept for inv_why. */
int inv_cd_track(const char *path, u32 *lba, u32 *n)
{
    int r;
    if (!iso_path(path)) return no("That is not on the CD.");
    r = iso_track(iso_path(path), lba, n);
    s_why = iso_why();
    return r;
}
int inv_cd_music(u32 lba, int n, u8 *out) { int r = iso_music(lba, n, out); s_why = iso_why(); return r; }
int inv_cd_play(u32 lba, u32 n) { int r = iso_play(lba, n); s_why = iso_why(); return r; }
int inv_cd_size(u32 *bytes, u32 *tracks, u32 *secs) { int r = iso_size(bytes, tracks, secs); s_why = iso_why(); return r; }
int inv_player_cd(const char *path) { int r = player_cd(path); if (!r) s_why = player_why(); return r; }
int inv_player_file(const char *path, int drive) { int r = player_file(path, drive); if (!r) s_why = player_why(); return r; }

int inv_copy(const char *from, const char *to, void (*note)(const char *name, int pct));

/* Rename, or move to another folder, or both: `to` is the whole new path. */
int inv_move(const char *from, const char *to)
{
    static Slot a, b;
    static u8 ents[ENTS][32];
    u32 pa, pb, c, guard = 0, ne, k;
    Name la, lb;
    int r;
    if (iso_path(to)) return no("A CD can only be read.");
    if (iso_path(from)) return inv_copy(from, to, 0);      /* off a CD: a copy */

    if (!ready()) return 0;
    s_why = "";
    r = follow(from, &pa, &la, &a);
    if (r < 0) return 0;
    if (r == 2) return no("That is the inventory itself.");
    if (r == 0) return no("There is nothing by that name.");
    r = follow(to, &pb, &lb, &b);
    if (r < 0) return 0;
    /* The same thing found again is only a change of capitals: allowed. */
    if (r) {
        int same = !(pa == pb && b.ord == a.ord);   /* someone else by that name */
        if (!same) {                                /* itself: only new capitals may pass */
            if (lb.upper) { for (k = 0; k < 11 && a.e[k] == (u8)lb.s83[k]; k++) { } same = !a.nl && k == 11; }
            else { for (k = 0; k < (u32)lb.nl && (int)k < a.nl && a.ln[k] == lb.lng[k]; k++) { } same = a.nl == lb.nl && k == (u32)lb.nl; }
        }
        if (same) return no("There is already something by that name there.");
    }
    if (a.e[11] & 0x10)
        for (k = 0; k < (u32)lb.nl; k++) if (lb.lng[k] == '.') return no("A folder's name has no dot in it.");
    if ((a.e[11] & 0x10) && pa != pb) {
        u32 depth = s_depth;
        s_budget = s_clusters * s_spc * 16;      /* every entry the floppy could hold, once */
        if (depth + levels_below(ent_cl(a.e), 0) > 7) return no("That would put things too many folders deep.");
        if (s_io) return bail("The floppy will not read.");
        /* Not into itself, or into anything inside itself: climb from where
         * it is going and see that the way up does not pass through it. */
        {
            u32 moved = ent_cl(a.e);
            for (c = pb; c != s_inv; ) {
                if (c == moved) return no("A folder cannot go inside itself.");
                if (!cl_ok(c) || ++guard > 16 || !sec_load(cl_lba(c))) return bail("That folder is damaged.");
                c = ent_cl(s_sec + 32);
            }
        }
    }
    ne = entries_for(pb, &lb, a.e, ents);
    if (!ne) return bail("The floppy will not read.");
    /* A note, the new entries, then the old ones struck out (finish), the
     * note cleared.  Cut anywhere, the next mount finishes it. */
    if (!dir_room(pb, ne, &b)) return 0;
    k = b.ord + ne - 1;                          /* where its own entry goes, after its long name */
    if (!note(pa, a.ord, pb, k) || !dir_put(pb, b.ord, (const u8 (*)[32])ents, ne) || !finish(pa, a.ord, pb, k) || !note(0, 0, 0, 0))
        return bail("The floppy would not take it.");
    return 1;
}
