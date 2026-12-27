/* ===========================================================================
 * html.h -- reading HTML a byte at a time (html.c): browzer's pages and
 * owl's books.
 *
 * The reader is told four things: a tag begins, an attribute's name is
 * complete (and whether a value follows), a tag is complete, and a
 * character of text, with the entities (&amp;, &#233;) and UTF-8 already
 * undone (or Latin-1 where the bytes do not hold together as UTF-8).
 * What it keeps of an attribute's value is its own business: it points
 * aval at its own buffer when told the name, and the value lands there.
 * ===========================================================================
 */
#ifndef HTML_H
#define HTML_H
#include "app.h"

typedef struct Html Html;
struct Html {
    void (*tag_begin)(Html *h);
    void (*attr)(Html *h, int valued);   /* aname complete (aname_len may be sizeof aname: too long) */
    void (*tag_end)(Html *h);            /* tag[] and close say which */
    void (*text)(Html *h, u32 c);
    void *ctx;                           /* the reader's own             */

    char tag[12];                        /* the tag's name, lower case, cut short */
    int  close;                          /* </tag>                       */
    char aname[12];                      /* an attribute's name, lower case */
    int  aname_len;
    char *aval;                          /* where its value goes, or 0   */
    int  aval_len, aval_max;

    /* the reader's own state */
    int  state, astate, tag_len, done, ent_len;
    char quote, ent[10], skip[10];
    u32  cp, cp_left;
};

void html_reset(Html *h);                /* text, from the start         */
void html_byte(Html *h, u8 b);
void html_skip(Html *h);                 /* from tag_end: nothing until this tag's own end (script, style) */
int  html_tag_is(const Html *h, const char *t);
u32  html_entity(const char *name);      /* "amp", "#233", "#xE9"; 0 if not one */
int  html_glyph(u32 c);                  /* a Unicode character as the font can show it */

#endif
