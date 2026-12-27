/* ===========================================================================
 * web.h -- what browzer's parts share.
 *
 * browzer was part of the kernel until 1.15, and its code still says
 * term_win_put and C_TEXT and main_pump.  Those names are kept, and here
 * they mean the app interface's own (app.h), which lays the screen, the
 * keys and the terminal out exactly as the kernel does -- apps.c checks
 * every one of these numbers against the kernel's when it is compiled.
 *
 * The network is the kernel's: conn_open and friends give a connection,
 * plain or secure, already checked.  Everything above that -- HTTP,
 * reading HTML, laying a page out, forms -- is browzer's, here.
 * ===========================================================================
 */
#ifndef WEB_H
#define WEB_H
#include "app.h"

extern const Api *A;
typedef u32 usize;
void *memcpy(void *d, const void *s, u32 n);    /* crt.c */
void *memset(void *d, int c, u32 n);
void *memmove(void *d, const void *s, u32 n);

/* ---- the kernel's names, as the app interface has them ------------------ */
#define C_TEXT     A_TEXT
#define C_DIM      A_DIM
#define C_BRIGHT   A_BRIGHT
#define C_ACCENT   A_ACCENT
#define C_KEY      A_BANANA           /* keys are yellow in browzer (Max, 2026-11-16) */
#define C_GREY     A_GREY
#define C_BUSY     A_CYAN             /* the status line while something is going on: meant to be seen, and no
                                       * mood's colour for errors nor the keys' yellow */
#define WIN_PAPER  A_PAPER
#define WIN_HILITE A_HILITE
#define PAL_BANANA (A_BANANA - 6)

#define FR_H       A_FR_H
#define FR_V       A_FR_V
#define FR_TL      A_FR_TL
#define FR_TR      A_FR_TR
#define FR_BL      A_FR_BL
#define FR_BR      A_FR_BR
#define FR_TEE_L   A_FR_TEE_L
#define FR_TEE_R   A_FR_TEE_R
#define CH_FILL    A_CH_FILL
#define CH_ARING   A_CH_ARING
#define CH_ADIA    A_CH_ADIA
#define CH_ODIA    A_CH_ODIA
#define CH_ARING_L A_CH_ARING_L
#define CH_ADIA_L  A_CH_ADIA_L
#define CH_ODIA_L  A_CH_ODIA_L

#define UK_UP    K_UP
#define UK_DOWN  K_DOWN
#define UK_LEFT  K_LEFT
#define UK_RIGHT K_RIGHT
#define UK_ENTER K_ENTER
#define UK_ESC   K_ESC
#define UK_BKSP  K_BKSP
#define UK_TAB   K_TAB
#define UK_BTAB  K_BTAB
#define UK_PGUP  K_PGUP
#define UK_PGDN  K_PGDN
#define UK_HOME  K_HOME
#define UK_END   K_END
#define UK_DEL   K_DEL

#define fmt_str(...)               A->format(__VA_ARGS__)
#define term_win_open(w, h)        A->win_open(w, h)
#define term_win_close()           A->win_close()
#define term_win_width()           A->win_width()
#define term_win_height()          A->win_height()
#define term_win_put(x, y, c, f, b) A->win_put(x, y, c, f, b, 0)
#define term_win_put_at            A->win_put
#define term_win_text(x, y, t, f, b) A->win_text(x, y, t, f, b)
#define term_win_band(y, a, b, c)  A->win_band(y, a, b, c)
#define term_win_frame(t, f)       A->win_frame(t, f)
#define term_cols()                A->screen_cols()
#define term_rows()                A->screen_rows()
#define term_print(t)              A->print(t)
#define term_newline()             A->newline()
#define term_colour(c)             A->colour(c)
#define term_putc(c)               A->putc(c)
#define term_plain(on)             A->plain(on)
#define main_pump(n)               A->pump(n)
#define ms_now()                   A->ms()

/* A key, with anything held with Ctrl or Alt let go of, as menus want. */
int ui_key(void);
extern int (*web_meanwhile)(void);

