/* ===========================================================================
 * app.h -- what an app on the floppy can ask of FLOPOS.
 *
 * An app is a flat program linked to run at APP_BASE, with a header at the
 * front saying what it is.  `write` with no built-in of that name makes
 * the kernel look for WRITE.APP on the floppy, read it into memory above
 * everything the kernel uses, and call its entry point with a table of
 * the kernel's services.  The app uses only those; it never links against
 * the kernel itself, so the kernel can change underneath it as long as
 * this table does not.  When the table has to change, APP_API_VERSION
 * goes up and older apps are refused with a reason rather than run blind.
 *
 * This header is included by apps and by the kernel's loader.  Everything
 * here that mirrors a kernel constant is checked against it when the
 * kernel is compiled, so the two cannot drift apart unnoticed.
 * ===========================================================================
 */
#ifndef APP_H
#define APP_H

#ifndef FLOPOS_H
typedef unsigned char       u8;
typedef unsigned short      u16;
typedef unsigned int        u32;
typedef signed int          s32;
typedef unsigned long long  u64;
#endif

#define APP_API_VERSION 31
#define APP_BASE        0x00C00000u      /* 12MB: three whole 4MB pages, the app's own */
#define APP_MAX         0x00C00000u      /* 12MB: code, data, buffers and the stack */
#define APP_STACK       0x00040000u      /* the top 256KB: its stack, and a page the system fills in */
#define APP_MORE_BASE   0x01800000u      /* 24MB: where memory it borrows appears (more) */
#define APP_MORE_MAX    0x00700000u      /* 7MB: the most there is to borrow */

typedef struct {
    char magic[8];                       /* "FLOPAPP" and a zero           */
    u32  api_version;
    u32  load_addr;                      /* APP_BASE                       */
    u32  image_end;                      /* where the file's bytes stop    */
    u32  bss_end;                        /* where its zeroed memory stops  */
    u32  entry;                          /* int app_main(const Api *, ...) */
    char name[16];
    u32  ro_end;                         /* code and constants end here: the whole pages before it are kept read-only */
} AppHeader;

typedef struct { u32 first, size; } AppFile;

/* In eax when an app or the script room stops on an overrun stack (its
 * canary): "STAK".  The kernel says so instead of "invalid opcode". */
#define STACK_SMASHED 0x4B415453u

/* The music player, as player_now tells it. */
typedef struct {
    u32 state;                           /* 0 stopped, 1 playing, 2 paused  */
    u32 track;                           /* its number on the disc          */
    u32 pos_ms, len_ms;                  /* len_ms 0: not known             */
    u32 drive;                           /* 1: the CD drive plays it itself */
    char why[64];                        /* why it stopped, if it was not asked to */
    u32 kind;                            /* 1 a CD's music, 2 a file        */
    char name[48];                       /* a file's name, or a song's title */
    u32 about;                           /* 1: len_ms is a guess            */
} PlayerNow;
#define PLAYER_PAUSE 2
#define PLAYER_STOP  3
#define PLAYER_NEXT  4
#define PLAYER_PREV  5
#define PLAYER_SEEK  6
#define PLAYER_BYTES_MAX 0x80000u        /* what player_file and player_bytes take at most (512 KB) */
/* The card's own loop, in bytes: when audio_queued says 0, this much may
 * still be on its way to the ear (three seconds at 22,050 mono). */
#define AUDIO_LOOP 65536u

/* A thing in the inventory, as inv_list and inv_stat give it.  The date
 * and time are as FAT12 keeps them: year-1980 in the top 7 bits of date,
 * then month (4 bits) and day (5); hours in the top 5 of time, then
 * minutes (6) and seconds/2 (5). */
typedef struct { char name[1024]; u8 folder; u16 date, time; u32 size; } InvItem;   /* name: up to 255 letters (FAT's most), a FLOPOS string */
#define INV_PATH 1024                    /* a path's longest, with its zero */

