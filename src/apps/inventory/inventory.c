/* ===========================================================================
 * inventory.c -- what you carry: your files, and the folders they are in.
 *
 * INVENTORY.APP on the floppy; typed as `inventory`.  It shows the one
 * folder on the floppy that is yours (INVENTORY, as any other computer
 * sees it) and lets you walk through it, open a document, make a folder,
 * rename, copy, move and remove things.  All of the work is the system's (the
 * inv_ calls in src/apps/sdk/app.h); this is only the list and the keys.
 *
 *   inventory            starts at the top
 *   inventory NOTES      starts in that folder
 *   inventory NOTES/A.MD starts in its folder, with it picked out
 *
 * One device is shown at a time: FDD (the floppy), HDD (the CF card or
 * hard disk) or CD.  It opens on the one FLOPOS started from; Tab goes to
 * the next one there, each left in its own folder.
 *
 * Shift with the arrows marks things.  C takes the marked (or the one
 * the bar is on) to copy, X to move: they wait, in orange-yellow at the
 * foot, while you go to another device or folder (N makes one and goes
 * in).  The list ends in an empty line, where the bar lands while
 * something waits: P there (or on a file) puts them in the folder shown,
 * P on a folder into that folder; under a number when the name is taken.
 * Esc forgets them.  M renames, Del removes after asking.
 *
 * Enter on a book (an EPUB or a PDF) or an .NFO opens it in owl, on a
 * document (.MD, .TXT) in scribe, on any device; both come back here.
 *
 * A music CD's tracks are at the CD's top as "Track 01.cda": Enter plays
 * one, and the rest after it, while you go on looking about.
 * ===========================================================================
 */
#include "app.h"
#include "meta.h"
#include "names.h"
#include "drives.h"

#define MAXI 400

static const Api *A;
static int  W, H, ROWS;
#define BAR 24                           /* the fullness bar's cells        */
#define NAME 1024                        /* a name's bytes: 255 letters, 4 bytes each at most */
static char s_dir[INV_PATH];             /* where we are; "" is the top     */
static InvItem s_it[MAXI];
static int  s_n, s_all, s_sel, s_top;     /* s_all: how many the folder holds */
static u8   s_mk[MAXI];                  /* marked: 1 kept, 2 in the Shift run going */
static int  s_anchor = -1;               /* where the Shift run began */
static char s_say[INV_PATH + 200];
static u8   s_say_c;
static char s_prog[INV_PATH + 200];      /* a copy that failed: its last line, red, over the reason */
static int  s_hard;                      /* FLOPOS runs from a hard disk, not the floppy */
static int  s_cd_ok;                     /* on the CD: what it holds, read as its folder was */
static u32  s_cd_bytes, s_cd_tracks, s_cd_secs;
static int  wait_key(void);
static void copy(char *d, const char *s, int cap);
static int  same(const char *a, const char *b);

/* The drives' room, at the foot: the floppy, the hard disk and the CD,
 * each only while it is there, looked at again every 2 s so that one put
 * in shows up by itself.  Not the CD while music plays: its reads come
 * first. */
static struct { int on; u32 free, total; } s_room[2];   /* 0 the floppy, 1 the hard disk; in sectors of 512 */
static int  s_oon;                       /* the other drive's room, as last read here */
static u32  s_oroom, s_osize;
static int  s_cdr_on;
static u32  s_cdr_bytes, s_cdr_tracks, s_cdr_secs, s_room_at;
/* Sectors of 512 as bytes, past 4 GB too: the billions, and the rest
 * (10^9 bytes are 1953125 sectors). */
static u32 sec_split(u32 s, u32 *rest) { *rest = s % 1953125 * 512; return s / 1953125; }
static void bytes_text(char *o, u32 s)
{
    u32 rest, g = sec_split(s, &rest);
    if (g) A->format(o, 24, "%u%09u", g, rest); else A->format(o, 24, "%u", rest);
}

static void drives(void)
{
    PlayerNow pn;
    int i;
    for (i = 0; i < 2; i++) s_room[i].on = A->disk_space(i | 4, &s_room[i].free, &s_room[i].total);
    if (s_oon) {                         /* the other drive, as the inventory itself last read it */
        i = !s_hard;
        s_room[i].on = 1; s_room[i].free = s_oroom; s_room[i].total = s_osize;
    }
    A->player_now(&pn);
    {   /* the CD: not asked every 2 s while music plays (the drive may be feeding it), but always
         * the first time, or an inventory opened during a song would show no CD at all */
        static int asked;
        if (pn.state != 1 || !asked) s_cdr_on = A->cd_size(&s_cdr_bytes, &s_cdr_tracks, &s_cdr_secs);
        asked = 1;
    }
    s_room_at = A->ms();
    {                                    /* on the wire when they change: the lines as drawn, in bytes */
        static char was[160];
        char m[160], t[4][24];
        for (i = 0; i < 4; i++) bytes_text(t[i], !s_room[i / 2].on ? 0 : i & 1 ? s_room[i / 2].total : s_room[i / 2].free);
        A->format(m, sizeof m, "[inventory] drives: floppy %s free of %s, disk %s free of %s, CD %u\n",
                  t[0], t[1], t[2], t[3], s_cdr_on ? s_cdr_bytes : 0);
        if (!same(m, was)) { copy(was, m, (int)sizeof was); A->wire(m); }
    }
}

