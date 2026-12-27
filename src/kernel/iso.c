/* ===========================================================================
 * iso.c -- a CD in the drive, read only: ISO 9660, with Joliet's long names.
 *
 * The inventory reaches it as CD: -- "CD:" is the disc's top, "CD:/A/B.TXT"
 * a file on it (a colon is in no floppy name, so nothing on the floppy is
 * ever taken for it).  fs.c hands such paths here.
 *
 * A CD is 2048-byte blocks.  Block 16 on are its volume descriptors: the
 * primary one (type 1) has the root folder in plain ISO 9660 names, short
 * and in capitals; a Joliet one (type 2, marked by %/@, %/C or %/E) has the
 * same folders again with their names in two-byte Unicode, as Windows
 * wrote them.  Joliet's are used when the disc has them; else Rock Ridge's
 * whole names, as Linux writes them, when the records carry them.  A folder is a run
 * of blocks of records, none crossing into the next block: each record's
 * length, where its thing begins and how long it is, the date, whether it
 * is a folder, and its name (";1" on the end of a file's, which is cut).
 *
 * Music is tracks, not files: the disc's table of contents says where each
 * track begins and whether it holds music or files.  Each music track is
 * shown at the top as "Track 01.cda", and is read as it is played, 2352
 * bytes a block (READ CD), or, on a drive that will not hand music over,
 * played by the drive itself down its wire to the sound card.
 * ===========================================================================
 */
#include "flopos.h"

#define BLK 2048

static int  s_dev = -2;                  /* -2 not looked for yet, -1 none  */
static char s_model[48];
static int  s_ready;                     /* the disc's descriptors read     */
static int  s_joliet;
static u32  s_root, s_root_len;
static u32  s_vol, s_vol_blk;            /* the volume's blocks and their size, as the primary descriptor says */
static u8   s_blk[BLK];
static u32  s_blk_at = ~0u;
static u8   s_ce[BLK];                   /* Rock Ridge's more of a name (CE) */
static u32  s_ce_at = ~0u;
static const char *s_why = "";
static int  s_toc;                       /* the table of tracks read        */
static int  s_first, s_last;             /* its first and last track        */
static u32  s_start[101];                /* where each track begins; s_start[s_last+1] the end */
static u8   s_files[100];                /* 1: a track of files, not music  */

const char *iso_why(void) { return s_why; }
static int no(const char *why) { s_why = why; return 0; }

static u32 le32(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static u32 be32(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3]; }

/* A new disc: everything known about the old one let go, and counted
 * (iso_gen: a place on the old disc is no place on the new). */
static u32  s_gen = 1;
static void __attribute__((noinline)) forget(void) { s_ready = 0; s_toc = 0; s_blk_at = ~0u; s_ce_at = ~0u; s_gen++; }
u32 iso_gen(void) { return s_gen; }

/* The drive, looked for once: on the laptop and in QEMU it is the second
 * channel's master, but any of the four will do. */
static int drive(void)
{
    int d;
    if (s_dev == -2) {
        s_dev = -1;
        for (d = 0; d < 4 && s_dev < 0; d++) if (atapi_identify(d, s_model, (int)sizeof s_model)) s_dev = d;
        if (s_dev >= 0) serial_printf("[cd] drive %d: %s\n", s_dev, s_model);
        else serial_printf("[cd] no drive\n");
    }
    return s_dev >= 0;
}

/* REQUEST SENSE: the drive's reason, as its additional sense code. */
static int why_code(void)
{
    static const u8 rs[12] = { 0x03, 0, 0, 0, 18, 0, 0, 0, 0, 0, 0, 0 };
    u8 b[18];
    int sk;
    if (atapi_packet(s_dev, rs, b, sizeof b, &sk, 2000) < 13) return 0;
    return b[12];
}

/* Is there a disc, spun up?  Waits while it is still starting (code 04h),
 * up to fifteen seconds; a changed disc (sense 6) is read afresh. */
