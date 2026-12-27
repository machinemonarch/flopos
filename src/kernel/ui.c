/* ===========================================================================
 * ui.c -- keys for things that are not the command line.
 *
 * The line editor wants whole lines.  A menu or an editor wants single
 * keys, now, and sometimes which modifiers were held: Shift to select,
 * Ctrl for commands.  They come from the keyboard, or from the serial
 * line, where a terminal program spells special keys as escape sequences
 * -- ESC [ A for up, ESC [ 1 ; 2 C for Shift-Right, ESC [ 3 ~ for Delete --
 * and Ctrl-B as the single byte 2.  Telling a lone Escape from the start
 * of a sequence means waiting a moment after it to see what follows.
 * ===========================================================================
 */
#include "flopos.h"

static int serial_wait(void)
{
    u32 until = ms_now() + 40;
    int b;
    while ((b = serial_getc()) < 0 && (s32)(ms_now() - until) < 0) { }   /* safe across the 49-day wrap */
    return b;
}

static int from_serial(int *mods)
{
    int c = serial_getc(), b, p1 = 0, p2 = 0;

    if (c < 0) return -1;
    if (c == '\r' || c == '\n') return UK_ENTER;
    if (c == 8 || c == 127)     return UK_BKSP;
    if (c == '\t')              return UK_TAB;
    if (c >= 1 && c <= 26) { *mods |= KEV_CTRL; return 'a' + c - 1; }
    if (c != 27) return (c >= 32 && c < 127) ? c : -1;

    b = serial_wait();
    if (b != '[' && b != 'O') return UK_ESC;
    b = serial_wait();
    /* Numbers, then perhaps ";" and a modifier number, then a letter or ~. */
    while (b >= '0' && b <= '9') { p1 = p1 * 10 + (b - '0'); b = serial_wait(); }
    if (b == ';') {
        b = serial_wait();
        while (b >= '0' && b <= '9') { p2 = p2 * 10 + (b - '0'); b = serial_wait(); }
    }
    if (p2 == 2 || p2 == 4) *mods |= KEV_SHIFT;
    if (p2 == 5 || p2 == 6) *mods |= KEV_CTRL;
    if (p2 == 6) *mods |= KEV_SHIFT;
    switch (b) {
    case 'A': return UK_UP;
    case 'B': return UK_DOWN;
    case 'C': return UK_RIGHT;
    case 'D': return UK_LEFT;
    case 'H': return UK_HOME;
    case 'F': return UK_END;
    case 'Z': return UK_BTAB;
    case '~':
        switch (p1) {
        case 1: case 7: return UK_HOME;
        case 3: return UK_DEL;
        case 4: case 8: return UK_END;
        case 5: return UK_PGUP;
        case 6: return UK_PGDN;
        case 21:                         /* Ctrl-Shift-F10 from the wire: the HUD, as the keyboard does */
            if ((*mods & KEV_CTRL) && (*mods & KEV_SHIFT)) { extern volatile int g_hud_toggle; g_hud_toggle = 1; }
            return -1;
        }
        return -1;
    }
    return -1;
}

/* A key and the modifiers held with it, or -1 if nothing is waiting.
 * Ctrl with a letter comes back as the letter and M_CTRL. */
/* An app's keys are commands -- y, q, c -- unless it says it is taking
 * text: then they are what the keyboard types (Korean syllables, Hebrew).
 * As commands, a keyboard with a second alphabet gives its Latin letters,
 * so y leaves browzer on a Korean keyboard too. */
static int s_text_keys;

/* In an app taking text, a syllable being made (Korean; kana's Latin
 * letters) is typed into the app as it is made: each change takes the
 * old one back with backspaces and types the new.  So the app shows it,
 * and has it whatever key comes next.  s_shown: how many letters of it
 * the app has now; s_q: keys still to hand over. */
static int s_shown;
static int s_q[24], s_qh, s_qt;
static void q(int k) { if (s_qt - s_qh < 24) s_q[s_qt++ % 24] = k; }

void ui_keys_text(int on)
{
    if (!on && s_shown) { keymap_drop(); s_shown = 0; }
    s_text_keys = on;
}

/* After a key that changed what is being made: the old taken back, what
 * was finished, and the new, queued.  first: what keymap_char gave. */
static void retype(int first)
{
    int p[8], n, i, c;
    for (i = 0; i < s_shown; i++) q(UK_BKSP);
    if (first) q(first);
    while ((c = keymap_more()) != 0) q(c);
    n = keymap_pending(p, 8);
    for (i = 0; i < n; i++) q(p[i]);
    s_shown = n;
}

