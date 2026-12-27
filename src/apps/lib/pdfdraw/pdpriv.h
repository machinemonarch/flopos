/* pdpriv.h -- what pdfdraw's own files share. */
#ifndef PDPRIV_H
#define PDPRIV_H
#include "pdfdraw.h"
#include "pdfint.h"
#include "rpriv.h"

#define NGS     48                     /* q levels kept                       */
#define NFONT   40                     /* fonts a page may use                */
#define NSTORE  32                     /* font files kept between pages       */
#define PATHW   (48 << 10)             /* words of the path being built       */
#define TPATHW  (8 << 10)              /* words of text clip and glyph paths  */

enum { K_GRAY, K_RGB, K_CMYK, K_LAB, K_IDX, K_SEP, K_PAT };

/* A matrix whose move is 64 bits (16.16): a page drawn far out on a canvas
 * of its own (moved 500000 points away and back) adds up right.  Made an
 * RMat for the raster only once all is added up (pr_dev). */
typedef struct { s32 a, b, c, d; s64 e, f; } WMat;
typedef struct { u8 kind, n; PdfObj *o; } Cs;

typedef struct {
    WMat ctm;
    RClip clip;
    u32 top;                           /* scratch in use (clip masks)         */
    s32 lw, miter, phase, dash[8];
    u8 ndash, cap, join, mode;         /* mode: text rendering, 0..7          */
    u8 fg, sg, fa, sa, ga;             /* fill and stroke gray; their alpha; a transparency group's */
    Cs fcs, scs;
    struct Font *font;
    s32 size, tc, tw, th, tl, rise;
} Gs;

typedef struct {                       /* a font file, kept between pages     */
    u32 key, cid;                      /* its object; its CIDToGIDMap's       */
    RFont rf;
    u8 *map; u32 mapn;                 /* the CIDToGIDMap's bytes             */
} Stored;

typedef struct { PdfObj *proc; u8 *data; u32 len; } T3;

typedef struct Font {
    PdfFont *pf;
    RFont *rf;                         /* 0 for Type 3                        */
    Stored *st;
    T3 *t3;                            /* Type 3: by code                     */
    PdfObj *res;                       /* Type 3: its resources               */
    RMat fm;                           /* Type 3: its matrix                  */
    u16 gid[256];                      /* simple fonts: code to glyph         */
} Font;

struct PdfDrawer {
    Pdf *p;
    Raster R;
    RGCache C;
    RPath path, tclip, gp;
    u8 *pix; int stride;
    /* the span sink: a flat gray, or a picture */
    int gray, alpha;
    const u8 *im, *sm; int imw, imh, stencil;
    s32 ux, uy, vx, vy, ie, iff;
    /* state */
    Gs gs[NGS]; int sp, over;
    WMat tm, tlm;
    s64 ox, oy;                        /* the path's points are from here     */
    int clipping, clip_eo, tclipn, uncol, t3depth, rough, ops;
    Font font[NFONT]; int nfont;
    Stored store[NSTORE]; int nstore;
    RFont s14[14];
    u8 *smem; u32 sused, ssize;        /* font files                          */
    u8 *amem; u32 aused, asize;        /* this page's tables                  */
    u8 *scr; u32 scrsize, sk;          /* clip masks, pictures: a stack; in use */
    u16 sid_uni[391];
    int sid_done;
    PdfProgress progress; void *pctx;
    const u8 *cstart; u32 clen;
    PdfDraw *top, *outer;              /* the operators being run; the page's  */
    int stop;
};
typedef struct PdfDrawer Dr;

/* draw.c */
s32  pr_num(const PdfObj *o);
void pr_paint(Dr *r, int gray);                 /* the sink: a flat gray     */
void *pr_alloc(Dr *r, u32 n);                    /* from the scratch top      */
u8  *pr_mark(Dr *r);
void pr_release(Dr *r, u8 *mark);                /* lib/pdf's cache, back     */

/* image.c */
int  pr_cspace(Dr *r, PdfObj *o, PdfObj *res, Cs *cs, int depth);
int  pr_gray(Dr *r, const Cs *cs, const s32 *c);     /* 0..255                */
void pr_dev(const WMat *w, s64 ox, s64 oy, RMat *m); /* w for points from (ox, oy) */
int  pr_pattern(Dr *r, PdfObj *pat, const Cs *cs, const s32 *c, int n);
int  pr_shading(Dr *r, PdfObj *sh);
void pr_image(Dr *r, PdfObj *x, PdfObj *dict, const u8 *data, u32 len, PdfObj *res);

#endif
