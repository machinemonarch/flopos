/* ===========================================================================
 * pdf.c -- a PDF as text: each page a chapter, its paragraphs in reading
 * order from lib/pdf (pdf.h there), headings as headings, laid out to the
 * window like a book's.
 *
 * The file is never read whole, so a book of any size opens (FAT32's
 * largest, 4 GB less a byte, too): the library asks for the bytes it
 * needs, and they come from the drive 32 KB at a time, the pieces read
 * last kept at g_raw's end.  The library keeps its objects in g_file and
 * the rest of g_raw, which a PDF does not need otherwise (6.5 MB: a page's
 * largest pictures unpacked).  A page with no words but a picture says
 * so; its real page is pages.c's.
 * ===========================================================================
 */
#include "owl.h"
#include "pdf.h"

static Pdf *s_p;
static const char *s_file;
static u32 s_len;
static int s_bad;                        /* the drive would not read        */
#define PIECE  (32u << 10)
#define PIECES 16
#define s_pieces (g_raw + RAW_MAX - PIECES * PIECE)
static u32 s_at[PIECES], s_got[PIECES], s_use[PIECES], s_tick;   /* s_at: which piece, + 1; 0 none */
static char s_out[96 << 10];             /* a page's text, UTF-8             */
static PdfPara s_para[2048];

struct Pdf *pdf_handle(void) { return s_p; }

int pdf_is(const u8 *f, u32 len)
{
    u32 i;                               /* "%PDF-" in the first KB, as readers allow */
    for (i = 0; i + 5 <= len && i < 1024; i++)
        if (f[i] == '%' && f[i + 1] == 'P' && f[i + 2] == 'D' && f[i + 3] == 'F' && f[i + 4] == '-') return 1;
    return 0;
}

static int reader(void *ctx, u32 off, u8 *buf, u32 n)
{
    u32 got = 0;
    (void)ctx;
    while (n && off < s_len) {
        u32 k = off / PIECE + 1, at = off % PIECE, i, old = 0, have;
        for (i = 0; i < PIECES && s_at[i] != k; i++) if (s_use[i] < s_use[old]) old = i;
        if (i == PIECES) {
            int r = A->inv_read_at(s_file, (k - 1) * PIECE, s_pieces + old * PIECE, PIECE);
            if (r <= 0) { s_bad = 1; s_at[old] = 0; break; }
            i = old;
            s_at[i] = k; s_got[i] = (u32)r;
        }
        s_use[i] = ++s_tick;
        if (at >= s_got[i]) break;
        have = s_got[i] - at < n ? s_got[i] - at : n;
        memcpy(buf + got, s_pieces + i * PIECE + at, have);
        got += have; off += have; n -= have;
    }
    return (int)got;
}

/* The library asks for zlib streams; the system's unpacker takes the
 * deflate inside (the sum at the end is not checked). */
static int unzlib(const u8 *in, u32 n, u8 *out, u32 cap)
{
    if (n < 2 || (in[0] & 15) != 8 || ((in[0] << 8) | in[1]) % 31 || (in[1] & 32)) return -1;
    return A->inflate(in + 2, n - 2, out, cap);
}

/* Why it failed: the drive's word when it would not read, else the library's. */
static const char *why(int err)
{
    return s_bad && *A->inv_why() ? A->inv_why() : pdf_why(err);
}

int pdf_open_text(const char *path, u32 size)
{
    static PdfIo io;
    int err = 0, n;
    s_file = path; s_len = size; s_bad = 0;
    memset(s_at, 0, sizeof s_at);
    io.read = reader; io.ctx = 0; io.size = size; io.inflate = unzlib;
    s_p = pdf_open(&io, g_file, BOOK_MAX + RAW_MAX - PIECES * PIECE, 0, &err);
    if (!s_p) {
        epub_why = err == PDF_EPASSWORD ? "It is locked with a password, and owl does not ask for passwords yet."
                                        : why(err);
        return -1;
    }
    n = pdf_pages(s_p);
    if (n <= 0) { epub_why = "It has no pages."; return -1; }
    g_title[0] = 0;
    g_text_cap = PDF_TEXT;               /* the rest of g_text is the real pages' */
    g_nchap = n;                         /* pages are the chapters; g_chap is not used for them */
    return n;
}

/* No words: a picture, if the page draws one. */
static int has_picture(int page)
{
    PdfDraw d;
    PdfOp op;
    PdfImage im;
    int r, k = 0;
    if (!pdf_draw_begin(s_p, page, &d, PDF_ENTER_FORMS)) return 0;
    while ((r = pdf_draw_next(&d, &op)) > 0 && k++ < 20000) {
        if (op.op[0] == 'B' && op.op[1] == 'I' && !op.op[2]) return 1;
        if (op.op[0] == 'D' && op.op[1] == 'o' && !op.op[2] && op.res && pdf_image(s_p, op.res, &im)) return 1;
    }
    return 0;
}

int pdf_chapter(int c)
{
    int k, i;
    text_begin();
    s_bad = 0;
    k = pdf_page_text(s_p, c, s_out, sizeof s_out, s_para, (int)(sizeof s_para / sizeof s_para[0]));
    if (k < 0) {
        char m[160];
        epub_why = why(-k);
        A->format(m, sizeof m, "(This page could not be read. %s)", epub_why);
        text_end(m);
        return 0;
    }
    for (i = 0; i < k; i++) {
        if (s_para[i].off >= sizeof s_out || s_para[i].len > sizeof s_out - s_para[i].off) break;
        text_para(s_out + s_para[i].off, s_para[i].len, s_para[i].heading);
    }
    text_end(k ? (pdf_cut(s_p) ? "(The rest of this page is left out: not enough memory.)" : 0)
               : has_picture(c) ? "This page is a picture. Press T to see it."
                                : "(This page has no text.)");
    return 1;
}
