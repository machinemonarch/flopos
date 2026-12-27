/* ===========================================================================
 * player.h -- the music player's box, as the kernel and the player see it.
 * (Included by both: keep it to plain numbers.)
 *
 * The player plays on whatever app is open, so it cannot live in an app;
 * and it reads what comes off discs and out of files, so it does not live
 * in the kernel either.  It has a box of its own: 3 MB, walled off from
 * the kernel and from the apps, mapped in 4 KB pages:
 *
 *   PL_BASE            its code and constants: read-only
 *   then               its variables (the decoders' among them)
 *   PL_DATA            a file's bytes: the kernel puts a whole one here,
 *                      or the player reads a CD's into it bit by bit
 *   PL_GAP1            a page that is not there (the stack's floor)
 *   PL_STACK           64 KB of stack
 *   PL_GAP2            a page that is not there
 *   PL_MAIL            4 KB: orders from the kernel, and how it is going
 *
 * Under it, from PL_BAL, memory it borrows: the top of the machine's
 * memory, which nothing else uses, up to 1 MB (mail's bal_len says how
 * much).  It holds what the card was handed, for a pause.
 *
 * A song bigger than PL_DATA (a tracker needs all of it at once) goes to
 * PL_BIG: the script room's memory, lent while no page runs scripts, as
 * much as the song needs (PX_BIG).  A page that wants it takes it back:
 * then mail's big_len is 0 and the song stops.
 *
 * The timer starts pl_main every few milliseconds; it does what is ready
 * and stops.  It asks the kernel for things (the clock, the sound card,
 * a disc's blocks) through INT 0x80 with the numbers below.
 * ===========================================================================
 */
#ifndef PLAYER_H
#define PLAYER_H

#define PL_BASE       0x00900000u        /* 9 MB: under the apps' 12 MB, over the tabs' */
#define PL_SIZE       0x00300000u
#define PL_END        (PL_BASE + PL_SIZE)
#define PL_MAIL       (PL_END - 0x1000u)
#define PL_GAP2       (PL_MAIL - 0x1000u)
#define PL_STACK_SIZE 0x10000u
#define PL_STACK      (PL_GAP2 - PL_STACK_SIZE)
#define PL_GAP1       (PL_STACK - 0x1000u)
#define PL_DATA_SIZE  0x00080000u        /* 512 KB */
#define PL_DATA       (PL_GAP1 - PL_DATA_SIZE)
#define PL_BAL        0x00800000u        /* 8 MB: borrowed memory, seen only from inside the box */
#define PL_BAL_MAX    (PL_BASE - PL_BAL)
#define PL_BIG        0x01800000u        /* 24 MB: the script room's, when it is lent */
#define PL_BIG_MAX    0x00700000u
#define PL_VERSION    4

typedef struct {
    char magic[8];                       /* "FLOPPLAY"                      */
    unsigned version;
    unsigned load_addr;                  /* PL_BASE                         */
    unsigned ro_end;                     /* code and constants end here (page aligned) */
    unsigned image_end;
    unsigned bss_end;
    unsigned entry;                      /* void pl_main(void)              */
    unsigned guard;                      /* its stack canary, which the kernel sets */
} PlHeader;

/* What the player asks: eax the number, ebx ecx edx; the answer in eax. */
#define PX_DONE     1                    /* this turn is over               */
#define PX_MS       2                    /* the clock                       */
#define PX_OPEN     3                    /* the card: ebx rate, ecx 1 stereo | 2 16 bits; rate | 1<<31 stereo | 1<<30 16 bits, 0 none */
#define PX_CLOSE    4
#define PX_SPACE    5                    /* bytes the card's queue has room for */
#define PX_QUEUED   6                    /* bytes queued, not yet played    */
#define PX_WRITE    7                    /* ebx bytes, ecx how many: how many taken */
#define PX_CD_READ  8                    /* ebx block, ecx count (1..16): 1 begun, 0 busy */
#define PX_CD_TAKE  9                    /* ebx out, ecx room: -2 still coming, bytes, or -16 - sense */
#define PX_CD_PLAY  10                   /* the drive plays it: ebx block, ecx count (0 stops): 1 begun */
#define PX_SAY      11                   /* ebx a line for the serial wire  */
#define PX_FREAD    12                   /* a file's bytes, a CD's or a big one off the floppy or the disk:
                                            edx which (its index), ebx from (a multiple of 2048), ecx how
                                            many (to 32 KB); then PX_CD_TAKE (sense 14: it would not read). 1 begun */
#define PX_SLOW     13                   /* this turn opens a file (tables, headers, the first frame): 600 ms, not 100 */
#define PX_PMC      14                   /* test builds: the Pentium's counters; ebx stage*2 (+1 its end), or 255 and ecx seconds: say them */
#define PX_BIG      15                   /* ebx bytes at PL_BIG (0 gives them back): how many lent; 0 the machine has
                                            too little memory, 1 a page's scripts have it */

/* Orders, from the kernel. */
#define PO_NONE     0
#define PO_CD       1                    /* play the disc's tracks from track index a */
#define PO_PAUSE    2                    /* pause, or play on               */
#define PO_STOP     3
#define PO_NEXT     4
#define PO_PREV     5                    /* this track from its start; at its start, the one before */
#define PO_SEEK     6                    /* a: milliseconds, as a signed number */
#define PO_FILE     7                    /* play the files from index a: one whole in PL_DATA (whole_len
                                            bytes), or read as it plays (a CD folder's, or one off the
                                            floppy or the disk bigger than PL_DATA: len in bytes) */

#define PL_TRACKS   99

/* The mail page.  The kernel writes the order and the disc's tracks; the
 * player writes the rest, which the kernel reads with care. */
typedef struct {
    volatile unsigned order_n;           /* bumped with each new order      */
    volatile unsigned order, a;
    unsigned ntracks;
    unsigned char num[PL_TRACKS];        /* the track's number on the disc  */
    unsigned char pad;
    unsigned lba[PL_TRACKS], len[PL_TRACKS];
    unsigned whole_len;                  /* PO_FILE: the file in PL_DATA; 0: the CD's files */
    unsigned char song[PL_TRACKS];       /* PO_FILE: 1 a tracker's song (.mod ...), 0 a recording */
    unsigned bal_len;                    /* bytes borrowed at PL_BAL (a multiple of 4 KB) */
    volatile unsigned big_len;           /* bytes lent at PL_BIG; set to 0 when a page takes them back */
    /* the player's side */
    volatile unsigned done_n;            /* the last order taken            */
    volatile unsigned state;             /* 0 stopped, 1 playing, 2 paused  */
    volatile unsigned kind;              /* 1 a CD's music, 2 a file        */
    volatile unsigned track;             /* its number on the disc; a file's index */
    volatile unsigned pos_ms, len_ms;
    volatile unsigned drive;             /* 1: the drive plays it itself    */
    char why[64];                        /* why it stopped, if it was not asked to */
    char title[48];                      /* a song's own title, if it has one */
    volatile unsigned about;             /* 1: len_ms is a guess (an mp3 without its count of frames) */
} PlMail;

#endif