static int disc_in(void)
{
    static const u8 tur[12] = { 0 };
    u32 t0 = ms_now();
    int sk, code;
    for (;;) {
        if (atapi_packet(s_dev, tur, 0, 0, &sk, 2000) >= 0) return 1;
        if (sk == 6) { forget(); continue; }                 /* a new disc: tells once */
        code = sk == 2 ? why_code() : 0;
        if (sk == 2 && code == 0x3A) return no("There is no disc in the CD drive.");
        if (sk == 2 && code == 0x04 && ms_now() - t0 < 15000) {   /* frames meanwhile (main.c disk_breathe) */
            u32 t1 = ms_now();
            while (ms_now() - t1 < 200) { disk_breathe(0, 1); delay_ms(4); }
            continue;
        }
        if (sk == 2) return no("The CD drive is not ready.");
        return no("The CD drive does not answer.");
    }
}

/* n blocks from lba into out (n up to 16). */
static int blocks(u32 lba, u32 n, u8 *out)
{
    u8 p[12] = { 0x28, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };   /* READ (10) */
    int sk, tries;
    p[2] = (u8)(lba >> 24); p[3] = (u8)(lba >> 16); p[4] = (u8)(lba >> 8); p[5] = (u8)lba;
    p[8] = (u8)n;
    for (tries = 0; tries < 3; tries++) {
        if (atapi_packet(s_dev, p, out, n * BLK, &sk, 10000) == (int)(n * BLK)) return 1;
        if (sk == 6) { forget(); return no("The disc was changed. Look again."); }
        if (sk == 5) return no("That disc has no files on it; a music CD, perhaps.");
    }
    return no("The CD will not read.");
}

static const u8 *block(u32 lba)
{
    if (s_blk_at == lba) return s_blk;
    s_blk_at = ~0u;
    if (!blocks(lba, 1, s_blk)) return 0;
    s_blk_at = lba;
    return s_blk;
}

#ifdef FLOPOS_TEST
/* ---- test build only: music on a disc of files ---------------------------
 * The emulator's discs hold files only.  In a test build two tracks of
 * music follow the files: track 2, thirty seconds, a 441 Hz triangle on the
 * left and 882 Hz on the right; track 3, fifteen seconds, 220.5 Hz on the
 * left and nothing on the right.  READ CD of them is answered here. */
static u32 s_pretend;                    /* where the pretend music begins  */

static void pretend_music(void)
{
    if (s_last != 1 || !s_files[1]) return;
    s_pretend = s_start[2];
    s_start[2] = s_pretend; s_start[3] = s_pretend + 30 * 75; s_start[4] = s_pretend + 45 * 75;
    s_files[2] = s_files[3] = 0;
    s_last = 3;
}

static int tri(u32 g, u32 period)        /* a triangle, peak 16000 */
{
    u32 ph = g % period;
    int v = (int)(ph < period / 2 ? ph : period - ph) * 64000 / (int)period - 16000;
    return v;
}

static int pretend_read(u32 lba, int n, u8 *out)
{
    int i;
    for (i = 0; i < n * 588; i++) {
        u32 g = (lba - s_pretend) * 588 + (u32)i;
        int second = lba >= s_pretend + 30 * 75;
        int l = second ? tri(g, 200) : tri(g, 100), r = second ? 0 : tri(g, 50);
        out[i * 4] = (u8)l; out[i * 4 + 1] = (u8)(l >> 8);
        out[i * 4 + 2] = (u8)r; out[i * 4 + 3] = (u8)(r >> 8);
    }
    return n;
}
#endif

/* READ TOC: where each track begins, and which hold files.  0 if the
 * drive gave no sensible table (then the disc is taken for files alone). */