int ui_key_mods(int *mods)
{
    int ev, c;

    *mods = 0;
    static int enter_after;
    if (s_qh != s_qt) return s_q[s_qh++ % 24];
    if ((c = keymap_more()) != 0) return c;   /* the second kana of one key */
    if (enter_after) { c = enter_after; enter_after = 0; return c; }
    while ((ev = kbd_event()) >= 0) {
        *mods = ev & (KEV_SHIFT | KEV_CTRL | KEV_ALT);
        if (s_text_keys && !keymap_on_latin()) {  /* an app taking text: what is being made, typed in */
            int sc = KEV_SCAN(ev), plain = !(ev & (KEV_CTRL | KEV_ALT));
            if (sc == SC_BKSP && keymap_unwind()) { retype(0); if (s_qh != s_qt) return s_q[s_qh++ % 24]; continue; }
            if (plain && sc != SC_ENTER && sc != SC_BKSP && sc != SC_ESC && sc != SC_TAB && sc != SC_DEL &&
                sc != SC_UP && sc != SC_DOWN && sc != SC_LEFT && sc != SC_RIGHT &&
                sc != SC_PGUP && sc != SC_PGDN && sc != SC_HOME && sc != SC_END) {
                int had = s_shown, p[8];
                c = keymap_char(ev);
                if (had || keymap_pending(p, 8) || s_qh != s_qt) {
                    retype(c >= 32 && c != 127 ? c : 0);
                    *mods &= ~KEV_SHIFT;
                    if (s_qh != s_qt) return s_q[s_qh++ % 24];
                    continue;
                }
                if (c >= 32 && c != 127) { *mods &= ~KEV_SHIFT; return c; }
                continue;
            }
            if (s_shown) { keymap_drop(); s_shown = 0; }   /* any other key: the app has it already */
        }
        if (KEV_SCAN(ev) == SC_BKSP && keymap_unwind()) continue;   /* a letter of the syllable being made */
        if (keymap_preedit()) {                  /* a Korean syllable waits: out before any key that moves */
            int k = 0;
            switch (KEV_SCAN(ev)) {
            case SC_UP: k = UK_UP; break;  case SC_DOWN: k = UK_DOWN; break;
            case SC_LEFT: k = UK_LEFT; break;  case SC_RIGHT: k = UK_RIGHT; break;
            case SC_ESC: k = UK_ESC; break;  case SC_DEL: k = UK_DEL; break;
            case SC_TAB: k = (ev & KEV_SHIFT) ? UK_BTAB : UK_TAB; break;
            case SC_PGUP: k = UK_PGUP; break;  case SC_PGDN: k = UK_PGDN; break;
            case SC_HOME: k = UK_HOME; break;  case SC_END: k = UK_END; break;
            default: break;
            }
            if (k && keymap_settle()) { enter_after = k; return keymap_more(); }
        }
        switch (KEV_SCAN(ev)) {
        case SC_UP:    return UK_UP;
        case SC_DOWN:  return UK_DOWN;
        case SC_LEFT:  return UK_LEFT;
        case SC_RIGHT: return UK_RIGHT;
        case SC_ENTER:
            if (keymap_settle()) { enter_after = UK_ENTER; return keymap_more(); }
            return UK_ENTER;
        case SC_ESC:   return UK_ESC;
        case SC_BKSP:  return UK_BKSP;
        case SC_DEL:   return UK_DEL;
        case SC_TAB:   return (ev & KEV_SHIFT) ? UK_BTAB : UK_TAB;
        case SC_PGUP:  return UK_PGUP;
        case SC_PGDN:  return UK_PGDN;
        case SC_HOME:  return UK_HOME;
        case SC_END:   return UK_END;
        default: break;
        }
        if (ev & KEV_CTRL) {
            c = keymap_key(ev & ~KEV_CTRL);
            if (c >= 'A' && c <= 'Z') c += 32;
            if (c > 32 && c < 127) return c;
            continue;
        }
        if (!s_text_keys && keymap_has_latin() && !keymap_on_latin()) {
            c = keymap_key(ev);                  /* a command: the key's Latin letter */
            if (c >= 32 && c < 127) { *mods &= ~KEV_SHIFT; return c; }
            continue;
        }
        c = keymap_char(ev);
        if (c >= 32 && c != 127) { *mods &= ~KEV_SHIFT; return c; }
    }
    return from_serial(mods);
}

/* Without modifiers, for menus: a key pressed with Ctrl or Alt is not
 * one of theirs, so it is taken and ignored. */
int ui_key(void)
{
    int mods, k = ui_key_mods(&mods);
    if (k >= 0 && (mods & (KEV_CTRL | KEV_ALT))) return -1;
    return k;
}

/* ---- the clipboard: one for the shell and every program ------------------
 * Text as FLOPOS writes strings; kept until something else is copied. */
static char s_clip[4097];
static int  s_clip_n;

int clip_put(const char *t, int n)
{
    int i;
    if (n < 0) n = 0;
    if (n > 4096) n = 4096;
    for (i = 0; i < n; i++) s_clip[i] = t[i];
    s_clip[n] = 0;
    s_clip_n = n;
    return n;
}

int clip_get(char *out, int cap)
{
    int i, n = s_clip_n < cap - 1 ? s_clip_n : cap - 1;
    if (cap < 1) return 0;
    for (i = 0; i < n; i++) out[i] = s_clip[i];
    out[n] = 0;
    return n;
}
