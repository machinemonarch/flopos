/* ===========================================================================
 * place.c -- where each book was left, and its bookmark, across boots.
 *
 * OWL.TXT on the floppy, 1 KB, made by the build and written in place
 * (the system lets an app write only a few of its own files, at the size
 * they are).  Plain text, the book read last first, a book a line:
 *
 *   A1B2C3D4 C6F10 3 1288 0 0
 *
 * the book (a sum of its file's name, and its size, both in hex), the
 * chapter and the offset in its text where it was left, and the
 * bookmark's chapter (from 1; 0 for none) and offset, and for a PDF,
 * when not 0, how it was shown (its zoom, and words or pages: owl.c's
 * view_kept), as a seventh number.  When the file is
 * full the book read longest ago is forgotten.  The keepers of the
 * floppy (keepfiles.sh, DECREASEMEHERE) carry it across upgrades.
 * ===========================================================================
 */
#include "owl.h"
#pragma GCC optimize("Os")       /* small over fast: a line a book, now and then */

#define OWL_FILE 1024
static u8 s_buf[OWL_FILE + 1];
static AppFile s_f;
static int s_ok = -1;

static int load(void)
{
    if (s_ok < 0) {
        s_ok = A->file_find("OWL.TXT", &s_f) && s_f.size == OWL_FILE &&
               A->file_read(&s_f, s_buf, OWL_FILE) == OWL_FILE;
        s_buf[OWL_FILE] = 0;
        if (!s_ok) memset(s_buf, 0, sizeof s_buf);
    }
    return s_ok;
}
int place_kept(void) { return load(); }

/* The book's mark: the sum of its name (in any case) and its size. */
static u32 mark(const char *name)
{
    const char *p, *last = name;
    u32 h = 2166136261u;
    for (p = name; *p; p++) if (*p == '/' || *p == ':') last = p + 1;
    for (p = last; *p; p++) h = (h ^ (u32)(*p >= 'a' && *p <= 'z' ? *p - 32 : *p)) * 16777619u;
    return h;
}

static const u8 *hex(const u8 *p, u32 *v)
{
    *v = 0;
    while (*p == ' ') p++;
    for (;; p++) {
        int c = *p | 32, d = *p >= '0' && *p <= '9' ? *p - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (d < 0) return p;
        *v = *v << 4 | (u32)d;
    }
}
static const u8 *dec(const u8 *p, u32 *v)
{
    *v = 0;
    while (*p == ' ') p++;
    for (; *p >= '0' && *p <= '9'; p++) *v = *v * 10 + (u32)(*p - '0');
    return p;
}

/* The line at p: its book, and the place, if it reads as one. */
static int parse(const u8 *p, u32 *who, u32 *size, Place *pl)
{
    u32 mc;
    p = hex(p, who); p = hex(p, size);
    p = dec(p, &pl->chap); p = dec(p, &pl->off); p = dec(p, &mc); p = dec(p, &pl->mark_off);
    pl->marked = mc != 0;
    pl->mark_chap = mc ? mc - 1 : 0;
    pl->view = 0;
    if (*p == ' ') p = dec(p, &pl->view);
    return *p == '\n';
}

int place_get(const char *name, u32 size, Place *pl)
{
    u32 who = mark(name), w, s, i = 0;
    memset(pl, 0, sizeof *pl);
    if (!load()) return 0;
    while (i < OWL_FILE && s_buf[i] >= ' ') {
        Place t;
        if (parse(s_buf + i, &w, &s, &t) && w == who && s == size) { *pl = t; return 1; }
        while (i < OWL_FILE && s_buf[i] && s_buf[i] != '\n') i++;
        i++;
    }
    return 0;
}

void place_put(const char *name, u32 size, const Place *pl)
{
    static u8 out[OWL_FILE + 64];
    u32 who = mark(name), n, i = 0;
    if (!load()) return;
    A->format((char *)out, sizeof out, pl->view ? "%x %x %u %u %u %u %u\n" : "%x %x %u %u %u %u\n", who, size,
              pl->chap, pl->off, pl->marked ? pl->mark_chap + 1 : 0, pl->marked ? pl->mark_off : 0, pl->view);
    n = (u32)slen((const char *)out);
    while (i < OWL_FILE && s_buf[i] >= ' ') {           /* the others after it, as many as fit */
        u32 e = i, w, s;
        Place t;
        while (e < OWL_FILE && s_buf[e] && s_buf[e] != '\n') e++;
        if (e >= OWL_FILE) break;
        if (parse(s_buf + i, &w, &s, &t) && !(w == who && s == size)) {
            if (n + (e + 1 - i) > OWL_FILE) break;
            memcpy(out + n, s_buf + i, e + 1 - i);
            n += e + 1 - i;
        }
        i = e + 1;
    }
    memset(out + n, 0, OWL_FILE - n);
    if (A->file_write(&s_f, out)) memcpy(s_buf, out, OWL_FILE);
}