static int toc(void)
{
    static const u8 p[12] = { 0x43, 0, 0, 0, 0, 0, 1, 0x03, 0x24, 0, 0, 0 };   /* from track 1, 804 bytes */
    static u8 b[804];
    int got, sk, i, t, lead = 0;
    s_toc = 0;
    got = atapi_packet(s_dev, p, b, sizeof b, &sk, 5000);
    if (got < 12) return 0;
    if (got > (int)((u32)b[0] << 8 | b[1]) + 2) got = (int)((u32)b[0] << 8 | b[1]) + 2;
    s_first = b[2]; s_last = b[3];
    if (s_first < 1 || s_last > 99 || s_first > s_last) return 0;
    for (t = 0; t <= 100; t++) s_start[t] = ~0u;
    for (i = 4; i + 8 <= got; i += 8) {
        t = b[i + 2];
        if (t == 0xAA) { s_start[s_last + 1] = be32(b + i + 4); lead = 1; }
        else if (t >= s_first && t <= s_last) { s_start[t] = be32(b + i + 4); s_files[t] = (b[i + 1] & 0x04) != 0; }
    }
    if (!lead) return 0;
    for (t = s_first; t <= s_last; t++) if (s_start[t] == ~0u || s_start[t] >= s_start[t + 1]) return 0;
#ifdef FLOPOS_TEST
    pretend_music();
#endif
    s_toc = 1;
    return 1;
}

/* Track t is music. */
static int music(int t) { return s_toc && t >= s_first && t <= s_last && !s_files[t]; }

/* Track t's length in blocks.  Music followed by files (a CD Extra) ends
 * where its own session does: 11400 blocks before the files begin, the
 * gap of a session's end and the next one's start. */
static u32 track_len(int t)
{
    u32 n = s_start[t + 1] - s_start[t];
    if (t < s_last && music(t) && s_files[t + 1] && n > 11400) n -= 11400;
    return n;
}

static int any_music(void) { int t; for (t = s_first; s_toc && t <= s_last; t++) if (music(t)) return 1; return 0; }

/* The drive, a disc in it, its tracks, and where its root folder is: in
 * the last track of files (a disc written in several sessions keeps its
 * newest folders there), or from the start when there is no table. */
static int ready(void)
{
    u32 lba, base = 0;
    int t;
    s_why = "";
    if (!drive()) return no("There is no CD drive.");
    if (!disc_in()) return 0;
    if (s_ready) return 1;
    s_joliet = 0; s_root = 0; s_vol = 0;
    if (toc()) {
        base = ~0u;
        for (t = s_first; t <= s_last; t++) if (s_files[t]) base = s_start[t];
        if (base == ~0u) { s_ready = 1; return 1; }     /* music alone */
    }
    for (lba = base + 16; lba < base + 48; lba++) {
        const u8 *b = block(lba);
        if (!b) return 0;
        if (b[1] != 'C' || b[2] != 'D' || b[3] != '0' || b[4] != '0' || b[5] != '1') break;
        if (b[0] == 255) break;                          /* the last descriptor */
        if (b[0] == 1 && !s_joliet) { s_root = le32(b + 156 + 2); s_root_len = le32(b + 156 + 10); }
        if (b[0] == 1) { s_vol = le32(b + 80); s_vol_blk = (u32)b[128] | ((u32)b[129] << 8); }
        if (b[0] == 2 && b[88] == '%' && b[89] == '/' && (b[90] == '@' || b[90] == 'C' || b[90] == 'E')) {
            s_root = le32(b + 156 + 2); s_root_len = le32(b + 156 + 10); s_joliet = 1;
        }
    }
    if (!s_root && !any_music()) return no("That disc has nothing on it FLOPOS can read.");
    s_ready = 1;
    return 1;
}

/* Rock Ridge, on discs written on Linux and the like: the whole name in
 * NM entries, in the system use bytes after the record's short name
 * (after a pad byte when the name's length is even).  A long name goes on
 * in a block of its own, where a CE entry points.  Its length, or 0. */
