/* pdftest.c -- the PDF library (src/apps/lib/pdf) on this PC.
 *
 *   pdftest FILE [-p PASSWORD] [-m MB] [-n PAGE]   each page's paragraphs (MB: 6.5 is owl's)
 *   pdftest -d FILE                                 each page's operators counted
 *   pdftest -t FILE                                 how long each page's text takes
 *   pdftest -o NUM FILE                             object NUM written out
 *
 * Paragraphs are printed one to a line, headings with "#" (or "##") in
 * front; a page starts with "== page N".  The file is read through the
 * library's callback in pieces, as owl reads it from the floppy.
 */
#include "pdf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int inflate_zlib(const u8 *in, u32 n, u8 *out, u32 cap);

static unsigned long reads, bytes;

static int rd(void *ctx, u32 off, u8 *buf, u32 n)
{
    FILE *f = ctx;
    reads++; bytes += n;
    if (fseek(f, off, SEEK_SET)) return 0;
    return (int)fread(buf, 1, n, f);
}

static void show(Pdf *p, PdfObj *o, int depth)
{
    u32 i;
    if (!o) { printf("(none)"); return; }
    switch (o->type) {
    case PDF_NULL: printf("null"); break;
    case PDF_BOOL: printf(o->v.i ? "true" : "false"); break;
    case PDF_INT: printf("%d", o->v.i); break;
    case PDF_REAL: printf("%.4f", o->v.fx / 65536.0); break;
    case PDF_NAME: printf("/%s", o->v.name); break;
    case PDF_STRING:
        printf("(");
        for (i = 0; i < o->n && i < 80; i++)
            printf(o->v.str[i] >= 32 && o->v.str[i] < 127 ? "%c" : "\\%03o", o->v.str[i]);
        printf(o->n > 80 ? "...)" : ")");
        break;
    case PDF_ARRAY:
        printf("[");
        for (i = 0; i < o->n && i < 300; i++) { if (i) printf(" "); show(p, &o->v.a[i], depth + 1); }
        printf(o->n > 300 ? " ...]" : "]");
        break;
    case PDF_DICT:
        printf("<<");
        for (i = 0; i < o->n; i++) {
            printf("\n%*s", depth * 2 + 2, "");
            show(p, &o->v.a[2 * i], depth + 1);
            printf(" ");
            show(p, &o->v.a[2 * i + 1], depth + 1);
        }
        printf(" >>");
        break;
    case PDF_REF: printf("%u %u R", o->n, o->gen); break;
    case PDF_STREAM: {
        u32 len; const char *left;
        const u8 *b = pdf_stream(p, o, &len, &left);
        show(p, o->v.a, depth);
        printf("\nstream, %u bytes unpacked%s%s\n", len, left ? ", left packed: " : "", left ? left : "");
        if (b && !left) fwrite(b, 1, len > 1500 ? 1500 : len, stdout);
        break;
    }
    default: printf("?%d", o->type);
    }
}

int main(int argc, char **argv)
{
    const char *file = 0, *pw = 0;
    int mode = 0, only = -1, i, err, n, objnum = -1;
    PdfIo io;
    Pdf *p;
    FILE *f;
    void *mem;
    u32 msz = 10u << 20;
    static char out[1 << 20];
    static PdfPara para[4096];
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-p") && i + 1 < argc) pw = argv[++i];
        else if (!strcmp(argv[i], "-m") && i + 1 < argc) msz = (u32)(atof(argv[++i]) * 1048576);
        else if (!strcmp(argv[i], "-n") && i + 1 < argc) only = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-o") && i + 1 < argc) objnum = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-d")) mode = 1;
        else if (!strcmp(argv[i], "-t")) mode = 2;
        else file = argv[i];
    }
    if (!file || !(f = fopen(file, "rb"))) { fprintf(stderr, "pdftest: no file\n"); return 2; }
    fseek(f, 0, SEEK_END);
    io.read = rd; io.ctx = f; io.size = (u32)ftell(f); io.inflate = inflate_zlib;
    mem = malloc(msz);
    p = pdf_open(&io, mem, msz, pw, &err);
    if (!p) { printf("cannot open: %s\n", pdf_why(err)); free(mem); fclose(f); return 1; }
    if (objnum >= 0) { show(p, pdf_load(p, (u32)objnum), 0); printf("\n"); n = 0; }
    else n = pdf_pages(p);
    {
        char t[256];
        pdf_title(p, t, sizeof t);
        printf("pages %d%s%s%s\n", n, pdf_repaired(p) ? " repaired" : "", t[0] ? " title " : "", t);
    }
    for (i = 0; i < n; i++) {
        if (only >= 0 && i != only) continue;
        if (mode == 1) {
            PdfDraw d;
            PdfOp op;
            int ops = 0, fonts = 0, images = 0, inl = 0, files = 0, r;
            if (!pdf_draw_begin(p, i, &d, PDF_ENTER_FORMS)) { printf("== page %d: no page\n", i + 1); continue; }
            while ((r = pdf_draw_next(&d, &op)) > 0) {
                ops++;
                if (op.font) {
                    u32 len; int which; const char *sub;
                    fonts++;
                    if (pdf_font_file(p, op.font, &len, &which, &sub) && len) files++;
                }
                if (op.res && !strcmp(op.op, "Do")) {
                    PdfImage im;
                    if (pdf_image(p, op.res, &im)) {
                        u32 len; const char *left;
                        if (pdf_stream(p, op.res, &len, &left)) images++;
                    }
                }
                if (!strcmp(op.op, "BI")) inl++;
            }
            printf("== page %d: %d ops, %d Tf (%d with font files), %d images, %d inline%s\n", i + 1, ops, fonts, files,
                   images, inl, r < 0 ? ", cut short" : "");
            continue;
        }
        {
            clock_t t0 = clock();
            int k = pdf_page_text(p, i, out, sizeof out, para, 4096), j;
            double ms = (double)(clock() - t0) * 1000 / CLOCKS_PER_SEC;
            if (mode == 2) { printf("== page %d: %d paragraphs, %u bytes, %.2f ms\n", i + 1, k, pdf_text_len(p), ms); continue; }
            printf("== page %d\n", i + 1);
            if (k < 0) { printf("(failed: %s)\n", pdf_why(-k)); continue; }
            for (j = 0; j < k; j++)
                printf("%s%.*s\n", para[j].heading == 2 ? "## " : para[j].heading ? "# " : "", (int)para[j].len, out + para[j].off);
        }
    }
    fprintf(stderr, "reads %lu, %lu bytes, file %u bytes\n", reads, bytes, io.size);
    free(mem);
    fclose(f);
    return 0;
}