/* Colours: palette indices, the same ones the shell uses. */
#define A_TEXT    94                     /* PAL_TEXT + 22                  */
#define A_DIM     80                     /* PAL_TEXT + 8                   */
#define A_BRIGHT  130                    /* PAL_BRIGHT + 26                */
#define A_ACCENT  158                    /* PAL_ACCENT + 22                */
#define A_GREY    242                    /* PAL_GREY + 10                  */
#define A_CYAN    45                     /* PAL_CYAN: browzer's name */
#define A_NEON    184                    /* 184..199: the frame's loop of colours, which turns by itself */
#define A_NEON_N  16
#define A_KEY     55                     /* PAL_KEY: a key to press, green */
#define A_CREAM   48                     /* fixed colours, whatever the mood: cream, for text */
#define A_OLIVE   49                     /* a dim gold, for quiet text      */
#define A_GOLD    50
#define A_EMBER   51                     /* a deep red                      */
#define A_GREEN_D 52                     /* a dark green, to lie behind text */
#define A_ON      53                     /* PAL_ON: a setting that is on, green */
#define A_RED     54                     /* PAL_RED                         */
#define A_KEYMARK "\1"                    /* in text: green on, or off again */
#define A_BANANA  254                    /* PAL_BANANA + 6                 */
#define A_PAPER   65                     /* a window's own background      */
#define A_HILITE  236                    /* a highlighted row              */
#define A_SELECT  140                    /* selected text, behind it       */
#define A_RAMP    200                    /* 200..231, in a terminal (win_ember(3)) only: green, yellow, red */
#define A_RAMP_N  32

/* How a character in a window is drawn, beyond its colour. */
#define AT_BOLD      0x01
#define AT_ITALIC    0x02
#define AT_UNDERLINE 0x04

/* Frame pieces: a code with the arms it puts out in its low bits. */
#define A_FR_H    0x9C
#define A_FR_V    0x93
#define A_FR_TL   0x9A
#define A_FR_TR   0x96
#define A_FR_BL   0x99
#define A_FR_BR   0x95
#define A_FR_TEE_L 0x9B
#define A_FR_TEE_R 0x97

/* Past one byte (in Unicode's private use), what a DOS text's art needs
 * (lib/textfile makes them): a frame piece whose high four bits say which
 * of its arms are double; m eighths of a cell filled from the foot, the
 * left, the top or the right (+ 0x00, 0x10, 0x20, 0x30, + m); a cell's
 * quarters (+ 1 top left, 2 top right, 4 and 8 below). */
#define A_CH_BOXES    0xF100
#define A_CH_PART     0xF200
#define A_CH_QUARTERS 0xF300
#define A_CH_LETTER   0xF400             /* + n: the app's own letter n (letters) */

/* The Swedish letters, as the keyboard produces them and the font draws them. */
#define A_CH_ARING   0x80                /* Å */
#define A_CH_ADIA    0x81                /* Ä */
#define A_CH_ODIA    0x82                /* Ö */
#define A_CH_ARING_L 0x86                /* å */
#define A_CH_ADIA_L  0x87                /* ä */
#define A_CH_ODIA_L  0x88                /* ö */
#define A_CH_FILL    0xB3                /* a whole cell, filled          */
#define A_CH_BAR     0xA0                /* a bar's piece: filled, a little air above */
#define A_OLIVE      49                  /* a dim gold                    */

/* The other keyboards' letters (German, French, Spanish, Italian, the
 * pound): from 0xB4 up a letter's code is its Latin-1 number, é is 0xE9.
 * Six signs whose Latin-1 numbers fall among the frames get these: */
#define A_CH_IEXCL   0x8A                /* inverted exclamation          */
#define A_CH_POUND   0x8B
#define A_CH_EURO    0x8C
#define A_CH_SECTION 0x8D
#define A_CH_DIAER   0x8E                /* a diaeresis on its own        */
#define A_CH_DEGREE  0x8F
#define A_CH_LATIN   0xB4

/* Which Latin-1 numbers the font draws; the kernel checks these against
 * the font when it is built. */
#define A_LATIN_MASK0 0x8031019Au
#define A_LATIN_MASK1 0x9F5EFFF7u
#define A_LATIN_MASK2 0x9F5EFFF7u

/* Characters past one byte (Romanian, Cyrillic, Hebrew) are their
 * Unicode numbers, from 0x100 up.  In a string such a character is four
 * bytes: A_CH_WIDE_ESC, then the number in three bytes of seven bits, each
 * with its top bit set.  The kernel's win_text and format understand them;
 * a_ch_next and a_ch_put read and write them. */
#define A_CH_WIDE     0x100
#define A_CH_WIDE_ESC 0x1F