static int rr_name(const u8 *r, u8 *out, int cap)
{
    const u8 *s = r;
    u32 at = 33u + r[32] + !(r[32] & 1), end = r[0], i;
    int n = 0, hops = 0;
    for (;;) {
        u32 ce_lba = 0, ce_off = 0, ce_len = 0;
        while (at + 4 <= end) {
            u32 l = s[at + 2];
            if (l < 4 || at + l > end) break;
            if (s[at] == 'N' && s[at + 1] == 'M' && l >= 5) {
                if (s[at + 4] & 0x06) return 0;            /* itself or its parent */
                for (i = at + 5; i < at + l && n < cap; i++) out[n++] = s[i];
                if (!(s[at + 4] & 0x01)) return n;         /* not continued in the next entry */
            } else if (s[at] == 'C' && s[at + 1] == 'E' && l >= 28) {
                ce_lba = le32(s + at + 4); ce_off = le32(s + at + 12); ce_len = le32(s + at + 20);
            } else if (s[at] == 'S' && s[at + 1] == 'T') break;
            at += l;
        }
        if (!ce_len || ++hops > 4 || ce_off >= BLK || ce_len > BLK - ce_off) return n;
        if (s_ce_at != ce_lba) {
            s_ce_at = ~0u;
            if (!blocks(ce_lba, 1, s_ce)) return n;
            s_ce_at = ce_lba;
        }
        s = s_ce; at = ce_off; end = ce_off + ce_len;
    }
}

/* A record's name as a FLOPOS string (as the inventory's are, fs.c):
 * Joliet's UTF-16, Rock Ridge's UTF-8 (a byte that is not, as Latin-1),
 * or the plain ISO name with its ";1" and a lone trailing dot cut. */
static void name_of(const u8 *r, char *out, int cap)
{
    static u8 raw[256];
    int nl = r[32], i, n = 0, rr = s_joliet ? 0 : rr_name(r, raw, (int)sizeof raw), rn = rr;
    const u8 *s = r + 33;
    if (!s_joliet && !rr) { for (i = 0; i < nl; i++) raw[i] = s[i]; rn = nl; }
    for (i = 0; s_joliet ? i + 1 < nl : i < rn; ) {
        u32 c;
        if (s_joliet) {
            c = ((u32)s[i] << 8) | s[i + 1]; i += 2;
            if (c >= 0xD800 && c < 0xDC00 && i + 1 < nl) {          /* a pair, for one letter past FFFF */
                u32 lo = ((u32)s[i] << 8) | s[i + 1];
                if (lo >= 0xDC00 && lo < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00); i += 2; }
            }
        } else {
            int k = 0, j, ok;
            c = raw[i++];
            if (c >= 0xC2 && c < 0xF5) k = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
            for (ok = k && i + k <= rn, j = 0; ok && j < k; j++) ok = (raw[i + j] & 0xC0) == 0x80;
            if (ok) { c &= 0x3Fu >> k; for (j = 0; j < k; j++) c = (c << 6) | (raw[i + j] & 63u); i += k; }
        }
        if (c < 32 || c == '/' || c == 0x7F || (c >= 0xD800 && c < 0xE000)) c = '?';
        if (n + 5 >= cap) break;
        n += fs_letter(out + n, c);
    }
    out[n] = 0;
    if (!rr) for (i = n - 1; i >= 0; i--) if (out[i] == ';') { out[i] = 0; n = i; break; }   /* not Rock Ridge's */
    if (n > 1 && out[n - 1] == '.') out[--n] = 0;
}

static void item_of(const u8 *r, FsItem *it)
{
    u32 y = r[18], mo = r[19], d = r[20];
    name_of(r, it->name, (int)sizeof it->name);
    it->folder = (r[25] & 0x02) != 0;
    it->size = it->folder ? 0 : le32(r + 10);
    it->date = it->time = 0;
    if (y >= 80 && y < 80 + 128 && mo >= 1 && mo <= 12 && d >= 1 && d <= 31) {
        it->date = (u16)(((y - 80) << 9) | (mo << 5) | d);
        it->time = (u16)(((u32)r[21] << 11) | ((u32)r[22] << 5) | ((u32)r[23] / 2));
    }
}

