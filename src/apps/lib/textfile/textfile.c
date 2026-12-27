/* ===========================================================================
 * textfile.c -- see textfile.h.
 *
 * The tables are the code pages' own, as their makers set them (code page
 * 437 is the IBM PC's; 1252 is Windows' Latin-1, with its printers' signs
 * where Latin-1 has controls).
 * ===========================================================================
 */
#include "textfile.h"
#include "../../sdk/gen/app_glyphs.h"
#include "gen/letters.h"
#pragma GCC optimize("Os")       /* small over fast: each character costs little either way */

/* Code page 437's upper half, as Unicode. */
static const u16 s_437[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
    0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
    0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, 0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
    0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248, 0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0,
};

/* Code page 437's signs below 32; 0 where the byte stays a control (a
 * line's end, a tab, DOS's end-of-file mark) or is blank.  0x7F is a house. */
static const u16 s_437lo[32] = {
    0, 0x263A, 0x263B, 0x2665, 0x2666, 0x2663, 0x2660, 0x2022, 0x25D8, 0, 0, 0x2642, 0x2640, 0, 0x266B, 0x263C,
    0x25BA, 0x25C4, 0x2195, 0x203C, 0x00B6, 0x00A7, 0x25AC, 0x21A8, 0x2191, 0x2193, 0, 0x2190, 0x221F, 0x2194, 0x25B2, 0x25BC,
};

/* Code page 1252's 0x80..0x9F (above them it is Latin-1); 0 where it has none. */
static const u16 s_1252[32] = {
    0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017D, 0,
    0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178,
};

/* FLOPOS's frame, shade and block codes (0x90..0xB3) as Unicode; 0 for
 * the ones Unicode has no character for. */
static const u16 s_cell[36] = {
    0, 0x2575, 0x2577, 0x2502, 0x2574, 0x2518, 0x2510, 0x2524, 0x2576, 0x2514, 0x250C, 0x251C, 0x2500, 0x2534, 0x252C, 0x253C,
    0, 0, 0, 0x2551, 0, 0x255D, 0x2557, 0x2563, 0, 0x255A, 0x2554, 0x2560, 0x2550, 0x2569, 0x2566, 0x256C,
    0x2591, 0x2592, 0x2593, 0x2588,
};

/* Unicode's box drawing (U+2500..257F) as frame pieces: the arms in the
 * low four bits, which of them are double in the high four; heavy lines
 * drawn light, dashed ones whole, diagonals not at all.  Made from the
 * characters' Unicode names. */
static const u8 s_box[128] = {
    0x0C, 0x0C, 0x03, 0x03, 0x0C, 0x0C, 0x03, 0x03, 0x0C, 0x0C, 0x03, 0x03, 0x0A, 0x0A, 0x0A, 0x0A,
    0x06, 0x06, 0x06, 0x06, 0x09, 0x09, 0x09, 0x09, 0x05, 0x05, 0x05, 0x05, 0x0B, 0x0B, 0x0B, 0x0B,
    0x0B, 0x0B, 0x0B, 0x0B, 0x07, 0x07, 0x07, 0x07, 0x07, 0x07, 0x07, 0x07, 0x0E, 0x0E, 0x0E, 0x0E,
    0x0E, 0x0E, 0x0E, 0x0E, 0x0D, 0x0D, 0x0D, 0x0D, 0x0D, 0x0D, 0x0D, 0x0D, 0x0F, 0x0F, 0x0F, 0x0F,
    0x0F, 0x0F, 0x0F, 0x0F, 0x0F, 0x0F, 0x0F, 0x0F, 0x0F, 0x0F, 0x0F, 0x0F, 0x0C, 0x0C, 0x03, 0x03,
    0xCC, 0x33, 0x8A, 0x2A, 0xAA, 0x46, 0x26, 0x66, 0x89, 0x19, 0x99, 0x45, 0x15, 0x55, 0x8B, 0x3B,
    0xBB, 0x47, 0x37, 0x77, 0xCE, 0x2E, 0xEE, 0xCD, 0x1D, 0xDD, 0xCF, 0x3F, 0xFF, 0x0A, 0x06, 0x05,
    0x09, 0x00, 0x00, 0x00, 0x04, 0x01, 0x08, 0x02, 0x04, 0x01, 0x08, 0x02, 0x0C, 0x03, 0x0C, 0x03,
};
static const u8 s_quad[10] = { 4, 8, 1, 13, 9, 7, 11, 2, 6, 14 };   /* U+2596..259F as A_CH_QUARTERS' bits */

