/* ===========================================================================
 * keymap.c -- turning a key into a character, on whichever keyboard is
 * plugged in: Swedish (the default) and sixteen others, `keyboard` lists
 * them.  Bulgarian, Ukrainian, Hebrew and Yiddish keyboards have Latin
 * letters too: Alt and Shift pressed together switch between the two.
 *
 * The layouts themselves are tables made by tools/build/mkkeymap.py, in
 * keymaps.c.  What lives here is what the tables cannot say: the accent
 * keys that wait for the next letter (´ then e is é), Caps Lock, and the
 * keypad, which on this laptop doubles as the arrows.
 * ===========================================================================
 */
#include "flopos.h"
#include "gen/keymaps.h"

enum { D_GRAVE = 1, D_ACUTE, D_CIRC, D_DIAER };

static int s_map;                        /* index into g_keymaps           */
static int s_dead;                       /* an accent waiting, or 0        */
static volatile int s_latin;             /* on its Latin side (Alt+Shift)  */

/* Alt and Shift together: from the keyboard's interrupt, so only a flag. */
void keymap_switch(void)
{
    if (g_keymaps[s_map].latin >= 0) { s_latin = !s_latin; s_dead = 0; }
}

int keymap_on_latin(void) { return g_keymaps[s_map].latin >= 0 && s_latin; }
int keymap_has_latin(void) { return g_keymaps[s_map].latin >= 0; }

/* The mark on its own, for an accent key followed by space. */
static int mark_alone(int d)
{
    switch (d) {
    case D_GRAVE: return '`';
    case D_ACUTE: return 0xB4;
    case D_CIRC:  return '^';
    default:      return CH_DIAER;
    }
}

/* A vowel with a mark, by its Latin-1 number; 0 if there is no such
 * letter.  Rows: grave, acute, circumflex, diaeresis. */
static int with_mark(int d, int c)
{
    static const char vowels[] = "aeiouAEIOU";
    static const u8 cp[4][10] = {
        { 0xE0, 0xE8, 0xEC, 0xF2, 0xF9, 0xC0, 0xC8, 0xCC, 0xD2, 0xD9 },
        { 0xE1, 0xE9, 0xED, 0xF3, 0xFA, 0xC1, 0xC9, 0xCD, 0xD3, 0xDA },
        { 0xE2, 0xEA, 0xEE, 0xF4, 0xFB, 0xC2, 0xCA, 0xCE, 0xD4, 0xDB },
        { 0xE4, 0xEB, 0xEF, 0xF6, 0xFC, 0xC4, 0xCB, 0xCF, 0xD6, 0xDC },
    };
    int i;
    if (d == D_DIAER && c == 'y') return ch_from_latin1(0xFF);
    for (i = 0; vowels[i]; i++)
        if (vowels[i] == c) return ch_from_latin1(cp[d - 1][i]);
    return 0;
}

/* Caps Lock turns letters over, and only letters: the Swedish three, and
 * the Latin-1 ones, whose capitals sit 0x20 below (but not ß or ÿ, which
 * have none, and not the multiplication and division signs among them). */
static int caps(int c)
{
    if (c >= 'a' && c <= 'z') return c - 32;
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= CH_ARING_L && c <= CH_ODIA_L) return c - (CH_ARING_L - CH_ARING);
    if (c >= CH_ARING && c <= CH_ODIA) return c + (CH_ARING_L - CH_ARING);
    if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return c - 0x20;
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 0x20;
    if (c >= 0x430 && c <= 0x44F) return c - 0x20;          /* Cyrillic    */
    if (c >= 0x410 && c <= 0x42F) return c + 0x20;
    if (c >= 0x450 && c <= 0x45F) return c - 0x50;
    if (c >= 0x400 && c <= 0x40F) return c + 0x50;
    if (c == 0x490 || c == 0x102 || c == 0x218 || c == 0x21A) return c + 1;   /* Ґ Ă Ș Ț */
    if (c == 0x491 || c == 0x103 || c == 0x219 || c == 0x21B) return c - 1;
    return c;
}