/* Through the folder at lba (len bytes): fn on each thing in it, until fn
 * says stop (1).  How many, or -1. */
static int walk(u32 lba, u32 len, int (*fn)(const u8 *r, void *ctx), void *ctx)
{
    u32 at, off;
    int n = 0;
    if (len > 4u << 20) return no("That folder on the disc is damaged."), -1;
    for (at = 0; at < len; at += BLK) {
        const u8 *b = block(lba + at / BLK);
        if (!b) return -1;
        for (off = 0; off + 34 <= BLK; ) {
            u32 rl = b[off];
            if (!rl) break;                              /* the rest of this block is empty */
            if (rl < 34 || off + rl > BLK || 33u + b[off + 32] > rl) return no("That folder on the disc is damaged."), -1;
            if (!(b[off + 32] == 1 && b[off + 33] <= 1) && !(b[off + 25] & 0x04)) {   /* not itself, its parent, or a hidden extra */
                n++;
                if (fn(b + off, ctx)) return n;
                b = block(lba + at / BLK);               /* fn may have read: the block again */
                if (!b) return -1;
            }
            off += rl;
        }
    }
    return n;
}

/* ---- finding a thing by its path -------------------------------------------- */
typedef struct { const char *want; int wn; u8 rec[255]; int found, track; } Find;

static int fold(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }

static int find_one(const u8 *r, void *ctx)
{
    Find *f = (Find *)ctx;
    static char nm[1024];
    int i;
    name_of(r, nm, (int)sizeof nm);
    for (i = 0; i < f->wn && nm[i] && fold(nm[i]) == fold(f->want[i]); i++) { }
    if (i != f->wn || nm[i]) return 0;
    for (i = 0; i < r[0]; i++) f->rec[i] = r[i];
    f->found = 1;
    return 1;
}

/* "Track 07.cda", any case, at the top: 7, if that track is music. */
static int track_named(const char *p)
{
    static const char a[] = "TRACK ", z[] = ".CDA";
    int i, t;
    for (i = 0; a[i]; i++) if (fold(p[i]) != a[i]) return 0;
    if (p[6] < '0' || p[6] > '9' || p[7] < '0' || p[7] > '9') return 0;
    t = (p[6] - '0') * 10 + (p[7] - '0');
    for (i = 0; z[i]; i++) if (fold(p[8 + i]) != z[i]) return 0;
    return !p[12] && music(t) ? t : 0;
}

static void track_item(int t, FsItem *it)
{
    static const char n[] = "Track 00.cda";
    int i;
    for (i = 0; n[i]; i++) it->name[i] = n[i];
    it->name[i] = 0;
    it->name[6] = (char)('0' + t / 10); it->name[7] = (char)('0' + t % 10);
    it->folder = 0; it->date = it->time = 0;
    it->size = track_len(t) * 2352;
}

/* path past "CD:": its record into f->rec; 2 for the top, 1 found, 3 a
 * track of music (f->track), 0 not. */
static int follow(const char *path, Find *f)
{
    u32 lba = s_root, len = s_root_len;
    int depth = 0;
    while (*path == '/') path++;
    if (!*path) return 2;
    if ((f->track = track_named(path)) != 0) return 3;
    if (!s_root) return no("There is nothing by that name on the disc.");
    while (*path) {
        int n = 0;
        while (path[n] && path[n] != '/') n++;
        f->want = path; f->wn = n; f->found = 0;
        if (++depth > 16 || walk(lba, len, find_one, f) < 0) return 0;
        if (!f->found) return no("There is nothing by that name on the disc.");
        path += n;
        while (*path == '/') path++;
        if (*path && !(f->rec[25] & 0x02)) return no("There is nothing by that name on the disc.");
        lba = le32(f->rec + 2); len = le32(f->rec + 10);
    }
    return 1;
}