static inline int a_ch_next(const char **ps)
{
    const unsigned char *p = (const unsigned char *)*ps;
    int c = p[0];
    if (!c) return 0;
    if (c == A_CH_WIDE_ESC && (p[1] & 0x80) && (p[2] & 0x80) && (p[3] & 0x80)) {
        *ps += 4;
        return ((p[1] & 0x7F) << 14) | ((p[2] & 0x7F) << 7) | (p[3] & 0x7F);
    }
    *ps += 1;
    return c;
}

static inline int a_ch_put(char *d, int c)
{
    if (c < A_CH_WIDE) { d[0] = (char)c; return 1; }
    d[0] = A_CH_WIDE_ESC;
    d[1] = (char)(0x80 | ((c >> 14) & 0x7F));
    d[2] = (char)(0x80 | ((c >> 7) & 0x7F));
    d[3] = (char)(0x80 | (c & 0x7F));
    return 4;
}

/* A character as its Unicode number (the euro as 0x20AC), or 0 if it is
 * not a letter or sign of the ones above.  A wide one is its own number. */
static inline unsigned a_unicode(int c)
{
    static const unsigned short moved[6] = { 0xA1, 0xA3, 0x20AC, 0xA7, 0xA8, 0xB0 };
    if (c >= A_CH_WIDE && c < 0x10000) return (unsigned)c;
    c &= 0xFF;
    switch (c) {
    case A_CH_ARING: return 0xC5;   case A_CH_ADIA: return 0xC4;   case A_CH_ODIA: return 0xD6;
    case A_CH_ARING_L: return 0xE5; case A_CH_ADIA_L: return 0xE4; case A_CH_ODIA_L: return 0xF6;
    }
    if (c >= A_CH_IEXCL && c <= A_CH_DEGREE) return moved[c - A_CH_IEXCL];
    if (c >= A_CH_LATIN) return (unsigned)c;
    return 0;
}

/* The other way: a Unicode number as a character, or 0.  Past one byte
 * every number (up to 0xFFFF) is kept, whether the font draws it or not:
 * a letter it lacks shows as '?' and still goes back out as it came. */
static inline int a_from_unicode(unsigned cp)
{
    static const unsigned mask[3] = { A_LATIN_MASK0, A_LATIN_MASK1, A_LATIN_MASK2 };
    switch (cp) {
    case 0xC5: return A_CH_ARING;   case 0xC4: return A_CH_ADIA;   case 0xD6: return A_CH_ODIA;
    case 0xE5: return A_CH_ARING_L; case 0xE4: return A_CH_ADIA_L; case 0xF6: return A_CH_ODIA_L;
    case 0xA1: return A_CH_IEXCL;   case 0xA3: return A_CH_POUND;  case 0x20AC: return A_CH_EURO;
    case 0xA7: return A_CH_SECTION; case 0xA8: return A_CH_DIAER;  case 0xB0: return A_CH_DEGREE;
    }
    if (cp >= A_CH_WIDE && cp < 0x10000 && cp != 0x20AC) return (int)cp;
    if (cp < A_CH_LATIN || cp > 0xFF) return 0;
    return (mask[(cp - 0xA0) / 32] >> ((cp - 0xA0) % 32) & 1) ? (int)cp : 0;
}

/* Keys, as key() returns them; anything else is the character itself.
 * They sit past the last Unicode number, so no character is ever one. */
#define K_UP    0x110001
#define K_DOWN  0x110002
#define K_LEFT  0x110003
#define K_RIGHT 0x110004
#define K_ENTER 0x110005
#define K_ESC   0x110006
#define K_BKSP  0x110007
#define K_TAB   0x110008
#define K_BTAB  0x110009
#define K_PGUP  0x11000A
#define K_PGDN  0x11000B
#define K_HOME  0x11000C
#define K_END   0x11000D
#define K_DEL   0x11000E
#define M_SHIFT 0x0200
#define M_CTRL  0x0400
#define M_ALT   0x0800

/* What a connection turned out to be (conn_info). */
typedef struct {
    int  secure, pq, checked, untrusted;
    int  wanted_cert;                    /* it asked for ours, then refused: its alert */
    char who[48];                        /* the authority that vouched      */
    char cipher[24];
    int  version;                        /* TLS 12 or 13                    */
    char kex[40];                        /* how the keys were agreed        */
    char site[48];                       /* whose certificate (org or name) */
    char from[12], until[12];            /* its dates, YYYY-MM-DD           */
    char key[16];                        /* its key: "RSA 2048", "ECDSA P-256" */
} ConnInfo;

