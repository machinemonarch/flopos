/* ===========================================================================
 * textfile.h -- a text file's characters, whatever made it: UTF-8, Windows'
 * Latin-1 (cp1252), or DOS's (code page 437, as an .NFO's box art is).
 *
 * tf_guess says which a file is, from its first bytes.  tf_get reads one
 * character as FLOPOS keeps it, and tf_put writes one back: a file read
 * and written again comes out byte for byte the same, whatever it holds.
 * tf_shown says what to draw for it: box drawing, shades and blocks as
 * the system draws them to the cell (app.h's A_CH_BOXES and the rest,
 * box lines in the text's own colour, not the frames' neon),
 * so DOS's art comes out whole; DOS's other signs the font lacks (the
 * card suits, arrows, Greek, ½ and the rest) as the app's own letters,
 * which it hands the system first: A->letters(tf_letters(&n), n).  What
 * FLOPOS has no character for is kept as a code of its own, drawn as '?':
 *
 *   TF_RAW + b     a byte that is no character in its encoding
 *   TF_LATIN + n   a Latin-1 sign the font lacks (Unicode n, below 0x100)
 *
 * A control byte (below 32) comes as itself: line ends and tabs are the
 * caller's.  In DOS's text only the line ends, tab, 0 and the end-of-file
 * mark (0x1A) are; the other bytes below 32 are DOS's signs (a smiley, a
 * note), and so is 0x7F (a house).  owl and scribe use this; see each for what they do with it.
 * ===========================================================================
 */
#ifndef TEXTFILE_H
#define TEXTFILE_H
#include "app.h"

enum { TF_UTF8, TF_1252, TF_CP437 };
#define TF_LATIN 0xD800                  /* Unicode's surrogates: never a character of their own */
#define TF_RAW   0xDC00

int tf_guess(const u8 *b, u32 n, int dos);    /* dos: an .NFO, DOS's unless it is UTF-8 */
int tf_get(int enc, const u8 *p, const u8 *end, int *c);   /* bytes used (at least 1); *c the character */
int tf_put(int enc, int c, u8 *out);           /* c's bytes into out (3 at most); 0 if enc has no place for it */
int tf_char(u32 cp);                           /* a Unicode number as FLOPOS's character */
u32 tf_unicode(int c);                         /* and back; 0 if it is none */
int tf_shown(int c);                           /* what to draw for c: a plain stand-in for typography the font lacks, else '?' */
const char *tf_name(int enc);                  /* "UTF-8", for the wire */
const u8 *tf_letters(int *n);                  /* the signs tf_shown draws as A_CH_LETTER + i, for A->letters */

#endif