/* A whole UTF-8 character at p: its bytes and number, 0 if there is none
 * (a sequence too long, cut short, or for a surrogate), -1 if the bytes
 * run out before it ends. */
static int utf8(const u8 *p, const u8 *e, u32 *cp)
{
    u32 b = p[0], c;
    int n, i;
    if (b < 0xC2 || b > 0xF4) return 0;
    n = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : 2;
    c = b & (0x7Fu >> n);
    for (i = 1; i < n; i++) {
        if (p + i >= e) return -1;
        if ((p[i] & 0xC0) != 0x80) return 0;
        c = c << 6 | (p[i] & 0x3F);
    }
    if ((n == 3 && c < 0x800) || (n == 4 && (c < 0x10000 || c > 0x10FFFF)) || (c >= 0xD800 && c < 0xE000)) return 0;
    *cp = c;
    return n;
}

static int is_letter(u8 c) { return (c | 32) >= 'a' && (c | 32) <= 'z'; }

/* UTF-8 if it reads as UTF-8 (ASCII alone does); else DOS's or Windows'
 * by what the upper bytes stand beside: in a word, a letter (Windows'
 * from 0xC0, DOS's below 0xA6); among spaces and each other, box art
 * (DOS's 0xB0..0xDF). */
int tf_guess(const u8 *b, u32 n, int dos)
{
    u32 i = 0, multi = 0, bad = 0, dosv = 0, winv = 0, cp;
    while (i < n) {
        int k;
        u8 c = b[i];
        if (c < 0x80) { i++; continue; }
        k = utf8(b + i, b + n, &cp);
        if (k < 0) break;                        /* cut off where the sample ends */
        if (k) { multi++; i += (u32)k; continue; }
        bad++;
        {
            int word = (i && is_letter(b[i - 1])) || (i + 1 < n && is_letter(b[i + 1]));
            if (c >= 0xB0 && c <= 0xDF) { if (word && c >= 0xC0) winv++; else dosv++; }
            else if (c >= 0xE0) { if (word) winv++; }
            else if (c <= 0xA5 && word) dosv++;
            else if (c >= 0x91 && c <= 0x97) winv++;   /* Windows' quotes and dashes */
        }
        i++;
    }
    if (!bad || multi >= 8 * bad) return TF_UTF8;
    if (dos) return TF_CP437;
    return dosv > winv ? TF_CP437 : TF_1252;
}

int tf_char(u32 cp)
{
    int i, c;
    if (cp < 0x80) return (int)cp;
    if (cp >= 0x2500 && cp <= 0x2593)
        for (i = 0; i < 36; i++) if (s_cell[i] == cp) return 0x90 + i;
    if (cp > 0xFFFF || (cp >= 0xD800 && cp < 0xE000)) return '?';
    c = a_from_unicode(cp);
    return c ? c : cp < 0x100 ? TF_LATIN + (int)cp : '?';
}

u32 tf_unicode(int c)
{
    if (c < 0x80) return (u32)c;
    if (c >= 0x90 && c <= 0xB3) return s_cell[c - 0x90];
    if (c >= TF_LATIN && c < TF_LATIN + 0x100) return (u32)(c - TF_LATIN);
    if (c >= TF_RAW && c < TF_RAW + 0x100) return 0;
    return a_unicode(c);
}

int tf_get(int enc, const u8 *p, const u8 *end, int *c)
{
    u32 b = *p, cp = 0;
    if (b < 0x80) {
        cp = enc != TF_CP437 ? 0 : b == 0x7F ? 0x2302 : b < 32 ? s_437lo[b] : 0;
        *c = cp ? tf_char(cp) : b == 0x7F ? TF_RAW + 0x7F : (int)b;
        return 1;
    }
    if (enc == TF_UTF8) {
        int n = utf8(p, end, &cp);
        if (n > 0 && cp <= 0xFFFF) { *c = tf_char(cp); return n; }
        *c = TF_RAW + (int)b;                    /* kept as it was, a byte at a time */
        return 1;
    }
    cp = enc == TF_CP437 ? s_437[b - 0x80] : b >= 0xA0 ? b : s_1252[b - 0x80];
    *c = cp ? tf_char(cp) : TF_RAW + (int)b;
    return 1;
}

