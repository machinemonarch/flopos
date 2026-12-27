/* ===========================================================================
 * owl.h -- what owl's parts share.
 *
 *   zip.c    a zip file's table of contents, and its pieces unpacked
 *   epub.c   an EPUB: which pieces are the chapters, in which order, and
 *            a chapter's XHTML into text (lib/html reads the tags)
 *   flow.c   that text into lines the width of a book's column
 *   look.c   a page's pictures and big headings, over the text; the
 *            book's CSS, as far as a page of letters can show it
 *   pdf.c    a PDF's pages as text, from lib/pdf
 *   text.c   a text file (.TXT, .NFO) in parts, from lib/textfile
 *   pages.c  a PDF's real pages, from lib/pdfdraw, in the window
 *   place.c  where each book was left, and its bookmark (OWL.TXT)
 *   owl.c    the window, the keys and the status line
 *
 * Everything a book holds is checked before it is believed: every length
 * and every offset against the file it is in.
 * ===========================================================================
 */
#ifndef OWL_H
#define OWL_H
#include "app.h"

extern const Api *A;
void *memcpy(void *d, const void *s, unsigned n);    /* crt.c */
void *memset(void *d, int c, unsigned n);
void *memmove(void *d, const void *s, unsigned n);

#define OWL_VERSION "1.2"

/* How much of a book owl holds, in the app's 12 MB. */
#define BOOK_MAX   (4608u * 1024)        /* the file, whole                */
#define RAW_MAX    (2560u * 1024)        /* one chapter, unpacked          */
#define TEXT_MAX   (2560u * 1024)        /* one chapter, as text           */
#define LINES_MAX  119744                /* one chapter, as lines: 2 KB under 120,000 makes room for the DOS letters */
#define CHAP_MAX   2048                  /* chapters in a book             */

extern u8 g_file[BOOK_MAX + RAW_MAX];
extern u32 g_file_len;
#define g_raw (g_file + BOOK_MAX)

/* ---- zip.c ---------------------------------------------------------------- */
typedef struct {
    const u8 *name;                      /* in the file, not ended         */
    u32 nlen, method, csize, usize;
} ZipEnt;
int  zip_open(const u8 *f, u32 len);     /* the pieces it holds, or -1: zip_why */
int  zip_open_file(const char *path, u32 size);   /* the same, read from the drive as wanted */
int  zip_count(void);
int  zip_entry(int i, ZipEnt *e);        /* 0 if there is no such piece    */
int  zip_find(const char *name);         /* exactly, then in any case; -1  */
int  zip_read(int i, u8 *out, u32 cap);  /* its bytes, unpacked, or -1: zip_why */
const u8 *zip_at(int i, ZipEnt *z, u32 want);   /* its bytes as they lie, packed or not, at most want (z->csize: how many), or 0 */
u32  zip_top(void);                      /* g_file below this is free for a while */
extern const char *zip_why;

/* ---- the text of a chapter ------------------------------------------------
 * Bytes as FLOPOS writes strings (a wide character is four), and among
 * them a few that are not characters (each says how many bytes it is,
 * text_mark): */
#define T_STYLE  0x01                    /* the next byte is the style from here */
#define T_INDENT 0x02                    /* the next byte: this line's and the next ones' indent, and I_ how they lie */
#define T_SPACE  0x03                    /* a space that stays, even at a line's start (<pre>) */
#define T_FIRST  0x04                    /* the next byte (signed): the line starting here moves that many letters */
#define T_PIC    0x05                    /* the next two: a picture (look.c), its number 7 bits a byte, top bits set */
#define T_PAGE   0x06                    /* what comes next starts a new page */
#define T_NL     0x0A                    /* a line ends                    */
#define S_BOLD   AT_BOLD
#define S_ITALIC AT_ITALIC
#define S_UNDER  AT_UNDERLINE
#define S_HEAD   0x10                    /* a heading's colour             */
#define S_DIM    0x20                    /* a placeholder's, quieter       */
#define S_BIG    0x40                    /* big letters, two lines high (look.c) */
#define I_CENTRE 0x40                    /* in T_INDENT's byte: the line centred */
#define I_RIGHT  0x80                    /* or to the right               */
#define I_MASK   0x3F                    /* the indent itself, in letters  */
extern u8  g_text[TEXT_MAX];
extern u32 g_text_len;
extern int g_text_done;                  /* 0 while more of the chapter is still to be made */
extern int g_text_empty;                 /* the chapter had nothing in it to show (paging passes it by) */
int text_mark(u8 b);                     /* a mark's bytes, or 0 if b is a letter */

