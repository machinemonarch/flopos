/* ===========================================================================
 * pdf.h -- reading PDF files, for owl.
 *
 * Written from the PDF 1.7 specification (ISO 32000-1).  The file is never
 * loaded whole: the app hands over a routine that reads (offset, length),
 * and the library keeps a few 4 KB blocks of it.  All memory is one block
 * the app gives to pdf_open; nothing else is taken.
 *
 *   Pdf *p = pdf_open(&io, mem, 8 << 20, 0, &err);   0: why in pdf_why(err)
 *   n = pdf_pages(p);
 *   k = pdf_page_text(p, i, out, cap, para, maxpara);  paragraphs, in UTF-8
 *
 * Two layers sit on the objects: the page's text, joined into words, lines
 * and paragraphs in reading order (pdf_page_text), and an iterator over a
 * page's drawing operators with their resources looked up (pdf_draw_*),
 * for a renderer.
 *
 * Numbers are fixed point, 16.16 (PDF_FX(1) is one), so no floating point
 * is needed.  Pointers the library hands out (objects, streams, operands)
 * stay good until the next pdf_page_text, pdf_page or pdf_draw_begin;
 * those may sweep the object cache to make room.
 * ===========================================================================
 */
#ifndef PDF_H
#define PDF_H
#include "app.h"

#define PDF_FX(n) ((s32)((n) * 65536))

/* ---- objects ------------------------------------------------------------ */
enum { PDF_NULL, PDF_BOOL, PDF_INT, PDF_REAL, PDF_NAME, PDF_STRING, PDF_ARRAY,
       PDF_DICT, PDF_REF, PDF_STREAM, PDF_OP };

typedef struct PdfObj PdfObj;
struct PdfObj {
    u8  type;            /* PDF_*                                            */
    u8  flags;           /* PDF_STRING: 1 if written in hex                  */
    u16 gen;             /* PDF_REF, PDF_STREAM: generation                  */
    u32 n;               /* NAME, STRING: length; ARRAY: items; DICT: pairs;
                            REF, STREAM: object number                       */
    union {
        s32 i;           /* BOOL, INT                                        */
        s32 fx;          /* REAL, 16.16                                      */
        const char *name;/* NAME (zero-ended, #xx undone), OP (the operator) */
        u8 *str;         /* STRING (zero-ended too)                          */
        PdfObj *a;       /* ARRAY: n items; DICT: key, value, key, value...;
                            STREAM: its dictionary (a PDF_DICT)             */
    } v;
    u32 x;               /* STREAM: where its bytes start in the file; INT:
                            the number whole up to 4 GB less a byte (v.i
                            stops at 2 GB), 0 if negative: an offset;
                            REAL: its whole part (gen the fraction, flags
                            1 if negative), for numbers past 32767      */
};

/* ---- the file ------------------------------------------------------------ */
typedef struct {
    /* Read n bytes at off into buf: how many came (fewer only at the end). */
    int  (*read)(void *ctx, u32 off, u8 *buf, u32 n);
    void *ctx;
    u32  size;                     /* the file's length                      */
    /* A zlib stream (RFC 1950) unpacked: bytes made, or -1 (the kernel's
     * inflate_zlib). */
    int  (*inflate)(const u8 *in, u32 n, u8 *out, u32 cap);
} PdfIo;

enum { PDF_OK, PDF_ENOTPDF, PDF_EDAMAGED, PDF_EPASSWORD, PDF_ECRYPT,
       PDF_EMEMORY, PDF_ERANGE, PDF_EEMPTY };

typedef struct Pdf Pdf;

/* Opens the file: the memory (at least 256 KB; more is a bigger cache) is
 * the library's until the app is done with it.  password: 0 or "" for the
 * usual empty one; a user or owner password otherwise.  On failure 0, and
 * *err says why (PDF_EPASSWORD: it needs a password). */
Pdf *pdf_open(const PdfIo *io, void *mem, u32 size, const char *password, int *err);
const char *pdf_why(int err);           /* a sentence to show                 */
int  pdf_pages(Pdf *p);
int  pdf_page_of(Pdf *p, u32 num);      /* the page that is object num, from 0; -1 */
int  pdf_title(Pdf *p, char *out, u32 cap);   /* /Info /Title as UTF-8: length */
int  pdf_repaired(Pdf *p);              /* 1 if its index was rebuilt by scanning */

/* ---- looking at objects -------------------------------------------------- */
PdfObj *pdf_resolve(Pdf *p, PdfObj *o);                 /* a reference followed */
PdfObj *pdf_get(Pdf *p, PdfObj *dict, const char *key); /* resolved, or 0       */
PdfObj *pdf_at(Pdf *p, PdfObj *arr, u32 i);             /* resolved, or 0       */
PdfObj *pdf_trailer(Pdf *p);
PdfObj *pdf_load(Pdf *p, u32 num);                      /* object num, or 0     */
int  pdf_isname(const PdfObj *o, const char *name);
s32  pdf_fx(const PdfObj *o);          /* a number as 16.16 (0 if not one)    */
s32  pdf_int(const PdfObj *o);         /* a number, whole                       */