/* ---- what fs.c calls ---------------------------------------------------------- */
int iso_stat(const char *path, FsItem *it)
{
    static Find f;
    int r;
    const char *p = path;
    while (*p == '/') p++;
    if (!*p) {                                           /* the top: there when the drive is, disc or none */
        s_why = "";
        if (!drive()) return no("There is no CD drive.");
        r = 2;
    } else {
        if (!ready()) return 0;
        r = follow(path, &f);
    }
    if (r == 2) {
        it->name[0] = 'C'; it->name[1] = 'D'; it->name[2] = 0;
        it->folder = 1; it->size = 0; it->date = it->time = 0;
        return 1;
    }
    if (r == 1) item_of(f.rec, it);
    if (r == 3) { track_item(f.track, it); r = 1; }
    return r;
}

typedef struct { void (*fn)(const FsItem *it, void *ctx); void *ctx; } Each;

static u32 s_listed;                     /* where the thing iso_list is telling of begins (0: a track of music) */
u32 iso_listed(void) { return s_listed; }

static int list_one(const u8 *r, void *ctx)
{
    static FsItem it;
    Each *e = (Each *)ctx;
    item_of(r, &it);
    s_listed = le32(r + 2);
    e->fn(&it, e->ctx);
    return 0;
}

int iso_list(const char *path, void (*fn)(const FsItem *it, void *ctx), void *ctx)
{
    static Find f;
    static FsItem it;
    Each e;
    int r, n = 0, t;
    u32 lba, len;
    if (!ready()) return -1;
    r = follow(path, &f);
    if (!r) return -1;
    if (r == 3 || (r == 1 && !(f.rec[25] & 0x02))) return no("That is a file, not a folder."), -1;
    lba = s_root; len = s_root_len;
    if (r == 1) { lba = le32(f.rec + 2); len = le32(f.rec + 10); }
    e.fn = fn; e.ctx = ctx;
    if (lba && (n = walk(lba, len, list_one, &e)) < 0) return -1;
    if (r == 2)                                          /* the music, after the files */
        for (t = s_first; s_toc && t <= s_last; t++)
            if (music(t)) { track_item(t, &it); s_listed = 0; fn(&it, ctx); n++; }
    return n;
}

/* A file's bytes, up to max: how many, or -1. */
/* n blocks (to 16) from lba into out, for copies off the disc; not if
 * the disc turns out to have been changed meanwhile. */
int iso_blocks(u32 lba, u32 n, u8 *out)
{
    u32 g = s_gen;
    return ready() && (g == s_gen || no("The disc was changed. Look again.")) && n >= 1 && n <= 16 && blocks(lba, n, out);
}

int iso_read(const char *path, u8 *buf, u32 max)
{
    static Find f;
    u32 lba, size, want, got = 0;
    int r;
    if (!ready()) return -1;
    r = follow(path, &f);
    if (r == 3) return no("Music on a CD is played from the disc, not copied."), -1;
    if (r != 1) { if (!*s_why) no("That is the disc itself."); return -1; }
    if (f.rec[25] & 0x02) return no("That is a folder."), -1;
    lba = le32(f.rec + 2); size = le32(f.rec + 10);
    want = size < max ? size : max;
    while (want - got >= BLK) {                          /* whole blocks straight in, sixteen at a time */
        u32 n = (want - got) / BLK;
        if (n > 16) n = 16;
        if (!blocks(lba, n, buf + got)) return -1;
        lba += n; got += n * BLK;
    }
    if (got < want) {                                    /* the last, part of a block */
        const u8 *b = block(lba);
        u32 i;
        if (!b) return -1;
        for (i = 0; got < want; i++) buf[got++] = b[i];
    }
    return (int)got;
}

/* Where a file on the disc begins (its block) and its size in bytes: 1,
 * or 0 with iso_why. */
int iso_extent(const char *path, u32 *lba, u32 *size)
{
    static Find f;
    int r;
    if (!ready()) return 0;
    r = follow(path, &f);
    if (r != 1 || (f.rec[25] & 0x02)) { if (!*s_why) no("That is not a file."); return 0; }
    *lba = le32(f.rec + 2);
    *size = le32(f.rec + 10);
    return 1;
}