/* ---- addresses (url.c) ---------------------------------------------------- */
/* Long enough for the signed addresses big stations hand out (a policy
 * and a signature in the query make them a thousand characters and more). */
#define URL_PATH_MAX 2048
#define URL_MAX      (URL_PATH_MAX + 80) /* a whole address: scheme, host, port, path */
/* Tabs: while web_raw_id is 0 or more, a page's bytes as they come go to
 * the tab store (A->tabs_write) under that number; web_raw_len counts
 * them, web_raw_ok stays 1 if all of them went, web_raw_html says how to
 * read them.  web_replay draws a page again from them. */
extern int web_raw_id, web_raw_ok, web_raw_html;
extern u32 web_raw_len;              /* another connection is opening: the kept one is gone */
extern int web_live;                     /* a page is coming over a connection: */
extern ConnInfo web_live_conn;           /* which one, for c */
const char *web_stand(const ConnInfo *c);   /* how that certificate was found to still stand, as words; "" not known */
extern int web_quiet;                    /* set: fetches leave the status line alone (HLS pieces) */
typedef struct { char host[64]; char path[URL_PATH_MAX]; u16 port; int secure; } Url;
/* One connection kept (web.c): the connection for a request to u -- 2 the
 * kept one, 1 a new one, 0 none (A->conn_why says why).  bare: the request
 * carries no cookies; fresh: never the kept one.  When the answer is in,
 * web_conn_done keeps the connection for the next request (keep: it ended
 * exactly, and the server leaves it open) or hangs up.  web_forget_kept:
 * something else is about to open a connection, or has closed this one. */
int    web_conn(const Url *u, int bare, int fresh, void (*say)(const char *t));
void   web_conn_done(int keep);
void   web_forget_kept(void);
void   web_rest(void);                   /* nothing left to fetch: the count down the wire, an idle connection hung up */
void   web_hang_up(void);                /* leaving: the kept connection closed */
int    url_parse(const char *u, Url *out);
int    web_show_text(char *dst, int cap, const char *src);   /* a station's UTF-8 or Latin-1, for the screen */
void   url_text(const Url *u, char *out, int max);
const char *web_first_sound(void);       /* the first stream the page names, or 0 */
int    url_resolve(const char *base, const char *href, char *out, int max);

/* ---- a page ------------------------------------------------------------------ */
#define PAGE_LINKS    2048               /* links and form fields, together */
#define PAGE_HREF_MAX 1024              /* a link's address, a form's, the page's own */
#define PAGE_HREF_POOL (512u * 1024)     /* the links' addresses, each as long as it is */
#define PAGE_FORMS    24
#define PAGE_FIELDS   64
#define PAGE_POOL     (640u * 1024)      /* field names and values          */
#define FIELD_MAX     (512u * 1024)      /* one box's text, at most         */
#define PAGE_OPTIONS  512                /* the choices in drop-down lists  */

/* One character of the page: what it is, its colour, and which link or
 * field it belongs to (0 for none). */
/* ch is a character, wide ones too (Cyrillic, Hebrew); packed, since a
 * page is a great many of them. */
typedef struct __attribute__((packed)) { u16 ch; u8 col; u16 link; u8 at; } PageCell;   /* at: AT_BOLD... */

/* A <form>: where it is sent, and how. */
typedef struct { char action[PAGE_HREF_MAX]; u8 post; u16 node; } PageForm;   /* post: 1, 2 multipart; node: in the tree (dom.c) */

/* The kinds of field browzer understands. */
enum { FK_TEXT = 1, FK_HIDDEN, FK_SUBMIT, FK_AREA, FK_PASSWORD, FK_CHECK, FK_RADIO, FK_SELECT };

/* One choice in a drop-down list: what is sent, and what is shown. */
typedef struct { u32 val, vlen, lab, llen; } PageOption;

/* A field of a form.  Its name and value are bytes in the page's pool,
 * UTF-8, as they will be sent; a box that can be typed into has room to
 * grow up to vcap, and page_field_room gives it more.  A field that can be picked has a link number, and its
 * box is on the page at line, col, width cells wide. */