int tf_put(int enc, int c, u8 *out)
{
    u32 cp;
    int i;
    if (c < 0x80 || (c >= TF_RAW && c < TF_RAW + 0x100)) { out[0] = (u8)c; return 1; }
    if (!(cp = tf_unicode(c))) return 0;
    if (enc == TF_UTF8) {
        if (cp < 0x800) { out[0] = (u8)(0xC0 | cp >> 6); out[1] = (u8)(0x80 | (cp & 0x3F)); return 2; }
        out[0] = (u8)(0xE0 | cp >> 12); out[1] = (u8)(0x80 | ((cp >> 6) & 0x3F)); out[2] = (u8)(0x80 | (cp & 0x3F));
        return 3;
    }
    if (enc == TF_1252 && cp >= 0xA0 && cp <= 0xFF) { out[0] = (u8)cp; return 1; }
    for (i = 0; i < 128; i++)
        if ((enc == TF_CP437 ? s_437[i] : i < 32 ? s_1252[i] : 0) == cp) { out[0] = (u8)(0x80 + i); return 1; }
    if (enc == TF_CP437)
        for (i = 1; i < 33; i++)
            if ((i < 32 ? s_437lo[i] : 0x2302) == cp) { out[0] = (u8)(i < 32 ? i : 0x7F); return 1; }
    return 0;
}

/* Box drawing and blocks as the system draws them to the cell. */
static int cell(u32 u)
{
    int k = (int)u - 0x2580, m, d;
    if (k < 0) {
        m = s_box[u - 0x2500] & 15; d = s_box[u - 0x2500] >> 4;
        return m ? A_CH_BOXES | d << 4 | m : '?';      /* in the text's own colour, not the frames' neon */
    }
    if (k == 0) return A_CH_PART | 0x24;                 /* the upper half */
    if (k < 8) return A_CH_PART | k;                     /* eighths from the foot */
    if (k == 8) return 0xB3;                             /* the whole */
    if (k < 16) return A_CH_PART | 0x10 | (16 - k);      /* eighths from the left */
    if (k == 16) return A_CH_PART | 0x34;                /* the right half */
    if (k < 20) return 0xB0 + k - 17;                    /* shades */
    if (k == 20) return A_CH_PART | 0x21;                /* the top eighth */
    if (k == 21) return A_CH_PART | 0x31;                /* the right one */
    return A_CH_QUARTERS | s_quad[k - 22];
}

int tf_shown(int c)
{
    u32 u;
    int lo = 0, hi = TF_LETTERS - 1;
    if (c > 0x90 && c < 0xB0 && c & 15)                  /* a frame piece: in the text's colour too */
        return A_CH_BOXES | (c >= 0xA0 ? (c & 15) << 4 : 0) | (c & 15);
    if (c < A_CH_WIDE || a_drawable((unsigned)c)) return c;
    u = tf_unicode(c);
    if (u >= 0x2500 && u < 0x25A0) return cell(u);
    if (u == 0x393) return 0x413;                        /* Greek capital gamma: Cyrillic Г is the same */
    if (u == 0x3A6) return 0x424;                        /* ...phi: Ф */
    if (u == 0x2219) u = 0xB7;                           /* the bullet operator: the middle dot */
    while (lo <= hi) {                                   /* DOS's own signs: the app's letters */
        int mid = (lo + hi) / 2;
        if (tf_letter_code[mid] == u) return A_CH_LETTER + mid;
        if (tf_letter_code[mid] < u) lo = mid + 1; else hi = mid - 1;
    }
    switch (u) {
    case 0xA0: return ' ';
    case 0x2018: case 0x2019: case 0x201A: case 0x2039: case 0x203A: return '\'';
    case 0x201C: case 0x201D: case 0x201E: return '"';
    case 0x2013: case 0x2014: return '-';
    case 0x2026: return '.';
    case 0xA9: return 'c';
    }
    return '?';
}

const u8 *tf_letters(int *n) { *n = TF_LETTERS; return tf_letter_art[0]; }

const char *tf_name(int enc) { return enc == TF_CP437 ? "DOS (code page 437)" : enc == TF_1252 ? "Windows Latin-1" : "UTF-8"; }
