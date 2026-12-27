/* ===========================================================================
 * html.c -- HTML, a byte at a time, into tags and text (html.h).
 *
 * Written for browzer, which reads pages as they stream in, and shared
 * with owl, whose books are XHTML.  It never holds more than a tag's name,
 * an attribute's name and an entity's name; everything longer is the
 * reader's to keep or drop.  Anything malformed is read on as text.
 * ===========================================================================
 */
#include "html.h"
#include "../../sdk/gen/app_glyphs.h"

enum { H_TEXT, H_TAG, H_SKIP, H_ENT };
enum { A_NONE, A_NAME, A_EQ, A_VAL, A_QVAL };

void html_reset(Html *h) { h->state = H_TEXT; h->cp_left = 0; }

int html_tag_is(const Html *h, const char *t)
{
    int i;
    for (i = 0; t[i]; i++) if (h->tag[i] != t[i]) return 0;
    return h->tag[i] == 0;
}

/* Nothing shown until the tag just read has its own end tag. */
void html_skip(Html *h)
{
    int i;
    for (i = 0; h->tag[i] && i < (int)sizeof h->skip - 1; i++) h->skip[i] = h->tag[i];
    h->skip[i] = 0;
    h->state = H_SKIP;
}

/* An entity's character: "amp", "#233", "#xE9".  0 if it is not one. */
u32 html_entity(const char *n)
{
    static const struct { const char *n; u32 c; } e[] = {
        { "amp", '&' }, { "lt", '<' }, { "gt", '>' }, { "quot", '"' },
        { "apos", '\'' }, { "nbsp", 0xA0 }, { "aring", 0xE5 },
        { "auml", 0xE4 }, { "ouml", 0xF6 }, { "Aring", 0xC5 },
        { "Auml", 0xC4 }, { "Ouml", 0xD6 }, { "eacute", 0xE9 },
        { "copy", 0xA9 }, { "mdash", 0x2014 }, { "ndash", 0x2013 },
        { "hellip", 0x2026 }, { "rsquo", 0x2019 }, { "lsquo", 0x2018 },
        { "ldquo", 0x201C }, { "rdquo", 0x201D }, { "bull", 0x2022 },
        { "middot", 0xB7 }, { "uuml", 0xFC }, { "Uuml", 0xDC },
        { "szlig", 0xDF }, { "egrave", 0xE8 }, { "agrave", 0xE0 },
        { "ccedil", 0xE7 }, { "ntilde", 0xF1 }, { "Eacute", 0xC9 },
        { "euro", 0x20AC }, { "pound", 0xA3 }, { "deg", 0xB0 },
        { "sect", 0xA7 }, { "larr", 0x2190 }, { "rarr", 0x2192 },
        { "uarr", 0x2191 }, { "darr", 0x2193 }, { "laquo", 0xAB },
        { "raquo", 0xBB }, { "times", 0xD7 }, { "reg", 0xAE }, { 0, 0 } };
    int i, j;

    if (n[0] == '#') {
        u32 v = 0;
        int hex = (n[1] == 'x' || n[1] == 'X'), any = 0;
        for (i = hex ? 2 : 1; n[i]; i++) {
            char c = n[i];
            int d = (c >= '0' && c <= '9') ? c - '0' :
                    (hex && c >= 'a' && c <= 'f') ? c - 'a' + 10 :
                    (hex && c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
            if (d < 0) return 0;
            v = v * (hex ? 16 : 10) + (u32)d;
            if (v >= 0x110000) return 0;        /* too big to be a letter: no wrapping round to one */
            any = 1;
        }
        return any && v < 0x110000 ? v : 0;
    }
    for (i = 0; e[i].n; i++) {
        for (j = 0; e[i].n[j] && e[i].n[j] == n[j]; j++) { }
        if (!e[i].n[j] && !n[j]) return e[i].c;
    }
    return 0;
}

/* A character as the font can show it: its own letter where it has one,
 * a plain stand-in for typography it lacks, '?' for the rest. */
int html_glyph(u32 c)
{
    int f = (c >= 0x80) ? a_from_unicode(c) : 0;
    if (f && (f < A_CH_WIDE || a_drawable((unsigned)f))) return f;   /* the font has it */
    switch (c) {
    case 0xE3: case 0xE6: return 'a';    case 0xC3: case 0xC6: return 'A';
    case 0xF5: case 0xF8: return 'o';    case 0xD5: case 0xD8: return 'O';
    case 0xFD: return 'y';               case 0xDD: return 'Y';
    case 0x2018: case 0x2019: return '\'';
    case 0x201C: case 0x201D: return '"';
    case 0x2013: case 0x2014: return '-';
    case 0x2026: return '.';
    case 0x2190: return '<';             case 0x2192: return '>';
    case 0x2191: return '^';             case 0x2193: return 'v';
    case 0xA9: return 'c';
    case 0x2022: case 0xB7: return '*';
    default: return (c >= 32 && c < 127) ? (u8)c : '?';
    }
}

static void entity_ended(Html *h)
{
    u32 c;
    int i;
    h->ent[h->ent_len] = 0;
    c = html_entity(h->ent);
    if (c) { h->text(h, c); return; }
    h->text(h, '&');                     /* not one we know: as written    */
    for (i = 0; h->ent[i]; i++) h->text(h, (u8)h->ent[i]);
}

static void name_done(Html *h, int valued)
{
    h->aname[h->aname_len < (int)sizeof h->aname ? h->aname_len : (int)sizeof h->aname - 1] = 0;
    h->attr(h, valued);
}

static void attr_byte(Html *h, u8 b)
{
    if (h->aval && h->aval_len < h->aval_max - 1) {
        h->aval[h->aval_len++] = (char)b;
        h->aval[h->aval_len] = 0;
    }
}

static char lower(u8 b) { return (char)((b >= 'A' && b <= 'Z') ? b + 32 : b); }

/* One byte of the page, as it arrives. */
void html_byte(Html *h, u8 b)
{
    int ws = (b == ' ' || b == '\t' || b == '\n' || b == '\r');

    switch (h->state) {
    case H_TAG:
        /* Inside a quoted attribute a '>' is just a character. */
        if (h->astate == A_QVAL) {
            if ((char)b == h->quote) h->astate = A_NONE;
            else attr_byte(h, b);
            return;
        }
        if (b == '>') {
            h->tag[h->tag_len] = 0;
            h->state = H_TEXT;
            if (h->done && h->astate == A_NAME) name_done(h, 0);
            h->tag_end(h);
            return;
        }
        if (!h->done) {
            if (b == '/' && h->tag_len == 0 && !h->close) h->close = 1;
            else if (ws || b == '/') h->done = h->tag_len > 0;
            else if (h->tag_len < (int)sizeof h->tag - 1) h->tag[h->tag_len++] = lower(b);
            return;
        }
        switch (h->astate) {
        case A_NONE:
            if (!ws && b != '/') {
                h->aname_len = 0;
                h->aname[h->aname_len++] = lower(b);
                h->astate = A_NAME;
            }
            return;
        case A_NAME:
            if (b == '=') { name_done(h, 1); h->astate = A_EQ; }
            else if (ws || b == '/') { name_done(h, 0); h->astate = A_NONE; }
            else if (h->aname_len < (int)sizeof h->aname - 1) h->aname[h->aname_len++] = lower(b);
            else h->aname_len = (int)sizeof h->aname;        /* too long to be anyone's */
            return;
        case A_EQ:
            if (ws) return;
            if (b == '"' || b == '\'') { h->quote = (char)b; h->astate = A_QVAL; return; }
            h->astate = A_VAL;
            attr_byte(h, b);
            return;
        case A_VAL:
            if (ws) h->astate = A_NONE;
            else attr_byte(h, b);
            return;
        }
        return;

    case H_SKIP:
        /* Inside <script> and the like: nothing shown until its own end
         * tag.  Watching for "</" and the name is enough. */
        if (b == '<') { h->ent_len = -1; return; }
        if (h->ent_len == -1) { h->ent_len = (b == '/') ? -2 : 0; return; }
        if (h->ent_len <= -2) {
            int k = -h->ent_len - 2;
            char lc = lower(b);
            if (h->ent_len == -100) {
                if (b == '>') { h->state = H_TEXT; h->ent_len = 0; }
            } else if (h->skip[k] && lc == h->skip[k]) {
                h->ent_len--;
                if (!h->skip[k + 1]) h->ent_len = -100;
            } else {
                h->ent_len = 0;
            }
        }
        return;

    case H_ENT:
        if (b == ';') { h->state = H_TEXT; entity_ended(h); return; }
        if (h->ent_len < (int)sizeof h->ent - 1 &&
            ((b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') ||
             (b >= '0' && b <= '9') || b == '#')) {
            h->ent[h->ent_len++] = (char)b;
            return;
        }
        h->state = H_TEXT;
        h->ent[h->ent_len] = 0;
        h->text(h, '&');
        { int i; for (i = 0; h->ent[i]; i++) h->text(h, (u8)h->ent[i]); }
        break;                           /* and on, to treat b as text     */

    default:
        break;
    }

    if (b == '<') {
        h->tag_len = 0; h->close = 0; h->done = 0;
        h->astate = A_NONE;
        h->tag_begin(h);
        h->state = H_TAG;
        return;
    }
    if (b == '&') { h->ent_len = 0; h->state = H_ENT; return; }

    /* UTF-8, or Latin-1 if it does not hold together as UTF-8. */
    if (h->cp_left) {
        if ((b & 0xC0) == 0x80) {
            h->cp = (h->cp << 6) | (b & 0x3F);
            if (--h->cp_left == 0) h->text(h, h->cp);
            return;
        }
        h->cp_left = 0;
        h->text(h, 0xFFFD);
    }
    if (b >= 0xC2 && b <= 0xDF) { h->cp = b & 0x1F; h->cp_left = 1; return; }
    if (b >= 0xE0 && b <= 0xEF) { h->cp = b & 0x0F; h->cp_left = 2; return; }
    if (b >= 0xF0 && b <= 0xF4) { h->cp = b & 0x07; h->cp_left = 3; return; }
    h->text(h, b);
}