typedef struct {
    u8  form, kind;
    u8  on;                              /* a tick box or choice: ticked    */
    u16 link;
    u16 opt0, nopt, sel;                 /* a list: its choices, the one picked */
    u16 line, col, width;
    u32 name, nlen;
    u32 val, vlen, vcap;
    u16 node;                            /* its element in the tree, 0: none */
} PageField;
#define FORM_NONE 0xFF                   /* a field outside any form (scripts use them) */

typedef struct {
    PageCell *cells;                     /* max_lines rows of width         */
    int   width, max_lines;
    int   lines, col, full;
    char  title[64];
    char *hpool;                         /* PAGE_HREF_POOL bytes: the links' addresses */
    u32   hpool_used;
    u32  *hat;                           /* PAGE_LINKS: where each starts in hpool (0: "") */
    int   nlinks;
    char  url[PAGE_HREF_MAX + 16];
    char  note[128];
    char  who[48];                       /* who vouched for a secure page   */
    int   checked, untrusted;
    int   wanted_cert;                   /* refused us for want of a certificate: its alert */
    u8    note_col;
    u8    cut;                           /* a box's text did not all fit: said */
    int   status, secure, pq;
    ConnInfo conn;                       /* the secure page's connection, as it was */
    int   refresh;                       /* <meta refresh>: seconds, or 0   */
    u32   gen;                           /* counts every clearing: a new page */
    char  refresh_url[PAGE_HREF_MAX];    /* and where to, if not here again */
    u32   bytes;
    void  (*progress)(void);

    PageForm  *forms;                    /* PAGE_FORMS                      */
    int        nforms;
    PageField *fields;                   /* PAGE_FIELDS                     */
    int        nfields;
    char      *pool;                     /* PAGE_POOL bytes                 */
    u32        pool_used;
    u16       *link_field;               /* PAGE_LINKS + 1: link -> field+1 */
    PageOption *opts;                    /* PAGE_OPTIONS                    */
    int        nopts;
    u16       *link_node;                /* PAGE_LINKS + 1: link -> element in the tree */
} Page;

#define page_href(pg, i) ((pg)->hpool + (pg)->hat[i])   /* link i+1's address */
void   page_clear(Page *pg);
void web_replay(Page *pg, int id, u32 len, int html, const Url *run);
void script_none(void);
void script_restyle(Page *pg);           /* script.c: laid out by its styles, nothing run */                  /* script.c: the page shown runs nothing */
void   cookie_set(const Url *u, const char *line);     /* a Set-Cookie's value */
int    cookie_header(const Url *u, char *out, int cap); /* "Cookie: ...\r\n", or 0 */
#define JAR_HEADER 16384                 /* room for a site's cookies in one request */
extern char web_jar[JAR_HEADER];         /* where a request's Cookie line is made, then sent (web.c) */
int    http_page(const char *url, Page *pg);
/* A server's answer code in human words (httpcode.c), with its official name
 * ("" if it has none) and what it means technically.  http_code_line: the
 * code, the name and the human words, for one line.  web_fail_says: the
 * same for a page with no answer at all, from the note that says why. */
const char *http_code_says(int status, const char **name, const char **tech);
const char *web_fail_says(const char *why, const char **kind);
void   http_code_line(char *out, u32 cap, int status);
/* A form to send (POST): its type and length, and its bytes made as they
 * go, so a long one needs no copy.  part(out, cap, 1) starts again from
 * the first byte; each call fills out and says how many, 0 at the end.
 * It reads the page's pool, which nothing changes until all of it is
 * sent: the answer is read only after. */
typedef struct { const char *type; u32 len; u32 (*part)(u8 *out, u32 cap, int first); } Post;
int    http_load(const char *url, Page *pg, const Post *post);
void   http_page_html(const char *html, Page *pg);
void   http_fetch(const char *url);      /* into the terminal, as text      */
void   page_field_show(Page *pg, int f); /* redraw a box after typing       */
int    page_field_room(Page *pg, PageField *f, u32 need);   /* room for need bytes of value: 1, or 0 (full, said) */
void   page_cut(Page *pg);                                  /* a box's text did not all fit: says so */

