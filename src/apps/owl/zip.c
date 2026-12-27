/* ===========================================================================
 * zip.c -- the pieces of a zip file (an EPUB is one), from PKWARE's
 * APPNOTE: the table of contents at the end (the central directory, found
 * from its last record), and each piece's bytes, stored or deflated.
 * Deflate is the system's own unpacker (A->inflate).
 *
 * A book that fits in g_file is read whole.  A bigger one (any size a
 * drive holds: FAT32's largest is 4 GB less a byte) is read where it is
 * wanted: its end, to find the table of contents, which is kept at
 * g_file's start (g_file_len is then its length), and each piece when it
 * is asked for, at g_file's end (zip_top), the last one kept there.
 *
 * Every count, length and offset is held against the file before it is
 * used; a piece that would reach outside it, or one locked, split over
 * disks or in ZIP64's large form, is refused with a sentence that says so.
 * ===========================================================================
 */
#include "owl.h"
#pragma GCC optimize("Os")       /* small over fast: read once a book */

#define ZIP_MAX 8192                     /* pieces looked at; a book has a few hundred */
#define TAIL (22u + 65535u)              /* the last record and the longest comment */

static const u8 *s_f;                    /* the whole file, or 0: from s_path */
static const char *s_path;
static u32 s_len;
static const u8 *s_cd;                   /* the table of contents           */
static u32 s_at[ZIP_MAX];                /* each piece's record in it       */
static int s_n;
static int s_slot = -1;                  /* the piece at g_file's end, s_got bytes of it */
static u32 s_low = BOOK_MAX, s_got;
static u8 s_sec[2048];
const char *zip_why = "";

static u32 g16(const u8 *p) { return (u32)p[0] | (u32)p[1] << 8; }
static u32 g32(const u8 *p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }

u32 zip_top(void) { return s_low; }

/* n bytes of the file from off: from memory, or from the drive (whole
 * 2 KB pieces straight in, the ends through s_sec).  1 if they came. */
static int rd(u32 off, u8 *to, u32 n)
{
    if (off > s_len || n > s_len - off) { zip_why = "A piece points outside the file."; return 0; }
    if (s_f) { memcpy(to, s_f + off, n); return 1; }
    while (n) {
        u32 k = off & 2047u, m;
        if (k || n < 2048) {
            m = 2048 - k < n ? 2048 - k : n;
            if (A->inv_read_at(s_path, off - k, s_sec, 2048) < (int)(k + m)) break;
            memcpy(to, s_sec + k, m);
        } else {
            m = n & ~2047u;
            if (m > (256u << 10)) m = 256u << 10;
            if (A->inv_read_at(s_path, off, to, m) != (int)m) break;
        }
        off += m; to += m; n -= m;
    }
    if (!n) return 1;
    zip_why = *A->inv_why() ? A->inv_why() : "The drive would not read it.";
    return 0;
}

static int table(void)
{
    u32 e, total, cd_size, cd_off, at, tail = s_len < TAIL ? s_len : TAIL, base = s_len - tail;
    const u8 *t;
    int i;
    s_n = 0; s_slot = -1; s_low = BOOK_MAX;
    if (s_len < 22) { zip_why = "It is too short to be a zip file."; return -1; }
    /* The last record: 22 bytes and a comment of up to 64 KB after it. */
    t = s_f ? s_f + base : g_file + BOOK_MAX - TAIL;
    if (!s_f && !rd(base, g_file + BOOK_MAX - TAIL, tail)) return -1;
    for (e = tail - 22; ; e--) {
        if (t[e] == 'P' && t[e + 1] == 'K' && t[e + 2] == 5 && t[e + 3] == 6 && e + 22 + g16(t + e + 20) <= tail) break;
        if (!e) { zip_why = "It is not a zip file, or its end is missing."; return -1; }
    }
    total = g16(t + e + 10); cd_size = g32(t + e + 12); cd_off = g32(t + e + 16);
    if (g16(t + e + 4) || g16(t + e + 6) || g16(t + e + 8) != total) { zip_why = "It is split over several disks."; return -1; }
    if (total == 0xFFFF || cd_off == 0xFFFFFFFFu || cd_size == 0xFFFFFFFFu) {
        zip_why = "It is packed in the large form (ZIP64), which owl does not read."; return -1;
    }
    e += base;
    if (cd_off > e || cd_size > e - cd_off) { zip_why = "Its table of contents points outside it."; return -1; }
    if (s_f) s_cd = s_f + cd_off;
    else {
        if (cd_size > BOOK_MAX / 2) { zip_why = "Its table of contents is too long for owl."; return -1; }
        if (!rd(cd_off, g_file, cd_size)) return -1;
        s_cd = g_file; g_file_len = cd_size;
    }
    for (at = 0, i = 0; i < (int)total && i < ZIP_MAX; i++) {
        u32 room = cd_size - at;
        if (room < 46 || g32(s_cd + at) != 0x02014B50u ||
            46 + g16(s_cd + at + 28) + g16(s_cd + at + 30) + g16(s_cd + at + 32) > room) { zip_why = "Its table of contents is broken."; return -1; }
        s_at[s_n++] = at;
        at += 46 + g16(s_cd + at + 28) + g16(s_cd + at + 30) + g16(s_cd + at + 32);
    }
    return s_n;
}

