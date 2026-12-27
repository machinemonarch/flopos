/* ===========================================================================
 * pdfdraw.h -- a PDF page drawn in shades of gray, for owl.
 *
 * Runs a page's drawing operators (lib/pdf's pdf_draw_next) through the
 * raster library (lib/raster): paths filled, stroked and clipped with
 * smooth edges, text in the fonts the file carries (Type 1, CFF, TrueType,
 * CID-keyed, Type 3 drawn from their procedures; the standard fourteen,
 * when not carried, in FLOPOS's own letters at the right widths), images
 * (JPEG through lib/jpeg at a reduced size, the rest through lib/pdf's
 * filters) shrunk to the size they are shown at.  Every colour becomes a
 * gray by its brightness (Rec. 601: 0.299 R + 0.587 G + 0.114 B; CMYK
 * taken plainly as 1 - C - K and so on).  No floating point.
 *
 *   PdfDrawer *d = pdfdraw_init(mem, 2 << 20, letter);   once per file
 *   PdfView v = { 0, 0, 0 };                               fit the page
 *   r = pdfdraw_page(d, pdf, i, pix, 800, 600, 800, &v, keypress, ctx);
 *
 * Drawn roughly, and said so in pdfdraw_rough: gradients and patterns as
 * one flat shade, constant transparency as a blend, soft masks of whole
 * groups ignored, JBIG2, JPEG 2000 and fax pictures as light gray boxes.
 * Annotations (form fields, notes) are not drawn.
 * ===========================================================================
 */
#ifndef PDFDRAW_H
#define PDFDRAW_H
#include "pdf.h"

typedef struct PdfDrawer PdfDrawer;

typedef struct {
    s32 zoom;              /* pixels per point, 16.16; 0: the page fits w x h  */
    int x, y;              /* the view's top left on the page so drawn, pixels */
} PdfView;

/* Called every few dozen operators with how far into the page it is
 * (0..1000); nonzero stops the drawing (a key pressed, say). */
typedef int (*PdfProgress)(void *ctx, int permille);

enum { PDR_OK = 0, PDR_STOPPED = 1, PDR_NOPAGE = -1 };

/* What a page had that was drawn only roughly: pdfdraw_rough's bits. */
#define PDR_R_IMAGE  1     /* a picture of a kind not read: a gray box        */
#define PDR_R_MEMORY 2     /* the memory ran short: something was left out     */
#define PDR_R_FONT   4     /* a font not carried or not readable: FLOPOS letters */
#define PDR_R_SHADE  8     /* gradients or patterns as one flat shade          */
#define PDR_R_CUT    16    /* the page's operators ran past the library's room  */

/* Takes `size` bytes (at least 1.5 MB; more keeps more fonts and draws
 * bigger pictures) for as long as one file is shown.  letter(ch, cols)
 * gives FLOPOS's own letter for a character (5 columns, bit 0 the top
 * row), for the standard fonts a file names without carrying them.
 * 0 if the memory is too small. */
PdfDrawer *pdfdraw_init(void *mem, u32 size, int (*letter)(int ch, u8 cols[5]));

/* The page's size in pixels at this zoom (0: fitting w x h), rotation
 * taken into account, and the zoom that is (16.16).  0 if no such page. */
int pdfdraw_size(Pdf *p, int page, s32 zoom, int w, int h, int *pw, int *ph, s32 *used);

/* Draws the part of the page the view shows into pix (w x h, one byte a
 * pixel, 0 black .. 255 white, rows `stride` apart): the page white, what
 * is on it over that; pixels off the page are left as they were.
 * PDR_OK, PDR_STOPPED (progress said stop: what was drawn so far stays)
 * or PDR_NOPAGE. */
int pdfdraw_page(PdfDrawer *d, Pdf *p, int page, u8 *pix, int w, int h, int stride,
                 const PdfView *v, PdfProgress progress, void *ctx);

/* PDR_R_* bits for the page last drawn. */
int pdfdraw_rough(const PdfDrawer *d);

#endif