/* ---- music -------------------------------------------------------------------- */
/* Where a track of music begins, and its length in blocks. */
int iso_track(const char *path, u32 *lba, u32 *n)
{
    static Find f;
    if (!ready()) return 0;
    if (follow(path, &f) != 3) { if (!*s_why) no("That is not a track of music."); return 0; }
    *lba = s_start[f.track];
    *n = track_len(f.track);
    return 1;
}

/* n blocks of music (up to 16, 2352 bytes each: left and right, 16 bits
 * each, 44100 times a second) from lba.  n when they came; 0 when the
 * drive will not hand music over (then iso_play); -1 otherwise. */
int iso_music(u32 lba, int n, u8 *out)
{
    u8 p[12] = { 0xBE, 0x04, 0, 0, 0, 0, 0, 0, 0, 0x10, 0, 0 };   /* READ CD: music, its bytes alone */
    int sk, tries;
    s_why = "";
    if (n < 1 || n > 16) return -1;
    if (!drive()) return no("There is no CD drive."), -1;
    p[2] = (u8)(lba >> 24); p[3] = (u8)(lba >> 16); p[4] = (u8)(lba >> 8); p[5] = (u8)lba;
    p[8] = (u8)n;
#ifdef FLOPOS_TEST
    if (s_pretend && lba >= s_pretend) return pretend_read(lba, n, out);
#endif
    for (tries = 0; tries < 3; tries++) {
        if (atapi_packet(s_dev, p, out, (u32)n * 2352, &sk, 10000) == n * 2352) return n;
        if (sk == 6) { forget(); return no("The disc was changed. Look again."), -1; }
        if (sk == 5) return no("This drive plays music by itself only."), 0;
        if (sk == 2 && !disc_in()) return -1;           /* asleep: woken, then again */
    }
    return no("The CD will not read."), -1;
}

/* The drive plays n blocks from lba by itself, down its wire to the sound
 * card; n 0 stops it.  1 when it took the order. */
