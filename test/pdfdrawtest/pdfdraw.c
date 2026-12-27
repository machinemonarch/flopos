/* pdfdraw.c -- the PDF page renderer (src/apps/lib/pdfdraw) on this PC.
 *
 *   pdfdraw FILE OUT [-w W] [-h H] [-z ZOOM] [-x X] [-y Y] [-n PAGE] [-m MB] [-d MB] [-s STOP] [-t]
 *
 * Draws each page (or page PAGE, from 0) fitting W x H (800 x 600 unless
 * told; ZOOM pixels a point instead if given) and writes OUT-N.pgm, the
 * page alone, N from 1.  Prints a line a page: its size, what was drawn
 * roughly (pdfdraw_rough's bits) and the time.  -m: lib/pdf's memory,
 * -d: the renderer's (MB; owl's are 6.5 and 1.79).  -s STOP: the progress
 * callback says stop after STOP calls (to try stopping).  -t: each page's
 * text taken after it is drawn, as owl does ("words N": its paragraphs,
 * negative if it failed; "cut": too big, only its start read).  Letters for the standard fonts are
 * plain bars here (owl uses FLOPOS's own).
 */
#include "pdfdraw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int inflate_zlib(const u8 *in, u32 n, u8 *out, u32 cap);

static int rd(void *ctx, u32 off, u8 *buf, u32 n)
{
    FILE *f = ctx;
    if (fseek(f, off, SEEK_SET)) return 0;
    return (int)fread(buf, 1, n, f);
}

/* a stand-in for FLOPOS's letters: two bars and a middle that varies */
static int letter(int ch, u8 cols[5])
{
    int i;
    if (ch <= 32) return 0;
    for (i = 0; i < 5; i++) cols[i] = (u8)(i == 0 || i == 4 ? 0x7E : (ch >> i & 1 ? 0x48 : 0x12));
    return 1;
}

static int calls, stop_after = -1, words;
static char text[96 << 10];
static PdfPara para[2048];
static int progress(void *ctx, int pm) { (void)ctx; (void)pm; calls++; return stop_after >= 0 && calls >= stop_after; }

int main(int argc, char **argv)
{
    const char *file = 0, *out = 0;
    int w = 800, h = 600, only = -1, i, err, n;
    PdfView v = { 0, 0, 0 };
    PdfIo io;
    Pdf *p;
    PdfDrawer *d;
    FILE *f;
    u8 *pix;
    u32 msz = 8u << 20, dsz = 3u << 20;
    void *mem, *dmem;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-w") && i + 1 < argc) w = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-h") && i + 1 < argc) h = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-z") && i + 1 < argc) v.zoom = (s32)(atof(argv[++i]) * 65536);
        else if (!strcmp(argv[i], "-x") && i + 1 < argc) v.x = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-y") && i + 1 < argc) v.y = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-n") && i + 1 < argc) only = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-m") && i + 1 < argc) msz = (u32)(atof(argv[++i]) * 1048576);
        else if (!strcmp(argv[i], "-d") && i + 1 < argc) dsz = (u32)(atof(argv[++i]) * 1048576);
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) stop_after = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-t")) words = 1;
        else if (!file) file = argv[i];
        else out = argv[i];
    }
    if (!file || !out || !(f = fopen(file, "rb"))) { fprintf(stderr, "pdfdraw FILE OUT [options]\n"); return 2; }
    fseek(f, 0, SEEK_END);
    io.read = rd; io.ctx = f; io.size = (u32)ftell(f); io.inflate = inflate_zlib;
    mem = malloc(msz);
    dmem = malloc(dsz);
    p = pdf_open(&io, mem, msz, 0, &err);
    if (!p) { printf("cannot open: %s\n", pdf_why(err)); return 1; }
    d = pdfdraw_init(dmem, dsz, letter);
    if (!d) { printf("too little memory\n"); return 1; }
    pix = malloc((size_t)w * h);
    n = pdf_pages(p);
    for (i = 0; i < n; i++) {
        int pw, ph, r, y;
        s32 used;
        clock_t t0;
        double ms;
        char name[4096];
        FILE *o;
        if (only >= 0 && i != only) continue;
        if (!pdfdraw_size(p, i, v.zoom, w, h, &pw, &ph, &used)) { printf("page %d: none\n", i + 1); continue; }
        memset(pix, 128, (size_t)w * h);
        calls = 0;
        t0 = clock();
        r = pdfdraw_page(d, p, i, pix, w, h, w, &v, progress, 0);
        ms = (double)(clock() - t0) * 1000 / CLOCKS_PER_SEC;
        printf("page %d: %dx%d zoom %.4f result %d rough %d %.1f ms", i + 1, pw, ph, used / 65536.0, r, pdfdraw_rough(d), ms);
        if (words) {                     /* its words after it, as owl takes them */
            int k = pdf_page_text(p, i, text, sizeof text, para, 2048);
            printf(" words %d%s", k, pdf_cut(p) ? " cut" : "");
        }
        printf("\n");
        if (pw > w - v.x) pw = w - v.x;
        if (ph > h - v.y) ph = h - v.y;
        if (v.x || v.y) { pw = w; ph = h; }
        snprintf(name, sizeof name, "%s-%d.pgm", out, i + 1);
        if (!(o = fopen(name, "wb"))) return 1;
        fprintf(o, "P5\n%d %d\n255\n", pw, ph);
        for (y = 0; y < ph; y++) fwrite(pix + (size_t)y * w, 1, (size_t)pw, o);
        fclose(o);
    }
    free(pix); free(mem); free(dmem);
    fclose(f);
    return 0;
}