/* A stream's bytes, its filters undone (and decrypted): the bytes, *len.
 * Filters it cannot undo (DCTDecode, JPXDecode, CCITTFaxDecode, JBIG2Decode)
 * are left: *left gets the name of the first such (0 if none), and the
 * bytes are what goes into it -- for DCTDecode, the JPEG file itself. */
u8  *pdf_stream(Pdf *p, PdfObj *stream, u32 *len, const char **left);

/* ---- pages ---------------------------------------------------------------- */
typedef struct {
    s32 media[4], crop[4];         /* x0 y0 x1 y1, 16.16 points               */
    int rotate;                    /* 0, 90, 180, 270                          */
    PdfObj *dict, *resources;      /* inherited ones looked up                 */
} PdfPage;
int pdf_page(Pdf *p, int index, PdfPage *pg);          /* from 0: 1, or 0      */

/* ---- the text, for reflowing ---------------------------------------------- */
typedef struct {
    u32 off, len;                  /* in out: UTF-8, no zero                  */
    u8  heading;                   /* 0 body; 1 a heading; 2 a big one         */
    u8  size;                      /* its font size in points, rounded         */
    u16 spare;
} PdfPara;

/* The page's text as paragraphs in reading order: each is para[k].len bytes
 * at out + para[k].off, followed in out by a newline, so out is plain text
 * too.  Repeated headers and footers and bare page numbers are left out.
 * Returns how many paragraphs (0: none on the page; then *out is empty), or
 * -PDF_E* on failure. */
int pdf_page_text(Pdf *p, int index, char *out, u32 cap, PdfPara *para, int maxpara);
/* How many bytes of out the last pdf_page_text filled. */
u32 pdf_text_len(Pdf *p);
/* 1 if the page last read (pdf_page_text, pdf_draw_begin) was too big for
 * the memory: only as much of it as fitted was read. */
int pdf_cut(Pdf *p);

/* ---- fonts ---------------------------------------------------------------- */
enum { PDF_FONT_TYPE1, PDF_FONT_TRUETYPE, PDF_FONT_TYPE3, PDF_FONT_TYPE0 };
typedef struct PdfFont PdfFont;
typedef struct {
    u32 code;                      /* as written in the string                 */
    u32 cid;                       /* Type0: the character id; else the code   */
    u32 uni[3];                    /* Unicode, nuni of them (0: unknown)       */
    u8  nuni, bytes;               /* bytes of the string it took              */
    s32 width;                     /* advance in text space, 16.16 (1 = 1 em)  */
} PdfGlyph;

/* A font dictionary made ready (cached for the whole file). */
PdfFont *pdf_font(Pdf *p, PdfObj *fontdict);
int  pdf_font_kind(const PdfFont *f);          /* PDF_FONT_*                    */
int  pdf_font_bold(const PdfFont *f);
/* The embedded font program: its bytes, and which: 1 FontFile (Type 1),
 * 2 FontFile2 (TrueType), 3 FontFile3 (CFF/OpenType; *sub its /Subtype).
 * 0 if it has none. */
u8  *pdf_font_file(Pdf *p, PdfFont *f, u32 *len, int *which, const char **sub);
/* The next character of a string shown in this font, from s[*i]; moves *i.
 * 0 when the string is used up. */
int  pdf_font_next(Pdf *p, PdfFont *f, const u8 *s, u32 n, u32 *i, PdfGlyph *g);

/* ---- images --------------------------------------------------------------- */
typedef struct {
    int w, h, bpc, mask;           /* mask: an /ImageMask (1 bit, paints)       */
    PdfObj *colourspace, *decode;  /* as written (resolved); may be 0           */
    PdfObj *dict;
} PdfImage;
int pdf_image(Pdf *p, PdfObj *xobject, PdfImage *im);  /* 1 if it is an image   */

/* ---- drawing, for a renderer ------------------------------------------------ */
#define PDF_OPS_MAX 32
#define PDF_DEPTH   8
typedef struct {
    const char *op;                /* "re", "Tj", "Do", ...; "BI" an inline image */
    PdfObj *arg;                   /* its operands, in order                    */
    int     nargs;
    /* Resources looked up, by operator: Tf the font dict (and font), Do the
     * XObject (a stream), gs the ExtGState, cs/CS the colour space, sh the
     * shading, scn/SCN with a name the pattern, the "q" that enters a form
     * (PDF_ENTER_FORMS) the form.  0 if there is none. */
    PdfObj *res;
    PdfFont *font;
    /* BI: the image's dictionary in arg[0] (keys written out in full), its
     * bytes here, as written (filters not undone). */
    const u8 *data;
    u32 len;
    int depth;                     /* inside how many forms                     */
} PdfOp;

typedef struct {
    Pdf *p;
    int depth, flags, pend;
    PdfObj m[6];                   /* a form's matrix, for the "cm" to come    */
    struct { const u8 *s, *e; PdfObj *res; u32 num; } src[PDF_DEPTH];
} PdfDraw;

#define PDF_ENTER_FORMS 1          /* walk into form XObjects: "q", "cm"
                                      (their /Matrix), their ops, then "Q"    */
int pdf_draw_begin(Pdf *p, int index, PdfDraw *d, int flags);   /* 1, or 0     */
int pdf_draw_next(PdfDraw *d, PdfOp *op);  /* 1 an op; 0 the end; -1 too big   */

#endif