int zip_open(const u8 *f, u32 len) { s_f = f; s_len = len; return table(); }
int zip_open_file(const char *path, u32 size) { s_f = 0; s_path = path; s_len = size; g_file_len = 0; return table(); }

int zip_count(void) { return s_n; }

/* A piece's name and sizes, from the table alone. */
int zip_entry(int i, ZipEnt *z)
{
    const u8 *c;
    if (i < 0 || i >= s_n) return 0;
    c = s_cd + s_at[i];
    z->name = c + 46; z->nlen = g16(c + 28);
    z->method = g16(c + 10) | (g16(c + 8) & 1 ? 0x10000 : 0);   /* locked: a method no one reads */
    z->csize = g32(c + 20); z->usize = g32(c + 24);
    return 1;
}

/* Where a piece's bytes start, from its own header; 0 if they are not
 * all in the file, or it is locked (zip_why). */
static u32 where(int i, ZipEnt *z)
{
    u8 h[30];
    u32 lo, data;
    if (!zip_entry(i, z)) { zip_why = "There is no such piece."; return 0; }
    if (z->method & 0x10000) { zip_why = "It is locked with a password."; return 0; }
    lo = g32(s_cd + s_at[i] + 42);
    if (!rd(lo, h, 30)) return 0;
    data = lo + 30 + g16(h + 26) + g16(h + 28);
    if (g32(h) != 0x04034B50u || data > s_len || z->csize > s_len - data) { zip_why = "Its piece points outside the file."; return 0; }
    return data;
}

/* A piece's bytes as they lie, packed or not, at most `want` of them
 * (z->csize then says how many): in the file, or read to g_file's end,
 * below which zip_top then is.  0 if they cannot be had (zip_why). */
const u8 *zip_at(int i, ZipEnt *z, u32 want)
{
    u32 data = where(i, z), n, at;
    if (!data) return 0;
    if (s_f) return s_f + data;
    n = z->csize < want ? z->csize : want;
    if (i == s_slot && s_got >= n) { z->csize = s_got; return g_file + s_low; }
    at = (BOOK_MAX - n) & ~15u;
    if (n > BOOK_MAX - g_file_len || at < g_file_len) { zip_why = "It is too big to unpack here."; return 0; }
    s_slot = -1; s_low = at;
    if (!rd(data, g_file + at, n)) return 0;
    s_slot = i; s_got = z->csize = n;
    return g_file + at;
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

int zip_find(const char *name)
{
    int i, pass, n = slen(name);
    for (pass = 0; pass < 2; pass++)
        for (i = 0; i < s_n; i++) {
            const u8 *c = s_cd + s_at[i];
            int k;
            if ((int)g16(c + 28) != n) continue;
            for (k = 0; k < n; k++)
                if (pass ? lower(c[46 + k]) != lower((u8)name[k]) : c[46 + k] != (u8)name[k]) break;
            if (k == n) return i;
        }
    return -1;
}

int zip_read(int i, u8 *out, u32 cap)
{
    ZipEnt z;
    const u8 *d;
    int got;
    if (!zip_entry(i, &z)) { zip_why = "There is no such piece."; return -1; }
    if (z.usize > cap) { zip_why = "It is too big to unpack here."; return -1; }
    if (z.method != 0 && z.method != 8) { zip_why = z.method & 0x10000 ? "It is locked with a password." : "It is packed in a way owl does not read."; return -1; }
    if (z.method == 0 && z.csize != z.usize) { zip_why = "Its sizes disagree."; return -1; }
    if (!s_f && z.method == 0) {         /* from the drive straight where it goes */
        u32 data = where(i, &z);
        return data && rd(data, out, z.usize) ? (int)z.usize : -1;
    }
    if (!s_f && out < g_file + BOOK_MAX && out + cap > g_file + ((BOOK_MAX - z.csize) & ~15u)) {
        zip_why = "It is too big to unpack here."; return -1;  /* its packed bytes would land on it */
    }
    if (!(d = zip_at(i, &z, ~0u))) return -1;
    if (z.method == 0) { memcpy(out, d, z.usize); return (int)z.usize; }
    got = A->inflate(d, z.csize, out, z.usize);
    if (got < 0 || (u32)got != z.usize) { zip_why = "It is broken: it does not unpack."; return -1; }
    return got;
}
