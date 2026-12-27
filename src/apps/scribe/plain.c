/* ===========================================================================
 * plain.c -- a text file (.TXT, .NFO) as it is, not as Markdown.
 *
 * Every character is a cell, line ends are paragraphs, and nothing is
 * read as a mark.  Which characters the file holds (UTF-8, Windows' or
 * DOS's) is lib/textfile's guess, and it is written back in the same,
 * with the same line ends (CR LF or LF), its UTF-8 mark if it had one,
 * and no line end after the last line if it had none: a file opened and
 * saved comes out byte for byte as it was, but where it was changed.
 * A byte that is no character (a control, say) is kept as one, shown as '?'.
 * ===========================================================================
 */
#include "doc.h"
#include "textfile.h"
#pragma GCC optimize("Os")       /* small over fast: once a file, as it is opened or saved */

int plain_from(Doc *d, const u8 *in, int len, int dos, Plain *f)
{
    const u8 *p = in, *end = in + len;
    int lf = 0, crlf = 0, i, c, all = 1;
    f->bom = len >= 3 && in[0] == 0xEF && in[1] == 0xBB && in[2] == 0xBF;
    if (f->bom) p += 3;
    f->enc = f->bom ? TF_UTF8 : tf_guess(p, (u32)(end - p), dos);
    for (i = 0; i < len; i++) if (in[i] == '\n') { lf++; crlf += i && in[i - 1] == '\r'; }
    f->crlf = lf && crlf == lf;
    d->len = 0;
    while (p < end) {
        if (d->len >= DOC_MAX - 1) { all = 0; break; }   /* room kept for the last end */
        if (*p == '\r' && f->crlf && p + 1 < end && p[1] == '\n') { p++; continue; }
        p += tf_get(f->enc, p, end, &c);
        if (c < 32 && c != '\n' && c != '\t') c = TF_RAW + c;
        d->c[d->len].ch = (u16)c;
        d->c[d->len].at = ST_BODY;
        d->len++;
    }
    f->nonl = !d->len || d->c[d->len - 1].ch != '\n';
    if (f->nonl) { d->c[d->len].ch = '\n'; d->c[d->len].at = ST_BODY; d->len++; }
    return all;
}

int plain_to(const Doc *d, u8 *out, int cap, const Plain *f, int *lost)
{
    int i, n = 0, k, m;
    u8 b[4];
    *lost = 0;
    if (f->bom) { b[0] = 0xEF; b[1] = 0xBB; b[2] = 0xBF; m = 3; }
    else m = 0;
    for (i = -1; i < d->len; i++) {
        if (i >= 0) {
            int c = d->c[i].ch;
            if (c == '\n') {
                if (i == d->len - 1 && f->nonl) break;
                m = 0;
                if (f->crlf) b[m++] = '\r';
                b[m++] = '\n';
            } else if (c < 32) { b[0] = (u8)c; m = 1; }
            else if (!(m = tf_put(f->enc, c, b))) { b[0] = '?'; m = 1; (*lost)++; }
        }
        if (n + m > cap) return -1;
        for (k = 0; k < m; k++) out[n++] = b[k];
        m = 0;
    }
    return n;
}