/* ---- small things ----------------------------------------------------------- */
static int len(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void copy(char *d, const char *s, int cap) { int i = 0; for (; i < cap - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }
static int same(const char *a, const char *b) { for (; *a && *a == *b; a++, b++) { } return *a == *b; }
static int up(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }
static int same_ci(const char *a, const char *b) { for (; *a && up(*a) == up(*b); a++, b++) { } return up(*a) == up(*b); }

static void say(const char *t, u8 c) { copy(s_say, t, (int)sizeof s_say); s_say_c = c; s_prog[0] = 0; }

/* On the CD: "CD:" and all below it.  Read only. */
static int cd_path(const char *p) { return p[0] == 'C' && p[1] == 'D' && p[2] == ':'; }
static int on_cd(void) { return cd_path(s_dir); }

/* ---- the devices -------------------------------------------------------------
 * Drive 0 is the one FLOPOS started from, drive 1 the other: the system's
 * inv_ calls go to the one inv_drive last chose, and the CD is reached
 * through drive 0.  The devices are what the user sees: FDD, HDD and
 * CD, each keeping the folder it was left in. */
#define D_FLOPPY 0
#define D_HDD    1
#define D_CD     2
static int  s_drv;
static char s_dirs[3][INV_PATH];         /* each device's folder (s_dir is the one shown); the CD's starts as "CD:" */
static int  s_wd;                        /* whose reason told() gives */
static const char *s_xwhy;               /* or this one, when set */
static int  s_cur;                       /* the drive the inv_ calls go to now */
static int  s_seen[2] = { -1, -1 };      /* floppies swapped so far, when each drive's list was read */

static void on(int d) { if (d != s_cur) { (void)A->inv_drive(d); s_cur = d; } }
/* Into a folder or device: the bar on the first row; on the empty line
 * after the last while something waits, so that P puts it in the folder
 * shown. */
static int  s_pnum;
static int  s_going;                     /* a paste writing (the keys work around it) */
static void land(void) { s_top = 0; s_sel = s_pnum ? MAXI : 0; }
static int floppy_d(int d) { return d == s_hard; }
static const char *drive_name(int d) { return drive_word(d, s_hard); }   /* lib/drives: FDD or HDD */
static const char *wire_name(int d) { return floppy_d(d) ? "floppy" : "disk"; }   /* the tests' word */
static int dev_now(void) { return on_cd() ? D_CD : floppy_d(s_drv) ? D_FLOPPY : D_HDD; }
static int dev_drive(int v) { return v == D_CD ? 0 : v == D_FLOPPY ? s_hard : !s_hard; }
static const char *devw(int v) { return drive_word(v == D_CD ? 2 : dev_drive(v), s_hard); }
/* Worth trying with Tab: the CD while a disc reads, the HDD when started
 * from the floppy once one has answered; the floppy always (one may have
 * gone in since). */
static int dev_maybe(int v) { return v == D_CD ? s_cdr_on : v == D_HDD && !s_hard ? s_room[1].on || s_oon : 1; }
static void go_dev(int v)                /* to device v, in the folder it was left in */
{
    copy(s_dirs[dev_now()], s_dir, INV_PATH);
    s_drv = dev_drive(v);
    copy(s_dir, s_dirs[v], INV_PATH);
    land();
}
/* The system's reason; its file code says "floppy" whatever the disk. */
static const char *why_d(int d)
{
    static char t[128];
    const char *w = A->inv_why();
    int i = 0, k;
    if (floppy_d(d)) return w;
    while (*w && i < (int)sizeof t - 5) {
        for (k = 0; k < 6 && w[k] == "floppy"[k]; k++) { }
        if (k == 6) { copy(t + i, "HDD", 4); i += 3; w += 6; }
        else t[i++] = *w++;
    }
    t[i] = 0;
    return t;
}

/* Where a thing is, in words: "CD", "HDD"; a folder: "HDD:/Music". */
static const char *from_words(int d, const char *path) { return cd_path(path) ? "CD" : drive_name(d); }
static void to_words(char *out, int cap, int d, const char *dir)
{
    if (cd_path(dir)) copy(out, dir[3] ? dir : "CD", cap);
    else A->format(out, cap, "%s%s%s", drive_name(d), *dir ? ":/" : "", dir);
}
static int list_d(int d, const char *dir, void (*fn)(const InvItem *, void *), void *ctx)
{
    s_wd = d; on(d);
    return A->inv_list(dir, fn, ctx);
}
static int stat_d(int d, const char *p, InvItem *it) { s_wd = d; on(d); return A->inv_stat(p, it); }
static int mkdir_d(int d, const char *p) { s_wd = d; on(d); return A->inv_mkdir(p); }
static int remove_d(int d, const char *p) { s_wd = d; on(d); return A->inv_remove(p); }
static int move_d(int d, const char *f, const char *t) { s_wd = d; on(d); return A->inv_move(f, t); }

/* Before a drive is written (or read for a copy): the floppy in it still
 * the one whose list was shown?  The system notices a swap (its change
 * line, its boot sector); here a write waits until the new one has been
 * looked at.  0, and why in s_xwhy. */
static int fresh(int d, int writing)
{
    int g = A->inv_drive(d | (writing && floppy_d(d) ? 2 : 0));
    s_cur = d;
    if (g < 0) { s_xwhy = floppy_d(d) ? "There is no floppy in the drive, or it will not read." : why_d(d); return 0; }
    if (!writing || !floppy_d(d) || s_seen[d] < 0 || g == s_seen[d]) return 1;
    s_xwhy = "Another floppy is in the drive: look at it before anything goes on it.";
    return 0;
}

/* dir + "/" + name; 0 if it will not fit. */
static int join(char *out, const char *dir, const char *name)
{
    if (len(dir) + 1 + len(name) >= INV_PATH) return 0;
    if (*dir) A->format(out, INV_PATH, "%s/%s", dir, name);
    else copy(out, name, INV_PATH);
    return 1;
}

static const char *ending(const char *name)
{
    int i, dot = -1;
    for (i = 0; name[i]; i++) if (name[i] == '.') dot = i;
    return dot < 0 ? "" : name + dot + 1;
}

static const char *kind(const InvItem *it)
{
    static const char *const k[][2] = {
        { "MD", "document" }, { "TXT", "text" }, { "NFO", "text" }, { "MOD", "song" }, { "XM", "song" }, { "S3M", "song" },
        { "IT", "song" }, { "MP3", "sound" }, { "OGG", "sound" }, { "FLA", "sound" }, { "WAV", "sound" },
        { "FLAC", "sound" }, { "OPUS", "sound" }, { "OPU", "sound" }, { "OGA", "sound" }, { "M4A", "sound" }, { "AAC", "sound" },
        { "MP2", "sound" }, { "MPA", "sound" },
        { "HTM", "web page" }, { "APP", "program" }, { "EPUB", "book" }, { "EPU", "book" },
        { "PNG", "picture" }, { "GIF", "picture" }, { "JPG", "picture" }, { "JPEG", "picture" }, { "BMP", "picture" },
        { "PDF", "PDF" },
    };
    static char t[16];
    const char *e = ending(it->name);
    u32 i;
    if (it->folder) return "folder";
    if (same(e, "cda")) {                         /* a CD's track: how long it plays */
        u32 sec = it->size / 176400;
        A->format(t, sizeof t, "music %u:%02u", sec / 60, sec % 60);
        return t;
    }
    for (i = 0; i < sizeof k / sizeof k[0]; i++) if (same_ci(e, k[i][0])) return k[i][1];
    return "file";
}

/* ---- sizes, as a human wants them (h) -------------------------------------
 * h steps through: the best fit, then bytes, kilo, mega, giga, tera, peta,
 * exa, zetta, yotta, and schmucks.  Shift-H: thousands (kB, MB) or
 * 1024s (KiB, MiB).  Worked out as a number and a power of ten, in 32
 * bits, because there is no 64-bit division here.
 *
 * A schmuck is the least a piece of data can be likely to upset the
 * machine; the likelier it is to, the more schmucks it weighs.  A
 * program can do anything, so its every byte is a thousand of them; a web
 * page carries scripts, 700; a song or a sound has every byte chewed by a
 * decoder, 500; a document is just letters, 1.  The floppy as a whole carries the kernel,
 * the riskiest thing there is. */
#define U_AUTO     0
#define U_SCHMUCK  10
static int s_unit, s_si;

typedef struct { u32 m; int e; } Num;    /* m * 10^e, m kept at nine digits */

static void norm(Num *n)
{
    if (!n->m) return;
    while (n->m < 100000000u) { n->m *= 10; n->e--; }
    while (n->m >= 1000000000u) { n->m /= 10; n->e++; }
}

static void per_unit(Num *n, int k, int si)       /* divided by 1000^k or 1024^k */
{
    while (k-- > 0) {
        if (si) n->e -= 3;
        else { n->m = (n->m / 1024) * 1000 + (n->m % 1024) * 1000 / 1024; n->e -= 3; norm(n); }
    }
}

/* n as text: a few figures, or 5.1e-10 when it is very small. */
static void num_text(char *out, int cap, Num n, int places)
{
    char d[12];
    int i, nd = 0, ip, at = 0;
    u32 m;
    if (!n.m) { A->format(out, cap, "0"); return; }
    norm(&n);
    m = n.m;
    for (i = 8; i >= 0; i--) { d[i] = (char)('0' + m % 10); m /= 10; }   /* nine digits */
    ip = 9 + n.e;                                  /* digits before the point */
    if (ip < -2) {                                 /* tiny: one figure, one more, and the power */
        A->format(out, cap, "%c.%ce%d", d[0], d[1], ip - 1);
        return;
    }
    if (ip > 12) { A->format(out, cap, "%c.%ce+%d", d[0], d[1], ip - 1); return; }
    if (ip <= 0) {
        out[at++] = '0'; out[at++] = '.';
        for (i = ip; i < 0; i++) out[at++] = '0';
        for (i = 0; i < 3; i++) out[at++] = d[i];
    } else {
        for (i = 0; i < ip; i++) out[at++] = i < 9 ? d[i] : '0';
        if (places > 0 && ip < 9) {
            out[at++] = '.';
            for (i = ip; i < ip + places && i < 9; i++) out[at++] = d[i];
            while (out[at - 1] == '0') at--;       /* 2.50 is 2.5, 3.00 is 3 */
            if (out[at - 1] == '.') at--;
        }
    }
    (void)nd;
    out[at] = 0;
}

static u32 risk(const InvItem *it)
{
    const char *k = kind(it);
    if (same(ending(it->name), "cda")) return 500;
    if (same(k, "program")) return 1000;
    if (same(k, "web page")) return 700;
    if (same(k, "song") || same(k, "sound")) return 500;
    if (same(k, "document") || same(k, "text")) return 1;
    return 20;
}

/* schmucks as text: kilo up to tera, then tera keeps counting. */
static void schmuck_text(char *out, int cap, Num n, u32 per)
{
    static const char *const pre[] = { "", "kilo", "mega", "giga", "tera" };
    char t[24];
    int p = 0;
    while (per >= 10 && per % 10 == 0) { per /= 10; n.e++; }   /* 1000 is 1 and three noughts */
    norm(&n);
    n.m = n.m / 100 * per; n.e += 2; norm(&n);                /* times what is left (64, 5, 2) */
    while (p < 4 && n.m && 9 + n.e > 3) { n.e -= 3; p++; }     /* under a thousand, or tera */
    num_text(t, sizeof t, n, 1);
    A->format(out, cap, "%s %s%s", t, pre[p], same(t, "1") ? (p ? "Schmuck" : "schmuck") : (p ? "Schmux" : "schmux"));
}

/* bytes in the unit chosen; sec: sectors of 512 (a disk's room). */
static void size_text(char *out, int cap, u32 bytes, u32 weight, int sec)
{
    static const char *const si[] = { "B", "kB", "MB", "GB", "TB", "PB", "EB", "ZB", "YB" };
    static const char *const bi[] = { "B", "KiB", "MiB", "GiB", "TiB", "PiB", "EiB", "ZiB", "YiB" };
    Num n;
    char t[24];
    int k;
    u32 rest, g = sec ? sec_split(bytes, &rest) : 0;
    if (sec) bytes = g ? g * 1000000 + rest / 1000 : rest;   /* past 4 GB: in thousands */
    n.m = bytes; n.e = g ? 3 : 0; norm(&n);
    if (s_unit == U_SCHMUCK) { schmuck_text(out, cap, n, weight); return; }
    if (s_unit == U_AUTO) {
        u32 b = s_si ? 1000 : 1024, v = bytes;
        for (k = g != 0; v >= 1000 && k < 8; k++) v /= b;
    } else k = s_unit - 1;
    per_unit(&n, k, s_si);
    num_text(t, sizeof t, n, k ? 2 : 0);
    A->format(out, cap, "%s %s", t, s_si ? si[k] : bi[k]);
}

static const char *unit_name(void)
{
    static const char *const si[] = { "best fit", "bytes", "kilobytes", "megabytes", "gigabytes", "terabytes",
                                      "petabytes", "exabytes", "zettabytes", "yottabytes", "schmucks" };
    static const char *const bi[] = { "best fit", "bytes", "kibibytes", "mebibytes", "gibibytes", "tebibytes",
                                      "pebibytes", "exbibytes", "zebibytes", "yobibytes", "schmucks" };
    return s_si ? si[s_unit] : bi[s_unit];
}

static int is_doc(const InvItem *it)
{
    const char *e = ending(it->name);
    return !it->folder && (same_ci(e, "MD") || same_ci(e, "TXT"));
}

/* ---- the list --------------------------------------------------------------- */
static void take(const InvItem *it, void *ctx)
{
    (void)ctx;
    if (s_n < MAXI) s_it[s_n++] = *it;
}

static int before(const InvItem *a, const InvItem *b)
{
    int i;
    if (a->folder != b->folder) return a->folder;
    for (i = 0; a->name[i] && a->name[i] == b->name[i]; i++) { }
    return (u8)a->name[i] < (u8)b->name[i];
}

/* Read the folder again; keep the bar on `pick` if it is there. */
static u32 s_look_n;                     /* lists read so far: a new list is new rows */
static int look(const char *pick)
{
    int i, k, g;
    char m[INV_PATH + 64];
    s_n = 0;
    s_look_n++;
    for (i = 0; i < MAXI; i++) s_mk[i] = 0;    /* a list read again: the marks start over */
    s_anchor = -1;
    g = A->inv_drive(s_drv);
    s_cur = s_drv;
    if (g < 0 || (s_all = list_d(s_drv, s_dir, take, 0)) < 0) {
        s_all = -1;
        say(g < 0 && floppy_d(s_drv) ? "There is no floppy in the drive, or it will not read." : why_d(s_drv), DRIVES_FAIL);
        k = on_cd() ? 3 : 0;                     /* the folder gone: the device's top */
        if (g >= 0 && len(s_dir) > k) { s_dir[k] = 0; s_n = 0; s_all = list_d(s_drv, s_dir, take, 0); }
    }
    if (g >= 0 && !s_going) s_seen[s_drv] = g;   /* (while a paste goes, the floppy it began with) */
    if (s_all > s_n) {
        A->format(m, sizeof m, "Only the first %u of %u things here are shown.", (u32)s_n, (u32)s_all);
        say(m, A_BRIGHT);                        /* (a notice, not a failure) */
    }
    for (i = 1; i < s_n; i++) {                  /* folders first, then by name */
        InvItem t = s_it[i];
        for (k = i; k > 0 && before(&t, &s_it[k - 1]); k--) s_it[k] = s_it[k - 1];
        s_it[k] = t;
    }
    if (pick) for (i = 0; i < s_n; i++) if (same_ci(s_it[i].name, pick)) s_sel = i;
    if (s_sel > s_n) s_sel = s_n;                /* s_n: the empty line after the last */
    if (s_drv) A->format(m, sizeof m, "[inventory] %s: /%s %u things\n", wire_name(1), s_dir, (u32)s_n);
    else A->format(m, sizeof m, on_cd() ? "[inventory] %s %u things\n" : "[inventory] /%s %u things\n", s_dir, (u32)s_n);
    A->wire(m);
    s_cd_ok = on_cd() && A->cd_size(&s_cd_bytes, &s_cd_tracks, &s_cd_secs);
    if (s_cd_ok) A->format(m, sizeof m, "[inventory] CD: %u bytes of files, %u tracks of music, %u s\n",
                           s_cd_bytes, s_cd_tracks, s_cd_secs);
    else {
        u32 room, size;
        char a[24], b[24];
        on(s_drv);
        A->disk_space(3 | 4, &room, &size);      /* in sectors: a card holds more than 4 GB */
        if (s_drv) { s_oon = s_all >= 0 && size; s_oroom = room; s_osize = size; }
        bytes_text(a, room); bytes_text(b, size);
        A->format(m, sizeof m, "[inventory] %s: %s bytes free of %s\n", wire_name(s_drv), a, b);
    }
    A->wire(m);
    return s_all >= 0;
}


/* ---- music ----------------------------------------------------------------
 * The music player plays it (app.h, player_cd, player_file): a CD's
 * tracks, and sounds and songs from the floppy or a CD.  It plays on after
 * the inventory is closed, and the HUD shows it.  Here only the order is
 * given, and how it is going is shown. */
static PlayerNow s_pn;
static void draw(void);

static void play_track(const char *path)
{
    s_room_at = A->ms();                 /* the drives left be while it starts: its reading first */
    if (!A->player_cd(path)) say(A->inv_why(), DRIVES_FAIL);
    else A->wire("[inventory] music handed to the player\n");
}

/* From either drive or the CD, at any size: the player reads a big one as
 * it plays, from whichever drive it is on. */
static void play_file(const char *path)
{
    char m[64];
    if (!on_cd()) { say("Reading it...", A_TEXT); draw(); }
    s_room_at = A->ms();                 /* the drives left be while it starts: its reading first */
    on(s_drv);                           /* the player reads from the drive the inv_ calls go to */
    if (!A->player_file(path)) say(why_d(s_drv), DRIVES_FAIL);
    else {                               /* how long the file took to read, for the wire */
        s_say[0] = 0;
        A->format(m, sizeof m, "[inventory] a file handed to the player in %u ms\n", A->ms() - s_room_at);
        A->wire(m);
    }
}

static int letters(const char *t);

/* A drive's line at the foot: its name, a bar of how full, the words.  The
 * bar runs smoothly from green through yellow to red along its length
 * (A_RAMP's 32 colours, one a cell): the fuller, the further it reaches. */
static u8 fill_colour(int i, int bar)        /* cell i of bar */
{
    return (u8)(A_RAMP + (bar > 1 ? i * (A_RAMP_N - 1) / (bar - 1) : 0));
}
static void room_line(int y, const char *label, u32 pct, const char *text)
{
    char m[120];
    int x = 2 + 7, bar, i;                      /* the bars line up past "floppy " */
    copy(m, text, (int)sizeof m);
    A->win_text(2, y, label, A_DIM, A_PAPER);
    if (x + len(m) > W - 2) A->format(m, sizeof m, "%u%%", pct);   /* never past the frame */
    bar = W - 4 - x - len(m);                    /* the bar shrinks before the words reach the frame */
    if (bar > BAR) bar = BAR;
    if (bar < 6) bar = 0;
    for (i = 0; i < bar; i++)
        A->win_put(x + i, y, A_CH_BAR, (u32)i < (u32)bar * pct / 100 ? fill_colour(i, bar) : A_HILITE, A_PAPER, 0);
    A->win_text(bar ? x + bar + 2 : x, y, m, A_TEXT, A_PAPER);
}

static void draw(void);

/* ---- what the picked-out thing is ------------------------------------------
 * In its section under the keys: its name, kind, size and when it changed; then what it
 * says it is and what it is (meta.c: a song's title and length, a
 * picture's size ...).  Read only for the row the bar rests on, once it
 * has rested a moment, a few kilobytes at a time; a key pressed meanwhile
 * stops the reading and is handled as usual. */
#define REST_MS 300
static char s_meta[600];
static int  s_meta_of = -1;              /* the row it was read for; -1 none */
static u32  s_meta_look;
static char s_meta_path[INV_PATH];
static const char *s_meta_err;
static int  s_pushed = -1, s_pushed_mods;   /* a key that came while reading */
static u32  s_key_at;                    /* when the last key came */
static u8   s_mc[32768];                 /* the file's bytes in hand */
static u32  s_mc_at = ~0u, s_mc_n;

static int meta_pending(void) { return s_sel < s_n && (s_meta_of != s_sel || s_meta_look != s_look_n); }

/* meta.c's reader: 8 KB at a time, 32 KB once it reads straight on. */
static int meta_rd(u32 at, u8 *buf, u32 n)
{
    int k, mods;
    u32 i;
    if ((k = A->key(&mods)) >= 0) { s_pushed = k; s_pushed_mods = mods; return -1; }
    if (s_mc_at == ~0u || at < s_mc_at || at - s_mc_at >= s_mc_n) {
        u32 want = s_mc_at != ~0u && at == s_mc_at + s_mc_n ? (u32)sizeof s_mc : 8192;
        int r;
        on(s_drv);
        r = A->inv_read_at(s_meta_path, at, s_mc, want);
        s_mc_at = ~0u;
        if (r < 0) { s_meta_err = why_d(s_drv); return 0; }
        s_mc_at = at; s_mc_n = (u32)r;
    }
    for (i = 0; i < n && at - s_mc_at + i < s_mc_n; i++) buf[i] = s_mc[at - s_mc_at + i];
    return (int)i;
}

static void nothing(const InvItem *it, void *ctx) { (void)it; (void)ctx; }

static void read_meta(void)
{
    const InvItem *it = &s_it[s_sel];
    char w[200];
    int r, i;
    s_meta_of = s_sel; s_meta_look = s_look_n;
    s_meta[0] = 0; s_meta_err = 0;
    if (same(ending(it->name), "cda") || !join(s_meta_path, s_dir, it->name)) return;
    if (s_drv && !fresh(s_drv, 1)) { s_xwhy = 0; look(0); return; }   /* another floppy: its list first */
    if (it->folder) {
        r = list_d(s_drv, s_meta_path, nothing, 0);
        if (r == 0) copy(s_meta, "\nNothing inside.", (int)sizeof s_meta);
        else if (r > 0) A->format(s_meta, sizeof s_meta, "\n%u thing%s inside", (u32)r, r == 1 ? "" : "s");
    } else {
        copy(s_meta, "\nLooking inside...", (int)sizeof s_meta);
        draw();
        A->pump(1);
        s_mc_at = ~0u;
        r = meta_describe(it->name, it->size, meta_rd, s_meta, sizeof s_meta);
        if (r < 0) { s_meta_of = -1; s_meta[0] = 0; return; }      /* a key: read again when the bar rests */
        if (!r) { s_meta[0] = 0; if (s_meta_err) A->format(s_meta, sizeof s_meta, "\n%s", s_meta_err); }
    }
    A->format(w, sizeof w, "[inventory] inside %s: %s\n", it->name, s_meta);
    for (i = 0; w[i]; i++) if (w[i] == '\n' && w[i + 1]) w[i] = '|';
    A->wire(w);
}

/* A FLOPOS string from x, cut with a ~ where it would pass `end`.  Up to
 * a '\n'.  Where it stopped. */
static int put_cut(int x, int y, const char *t, u8 fg, int end)
{
    const char *p = t, *q;
    int c;
    while (*p && *p != '\n') {
        q = p;
        c = a_ch_next(&q);
        if (x >= end - 1 && *q && *q != '\n') { A->win_put(x++, y, '~', A_DIM, A_PAPER, 0); break; }
        A->win_put(x++, y, c, fg, A_PAPER, 0);
        p = q;
    }
    return x;
}

/* Text from (*x, *y) on, running on to the next line at the frame and
 * cut with a ~ where it would pass line `last`. */
static void put_flow(int *x, int *y, const char *t, u8 fg, int last)
{
    const char *p = t;
    int c;
    while ((c = a_ch_next(&p)) != 0) {
        if (*x >= W - 2) {
            if (*y >= last) { A->win_put(W - 3, *y, '~', A_DIM, A_PAPER, 0); return; }
            (*y)++; *x = 2;
        }
        A->win_put((*x)++, *y, c, fg, A_PAPER, 0);
    }
}

static void size_text(char *out, int cap, u32 bytes, u32 weight, int sec);
/* Its whole name, over as many lines as it takes (a long one off a CD
 * runs to 255 letters), then what it is; what is inside on the lines left. */
static void details(int y)
{
    const InvItem *it = s_sel < s_n ? &s_it[s_sel] : 0;
    char m[160], a[40];
    const char *nl;
    int x = 2, last = y + 3;
    if (!it) return;
    put_flow(&x, &y, it->name, it->folder ? A_BRIGHT : A_TEXT, last);
    m[0] = 0;
    if (!it->folder) {
        size_text(a, sizeof a, it->size, risk(it), 0);
        if (it->size >= 1000 && s_unit != 1) A->format(m, sizeof m, ": %s, %s (%u bytes)", kind(it), a, it->size);
        else A->format(m, sizeof m, ": %s, %s", kind(it), a);
    } else A->format(m, sizeof m, ": %s", kind(it));
    if (it->date) {
        int k = len(m);
        A->format(m + k, sizeof m - (u32)k, ", changed %u-%02u-%02u", 1980u + (it->date >> 9), (u32)(it->date >> 5) & 15, (u32)it->date & 31);
        if (it->time) { k = len(m); A->format(m + k, sizeof m - (u32)k, " %02u:%02u", (u32)it->time >> 11, (u32)(it->time >> 5) & 63); }
    }
    put_flow(&x, &y, m, A_DIM, last);
    if (s_meta_of != s_sel || s_meta_look != s_look_n) return;
    nl = s_meta;
    while (*nl && *nl != '\n') nl++;
    if (nl != s_meta && y + 1 <= last) put_cut(2, ++y, s_meta, A_TEXT, W - 2);
    else if (nl == s_meta) y++;          /* (no first line: the second keeps its place) */
    if (*nl && y + 1 <= last) put_cut(2, y + 1, nl + 1, A_DIM, W - 2);
}

/* ---- marks, and what waits for P -------------------------------------------
 * Shift with an arrow marks from where the run began to where the bar is
 * now (2); a plain move keeps them (1) for the next run to add to.  C
 * (copy) or X (cut) takes the marked, or the one under the bar, by name:
 * they wait, shown at the foot, until P puts them in the folder shown. */
static int marked(void) { int i, n = 0; for (i = 0; i < s_n; i++) n += s_mk[i] != 0; return n; }
static void mark_run(void)
{
    int i, a = s_anchor < s_sel ? s_anchor : s_sel, b = s_anchor < s_sel ? s_sel : s_anchor;
    for (i = 0; i < s_n; i++) s_mk[i] = (u8)((s_mk[i] & 1) | (i >= a && i <= b ? 2 : 0));
}
static void mark_keep(void) { int i; for (i = 0; i < s_n; i++) s_mk[i] = s_mk[i] != 0; s_anchor = -1; }

static int  s_pmove, s_pdrv, s_pfiles, s_pfolders;   /* how many wait (s_pnum), a move, from where */
static char s_pdir[INV_PATH];
static char s_ppool[32768];              /* their names, one after another */

/* "3 files", "1 folder", "2 files and 1 folder" */
static void things(char *out, int cap, int files, int folders)
{
    char f[24], d[24];
    A->format(f, sizeof f, "%u file%s", (u32)files, files == 1 ? "" : "s");
    A->format(d, sizeof d, "%u folder%s", (u32)folders, folders == 1 ? "" : "s");
    A->format(out, cap, "%s%s%s", files ? f : "", files && folders ? " and " : "", folders ? d : "");
}
static void pending_text(char *out, int cap)
{
    char t[60], w[INV_PATH + 40];
    things(t, sizeof t, s_pfiles, s_pfolders);
    to_words(w, sizeof w, s_pdrv, s_pdir);
    A->format(out, cap, "%s ready to %s from %s", t, s_pmove ? "move" : "copy", w);
}

/* P puts what waits into the folder the bar is on, unless that folder is
 * one of them (then here, as on a file or the empty line). */
static int p_into(void)
{
    const char *nm = s_ppool;
    int i;
    if (s_sel >= s_n || !s_it[s_sel].folder) return 0;
    if (s_pdrv == s_drv && same_ci(s_pdir, s_dir))
        for (i = 0; i < s_pnum; i++, nm += len(nm) + 1) if (same_ci(nm, s_it[s_sel].name)) return 0;
    return 1;
}

/* The devices Tab reaches after v (step 1) or before it (-1); -1 none. */
static int dev_next(int v, int step)
{
    int k, n;
    for (k = 1; k < 3; k++) { n = (v + 3 + step * k) % 3; if (dev_maybe(n)) return n; }
    return -1;
}

/* A paste going: which file, from where to where, and how far all of it
 * has got, in per cent.  Counted in sectors of 512: all of it, the files
 * done, the one going (its own per cent from inv_pipe's note). */
static char s_xdesc[INV_PATH + 64];      /* "from CD to HDD:/Music" */
static u32 s_xtotal, s_xneed, s_xdone, s_xcur, s_xspc;   /* s_xneed: the room it takes there, s_xspc a cluster */
static int s_xdry, s_xdec;               /* s_xdry: only counting; s_xdec: the tenth last told the wire */
/* While a paste goes the keys work between its pieces (keydo): looking
 * about, while what would get in its way is refused.  Esc, or leaving
 * (for owl or scribe), asks first in a box over the list (s_ask), the
 * paste going on under it: Y stops it at once, at its next piece, and
 * the file being written is not kept (then leaves); N or Esc, and it
 * simply goes on. */
static int s_esc;                        /* asked to stop, now */
static int s_xcut;                       /* stopped inside a file: what was there of it is gone */
static int s_ask;                        /* the box up: 1 stop it?  2 leave, stopping it? */
static u32 s_xfiles, s_xnfiles;          /* files whole so far, files in all */
static char s_xline[INV_PATH + 200];     /* the paste's line: what, from where to where, how far */
static int s_mods;                       /* the last key's Shift, Ctrl, Alt */
static int keydo(int key);
static void ask_box(int a)
{
    s_ask = a;
    A->wire(a == 1 ? "[inventory] ask: Stop it?\n" : "[inventory] ask: A copy is going: leave?\n");
}
static void esc_check(void)
{
    int k, mods, wd = s_wd, n = 0;
    while ((k = A->key(&mods)) >= 0) {
        n++;
        s_mods = mods; s_key_at = A->ms();
        if (k != K_ESC || s_ask) (void)keydo(k);
        else if (!s_esc) ask_box(1);
    }
    s_wd = wd;                           /* the paste's reason, not the looking about's */
    if (n) { draw(); A->pump(1); }
}

/* To owl or scribe (cmd), which come back here; cmd 0: the one asked for
 * while a paste went.  While one goes, after asking (s_ask 2): it stops
 * first, at its next piece.  1 when the inventory is to close. */
static int  s_leave, s_leave_drv;
static char s_leave_cmd[INV_PATH + 32];
static int leave_to(const char *cmd)
{
    if (cmd) { copy(s_leave_cmd, cmd, (int)sizeof s_leave_cmd); s_leave_drv = s_drv; }
    if (s_going) {
        if (s_esc) s_leave = 1;          /* stopping already: then it goes */
        else ask_box(2);
        return 0;
    }
    s_leave = 0;
    on(s_leave_drv);
    A->then(s_leave_cmd);
    A->win_close();
    return 1;
}
static u32 secs(u32 b) { return b / 512 + (b % 512 != 0); }
static void copying(const char *name, int pct)
{
    char m[INV_PATH + 200], tail[INV_PATH + 100];
    u32 d = s_xdone + s_xcur * (u32)pct / 100, all = 0;
    if (s_xtotal) all = s_xtotal > 0x1000000 ? d / (s_xtotal / 100) : d * 100 / s_xtotal;
    if (all > 100) all = 100;
    A->format(tail, sizeof tail, " %s... %u%%", s_xdesc, all);
    progress_text(s_xline, (int)sizeof s_xline, s_pmove ? "Moving" : "Copying", name, tail, W - 4);
    if ((int)all / 10 != s_xdec) {       /* on the wire a tenth at a time */
        s_xdec = (int)all / 10;
        A->format(m, sizeof m, "[inventory] progress: %u%%\n", all);
        A->wire(m);
    }
    draw();
    A->pump(1);
}

/* A frame's line across, from x0 to x1, its ends a and b; a section's
 * joined into the window's frame at both sides, its name in it. */
static void hline(int y, int x0, int x1, int a, int b)
{
    int x;
    for (x = x0 + 1; x < x1; x++) A->win_put(x, y, A_FR_H, A_GREY, A_PAPER, 0);
    A->win_put(x0, y, a, A_GREY, A_PAPER, 0);
    A->win_put(x1, y, b, A_GREY, A_PAPER, 0);
}
static void section(int y, const char *name)
{
    hline(y, 0, W - 1, A_FR_TEE_L, A_FR_TEE_R);
    A->win_text(2, y, name, A_DIM + 23, A_PAPER);  /* the text greens' lightest: its own, past the text, short of the keys */
}

static void draw(void)
{
    char m[400];
    int i, x, nw, kx, sw;

    A->win_open(A->screen_cols(), A->screen_rows());
    A->win_frame(0, A_GREY);
    x = A->win_text(2, 0, " ", A_GREY, A_PAPER);
    {                                            /* the name in the frame's own colours, which turn */
        const char *n = "inventory";
        int i;
        for (i = 0; n[i]; i++) A->win_put(x++, 0, n[i], (u8)(A_NEON + (i * 2) % A_NEON_N), A_PAPER, 0);
    }
    x = A->win_text(x, 0, " ", A_GREY, A_PAPER);
    A->win_put(x++, 0, A_FR_H, A_GREY, A_PAPER, 0);
    {                                            /* the device shown, lit, and where in it; the others Tab reaches */
        int v, now = dev_now();
        x = A->win_text(x, 0, " ", A_TEXT, A_PAPER);
        x = A->win_text(x, 0, devw(now), A_BRIGHT, A_HILITE);
        A->format(m, sizeof m, ":/%s ", on_cd() ? s_dir + 3 + (s_dir[3] == '/') : s_dir);
        x = put_cut(x, 0, m, A_TEXT, W - 24);
        for (v = 0; v < 3; v++) if (v != now && dev_maybe(v)) {
            x = A->win_text(x, 0, " ", A_DIM, A_PAPER);
            x = A->win_text(x, 0, devw(v), A_DIM, A_PAPER);
        }
        A->win_text(x, 0, " ", A_DIM, A_PAPER);
    }
    {                                            /* a line a drive there, the last just over the keys */
        int y = H - 13 - (s_room[0].on + s_room[1].on + s_cdr_on), d;
        for (d = 0; d < 2; d++) {
            u32 size = s_room[d].total, room = s_room[d].free, used = size > room ? size - room : 0;
            u32 pct = size > 0x1000000 ? used / (size / 100) : used * 100 / (size + !size);   /* in sectors: nothing overflows */
            char a[40], b[40];
            if (!s_room[d].on) continue;
            size_text(a, sizeof a, room, 64, 1); /* the disk carries the kernel: 64 a byte */
            size_text(b, sizeof b, size, 64, 1);
            A->format(m, sizeof m, "%u%% used, %s free of %s", pct, a, b);
            room_line(y++, devw(d), pct, m);
        }
        if (s_cdr_on) {                          /* in 2 KB blocks (75 a second of music), of an 80-minute disc; a DVD's 4.7 GB past that */
            u32 used = s_cdr_bytes / 2048 + s_cdr_secs * 75, cap = 360000, pct;
            char a[40], b[40];
            if (used > cap) cap = used > 2295104 ? used : 2295104;
            pct = used * 100 / cap;
            a[0] = b[0] = 0;
            if (s_cdr_bytes) size_text(a, sizeof a, s_cdr_bytes, 20, 0);
            if (s_cdr_tracks) A->format(b, sizeof b, "%u track%s of music, %u:%02u", s_cdr_tracks,
                                        s_cdr_tracks == 1 ? "" : "s", s_cdr_secs / 60, s_cdr_secs % 60);
            A->format(m, sizeof m, "%u%% full: %s%s%s%s", pct, a, *a ? " of files" : "", *a && *b ? " and " : "", b);
            room_line(y, "CD", pct, m);
        }
    }

    /* The name gets what the window has to spare: long names fit.  The
     * size column is as wide as its unit needs (schmucks need the most). */
    sw = s_unit == U_SCHMUCK ? 18 : 12;
    nw = W - 2 - (12 + sw + 2 + 10) - 2;
    if (nw < 14) nw = 14;
    if (nw > 61) nw = 61;
    kx = 2 + nw;
    A->win_text(2, 1, "name", A_DIM, A_PAPER);
    A->win_text(kx, 1, "kind", A_DIM, A_PAPER);
    A->win_text(kx + 12 + sw - 4, 1, "size", A_DIM, A_PAPER);
    A->win_text(kx + 12 + sw + 2, 1, "changed", A_DIM, A_PAPER);

    if (s_sel < s_top) s_top = s_sel;
    if (s_sel >= s_top + ROWS) s_top = s_sel - ROWS + 1;
    if (!s_n) A->win_text(2, 3, "Nothing here yet.", A_DIM, A_PAPER);
    for (i = 0; i < ROWS && s_top + i < s_n; i++) {
        const InvItem *it = &s_it[s_top + i];
        int y = 2 + i, mk = s_mk[s_top + i] != 0, on = s_top + i == s_sel || mk;
        u8 bg = s_top + i == s_sel ? A_HILITE : A_PAPER;
        if (bg != A_PAPER) A->win_band(y, 1, W - 2, bg);
        if (mk) A->win_put(1, y, '*', A_KEY, bg, 0);   /* marked: a star, its name in the keys' green */
        {                                        /* too long a name: cut, with a ~ */
            const char *p = it->name;
            int c, x = 2, room = nw - 1, all = letters(it->name);
            while ((c = a_ch_next(&p)) != 0 && x < 2 + room) {
                if (all > room && x == 1 + room) { A->win_put(x++, y, '~', A_DIM, bg, 0); break; }
                A->win_put(x++, y, c, mk ? A_KEY : it->folder ? A_BRIGHT : A_TEXT, bg, 0);
            }
        }
        A->win_text(kx, y, kind(it), on ? A_TEXT : A_DIM, bg);
        if (!it->folder) {
            size_text(m, sizeof m, it->size, risk(it), 0);
            A->win_text(kx + 12 + sw - len(m), y, m, on ? A_BRIGHT : A_TEXT, bg);
        }
        if (it->date) {
            A->format(m, sizeof m, "%u-%02u-%02u", 1980u + (it->date >> 9), (u32)(it->date >> 5) & 15, (u32)it->date & 31);
            A->win_text(kx + 12 + sw + 2, y, m, on ? A_TEXT : A_DIM, bg);
        }
    }
    if (s_sel == s_n && s_n - s_top < ROWS) A->win_band(2 + s_n - s_top, 1, W - 2, A_HILITE);   /* the bar on the empty line */
    /* Under the keys, each in its own frame joined to the window's: the
     * picked-out thing, the music, and the file work at the foot. */
    section(H - 11, " details ");
    details(H - 10);
    section(H - 6, " music ");
    section(H - 4, " status ");
    x = 0;                                       /* the status's second line used */
    if (s_prog[0]) {                             /* a copy that failed: where it stopped, red, and why under it */
        A->win_text(2, H - 3, s_prog, DRIVES_FAIL, A_PAPER);
        x = A->win_text(2, H - 2, s_say, s_say_c, A_PAPER) > 2;
    } else if (s_going) {                        /* how far, and under it what a key said */
        A->win_text(2, H - 3, s_xline, A_BRIGHT, A_PAPER);
        x = A->win_text(2, H - 2, s_esc ? "Stopping." : s_say, s_esc ? A_BRIGHT : s_say_c, A_PAPER) > 2;
    } else if (s_say[0]) A->win_text(2, H - 3, s_say, s_say_c, A_PAPER);
    if (s_pnum && !x) {                          /* what waits for P, orange-yellow, on the second line when free */
        pending_text(m, sizeof m);
        put_cut(2, H - 2, m, A_GOLD, W - 2);
    }
    A->player_now(&s_pn);
    if (s_pn.state) {                            /* what plays */
        u32 sec = s_pn.pos_ms / 1000, all = s_pn.len_ms / 1000;
        char what[64], of[24];
        if (s_pn.kind == 2) {                    /* a file: its name, cut to fit */
            const char *p = s_pn.name;
            int c, n = 0, k = 0;
            while ((c = a_ch_next(&p)) != 0 && n < 36) { n++; k = (int)(p - s_pn.name); }
            A->format(what, sizeof what, "%s%s", s_pn.name, "");
            what[k] = 0;
            if (*p) { what[k] = '~'; what[k + 1] = 0; }
        } else A->format(what, sizeof what, "Track %02u", s_pn.track);
        of[0] = 0;
        if (all) A->format(of, sizeof of, " of %s%u:%02u", s_pn.about ? "~" : "", all / 60, all % 60);
        A->format(m, sizeof m, "%s %s  %u:%02u%s   \1Space\1 %s  \1S\1 stop",
                  s_pn.state == 2 ? "Paused:" : "Playing", what, sec / 60, sec % 60, of,
                  s_pn.state == 2 ? "play on" : "pause");
        {                                        /* the tracks' keys too, where they fit inside the frame */
            static const char t[] = "  \1Ctrl-Left\1 \1Right\1 tracks";
            int n = 0, k = len(m);
            for (i = 0; m[i]; i++) n += m[i] != 1;
            if (n + 24 <= W - 4 && k + (int)sizeof t < (int)sizeof m) copy(m + k, t, (int)sizeof t);
        }
        A->win_text(2, H - 5, m, A_BRIGHT, A_PAPER);
    } else A->win_text(2, H - 5, s_pn.why[0] ? s_pn.why : "Nothing is playing.", s_pn.why[0] ? DRIVES_FAIL : A_DIM, A_PAPER);
    {                                            /* the keys, as they work right now */
        int nx = dev_next(dev_now(), 1), cd = on_cd();
        A->format(m, sizeof m, "%s  \1Shift-Up/Down\1 mark  \1C\1 copy%s",
                  cd ? "\1Enter\1 open or play" : "\1Enter\1 open", cd ? "" : "  \1X\1 cut  \1M\1 rename  \1Del\1 remove");
        if (s_pnum && !cd) {                     /* P: into the folder the bar is on, or here */
            char nm[NAME];
            int k = len(m), n = 0;
            for (i = 0; m[i]; i++) n += m[i] != 1;
            if (p_into()) {
                name_cut(nm, s_it[s_sel].name, W - 4 - n - 15 > 6 ? W - 4 - n - 15 : 6);
                A->format(m + k, sizeof m - (u32)k, "  \1P\1 paste into %s", nm);
            } else A->format(m + k, sizeof m - (u32)k, "  \1P\1 paste here");
        }
        A->win_text(2, H - 13, m, A_DIM, A_PAPER);
        A->format(m, sizeof m, "%s%s%s%s\1H\1 sizes  \1R\1 refresh  \1Backspace\1 up a folder  \1Esc\1 %s",
                  cd ? "" : "\1N\1 new folder  \1W\1 write new  ", nx >= 0 ? "\1Tab\1 " : "",
                  nx >= 0 ? devw(nx) : "", nx >= 0 ? "  " : "",
                  s_going ? "stop" : s_pnum ? "forget it" : marked() ? "unmark" : "leave");
        A->win_text(2, H - 12, m, A_DIM, A_PAPER);
    }
    if (s_ask) {                                 /* the question, in a box over the list */
        static const char *const q[2][3] = {
            { "Stop the %s?", "It stops at once. The unfinished copy is removed.", "\1Y\1 stop  \1N\1 or \1Esc\1 keep %sing" },
            { "A %s is going.", "Opening it stops the %s at once. The unfinished copy is removed.", "\1Y\1 go ahead  \1N\1 or \1Esc\1 stay" },
        };
        char t[3][80];
        int bw = 0, n, j, x0, y0 = 2 + (ROWS - 7) / 2;
        for (i = 0; i < 3; i++) {
            A->format(t[i], sizeof t[i], q[s_ask - 1][i], i == 2 ? (s_pmove ? "mov" : "copy") : s_pmove ? "move" : "copy");
            for (n = j = 0; t[i][j]; j++) n += t[i][j] != 1;
            if (n > bw) bw = n;
        }
        bw += 6;
        x0 = (W - bw) / 2;
        for (j = 0; j < 7; j++) {
            A->win_band(y0 + j, x0, x0 + bw - 1, A_PAPER);
            if (j && j < 6) { A->win_put(x0, y0 + j, A_FR_V, A_GREY, A_PAPER, 0); A->win_put(x0 + bw - 1, y0 + j, A_FR_V, A_GREY, A_PAPER, 0); }
        }
        hline(y0, x0, x0 + bw - 1, A_FR_TL, A_FR_TR);
        hline(y0 + 6, x0, x0 + bw - 1, A_FR_BL, A_FR_BR);
        A->win_text(x0 + 3, y0 + 2, t[0], A_BRIGHT, A_PAPER);
        A->win_text(x0 + 3, y0 + 3, t[1], A_TEXT, A_PAPER);
        A->win_text(x0 + 3, y0 + 5, t[2], A_DIM, A_PAPER);
    }
}

/* A key, the music kept going meanwhile.  K_TICK (only if ticks) when
 * the time shown has moved on, for the list to be drawn again. */
#define K_TICK (-2)
static int wait_key_or(int ticks)
{
    int key, mods;
    PlayerNow was;
    A->player_now(&was);
    if (s_pushed >= 0) { key = s_pushed; s_mods = s_pushed_mods; s_pushed = -1; s_key_at = A->ms(); return key; }
    for (;;) {
        key = A->key(&mods);
        if (key >= 0) { s_mods = mods; s_key_at = A->ms(); return key; }
        if (ticks && meta_pending() && A->ms() - s_key_at >= REST_MS) return K_TICK;
        if (ticks) {
            PlayerNow n;
            A->player_now(&n);
            if (n.state != was.state || n.track != was.track || n.pos_ms / 1000 != was.pos_ms / 1000) return K_TICK;
            if (A->ms() - s_room_at >= 2000) return K_TICK;   /* the drives looked at again */
        }
        A->pump(0);
    }
}
static int wait_key(void) { return wait_key_or(0); }
/* Keys typed while a name went onto the disk (the floppy takes a second
 * or two): thrown away, so a stray S does not stop the music. */
static void drop_keys(void) { int mods; while (A->key(&mods) >= 0) { } }

static int in_set(int c, const char *set) { for (; *set; set++) if (c == *set) return 1; return 0; }
static int letters(const char *t) { int n = 0; while (a_ch_next(&t)) n++; return n; }
/* The last letter off a name, a wide one's four bytes too.  Its length. */
static int drop_last(char *t)
{
    const char *p = t, *last = t;
    while (*p) { last = p; a_ch_next(&p); }
    t[last - t] = 0;
    return (int)(last - t);
}

/* A name, typed on the message line.  0 if esc. */
static int ask_text(const char *what, char *out, int cap, const char *start);
static int ask(const char *what, char *out, int cap, const char *start)
{
    int r;
    A->keys_text(1);                     /* a name: typed as the keyboard types */
    r = ask_text(what, out, cap, start);
    A->keys_text(0);
    return r;
}

static int ask_text(const char *what, char *out, int cap, const char *start)
{
    int n, key, x;
    copy(out, start, NAME);              /* out is a name's NAME bytes; cap counts letters */
    n = len(out);
    for (;;) {
        draw();
        A->win_band(H - 3, 1, W - 2, A_PAPER);  /* on the status line */
        x = A->win_text(2, H - 3, what, A_BRIGHT, A_PAPER) + 1;
        {                                /* a long one: its end, where the typing is */
            const char *p = out;
            int skip = letters(out) - (W - 4 - x);
            if (skip > 0) { x = A->win_text(x, H - 3, "~", A_DIM, A_HILITE); while (skip-- >= 0) a_ch_next(&p); }
            x = A->win_text(x, H - 3, p, A_TEXT, A_HILITE);
        }
        A->win_put(x, H - 3, '_', A_BRIGHT, A_HILITE, 0);
        key = wait_key();
        if (key == K_ESC) return 0;
        if (key == K_ENTER) return n > 0;
        if (key == K_BKSP) { n = drop_last(out); continue; }
        /* Any letter but the few no floppy name may have, as typed;
         * cap counts letters, not bytes. */
        if (key >= 32 && key != 127 && key < 0x110000 && !in_set(key, "\\/:*?\"<>|") &&
            letters(out) < cap - 1 && n + 5 < NAME) {
            n += a_ch_put(out + n, key);
            out[n] = 0;
        }
    }
}

static void up_a_folder(void)
{
    static char was[NAME];
    int i, cut = -1;
    if (!*s_dir || same(s_dir, "CD:")) return;   /* at the device's top already */
    for (i = 0; s_dir[i]; i++) if (s_dir[i] == '/') cut = i;
    copy(was, s_dir + (cut + 1), (int)sizeof was);
    s_dir[cut < 0 ? 0 : cut] = 0;
    s_sel = s_top = 0;
    look(was);
}

static void told(int ok, const char *done)
{
    char m[INV_PATH + 240];
    const char *why = s_xwhy ? s_xwhy : why_d(s_wd);
    if (ok) say(done, A_TEXT); else say(*why ? why : "It did not go.", DRIVES_FAIL);
    s_xwhy = 0;
    A->format(m, sizeof m, ok ? "[inventory] ok: %s\n" : "[inventory] no: %s\n", s_say);
    A->wire(m);
}

/* A paste that failed: its progress line turns red where it stopped, the
 * reason, red too, under it. */
static void stopped(void)
{
    char m[INV_PATH + 240];
    A->format(m, sizeof m, "[inventory] stopped at: %s\n", s_xline);
    A->wire(m);
    told(0, "");
    copy(s_prog, s_xline, (int)sizeof s_prog);
}

/* ---- names a disk can keep -------------------------------------------------
 * A CD's names can be what a FAT disk will not keep: such a copy is kept
 * all the same, under a name with those letters made "_" (lib/names); the
 * first reason is told. */
static int  s_fixed;                     /* names changed in the copy going */
static const char *s_fixwhy;
static int keepable(char *out, const char *in, int folder)
{
    const char *why = name_keep(out, in, folder);
    if (why && !s_fixed++) s_fixwhy = why;
    return why != 0;
}

/* ---- from one drive to the other ---------------------------------------------
 * A file a piece at a time (32 KB): read through the system from where it
 * is (either drive, or the CD) and written by it (inv_pipe) where it goes.
 * It is listed only once whole, so a full disk, a bad sector or a stop
 * (fill_x, at the next piece) leaves nothing half there.  A folder: made
 * there, then each thing in it.  A
 * move is a copy, and the old one dropped only once all of it is over. */
static u8 s_xb[32768];
#define POOL 1200                        /* names in hand for the folders being walked */
static InvItem s_pool[POOL];
static int s_pool_n;
static u32 s_xat;

static void pool_take(const InvItem *it, void *ctx)
{
    if (s_pool_n < POOL) s_pool[s_pool_n++] = *it;
    (*(int *)ctx)++;
}

static int s_xsd, s_xg;                  /* the drive read from, its floppies swapped so far */
static const char *s_xfrom;
static int fill_x(u32 n)                 /* inv_pipe's: the next n bytes, off the drive it is on */
{
    int r;
    esc_check();
    if (s_esc) { s_xcut = 1; s_xwhy = "Stopped."; return -1; }   /* now: the system lets go of what it wrote */
    s_cur = s_xsd;
    (void)A->inv_drive(s_xsd);
    r = A->inv_read_at(s_xfrom, s_xat, s_xb, n);
    if (r != (int)n) { s_xwhy = why_d(s_xsd); return -1; }
    if (A->inv_drive(s_xsd) != s_xg) { s_xwhy = "The floppy was changed during the copy: nothing was kept."; return -1; }
    s_xat += n;
    return r;
}

static int xfile(int sd, const char *from, int dd, const char *to, u32 size)
{
    int r;
    if (s_xdry) { s_xtotal += secs(size); s_xneed += (secs(size) + s_xspc - 1) / s_xspc * s_xspc; s_xnfiles++; return 1; }
    esc_check();
    if (s_esc) { s_xwhy = "Stopped."; return 0; }
    if (!fresh(sd, 1) || !fresh(dd, 1)) return 0;
    s_xg = A->inv_drive(sd);
    s_xsd = sd; s_xfrom = from; s_xat = 0;
    s_xcur = secs(size);
    copying(to, 0);
    s_cur = dd; (void)A->inv_drive(dd);
    s_wd = dd;
    r = A->inv_pipe(to, size, s_xb, fill_x, copying);
    if (r) { s_xdone += s_xcur; s_xfiles++; }
    s_xcur = 0;
    return r;
}

/* A file, or a folder and all in it; with s_xdry only counted: its files'
 * sectors (s_xtotal), and the room all of it takes where it goes, whole
 * clusters, a folder one of its own (s_xneed). */
static int xtree(int sd, const char *from, int dd, const char *to, int depth)
{
    InvItem st;
    char f[INV_PATH], t[INV_PATH], nm[NAME];
    int base = s_pool_n, n = 0, i, r = 1;
    if (stat_d(sd, from, &st) != 1) { if (!*why_d(sd)) s_xwhy = "There is nothing by that name."; return 0; }
    if (!st.folder) return xfile(sd, from, dd, to, st.size);
    if (depth > 7) { s_xwhy = "That is too many folders deep."; return 0; }
    if (s_xdry) s_xneed += s_xspc;
    else if (s_esc) { s_xwhy = "Stopped."; return 0; }
    else if (!fresh(dd, 1) || !mkdir_d(dd, to)) return 0;
    if (list_d(sd, from, pool_take, &n) < 0) { s_pool_n = base; return 0; }
    if (s_pool_n - base < n) { s_pool_n = base; s_xwhy = "That holds too many things to copy in one go."; return 0; }
    for (i = 0; i < n && r; i++) {
        const InvItem *it = &s_pool[base + i];
        if (same(ending(it->name), "cda")) continue;     /* a music CD's tracks are played, not copied */
        keepable(nm, it->name, it->folder);
        if (!join(f, from, it->name) || !join(t, to, nm)) { s_xwhy = "That is too many folders deep."; r = 0; }
        else r = xtree(sd, f, dd, t, depth + 1);
    }
    s_pool_n = base;
    return r;
}

static int xdrop(int d, const char *path, int depth)
{
    InvItem st;
    char p[INV_PATH];
    int base = s_pool_n, n = 0, i, r = 1;
    if (stat_d(d, path, &st) != 1) return 0;
    if (st.folder) {
        if (depth > 8 || list_d(d, path, pool_take, &n) < 0 || s_pool_n - base < n) {
            if (depth > 8 || s_pool_n - base < n) s_xwhy = "That holds too much to remove in one go.";
            s_pool_n = base;
            return 0;
        }
        for (i = 0; i < n && r; i++) r = join(p, path, s_pool[base + i].name) && xdrop(d, p, depth + 1);
        s_pool_n = base;
        if (!r) return 0;
    }
    return fresh(d, 1) && remove_d(d, path);
}

/* A name not yet in folder dir of drive d: the name itself, or with a
 * number before its ending, "Dust (2).mp3", (3) and on.  Nothing is ever
 * written over.  0: none to be had. */
static int s_numbered;                   /* names given a number in the paste going */
static int free_name(char *out, int d, const char *dir, const char *name, int folder)
{
    char p[INV_PATH], tail[40];
    InvItem st;
    const char *e = folder ? "" : ending(name);
    int k, b;
    copy(out, name, NAME);
    if (!join(p, dir, out)) return 0;
    if (stat_d(d, p, &st) != 1) return 1;
    for (k = 2; k < 1000; k++) {
        A->format(tail, sizeof tail, " (%u)%s%s", (u32)k, *e ? "." : "", e);
        copy(out, name, NAME);
        out[*e ? (int)(e - 1 - name) : len(name)] = 0;
        while (*out && letters(out) + letters(tail) > 255) drop_last(out);
        b = len(out);
        copy(out + b, tail, NAME - b);
        if (!join(p, dir, out)) return 0;
        if (stat_d(d, p, &st) != 1) { s_numbered++; return 1; }
    }
    return 0;
}

/* dir is folder f, or inside it. */
static int inside(const char *dir, const char *f)
{
    for (; *f && up(*f) == up(*dir); f++, dir++) { }
    return !*f && (!*dir || *dir == '/');
}

/* One that waits, by name, into folder s_tdir of the drive shown: a move
 * on the same drive is the system's (nothing is copied); else it is
 * copied a piece at a time, and for a move the old one is removed only
 * once the copy is whole.  Under its own name, or one the disk can keep
 * (keepable), or one with a number (free_name).  With s_xdry only
 * checked and counted.  1 done. */
static char s_newname[NAME];             /* what the last one is called there */
static char s_tdir[INV_PATH];            /* where P puts them */
static char s_xdir[INV_PATH];            /* the folder shown when P was pressed */
static int  s_xdd;                       /* and its drive: the one shown may change while it goes */
static int put_one(const char *name, int *top)
{
    static char m[INV_PATH + 200];
    char from[INV_PATH], to[INV_PATH], kept[NAME];
    InvItem st;
    int sd = s_pdrv, dd = s_xdd, here = sd == dd && !cd_path(s_pdir);
    s_xwhy = 0;
    s_pool_n = 0;
    if (!join(from, s_pdir, name)) { s_xwhy = "That is too many folders deep."; return 0; }
    if (stat_d(sd, from, &st) != 1) { if (!*why_d(sd)) s_xwhy = "There is nothing by that name."; return 0; }
    if (here && s_pmove && same_ci(s_pdir, s_tdir)) { s_xwhy = "It is already here: choose another folder."; return 0; }
    if (here && st.folder && inside(s_tdir, from)) { s_xwhy = "A folder cannot go inside itself."; return 0; }
    *top += keepable(kept, name, st.folder);
    if (s_xdry) {                        /* a move on one drive takes no room */
        if (here && s_pmove) return 1;
        if (!join(to, s_tdir, kept)) { s_xwhy = "That is too many folders deep."; return 0; }
        return xtree(sd, from, dd, to, 0);
    }
    copying(name, 0);
    if (!free_name(s_newname, dd, s_tdir, kept, st.folder) || !join(to, s_tdir, s_newname)) {
        s_xwhy = "That is too many folders deep.";
        return 0;
    }
    if (here && s_pmove) {
        if (!fresh(dd, 1)) return 0;
        return move_d(dd, from, to);
    }
    if (!xtree(sd, from, dd, to, 0)) return 0;
    if (s_pmove && !xdrop(sd, from, 0)) {
        const char *w = s_xwhy ? s_xwhy : why_d(s_wd);
        A->format(m, sizeof m, "Copied; the old one stays: %s", *w ? w : "it would not go.");
        s_xwhy = m;
        return 0;
    }
    return 1;
}

/* P: all that waits into the folder the bar is on, or the one shown
 * (p_into), the line saying how far it has got and then how it went.
 * First all of it is checked and counted: what will not go, or will not
 * fit, is refused before anything is written, and it waits on. */
static void paste(void)
{
    static char done[INV_PATH + 400];
    char w[INV_PATH + 40], t[60], a[40], b[40];
    const char *nm = s_ppool, *bad = s_ppool, *verb = s_pmove ? "Moved" : "Copied", *last;
    int i, k = 0, top = 0, ok = 1, n, into = p_into();
    u32 room, size;
    if (on_cd()) { say("A CD can only be read: \1Tab\1 to another device.", DRIVES_FAIL); return; }
    s_xdd = s_drv;
    copy(s_xdir, s_dir, INV_PATH);
    if (!into) copy(s_tdir, s_dir, INV_PATH);
    else if (!join(s_tdir, s_dir, s_it[s_sel].name)) { say("That is too many folders deep.", DRIVES_FAIL); return; }
    for (last = nm = s_tdir; *nm; nm++) if (*nm == '/') last = nm + 1;
    to_words(w, sizeof w, s_drv, s_tdir);        /* the progress line's "from CD to HDD:/Music" */
    if (letters(w) > W / 2) A->format(w, sizeof w, "%s:/~/%s", drive_name(s_drv), last);
    if (s_pdrv == s_drv && !cd_path(s_pdir)) A->format(s_xdesc, sizeof s_xdesc, "to %s", w);
    else A->format(s_xdesc, sizeof s_xdesc, "from %s to %s", from_words(s_pdrv, s_pdir), w);
    nm = s_ppool;
    s_xtotal = s_xneed = s_xdone = s_xcur = s_xnfiles = 0;
    on(s_drv);
    if (!A->disk_space(3 | 8, &room, &s_xspc) || !s_xspc) s_xspc = 1;   /* its cluster, in sectors */
    s_xdec = -1;
    say("Checking it fits...", A_TEXT);  /* (a big folder takes a moment to count) */
    draw();
    A->pump(1);
    s_xdry = 1;
    for (i = 0; i < s_pnum && ok; i++, nm += len(nm) + 1) ok = put_one(bad = nm, &top);
    s_xdry = 0;
    on(s_drv);
    if (ok && A->disk_space(3 | 4, &room, &size) && s_xneed > room) {
        size_text(a, sizeof a, s_xneed, 64, 1);
        size_text(b, sizeof b, room, 64, 1);
        A->format(done, sizeof done, "There is not room on %s for that: it needs %s, %s is free.", drive_name(s_drv), a, b);
        s_xwhy = done;
        ok = 0;
        bad = s_ppool;
    }
    if (!ok) {                           /* nothing written: it waits on */
        copying(bad, 0);
        stopped();
        return;
    }
    s_fixed = s_numbered = top = 0;
    s_newname[0] = 0;
    s_going = 1; s_esc = s_xcut = 0; s_xfiles = 0;
    s_say[0] = 0;
    for (i = 0, nm = s_ppool; i < s_pnum && ok; i++, nm += len(nm) + 1) if ((ok = put_one(nm, &top))) k++;
    s_going = s_ask = 0;                 /* over: nothing left to ask about */
    to_words(w, sizeof w, s_xdd, s_tdir);
    if (!ok && s_esc) {                  /* stopped: what is there is whole, the file it was on gone */
        const char *cut = s_xcut ? " The unfinished copy was removed." : "";
        if (s_pmove) A->format(done, sizeof done, "Stopped: %u of %u moved; the rest stay where they were.%s", (u32)k, (u32)s_pnum, cut);
        else A->format(done, sizeof done, "Stopped: %u of %u files copied.%s", s_xfiles, s_xnfiles, cut);
        told(1, done);
    } else if (!ok) {
        if (k) {
            const char *why = s_xwhy ? s_xwhy : why_d(s_wd);
            A->format(done, sizeof done, "%s %u of %u, then: %s", verb, (u32)k, (u32)s_pnum, *why ? why : "it did not go.");
            s_xwhy = done;
        }
        stopped();
    } else {
        if (s_pnum == 1 && top) A->format(done, sizeof done, "%s as %s, since %s.", verb, s_newname, s_fixwhy);
        else if (s_pnum == 1 && s_numbered) A->format(done, sizeof done, "%s to %s as %s: that name was taken.", verb, w, s_newname);
        else if (s_pnum == 1 && s_fixed) A->format(done, sizeof done, "%s; %u name%s inside changed, since %s.", verb, (u32)s_fixed, s_fixed == 1 ? "" : "s", s_fixwhy);
        else if (s_pnum == 1) A->format(done, sizeof done, "%s to %s.", verb, w);
        else {
            things(t, sizeof t, s_pfiles, s_pfolders);
            A->format(done, sizeof done, "%s %s to %s.", verb, t, w);
            n = len(done);
            if (s_numbered) A->format(done + n, sizeof done - (u32)n, " %u got a number: the name was taken.", (u32)s_numbered);
            n = len(done);
            if (s_fixed) A->format(done + n, sizeof done - (u32)n, " %u name%s changed, since %s.", (u32)s_fixed, s_fixed == 1 ? "" : "s", s_fixwhy);
        }
        told(1, done);
    }
    s_pnum = 0;
    /* The folder shown read again where it may have changed (looked about
     * meanwhile: elsewhere it stays as it is, marks and all); where it was
     * put, the new one picked out.  Into a folder: the bar stays on it.
     * Then the drives' room, as that look found it. */
    if (!on_cd() && ((s_drv == s_xdd && (same(s_dir, s_xdir) || inside(s_dir, s_tdir))) ||
                     (s_pmove && s_drv == s_pdrv && inside(s_dir, s_pdir))))
        look(!into && same(s_dir, s_xdir) && s_newname[0] ? s_newname : 0);
    drives();
}

#define NOPICK "Nothing is picked: the bar is on the empty line."
/* C (copy) or X (cut): the marked, or the one under the bar, wait for P. */
static void take_up(int move)
{
    char m[INV_PATH + 200];
    int i, n = marked(), used = 0, files = 0, folders = 0, tracks = 0, k;
    if (move && on_cd()) { s_xwhy = "A CD can only be read: \1C\1 copies from it."; told(0, ""); return; }
    for (i = 0; i < s_n; i++) {
        if (n ? !s_mk[i] : i != s_sel) continue;
        if (on_cd() && same(ending(s_it[i].name), "cda")) { tracks++; continue; }   /* music is played, not copied */
        k = len(s_it[i].name) + 1;
        if (used + k > (int)sizeof s_ppool) { say("That is more than can wait at once: mark fewer.", DRIVES_FAIL); return; }
        copy(s_ppool + used, s_it[i].name, k);
        used += k;
        if (s_it[i].folder) folders++; else files++;
    }
    if (!files && !folders) {
        if (tracks) say("Music is played from the disc, not copied: \1Enter\1 plays it.", DRIVES_FAIL);
        else say(NOPICK, A_TEXT);
        return;
    }
    s_pnum = files + folders; s_pfiles = files; s_pfolders = folders;
    s_pmove = move; s_pdrv = s_drv;
    copy(s_pdir, s_dir, INV_PATH);
    for (i = 0; i < s_n; i++) s_mk[i] = 0;
    s_anchor = -1;
    A->format(m, sizeof m, "%s: \1P\1 puts %s in the folder the bar is on; on the empty line, here.",
              move ? "Ready to move" : "Ready to copy", s_pnum == 1 ? "it" : "them");
    say(m, A_TEXT);
    pending_text(m, sizeof m);
    A->wire("[inventory] pending: ");
    A->wire(m);
    A->wire("\n");
}

/* A key: what it does.  1 when the inventory is to close. */
static int keydo(int key)
{
    static char path[INV_PATH], to[INV_PATH], name[NAME], m[INV_PATH + 200];
    static InvItem st;
    const InvItem *it = s_sel < s_n ? &s_it[s_sel] : 0;
    int i;
    if (s_ask) {                             /* the box's keys alone while it is up */
        if (key == 'y' || key == 'Y') {
            s_esc = 1; s_leave = s_ask == 2;
            A->wire(s_leave ? "[inventory] leaving: stopping now\n" : "[inventory] esc: stopping now\n");
        } else if (key == 'n' || key == 'N' || key == K_ESC) A->wire("[inventory] ask: no, going on\n");
        else return 0;
        s_ask = 0;
        return 0;
    }
    if ((s_mods & M_CTRL) && (key == K_LEFT || key == K_RIGHT)) {   /* the music's, as on the HUD's bar: never the folders' */
        if (s_mods & M_SHIFT) A->player_key(PLAYER_SEEK, key == K_RIGHT ? 10000 : -10000);
        else A->player_key(key == K_RIGHT ? PLAYER_NEXT : PLAYER_PREV, 0);
        return 0;
    }
    if (s_going && (key == K_DEL || in_set(key, "cCxXpPnNmM"))) {   /* what would get in its way: after it */
        A->format(m, sizeof m, "A %s is going: wait for it to finish.", s_pmove ? "move" : "copy");
        s_xwhy = m;
        told(0, "");
        return 0;
    }
    s_prog[0] = 0;                           /* a failed copy's red line goes at the next key */
    if (key != 'p' && key != 'P' && key != 'h' && key != 'H' && key != ' ' && key != 's' && key != 'S') s_say[0] = 0;
    switch (key) {
    case K_UP: case K_DOWN: case K_PGUP: case K_PGDN: case K_HOME: case K_END:
        if (s_mods & M_SHIFT) { if (s_anchor < 0) s_anchor = s_sel; }   /* Shift: marking as it goes */
        else if (s_anchor >= 0) mark_keep();
        if (key == K_UP && s_sel > 0) s_sel--;
        if (key == K_DOWN && s_sel < s_n) s_sel++;     /* on to the empty line after the last */
        if (key == K_PGUP) s_sel = s_sel > ROWS ? s_sel - ROWS : 0;
        if (key == K_PGDN && s_sel < s_n) s_sel = s_sel + ROWS < s_n ? s_sel + ROWS : s_n - 1;
        if (key == K_HOME) s_sel = 0;
        if (key == K_END) s_sel = s_n ? s_n - 1 : 0;
        if ((s_mods & M_SHIFT) && s_n) {
            mark_run();
            A->format(m, sizeof m, "[inventory] marked %u\n", (u32)marked());
            A->wire(m);
        }
        break;
    case K_BKSP: case K_LEFT: up_a_folder(); break;
    case K_TAB: case K_BTAB: {               /* the next device there, each in the folder it was left in */
        int was = dev_now(), v = was, n, got = 0;
        static char why[INV_PATH + 200];
        why[0] = 0;
        for (n = 0; n < 2 && !got; n++) {
            if ((v = dev_next(v, key == K_TAB ? 1 : -1)) < 0 || v == was) break;
            go_dev(v);
            say("", A_TEXT);
            if (look(0)) got = 1;
            else copy(why, s_say, (int)sizeof why);   /* not there: on to the next, saying why */
        }
        if (!got) {
            if (!why[0]) copy(why, "There is no other device here.", (int)sizeof why);
            if (dev_now() != was) { go_dev(was); look(0); }
        }
        if (why[0]) say(why, DRIVES_FAIL);
        drives();
        break;
    }
    case K_ESC:
        if (s_pnum) {                        /* what waits: not now */
            say(s_pmove ? "Nothing moved: it stays where it was." : "Nothing copied.", A_TEXT);
            s_pnum = 0;
            A->wire("[inventory] pending: none\n");
            break;
        }
        if (marked()) { for (i = 0; i < s_n; i++) s_mk[i] = 0; s_anchor = -1; break; }
        A->win_close();
        return 1;
    case ' ': A->player_key(PLAYER_PAUSE, 0); break;
    case 's': case 'S': A->player_key(PLAYER_STOP, 0); break;
    case K_ENTER: case K_RIGHT:
        if (!it) break;
        if (!join(path, s_dir, it->name)) { say("That is too many folders deep.", DRIVES_FAIL); break; }
        if (it->folder) { copy(s_dir, path, INV_PATH); land(); look(0); }
        else if (on_cd() && same(ending(it->name), "cda") && key == K_ENTER) {
            play_track(path);
        } else if ((same(kind(it), "sound") || same(kind(it), "song")) && key == K_ENTER) {
            play_file(path);
        } else if ((same(kind(it), "book") || same(kind(it), "PDF") || is_doc(it) || same_ci(ending(it->name), "NFO")) && key == K_ENTER) {
            /* owl reads it, scribe writes it, on the drive it is on; either comes back here */
            A->format(m, sizeof m, "%s \"%s\" back", is_doc(it) ? "scribe" : "owl", path);
            return leave_to(m);
        } else if (key == K_ENTER) say("Nothing here opens that kind of thing yet.", A_TEXT);
        break;
    case 'h':                                /* sizes: the next unit */
        s_unit = (s_unit + 1) % (U_SCHMUCK + 1);
        A->format(m, sizeof m, "Sizes in %s. \1H\1 again for the next; \1Shift-H\1 for %s.", unit_name(), s_si ? "1024s" : "thousands");
        say(m, A_TEXT);
        break;
    case 'H':                                /* thousands, or 1024s */
        s_si = !s_si;
        A->format(m, sizeof m, "Counting in %s: %s.", s_si ? "thousands" : "1024s", s_si ? "kB, MB, GB" : "KiB, MiB, GiB");
        say(m, A_TEXT);
        break;
    case 'w': case 'W':                      /* a new document, to be kept in this folder */
        if (on_cd()) { say("A CD can only be read.", DRIVES_FAIL); break; }
        A->format(m, sizeof m, "scribe \"%s/\" back", s_dir);
        return leave_to(m);
    case 'n': case 'N':                      /* a new folder; with something waiting, into it */
        if (on_cd()) { say("A CD can only be read.", DRIVES_FAIL); break; }
        if (!ask("New folder:", name, 256, "")) break;
        if (!join(path, s_dir, name)) { say("That is too many folders deep.", DRIVES_FAIL); break; }
        i = fresh(s_drv, 1) && mkdir_d(s_drv, path);
        told(i, s_pnum ? "Made, and in it: \1P\1 puts them here." : "Made.");
        if (i && s_pnum) { copy(s_dir, path, INV_PATH); land(); look(0); }
        else look(name);
        drop_keys();
        break;
    case 'm': case 'M': {                    /* rename, as mv does: the name asked, the old one to start from */
        const char *q = "New name:";
        if (!it) { say(NOPICK, A_TEXT); break; }
        if (on_cd()) { say("A CD can only be read.", DRIVES_FAIL); break; }
        copy(to, it->name, (int)sizeof to);
        for (;;) {
            if (!ask(q, name, 256, to) || same(name, it->name)) { name[0] = 0; break; }
            copy(to, name, (int)sizeof to);
            s_fixed = 0;
            if (keepable(path, name, it->folder)) {      /* a name no disk keeps: why, and again */
                A->format(m, sizeof m, "No: %s. New name:", s_fixwhy);
                q = m;
                continue;
            }
            if (!join(path, s_dir, name)) { say("That is too many folders deep.", DRIVES_FAIL); name[0] = 0; break; }
            if (!same_ci(name, it->name) && stat_d(s_drv, path, &st) == 1) {
                q = "That name is taken. New name:";
                A->wire("[inventory] taken: ");
                A->wire(name);
                A->wire("\n");
                continue;
            }
            break;
        }
        if (!name[0] || !join(path, s_dir, it->name) || !join(to, s_dir, name)) break;
        told(fresh(s_drv, 1) && move_d(s_drv, path, to), "Renamed.");
        look(name);
        drop_keys();
        break;
    }
    case 'r': case 'R': {                    /* the folder read again, as the drive has it now; the bar kept on the same name */
        static char was[NAME];
        copy(was, it ? it->name : "", NAME);
        if (!on_cd()) (void)A->inv_drive(s_drv | (floppy_d(s_drv) ? 2 : 0));   /* a floppy: its first sectors looked at again */
        s_cur = s_drv;
        look(was[0] ? was : 0);
        drives();
        break;
    }
    case 'c': case 'C': take_up(0); break;  /* copy: waits for P */
    case 'x': case 'X': take_up(1); break;  /* cut: waits for P, then moved */
    case 'p': case 'P':
        if (!s_pnum) { say("Nothing waits to be put here: \1C\1 copies, \1X\1 cuts.", A_TEXT); break; }
        paste();
        if (s_leave) return leave_to(0);     /* left while it went: now it has stopped */
        break;
    case K_DEL: {                            /* the marked, or the one under the bar, for good, after asking */
        int n = marked(), files = 0, folders = 0, k = 0, ok = 1, low = s_sel >= s_n;
        char t[60] = "";
        if (!it && !n) { say(NOPICK, A_TEXT); break; }
        if (on_cd()) { say("A CD can only be read.", DRIVES_FAIL); break; }
        for (i = 0; i < s_n; i++) if (n ? s_mk[i] : i == s_sel) {   /* one: by its name, if short; more: how many */
            if (s_it[i].folder) folders++; else files++;
            if (letters(s_it[i].name) <= 40) copy(t, s_it[i].name, (int)sizeof t); else t[0] = 0;
        }
        if (files + folders > 1 || !t[0]) things(t, sizeof t, files, folders);
        A->format(m, sizeof m, "Remove %s%s for good?  \1Y\1 yes, any other key no.", t,
                  folders ? (files + folders == 1 ? " and all in it" : " and all in them") : "");
        say(m, A_ACCENT);
        A->format(m, sizeof m, "[inventory] ask: %s\n", s_say);
        A->wire(m);
        draw();
        key = wait_key();
        s_say[0] = 0;
        if (key != 'y' && key != 'Y') { say("Nothing removed.", A_TEXT); A->wire("[inventory] nothing removed\n"); break; }
        s_xwhy = 0;
        s_pool_n = 0;
        for (i = 0; i < s_n && ok; i++) {
            if (n ? !s_mk[i] : i != s_sel) continue;
            ok = join(path, s_dir, s_it[i].name) && xdrop(s_drv, path, 0);
            k += ok;
        }
        if (!ok && k) {
            const char *why = s_xwhy ? s_xwhy : why_d(s_wd);
            A->format(m, sizeof m, "Removed %u of %u, then: %s", (u32)k, (u32)(files + folders), *why ? why : "it did not go.");
            s_xwhy = m;
        }
        if (ok) A->format(m, sizeof m, "Removed %s.", t);
        told(ok, m);
        look(0);
        if (!low && s_sel >= s_n && s_n) s_sel = s_n - 1;   /* the last one gone: the bar on the one before */
        drives();
        break;
    }
    default: break;
    }
    return 0;
}

/* ---- the app ---------------------------------------------------------------- */
int app_main(const Api *api, int argc, char **argv)
{
    static char name[NAME], arg[INV_PATH];
    const char *pick = 0;
    static InvItem st;
    int key, i;

    A = api;
    A->win_ember(3);                     /* a terminal: everything in greens */
    A->win_open(A->screen_cols(), A->screen_rows());
    W = A->win_width(); H = A->win_height();
    ROWS = H - 18;                       /* the foot: three drives' lines, the keys, the three sections */
    s_hard = A->disk_hard();
    copy(s_dirs[D_CD], "CD:", INV_PATH);
    /* Handed back by scribe or owl: on the drive they were given (then). */
    s_drv = s_cur = A->inv_drive(4) == 1;

    /* Where to start: a folder, or a file's folder with the file picked out.
     * Its words as typed, with a space between (a name may have spaces). */
    {
        int k = 0, w;
        for (w = 1; w < argc; w++)
            for (i = w > 1 ? -1 : 0; (i < 0 || argv[w][i]) && k < INV_PATH - 1; i++) arg[k++] = i < 0 ? ' ' : argv[w][i];
        arg[k] = 0;
    }
    if (arg[0] && A->inv_stat(arg, &st)) {
        int k = 0, cdp = cd_path(arg) || (up(arg[0]) == 'C' && up(arg[1]) == 'D' && arg[2] == ':');
        for (i = 0; arg[i] && k < INV_PATH - 1; i++) {     /* one plain / between names */
            char c = arg[i] == '\\' ? '/' : cdp && i < 2 ? (char)up(arg[i]) : arg[i];   /* (cd: is CD:) */
            if (c == '/' && (k == 0 || s_dir[k - 1] == '/')) continue;
            s_dir[k++] = c;
        }
        s_dir[k] = 0;
        while (len(s_dir) && s_dir[len(s_dir) - 1] == '/') s_dir[len(s_dir) - 1] = 0;
        if (!st.folder) {
            int cut = -1;
            for (i = 0; s_dir[i]; i++) if (s_dir[i] == '/') cut = i;
            copy(name, s_dir + (cut + 1), (int)sizeof name);
            s_dir[cut < 0 ? 0 : cut] = 0;
            pick = name;
        }
        if (on_cd()) s_drv = 0;          /* the CD is reached through drive 0 */
    }
    drives();
    look(pick);
    if (A->disk_hard()) {                /* run from the disk: the floppy looked at, after the list is up */
        u32 f, t;
        draw();
        A->pump(1);
        (void)A->disk_space(2, &f, &t);
        drives();
    }

    for (;;) {
        draw();
        key = wait_key_or(1);
        if (key == K_TICK) {
            if (meta_pending() && A->ms() - s_key_at >= REST_MS) { read_meta(); continue; }
            if (A->ms() - s_room_at >= 2000) {
                int had = s_cdr_on;
                drives();
                if (had != s_cdr_on && on_cd()) look(0);   /* the disc shown taken out, or one put in */
            }
            continue;
        }
        if (keydo(key)) return 0;
    }
}