/* ---- epub.c --------------------------------------------------------------- */
typedef struct {
    int  zip;                            /* its piece, -1: missing from the book */
    u8   image;                          /* a picture, not a page          */
    u32  weight;                         /* its bytes unpacked, for how far along */
    char name[48];                       /* what it is called in the book, for a missing one */
} Chapter;
extern Chapter g_chap[CHAP_MAX];
extern int g_nchap;
extern char g_title[96];                 /* dc:title, as the font shows it */
int  epub_open(const u8 *f, u32 len, const char *path);   /* f 0: read from path as wanted */    /* the chapters found, or -1: epub_why */
int  epub_chapter(int c);                /* chapter c unpacked and its text begun; 0 and epub_why (a note as the text) if not */
void epub_text_begin(const u8 *x, u32 n);   /* XHTML to be made into g_text ... */
int  epub_text_more(u32 budget);         /* ... budget bytes more of it; 1 when all is made */
u32  epub_text_part(void);               /* how much is made, in thousandths */
void epub_text(const u8 *x, u32 n);      /* all at once (the fuzz target)  */
void text_begin(void);                   /* text from elsewhere into g_text: */
void text_para(const char *s, u32 n, int heading);   /* a paragraph of UTF-8; heading 1 or 2 */
void text_end(const char *empty);        /* done; `empty` said if there was nothing */
extern const char *epub_why;

/* ---- flow.c --------------------------------------------------------------- */
/* A line is a line of letters (K_TEXT, drawn by owl.c), or a part of
 * something look.c draws over the text: big letters take two lines, a
 * picture as many as it is high.  Their lines share an offset. */
typedef struct { u32 off; u8 style, indent, kind, part; } Line;   /* indent: from the window's text, letters */
#define K_TEXT 0
#define K_BIG  1                         /* big letters; K_BIG2 is their lower half */
#define K_BIG2 2
#define K_PIC  3                         /* a picture's line `part` from its top */
extern Line g_line[LINES_MAX];
extern int  g_nlines;
extern int  g_rows;                      /* lines a page (owl.c's), so nothing is cut by a page's end; 0: not known */
void flow(int width);                    /* g_text into g_line, all at once */
void flow_begin(int width);              /* or a line at a time, as the text comes: */
void flow_more(void);                    /* the lines that can be finished now */
int  flow_done(void);                    /* every line laid out            */
int  flow_line_at(u32 off);              /* the line holding text offset off */
extern int g_measure;                    /* letters a line at most, in the window's middle; 0: a book's */
extern int g_nowrap;                     /* lines longer than the window are cut, not wrapped (an .NFO's art) */

/* ---- look.c --------------------------------------------------------------- */
#define LOOK_PIX (800u * 600)            /* a page's picture, at the end of g_text (an EPUB's) */
extern u32 g_raw_used;                   /* g_raw's bytes the chapter holds: the pictures use the rest */
void look_reset(void);                   /* a new chapter: no pictures, no styles */
void look_measure(void);                 /* a letter's pixels, asked of the window (it takes the picture away) */
int  look_big(int cols);                 /* big letters that fit in cols letters */
int  look_big_cols(int n);               /* letters n big ones take */
int  pic_add(int zip);                   /* a picture in the book: its number, or -1 if owl cannot show it */
int  pic_rows(int pic, int cols, int *left);   /* lines it takes in a column `cols` letters wide; *left: letters in to centre it */
void look_page(int top, int rows, int px);   /* what look.c draws over lines top.., px columns right (owl.c's draw) */
void look_forget(void);                  /* the window shows something else: drawn again next time */
/* The book's CSS: rules read from a style sheet, and an element's style. */
typedef struct { u32 cls, tag; u16 set, val, size; signed char align; u8 pad; } Rule;
void css_reset(void);
void css_sheet(const u8 *s, u32 n);
void css_decls(const char *s, u32 n, Rule *r);
const Rule *css_next(const Rule *after, u32 tag, u32 cls);   /* the rules for tag (0: any) and class (0: none), in order */
u32  css_sum(const char *s, int n, int lower);
#define B_BOLD   0x0001
#define B_ITAL   0x0002
#define B_UNDER  0x0004
#define B_INDENT 0x0008                  /* text-indent                    */
#define B_MTOP   0x0010                  /* room above (margin-top)        */
#define B_MBOT   0x0020                  /* and below                      */
#define B_HIDE   0x0040                  /* display: none                  */
#define B_PAGE   0x0080                  /* a new page before it           */
#define B_CAPS   0x0100                  /* capitals (uppercase, small-caps) */
#define B_LEFT   0x0200                  /* set in from the left (margin-left) */
#define B_NOMARK 0x0400                  /* a list without bullets         */
#define SZ_ABS   0x8000                  /* in Rule.size: of the page, not of the parent */
u8  *look_scratch(u32 need);             /* room for a while (a style sheet, a picture's bytes); 0 if none */

