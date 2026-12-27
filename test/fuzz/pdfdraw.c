/* pdfdraw.c -- the PDF page renderer (src/apps/lib/pdfdraw) given damaged
 * PDF files: every page it opens must be drawn, or given up on, without a
 * step outside the memory it was handed (each block allocated exactly, so
 * a step past one is caught) or outside the page.
 *
 * The mode picks the work: bits 0-1 the view (fitting 200x150, fitting
 * 120x300, zoomed 3x with the view moved, a 1x1 page), bits 2-3 the
 * renderer's memory (1.5, 1.75, 2 or 3 MB), bit 4 lib/pdf's memory (2 or
 * 4 MB), bit 5 a stop asked for after a few calls. */
#include "pdfdraw.h"
#include <stdlib.h>
#include <string.h>

int inflate_zlib(const u8 *in, u32 n, u8 *out, u32 cap);

const char *fuzz_name = "pdfdraw";
const u32 fuzz_max = 256 * 1024;

typedef struct { const u8 *b; u32 n; } File;

static int rd(void *ctx, u32 off, u8 *buf, u32 n)
{
    File *f = ctx;
    if (off >= f->n) return 0;
    if (n > f->n - off) n = f->n - off;
    memcpy(buf, f->b + off, n);
    return (int)n;
}

static int letter(int ch, u8 cols[5])
{
    int i;
    for (i = 0; i < 5; i++) cols[i] = (u8)(ch * (i + 1));
    return ch > 32;
}

static int calls, stop_at;
static int progress(void *ctx, int pm)
{
    (void)ctx;
    if (pm < 0 || pm > 1000) abort();
    return stop_at && ++calls >= stop_at;
}

void fuzz_one(const u8 *data, u32 len, u32 mode)
{
    static const u32 dk[4] = { 1536, 1792, 2048, 3072 };
    static const int vw[4] = { 200, 120, 160, 1 }, vh[4] = { 150, 300, 120, 1 };
    u32 dsize = dk[(mode >> 2) & 3] << 10, psize = (mode & 16 ? 4u : 2u) << 20;
    int w = vw[mode & 3], h = vh[mode & 3], pages, k, y;
    u8 *in = malloc(len ? len : 1), *pix = malloc((size_t)(w + 8) * (h + 2));
    void *mem = malloc(psize), *dmem = malloc(dsize);
    PdfView v = { 0, 0, 0 };
    File f;
    PdfIo io;
    Pdf *p;
    PdfDrawer *d;
    int err;
    memcpy(in, data, len);
    f.b = in; f.n = len;
    io.read = rd; io.ctx = &f; io.size = len; io.inflate = inflate_zlib;
    if ((mode & 3) == 2) { v.zoom = 3 << 16; v.x = 150; v.y = 200; }
    stop_at = mode & 32 ? 3 : 0;
    p = pdf_open(&io, mem, psize, "", &err);
    d = p ? pdfdraw_init(dmem, dsize, letter) : 0;
    if (p && d) {
        pages = pdf_pages(p);
        if (pages > 4) pages = 4;
        for (k = 0; k < pages; k++) {
            /* a guard row and column round the view: drawing must stay inside it */
            memset(pix, 0x5A, (size_t)(w + 8) * (h + 2));
            calls = 0;
            pdfdraw_page(d, p, k, pix + (w + 8) + 4, w, h, w + 8, &v, progress, 0);
            for (y = 0; y < w + 8; y++) if (pix[y] != 0x5A || pix[(size_t)(h + 1) * (w + 8) + y] != 0x5A) abort();
            for (y = 1; y <= h; y++) {
                const u8 *row = pix + (size_t)y * (w + 8);
                if (row[0] != 0x5A || row[3] != 0x5A || row[w + 4] != 0x5A || row[w + 7] != 0x5A) abort();
            }
        }
    }
    free(dmem); free(mem); free(pix); free(in);
}
