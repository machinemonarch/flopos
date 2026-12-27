/* pdfint.h -- what the PDF library's files share among themselves. */
#ifndef PDFINT_H
#define PDFINT_H
#include "pdf.h"

typedef long long s64;
typedef short s16;

/* what allocations are rounded to: a pointer's size (4 on the laptop) */
#define PD_AL ((u32)sizeof(void *))
static inline u32 pd_round(u32 n) { return (n + PD_AL - 1) & ~(PD_AL - 1); }

/* ---- memory: four regions of the app's block, each filled upwards ------- */
typedef struct { u8 *lo, *top, *hi; } Region;
enum { R_PERM, R_CACHE, R_OPS, R_TEXT, R_N };
#define PD_TEXT 0x100                     /* pdf_draw_begin for the text: the cache keeps out of R_TEXT */

#define NBLK   16                       /* the file's blocks kept             */
#define BLKSZ  4096
#define HASHN  512                      /* object cache buckets               */
#define NOBJS  4                        /* object streams kept unpacked       */
#define STACKN 8192                     /* items being parsed, all levels     */
#define NHF    16                       /* header and footer lines remembered */

typedef struct { u32 off; u16 gen; u8 type, pad; } XEnt;   /* type 1: at off; 2: in stream off, index gen */
typedef struct Hent { struct Hent *next; u32 num; PdfObj *o; } Hent;
typedef struct { u32 num, n, first, len; u32 *offs; u8 *data; } ObjStm;

struct PdfFont;

/* A lexer over memory, for content streams and object streams. */
typedef struct {
    Pdf *p;
    const u8 *s, *e, *base;
    u32 pos;                            /* file mode: offset of the next fill */
    u32 limit;
    u8 file;
    u8 depth;
    PdfObj pend[2];                     /* tokens read ahead                  */
    u8 npend, wi;
    char word[4][16];                   /* operators' names, a few kept       */
    u8 buf[512];
} Lex;
struct Pdf {
    PdfIo io;
    Region r[R_N];
    int where;                          /* the region parsing allocates in    */
    int err;
    u8 *blk;
    u32 blkoff[NBLK], blklen[NBLK], blkuse[NBLK], tick;
    XEnt *xref;
    u32 nx;
    PdfObj *trailer, *stack;
    u32 sp;
    Hent **hash;
    ObjStm os[NOBJS];
    u32 os_next;
    u32 *pages, npages;
    int repaired, depth, cryptdone;
    int cut;                            /* the page begun last was too big: only its start was read */
    const char *pw;                     /* while opening only                 */
    /* encryption */
    u8 cstr, cstm;                      /* 0 none, 1 RC4, 2 AES-128, 3 AES-256 */
    u8 keylen, meta;
    u8 key[32];
    u32 encnum;                         /* the Encrypt dictionary's number    */
    /* fonts kept for the whole file, and those of this page only */
    struct PdfFont *fonts, *pagefonts;
    /* headers and footers seen on pages read before */
    u32 hf[NHF];
    int nhf;
    u32 textlen;
    Lex lx;                             /* the drawing iterator's             */
};

/* obj.c */
void   *pd_alloc(Pdf *p, int r, u32 n);
int     pd_read(Pdf *p, u32 off, u8 *buf, u32 n);
void    pd_flush(Pdf *p);
void    pd_release(Pdf *p, u8 *mark);   /* the cache given back from mark up  */
int     pd_streq(const char *a, const char *b);
u32     pd_strlen(const char *s);
void    pd_copy(void *d, const void *s, u32 n);
PdfObj *pd_dict(PdfObj *o);             /* a dict, or a stream's dict, or 0   */
PdfObj *pd_rawget(PdfObj *dict, const char *key);    /* unresolved            */
s32     pd_fmul(s32 a, s32 b);
s64     pd_wide(const PdfObj *o);        /* a number as 16.16, any size       */
s64     pd_move(s64 x, s64 y, s32 a, s32 c, s64 base, s64 lim);   /* base + xa + yc, within +-lim */

void lx_mem(Lex *l, Pdf *p, const u8 *s, u32 n);
/* The next object or operator: 1, or 0 at the end.  An operator comes as
 * PDF_OP with its name in v.name (and "]", ">>" as such).  In content
 * streams "R" is never a reference. */
int  lx_object(Lex *l, PdfObj *o, int content);
int  lx_byte(Lex *l);                    /* raw, for inline images: -1 at the end */

/* filter.c: a stream's filters, their parameters looked up beforehand */
typedef struct { const char *name; s32 pred, colors, bpc, cols, early; } Filt;
int pd_plan(Pdf *p, PdfObj *filters, PdfObj *parms, Filt *f, int max, int *crypt);
/* buf (len bytes, at the cache's top) unpacked in place: the bytes (at buf)
 * and *len; the cache's top just past them.  0 if the memory ran out. */
u8 *pd_unfilter(Pdf *p, u8 *buf, u32 *len, const Filt *f, int nf, const char **left);

/* crypt.c */
int  pd_crypt_open(Pdf *p, PdfObj *enc, const char *password);
u32  pd_decrypt(Pdf *p, u32 num, u16 gen, u8 *buf, u32 n, int stream);
void pd_md5(const u8 *m, u32 n, u8 out[16]);

/* font.c */
typedef struct Range { u32 lo, hi, to; } Range;   /* to: value at lo; top bit set: index into multi */
struct PdfFont {
    struct PdfFont *next;
    u32 num;                            /* its object; 0 if written in place  */
    PdfObj *dict;                       /* until the cache is swept           */
    u8  kind, bold, vertical, ucs2;     /* ucs2: codes are Unicode themselves */
    u8  std, ncs, type3, pad;           /* std: widths of 1 Helvetica, 2 Times, 3 Courier */
    u32 filenum;
    u8  filekind;
    s32 fm;                             /* Type3: the font matrix's scale, 16.16 */
    s32 dw;                             /* default width, glyph units         */
    u32 *uni;                           /* simple fonts: code -> Unicode, 256 */
    s16 *w;                             /* simple fonts: code -> width (-32768 none) */
    Range *map; u32 nmap;               /* ToUnicode: code -> Unicode, sorted  */
    Range *cid; u32 ncid;               /* Type0: code -> CID (none: the same) */
    Range *wid; u32 nwid;               /* Type0: CID -> width                 */
    u32 *multi;                         /* Unicode strings: count, then chars  */
    u32 cslo[8], cshi[8];               /* codespace ranges                    */
    u8  cslen[8];
};

/* glyph names and encodings */
int pd_glyph_uni(const char *name, u32 out[3]);  /* how many characters (0: unknown) */
u32 pd_enc_uni(int enc, int code);       /* enc: 0 Standard, 1 WinAnsi, 2 MacRoman, 3 PDFDoc */
PdfFont *pd_font(Pdf *p, PdfObj *raw);   /* a reference or a dictionary */

/* obj.c, for the others */
int pd_page_info(Pdf *p, int index, PdfPage *pg);
void pd_maybe_flush(Pdf *p);
u32 pd_utf8(char *o, u32 at, u32 cap, u32 c);

#endif