/* ---- pdf.c ---------------------------------------------------------------- */
int  pdf_is(const u8 *f, u32 len);
int  pdf_open_text(const char *path, u32 size);   /* read as wanted, never whole: pages found, or -1: epub_why */
int  pdf_chapter(int c);                 /* g_text of page c               */
struct Pdf *pdf_handle(void);
#define PDF_TEXT (256u << 10)            /* a PDF's g_text: one page's words, then pages.c's */
extern u32 g_text_cap;                   /* g_text's room: TEXT_MAX, or PDF_TEXT */

/* ---- text.c --------------------------------------------------------------- */
int  txt_kind(const char *name);         /* 1 a .TXT, 2 an .NFO, 0 neither */
int  txt_open(const char *path, u32 size, int dos);   /* its parts, read as wanted: -1 and epub_why if not */
int  txt_chapter(int c);                 /* part c begun; 0 and epub_why if it would not read */
int  txt_more(u32 budget);               /* budget bytes more of it made into g_text; 1 when all is */
u32  txt_part(void);                     /* how much is, in thousandths */
u32  txt_weight(int c);                  /* part c's KB */

/* ---- pages.c -------------------------------------------------------------- */
#define STEP_FIT 3                       /* zoom step: the text column fills the width */
#define STEP_MAX 10
int  pages_start(void);                  /* 0 if the renderer would not start */
void pages_stop(void);                   /* another book comes */
int  pages_area(int cols, int rows);     /* 1 if the window is new or another size */
int  pages_cell_w(void);                 /* a letter's width in pixels */
int  pages_measure(int (*go)(void *ctx, int permille), void *ctx);   /* the text column; 0 if a key stopped it */
int  pages_column(int i);                /* it, in 1024ths of the page: x0 y0 x1 y1 */
int  pages_step(int page, int step, int dir);   /* the next zoom step that way, 0 the whole page, -1 none */
int  pages_pct(int step);                /* a step's size, in per cent of the column's width */
int  pages_fit(int page, int step, int *vx, int *vy, int *pw, int *ph);
void pages_ink(int page, int step, int box[4]);  /* the text column on the page so drawn */
int  pages_view_w(void);
int  pages_view_h(void);
int  pages_ready(int page, int step, int vx, int vy);
int  pages_draw(int page, int step, int vx, int vy, int (*go)(void *ctx, int permille), void *ctx);
int  pages_show(void);                   /* what was drawn roughly: pdfdraw.h's PDR_R_ bits */
void pages_aside(int px);                /* the page shown moved right for the pane; 0 back */
void pages_hide(void);

/* ---- toc.c: the table of contents ------------------------------------------- */
int  toc_build(int pdf);                 /* entries found; an EPUB's chapter must be all made first */
int  toc_count(void);
const char *toc_title(int i);
int  toc_at(int i);                      /* its chapter (an EPUB's) or page (a PDF's), from 0 */
int  toc_level(int i);
const char *epub_toc_file(void);         /* epub.c: the nav page or toc.ncx, "" if none */
void epub_resolve(const char *dir, const char *href, char *out);   /* out holds 256 */

/* ---- pick.c: choosing a book from the drives -------------------------------- */
void pick_open(const char *now, int has_book);  /* at the book's folder, or the drive's top */
void pick_draw(int w, int h);            /* the window's inside and its two lines at the foot */
int  pick_key(int key);                  /* 1: a book chosen (pick_path); -1: closed; 0 */
const char *pick_path(void);

/* ---- place.c -------------------------------------------------------------- */
typedef struct { u32 chap, off, mark_chap, mark_off; int marked; u32 view; } Place;   /* view: a PDF's, 2 x zoom step + 1 if words */
int  place_get(const char *name, u32 size, Place *p);   /* 1 if this book was read before */
void place_put(const char *name, u32 size, const Place *p);
int  place_kept(void);                   /* OWL.TXT is there to keep them  */

/* ---- small things everyone uses -------------------------------------------- */
int  slen(const char *s);
void scopy(char *d, const char *s, int cap);
int  same_ci(const char *a, const char *b);

#endif