void   browzer_run(const char *start);

/* Ctrl+S (save.c): a file from the web into a folder of the inventory,
 * chosen on the status line first; while that is open, every key is its. */
#define UK_SAVE 2                        /* ctrl-s, as ui_key gives it */
void   save_open(const char *url);
int    save_active(void);
int    save_typing(void);                /* a new folder's name is being typed */
void   save_key(int k);
const char *save_line(void);             /* the status line, or 0 */
int    save_told(int seen);              /* the note is the save's: saving, or what came of it, until a key (seen) */
u8     save_col(void);                   /* its colour: red when it says what failed */
const char *save_keys(int w);            /* the keys under it, or 0 */

/* What a page that is not a page is handed to.  browzer sets these; the
 * reader calls them.  start: its type, address, length if the server
 * said (else 0), and for radio the metadata interval and station name;
 * 1 to take the bytes.  bytes: 0 to stop.  end: 1 if all of it came,
 * 0 if not, -1 if esc stopped it. */
extern int  (*web_media_start)(const char *ctype, const char *url, u32 length,
                               u32 metaint, const char *station);
extern int  (*web_media_bytes)(const u8 *p, int n);
extern void (*web_media_end)(int whole);

/* A page that has finished loading, with its tree built (dom.c): browzer
 * sets this, and does styles and scripts there. */
extern void (*web_page_loaded)(Page *pg, const Url *u);

/* What browzer calls itself to every server (%s: the FLOPOS release it came
 * with), with where to read about it, as crawlers do. */
#define BROWZER_UA "browzer/%s (FLOPOS; Running on a 1996 Toshiba Laptop; +https://github.com/machinemonarch/flopos)"

/* A response's headers, a byte at a time, into a buffer: see web.c. */
typedef struct { int len, line, skip; u32 last; } Head;
int head_byte(Head *h, char *buf, int cap, u8 b);
/* A chunked answer's payload, moved down in place (web.c): how much. */
typedef struct { int st, line, done; u32 left; int over; } Chunk;   /* over: bytes came after its end */
int dechunk(Chunk *c, u8 *p, int n);

/* "Go there anyway" (a in browzer): the one site whose proof is not asked
 * for during that load, and the check set for each connection by it.
 * Anything else that load reaches -- a redirect elsewhere, a style sheet
 * from another site -- is checked as always. */
extern char web_unchecked[64];
void web_check_for(const char *host);

int web_stopped(void);                   /* esc stopped the page: nothing more of it starts by itself */
int web_stop_said(void);                 /* the last thing asked of the network: esc stopped it */
int web_read(u8 *b, int n, int wait_ms); /* a read that esc stops (web.c)  */

/* A page's pictures (pic.c).  A shown picture's box holds, at its first
 * inside cell, a blank of colour PIC_MARK whose `at` is the picture. */
#define PIC_MARK 0xFE
extern int pic_cw, pic_ch, pic_maxh;
void pic_forget(void);
void pic_halt(void);
int  pic_find(const char *src, int room, int iw, int ih);
const char *pic_state(int i, int *w, int *h);
void pic_expect(int i, int pw, int ph, int *w, int *h);
int  pic_next(Page *pg, int maxh, u8 *mem, u32 size);
void pic_lose(void);
void pic_paint(Page *pg, int top, int vh, int win_w, int hide);
void script_relayout(Page *pg);

/* Part of a file: set web_range_from (and web_range_to, the last byte, or
 * 0 for the rest) before a fetch, and the request asks for those bytes
 * alone.  web_ranges is 1 if the answer is that part (206, and its
 * Content-Range starts there), 0 if not: the whole file, or no answer. */
extern u32 web_range_from, web_range_to;
extern int web_ranges;

#endif
