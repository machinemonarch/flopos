/* ===========================================================================
 * raster.h -- shapes and letters onto a page of gray, smoothly.
 *
 * Everything a book page is drawn with: paths of straight lines and
 * curves, filled (by the nonzero or the even-odd rule) or stroked (width,
 * joins, caps, dashes), clipped to a rectangle and to other paths, with
 * every pixel's edge shaded by how much of it the shape covers.  Letters
 * come from the fonts a PDF or an EPUB carries -- TrueType, CFF (Type 1C,
 * CID-keyed too) and Type 1 -- through the same filler, and are kept,
 * drawn, in a cache of fixed size.  A PDF that names one of the fourteen
 * standard fonts without carrying it gets the right widths from a table
 * here and letters drawn from FLOPOS's own font, so its text still lands
 * where it should.
 *
 * Numbers are fixed point, no floating point anywhere: coordinates and
 * matrices are 16.16 (65536 is 1.0), device pixels count from the top
 * left, y down.  Nothing here allocates; every buffer is handed in.
 * ===========================================================================
 */
#ifndef RASTER_H
#define RASTER_H
#include "app.h"

typedef long long s64;
#define R_ONE 65536                      /* 1.0 in 16.16                   */

/* ---- paths ---------------------------------------------------------------
 * A path is a list of words in a buffer the caller owns: an operation
 * then its points.  Building past the end sets err and drops the rest. */
enum { RP_MOVE = 1, RP_LINE, RP_CUBIC, RP_CLOSE };
typedef struct {
    s32 *v;                              /* the words                      */
    int n, cap;                          /* words used, words there are    */
    int err;                             /* 1: the buffer ran out          */
    s32 cx, cy, sx, sy;                  /* the current point, the subpath's start */
} RPath;
void rp_init(RPath *p, s32 *buf, int cap);
void rp_move(RPath *p, s32 x, s32 y);
void rp_line(RPath *p, s32 x, s32 y);
void rp_cubic(RPath *p, s32 x1, s32 y1, s32 x2, s32 y2, s32 x3, s32 y3);
void rp_quad(RPath *p, s32 x1, s32 y1, s32 x2, s32 y2);     /* made a cubic */
void rp_close(RPath *p);
void rp_rect(RPath *p, s32 x, s32 y, s32 w, s32 h);

/* x' = a x + c y + e,  y' = b x + d y + f  (PDF's order) */
typedef struct { s32 a, b, c, d, e, f; } RMat;
void rm_mul(RMat *out, const RMat *first, const RMat *then);  /* first, then `then` */

/* ---- the filler ----------------------------------------------------------
 * Coverage goes out row by row to span(ctx, y, x, n, cov, c): n pixels
 * from (x, y), each covered cov[i]/255 -- or, when cov is 0, all of them
 * c/255.  The clip is a rectangle (x1, y1 not included) and, when mask is
 * set, a coverage picture of it: mask[(y-my)*mw + (x-mx)].  Save and
 * restore `clip` by value for PDF's q and Q. */
typedef void (*RSpanFn)(void *ctx, int y, int x, int n, const u8 *cov, int c);
typedef struct { int x0, y0, x1, y1; const u8 *mask; int mx, my, mw; } RClip;
typedef struct { s32 x, cover, area, next; } RCell;
typedef struct {
    RClip clip;
    RSpanFn span; void *ctx;
    int tol;                             /* how far a curve may stray, 1/256 px (default 10) */
    /* the rest is the filler's own */
    RCell *cells; int ncell, maxcell;
    s32 *rows; int maxrows;
    u8 *line, *line2; int linecap;
    s32 *work; int nwork;                /* for strokes                    */
    int by0, by1, eo, full;
    s32 ylo, yhi, xlo, xhi;
    int ex, ey; s32 cov, area;
} Raster;
int  r_init(Raster *r, void *mem, u32 size);       /* -1: under 64 KB    */
void r_clip_rect(Raster *r, int x0, int y0, int x1, int y1);      /* narrows it */
int  r_fill(Raster *r, const RPath *p, const RMat *m, int evenodd);
/* The clip narrowed to a path as well: its coverage goes into buf (cap
 * bytes; the path's box on the page must fit), which must outlive the
 * clip.  -1 if it does not fit (the clip is then left as it was). */
int  r_clip_path(Raster *r, const RPath *p, const RMat *m, int evenodd, u8 *buf, u32 cap);
/* A coverage picture through the clip to the spans (a glyph, say). */
void r_blit(Raster *r, const u8 *cov, int stride, int x, int y, int w, int h);

/* Strokes: the width, dashes and miter limit in user space, 16.16.  The
 * outline is made in user space and filled, so a squashed matrix gives a
 * squashed pen, as PDF has it.  Width 0 is the thinnest line there is. */
