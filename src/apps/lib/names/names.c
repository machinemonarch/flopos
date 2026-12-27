/* ===========================================================================
 * names.c -- names a FAT disk can keep (names.h).
 *
 * A CD's names, and a web server's, can be what a FAT disk will not keep
 * (the system's name_read in fs.c refuses them).  Such a file is kept all
 * the same, under a name with those letters made "_".
 * ===========================================================================
 */
#pragma GCC optimize("Os")        /* small over fast: a name at a time */
#include "names.h"

static int up(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }
static int in_set(int c, const char *set) { for (; *set; set++) if (c == *set) return 1; return 0; }
static unsigned uni(int c) { return c >= 0x20 && c < 0x7F ? (unsigned)c : c >= 0x10000 ? 0 : a_unicode(c); }

const char *name_keep(char *out, const char *in, int folder)
{
    static int L[NAME_BYTES];
    static char t[] = "a name can't have ? in it";
    const char *p = in, *why = 0;
    int n = 0, i, c, d = -1, nb, k;
    while ((c = a_ch_next(&p)) != 0 && n < NAME_BYTES) {
        unsigned u = uni(c);
        if (!u || u < 0x20 || in_set((int)u, "\\/:*?\"<>|") || (folder && u == '.')) {
            if (!why) {
                if (folder && u == '.') why = "a folder's name has no dot";
                else if (u > 0x20 && u < 0x7F) { t[18] = (char)u; why = t; }
                else why = "some of its letters can't be written there";
            }
            c = '_';
        }
        L[n++] = c;
    }
    if (n > 255) {                               /* cut, its ending kept */
        for (i = 0; i < n; i++) if (L[i] == '.') d = i;
        if (d > 0 && n - d <= 16) { k = 255 - (n - d); for (i = 0; i < n - d; i++) L[k + i] = L[d + i]; }
        n = 255;
        if (!why) why = "a name has 255 letters at most";
    }
    if (!n) L[n++] = '_';
    if (L[0] == '.') { L[0] = '_'; if (!why) why = "a name can't start with a dot"; }
    if (L[n - 1] == '.' || L[n - 1] == ' ') { L[n - 1] = '_'; if (!why) why = "a name can't end in a dot or a space"; }
    for (nb = 0; nb < n && L[nb] != '.'; nb++) { }                /* Windows's devices: CON, COM1 ... */
    if ((nb == 3 || nb == 4) && n < 255) {
        static const char dev[][4] = { "CON", "PRN", "AUX", "NUL", "COM", "LPT" };
        for (i = 0; i < 6; i++) {
            if (up(L[0]) != dev[i][0] || up(L[1]) != dev[i][1] || up(L[2]) != dev[i][2]) continue;
            if (nb == (i < 4 ? 3 : 4) && (i < 4 || (L[3] >= '1' && L[3] <= '9'))) {
                for (k = n; k > nb; k--) L[k] = L[k - 1];
                L[nb] = '_'; n++;
                if (!why) why = "Windows keeps that name for its own";
            }
        }
    }
    for (i = k = 0; i < n; i++) k += a_ch_put(out + k, L[i]);
    out[k] = 0;
    return why;
}