/* What the key types on this keyboard, before accents are thought about:
 * a character, an accent key (1..4), or 0. */
static int lookup(int event)
{
    int m = keymap_on_latin() ? g_keymaps[s_map].latin : s_map;
    const u16 (*k)[KEYMAP_SCANS] = g_keymaps[m].keys;
    int sc = KEV_SCAN(event);
    int shift = (event & KEV_SHIFT) != 0;
    int c;

    if (sc >= KEYMAP_SCANS) return 0;

    /* The numeric keypad doubles as the arrow cluster on this laptop.
     * Without an E0 prefix those scancodes mean navigation, so they must
     * not also produce digits. */
    if (!(event & KEV_EXT) && sc >= 0x47 && sc <= 0x53) {
        if (sc == 0x4A || sc == 0x4E) return k[0][sc];      /* - and +     */
        return 0;
    }

    if (event & KEV_ALTGR) {
        c = shift ? k[3][sc] : 0;
        return c ? c : k[2][sc];         /* AltGr-nothing is nothing       */
    }

    c = k[shift][sc];
    if (c > D_DIAER && (event & KEV_CAPS)) {
        /* Caps Lock inverts whatever Shift did, for letters.  French and
         * Italian keep their accented letters on the number row and beside
         * P, where Shift gives a digit or a sign: those stay as they are. */
        int other = k[!shift][sc];
        if (caps(c) != c && (other == caps(c) || other == 0 || (c >= 'A' && c <= 'z') ||
                             (c >= CH_ARING && c <= CH_ODIA_L)))
            c = caps(c);
    }
    return c;
}

/* For Ctrl and its shortcuts.  On a keyboard with a second alphabet the
 * letter is taken from its Latin side, so Ctrl-S saves in Hebrew too. */