enum { RJ_MITER, RJ_ROUND, RJ_BEVEL };
enum { RC_BUTT, RC_ROUND, RC_SQUARE };
typedef struct {
    s32 width, miter;                    /* miter: PDF's limit (10.0 is usual) */
    int join, cap;
    const s32 *dash; int ndash; s32 phase;
} RStroke;
int  r_stroke(Raster *r, const RPath *p, const RMat *m, const RStroke *s);

/* A span sink that lays a gray (0 black .. 255 white) over an 8-bit page. */
typedef struct { u8 *pix; int stride; int gray; } RGray;
void r_gray(void *ctx, int y, int x, int n, const u8 *cov, int c);

/* ---- fonts ---------------------------------------------------------------
 * rf_open reads a font file as a PDF embeds it (FontFile: Type 1;
 * FontFile2: TrueType; FontFile3: CFF, CID-keyed CFF, or OpenType) and
 * finds out which kind it is.  The file must stay where it is.  Type 1
 * needs `work`: the file's length and 32 KB more.  Glyph numbers: for
 * TrueType and CFF the font's own; for Type 1 its CharStrings in order. */
enum { RF_TTF = 1, RF_CFF, RF_T1, RF_STD14 };
typedef struct {
    int kind, ok;
    u32 id;                              /* new at each open, for the cache */
    const u8 *d; u32 n;                  /* the font (CFF: its CFF table)  */
    s32 fm[4];                           /* font units to ems, 2.30 fixed  */
    int nglyphs;
    /* TrueType */
    const u8 *t; u32 tn;                 /* the whole file                 */
    u32 glyf, glyfn, loca, locan, hmtx, hmtxn, cmap, cmapn;
    int locfmt, nhm;
    /* CFF */
    u32 cs, gsub, lsub, charset, enc, fda, fds, str;
    s32 nominal, defw;
    int cid, nfd;
    /* Type 1 */
    u8 *w; u32 wn;                       /* the decrypted part             */
    u32 *t1enc;                          /* 256 names: offsets+1 in the file, 0 none; no table: StandardEncoding */
    u32 *subr, *glyph;                   /* offset and length in w (glyph: its name's too) */
    int nsubr;
    /* the fourteen */
    int std;
    int (*glyphfn)(int ch, u8 cols[5]);
} RFont;
int  rf_open(RFont *f, const u8 *data, u32 len, u8 *work, u32 wsize);
void rf_std14(RFont *f, int which, int (*glyphfn)(int ch, u8 cols[5]));
/* The glyph's outline in font units (16.16) added to p; *adv its width. */
int  rf_outline(RFont *f, int gid, RPath *p, s32 *adv);
/* Glyph numbers: -1 if the font has no such table, 0 its missing glyph. */
int  rf_cmap(RFont *f, int pid, int eid, u32 code);  /* TrueType's cmap: formats 0, 4, 6, 12 */
int  rf_by_name(RFont *f, const char *name);          /* CFF and Type 1    */
int  rf_by_code(RFont *f, int code);                  /* the font's own encoding (CFF, Type 1) */
int  rf_by_cid(RFont *f, int cid);                    /* CID-keyed CFF     */
int  rf_advance(RFont *f, int gid);                   /* TrueType's hmtx, font units */
/* A glyph's matrix: font units to the device, given text space (1 em) to
 * the device. */
void rf_matrix(const RFont *f, const RMat *text, RMat *out);
const char *rf_std_name(int sid);                     /* CFF's standard strings, 0..390 */
int  rf_std_code(int code);                           /* StandardEncoding: code to SID */

/* ---- the standard fourteen ----------------------------------------------
 * Which one a PDF's BaseFont means (subset tags, ",Bold" and Arial-style
 * names understood): 0..13 as Courier, -Bold, -Oblique, -BoldOblique,
 * Helvetica (same four), Times-Roman, -Bold, -Italic, -BoldItalic,
 * Symbol, ZapfDingbats; or -1.  Widths in 1/1000 em, from Adobe's AFM
 * files; for 0..11 by Unicode, for Symbol and ZapfDingbats by their own
 * codes.  -1 if it has no such letter. */
int rs14_find(const char *basefont);
int rs14_width(int which, u32 ch);

/* ---- the glyph cache -----------------------------------------------------
 * Drawn glyphs kept by (font, glyph, matrix, quarter of a pixel across),
 * in a ring of fixed size: the oldest go first, and one used again while
 * old is moved to the front, so what a page keeps using stays. */
typedef struct {
    u8 *mem; u32 size, head, tail, end;
    int count, wrapped;
    u32 hash[512];
    RPath path; u8 *bits; u32 bitcap;
    u32 hits, misses, drawn;
} RGCache;
int  rg_init(RGCache *c, void *mem, u32 size);       /* -1: under 256 KB   */
/* One glyph: m takes font units to the device, its e and f the glyph's
 * origin (16.16).  Through r's clip to r's spans; r's clip and spans are
 * left as they were. */
void rg_draw(RGCache *c, Raster *r, RFont *f, int gid, const RMat *m);

#endif
