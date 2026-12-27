/* speed.c -- the PDF renderer as an app builds it, run on this PC, for
 * test/pdfdrawtest/pdfdrawspeed.py to count (test/audiotest/inscount.c).
 *
 * Built with the app's own flags (32 bits, no x87, no C library) and the
 * kernel's inflate (as owl gets it through the app table): it starts
 * itself and reads the PDF with Linux's system calls, so what is counted
 * is what the laptop would run.
 *
 *     speed cold FILE PAGE    the page drawn fitting 800x600, the renderer
 *                             fresh (its fonts read, every glyph drawn)
 *     speed warm FILE PAGE    the same page drawn again (fonts kept,
 *                             glyphs from the cache)
 * The work counted is in bench_page(); bench_prime() comes first. */
#include "pdfdraw.h"

static int sys3(int n, int a, int b, int c)
{
    int r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "b"(a), "c"(b), "d"(c) : "memory");
    return r;
}
#define SYS_EXIT 1
#define SYS_READ 3
#define SYS_OPEN 5

void *memcpy(void *d, const void *s, unsigned n) { u8 *a = d; const u8 *b = s; while (n--) *a++ = *b++; return d; }
void *memset(void *d, int v, unsigned n) { u8 *a = d; while (n--) *a++ = (u8)v; return d; }
void *memmove(void *d, const void *s, unsigned n)
{
    u8 *a = d; const u8 *b = s;
    if (a < b) while (n--) *a++ = *b++; else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}
unsigned long __stack_chk_guard = 0x5a17c0deu;
void __stack_chk_fail(void) { sys3(SYS_EXIT, 3, 0, 0); for (;;) ; }

int inflate_zlib(const u8 *in, u32 n, u8 *out, u32 cap);

#define W 800
#define H 600
static u8 s_file[4 << 20], s_pdf[8 << 20], s_draw[3 << 20], s_page[W * H];
static u32 s_len;
static Pdf *P;
static PdfDrawer *D;
static int s_pageno;

static int rd(void *ctx, u32 off, u8 *buf, u32 n)
{
    u32 i;
    (void)ctx;
    if (off >= s_len) return 0;
    if (n > s_len - off) n = s_len - off;
    for (i = 0; i < n; i++) buf[i] = s_file[off + i];
    return (int)n;
}

static int letter(int ch, u8 cols[5]) { int i; for (i = 0; i < 5; i++) cols[i] = (u8)(0x7E >> (ch & 1)); return ch > 32; }

__attribute__((noinline)) void bench_prime(void) { pdfdraw_page(D, P, s_pageno, s_page, W, H, W, 0, 0, 0); }
__attribute__((noinline)) void bench_page(void) { pdfdraw_page(D, P, s_pageno, s_page, W, H, W, 0, 0, 0); }

static int same(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }

static int run(int argc, char **argv)
{
    int fd, n, err;
    PdfIo io;
    if (argc < 4) return 2;
    if ((fd = sys3(SYS_OPEN, (int)argv[2], 0, 0)) < 0) return 2;
    while ((n = sys3(SYS_READ, fd, (int)(s_file + s_len), (int)(sizeof s_file - s_len))) > 0) s_len += (u32)n;
    for (s_pageno = 0, n = 0; argv[3][n]; n++) s_pageno = s_pageno * 10 + argv[3][n] - '0';
    io.read = rd; io.ctx = 0; io.size = s_len; io.inflate = inflate_zlib;
    if (!(P = pdf_open(&io, s_pdf, sizeof s_pdf, 0, &err))) return 4;
    if (!(D = pdfdraw_init(s_draw, sizeof s_draw, letter))) return 5;
    if (same(argv[1], "warm")) bench_prime();
    bench_page();
    return 0;
}

__attribute__((used)) void start(int *sp) { sys3(SYS_EXIT, run(sp[0], (char **)(sp + 1)), 0, 0); }
u8 speed_stack[262144] __attribute__((aligned(4096)));
__asm__(".globl _start\n_start:\n\tmov %esp, %eax\n\tmov $speed_stack+262144-16, %esp\n\tpush %eax\n\tcall start\n");
