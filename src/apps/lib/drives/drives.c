/* ===========================================================================
 * drives.c -- the drives' names, and a copy's line (drives.h).
 * ===========================================================================
 */
#pragma GCC optimize("Os")        /* small over fast: a line at a time */
#include "drives.h"

const char *drive_word(int d, int hard) { return d == 2 ? "CD" : d == hard ? "FDD" : "HDD"; }

void name_cut(char *out, const char *name, int room)
{
    const char *p = name;
    int c, k = 0, n = 0;
    for (; (c = a_ch_next(&p)) != 0 && k < 1024 - 6; n++) {
        if (n == room - 1 && *p) { out[k++] = '~'; break; }
        k += a_ch_put(out + k, c);
    }
    out[k] = 0;
}

static int letters(const char *t) { int n = 0; while (a_ch_next(&t)) n++; return n; }

void progress_text(char *out, int cap, const char *verb, const char *path, const char *tail, int width)
{
    static char nm[1024];
    const char *p, *last = path;
    int room, k = 0, i;
    for (p = path; *p; p++) if (*p == '/') last = p + 1;
    room = width - letters(verb) - 1 - letters(tail);
    name_cut(nm, last, room < 12 ? 12 : room);
    for (i = 0; verb[i] && k < cap - 1; i++) out[k++] = verb[i];
    if (k < cap - 1) out[k++] = ' ';
    for (i = 0; nm[i] && k < cap - 1; i++) out[k++] = nm[i];
    for (i = 0; tail[i] && k < cap - 1; i++) out[k++] = tail[i];
    out[k] = 0;
}