int iso_play(u32 lba, u32 n)
{
    u8 p[12] = { 0x47, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };     /* PLAY AUDIO MSF */
    u32 a = lba + 150, b = lba + n + 150;                  /* minutes, seconds, 75ths count from 150 back */
    int sk;
    s_why = "";
    if (!drive()) return no("There is no CD drive.");
    if (!n) {
        static const u8 pause[12] = { 0x4B, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
        atapi_packet(s_dev, pause, 0, 0, &sk, 2000);     /* nothing playing is fine too */
        return 1;
    }
    p[3] = (u8)(a / 4500); p[4] = (u8)(a / 75 % 60); p[5] = (u8)(a % 75);
    p[6] = (u8)(b / 4500); p[7] = (u8)(b / 75 % 60); p[8] = (u8)(b % 75);
    audio_cd_line();
    if (atapi_packet(s_dev, p, 0, 0, &sk, 10000) < 0) return no("The CD drive will not play it.");
    return 1;
}

/* ---- for the player, which runs from the timer ------------------------
 * Every track of music on the disc: its number, where it begins and its
 * length in blocks.  How many (0: none, or no disc; iso_why says). */
int iso_music_tracks(u8 *num, u32 *lba, u32 *len, int max)
{
    int t, n = 0;
    if (!ready()) return 0;
    for (t = s_first; s_toc && t <= s_last && n < max; t++)
        if (music(t)) { num[n] = (u8)t; lba[n] = s_start[t]; len[n] = track_len(t); n++; }
    if (!n) no("There is no music on this disc.");
    return n;
}

/* ---- how much is on it, for the inventory -----------------------------------
 * The bytes of its files: the volume's blocks times their size, as its
 * primary descriptor says, but no more than its tracks of files hold (a
 * CD Extra's volume counts the music before it too).  Its tracks of music,
 * and their playing time in seconds.  0: no disc to read, iso_why says.
 * Past 4 GB, which only a DVD reaches, it says 4 GB. */
static u32 times(u32 a, u32 b) { return b && a > 0xFFFFFFFFu / b ? 0xFFFFFFFFu : a * b; }

int iso_size(u32 *bytes, u32 *tracks, u32 *secs)
{
    u32 files = 0, music_blocks = 0;
    int t;
    *bytes = *tracks = *secs = 0;
    if (!ready()) return 0;
    for (t = s_first; s_toc && t <= s_last; t++) {
        if (music(t)) { (*tracks)++; music_blocks += track_len(t); }
        else files += s_start[t + 1] - s_start[t];
    }
    *bytes = times(s_vol, s_vol_blk);
    if (s_toc && times(files, BLK) < *bytes) *bytes = times(files, BLK);
    *secs = music_blocks / 75;
    return 1;
}

#ifdef FLOPOS_TEST
static int s_pretend_got = -2;
#endif

/* n blocks of music from lba into out, read in the background (the
 * drive's answer arrives a block a tick).  1 when it began. */
int iso_bg_music(u32 lba, int n, u8 *out)
{
    u8 p[12] = { 0xBE, 0x04, 0, 0, 0, 0, 0, 0, 0, 0x10, 0, 0 };   /* READ CD, as iso_music */
    if (n < 1 || n > 16 || s_dev < 0) return 0;
    p[2] = (u8)(lba >> 24); p[3] = (u8)(lba >> 16); p[4] = (u8)(lba >> 8); p[5] = (u8)lba;
    p[8] = (u8)n;
#ifdef FLOPOS_TEST
    if (s_pretend && lba >= s_pretend) { s_pretend_got = pretend_read(lba, n, out) * 2352; return 1; }
#endif
    return atapi_bg_start(s_dev, p, out, (u32)n * 2352);
}

/* n blocks of a file (2048 bytes each, up to 16) from lba into out, read
 * in the background as iso_bg_music.  1 when it began. */
int iso_bg_data(u32 lba, int n, u8 *out)
{
    u8 p[12] = { 0x28, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };      /* READ (10) */
    if (n < 1 || n > 16 || s_dev < 0) return 0;
    p[2] = (u8)(lba >> 24); p[3] = (u8)(lba >> 16); p[4] = (u8)(lba >> 8); p[5] = (u8)lba;
    p[8] = (u8)n;
    return atapi_bg_start(s_dev, p, out, (u32)n * BLK);
}

/* The drive plays n blocks from lba by itself (n 0: stops), in the
 * background too.  1 when the order went. */
int iso_bg_play(u32 lba, u32 n)
{
    static const u8 pause[12] = { 0x4B, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    u8 p[12] = { 0x47, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    u32 a = lba + 150, b = lba + n + 150;
    if (s_dev < 0) return 0;
    if (!n) return atapi_bg_start(s_dev, pause, 0, 0);
    p[3] = (u8)(a / 4500); p[4] = (u8)(a / 75 % 60); p[5] = (u8)(a % 75);
    p[6] = (u8)(b / 4500); p[7] = (u8)(b / 75 % 60); p[8] = (u8)(b % 75);
    audio_cd_line();
    return atapi_bg_start(s_dev, p, 0, 0);
}

/* How the last of those went: -2 still going; the bytes; or -1, *sense
 * the drive's reason (6: the disc was changed, which is then forgotten). */
int iso_bg_result(int *sense)
{
    int r;
#ifdef FLOPOS_TEST
    if (s_pretend_got != -2) { r = s_pretend_got; s_pretend_got = -2; *sense = 0; return r; }
#endif
    r = atapi_bg_result(sense);
    if (r == -1 && *sense == 6) forget();
    return r;
}

/* "CD:" or "cd:" in front: a path on the disc, and where it goes on. */
const char *iso_path(const char *p)
{
    if (p && (p[0] == 'C' || p[0] == 'c') && (p[1] == 'D' || p[1] == 'd') && p[2] == ':') return p + 3;
    return 0;
}