int keymap_key(int event)
{
    int c = lookup(event);
    if (g_keymaps[s_map].latin >= 0 && !keymap_on_latin() && !(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z')) {
        int was = s_latin;
        s_latin = 1;
        c = lookup(event);
        s_latin = was;
    }
    return c > D_DIAER ? c : 0;
}

/* Romaji to katakana as Japanese typing programs take it: Hepburn, with
 * the Kunrei and Nihon-shiki spellings too (si, ti, tu, hu, zi); thi and
 * dhi for the borrowed ティ and ディ.  What
 * was typed, and the one or two letters it becomes.  Sorted, so a prefix can be looked for. */
static const struct { char r[5]; u16 k[2]; } s_kana[] = {
    { "-", { 0x30FC, 0x0000 } },
    { "a", { 0x30A2, 0x0000 } },
    { "ba", { 0x30D0, 0x0000 } },
    { "be", { 0x30D9, 0x0000 } },
    { "bi", { 0x30D3, 0x0000 } },
    { "bo", { 0x30DC, 0x0000 } },
    { "bu", { 0x30D6, 0x0000 } },
    { "bya", { 0x30D3, 0x30E3 } },
    { "byo", { 0x30D3, 0x30E7 } },
    { "byu", { 0x30D3, 0x30E5 } },
    { "cha", { 0x30C1, 0x30E3 } },
    { "che", { 0x30C1, 0x30A7 } },
    { "chi", { 0x30C1, 0x0000 } },
    { "cho", { 0x30C1, 0x30E7 } },
    { "chu", { 0x30C1, 0x30E5 } },
    { "da", { 0x30C0, 0x0000 } },
    { "de", { 0x30C7, 0x0000 } },
    { "dhi", { 0x30C7, 0x30A3 } },
    { "di", { 0x30C2, 0x0000 } },
    { "do", { 0x30C9, 0x0000 } },
    { "du", { 0x30C5, 0x0000 } },
    { "dya", { 0x30C2, 0x30E3 } },
    { "dyo", { 0x30C2, 0x30E7 } },
    { "dyu", { 0x30C2, 0x30E5 } },
    { "e", { 0x30A8, 0x0000 } },
    { "fa", { 0x30D5, 0x30A1 } },
    { "fe", { 0x30D5, 0x30A7 } },
    { "fi", { 0x30D5, 0x30A3 } },
    { "fo", { 0x30D5, 0x30A9 } },
    { "fu", { 0x30D5, 0x0000 } },
    { "ga", { 0x30AC, 0x0000 } },
    { "ge", { 0x30B2, 0x0000 } },
    { "gi", { 0x30AE, 0x0000 } },
    { "go", { 0x30B4, 0x0000 } },
    { "gu", { 0x30B0, 0x0000 } },
    { "gya", { 0x30AE, 0x30E3 } },
    { "gyo", { 0x30AE, 0x30E7 } },
    { "gyu", { 0x30AE, 0x30E5 } },
    { "ha", { 0x30CF, 0x0000 } },
    { "he", { 0x30D8, 0x0000 } },
    { "hi", { 0x30D2, 0x0000 } },
    { "ho", { 0x30DB, 0x0000 } },
    { "hu", { 0x30D5, 0x0000 } },
    { "hya", { 0x30D2, 0x30E3 } },
    { "hyo", { 0x30D2, 0x30E7 } },
    { "hyu", { 0x30D2, 0x30E5 } },
    { "i", { 0x30A4, 0x0000 } },
    { "ja", { 0x30B8, 0x30E3 } },
    { "je", { 0x30B8, 0x30A7 } },
    { "ji", { 0x30B8, 0x0000 } },
    { "jo", { 0x30B8, 0x30E7 } },
    { "ju", { 0x30B8, 0x30E5 } },
    { "ka", { 0x30AB, 0x0000 } },
    { "ke", { 0x30B1, 0x0000 } },
    { "ki", { 0x30AD, 0x0000 } },
    { "ko", { 0x30B3, 0x0000 } },
    { "ku", { 0x30AF, 0x0000 } },
    { "kya", { 0x30AD, 0x30E3 } },
    { "kyo", { 0x30AD, 0x30E7 } },
    { "kyu", { 0x30AD, 0x30E5 } },
    { "la", { 0x30A1, 0x0000 } },
    { "le", { 0x30A7, 0x0000 } },
    { "li", { 0x30A3, 0x0000 } },
    { "lo", { 0x30A9, 0x0000 } },
    { "ltsu", { 0x30C3, 0x0000 } },
    { "ltu", { 0x30C3, 0x0000 } },
    { "lu", { 0x30A5, 0x0000 } },
    { "lya", { 0x30E3, 0x0000 } },
    { "lyo", { 0x30E7, 0x0000 } },
    { "lyu", { 0x30E5, 0x0000 } },
    { "ma", { 0x30DE, 0x0000 } },
    { "me", { 0x30E1, 0x0000 } },
    { "mi", { 0x30DF, 0x0000 } },
    { "mo", { 0x30E2, 0x0000 } },
    { "mu", { 0x30E0, 0x0000 } },
    { "mya", { 0x30DF, 0x30E3 } },
    { "myo", { 0x30DF, 0x30E7 } },
    { "myu", { 0x30DF, 0x30E5 } },
    { "n\'", { 0x30F3, 0x0000 } },
    { "na", { 0x30CA, 0x0000 } },
    { "ne", { 0x30CD, 0x0000 } },
    { "ni", { 0x30CB, 0x0000 } },
    { "no", { 0x30CE, 0x0000 } },
    { "nu", { 0x30CC, 0x0000 } },
    { "nya", { 0x30CB, 0x30E3 } },
    { "nyo", { 0x30CB, 0x30E7 } },
    { "nyu", { 0x30CB, 0x30E5 } },
    { "o", { 0x30AA, 0x0000 } },
    { "pa", { 0x30D1, 0x0000 } },
    { "pe", { 0x30DA, 0x0000 } },
    { "pi", { 0x30D4, 0x0000 } },
    { "po", { 0x30DD, 0x0000 } },
    { "pu", { 0x30D7, 0x0000 } },
    { "pya", { 0x30D4, 0x30E3 } },
    { "pyo", { 0x30D4, 0x30E7 } },
    { "pyu", { 0x30D4, 0x30E5 } },
    { "ra", { 0x30E9, 0x0000 } },
    { "re", { 0x30EC, 0x0000 } },
    { "ri", { 0x30EA, 0x0000 } },
    { "ro", { 0x30ED, 0x0000 } },
    { "ru", { 0x30EB, 0x0000 } },
    { "rya", { 0x30EA, 0x30E3 } },
    { "ryo", { 0x30EA, 0x30E7 } },
    { "ryu", { 0x30EA, 0x30E5 } },
    { "sa", { 0x30B5, 0x0000 } },
    { "se", { 0x30BB, 0x0000 } },
    { "sha", { 0x30B7, 0x30E3 } },
    { "she", { 0x30B7, 0x30A7 } },
    { "shi", { 0x30B7, 0x0000 } },
    { "sho", { 0x30B7, 0x30E7 } },
    { "shu", { 0x30B7, 0x30E5 } },
    { "si", { 0x30B7, 0x0000 } },
    { "so", { 0x30BD, 0x0000 } },
    { "su", { 0x30B9, 0x0000 } },
    { "sya", { 0x30B7, 0x30E3 } },
    { "syo", { 0x30B7, 0x30E7 } },
    { "syu", { 0x30B7, 0x30E5 } },
    { "ta", { 0x30BF, 0x0000 } },
    { "te", { 0x30C6, 0x0000 } },
    { "thi", { 0x30C6, 0x30A3 } },
    { "ti", { 0x30C1, 0x0000 } },
    { "to", { 0x30C8, 0x0000 } },
    { "tsu", { 0x30C4, 0x0000 } },
    { "tu", { 0x30C4, 0x0000 } },
    { "tya", { 0x30C1, 0x30E3 } },
    { "tyo", { 0x30C1, 0x30E7 } },
    { "tyu", { 0x30C1, 0x30E5 } },
    { "u", { 0x30A6, 0x0000 } },
    { "vu", { 0x30F4, 0x0000 } },
    { "wa", { 0x30EF, 0x0000 } },
    { "wo", { 0x30F2, 0x0000 } },
    { "xa", { 0x30A1, 0x0000 } },
    { "xe", { 0x30A7, 0x0000 } },
    { "xi", { 0x30A3, 0x0000 } },
    { "xo", { 0x30A9, 0x0000 } },
    { "xtsu", { 0x30C3, 0x0000 } },
    { "xtu", { 0x30C3, 0x0000 } },
    { "xu", { 0x30A5, 0x0000 } },
    { "xya", { 0x30E3, 0x0000 } },
    { "xyo", { 0x30E7, 0x0000 } },
    { "xyu", { 0x30E5, 0x0000 } },
    { "ya", { 0x30E4, 0x0000 } },
    { "yo", { 0x30E8, 0x0000 } },
    { "yu", { 0x30E6, 0x0000 } },
    { "za", { 0x30B6, 0x0000 } },
    { "ze", { 0x30BC, 0x0000 } },
    { "zi", { 0x30B8, 0x0000 } },
    { "zo", { 0x30BE, 0x0000 } },
    { "zu", { 0x30BA, 0x0000 } },
    { "zya", { 0x30B8, 0x30E3 } },
    { "zyo", { 0x30B8, 0x30E7 } },
    { "zyu", { 0x30B8, 0x30E5 } },
};

static int keymap_char_plain(int event);

/* ---- katakana from romaji (the jp keyboard, off its Latin side) ---------
 * Letters wait in s_rom until they spell a syllable; then the kana come
 * out, one now and any second one through keymap_more.  "nk" is ン then k,
 * "kk" is ッ then k; a letter that can never start a syllable goes out as
 * itself. */
static char s_rom[6];
static int  s_rn;
static u16  s_more[8];
static int  s_mh, s_mt;

static void more(int c) { if (s_mt - s_mh < 8) s_more[s_mt++ & 7] = (u16)c; }
int keymap_more(void) { return s_mh != s_mt ? s_more[s_mh++ & 7] : 0; }

static int kana_on(void)
{
    const char *c = g_keymaps[s_map].code;
    return c[0] == 'j' && c[1] == 'p' && !s_latin;
}

static void rom_shift(void)
{
    int i;
    for (i = 0; i < s_rn; i++) s_rom[i] = s_rom[i + 1];
    s_rn--;
}

/* Whatever is waiting, said now: a lone n as ン, the rest as letters. */
static void rom_flush(void)
{
    if (s_rn == 1 && s_rom[0] == 'n') more(0x30F3);
    else { int i; for (i = 0; i < s_rn; i++) more(s_rom[i]); }
    s_rn = 0;
}

/* Enter: what is waiting goes out first.  1 if anything did. */
static void han_out(void);
int keymap_preedit(void);
int keymap_settle(void)
{
    int had = s_rn || keymap_preedit();
    if (s_rn) rom_flush();
    if (keymap_preedit()) han_out();
    return had;
}

static void rom_add(int c)
{
    int i, j, exact, longer;
    if (s_rn < 5) { s_rom[s_rn++] = (char)c; s_rom[s_rn] = 0; }
    while (s_rn) {
        exact = -1; longer = 0;
        for (i = 0; i < (int)(sizeof s_kana / sizeof s_kana[0]); i++) {
            for (j = 0; j < s_rn && s_kana[i].r[j] == s_rom[j]; j++) { }
            if (j < s_rn) continue;
            if (!s_kana[i].r[j]) exact = i; else longer = 1;
        }
        if (exact >= 0) {
            more(s_kana[exact].k[0]);
            if (s_kana[exact].k[1]) more(s_kana[exact].k[1]);
            s_rn = 0;
            return;
        }
        if (longer) return;                          /* more letters to come */
        if (s_rom[0] == 'n') more(0x30F3);           /* n before a consonant */
        else if (s_rn >= 2 && s_rom[0] == s_rom[1]) more(0x30C3);   /* doubled: small tsu */
        else more(s_rom[0]);                         /* never a syllable */
        rom_shift();
    }
}

/* ---- Hangul from the 2-set layout (the kr keyboard, off its Latin side) --
 * Each key is a letter of a syllable; the syllable being made is held in
 * s_l, s_v, s_t (first consonant, vowel, last consonant) and goes out when
 * the next letter cannot belong to it.  A last consonant followed by a
 * vowel moves on to start the next syllable (han + a is ha + na), and a
 * doubled one gives up its second half.  Every step is kept, so backspace
 * takes back one letter at a time (keymap_unwind). */
static const char s_2set[26] = {        /* a..z: the letter as an index below */
    16, 47, 25, 22, 6, 8, 29, 38, 32, 34, 30, 50, 48, 43, 31, 35, 17, 0, 3, 20, 36, 28, 23, 27, 42, 26 };
/* A..Z with Shift: only these differ. */
static const char s_2set_up[26] = {
    16, 47, 25, 22, 7, 8, 29, 38, 32, 34, 30, 50, 48, 43, 33, 37, 18, 1, 3, 21, 36, 28, 24, 27, 42, 26 };
/* The letters U+3131.. as a first consonant (-1: never) and a last (0: never). */
static const s8 s_as_l[30] = { 0, 1, -1, 2, -1, -1, 3, 4, 5, -1, -1, -1, -1, -1, -1, -1, 6, 7, 8, -1, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18 };
static const u8 s_as_t[30] = { 1, 2, 3, 4, 5, 6, 7, 0, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 0, 18, 19, 20, 21, 22, 0, 23, 24, 25, 26, 27 };
static const u8 s_l_to_letter[19] = { 0, 1, 3, 6, 7, 8, 16, 17, 18, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29 };
static const struct { u8 t, k, to; } s_tt[] = {          /* last + letter = a doubled last */
    { 1, 20, 3 }, { 4, 23, 5 }, { 4, 29, 6 }, { 8, 0, 9 }, { 8, 16, 10 }, { 8, 17, 11 },
    { 8, 20, 12 }, { 8, 27, 13 }, { 8, 28, 14 }, { 8, 29, 15 }, { 17, 20, 18 } };
static const struct { u8 v, w, to; } s_vv[] = {          /* vowel + vowel = one vowel */
    { 8, 0, 9 }, { 8, 1, 10 }, { 8, 20, 11 }, { 13, 4, 14 }, { 13, 5, 15 }, { 13, 20, 16 }, { 18, 20, 19 } };
static const u8 s_t_letter[28] = { 0, 0, 1, 2, 3, 4, 5, 6, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 19, 20, 21, 22, 23, 25, 26, 27, 28, 29 };

static int s_l = -1, s_v = -1, s_t;
static struct { s8 l, v; u8 t; } s_hist[12];
static int s_hn;

static int hangul_on(void)
{
    const char *c = g_keymaps[s_map].code;
    return c[0] == 'k' && c[1] == 'r' && !s_latin;
}

/* What is being made, as one character, or 0. */
int keymap_preedit(void)
{
    if (s_l >= 0 && s_v >= 0) return 0xAC00 + (s_l * 21 + s_v) * 28 + s_t;
    if (s_l >= 0) return 0x3131 + s_l_to_letter[s_l];
    if (s_v >= 0) return 0x314F + s_v;
    return 0;
}

static void han_out(void)
{
    int c = keymap_preedit();
    if (c) more(c);
    s_l = s_v = -1; s_t = 0; s_hn = 0;
}

static void han_add(int k)                          /* k: 0..29 a consonant, 30..50 a vowel */
{
    u32 i;
    if (s_hn < 12) { s_hist[s_hn].l = (s8)s_l; s_hist[s_hn].v = (s8)s_v; s_hist[s_hn].t = (u8)s_t; s_hn++; }
    if (k < 30) {
        if (s_v < 0) {                              /* consonant after nothing, or after a consonant */
            if (s_l >= 0 || s_as_l[k] < 0) { han_out(); if (s_as_l[k] < 0) { more(0x3131 + k); return; } }
            s_l = s_as_l[k];
            return;
        }
        if (s_l < 0) { han_out(); s_l = s_as_l[k]; if (s_l < 0) { more(0x3131 + k); han_out(); } return; }
        if (!s_t) {
            if (s_as_t[k]) { s_t = s_as_t[k]; return; }
        } else
            for (i = 0; i < sizeof s_tt / sizeof s_tt[0]; i++)
                if (s_tt[i].t == s_t && s_tt[i].k == k) { s_t = s_tt[i].to; return; }
        han_out();
        s_l = s_as_l[k];
        if (s_l < 0) { more(0x3131 + k); han_out(); }
        return;
    }
    k -= 30;
    if (s_v < 0) { s_v = k; return; }               /* the vowel for a consonant, or a vowel alone */
    if (!s_t) {
        for (i = 0; i < sizeof s_vv / sizeof s_vv[0]; i++)
            if (s_vv[i].v == s_v && s_vv[i].w == k) { s_v = s_vv[i].to; return; }
        han_out();
        s_v = k;
        return;
    }
    {                                               /* the last consonant moves on */
        int t = s_t, move = s_t_letter[t];
        for (i = 0; i < sizeof s_tt / sizeof s_tt[0]; i++)
            if (s_tt[i].to == t) { s_t = s_tt[i].t; move = s_tt[i].k; break; }
        if (i == sizeof s_tt / sizeof s_tt[0]) s_t = 0;
        han_out();
        s_l = s_as_l[move];
        s_hist[0].l = (s8)s_l; s_hist[0].v = -1; s_hist[0].t = 0; s_hn = 1;   /* backspace leaves the consonant */
        s_v = k;
    }
}

/* What is being made, as letters (a Korean syllable; kana's Latin
 * letters still waiting), into out: how many. */
int keymap_pending(int *out, int max)
{
    int i, n = 0, c = hangul_on() ? keymap_preedit() : 0;
    if (c && max > 0) out[n++] = c;
    if (kana_on()) for (i = 0; i < s_rn && n < max; i++) out[n++] = s_rom[i];
    return n;
}

/* Let go of what is being made without sending it: the app already
 * has it, typed in as it was made. */
void keymap_drop(void)
{
    s_l = s_v = -1; s_t = 0; s_hn = 0;
    s_rn = 0;
}

/* Backspace while a syllable is being made: one letter back.  1 if so. */
int keymap_unwind(void)
{
    if (kana_on() && s_rn) { s_rom[--s_rn] = 0; return 1; }
    if (!hangul_on() || (s_l < 0 && s_v < 0)) return 0;
    if (s_hn) { s_hn--; s_l = s_hist[s_hn].l; s_v = s_hist[s_hn].v; s_t = s_hist[s_hn].t; }
    else { s_l = s_v = -1; s_t = 0; }
    return 1;
}

int keymap_char(int event)
{
    if (hangul_on()) {
        int c = lookup(event);
        if (c >= 'a' && c <= 'z') han_add(s_2set[c - 'a']);
        else if (c >= 'A' && c <= 'Z') han_add(s_2set_up[c - 'A']);
        else if (c) { han_out(); more(c); }
        return keymap_more();
    }
    if (kana_on()) {
        int c = lookup(event);
        if (c >= 'A' && c <= 'Z') c += 32;
        if ((c >= 'a' && c <= 'z') || c == '-' || (c == '\'' && s_rn)) rom_add(c);
        else if (c) { rom_flush(); more(c); }
        return keymap_more();
    }
    return keymap_char_plain(event);
}

static int keymap_char_plain(int event)
{
    int c = lookup(event), d = s_dead;

    if (!c) return 0;
    if (c <= D_DIAER) {                  /* an accent key                  */
        s_dead = c;
        if (d) { s_dead = (d == c) ? 0 : c; return mark_alone(d); }
        return 0;
    }
    if (!d) return c;
    s_dead = 0;
    if (c == ' ') return mark_alone(d);
    {
        int m = with_mark(d, c);
        return m ? m : c;                /* no such letter: just the key   */
    }
}

/* ---- choosing a keyboard --------------------------------------------- */
static int same(const char *a, const char *b)       /* either case        */
{
    for (; *a && *b; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return *a == *b;
}

int keymap_set(const char *code)
{
    int i;
    for (i = 0; i < KEYMAP_COUNT; i++)
        if (same(code, g_keymaps[i].code)) { s_map = i; s_dead = 0; s_latin = 0; s_rn = 0; s_l = s_v = -1; s_t = 0; return 1; }
    if (same(code, "gb")) return keymap_set("uk");
    if (same(code, "he")) return keymap_set("il");
    return 0;
}

const char *keymap_code(void) { return g_keymaps[s_map].code; }
int keymap_count(void) { return KEYMAP_COUNT; }
/* The i-th keyboard by its name, A to Z, for every list that shows them. */
static int by_name(int i)
{
    static int order[KEYMAP_COUNT], made;
    if (!made) {
        int a, b;
        for (a = 0; a < KEYMAP_COUNT; a++) order[a] = a;
        for (a = 1; a < KEYMAP_COUNT; a++)
            for (b = a; b > 0; b--) {
                const char *x = g_keymaps[order[b - 1]].name, *y = g_keymaps[order[b]].name;
                while (*x && *x == *y) { x++; y++; }
                if ((u8)*x <= (u8)*y) break;
                { int t = order[b]; order[b] = order[b - 1]; order[b - 1] = t; }
            }
        made = 1;
    }
    return order[i];
}

const char *keymap_code_at(int i) { return g_keymaps[by_name(i)].code; }
const char *keymap_name_at(int i) { return g_keymaps[by_name(i)].name; }
