/* pdf.c -- the PDF library (src/apps/lib/pdf), given damaged PDF files: it
 * must open them or refuse them, and never read or write past the memory
 * it was given or the file.  The memory is allocated exactly, so a step
 * past its end is caught.
 *
 * The mode picks the work: bits 0-1 what is read (each page's text, each
 * page's drawing operators with forms entered, every object and its
 * stream, or all three), bits 2-3 the memory (1, 2, 3 or 6 MB), bit 4 a
 * password ("secret") or none. */
#include "pdf.h"
#include <stdlib.h>
#include <string.h>

int inflate_zlib(const u8 *in, u32 n, u8 *out, u32 cap);

const char *fuzz_name = "pdf";
const u32 fuzz_max = 512 * 1024;

typedef struct { const u8 *b; u32 n; } File;

static int rd(void *ctx, u32 off, u8 *buf, u32 n)
{
    File *f = ctx;
    if (off >= f->n) return 0;
    if (n > f->n - off) n = f->n - off;
    memcpy(buf, f->b + off, n);
    return (int)n;
}

static char out[64 * 1024];
static PdfPara para[512];

void fuzz_one(const u8 *data, u32 len, u32 mode)
{
    static const u32 mb[4] = { 1, 2, 3, 6 };
    u32 size = mb[(mode >> 2) & 3] << 20, i, n;
    u8 *in = malloc(len ? len : 1);
    void *mem = malloc(size);
    File f;
    PdfIo io;
    Pdf *p;
    int err, pages, k;
    memcpy(in, data, len);
    f.b = in; f.n = len;
    io.read = rd; io.ctx = &f; io.size = len; io.inflate = inflate_zlib;
    p = pdf_open(&io, mem, size, mode & 16 ? "secret" : "", &err);
    if (p) {
        char t[200];
        pdf_title(p, t, sizeof t);
        pages = pdf_pages(p);
        if (pages > 6) pages = 6;
        for (k = 0; k < pages; k++) {
            if ((mode & 3) == 0 || (mode & 3) == 3) {
                int r = pdf_page_text(p, k, out, sizeof out, para, (int)(sizeof para / sizeof para[0])), j;
                for (j = 0; j < r; j++)
                    if (para[j].off + para[j].len > pdf_text_len(p) || pdf_text_len(p) > sizeof out) abort();
            }
            if ((mode & 3) == 1 || (mode & 3) == 3) {
                PdfDraw d;
                PdfOp op;
                int steps = 0;
                if (pdf_draw_begin(p, k, &d, PDF_ENTER_FORMS))
                    while (pdf_draw_next(&d, &op) > 0 && ++steps < 20000) {
                        u32 l; int which; const char *sub, *left;
                        if (op.font) pdf_font_file(p, op.font, &l, &which, &sub);
                        if (op.res && op.op[0] == 'D' && op.op[1] == 'o') {
                            PdfImage im;
                            if (pdf_image(p, op.res, &im)) pdf_stream(p, op.res, &l, &left);
                        }
                    }
            }
        }
        if ((mode & 3) >= 2)
            for (n = 1; n < 300; n++) {
                PdfObj *o = pdf_load(p, n);
                u32 l; const char *left;
                const u8 *s;
                if (!o || o->type != PDF_STREAM) continue;
                s = pdf_stream(p, o, &l, &left);
                for (i = 0; s && i < l; i += 4096) (void)*(volatile const u8 *)(s + i);
                if (s && l) (void)*(volatile const u8 *)(s + l - 1);
            }
    }
    free(mem); free(in);
}