typedef struct {
    u32 version;

    /* A window over the terminal, in character cells. */
    int  (*win_open)(int w, int h);
    void (*win_close)(void);
    int  (*win_width)(void);
    int  (*win_height)(void);
    void (*win_put)(int x, int y, int ch, u8 fg, u8 bg, u8 attr);
    int  (*win_text)(int x, int y, const char *t, u8 fg, u8 bg);
    void (*win_band)(int y, int x0, int x1, u8 bg);
    void (*win_frame)(const char *title, u8 fg);
    int  (*screen_cols)(void);
    int  (*screen_rows)(void);

    /* The scrolling terminal, for apps that only print. */
    void (*print)(const char *t);
    void (*newline)(void);
    void (*colour)(u8 c);

    /* Keys, time, and keeping the machine alive while waiting. */
    int  (*key)(int *mods);              /* -1 if nothing is waiting       */
    void (*pump)(int draw_now);
    u32  (*ms)(void);

    /* Files on the floppy.  Writing is in place only: a file keeps the
     * size it was made with, and is written exactly that long. */
    int  (*file_find)(const char *name, AppFile *f);
    int  (*file_read)(const AppFile *f, u8 *buf, u32 max);
    int  (*file_write)(const AppFile *f, const u8 *buf);
    void (*file_each)(void (*fn)(const char *name, u32 size, void *ctx), void *ctx);

    /* Text. */
    void (*format)(char *out, u32 cap, const char *fmt, ...);

    /* ---- version 2 ------------------------------------------------------ */
    const char *(*os_version)(void);     /* "1.15.0"                        */
    void (*putc)(int c);                 /* one character to the terminal   */
    void (*plain)(int on);               /* the terminal: lines left alone  */
    void (*wire)(const char *t);         /* down the serial cable, if any   */

    /* The network.  net_online brings the card up and finds an address
     * if it has to.  One connection at a time: conn_open looks the host
     * up, connects, and if secure agrees on keys and makes the server
     * prove who it is, telling note how it is going.  On failure,
     * conn_why() is a whole sentence to show.  conn_read returns bytes,
     * 0 when the other end has finished, -1 when it went quiet for
     * wait_ms, -2 when it broke.  An Esc that waits to be read stops
     * whichever of these is under way, or the next one asked for, at
     * once: it fails (conn_read: -1), the connection is closed, conn_why()
     * is "Stopped.", and the Esc is still there to read.  conn_read for
     * no bytes takes nothing and only says whether one waits (-1).  conn_check(0) lets the next secure
     * connection through without the proof, for "go there anyway".  secure 3: secure, for a
     * request without cookies, which never goes on from a ticket of one with them (tls.c). */
    int  (*net_online)(void);
    int  (*conn_open)(const char *host, u16 port, int secure, void (*note)(const char *t));
    int  (*conn_write)(const u8 *d, int n);
    int  (*conn_read)(u8 *b, int n, int wait_ms);
    void (*conn_close)(void);
    const char *(*conn_why)(void);
    void (*conn_info)(ConnInfo *ci);
    void (*conn_check)(int on);

    /* ---- version 3 ------------------------------------------------------ */
    /* Recorded sound: 8-bit unsigned mono samples, queued and played by
     * the Sound Blaster.  audio_open asks for a rate and returns the one
     * it got (0: no card that plays samples).  The queue holds about six
     * seconds; audio_write takes what fits and says how much that was. */
    int  (*audio_open)(int rate);
    int  (*audio_space)(void);
    int  (*audio_queued)(void);
    int  (*audio_write)(const u8 *p, int n);
    void (*audio_close)(void);

    /* ---- version 4 ------------------------------------------------------ */
    /* A refill routine for the queue above, called by the system timer --
     * at interrupt time, the way the Mac's Sound Manager called its
     * players' -- whenever the queue has room, whatever the app is doing
     * meanwhile.  It may use audio_space, audio_queued, audio_write and
     * ms, and its own memory; nothing else.  It should come back within
     * about 4 ms, so no frame of the screen waits long on it; it is called
     * again, a thousand times a second, while there is room.  The floating-point unit is saved around it.  0 stops it;
     * audio_close stops it too. */
    void (*audio_feeder)(void (*fn)(void));

    /* ---- version 5 ------------------------------------------------------ */
    /* Listening: the card records instead of playing (never both at
     * once).  source is 1 for the line-in socket, 0 for the microphone;
     * audio_listen returns the rate it got, 0 if it cannot.  What comes
     * in is kept for about six seconds: audio_heard hands over up to max
     * samples of it, oldest first, and says how many.  audio_close ends
     * it. */
    int  (*audio_listen)(int rate, int source);
    int  (*audio_heard)(u8 *out, int max);

    /* ---- version 6 ------------------------------------------------------ */
    /* The inventory: the one folder on the floppy that is the user's, and
     * everything below it.  Here files and folders are really made,
     * changed, moved and removed; any other computer sees them as plain
     * files in a folder called INVENTORY.  A path is names with / between
     * them, down from that folder ("" is the folder itself, "NOTES/A.MD"
     * a file in a folder); a name is up to 255 letters, none of
     * \ / : * ? " < > |; folders go seven deep.  No path can leave the
     * inventory.  Each call that can fail returns 0 (or -1 where it
     * returns a count), and inv_why() is then a sentence to show.
     *
     * inv_list calls fn for each thing in a folder and returns how many;
     * fn must not call the inventory itself.  inv_write makes the file or
     * replaces it, at exactly n bytes.  inv_remove takes a file, or a
     * folder with nothing in it.  inv_move renames, moves, or both: `to`
     * is the whole new path.  inv_room is the bytes free on the floppy. */
    int  (*inv_list)(const char *dir, void (*fn)(const InvItem *it, void *ctx), void *ctx);
    int  (*inv_stat)(const char *path, InvItem *it);
    int  (*inv_read)(const char *path, u8 *buf, u32 max);
    int  (*inv_write)(const char *path, const u8 *buf, u32 n);
    int  (*inv_mkdir)(const char *path);
    int  (*inv_remove)(const char *path);
    int  (*inv_move)(const char *from, const char *to);
    u32  (*inv_room)(void);
    const char *(*inv_why)(void);

    /* What to run when this app has left: an app's name and its words,
     * as they would be typed ("scribe NOTES/A.MD"; a word in "..." keeps
     * its spaces).  That is how one app hands over to another; only apps
     * can be named.  The next app's inv_ calls go to the drive this one's
     * went to last (inv_drive). */
    void (*then)(const char *command);

    /* ---- version 7 ---- */
    /* The frames' turning colours instead of neon, until the app leaves or
     * turns it off: 1 red, gold and green, with keys in yellow instead of
     * green; 2 ice: cyan, teal and blue, a glint of silver, black. */
    void (*win_ember)(int on);

    /* ---- version 8: sealing and opening ---- */
    /* A passphrase made into a 32-byte key: PBKDF2-HMAC-SHA256 over the
     * salt, iters times (the more, the dearer each guess).  Then sealing:
     * out gets n bytes and tag 16; anything altered afterwards, or the
     * wrong key, makes crypt_open return 0 and give nothing.  A nonce
     * must never be used twice with one key.  alg is CRYPT_*. */
    void (*crypt_key)(const char *pass, const u8 *salt, u32 slen, u32 iters, u8 key[32]);
    void (*crypt_seal)(int alg, const u8 key[32], const u8 nonce[12], const u8 *aad, u32 alen,
                       const u8 *in, u32 n, u8 *out, u8 tag[16]);
    int  (*crypt_open)(int alg, const u8 key[32], const u8 nonce[12], const u8 *aad, u32 alen,
                       const u8 *in, u32 n, const u8 tag[16], u8 *out);
    void (*random)(u8 *out, u32 n);          /* bytes nobody can guess */
    /* ---- version 9: the clock, and the font's letters ---- */
    /* The date and time: year less 2000, month, day, hour, minute, second.
     * 0 if the clock cannot be read. */
    int  (*clock)(u8 out[6]);
    /* A letter's shape, for a program that makes a picture: five columns,
     * bit 0 at the top, eight rows.  0 if the font has no such letter. */
    int  (*glyph)(int ch, u8 cols[5]);
    /* ---- version 10: the script room ---- */
    /* A room of its own for a page's JavaScript (room.h): room_open loads
     * it; room_task hands it a task and waits for the answer (its length,
     * or -1 if the room had to be stopped, and room_why says why; it must
     * then be opened again).  While it works, the room's requests come to
     * door(buf, len, cap): the request is in buf, the answer goes there
     * too, and door returns its length, or -1. */
    int  (*room_open)(void);
    int  (*room_task)(const u8 *task, u32 len, u8 *answer, u32 cap, u32 ms,
                      int (*door)(u8 *buf, u32 len, u32 cap), u8 *door_buf, u32 door_cap);
    const char *(*room_why)(void);

    /* ---- version 11: the sound to itself ---- */
    /* hush(1): no background music while this app runs; hush(3): no key
     * sounds either, for sound that must not be disturbed (a tape being
     * written or read).  hush(0) lets them back; leaving the app does too. */
    void (*hush)(int on);

    /* ---- version 12: sealed media, and the floppy's size ---- */
    /* AES-128 in CBC mode, undone: n bytes (a multiple of 16) from in to
     * out, which may be the same.  For radio sealed that way (HLS).  It
     * cannot tell a wrong key; the caller judges what comes out. */
    void (*crypt_cbc)(const u8 key[16], const u8 iv[16], const u8 *in, u32 n, u8 *out);
    /* The bytes the floppy holds for files, in all (inv_room is what is free). */
    u32  (*inv_size)(void);

    /* ---- version 13: one clipboard for every program ---- */
    /* Text as FLOPOS writes strings (a_ch_next reads it).  clip_put keeps
     * n bytes (at most 4096); clip_get copies it out, ended with a 0, and
     * returns its length. */
    int  (*clip_put)(const char *t, int n);
    int  (*clip_get)(char *out, int cap);

    /* ---- version 16: hard disks, for DECREASEMEHERE ---- */
    /* What is at disk dev (0..3: first channel's master and slave, then
     * the second's): its size in sectors, its name (cap bytes, at most
     * 48), and whether anything is written at its start.  0: no disk. */
    int  (*hd_probe)(int dev, u32 *sectors, char *model, int cap, int *used);
    /* Retired in version 26 (DECREASEMEHERE installs by itself, with
     * hd_sectors): they answer 0 and "". */
    int  (*hd_install)(int dev, void (*note)(int stage, int pct));
    const char *(*hd_why)(void);

    /* ---- version 17: text or commands ---- */
    /* 1 while the app takes text (a name, an address, a document): keys
     * are what the keyboard types.  0, the default, while keys are
     * commands: on a keyboard with a second alphabet (Korean, Hebrew,
     * Bulgarian ...) a letter key gives its Latin letter, so y is y. */
    void (*keys_text)(int on);

    /* ---- version 18: the tab store ---- */
    /* Up to 3 MB kept outside the app, in things numbered 0..15 (browzer's
     * tabs).  tabs_write puts n bytes at offset at: 0 starts the thing
     * again (n 0 empties it), anything else must be where it ends; 1 if
     * it went, 0 if the store is full.  tabs_read copies up to n from at,
     * and says how many.  Empty each time an app starts. */
    int  (*tabs_write)(int id, u32 at, const u8 *p, u32 n);
    u32  (*tabs_read)(int id, u32 at, u8 *out, u32 n);

    /* ---- version 19: stereo ---- */
    /* audio_stereo(1) before audio_open: audio_write then takes left and
     * right bytes by turns.  Returns 0 if the card plays mono only. */
    int  (*audio_stereo)(int on);

    /* ---- version 20: music CDs ---- */
    /* A track on the CD ("CD:Track 03.cda", as inv_list shows them): where
     * it begins and its length, in blocks of 2352 bytes.  0: inv_why says. */
    int  (*cd_track)(const char *path, u32 *lba, u32 *blocks);
    /* n (1..16) blocks of the music from lba into out: 16-bit left and
     * right by turns, 44100 a second.  n when they came; 0 when this
     * drive will not hand music over (cd_play then); -1, inv_why says. */
    int  (*cd_music)(u32 lba, int n, u8 *out);
    /* The drive plays blocks from lba by itself, down its own wire to the
     * sound card; blocks 0 stops it.  1 when it took the order. */
    int  (*cd_play)(u32 lba, u32 blocks);

    /* ---- version 21: the music player ---- */
    /* It plays on whatever app is open (the HUD shows it, and takes its
     * keys).  player_cd: a track on the CD ("CD:Track 03.cda") and those
     * after it; 0, inv_why says why.  player_key: PLAYER_PAUSE (pause or
     * play on), _STOP, _NEXT, _PREV, or _SEEK with arg milliseconds (less
     * than 0: back).  player_now: how it is going. */
    int  (*player_cd)(const char *path);
    void (*player_key)(int what, int arg);
    void (*player_now)(PlayerNow *out);

    /* ---- version 22: the music player plays files ---- */
    /* player_file: a recording or a song from the drive the inv_ calls go
     * to (inv_drive), floppy or disk (up
     * to 512 KB read first, a bigger one as it plays; a song over 512 KB
     * up to 7 MB while no page runs scripts) or a CD (read as it plays,
     * then the folder's others); 0, inv_why says why.  player_bytes: one already in memory (up to 512
     * KB), with the name to show; 0 if it is too big. */
    int  (*player_file)(const char *path);
    int  (*player_bytes)(const u8 *p, u32 n, const char *name);

    /* ---- how much is where ---- */
    /* The disc in the CD drive: the bytes of its files (0: none), its
     * tracks of music and their playing time in seconds.  0: no disc to
     * read, inv_why says why. */
    int  (*cd_size)(u32 *bytes, u32 *tracks, u32 *secs);
    /* 1 when FLOPOS started from a hard disk: the inventory is there, and
     * inv_room and inv_size are that disk's, not the floppy's. */
    int  (*disk_hard)(void);

    /* ---- version 24 ---- */
    /* Retired in version 26, as hd_install: they answer 0. */
    int  (*hd_flopos)(int dev);
    int  (*hd_upgrade)(int dev, void (*note)(int stage, int pct));
    /* A drive's room, for the inventory: which 0 the floppy (known while
     * FLOPOS runs from it; run from the hard disk, as last looked), 1 the
     * hard disk FLOPOS is on.  1 and the free and whole bytes when it is
     * there to say; 0 when not.  2: run from the hard disk, look at the
     * floppy now (it spins up for a moment).  3: the drive inv_drive
     * points at now.  In bytes, at most 4 GB less a byte; which | 4: in
     * sectors of 512 bytes, for a card that holds more.  3 | 8: the free
     * sectors, and in total how many sectors a cluster is, the least a
     * file or folder takes there (0 from a system before 2.0).  The CD's
     * is cd_size. */
    int  (*disk_space)(int which, u32 *free_bytes, u32 *total);
    /* A file, or a folder with all in it, from the inventory or a CD to a
     * new name in the inventory, a piece at a time; note: the file being
     * written and how far, in per cent.  0 and inv_why when not. */
    int  (*inv_copy)(const char *from, const char *to, void (*note)(const char *name, int pct));
    /* Retired in version 26: it answers "". */
    const char *(*hd_now)(void);

    /* ---- version 26: DECREASEMEHERE installs by itself ---- */
    /* n (1..128) whole sectors of hard disk dev from sector lba, read into
     * buf (write 0) or written from it (write 1), the disk FLOPOS runs
     * from too.  hd_floppy: n sectors of the floppy, read: the one FLOPOS
     * started from, or the one in the drive when it started from a hard
     * disk (-1 there: the drive is empty, asked with lba 0).  Only
     * DECREASEMEHERE may; 1 when it worked. */
    int  (*hd_sectors)(int dev, u32 lba, int n, u8 *buf, int write);
    int  (*hd_floppy)(u32 lba, int n, u8 *buf);

    /* ---- version 27: the inventory's two drives ---- */
    /* n bytes of a file in the inventory or on a CD from `from` on, a
     * multiple of 2048; buf holds n rounded up to a multiple of 2048.  How
     * many came (fewer at the file's end), or -1 and inv_why. */
    int  (*inv_read_at)(const char *path, u32 from, u8 *buf, u32 n);
    /* A file from elsewhere into the inventory as `to`, size bytes: fill(n)
     * puts the next n (32 KB, the last fewer) in buf, which holds 32 KB, and
     * returns n; anything else stops it, and nothing is left behind.  size
     * ~0u: not known; fill returns how many came, fewer than n only at the
     * end, and the disk running out of room stops it.  fill
     * may read (not write) with the other inv_ calls.  note as inv_copy's.
     * 1 done, 0 not (inv_why). */
    int  (*inv_pipe)(const char *to, u32 size, u8 *buf, int (*fill)(u32 n), void (*note)(const char *name, int pct));
    /* Which drive this app's inv_ calls go to from now on: 0 the one FLOPOS
     * started from, 1 the other (the hard disk's FAT partition when it
     * started from the floppy, the floppy when it started from the hard
     * disk; INVENTORY.APP's, OWL.APP's and
     * BROWZER.APP's alone).  It is looked at: the answer is how
     * many floppies have been swapped so far (another number than before:
     * another floppy), or -1 when it cannot be read.  d | 2: a floppy's
     * first sectors are read again now, as before a write.  4: which drive
     * the calls go to now, unlooked (an app handed over to, then's). */
    int  (*inv_drive)(int d);

    /* ---- version 28: books ---- */
    /* Deflate (RFC 1951), as zip files and PDFs keep their pieces: n
     * bytes from in unpacked into out, at most cap.  The bytes made, or
     * -1 if it is broken or does not fit (then out holds what did fit,
     * whole blocks of it).  It is the unpacker the system loads apps
     * with; there is no second one. */
    int  (*inflate)(const u8 *in, u32 n, u8 *out, u32 cap);
    /* A picture in the window: w x h colours (palette indices), a row
     * after another, put at pixel x, y from the window's top-left corner
     * and cut at its edges.  It is drawn over the cells, again whenever
     * something under it is, from pix itself: change pix, then call
     * again to have it shown.  pix 0 takes it away; so does closing the
     * window.  h below 0: a picture -h high in which colour 0 lets the
     * cells under it show (the window's cells are all drawn again).
     * Returns the window's size in pixels, width << 16 | height
     * (800 x 600 on the big screen); w 0 and pix 0 only ask that. */
    int  (*win_picture)(int x, int y, int w, int h, const u8 *pix);
    /* The app's own colours: n palette entries from first, which must lie
     * in A_PAL_APP .. A_PAL_APP + A_PAL_APP_N - 1 (the background's, which
     * a whole-screen window hides), three bytes each, red, green and blue
     * from 0 to 63.  The background's own come back when the app leaves. */
    void (*palette)(int first, int n, const u8 *rgb);

    /* ---- version 29: DOS text ---- */
    /* Letters the system font lacks, the app's own, drawn as A_CH_LETTER
     * + 0 .. n - 1 (at most 256) until it leaves or calls again; n 0
     * forgets them.  32 bytes each, kept in the app's memory: the easy
     * face's eleven rows (u16, two bits a pixel, column 0 lowest), then
     * five columns of the large face and four of the small (bit 0 at the
     * top), and one spare.  tools/build/mkfont.py makes them. */
    void (*letters)(const u8 *art, int n);

    /* ---- version 30: memory to borrow ---- */
    /* bytes of memory beyond the app's own, at APP_MORE_BASE, all zero:
     * the script room's, which stands idle while no page runs scripts
     * (asking unloads an idle room).  Asking again for more keeps what is
     * there; 0 gives it all back (as leaving does).  Returns how many it
     * has now, a multiple of 4 KB, APP_MORE_MAX at most; 0: this machine
     * has none to lend (under 31 MB); 1: it is in use (a page's scripts
     * at work, or a big song in the music player).  It is wiped when lent
     * and when given back, and reaching past its end closes the app.  The
     * system takes no pointer into it: copy to the app's own memory what
     * is handed to any other call. */
    u32  (*more)(u32 bytes);

    /* ---- version 31: does the certificate still stand? ---- */
    /* Every secure connection that proved itself has also had its
     * certificate, and its authorities' above it, asked about: withdrawn
     * ones never get as far as the app (conn_open fails, conn_why says
     * why).  This says how the open connection's was found to stand, as
     * words for after "Whether it still stands: " -- "a stapled answer",
     * "the authority's list", "the authority, asked", "remembered", "its
     * authority gives nobody to ask", or "not checked" (no proof was
     * asked for, or there is no secure connection) -- at most cap bytes
     * with the 0.  Returns 0 for "not checked", else 1 to 5 in that
     * order. */
    int  (*conn_standing)(char *out, int cap);
} Api;

#define A_PAL_APP   1                    /* the colours an app may set (palette) */
#define A_PAL_APP_N 40

#define CRYPT_CHACHA20_POLY1305 0        /* 256-bit key                     */
#define CRYPT_AES256_GCM        1        /* 256-bit key                     */
#define CRYPT_AES128_GCM        2        /* the first 16 bytes of the key   */

typedef int (*AppMain)(const Api *api, int argc, char **argv);

#endif
