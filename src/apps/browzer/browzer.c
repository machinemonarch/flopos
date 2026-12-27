/* ===========================================================================
 * browzer.c -- a small web browser, and the app it is.
 *
 * BROWZER.APP on the floppy.  Typed as `browzer`, it is the browser; typed
 * as `browzer fetch address`, it reads one page out into the terminal as
 * text and stops.
 *
 * The whole screen, framed: an address along the top, the page in the
 * middle, a status line along the bottom.  Pages come through the same
 * reader `browzer fetch` uses, but into a Page that remembers which characters
 * belong to which link, so they can be scrolled through and followed.
 *
 *   up / down        scroll a line         pgup / pgdn / space   a screen
 *   tab / shift-tab  next / previous link  enter                 follow it
 *   backspace, left  back                  g                     go somewhere
 *   r                again                 h                     home
 *   esc              leave
 *
 * Forms: tab reaches the boxes and buttons as it does links.  Enter on a
 * box starts typing into it; enter again sends the form (in a big box,
 * enter is a new line and tab finishes).  Enter on a button sends the
 * form with that button.  Esc stops typing.
 *
 * Typing words rather than an address searches, through DuckDuckGo's
 * plain page (lite.duckduckgo.com): results as simple HTML, no script,
 * over TLS 1.3.
 * ===========================================================================
 */
#include "dom.h"
#include "tracker.h"
#include "decode.h"

#define MAX_CELLS  147000             /* 1500 lines of 98, or fewer wider ones */
#define MAX_WIDTH  130
#define HISTORY    20

const Api *A;

/* Everything a page needs, kept here in the app's own memory. */
static Page      s_pg;
static PageCell  s_cells[MAX_CELLS];
static char      s_hpool[PAGE_HREF_POOL];
static u32       s_hat[PAGE_LINKS];
static PageForm  s_forms[PAGE_FORMS];
static PageField s_fields[PAGE_FIELDS];
static char      s_pool[PAGE_POOL];
static u16       s_link_field[PAGE_LINKS + 1];
static u16       s_link_node[PAGE_LINKS + 1];   /* link -> element in the page's tree */
static PageOption s_opts[PAGE_OPTIONS];
static int  s_ready;
static int  s_typing = -1;               /* the field being typed into     */
static int  s_choosing = -1, s_chose_was;   /* a list being chosen from   */

/* ---- music ------------------------------------------------------------------
 * A link that is not a page comes here instead.  Two ways:
 *
 *   A file of 2 MB or less is downloaded whole, then looked at.  A song
 *   (.mod, .xm) or a recording (mp3, AAC, Ogg, FLAC, wav) plays in the
 *   background: the sound card's queue is topped up whenever browzer
 *   waits for anything, so it goes on while you browse, until it ends or
 *   s stops it.  A playlist (.m3u, .pls) is followed to the stream it
 *   names.
 *
 *   Radio, and recordings too big to keep, are played as they arrive:
 *   the player screen shows the station and what it says is on, and esc
 *   stops it.  The bytes come into a buffer of up to a megabyte, and
 *   playing starts once about three seconds are in hand.  A station that
 *   hangs up is called again.  An .m4a too big to keep with its index
 *   after the sound is asked for in two parts (late_index): the index
 *   from the end, then the sound.
 *
 * The decoding is not done here in browzer's own time.  feed() is handed
 * to the system, whose timer calls it at interrupt time whenever the
 * sound card's queue has room -- the way the Mac's Sound Manager asked
 * its players for more -- so the music goes on whatever browzer is busy
 * with: drawing, waiting on the network, reading a page.  browzer only
 * brings the bytes in.  The two share s_in and the decoder; browzer
 * changes them only with s_lock set, and feed() leaves them alone then.
 * (feed() can interrupt browzer; browzer never interrupts feed().) */
#define DL_MAX (2u << 20)
#define ST_MAX (1u << 20)
static u32  s_big_len;                   /* the size a file too big to keep said it had */
static u8   s_dl[DL_MAX];                /* a whole file, or a stream's bytes */
static u32  s_dl_len;
/* A whole file's home: s_dl, or, for a song or a recording past 2 MB,
 * memory borrowed from the system (file_more) until the music stops. */
static u8  *s_file = s_dl;
static u32  s_file_cap = DL_MAX;         /* how much it holds               */
static int  s_big_why;                   /* why a file was too big: 0 its size, 2 a big song playing */
enum { DL_NONE, DL_COMING, DL_CAME, DL_BROKE, DL_BIG, DL_STREAM, DL_STREAM_END, DL_UNPLAYABLE, DL_NOCARD, DL_LATE };
static int  s_late;                      /* an .m4a in two parts: 1 its index coming, 2 its sound */
static u32  s_late_at, s_late_from;      /* where its index begins, and its sound */
static int  s_dl_state;
static int  s_esc;                       /* esc stopped a stream            */
static char s_dl_type[48], s_dl_url[URL_MAX], s_station[96], s_now[200], s_title[64];
static char s_link_words[96], s_heard_as[96];  /* the link followed, and what it said, for a stream */
static int  s_following;                  /* a link's words still go with what loads */
static int  s_music;                     /* 0 quiet, 1 playing, 2 the end is queued */
static int  s_src;                       /* 1 a song, 2 a recording         */
static int  s_rate;                      /* the card's                      */
static u32  s_written;                   /* samples given to the card       */
static Decoder   s_dec;
static AudioIn   s_in;
static Resampler s_rs, s_rs2;           /* the second: the right, in stereo */
static int  s_bpf = 1;                   /* bytes a sample to the card: 2 in stereo */
static u32  s_metaint, s_meta_count;     /* radio: song titles in the stream */
static int  s_meta_len, s_meta_got;
static char s_meta[512];
static u32  s_drawn;
static int  s_buffering;                 /* gathering a cushion before playing */
static int  s_rate_in;                   /* the recording's rate, as playing */
static int  s_live, s_redial, s_redials; /* radio: called again if it hangs up */
static u32  s_conn_ms;                   /* when this stream's call began   */
static volatile int s_lock;              /* browzer is changing what feed() reads */
static int  s_answered;                  /* a server answered with sound    */
static volatile int s_feeding_ok;        /* a decoder is ready for feed()   */
static volatile u32 s_ran_dry;           /* times the sound ran out mid-stream */
static volatile u32 s_cushion_x = 1;     /* cushions of three seconds to gather */
/* The stream's real rate, for those that do not say theirs (FLAC): feed()
 * counts the bytes the decoder took and the samples it gave, the last
 * twenty seconds or so, and keeps the rate they make in s_seen_kbps. */
static volatile u32 s_ate, s_made, s_seen_kbps;
static u32  s_net_at, s_net_got, s_net_kbps;   /* what the network brings, lately */
static int  s_net_full;                  /* the buffer filled: browzer, not the network, held it back */

/* The memory borrowed for a big file goes back, wiped by the system. */
static void file_home(void)
{
    char t[56];
    u32 t0;
    if (s_file == s_dl) return;
    t0 = A->ms();
    s_file = s_dl; s_file_cap = DL_MAX;
    A->more(0);
    fmt_str(t, sizeof t, "[browzer] gave it back, wiped in %u ms\n", A->ms() - t0);
    A->wire(t);
}

static void music_stop(void)
{
    s_lock = 1;
    A->audio_feeder(0);
    if (s_music) A->audio_close();
    s_music = 0;
    s_feeding_ok = 0;
    s_lock = 0;
    file_home();                         /* a big song's memory: nothing plays from it now */
}

/* script.c asks before it opens the script room, whose memory a big song
 * may be playing from: the music is never stopped for a page's scripts. */
int media_room_free(void)
{
    if (s_file != s_dl && s_music) return 0;
    file_home();
    return 1;
}

static u32 heard_seconds(void)
{
    u32 behind = (u32)A->audio_queued() + AUDIO_LOOP;
    return s_rate ? (s_written > behind ? s_written - behind : 0) / ((u32)s_rate * (u32)s_bpf) : 0;
}

/* The recording's rate, kbps: what it says; else what it has been
 * seen to take, once a second of it has played; else, for FLAC, its
 * samples as they would be uncompressed (16 bits: more than it ever is),
 * and 128 for any other. */
static u32 stream_kbps(void)
{
    if (s_dec.kbps > 8) return (u32)s_dec.kbps;
    if (s_seen_kbps) return s_seen_kbps;
    if (s_dec.kind && s_dec.kind[0] == 'F') return (u32)s_dec.rate * (u32)s_dec.channels * 16 / 1000;
    return 128;
}

/* How much of the recording to have in hand, in bytes, before playing:
 * three seconds at its rate, times x.  One that does not say its rate
 * may have twice the room: stream_take always leaves that much. */
static u32 cushion(u32 x)
{
    u32 c = stream_kbps() * 375 * x, most = s_dec.kbps > 8 ? ST_MAX / 4 : ST_MAX / 2;
    return c > most ? most : c;
}

/* The refill, at interrupt time (see above): decode into the card's queue
 * while it has room, for at most about 4 ms at a go, so that no frame of
 * the screen waits on it for longer than that. */
static void feed(void)
{
    static s16 pcm[1152];
    static u8 out[3400];
    u32 t0;
    int want;

    if (s_lock || s_music != 1) return;
    t0 = A->ms();
    if (s_src == 1) {                    /* a song: the tracker plays it   */
        while (A->audio_space() >= (int)sizeof out && A->ms() - t0 < 4) {
            int n = tracker_render(out, (int)sizeof out);
            A->audio_write(out, n);
            s_written += (u32)n;
            if (n < (int)sizeof out) { s_music = 2; break; }
        }
        return;
    }
    if (!s_feeding_ok) return;
    if (s_buffering) {                   /* gathering a cushion first      */
        if (!s_in.done && s_in.len - s_in.pos < cushion(s_cushion_x)) return;
        s_buffering = 0;
    }
    /* The resampler makes up to in * card rate / recording rate + 2: ask
     * for no more than out has room for, however slow the recording. */
    want = (int)((sizeof out / (u32)s_bpf - 4) * (u32)s_dec.rate / (u32)s_rate) * s_bpf;
    if (want > 1152) want = 1152;
    while (A->audio_space() >= (int)sizeof out && A->ms() - t0 < 4) {
        u32 at = s_in.base + s_in.pos;
        int n = s_dec.decode(&s_dec, &s_in, pcm, want), k;
        if (n > 0) {                     /* its rate, as seen (see s_ate) */
            s_ate += s_in.base + s_in.pos - at;
            s_made += (u32)n / (u32)s_bpf;
            if (s_made && s_made >= (u32)s_dec.rate) s_seen_kbps = s_ate / 125 * (u32)s_dec.rate / s_made + 1;
            if (s_made >= 20u * (u32)s_dec.rate) { s_ate >>= 1; s_made >>= 1; }
        }
        if (n == AUDIO_MORE) {
            /* Nothing more yet.  If the card has run out as well, the
             * network has fallen behind: gather a cushion again, twice
             * as big each time, rather than play each scrap as it comes. */
            if (A->audio_queued() == 0 && !s_in.done) {
                s_buffering = 1;
                s_ran_dry++;
                if (s_cushion_x < 8) s_cushion_x *= 2;
            }
            return;
        }
        if (n <= 0) { s_music = 2; return; }
        if (s_bpf == 2) {                /* stereo: each side resampled, then by turns again */
            static s16 side[2][576];
            static u8 o2[2][1700];
            int i, kr;
            for (i = 0; i < n / 2; i++) { side[0][i] = pcm[2 * i]; side[1][i] = pcm[2 * i + 1]; }
            k = rs_run(&s_rs, side[0], n / 2, o2[0]);
            kr = rs_run(&s_rs2, side[1], n / 2, o2[1]);
            if (kr < k) k = kr;
            for (i = 0; i < k; i++) { out[2 * i] = o2[0][i]; out[2 * i + 1] = o2[1][i]; }
            k *= 2;
        } else k = rs_run(&s_rs, pcm, n, out);
        A->audio_write(out, k);
        s_written += (u32)k;
    }
}

/* Called whenever browzer waits: once a song or recording has ended and
 * the last of it has played, the card is closed.  The queue runs dry
 * while the card's own loop (AUDIO_LOOP) still has the last of it to play:
 * that much later. */
static void music_feed(void)
{
    static u32 s_dry_at;
    if (s_music != 2 || A->audio_queued()) { s_dry_at = A->ms(); return; }
    if (A->ms() - s_dry_at > AUDIO_LOOP * 1000u / ((u32)(s_rate ? s_rate : 22050) * (u32)s_bpf) + 150) music_stop();
}


/* ", 128 kbps", or nothing when the recording does not say. */
static const char *kbps_text(void)
{
    static char t[24];
    t[0] = 0;
    if (s_dec.kbps > 0) fmt_str(t, sizeof t, ", %u kbps", (u32)s_dec.kbps);
    return t;
}

/* The card opened and feed() handed to the system.  For a recording, s_in
 * and s_dec are ready, and s_buffering says whether to gather first. */
static int music_start(int src, int rate_in)
{
    s_lock = 1;
    /* A recording in two channels, from a decoder that can keep them
     * apart, on a card that plays stereo: in stereo. */
    s_bpf = 1;
    if (src == 2) s_dec.stereo = 0;
    if (src == 2 && s_dec.can_stereo && s_dec.channels == 2 && A->audio_stereo(1)) {
        s_bpf = 2; s_dec.stereo = 1;
        A->wire("[browzer] in stereo\n");
    }
    s_rate = A->audio_open(22050);
    if (!s_rate) { s_lock = 0; s_bpf = 1; return 0; }
    s_src = src;
    s_written = 0;
    if (src == 2) { rs_init(&s_rs, rate_in, s_rate); rs_init(&s_rs2, rate_in, s_rate); }
    s_rate_in = rate_in;
    s_music = 1;
    s_feeding_ok = src == 2;
    A->audio_feeder(feed);
    s_lock = 0;
    return 1;
}

static int ends_with(const char *u, const char *ext)
{
    int a = 0, b = 0, i;
    while (u[a] && u[a] != '?' && u[a] != '#') a++;
    while (ext[b]) b++;
    if (a < b) return 0;
    for (i = 0; i < b; i++) {
        char c = u[a - b + i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c != ext[i]) return 0;
    }
    return 1;
}

/* A song's name for the music player, which knows a song by its ending:
 * the address's last part, with .xm (or whichever) if it has none. */
static const char *song_name(const char *name, const char *kind)
{
    static char t[80];
    int i, n = 0;
    char e[8];
    e[0] = '.';
    for (i = 0; kind[i] && i < 6; i++) e[i + 1] = (char)(kind[i] >= 'A' && kind[i] <= 'Z' ? kind[i] + 32 : kind[i]);
    e[i + 1] = 0;
    if (ends_with(name, e)) return name;
    for (i = 0; name[i] && n < 64; i++) t[n++] = name[i];
    for (i = 0; e[i]; i++) t[n++] = e[i];
    t[n] = 0;
    return t;
}

static int type_is(const char *t, const char *p)
{
    while (*p) {
        char c = *t++;
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c != *p++) return 0;
    }
    return 1;
}

static int is_playlist(void)
{
    return type_is(s_dl_type, "audio/x-mpegurl") || type_is(s_dl_type, "audio/mpegurl") ||
           type_is(s_dl_type, "audio/x-scpls") || type_is(s_dl_type, "application/pls") ||
           type_is(s_dl_type, "application/vnd.apple.mpegurl") || type_is(s_dl_type, "application/x-mpegurl") ||
           ends_with(s_dl_url, ".m3u") || ends_with(s_dl_url, ".m3u8") || ends_with(s_dl_url, ".pls");
}

/* An HLS piece being fetched (hls_get, below): the media hooks fill s_seg. */
#define PL_MAX  (16u << 10)
#define SEG_MAX (DL_MAX - ST_MAX - PL_MAX)   /* the half of s_dl a stream leaves free */
#define s_seg   (s_dl + ST_MAX)
#define s_pl    ((char *)s_dl + DL_MAX - PL_MAX)   /* the playlist, behind the segment */
static u32  s_seg_len;
static int  s_hls, s_seg_whole;

/* The stream's own connection, kept when it starts: while it plays, the
 * padlock and c are about it, not the page under it.  c shows a box over
 * whatever is on screen; the next key closes it, and nothing stops. */
static ConnInfo s_st_conn;
static int s_cert_shown;
static void cert_show(void);

/* The pictures may use s_dl while no sound does (pic.c). */
static int pics_room(void)
{
    return !s_music && s_dl_state != DL_STREAM && s_dl_state != DL_COMING && s_dl_state != DL_LATE;
}

static int media_start(const char *ctype, const char *url, u32 length, u32 metaint, const char *station)
{
    int i, audio, keep;
    if (!s_redial || !s_st_conn.secure) A->conn_info(&s_st_conn);
    if (s_hls) { s_seg_len = 0; return 1; }     /* an HLS piece: whole, into s_seg */
    pic_lose();                          /* the pictures were in its memory */
    /* Its memory is about to be used -- except when a station is called
     * again, when what is still queued plays on while it answers. */
    if (!s_redial) { music_stop(); s_redials = 0; }
    s_lock = 1;
    /* A station called again while what it sent before still plays: that
     * is kept, and the new bytes go on after it, into the same decoder,
     * which finds its footing again where they begin. */
    keep = s_redial && s_music == 1 && s_feeding_ok && s_dec.decode && s_in.len > s_in.pos;
    s_feeding_ok = 0;                    /* until the new stream's decoder is ready */
    for (i = 0; ctype[i] && i < (int)sizeof s_dl_type - 1; i++) s_dl_type[i] = ctype[i];
    s_dl_type[i] = 0;
    for (i = 0; url[i] && i < (int)sizeof s_dl_url - 1; i++) s_dl_url[i] = url[i];
    s_dl_url[i] = 0;
    for (i = 0; station[i] && i < (int)sizeof s_station - 1; i++) s_station[i] = station[i];
    s_station[i] = 0;
    s_now[0] = 0;
    s_title[0] = 0;
    if (!s_redial) {
        for (i = 0; s_following && s_link_words[i] && i < (int)sizeof s_heard_as - 1; i++) s_heard_as[i] = s_link_words[i];
        s_heard_as[s_following ? i : 0] = 0;
    }
    s_dl_len = 0;
    s_esc = 0;
    audio = type_is(ctype, "audio/") || type_is(ctype, "application/ogg");
    if (audio && !is_playlist()) s_answered = 1;
    if (s_late && !web_ranges) {         /* not the part asked for: none of it */
        s_dl_state = DL_BIG;
        s_lock = 0;
        return 1;
    }
    if (s_late == 1) {                   /* the index, into the stream's half */
        s_dl_state = length > ST_MAX ? DL_BIG : DL_COMING;
        s_lock = 0;
        return 1;
    }
    if (s_late || (!is_playlist() && audio && (metaint || !length || length > DL_MAX))) {
        s_dl_state = DL_STREAM;
        s_metaint = metaint; s_meta_count = metaint; s_meta_len = -1;
        if (keep) {                      /* the unread part to the front */
            u32 left = s_in.len - s_in.pos;
            memmove(s_dl, s_dl + s_in.pos, left);
            s_in.base += s_in.pos;
            s_in.len = left; s_in.pos = 0; s_in.done = 0; s_in.hunt = 0;
            s_feeding_ok = 1;
        } else {
            s_in.buf = s_dl; s_in.len = 0; s_in.pos = 0; s_in.done = 0; s_in.base = s_late ? s_late_from : 0; s_in.hunt = 0;
            if (!s_late) s_dec.decode = 0;   /* the second part: the index already read */
        }
        if (!s_redial && !s_late) { s_ate = s_made = s_seen_kbps = 0; s_net_kbps = 0; }
        s_net_at = A->ms(); s_net_got = 0; s_net_full = 0;
        mp4_room(s_dl + ST_MAX, DL_MAX - ST_MAX);   /* a long MP4's index: the half a stream leaves free */
        s_drawn = 0;
        s_buffering = 0;
        s_live = metaint || !length;
        s_conn_ms = A->ms();
        s_lock = 0;
        return 2;                        /* a stream: no "loading" counts */
    }
    /* Over 2 MB: its first bytes come into s_dl as any file's, and say
     * whether memory is borrowed for the rest (media_bytes, file_more). */
    s_dl_state = length > APP_MORE_MAX ? DL_BIG : DL_COMING;
    s_big_len = length;
    s_big_why = 0;
    mp4_room(0, 0);                      /* a whole file fills s_dl */
    s_lock = 0;
    return 1;
}

static void draw(void);

/* Does it begin as a song does (.xm, .it, .s3m, .mod: the signs tracker.c
 * loads by)? */
static int song_start(const u8 *d, u32 n)
{
    static const char xm[] = "Extended Module: ";
    const u8 *g = d + 1080;
    u32 i;
    if (n < 1084) return 0;
    for (i = 0; xm[i] && d[i] == (u8)xm[i]; i++) { }
    return !xm[i] || (d[0] == 'I' && d[1] == 'M' && d[2] == 'P' && d[3] == 'M') ||
           (d[44] == 'S' && d[45] == 'C' && d[46] == 'R' && d[47] == 'M') ||
           (g[0] == 'M' && g[2] == 'K') || (g[0] == 'F' && g[1] == 'L' && g[2] == 'T') ||
           (g[1] == 'C' && g[2] == 'H' && g[3] == 'N') || (g[2] == 'C' && g[3] == 'H');
}

/* A whole file past 2 MB: memory for it is borrowed from the system (more:
 * the script room's; an idle one is unloaded, as following the link
 * leaves the page whose scripts it held), a
 * megabyte beyond need, the bytes it must hold -- if its first bytes are a
 * song's or a recording's.  Anything else is not kept, as before; nor is
 * memory taken from scripts at work or from a big song that is playing.
 * 0: none to be had, and s_big_why says why. */
#define FILE_HEAD 2048u                  /* enough of a file to tell what it is */
static int file_more(u32 need)
{
    char t[56];
    u32 want = need + (1u << 20), got, t0;   /* to spare: IT's packed samples unpack into it */
    s_big_why = 0;
    if (need > APP_MORE_MAX) return 0;
    if (want > APP_MORE_MAX) want = APP_MORE_MAX;
    if (s_file == s_dl) {
        if (is_playlist()) return 0;
        s_in.buf = s_dl; s_in.len = s_dl_len; s_in.pos = 0; s_in.done = 0; s_in.base = 0; s_in.hunt = 0;
        if (!song_start(s_dl, s_dl_len) && !audio_detect(&s_in, &s_dec, s_dl_type)) return 0;
        fmt_str(s_pg.note, sizeof s_pg.note, "A big file: borrowing %u MB of memory...", (want + 0x80000u) >> 20);
        s_pg.note_col = C_BUSY;
        draw();
    }
    t0 = A->ms();
    got = A->more(want);
    if (got < need) { s_big_why = got == 1 ? 2 : 0; return 0; }
    fmt_str(t, sizeof t, "[browzer] borrowed %u KB, wiped in %u ms\n", got >> 10, A->ms() - t0);
    A->wire(t);
    if (s_file == s_dl) {
        memcpy((u8 *)APP_MORE_BASE, s_dl, s_dl_len);
        s_file = (u8 *)APP_MORE_BASE;
        script_room_gone();              /* an idle room was unloaded: the next page with scripts loads it afresh */
    }
    s_file_cap = got;
    return 1;
}

/* A name that is only a code -- a long run without spaces, numbers all
 * through it, or a UUID -- names nothing for a person. */
static int looks_like_id(const char *t)
{
    int n = 0, digits = 0;
    for (; t[n]; n++) {
        if (t[n] == ' ') return 0;
        if (t[n] >= '0' && t[n] <= '9') digits++;
    }
    return n >= 8 && digits >= 3;
}

/* What a stream is called: what it says is on, else its own name, else
 * the words of the link that led to it, else its address's last part. */
static const char *stream_name(void)
{
    if (s_now[0] && !looks_like_id(s_now)) return s_now;
    if (s_station[0] && !looks_like_id(s_station)) return s_station;
    if (s_heard_as[0]) return s_heard_as;
    if (s_title[0] && !looks_like_id(s_title)) return s_title;
    return 0;
}

/* Radio sends what is playing between the audio: every metaint bytes, a
 * length byte, then that many times 16 bytes of StreamTitle='...';. */
static void meta_done(void)
{
    const char *k = "StreamTitle='";
    int i = 0, j, n = 0;
    s_meta[s_meta_got] = 0;
    for (i = 0; s_meta[i]; i++) {
        for (j = 0; k[j] && s_meta[i + j] == k[j]; j++) { }
        if (!k[j]) {
            i += j;
            while (s_meta[i] && !(s_meta[i] == '\'' && (s_meta[i + 1] == ';' || !s_meta[i + 1])) && n < (int)sizeof s_now - 1)
                s_now[n++] = s_meta[i++];
            s_now[n] = 0;
            return;
        }
    }
}

/* Seconds of the recording in hand: the card's queue, and what is still
 * to decode. */
static u32 in_hand(void)
{
    return (u32)A->audio_queued() / ((u32)(s_rate ? s_rate : 22050) * (u32)s_bpf) + (s_in.len - s_in.pos) / (stream_kbps() * 125);
}

/* The bytes as they come, five seconds at a time: what the network
 * brings, unless the buffer was full meanwhile. */
static void net_count(u32 n)
{
    u32 ms = A->ms() - s_net_at;
    s_net_got += n;
    if (ms < 5000) return;
    if (!s_net_full) s_net_kbps = s_net_got * 8 / ms;
    s_net_at += ms; s_net_got = 0; s_net_full = 0;
}

/* The sound ran out, and it comes in slower than it plays -- the network,
 * or a machine too busy to take it in: so many kbps (0 if neither). */
static u32 net_short(void)
{
    return s_ran_dry && s_net_kbps && s_net_kbps * 20 < stream_kbps() * 19 ? s_net_kbps : 0;
}

/* The player screen, now and then; and down the serial wire every ten
 * seconds, and whenever the sound ran out, so a listener with the cable
 * in can see how the stream is keeping up. */
static void stream_draw(void)
{
    static u32 logged, dry_seen;
    char t[128], k[56];
    if (s_pg.note_col == C_BUSY) s_pg.note_col = C_DIM;  /* it plays: the getting there is over */
    if (A->ms() - s_drawn > 400) { s_drawn = A->ms(); draw(); }
    if (s_ran_dry != dry_seen) {
        dry_seen = s_ran_dry;
        k[0] = 0;
        if (net_short()) fmt_str(k, sizeof k, "; it comes in at %u kbps of the %u it needs", net_short(), stream_kbps());
        fmt_str(t, sizeof t, "[browzer] the sound ran out (%u times); gathering more%s\n", (u32)dry_seen, k);
        A->wire(t);
    }
    if (s_music == 1 && A->ms() - logged >= 10000) {
        logged = A->ms();
        fmt_str(t, sizeof t, "[browzer] %u s played, %u s in hand%s; %u kbps, the network %u\n", heard_seconds(), in_hand(),
                s_buffering ? ", gathering" : "", stream_kbps(), s_net_kbps);
        A->wire(t);
    }
}

static int stream_play(void)
{
    if (!s_feeding_ok) {
        if (!s_dec.decode) {
            int r = audio_detect(&s_in, &s_dec, s_dl_type);
            if (r == AUDIO_MORE && s_in.len < audio_detect_limit(&s_in) && s_in.len < ST_MAX) return 1;
            if (r != 1) {                /* an MP4 with its index at the end: fetched from there */
                s_late_at = !r && !s_in.base && s_in.len >= 8 && s_dl[4] == 'f' && s_dl[5] == 't' && s_dl[6] == 'y' && s_dl[7] == 'p' ? mp4_later(&s_late_from) : 0;
                s_dl_state = s_late_at ? DL_LATE : DL_UNPLAYABLE;
                return 0;
            }
        }
        /* Called again, and changed: its rate, or stereo it can no longer give. */
        if (s_music && (s_rate_in != s_dec.rate || (s_bpf == 2 && !(s_dec.can_stereo && s_dec.channels == 2))))
            music_stop();
        s_buffering = 1;
        s_cushion_x = 1;
        {
            char t[64];
            fmt_str(t, sizeof t, "[browzer] gathering %u KB first (%u kbps)\n", cushion(1) >> 10, stream_kbps());
            A->wire(t);
        }
        if (!s_music) {
            if (!music_start(2, s_dec.rate)) { s_dl_state = DL_NOCARD; return 0; }
        } else {
            /* The card plays on: the new decoder in stereo if the card is
             * (audio_detect set it to mono), and the end no longer queued. */
            s_lock = 1;
            s_dec.stereo = s_bpf == 2;
            s_music = 1;
            s_feeding_ok = 1;
            s_lock = 0;
        }
    }
    stream_draw();
    return 1;
}

/* Into the stream's buffer, which feed() decodes from; when it is full,
 * wait for feed() to make room.  0 to stop. */
static int stream_take(const u8 *p, int n)
{
    while (n > 0) {
        u32 room, take;
        if (s_in.pos > ST_MAX / 2) {                    /* keep the unread part */
            u32 left;
            s_lock = 1;
            left = s_in.len - s_in.pos;
            memmove(s_dl, s_dl + s_in.pos, left);
            s_in.base += s_in.pos;
            s_in.len = left; s_in.pos = 0; s_in.hunt = 0;
            s_lock = 0;
        }
        room = ST_MAX - s_in.len;
        if (!room) {
            s_net_full = 1;
            if (!stream_play()) return 0;
            if (ui_key() == UK_ESC) { s_esc = 1; return 0; }
            A->pump(0);
            continue;
        }
        take = (u32)n < room ? (u32)n : room;
        memcpy(s_dl + s_in.len, p, take);
        __asm__ __volatile__("" ::: "memory");          /* the bytes, then the length */
        s_in.len += take; p += take; n -= (int)take;
        if (!stream_play()) return 0;
    }
    return 1;
}

static int media_bytes(const u8 *p, int n)
{
    if (s_hls) {
        if (s_seg_len + (u32)n > SEG_MAX) return 0;
        memcpy(s_seg + s_seg_len, p, (u32)n);
        s_seg_len += (u32)n;
        if (s_dl_state == DL_STREAM) stream_draw();     /* the player stays alive */
        return 1;
    }
    if (s_dl_state == DL_STREAM) {
        net_count((u32)n);
        /* Take the song titles out, if the station puts them in. */
        while (n > 0 && s_metaint) {
            if (s_meta_len >= 0) {                      /* inside a title block */
                while (n > 0 && s_meta_got < s_meta_len) {
                    if (s_meta_got < (int)sizeof s_meta - 1) s_meta[s_meta_got] = (char)*p;
                    s_meta_got++; p++; n--;
                }
                if (s_meta_got >= s_meta_len) {
                    if (s_meta_got > (int)sizeof s_meta - 1) s_meta_got = (int)sizeof s_meta - 1;
                    if (s_meta_len) meta_done();
                    s_meta_len = -1; s_meta_count = s_metaint;
                }
                continue;
            }
            if (!s_meta_count) { s_meta_len = *p * 16; s_meta_got = 0; p++; n--; continue; }
            {
                u32 take = (u32)n < s_meta_count ? (u32)n : s_meta_count;
                if (!stream_take(p, (int)take)) return 0;
                p += take; n -= (int)take; s_meta_count -= take;
            }
        }
        if (n > 0 && !s_metaint) return stream_take(p, n);
        return 1;
    }
    if (s_dl_state != DL_COMING) return 0;
    /* Full: a file that did not say how big it is borrows more as it grows. */
    if (s_dl_len + (u32)n > (s_late ? ST_MAX : s_file_cap) && (s_late || !file_more(s_dl_len + (u32)n))) { s_dl_state = DL_BIG; return 0; }
    memcpy(s_file + s_dl_len, p, (u32)n);
    s_dl_len += (u32)n;
    /* One that said it is over 2 MB: asked for as soon as its first bytes say what it is. */
    if (s_big_len > DL_MAX && !s_late && s_file == s_dl && s_dl_len >= FILE_HEAD && !file_more(s_big_len)) { s_dl_state = DL_BIG; return 0; }
    music_feed();
    return 1;
}

static void media_end(int whole)
{
    if (whole < 0) { s_esc = 1; whole = 0; }          /* esc, while reading */
    if (s_hls) { s_seg_whole = whole; return; }
    if (s_dl_state == DL_COMING) s_dl_state = whole ? DL_CAME : DL_BROKE;
    else if (s_dl_state == DL_STREAM) {
        /* What is left is played out by feed(); a station about to be
         * called again plays on from the card's queue meanwhile. */
        s_dl_state = DL_STREAM_END;
        s_in.done = 1;                   /* feed() plays out what is left    */
        if (s_esc || (!whole && !s_live)) music_stop();
        else if (s_dec.decode && !s_music && s_in.len > s_in.pos) {
            s_buffering = 0;             /* too short to have started: play it */
            (void)music_start(2, s_dec.rate);
        }
    }
}

/* The nth address in a playlist (from 0): .pls says File1=..., File2=...,
 * .m3u just lists them.  Stations name a few servers, in case one is down. */
static int playlist_url(char *out, int cap, int nth)
{
    u32 i = 0;
    while (i < s_dl_len) {
        u32 e = i, a;
        int k = 0;
        while (e < s_dl_len && s_dl[e] != '\n' && s_dl[e] != '\r') e++;
        a = i;
        if (s_dl[a] == 'F' && s_dl[a + 1] == 'i' && s_dl[a + 2] == 'l' && s_dl[a + 3] == 'e') {
            while (a < e && s_dl[a] != '=') a++;
            if (a < e) a++;
        }
        while (a < e && (s_dl[a] == ' ' || s_dl[a] == '\t')) a++;
        if (e - a > 7 && s_dl[a] == 'h' && s_dl[a + 1] == 't' && s_dl[a + 2] == 't' && s_dl[a + 3] == 'p') {
            if (nth-- > 0) { i = e + 1; continue; }
            while (a < e && k < cap - 1 && s_dl[a] > ' ') out[k++] = (char)s_dl[a++];
            out[k] = 0;
            return 1;
        }
        i = e + 1;
    }
    return 0;
}

#define UK_SELALL 1                      /* ctrl-a                         */

static int s_ui_mods;                    /* what was held with the last key */
static int s_hls_nvar, s_hls_rank;       /* an HLS station's versions, and which plays (0 leanest) */
static u32 s_hls_bw;                     /* the one playing: what the playlist says it takes */
static int s_hls_step;                   /* + or - pressed: a better or leaner one wanted */
static int s_ui_ctrl_ok;                 /* the address is being edited: ctrl keys wanted */
static int typing_text(void);
static int s_key_back = -1, s_key_back_mods;   /* a key read while a picture came, kept for the main loop */
int ui_key(void)
{
    static int was = -1;
    int mods, k, t = typing_text();
    if (s_key_back >= 0) { k = s_key_back; s_key_back = -1; s_ui_mods = s_key_back_mods; return k; }
    if (t != was) { A->keys_text(t); was = t; }   /* the address, a field, find: text; else commands */
    k = A->key(&mods);
    s_ui_mods = k >= 0 ? mods : 0;
    if (s_hls_nvar > 1 && !(mods & (M_CTRL | M_ALT)) && (k == '+' || k == '-')) {
        s_hls_step = k == '+' ? 1 : -1;  /* taken up between pieces (hls_play) */
        return -1;
    }
    if (k >= 0 && s_cert_shown) { s_cert_shown = 0; s_drawn = 0; draw(); return -1; }   /* any key: the box goes */
    if (k == 'c' && !(mods & (M_CTRL | M_ALT)) && (s_dl_state == DL_STREAM || web_live)) { cert_show(); return -1; }
    if (k >= 0 && (mods & M_CTRL) && (k == 'a' || k == 'A')) return UK_SELALL;
    if (k >= 0 && (mods & M_CTRL) && !(mods & M_ALT) && (s_ui_ctrl_ok || s_typing >= 0)) return k;
    if (k >= 0 && (mods & M_CTRL) && !(mods & M_ALT) && (k == 's' || k == 'S')) return UK_SAVE;
    if (k >= 0 && (mods & (M_CTRL | M_ALT))) return -1;
    return k;
}

/* ---- HLS ------------------------------------------------------------------
 * Some stations stream as a playlist of short pieces (HTTP Live Streaming,
 * RFC 8216): an .m3u8 lists segments of a few seconds each, and a live
 * one is read again for the next ones as they are made.  A "master"
 * playlist lists versions at different bitrates instead; the leanest is
 * taken.  Each segment is fetched whole into s_seg, the second half of
 * s_dl, which a stream leaves free (the media hooks are told so by s_hls), and its sound added to the stream's buffer, which
 * feed() plays from as it does any radio.  Segments are AAC or mp3 inside
 * MPEG transport packets, the bare frames with an ID3 tag in front, or
 * MP4 pieces (EXT-X-MAP names the header they share).  Sealed segments
 * (EXT-X-KEY, AES-128) are opened with the key the playlist points to. */
static int  s_ts_pid;                    /* the transport stream's sound     */
static char s_key_uri[URL_MAX], s_map_uri[URL_MAX];   /* fetched already */
static u8   s_key[16];
static int  s_mp4;                       /* the segments are MP4 pieces     */
static const char *s_hls_why;            /* why a playlist could not be played */
static u32  s_mp4_track, s_mp4_size;     /* the sound's track, its default sample size */
static int  s_mp4_mp3, s_aac_prof, s_aac_sfi, s_aac_ch;   /* what the header says the sound is */

static u32 hls_len(const char *t) { u32 n = 0; while (t[n]) n++; return n; }

/* Is needle anywhere in t? */
static int has(const char *t, const char *needle)
{
    u32 i, k, m = hls_len(needle);
    for (i = 0; t[i]; i++) {
        for (k = 0; k < m && t[i + k] == needle[k]; k++) { }
        if (k == m) return 1;
    }
    return 0;
}

static int hls_is(const u8 *t, u32 n)
{
    u32 i;
    if (n < 7 || t[0] != '#' || t[1] != 'E' || t[2] != 'X' || t[3] != 'T' || t[4] != 'M' || t[5] != '3' || t[6] != 'U')
        return 0;
    for (i = 0; i + 8 < n; i++)          /* a plain .m3u has #EXTINF too: look for HLS's own tags */
        if (t[i] == '#' && t[i + 1] == 'E' && t[i + 2] == 'X' && t[i + 3] == 'T' && t[i + 4] == '-' && t[i + 5] == 'X' && t[i + 6] == '-')
            return 1;
    return 0;
}

/* Does the line at l start with the tag? */
static int tag(const char *l, const char *t)
{
    while (*t) if (*l++ != *t++) return 0;
    return 1;
}

/* The number after key on this line (whole: 0 means the playlist's own
 * tags, searched to its end). */
static u32 num_in(const char *l, const char *key, int whole)
{
    u32 v = 0;
    while (*l && (whole || *l != '\n')) {
        if (tag(l, key)) { l += hls_len(key); while (*l >= '0' && *l <= '9') v = v * 10 + (u32)(*l++ - '0'); return v; }
        l++;
    }
    return 0;
}

/* One segment or playlist, fetched whole into s_seg. */
static int hls_get(const char *url)
{
    s_seg_len = 0; s_seg_whole = 0;
    s_hls = 1;
    web_quiet = 1;                       /* the status line keeps saying it plays */
    (void)http_load(url, &s_pg, 0);
    web_quiet = 0;
    s_hls = 0;
    return s_seg_whole && !s_esc;
}

/* Sound out of a segment, into the stream's buffer.  MPEG transport
 * packets (188 bytes, 0x47 first): the first stream whose packets begin
 * with an audio PES header (stream id 0xC0-0xDF) is followed, and the
 * header stepped over.  Bare frames: an ID3 tag in front is stepped over. */
static int hls_feed(const u8 *p, u32 n)
{
    u32 i;
    if (n >= 188 && p[0] == 0x47 && (n < 376 || p[188] == 0x47)) {
        for (i = 0; i + 188 <= n; i += 188) {
            const u8 *k = p + i;
            int pid = ((k[1] & 0x1F) << 8) | k[2], afc = (k[3] >> 4) & 3, off = 4;
            if (k[0] != 0x47 || !(afc & 1)) continue;
            if (afc & 2) off += 1 + k[4];
            if (off + 9 > 188) continue;
            if ((k[1] & 0x40) && k[off] == 0 && k[off + 1] == 0 && k[off + 2] == 1) {
                int sid = k[off + 3];
                if (s_ts_pid < 0 && sid >= 0xC0 && sid <= 0xDF) s_ts_pid = pid;
                if (pid == s_ts_pid) off += 9 + k[off + 8];
            }
            if (pid != s_ts_pid || off >= 188) continue;
            if (!stream_take(k + off, 188 - off)) return 0;
        }
        return 1;
    }
    if (n >= 10 && p[0] == 'I' && p[1] == 'D' && p[2] == '3') {
        u32 t = 10 + ((u32)(p[6] & 127) << 21 | (u32)(p[7] & 127) << 14 | (u32)(p[8] & 127) << 7 | (p[9] & 127));
        if (p[5] & 0x10) t += 10;                    /* a footer too */
        if (t >= n) return 1;
        p += t; n -= t;
    }
    return stream_take(p, (int)n);
}

/* ---- MP4 pieces (ISO 14496-12, fragmented) ----
 * The header (EXT-X-MAP) holds a moov box: the sound's track, and in its
 * esds the AAC setup (or a note that it is mp3).  Each segment is moof
 * boxes, saying where each sample lies and how long it is, and mdat boxes
 * holding them.  AAC samples are bare, so each gets an ADTS header in
 * front, the form the radio decoder knows. */
static u32 be32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }

/* The header: finds the sound's track and what it is (mp4.c reads it).
 * 1 if it can be played. */
static int mp4_init(const u8 *p, u32 n)
{
    u32 ml, tl, at = 0, l;
    const u8 *moov = mp4_in(p, n, "moov", &ml), *trak, *b;
    Mp4Sound snd;
    if (!moov) return 0;
    while ((trak = mp4_box(moov, ml, &at, "trak", &tl, 0))) {
        if (!mp4_sound(trak, tl, &snd)) continue;
        s_mp4_mp3 = snd.mp3;
        s_aac_prof = snd.prof; s_aac_sfi = snd.sfi; s_aac_ch = snd.ch;
        s_mp4_track = snd.track;
        s_mp4_size = 0;
        if ((b = mp4_in(moov, ml, "mvex", &l))) {    /* the track's defaults */
            u32 x = 0, xl;
            const u8 *t;
            while ((t = mp4_box(b, l, &x, "trex", &xl, 0)))
                if (xl >= 24 && be32(t + 4) == snd.track) s_mp4_size = be32(t + 16);
        }
        return 1;
    }
    return 0;
}

/* One segment's samples, into the stream. */
static int mp4_feed(const u8 *p, u32 n)
{
    u32 at = 0, ml;
    const u8 *moof, *ty;
    while ((moof = mp4_box(p, n, &at, 0, &ml, &ty))) {
        u32 fat = 0, tl, moof_at;
        const u8 *traf;
        if (ty[0] != 'm' || ty[1] != 'o' || ty[2] != 'o' || ty[3] != 'f') continue;
        moof_at = (u32)(moof - p) - 8;
        while ((traf = mp4_box(moof, ml, &fat, "traf", &tl, 0))) {
            u32 hl, rat = 0, rl, base = moof_at, size = s_mp4_size, fl, o, pos = moof_at;
            const u8 *h = mp4_in(traf, tl, "tfhd", &hl), *r;
            if (!h || hl < 8 || be32(h + 4) != s_mp4_track) continue;
            fl = be32(h) & 0xFFFFFF; o = 8;
            if (fl & 1) { if (hl < o + 8 || be32(h + o)) continue; base = be32(h + o + 4); o += 8; }
            if (fl & 2) o += 4;
            if (fl & 8) o += 4;
            if (fl & 0x10) { if (hl < o + 4) continue; size = be32(h + o); }
            pos = base;
            while ((r = mp4_box(traf, tl, &rat, "trun", &rl, 0))) {
                u32 f, cnt, each = 0, i, ro = 8;
                if (rl < 8) break;
                f = be32(r) & 0xFFFFFF; cnt = be32(r + 4);
                if (f & 1) { if (rl < ro + 4) break; pos = base + be32(r + ro); ro += 4; }
                if (f & 4) ro += 4;
                each = 4 * (!!(f & 0x100) + !!(f & 0x200) + !!(f & 0x400) + !!(f & 0x800));
                if (ro > rl || (each && cnt > (rl - ro) / each)) break;
                for (i = 0; i < cnt; i++, ro += each) {
                    u32 sz = (f & 0x200) ? be32(r + ro + ((f & 0x100) ? 4 : 0)) : size;
                    if (pos > n || sz > n - pos) return 1;     /* runs off the piece */
                    if (!s_mp4_mp3) {
                        u32 L = sz + 7;
                        u8 a[7];
                        if (L > 8191) { pos += sz; continue; }
                        a[0] = 0xFF; a[1] = 0xF1;
                        a[2] = (u8)(((s_aac_prof - 1) & 3) << 6 | (s_aac_sfi & 15) << 2 | ((s_aac_ch >> 2) & 1));
                        a[3] = (u8)((s_aac_ch & 3) << 6 | (L >> 11 & 3));
                        a[4] = (u8)(L >> 3); a[5] = (u8)((L & 7) << 5 | 0x1F); a[6] = 0xFC;
                        if (!stream_take(a, 7)) return 0;
                    }
                    if (sz && !stream_take(p + pos, (int)sz)) return 0;
                    pos += sz;
                }
            }
        }
    }
    return 1;
}

static int same(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

/* The text of attr="..." or attr=... on this line, into out. */
static int hls_attr(const char *l, const char *key, char *out, int cap)
{
    int k = 0;
    if (*l) l++;                                     /* past the '#' */
    while (*l && *l != '\n') {
        if ((l[-1] == ':' || l[-1] == ',') && tag(l, key)) {
            l += hls_len(key);
            if (*l == '"') { l++; while (*l && *l != '"' && *l != '\n' && k < cap - 1) out[k++] = *l++; }
            else while (*l && *l != ',' && *l != '\r' && *l != '\n' && k < cap - 1) out[k++] = *l++;
            out[k] = 0;
            return 1;
        }
        l++;
    }
    out[0] = 0;
    return 0;
}

static int hexv(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* What the tags say about the segments after them. */
typedef struct {
    int  seal;                           /* 0 open, 1 AES-128, -1 sealed some way not known */
    int  has_iv;
    u8   iv[16];
    char key[URL_MAX];                   /* where the key is */
    char map[URL_MAX];                   /* where the MP4 header is, or "" */
    u32  map_len, map_at;                /* a part of that file (BYTERANGE), or 0 */
    int  map_seal, map_has_iv;           /* the key in force when the header was named */
    u8   map_iv[16];
    int  brk;                            /* EXT-X-DISCONTINUITY: the next piece may differ */
} HlsTags;
static HlsTags s_tags;

static void hls_tag(const char *l, const char *base)
{
    static char v[URL_MAX];
    if (tag(l, "#EXT-X-DISCONTINUITY") && (l[20] == '\r' || l[20] == '\n' || !l[20])) s_tags.brk = 1;
    else if (tag(l, "#EXT-X-KEY:")) {
        int i, k;
        hls_attr(l, "METHOD=", v, (int)sizeof v);
        s_tags.seal = same(v, "NONE") ? 0 : same(v, "AES-128") ? 1 : -1;   /* SAMPLE-AES is not read */
        s_tags.key[0] = 0;
        if (hls_attr(l, "URI=", v, (int)sizeof v) && !url_resolve(base, v, s_tags.key, (int)sizeof s_tags.key))
            s_tags.key[0] = 0;
        s_tags.has_iv = hls_attr(l, "IV=", v, (int)sizeof v) && v[0] == '0' && (v[1] == 'x' || v[1] == 'X');
        if (s_tags.has_iv) {                         /* hex, right-aligned in 16 bytes */
            for (i = 0; i < 16; i++) s_tags.iv[i] = 0;
            for (k = 2; v[k]; k++) { }
            for (i = 0, k--; k >= 2 && i < 32; k--, i++) {
                int h = hexv(v[k]);
                if (h < 0) { s_tags.seal = -1; break; }
                s_tags.iv[15 - i / 2] |= (u8)(i & 1 ? h << 4 : h);
            }
        }
    } else if (tag(l, "#EXT-X-MAP:")) {
        s_tags.map[0] = 0;
        if (hls_attr(l, "URI=", v, (int)sizeof v) && !url_resolve(base, v, s_tags.map, (int)sizeof s_tags.map))
            s_tags.map[0] = 0;
        s_tags.map_len = s_tags.map_at = 0;
        if (hls_attr(l, "BYTERANGE=", v, (int)sizeof v)) {      /* length@offset */
            const char *q = v;
            while (*q >= '0' && *q <= '9') s_tags.map_len = s_tags.map_len * 10 + (u32)(*q++ - '0');
            if (*q == '@') for (q++; *q >= '0' && *q <= '9'; q++) s_tags.map_at = s_tags.map_at * 10 + (u32)(*q - '0');
            if (!s_tags.map_len) s_tags.map[0] = 0;
        }
        s_tags.map_seal = s_tags.seal;
        s_tags.map_has_iv = s_tags.has_iv;
        memcpy(s_tags.map_iv, s_tags.iv, 16);
    }
}

/* The key in force, fetched once. */
static int hls_key(void)
{
    if (!s_tags.key[0]) return 0;
    if (same(s_key_uri, s_tags.key)) return 1;
    s_key_uri[0] = 0;
    if (!hls_get(s_tags.key) || s_seg_len != 16) return 0;
    memcpy(s_key, s_seg, 16);
    fmt_str(s_key_uri, sizeof s_key_uri, "%s", s_tags.key);
    return 1;
}

/* Fetches one piece into s_seg and, if it was sealed, opens it:
 * AES-128-CBC, then the PKCS#7 padding, which also shows a wrong key.
 * The IV is the tag's, or the piece's number.  0 if it cannot be had. */
static int hls_fetch(const char *uri, int seal, int has_iv, const u8 *iv, u32 seq)
{
    u8 v[16];
    u32 pad, i;
    if (seal < 0 || (seal && !hls_key())) return 0;
    if (!hls_get(uri)) return 0;
    if (!seal) return 1;
    if (!s_seg_len || s_seg_len % 16) return 0;
    if (has_iv) memcpy(v, iv, 16);
    else {
        for (i = 0; i < 12; i++) v[i] = 0;
        v[12] = (u8)(seq >> 24); v[13] = (u8)(seq >> 16); v[14] = (u8)(seq >> 8); v[15] = (u8)seq;
    }
    A->crypt_cbc(s_key, v, s_seg, s_seg_len, s_seg);
    pad = s_seg[s_seg_len - 1];
    if (pad < 1 || pad > 16) return 0;
    for (i = 1; i <= pad; i++) if (s_seg[s_seg_len - i] != pad) return 0;
    s_seg_len -= pad;
    return 1;
}

/* The MP4 header in force, fetched and read once.  0 if it cannot be. */
static int hls_map(void)
{
    if (same(s_map_uri, s_tags.map)) return 1;
    s_map_uri[0] = 0;
    if (!hls_fetch(s_tags.map, s_tags.map_seal, s_tags.map_has_iv, s_tags.map_iv, 0)) return 0;
    if (s_tags.map_len) {                            /* a part of the file */
        if (s_tags.map_at > s_seg_len || s_tags.map_len > s_seg_len - s_tags.map_at) return 0;
        memmove(s_seg, s_seg + s_tags.map_at, s_tags.map_len);
        s_seg_len = s_tags.map_len;
    }
    if (s_seg_len && s_seg[0] == 0x47) s_mp4 = 0;   /* a transport stream's tables: nothing to keep */
    else if (mp4_init(s_seg, s_seg_len)) s_mp4 = 1;
    else return 0;
    fmt_str(s_map_uri, sizeof s_map_uri, "%s", s_tags.map);
    return 1;
}

static int hls_wait(u32 ms);

/* A break (an advert spliced in, say): what comes after may be another
 * kind of sound, or another rate.  What came before is played out of the
 * buffer first; a scrap too short to be a frame is dropped; then the
 * decoder is chosen afresh from the next bytes, as at the start. */
static int hls_break(void)
{
    u32 t0 = A->ms(), last = s_in.pos;
    s_buffering = 0;                     /* play what there is */
    while (s_dec.decode && s_in.len > s_in.pos) {
        if (s_in.pos != last) { last = s_in.pos; t0 = A->ms(); }
        else if (A->ms() - t0 > 1500) break;
        if (!hls_wait(50)) return 0;
    }
    s_lock = 1;
    s_in.len = s_in.pos = 0; s_in.base = 0; s_in.hunt = 0;
    s_dec.decode = 0;
    s_feeding_ok = 0;
    s_dl_type[0] = 0;
    s_ts_pid = -1;
    s_lock = 0;
    A->wire("[browzer] HLS: a break; the sound is chosen again\n");
    return 1;
}

/* Waits ms while the music plays on; 0 if esc was pressed. */
static int hls_wait(u32 ms)
{
    u32 t0 = A->ms();
    while (A->ms() - t0 < ms) {
        if (ui_key() == UK_ESC) { s_esc = 1; return 0; }
        if (s_hls_step) return 1;
        stream_draw();
        A->pump(0);
    }
    return 1;
}

/* The master playlist in s_pl: its versions ranked by the bandwidth each
 * says it takes; the address of the one at s_hls_rank into uri. */
static int hls_variant(const char *base, char *uri, int cap)
{
    u32 bws[16], t;
    int n = 0, i, j;
    const char *l;
    for (l = s_pl; *l; ) {
        if (tag(l, "#EXT-X-STREAM-INF") && n < 16) {
            u32 bw = num_in(l, "BANDWIDTH=", 0);
            for (i = 0; i < n && bws[i] != bw; i++) { }
            if (i == n) bws[n++] = bw;           /* the same bandwidth twice is one choice */
        }
        while (*l && *l != '\n') l++;
        if (*l) l++;
    }
    for (i = 1; i < n; i++)                      /* leanest first */
        for (j = i; j > 0 && bws[j - 1] > bws[j]; j--) { t = bws[j]; bws[j] = bws[j - 1]; bws[j - 1] = t; }
    s_hls_nvar = n;
    if (!n) return 0;
    if (s_hls_rank >= n) s_hls_rank = n - 1;
    if (s_hls_rank < 0) s_hls_rank = 0;
    s_hls_bw = bws[s_hls_rank];
    for (l = s_pl; *l; ) {
        if (tag(l, "#EXT-X-STREAM-INF") && num_in(l, "BANDWIDTH=", 0) == s_hls_bw) {
            const char *u = l;
            while (*u && *u != '\n') u++;
            while (*u == '\n' || *u == '\r') u++;
            if (*u && *u != '#') {
                static char rel[URL_MAX];
                int k = 0;
                while (u[k] && u[k] != '\r' && u[k] != '\n' && k < (int)sizeof rel - 1) { rel[k] = u[k]; k++; }
                rel[k] = 0;
                if (url_resolve(base, rel, uri, cap)) return 1;
            }
        }
        while (*l && *l != '\n') l++;
        if (*l) l++;
    }
    return 0;
}

/* + or - was pressed: the master playlist again, the next version up or
 * down, and its playlist into s_pl.  What is in hand plays out first (the
 * new one may be another rate).  Anything failing: the old one goes on.
 * 0 if esc was pressed or nothing could be had. */
static int hls_switch(char *base, char *uri, int cap)
{
    int was = s_hls_rank, want = s_hls_rank + s_hls_step;
    u32 n;
    s_hls_step = 0;
    if (want < 0 || want >= s_hls_nvar) return 1;
    if (hls_get(s_dl_url)) {
        n = s_seg_len < PL_MAX - 1 ? s_seg_len : PL_MAX - 1;
        memcpy(s_pl, s_seg, n); s_pl[n] = 0;
        s_hls_rank = want;
        if (hls_variant(s_dl_url, uri, cap) && hls_get(uri)) {
            n = s_seg_len < PL_MAX - 1 ? s_seg_len : PL_MAX - 1;
            memcpy(s_pl, s_seg, n); s_pl[n] = 0;
            fmt_str(base, cap, "%s", uri);
            A->wire("[browzer] HLS: another version\n");
            return hls_break();
        }
        s_hls_rank = was;
        (void)hls_variant(s_dl_url, uri, cap);  /* s_hls_bw as it was */
    }
    if (s_esc || !hls_get(base)) return 0;     /* the old one's playlist back */
    n = s_seg_len < PL_MAX - 1 ? s_seg_len : PL_MAX - 1;
    memcpy(s_pl, s_seg, n); s_pl[n] = 0;
    return 1;
}

/* Follows the playlist s_dl holds (from s_dl_url) until it ends, esc, or
 * the station stops answering.  Returns the state for the page to say. */
static int hls_play(void)
{
    static char base[URL_MAX], uri[URL_MAX];
    u32 next = 0, i, n;
    int first = 1, tries = 0, first_piece = 1, st = DL_STREAM_END;

    s_hls_why = 0;
    fmt_str(s_pg.note, sizeof s_pg.note, "A stream in pieces (HLS): each is fetched as the last plays.");
    s_pg.note_col = C_DIM;
    n = s_dl_len < PL_MAX - 1 ? s_dl_len : PL_MAX - 1;
    memcpy(s_pl, s_dl, n); s_pl[n] = 0;
    fmt_str(base, sizeof base, "%s", s_dl_url);

    /* A master playlist: the leanest version, until + asks for better. */
    s_hls_nvar = 0; s_hls_rank = 0; s_hls_step = 0;
    if (has(s_pl, "#EXT-X-STREAM-INF")) {
        uri[0] = 0;
        if (!hls_variant(base, uri, (int)sizeof uri)) uri[0] = 0;
        if (!uri[0] || !hls_get(uri)) {
            if (s_esc) return DL_STREAM_END;
            s_hls_why = uri[0] ? "The station would not hand over the stream it names."
                               : "It names no stream browzer can fetch.";
            return DL_UNPLAYABLE;
        }
        n = s_seg_len < PL_MAX - 1 ? s_seg_len : PL_MAX - 1;
        memcpy(s_pl, s_seg, n); s_pl[n] = 0;
        fmt_str(base, sizeof base, "%s", uri);
    }

    /* The stream, as media_start makes it for radio. */
    s_lock = 1;
    s_dl_state = DL_STREAM;
    s_metaint = 0;
    s_in.buf = s_dl; s_in.len = 0; s_in.pos = 0; s_in.done = 0; s_in.base = 0; s_in.hunt = 0;
    s_dec.decode = 0;
    s_feeding_ok = 0;
    s_buffering = 0;
    s_dl_type[0] = 0;                    /* the sound says what it is */
    s_ts_pid = -1;
    s_mp4 = 0; s_key_uri[0] = 0; s_map_uri[0] = 0;
    mp4_room(0, 0);                      /* s_seg holds the pieces */
    s_conn_ms = A->ms();
    s_lock = 0;

    for (;;) {
        u32 seq = num_in(s_pl, "#EXT-X-MEDIA-SEQUENCE:", 1), target = num_in(s_pl, "#EXT-X-TARGETDURATION:", 1);
        u32 count = 0, got = 0;
        const char *l = s_pl;
        int ended = has(s_pl, "#EXT-X-ENDLIST");
        if (has(s_pl, "#EXT-X-BYTERANGE")) {          /* pieces of one long file */
            s_hls_why = "Its pieces are parts of one long file, which browzer does not fetch.";
            st = DL_UNPLAYABLE; goto out;
        }
        s_live = !ended;
        s_tags.seal = 0; s_tags.map[0] = 0; s_tags.brk = 0;   /* each reading names them afresh */
        for (l = s_pl; *l; ) {                        /* how many segments it lists */
            if (*l != '#' && *l != '\r' && *l != '\n') count++;
            while (*l && *l != '\n') l++;
            if (*l) l++;
        }
        if (first) {                                  /* live: join near the end */
            next = seq + (s_live && count > 3 ? count - 3 : 0);
            first = 0;
        }
        for (l = s_pl, i = 0; *l; ) {
            if (*l == '#') hls_tag(l, base);
            else if (*l != '\r' && *l != '\n') {
                static char rel[URL_MAX];
                int k = 0;
                while (l[k] && l[k] != '\r' && l[k] != '\n' && k < (int)sizeof rel - 1) { rel[k] = l[k]; k++; }
                rel[k] = 0;
                if (seq + i >= next && url_resolve(base, rel, uri, (int)sizeof uri)) {
                    if (s_hls_step) break;            /* another version wanted: from the next piece */
                    if (s_tags.seal < 0) {
                        s_hls_why = "It is sealed in a way browzer cannot open (AES-128 it can).";
                        st = DL_UNPLAYABLE; goto out;
                    }
                    if (!s_tags.map[0]) { s_mp4 = 0; s_map_uri[0] = 0; }
                    else if (!hls_map()) {
                        s_hls_why = "Its pieces are MP4, and browzer found no sound in them it can play.";
                        if (!s_esc) st = DL_UNPLAYABLE;
                        goto out;
                    }
                    if (!hls_fetch(uri, s_tags.seal, s_tags.has_iv, s_tags.iv, seq + i)) {
                        if (s_esc) goto out;
                        if (s_tags.seal && first_piece) {
                            s_hls_why = "It is sealed, and the key it names did not open it.";
                            st = DL_UNPLAYABLE; goto out;
                        }
                        break;
                    }
                    if (s_tags.brk && !first_piece && !hls_break()) goto out;
                    first_piece = 0;
                    if (!(s_mp4 ? mp4_feed(s_seg, s_seg_len) : hls_feed(s_seg, s_seg_len))) goto out;
                    next = seq + i + 1;
                    got++;
                }
                i++;
                s_tags.brk = 0;                       /* it was this piece's */
            }
            while (*l && *l != '\n') l++;
            if (*l) l++;
        }
        if (s_hls_step) {
            if (!hls_switch(base, uri, (int)sizeof uri)) goto out;
            continue;
        }
        if (ended) break;
        /* Live: read the playlist again after half a segment's length; a
         * station that gives nothing new for a while has stopped. */
        tries = got ? 0 : tries + 1;
        if (tries > 6) break;
        if (!hls_wait((target ? target : 6) * 500)) goto out;
        if (s_hls_step) continue;                     /* switched at the top of the next round */
        if (!hls_get(base)) { if (s_esc) goto out; break; }
        n = s_seg_len < PL_MAX - 1 ? s_seg_len : PL_MAX - 1;
        memcpy(s_pl, s_seg, n); s_pl[n] = 0;
    }
out:
    s_hls_nvar = 0;                      /* + and - are letters again */
    media_end(s_esc ? -1 : 1);
    if (s_hls_why && !s_esc) {
        char t[120];
        fmt_str(t, sizeof t, "[browzer] HLS: %s\n", s_hls_why);
        A->wire(t);
    }
    return s_esc ? DL_STREAM_END : st;
}


static PageField *field_of(int link)
{
    int f = link > 0 && link <= PAGE_LINKS ? s_pg.link_field[link] : 0;
    return f ? &s_pg.fields[f - 1] : 0;
}
static int  s_w, s_h, s_vh;              /* window, and page rows shown    */
static int  s_top;                       /* first page line shown          */
static int  s_sel;                       /* selected link, 0 for none      */
static char s_hist[HISTORY][PAGE_HREF_MAX + 16];
static int  s_hist_n;

/* ---- tabs -------------------------------------------------------------------
 * Several pages open at once.  The one in front is browzer's page as
 * always; the others wait in the tab store (outside the app, A->tabs_*):
 * each its page's bytes as they came (store number slot*2) and a note of
 * the rest -- where it was, what it was scrolled to, its history, its
 * certificate (slot*2+1).  Coming to the front, a tab's page is drawn
 * again from those bytes: no network, and no scripts run again.  A page
 * the store could not keep whole is fetched again instead. */
#define TABS 6
static int  s_ntab = 1, s_cur;           /* how many; which is in front    */
static int  s_slot[TABS] = { 0, 1, 2, 3, 4, 5 };   /* each one's place in the store */
static char s_ttl[TABS][32];             /* their titles, for the strip    */
static int  s_tabmode, s_tabpick;        /* Shift-T: picking one           */
static u32  s_raw_len;                   /* the front page as it came      */
static int  s_raw_ok, s_raw_html;
static int  s_posted;                    /* the page came from a form sent (POST) */
static Url  s_jurl;
static void copy_s(char *d, const char *s, int cap) { int i; for (i = 0; s[i] && i < cap - 1; i++) d[i] = s[i]; d[i] = 0; }
static int  s_editing;
static char s_edit[PAGE_HREF_MAX];
static int  s_edit_len, s_edit_cur;     /* its length, and the caret */
static int  s_edit_anc = -1;             /* where a selection started, or -1 */
static int  s_leave_armed;               /* asked whether to leave          */
static int  s_hush;                      /* esc: the page starts nothing by itself */
static int  s_send_armed, s_send_ok;     /* asked whether to send a form in the clear: its field + 1 */

/* Finding on the page, as less does it: / and a few letters, then n for
 * the next and N for the one before.  Letters are compared as the page
 * shows them, big and small alike; a match stays within one line. */
#define FIND_MAX 60
static int  s_finding;                   /* typing what to find             */
static int typing_text(void) { return s_editing || s_finding || s_typing >= 0 || save_typing(); }
static int  s_find[FIND_MAX], s_find_len;    /* what is being typed         */
static int  s_look[FIND_MAX], s_look_len;    /* what was last looked for    */
static int  s_hit_line = -1, s_hit_col;  /* the match shown, or -1          */
static u32  s_hit_gen;                   /* which page it was on            */
static int  s_hit_n, s_hit_of;           /* it is the n-th of so many       */
static int  s_find_said;                 /* the bottom line says so, until a key */
static int  found_at(int ln, int col);
static int  hit_shown(void);
static int  s_loading;

/* The home page: a few words, your bookmarks, and how browzer works. */
static const char s_home_top[] =
    "<title>home</title>"
    "<h1>browzer</h1>"
    "<p>A very small web browser, on a floppy disk, on a Toshiba from 1996.</p>"
    "<p>Press <kbd>g</kbd> and type an address, or just some words to search for them.</p>";
static const char s_home_help[] =
    "<p><kbd>tab</kbd> picks a link, <kbd>enter</kbd> follows it, <kbd>backspace</kbd> goes back, <kbd>esc</kbd> leaves. "
    "Boxes on a page are typed into the same way: <kbd>tab</kbd> to one, <kbd>enter</kbd>, type, <kbd>enter</kbd> sends.</p>"
    "<p><kbd>b</kbd> adds the page you are on to your bookmarks, and <kbd>m</kbd> lists them, to change them. "
    "On that list, <kbd>p</kbd> puts one first here.</p>"
    "<p>Secure pages are encrypted, and the site has to prove who it is.</p>";

/* ---- drawing ------------------------------------------------------------ */
static u32 s_loads;                      /* pages loaded: a new one restarts the refresh wait */

/* Which line each link starts on, found in one pass over the page and
 * kept until the page changes, rather than the whole page searched for
 * every link asked about (a page of 1200 links took twenty million looks
 * for one press of shift-tab). */
static s16 s_link_line[PAGE_LINKS + 1];
static u32 s_link_lines_for;            /* the page they were found for   */
static int s_link_lines_n;

static int link_line(int id)
{
    if (s_link_lines_for != s_pg.gen || s_link_lines_n != s_pg.lines) {
        int y, x, i;
        for (i = 0; i <= PAGE_LINKS; i++) s_link_line[i] = -1;
        for (y = 0; y < s_pg.lines; y++)
            for (x = 0; x < s_pg.width; x++) {
                u16 l = s_pg.cells[y * s_pg.width + x].link;
                if (l && l <= PAGE_LINKS && s_link_line[l] < 0) s_link_line[l] = (s16)y;
            }
        s_link_lines_for = s_pg.gen;
        s_link_lines_n = s_pg.lines;
    }
    return id > 0 && id <= PAGE_LINKS ? s_link_line[id] : -1;
}

static void put_text_clipped(int x, int y, const char *t, u8 fg, u8 bg, int maxx)
{
    int key = 0, c;
    while (x < maxx && (c = a_ch_next(&t)) != 0) {   /* \1: a key, in yellow */
        if (c == 1) { key = !key; continue; }
        term_win_put(x++, y, c, key ? C_KEY : fg, bg);
    }
}

/* Which connection the padlock and c speak for: the stream while one
 * plays, else the page. */
static const ConnInfo *conn_shown(int *secure, int *checked)
{
    if (s_dl_state == DL_STREAM) { *secure = s_st_conn.secure; *checked = s_st_conn.checked; return &s_st_conn; }
    if (web_live) { *secure = web_live_conn.secure; *checked = web_live_conn.checked; return &web_live_conn; }   /* one still loading */
    *secure = s_pg.secure; *checked = s_pg.checked;
    return &s_pg.conn;
}

/* The certificate, in a box over the middle of the screen. */
static void cert_box(u8 pp)
{
    int sec, chk, bw, x0, y0, x, y, i, n = 3, rows;
    const ConnInfo *c = conn_shown(&sec, &chk);
    const char *stands = chk ? web_stand(c) : "";
    char l[7][120];
    if (chk) {
        fmt_str(l[0], sizeof l[0], "%s", c->site[0] ? c->site : "This site");
        fmt_str(l[1], sizeof l[1], "Proved: %s vouches that it is who it says.", c->who);
        fmt_str(l[2], sizeof l[2], "Certificate: %s, valid %s to %s.", c->key, c->from, c->until);
        if (stands[0]) fmt_str(l[n++], sizeof l[0], "Whether it still stands: %s.", stands);
    } else {
        fmt_str(l[0], sizeof l[0], "NOT checked");
        fmt_str(l[1], sizeof l[1], "Encrypted, but nobody proved who is at the other end.");
        fmt_str(l[2], sizeof l[2], "It could be anybody.");
    }
    if (c->version >= 10) fmt_str(l[n++], sizeof l[0], "Connection: TLS 1.%u, %s.", (u32)(c->version - 10), c->cipher);
    else fmt_str(l[n++], sizeof l[0], "Connection: %s.", c->cipher);
    fmt_str(l[n++], sizeof l[0], "Keys agreed by %s.", c->kex);
    rows = n + 4;                        /* the frame, a gap, the lines, "any key closes" */
    bw = s_w - 8 < 66 ? s_w - 8 : 66;
    x0 = (s_w - bw) / 2; y0 = (s_h - rows) / 2;
    for (y = 0; y < rows; y++)
        for (x = 0; x < bw; x++) {
            int ch = ' ';
            if (y == 0) ch = x == 0 ? FR_TL : x == bw - 1 ? FR_TR : FR_H;
            else if (y == rows - 1) ch = x == 0 ? FR_BL : x == bw - 1 ? FR_BR : FR_H;
            else if (x == 0 || x == bw - 1) ch = FR_V;
            term_win_put(x0 + x, y0 + y, ch, C_GREY, pp);
        }
    term_win_text(x0 + 2, y0, " certificate ", C_DIM, pp);
    put_text_clipped(x0 + 2, y0 + 2, l[0], chk ? A_ON : A_RED, pp, x0 + bw - 2);
    for (i = 1; i < n; i++) put_text_clipped(x0 + 2, y0 + 2 + i, l[i], C_TEXT, pp, x0 + bw - 2);
    put_text_clipped(x0 + bw - 2 - 14, y0 + rows - 2, "any key closes", C_DIM, pp, x0 + bw - 2);
}

static void draw(void)
{
    char line[96];
    int x, y, i, play_x = s_w - 2;         /* where the playing label starts */
    u8 pp = WIN_PAPER;

    term_win_open(s_w, s_h);
    term_win_frame(0, C_GREY);

    /* What is playing, at the right of the top edge. */
    if (s_music) {
        char m[220], w[200];
        /* What has been heard: made, less what is still queued, less
         * the sound card's own loop. */
        u32 t = heard_seconds();
        int ml = 0;
        const char *what = s_src == 1 ? (tracker_title()[0] ? tracker_title() : "a song")
                         : stream_name() ? stream_name() : s_dec.kind;
        const char *q;
        web_show_text(w, sizeof w, what);
        fmt_str(m, sizeof m, " playing %s %u:%02u ", w, t / 60, t % 60);
        for (q = m; a_ch_next(&q); ) ml++;            /* letters, not bytes */
        if (ml < s_w - 30) { play_x = s_w - 2 - ml; term_win_text(play_x, 0, m, C_ACCENT, pp); }
    }

    /* The name, with the z in banana. */
    /* The rest in the ice of its frame: cyan, fixed (the frame's own
     * loop passes through black, which would swallow a letter). */
    term_win_put(2, 0, ' ', C_GREY, pp);
    for (x = 0; x < 7; x++)
        term_win_put(3 + x, 0, "browzer"[x], x == 4 ? PAL_BANANA + 6 : A_CYAN, pp);
    x = 10;
    term_win_put(x++, 0, ' ', C_GREY, pp);
    if (s_tabmode || s_ntab > 1) {               /* the tabs, the front one bright */
        int t, room = (play_x - 2 - x) / (s_ntab + 1) - 1;
        if (room > 24) room = 24;
        copy_s(s_ttl[s_cur], s_pg.title[0] ? s_pg.title : s_pg.url, sizeof s_ttl[0]);
        for (t = 0; t <= s_ntab && x < play_x - 4; t++) {
            const char *n = t < s_ntab ? s_ttl[t] : "+ new";
            int on = s_tabmode && t == s_tabpick, c, k = 0;
            u8 bg = on ? WIN_HILITE : pp, fg = t == s_cur ? C_BRIGHT : C_DIM;
            term_win_put(x++, 0, FR_H, C_GREY, pp);
            term_win_put(x++, 0, ' ', fg, bg);
            if (t < s_ntab) { term_win_put(x++, 0, '1' + t, on ? C_ACCENT : fg, bg); term_win_put(x++, 0, ' ', fg, bg); }
            if (!n[0]) n = "new tab";
            while (k < room && x < play_x - 3 && (c = a_ch_next(&n)) != 0) { term_win_put(x++, 0, c, fg, bg); k++; }
            term_win_put(x++, 0, ' ', fg, bg);
        }
    } else if (s_pg.title[0]) {
        term_win_put(x++, 0, FR_H, C_GREY, pp);
        term_win_put(x++, 0, ' ', C_GREY, pp);
        { const char *t = s_pg.title; int c;
          while (x < play_x - 2 && (c = a_ch_next(&t)) != 0) term_win_put(x++, 0, c, C_TEXT, pp); }
        term_win_put(x, 0, ' ', C_GREY, pp);         /* the title stops short of it */
    }

    /* The address. */
    if (s_editing) {
        /* The address being edited: the caret underlines the letter it is
         * at, or sits after the end; all of it picked shows reversed. */
        int vis = s_w - 10;
        term_win_band(1, 1, s_w - 2, WIN_HILITE);
        term_win_text(2, 1, "go:", C_ACCENT, WIN_HILITE);
        int a = s_edit_anc < 0 ? s_edit_cur : s_edit_anc < s_edit_cur ? s_edit_anc : s_edit_cur;
        int b = s_edit_anc < 0 ? s_edit_cur : s_edit_anc < s_edit_cur ? s_edit_cur : s_edit_anc;
        i = s_edit_cur > vis - 1 ? s_edit_cur - (vis - 1) : 0;
        for (x = 6; i <= s_edit_len && x < 6 + vis; i++, x++) {
            if (i == s_edit_len)
                term_win_put(x, 1, '_', C_ACCENT, WIN_HILITE);
            else if (i >= a && i < b)                /* picked: reversed */
                term_win_put(x, 1, (u8)s_edit[i], WIN_HILITE, C_ACCENT);
            else
                term_win_put_at(x, 1, (u8)s_edit[i], i == s_edit_cur ? C_ACCENT : C_BRIGHT, WIN_HILITE,
                                i == s_edit_cur ? AT_UNDERLINE : 0);
        }
    } else {
        /* A padlock: shut and green when the site proved who it is, open
         * and red when it is encrypted but unproved.  Its TLS at the end. */
        char tv[16];
        int sec, chk;
        const ConnInfo *cn = conn_shown(&sec, &chk);
        tv[0] = 0;
        if (sec && cn->version >= 10)
            fmt_str(tv, sizeof tv, "(TLS 1.%u)", (u32)(cn->version - 10));
        term_win_put(2, 1, !sec ? '>' : chk ? 0xE000 : 0xE001,   /* the padlocks */
                     !sec ? C_DIM : chk ? A_ON : A_RED, pp);
        put_text_clipped(4, 1, s_pg.url, C_TEXT, pp, s_w - 2 - (tv[0] ? 11 : 0));
        if (tv[0]) term_win_text(s_w - 11, 1, tv, C_DIM, pp);
    }

    /* Rules above and below the page, joined to the frame. */
    for (x = 1; x < s_w - 1; x++) {
        term_win_put(x, 2, FR_H, C_GREY, pp);
        term_win_put(x, s_h - 4, FR_H, C_GREY, pp);
    }
    term_win_put(0, 2, FR_TEE_L, C_GREY, pp);       term_win_put(s_w - 1, 2, FR_TEE_R, C_GREY, pp);
    term_win_put(0, s_h - 4, FR_TEE_L, C_GREY, pp); term_win_put(s_w - 1, s_h - 4, FR_TEE_R, C_GREY, pp);

    /* A stream playing: its own screen instead of the page. */
    if (s_dl_state == DL_STREAM) {
        char t[120];
        u32 secs = heard_seconds();
        char shown[200];
        web_show_text(shown, sizeof shown, s_station[0] && !looks_like_id(s_station) ? s_station : s_heard_as[0] ? s_heard_as : "A stream");
        put_text_clipped(4, 4, shown, C_BRIGHT, pp, s_w - 3);
        if (s_now[0]) {
            web_show_text(shown, sizeof shown, s_now);
            term_win_text(4, 6, "now:", C_DIM, pp); put_text_clipped(9, 6, shown, C_TEXT, pp, s_w - 3);
        }
        if (s_dec.decode) {
            fmt_str(t, sizeof t, "%s%s, %s, %u Hz", s_dec.kind, kbps_text(), s_bpf == 2 ? "stereo" : "mono", (u32)s_dec.rate);
            term_win_text(4, 8, t, C_DIM, pp);
            if (net_short()) {           /* it will run out again: say why */
                fmt_str(t, sizeof t, "it comes in at %u kbps but needs %u, so it will stop now and then",
                        net_short(), stream_kbps());
                put_text_clipped(4, s_buffering ? 10 : 12, t, C_ACCENT, pp, s_w - 3);
            }
            if (s_buffering) {
                if (!net_short())
                    term_win_text(4, 10, s_ran_dry ? "the network fell behind; gathering more first..."
                                                   : "gathering a few seconds before it plays...", C_ACCENT, pp);
            } else {
                /* In hand: what the card has queued, and what is still to
                 * decode, at the recording's rate. */
                fmt_str(t, sizeof t, "listening for %u:%02u", secs / 60, secs % 60);
                term_win_text(4, 10, t, C_ACCENT, pp);
                fmt_str(t, sizeof t, "%u seconds in hand", in_hand());
                if (!net_short()) term_win_text(4, 12, t, C_DIM, pp);
            }
        } else
            term_win_text(4, 8, "listening for the first of it...", C_DIM, pp);
        if (s_hls_nvar > 1) {            /* an HLS station with versions to choose from */
            fmt_str(t, sizeof t, "version %u of %u (%u kbps)%s%s", (u32)s_hls_rank + 1, (u32)s_hls_nvar,
                    (s_hls_bw + 500) / 1000, s_hls_rank + 1 < s_hls_nvar ? "  \1+\1 better" : "",
                    s_hls_rank > 0 ? "  \1-\1 leaner" : "");
            put_text_clipped(4, 14, t, C_DIM, pp, s_w - 2);
            put_text_clipped(4, 16, "\1esc\1 stops it", C_DIM, pp, s_w - 2);
        } else
            put_text_clipped(4, 14, "\1esc\1 stops it", C_DIM, pp, s_w - 2);
    } else
    /* The page. */
    for (y = 0; y < s_vh; y++) {
        int ln = s_top + y;
        if (ln >= s_pg.lines) break;
        int lit = 0, cur = 0;                /* letters of a match still to light */
        for (x = 0; x < s_pg.width; x++) {
            PageCell *c = &s_pg.cells[ln * s_pg.width + x];
            int sel = s_sel && c->link == s_sel;
            if (hit_shown() && !lit && found_at(ln, x)) { lit = s_look_len; cur = ln == s_hit_line && x == s_hit_col; }
            if (lit) {                       /* a match: dark on light, the current one brightest */
                term_win_put_at(2 + x, 3 + y, c->ch, pp, cur ? C_BRIGHT : C_ACCENT, c->at);
                lit--;
                continue;
            }
            if (c->ch == ' ' && !sel) continue;
            term_win_put_at(2 + x, 3 + y, c->ch, sel ? C_BRIGHT : c->col, sel ? WIN_HILITE : pp, c->at);
        }
    }

    pic_paint(&s_pg, s_top, s_vh, s_w, s_dl_state == DL_STREAM || s_cert_shown || s_tabmode);

    /* A thumb down the right edge, for where in the page this is. */
    if (s_pg.lines > s_vh) {
        int pos = (s_vh - 1) * s_top / (s_pg.lines - s_vh);
        term_win_put(s_w - 2, 3 + pos, CH_FILL, C_GREY, pp);
    }

    /* The caret, in the box being typed into. */
    if (s_typing >= 0) {
        PageField *f = &s_pg.fields[s_typing];
        u32 k;
        int n = 0, cy = f->line - s_top;
        for (k = 0; k < f->vlen; k++) if ((s_pg.pool[f->val + k] & 0xC0) != 0x80) n++;
        if (n > f->width - 1) n = f->width - 1;
        if (cy >= 0 && cy < s_vh) term_win_put(2 + f->col + n, 3 + cy, ' ', C_TEXT, C_BRIGHT);
    }

    /* Status: what is happening, or where the picked link goes. */
    if (save_line()) {
        put_text_clipped(2, s_h - 3, save_line(), save_col(), pp, s_w - 12);
    } else if (save_told(0) && s_pg.note[0]) {   /* how far the save is, or what came of it: not a picked link's address */
        put_text_clipped(2, s_h - 3, s_pg.note, s_pg.note_col, pp, s_w - 12);
    } else if (s_leave_armed) {
        put_text_clipped(2, s_h - 3, "Leave browzer? \1y\1 leaves; any other key stays.", C_ACCENT, pp, s_w - 12);
    } else if (s_send_armed) {
        put_text_clipped(2, s_h - 3, "Unencrypted: anyone on the way can read this form. \1y\1 sends it; any other key keeps it.", C_ACCENT, pp, s_w - 12);
    } else if (s_finding) {
        int k, cx = 3;
        term_win_text(2, s_h - 3, "/", C_ACCENT, pp);
        for (k = 0; k < s_find_len && cx < s_w - 13; k++) term_win_put(cx++, s_h - 3, s_find[k], C_BRIGHT, pp);
        term_win_put(cx, s_h - 3, ' ', C_TEXT, C_BRIGHT);
    } else if (s_find_said && s_pg.note[0]) {
        put_text_clipped(2, s_h - 3, s_pg.note, s_pg.note_col, pp, s_w - 12);
    } else if (s_choosing >= 0) {
        PageField *f = &s_pg.fields[s_choosing];
        fmt_str(line, sizeof line, "choosing, %u of %u: \1up\1 and \1down\1 change it, \1enter\1 keeps it",
                (u32)f->sel + 1, (u32)f->nopt);
        put_text_clipped(2, s_h - 3, line, C_ACCENT, pp, s_w - 12);
    } else if (s_typing >= 0) {
        put_text_clipped(2, s_h - 3, s_pg.fields[s_typing].kind == FK_AREA
                         ? "typing: \1enter\1 is a new line, \1ctrl-enter\1 sends it, \1tab\1 finishes"
                         : "typing: \1enter\1 sends it, \1esc\1 stops", C_ACCENT, pp, s_w - 12);
    } else if (s_sel && !s_loading && field_of(s_sel)) {
        PageField *f = field_of(s_sel);
        char where[PAGE_HREF_MAX + 16];
        if (f->kind == FK_SUBMIT && f->form != FORM_NONE) {
            const char *act = s_pg.forms[f->form].action;
            if (!url_resolve(s_pg.url, act[0] ? act : s_pg.url, where, sizeof where)) where[0] = 0;
            term_win_text(2, s_h - 3, "sends to", C_ACCENT, pp);
            put_text_clipped(11, s_h - 3, where, C_TEXT, pp, s_w - 12);
        } else
            put_text_clipped(2, s_h - 3,
                             f->kind == FK_CHECK  ? "a tick box: \1space\1 ticks or unticks it" :
                             f->kind == FK_RADIO  ? "one of a set: \1space\1 picks this one" :
                             f->kind == FK_SELECT ? "a list: \1enter\1 to choose from it" :
                                                    "a box: \1enter\1 to type into it", C_ACCENT, pp, s_w - 12);
    } else if (s_sel && !s_loading) {
        char where[PAGE_HREF_MAX + 16];
        if (!url_resolve(s_pg.url, page_href(&s_pg, s_sel - 1), where, sizeof where))
            fmt_str(where, sizeof where, "(not a page: %s)", page_href(&s_pg, s_sel - 1));
        term_win_text(2, s_h - 3, "->", C_ACCENT, pp);
        put_text_clipped(5, s_h - 3, where, C_TEXT, pp, s_w - 12);
    } else if (s_pg.note[0]) {
        put_text_clipped(2, s_h - 3, s_pg.note, s_pg.note_col, pp, s_w - 12);
    }
    if (s_pg.lines > 1) {
        fmt_str(line, sizeof line, "%u/%u", (u32)(s_top + 1), (u32)s_pg.lines);
        for (i = 0; line[i]; i++) { }
        term_win_text(s_w - 2 - i, s_h - 3, line, C_DIM, pp);
    }

    /* Keys, let into the bottom of the frame. */
    {
        /* A station with versions to choose: its keys, so they are seen. */
        const char *keys = save_keys(s_w) ? save_keys(s_w)
                         : s_dl_state == DL_STREAM && s_hls_nvar > 1
                             ? (s_hls_rank + 1 >= s_hls_nvar ? " \1-\1 leaner version  \1esc\1 stop "
                                : s_hls_rank == 0 ? " \1+\1 better version  \1esc\1 stop "
                                : " \1+\1 better version  \1-\1 leaner  \1esc\1 stop ")
                         : s_tabmode ? " \1left right\1 pick  \1enter\1 open  \1n\1 new  \1x\1 close  \1esc\1 back "
                         : s_finding ? " type  \1enter\1 find  \1esc\1 cancel "
                         : s_choosing >= 0 ? " \1up down\1 choose  \1enter\1 keep  \1esc\1 undo "
                         : s_editing ? (s_w >= 96 ? " type  \1shift\1 picks  \1ctrl-a\1 all  \1ctrl-c x v\1 copy, cut, paste  \1enter\1 go  \1esc\1 cancel "
                                                  : " type  \1shift\1 picks  \1ctrl-c x v\1  \1enter\1 go  \1esc\1 cancel ")
                         : s_typing >= 0 ? " type  \1ctrl-v\1 paste  \1enter\1 send  \1tab\1 done  \1esc\1 stop "
                         : s_w >= 100 && script_state() == 1
                             ? " \1tab\1 link  \1enter\1 go  \1bksp\1 back  \1g\1 go to  \1/\1 find  \1b\1 mark  \1^S\1 save  \1m\1 marks  \1j\1 run scripts  \1esc\1 "
                         : s_w >= 100 && script_state() == 2
                             ? " \1tab\1 link  \1enter\1 go  \1bksp\1 back  \1g\1 go to  \1/\1 find  \1b\1 mark  \1^S\1 save  \1m\1 marks  \1j\1 stop scripts  \1esc\1 "
                         : s_w >= 82 && script_state() == 1
                             ? " \1tab\1 link  \1enter\1 go  \1bksp\1 back  \1g\1 go to  \1b\1 mark  \1^S\1 save  \1j\1 run scripts  \1esc\1 "
                         : s_w >= 84 ? " \1tab\1 link  \1enter\1 go  \1bksp\1 back  \1g\1 go to  \1/\1 find  \1b\1 mark  \1^S\1 save  \1m\1 marks  \1esc\1 "
                         : s_w >= 76 ? " \1tab\1 link  \1enter\1 go  \1bksp\1 back  \1g\1 go to  \1b\1 mark  \1^S\1 save  \1m\1 marks  \1esc\1 "
                         : s_w >= 66 ? " \1tab\1 link  \1enter\1 go  \1bksp\1 back  \1g\1 go to  \1b\1 mark  \1m\1 marks  \1esc\1 "
                         : s_w >= 60 ? " \1tab\1 link  \1enter\1 go  \1bksp\1 back  \1g\1 go to  \1esc\1 leave "
                                     : " \1tab\1 \1enter\1 \1bksp\1 \1g\1 \1esc\1 ";
        int kl = 0, i;
        static char withc[200];
        /* A secure page: c shows its certificate, said before esc. */
        if ((s_dl_state == DL_STREAM ? s_st_conn.secure : s_pg.secure) && !s_editing && !s_finding && s_typing < 0 && s_choosing < 0 && !save_active()) {
            const char *e = keys;
            int n = 0;
            while (*e && !(e[0] == 1 && e[1] == 'e' && e[2] == 's' && e[3] == 'c')) e++;
            if (*e) {
                for (i = 0; keys + i < e && n < 150; i++) withc[n++] = keys[i];
                fmt_str(withc + n, sizeof withc - (u32)n, "\1c\1 cert  %s", e);
                for (i = 0; withc[i]; i++) if (withc[i] != 1) kl++;
                if (kl < s_w - 4) keys = withc;          /* only if it still fits */
                kl = 0;
            }
        }
        for (i = 0; keys[i]; i++) if (keys[i] != 1) kl++;   /* the pink marks take no room */
        if (kl < s_w - 4) put_text_clipped((s_w - kl) / 2, s_h - 1, keys, C_DIM, pp, s_w - 1);
    }
    /* The keys the bar has no room for, a row above it, while browsing. */
    if (!save_keys(s_w) && !(s_dl_state == DL_STREAM && s_hls_nvar > 1) && !s_tabmode && !s_finding
        && s_choosing < 0 && !s_editing && s_typing < 0) {
        static char more[160];
        PlayerNow pn;
        int kl = 0, i;
        A->player_now(&pn);
        fmt_str(more, sizeof more, " \1r\1 reload  \1h\1 home  \1T\1 tabs  \1space\1 page down%s ",
                s_music || (pn.state && pn.kind == 2) ? "  \1s\1 stop music" : "");
        for (i = 0; more[i]; i++) if (more[i] != 1) kl++;
        if (kl < s_w - 4) put_text_clipped((s_w - kl) / 2, s_h - 2, more, C_DIM, pp, s_w - 1);
    }
    if (s_cert_shown) cert_box(pp);
}

static u32 s_busy_at;                    /* when something was last seen going on */
static void progress(void)
{
    s_busy_at = A->ms();
    music_feed();
    draw();
    main_pump(1);
}

/* ---- going places ------------------------------------------------------- */
static void push_history(void)
{
    int i;
    if (!s_pg.url[0]) return;
    if (s_hist_n == HISTORY) {
        for (i = 1; i < HISTORY; i++) {
            int k;
            for (k = 0; k < (int)sizeof s_hist[0]; k++) s_hist[i - 1][k] = s_hist[i][k];
        }
        s_hist_n--;
    }
    for (i = 0; s_pg.url[i] && i < (int)sizeof s_hist[0] - 1; i++) s_hist[s_hist_n][i] = s_pg.url[i];
    s_hist[s_hist_n][i] = 0;
    s_hist_n++;
}

/* ---- bookmarks -------------------------------------------------------------
 * BOOKMARK.TXT on the floppy, plain text, one a line: the address, a
 * space, the page's title.  A line that starts with "* " is also on the
 * home page.  Written whole, in place, every time one changes. */
#define MARKS 48
typedef struct { char url[PAGE_HREF_MAX]; char title[64]; u8 home; } Mark;
static Mark s_mark[MARKS];
static int  s_nmarks, s_marks_read, s_del_armed;
static u8   s_mfile[8192];

#pragma GCC push_options
#pragma GCC optimize("Os")       /* small over fast: the floppy is the wait */
static void marks_read(void)
{
    AppFile f;
    int n, i = 0;
    if (s_marks_read) return;
    s_marks_read = 1;
    s_nmarks = 0;
    if (!A->file_find("BOOKMARK.TXT", &f)) return;
    n = A->file_read(&f, s_mfile, sizeof s_mfile);
    while (i < n && s_mfile[i] != 0x1A && s_mfile[i] && s_nmarks < MARKS) {
        Mark *m = &s_mark[s_nmarks];
        int k = 0;
        m->home = 0;
        if (s_mfile[i] == '*' && i + 1 < n && s_mfile[i + 1] == ' ') { m->home = 1; i += 2; }
        while (i < n && s_mfile[i] > ' ' && k < PAGE_HREF_MAX - 1) m->url[k++] = (char)s_mfile[i++];
        m->url[k] = 0;
        while (i < n && s_mfile[i] == ' ') i++;
        k = 0;
        while (i < n && s_mfile[i] != '\n' && s_mfile[i] != '\r' && s_mfile[i] != 0x1A && s_mfile[i]) {
            if (k < 63) m->title[k++] = (char)s_mfile[i];
            i++;
        }
        m->title[k] = 0;
        while (i < n && (s_mfile[i] == '\n' || s_mfile[i] == '\r')) i++;
        if (m->url[0]) s_nmarks++;
    }
}

static int marks_write(void)
{
    AppFile f;
    int n = 0, i, k;
    if (!A->file_find("BOOKMARK.TXT", &f) || f.size > sizeof s_mfile) return 0;
    for (i = 0; i < s_nmarks; i++) {
        Mark *m = &s_mark[i];
        int ul = 0, tl = 0;
        while (m->url[ul]) ul++;
        while (m->title[tl]) tl++;
        if (n + 2 + ul + 1 + tl + 2 > (int)f.size - 1) return 0;   /* not all of them fit */
        if (m->home) { s_mfile[n++] = '*'; s_mfile[n++] = ' '; }
        for (k = 0; m->url[k]; k++) s_mfile[n++] = (u8)m->url[k];
        s_mfile[n++] = ' ';
        for (k = 0; m->title[k]; k++) s_mfile[n++] = (u8)m->title[k];
        s_mfile[n++] = '\r'; s_mfile[n++] = '\n';
    }
    s_mfile[n++] = 0x1A;                         /* where DOS stops reading */
    while (n < (int)f.size) s_mfile[n++] = 0;
    return A->file_write(&f, s_mfile);
}

static int mark_find(const char *url)
{
    int i, k;
    for (i = 0; i < s_nmarks; i++) {
        for (k = 0; url[k] && url[k] == s_mark[i].url[k]; k++) { }
        if (!url[k] && !s_mark[i].url[k]) return i;
    }
    return -1;
}

#pragma GCC pop_options

static void say(const char *t, u8 col)
{
    fmt_str(s_pg.note, sizeof s_pg.note, "%s", t);
    s_pg.note_col = col;
}

/* ---- finding ------------------------------------------------------------------ */
static int fold(int g) { return g >= 'A' && g <= 'Z' ? g + 32 : g; }

/* Does what was looked for start at this place on the page? */
static int found_at(int ln, int col)
{
    int k, w = s_pg.width;
    if (!s_look_len || col + s_look_len > w) return 0;
    for (k = 0; k < s_look_len; k++)
        if (fold(s_pg.cells[ln * w + col + k].ch) != fold(s_look[k])) return 0;
    return 1;
}

static int hit_shown(void) { return s_hit_line >= 0 && s_hit_gen == s_pg.gen && s_hit_line < s_pg.lines; }

/* The next match after (ln, col), or before it: round the page once. */
static void find_step(int dir)
{
    int w = s_pg.width, total = s_pg.lines * w, start, i, at;
    char m[96];
    if (!s_look_len) { say("Nothing to find yet: \1/\1 starts.", C_DIM); return; }
    if (hit_shown()) start = s_hit_line * w + s_hit_col;
    else start = dir > 0 ? s_top * w - 1 : (s_top + s_vh) * w;
    for (i = 1; i <= total; i++) {
        at = ((start + dir * i) % total + total) % total;
        if (found_at(at / w, at % w)) break;
    }
    if (i > total) {
        s_hit_line = -1;
        say("Not on this page.", C_ACCENT);
        s_find_said = 1;
        return;
    }
    s_hit_line = at / w; s_hit_col = at % w; s_hit_gen = s_pg.gen;
    if (s_hit_line < s_top || s_hit_line >= s_top + s_vh) {
        s_top = s_hit_line - s_vh / 3;
        if (s_top > s_pg.lines - s_vh) s_top = s_pg.lines - s_vh;
        if (s_top < 0) s_top = 0;
    }
    {   /* which one it is, of how many */
        int n = 0, of = 0, k;
        for (k = 0; k < total; k++) if (found_at(k / w, k % w)) { of++; if (k <= at) n++; }
        s_hit_n = n; s_hit_of = of;
    }
    if (s_pg.cells[at].link) s_sel = s_pg.cells[at].link;   /* on a link: enter follows it */
    else s_sel = 0;
    fmt_str(m, sizeof m, "%u of %u.  \1n\1 next, \1N\1 the one before, \1esc\1 clears.", (u32)s_hit_n, (u32)s_hit_of);
    say(m, C_DIM);
    s_find_said = 1;
}

#pragma GCC push_options
#pragma GCC optimize("Os")       /* small over fast: a page of our own, once a key */
/* Text safe to put into a page we write ourselves. */
static int html_text(char *out, int n, int cap, const char *t)
{
    for (; *t && n < cap - 8; t++) {
        if (*t == '<') { out[n++] = '&'; out[n++] = 'l'; out[n++] = 't'; out[n++] = ';'; }
        else if (*t == '&') { out[n++] = '&'; out[n++] = 'a'; out[n++] = 'm'; out[n++] = 'p'; out[n++] = ';'; }
        else if (*t == '"') { out[n++] = '&'; out[n++] = '#'; out[n++] = '3'; out[n++] = '4'; out[n++] = ';'; }
        else out[n++] = *t;
    }
    return n;
}

/* The same, for a page made with fmt_str: what a station, a file or a
 * server said about itself is shown as words, never read as tags.  Four
 * at a time, each until the fifth after it. */
static const char *esc(const char *t)
{
    static char b[4][400];
    static int at;
    char *o = b[at++ & 3];
    o[html_text(o, 0, (int)sizeof b[0], t)] = 0;
    return o;
}

static int put(char *out, int n, int cap, const char *t)
{
    while (*t && n < cap - 1) out[n++] = *t++;
    return n;
}

/* One bookmark: its name, and its address on the line under it, both one
 * link, so Tab stops at it once. */
static int mark_link(char *page, int n, int cap, int i)
{
    n = put(page, n, cap, "<a href=\"");
    n = html_text(page, n, cap, s_mark[i].url);
    n = put(page, n, cap, "\">");
    if (s_mark[i].title[0]) {
        n = html_text(page, n, cap, s_mark[i].title);
        n = put(page, n, cap, "<br>");
    }
    n = html_text(page, n, cap, s_mark[i].url);
    return put(page, n, cap, "</a>");
}

/* The home page and the bookmarks page, made here in turn.  What they
 * show comes from BOOKMARK.TXT, 8 KB at most: each address twice, each
 * byte five at most once made safe, and the words around them. */
static char s_mypage[sizeof s_home_top + sizeof s_home_help + 2 * 5 * 8192 + MARKS * 60 + 600];

/* The page's certificate and connection, as a page of its own; bksp goes
 * back to the page. */
static void cert_show(void)
{
    int sec, chk;
    (void)conn_shown(&sec, &chk);
    if (!sec) { say("Not encrypted: there is no certificate to show.", C_DIM); return; }
    s_cert_shown = 1;
    A->wire("[browzer] c: the certificate\n");
    draw();
}


static void home(void)
{
    char *page = s_mypage;
    int n = 0, i, pass, cap = (int)sizeof s_mypage;

    marks_read();
    n = put(page, n, cap, s_home_top);
    n = put(page, n, cap, "<h2>Your bookmarks</h2>");
    if (!s_nmarks)
        n = put(page, n, cap, "<p>None yet. On any page, <kbd>b</kbd> keeps it here.</p>");
    else {
        for (pass = 0; pass < 2; pass++)              /* the ones put first, then the rest */
            for (i = 0; i < s_nmarks; i++) {
                if ((s_mark[i].home ? 0 : 1) != pass) continue;
                n = put(page, n, cap, "<p>");
                n = mark_link(page, n, cap, i);
                n = put(page, n, cap, "</p>");
            }
    }
    n = put(page, n, cap, s_home_help);
    page[n] = 0;
    {
        char t[64];
        fmt_str(t, sizeof t, "[page] home: %u bookmarks\n", (u32)s_nmarks);
        A->wire(t);
    }
    http_page_html(page, &s_pg);
    fmt_str(s_pg.url, sizeof s_pg.url, "flopos:home");
    s_top = 0;
    s_sel = 0;
}

/* The list of them, as a page: pick one with tab, then p or d. */
static void marks_page(void)
{
    char *page = s_mypage;
    int n = 0, i, cap = (int)sizeof s_mypage;

    marks_read();
    n = put(page, n, cap, "<title>bookmarks</title><h1>Bookmarks</h1>");
    if (!s_nmarks)
        n = put(page, n, cap, "<p>None yet. On any page, <kbd>b</kbd> keeps it here.</p>");
    else {
        n = put(page, n, cap, "<p><kbd>tab</kbd> picks one, <kbd>enter</kbd> goes there, <kbd>p</kbd> puts it first on the home page "
                              "or back among the rest, <kbd>d</kbd> deletes it.</p>");
        for (i = 0; i < s_nmarks; i++) {
            n = put(page, n, cap, "<p>");
            if (s_mark[i].home) n = put(page, n, cap, "<b>first</b> ");
            n = mark_link(page, n, cap, i);
            n = put(page, n, cap, "</p>");
        }
    }
    page[n] = 0;
    http_page_html(page, &s_pg);
    fmt_str(s_pg.url, sizeof s_pg.url, "flopos:bookmarks");
}

static int on_marks_page(void)
{
    return s_pg.url[0] == 'f' && s_pg.url[7] == 'b';            /* flopos:bookmarks */
}

static void mark_this(void)
{
    Mark *m;
    int i;
    marks_read();
    if (s_pg.url[0] == 'f' && s_pg.url[1] == 'l') { say("That is one of mine; there is nothing to keep.", C_ACCENT); return; }
    if (mark_find(s_pg.url) >= 0) { say("Already in your bookmarks. \1m\1 shows them.", C_DIM); return; }
    if (s_nmarks >= MARKS) { say("The bookmarks are full. d on one in m makes room.", C_ACCENT); return; }
    m = &s_mark[s_nmarks];
    for (i = 0; s_pg.url[i] && i < PAGE_HREF_MAX - 1; i++) m->url[i] = s_pg.url[i];
    m->url[i] = 0;
    for (i = 0; s_pg.title[i] && i < 63; i++) m->title[i] = s_pg.title[i] == '\n' ? ' ' : s_pg.title[i];
    m->title[i] = 0;
    m->home = 0;
    s_nmarks++;
    if (!marks_write()) {                        /* not kept on the floppy: not kept */
        s_nmarks--;
        say("Could not write BOOKMARK.TXT to the floppy, or it is full. d on one in m makes room.", C_ACCENT);
        return;
    }
    say("Added to your bookmarks, which the home page lists. \1m\1 lists them too, to change them.", C_ACCENT);
}

/* p or d on the bookmarks page, for the bookmark picked. */
static void mark_change(int key)
{
    char url[PAGE_HREF_MAX + 16];
    int i, top = s_top;
    if (!s_sel || field_of(s_sel)) { say("Pick one with tab first.", C_ACCENT); return; }
    for (i = 0; page_href(&s_pg, s_sel - 1)[i] && i < (int)sizeof url - 1; i++) url[i] = page_href(&s_pg, s_sel - 1)[i];
    url[i] = 0;
    i = mark_find(url);
    if (i < 0) return;
    if (key == 'd') {
        if (!s_del_armed) { s_del_armed = 1; say("d again deletes it.", C_ACCENT); return; }
        s_del_armed = 0;
        for (; i < s_nmarks - 1; i++) s_mark[i] = s_mark[i + 1];
        s_nmarks--;
    } else {
        s_mark[i].home = !s_mark[i].home;
    }
    if (!marks_write()) { say("Could not write BOOKMARK.TXT to the floppy.", C_ACCENT); return; }
    marks_page();
    s_top = top;
    say(key == 'd' ? "Deleted." : "Changed. \1h\1 shows the home page.", C_DIM);
}
#pragma GCC pop_options

/* An .m4a too big to keep, with its index after the sound (the first
 * bytes said where: s_late_at): the index asked for alone, from there to
 * the end (an HTTP Range request), read into the half of s_dl a stream
 * leaves free, then the sound from its start to the index, played as any
 * stream.  A server that sends files only whole cannot do that: why goes
 * in s_late_why, and the state comes back. */
static const char *s_late_why;
static int late_index(void)
{
    char url[URL_MAX];
    int i;
    for (i = 0; s_dl_url[i] && i < (int)sizeof url - 1; i++) url[i] = s_dl_url[i];
    url[i] = 0;
    s_late = 1; s_dl_state = DL_NONE; s_dl_len = 0;
    web_range_from = s_late_at;
    (void)http_load(url, &s_pg, 0);
    s_late_why = s_dl_state != DL_BIG ? 0 : web_ranges ? "Its index is too big to keep: 1 MB at most.\n"
               : "This server sends only whole files, and browzer keeps 2 MB at most.\n";
    if (s_late_why) A->wire(s_late_why);
    if (s_dl_state == DL_CAME) {
        s_in.buf = s_dl; s_in.len = s_dl_len; s_in.pos = 0; s_in.done = 1; s_in.base = s_late_at; s_in.hunt = 0;
        mp4_room(s_dl + ST_MAX, DL_MAX - ST_MAX);
        s_dl_state = DL_UNPLAYABLE;
        if (mp4_index(&s_in, &s_dec)) {
            if (s_dec.len_ms) s_dec.kbps = (int)((double)(s_late_at - s_late_from) * 8.0 / s_dec.len_ms);
            s_late = 2;
            web_range_from = s_late_from; web_range_to = s_late_at - 1;
            (void)http_load(url, &s_pg, 0);
        }
    }
    s_late = 0;
    web_range_from = web_range_to = 0;
    return s_dl_state ? s_dl_state : DL_BROKE;
}

#define MADE_MAX 1000                    /* of s_mypage, for a page made to say what came instead of one */
#pragma GCC push_options
#pragma GCC optimize("Os")
/* A page of our own for one that did not come: what happened in technical
 * words (its kind, then the details), then in human ones, then the keys. */
static void explain(const char *title, const char *kind, const char *tech, const char *human, const char *keys)
{
    fmt_str(s_mypage, MADE_MAX,
            "<title>%s</title><h2>Technical %sDescription</h2><p>%s - %s</p>"
            "<h2>In human:</h2><p>%s</p><p>%s<kbd>backspace</kbd> goes back, <kbd>g</kbd> goes somewhere else.</p>",
            title, kind[5] == '2' ? "" : "Error ", kind, tech, human, keys);   /* "HTTP 2..": empty, but no error */
    http_page_html(s_mypage, &s_pg);
}
#define AGAIN "<kbd>r</kbd> tries again, "

/* The server answered with a code and no page to go with it: what the
 * code means, as a page.  How it came (the padlock) stays. */
static void code_page(void)
{
    char kind[56], t[96];
    int st = s_pg.status, sec = s_pg.secure, pq = s_pg.pq;
    const char *name, *tech, *says = http_code_says(st, &name, &tech);
    fmt_str(kind, sizeof kind, "HTTP %u%s%s", (u32)st, name[0] ? " " : "", name);
    explain(kind + 5, kind, tech, says, AGAIN);
    script_none();
    s_pg.status = st; s_pg.secure = sec; s_pg.pq = pq;
    fmt_str(t, sizeof t, "[page] explained: %u %s\n", (u32)st, name);
    A->wire(t);
}
#pragma GCC pop_options

/* A page, or the answer to a form sent to url (post). */
static void go_with(const char *url, const Post *post)
{
    int loaded;
    s_loads++;
    if (!s_redial) s_hush = 0;           /* somewhere new: its own chances */
    s_top = 0;
    s_sel = 0;
    s_typing = -1;
    s_choosing = -1;
    if (url[0] == 'f' && url[1] == 'l' && url[2] == 'o' && url[3] == 'p') { home(); return; }
    s_loading = 1;
    s_pg.title[0] = 0;
    s_pg.lines = 1;
    {   /* the first time: the network joined and the clock set from the time
         * servers, seconds on this machine; said, not left to look frozen */
        static int said;
        if (!said) {
            fmt_str(s_pg.note, sizeof s_pg.note, "Joining the network, setting the clock...");
            s_pg.note_col = C_BUSY;
            said = 1;
        }
    }
    progress();
    if (!A->net_online()) {
        page_clear(&s_pg);
        fmt_str(s_pg.note, sizeof s_pg.note, web_stop_said() ? "Stopped." : "No network. Try the network command.");
        { char t[64]; fmt_str(t, sizeof t, "[web] %s\n", s_pg.note); A->wire(t); }   /* as web.c's notes go */
        s_pg.note_col = C_ACCENT;
        s_loading = 0;
        return;
    }
    s_dl_state = 0;
    web_raw_id = s_slot[s_cur] * 2;      /* the page as it comes, kept for its tab */
    web_raw_len = 0; web_raw_ok = 1; web_raw_html = 1;
    A->tabs_write(web_raw_id, 0, 0, 0);
    loaded = http_load(url, &s_pg, post);
    web_raw_id = -1;
    s_posted = post != 0;
    s_raw_len = web_raw_len; s_raw_html = web_raw_html;
    s_raw_ok = loaded && web_raw_ok && !s_dl_state && web_raw_len;
    if (s_dl_state) {
        /* Not a page: what came instead. */
        char *html = s_mypage;
        char name[64], hname[400];
        const char *what = 0, *u;
        int i, k = 0, st = s_dl_state, small, keeps = 0;
        s_dl_state = DL_NONE;
        for (u = s_dl_url, i = 0; s_dl_url[i]; i++) if (s_dl_url[i] == '/') u = s_dl_url + i + 1;
        while (u[k] && u[k] != '?' && u[k] != '#' && k < 63) { name[k] = u[k]; k++; }
        name[k] = 0;
        /* Small enough for the music player: kept as it came, since a
         * song is changed where it lies by loading it. */
        small = st == DL_CAME && s_dl_len <= PLAYER_BYTES_MAX && s_dl_len <= DL_MAX / 2 && !hls_is(s_dl, s_dl_len) && !is_playlist();
        if (small) memcpy(s_dl + DL_MAX / 2, s_dl, s_dl_len);
        if (stream_name() && stream_name() != s_title) fmt_str(name, sizeof name, "%s", stream_name());
        if (!name[0]) fmt_str(name, sizeof name, "%s", s_station[0] ? s_station : "this");
        hname[html_text(hname, 0, (int)sizeof hname, name)] = 0;   /* the server's words: shown, never read as tags */

        /* A station that hung up is called again, five times at most in a
         * row; a minute of listening starts the count again. */
        if (st == DL_STREAM_END && !s_esc && !web_stopped() && s_live) {
            if (A->ms() - s_conn_ms > 60000) s_redials = 0;
            if (s_redials < 5) {
                char again[PAGE_HREF_MAX + 16];
                for (i = 0; s_dl_url[i] && i < (int)sizeof again - 1; i++) again[i] = s_dl_url[i];
                again[i] = 0;
                s_redials++;
                s_redial = 1;
                go_with(again, 0);
                s_redial = 0;
                return;
            }
        }

        if (st == DL_CAME && hls_is(s_file, s_dl_len)) st = hls_play();   /* pieces, followed */
        if (st == DL_LATE) st = late_index();
        if (st == DL_CAME && is_playlist()) {
            /* Each of its servers in turn, until one answers with sound. */
            char cand[4][PAGE_HREF_MAX + 16];
            int nc = 0, c;
            while (nc < 4 && playlist_url(cand[nc], (int)sizeof cand[0], nc)) nc++;
            for (c = 0; c < nc; c++) {
                s_answered = 0;
                go_with(cand[c], 0);
                if (s_answered || s_esc || web_stopped()) return;
            }
            if (nc) return;
            what = "<p>A playlist, but with no address in it that browzer can follow.</p>";
        }
        if (what) {
            fmt_str(html, MADE_MAX, "<title>%s</title><h1>%s</h1>%s", hname, hname, what);
        } else if (small && tracker_load(s_dl, s_dl_len, PLAYER_BYTES_MAX, 22050) &&
                   (music_stop(), keeps = A->player_bytes(s_dl + DL_MAX / 2, s_dl_len, song_name(name, tracker_kind())))) {
            /* A song small enough for the music player, which loads its own
             * copy (s_dl + DL_MAX / 2, as it came) just as it loaded here. */
            fmt_str(html, MADE_MAX, "<title>%s</title><h1>%s</h1><p>A %u-channel %s song, in the music player.</p>"
                    "<p>It plays on whatever is open, browzer closed too: the HUD shows it. <kbd>s</kbd> stops it.</p>",
                    tracker_title()[0] ? esc(tracker_title()) : hname, tracker_title()[0] ? esc(tracker_title()) : hname,
                    (u32)tracker_channels(), tracker_kind());
        } else if (st == DL_CAME && (!small || (memcpy(s_dl, s_dl + DL_MAX / 2, s_dl_len), 1)) &&
                   tracker_load(s_file, s_dl_len, s_file_cap, 22050)) {
            /* Loaded once only: loading changes the file where it lies. */
            if (music_start(1, 0)) {
                keeps = 1;
                s_lock = 1;
                tracker_rate(s_rate);
                s_lock = 0;
                music_feed();
                fmt_str(html, MADE_MAX, "<title>%s</title><h1>%s</h1><p>A %u-channel %s song, playing.</p>"
                        "<p>It goes on playing while you browse. <kbd>s</kbd> stops it.</p>",
                        tracker_title()[0] ? esc(tracker_title()) : hname, tracker_title()[0] ? esc(tracker_title()) : hname,
                        (u32)tracker_channels(), tracker_kind());
            } else
                fmt_str(html, MADE_MAX, "<title>no sound</title><h1>%s</h1><p>A song -- but this machine has "
                        "no sound card that plays recordings.</p>", hname);
        } else if (st == DL_CAME) {
            s_in.buf = s_file; s_in.len = s_dl_len; s_in.pos = 0; s_in.done = 1; s_in.base = 0; s_in.hunt = 0;
            s_buffering = 0;
            if (audio_detect(&s_in, &s_dec, s_dl_type) == 1) {
                const char *kind = s_dec.kind, *k = kbps_text();
                if (small && (music_stop(), keeps = A->player_bytes(s_dl, s_dl_len, name))) {
                    fmt_str(html, MADE_MAX, "<title>%s</title><h1>%s</h1><p>%s%s, in the music player.</p>"
                            "<p>It plays on whatever is open, browzer closed too: the HUD shows it. <kbd>s</kbd> stops it.</p>",
                            hname, hname, kind, k);
                } else if (music_start(2, s_dec.rate)) {
                    keeps = 1;
                    fmt_str(s_title, sizeof s_title, "%s", name);
                    music_feed();
                    fmt_str(html, MADE_MAX, "<title>%s</title><h1>%s</h1><p>%s%s, playing.</p>"
                            "<p>It goes on playing while you browse. <kbd>s</kbd> stops it.</p>",
                            hname, hname, s_dec.kind, kbps_text());
                } else
                    fmt_str(html, MADE_MAX, "<title>no sound</title><h1>%s</h1><p>A recording -- but this "
                            "machine has no sound card that plays recordings.</p>", hname);
            } else
                fmt_str(html, MADE_MAX, "<title>a file</title><h1>Not a page</h1><p>That is %s, %u bytes, "
                        "and browzer cannot show it or play it.</p>", esc(s_dl_type), s_dl_len);
        } else if (st == DL_STREAM_END) {
            fmt_str(html, MADE_MAX, "<title>%s</title><h1>%s</h1><p>%s</p>%s%s%s",
                    s_station[0] ? esc(s_station) : hname, s_station[0] ? esc(s_station) : hname,
                    s_esc ? "Stopped." : s_live ? "The station stopped answering, five times running." :
                    s_music ? "That was all of it; the last of it is still playing." : "The stream ended.",
                    s_now[0] ? "<p>Last playing: " : "", s_now[0] ? esc(s_now) : "", s_now[0] ? "</p>" : "");
        } else if (s_late_why) {
            fmt_str(html, MADE_MAX, "<title>%s</title><h1>%s</h1><p>That is an .m4a with its index after the sound. %s</p>",
                    hname, hname, s_late_why);
            s_late_why = 0;
        } else if (st == DL_UNPLAYABLE && s_hls_why) {
            fmt_str(html, MADE_MAX, "<title>%s</title><h1>%s</h1><p>That is a radio stream in pieces (HLS). %s</p>",
                    hname, hname, s_hls_why);
            s_hls_why = 0;
        } else if (st == DL_UNPLAYABLE) {
            fmt_str(html, MADE_MAX, "<title>%s</title><h1>%s</h1><p>That is %s, which browzer cannot play "
                    "(mp3, mp2, AAC, .m4a, Ogg, Opus, FLAC, wav, .mod, .xm, .s3m and .it it can).</p>", hname, hname, esc(s_dl_type));
        } else if (st == DL_NOCARD) {
            fmt_str(html, MADE_MAX, "<title>no sound</title><h1>%s</h1><p>This machine has no sound card "
                    "that plays recordings.</p>", hname);
        } else if (st == DL_BIG) {
            static const char *const most[] = {
                " (7 MB at most for a song or a recording, 2 MB for anything else)",
                "",                                  /* (was: a page's scripts; following the link leaves them) */
                " while a big song is playing (2 MB at most then)" };
            char size[24];
            if (s_big_len > DL_MAX) fmt_str(size, sizeof size, "%u.%u MB", s_big_len >> 20, ((s_big_len & 0xFFFFFu) * 10) >> 20);
            else fmt_str(size, sizeof size, "over %u MB", s_dl_len > DL_MAX ? 7u : 2u);   /* it did not say how big */
            fmt_str(html, MADE_MAX, "<title>a file</title><h1>Not a page</h1><p>That is %s, %s: too big to "
                    "open here%s.</p><p><kbd>Ctrl+S</kbd> saves it to the inventory, any size; a song or "
                    "recording plays from there.</p>", esc(s_dl_type), size, most[s_big_why]);
        } else {
            fmt_str(html, MADE_MAX, "<title>a file</title><h1>Not a page</h1><p>It stopped coming before "
                    "it was all here.</p>");
        }
        if (!s_music) file_home();       /* borrowed, and nothing plays from it */
        http_page_html(html, &s_pg);
        if (keeps) {                     /* music began: these words are the tab's page, so that coming
                                            back to the tab draws them and fetches nothing (the song goes on) */
            u32 hl = 0;
            while (html[hl]) hl++;
            s_raw_ok = A->tabs_write(s_slot[s_cur] * 2, 0, (const u8 *)html, hl);
            s_raw_len = hl; s_raw_html = 1;
        }
        script_none();                   /* a page of mine: no scripts of the last one's */
        for (i = 0; s_dl_url[i] && i < (int)sizeof s_pg.url - 1; i++) s_pg.url[i] = s_dl_url[i];
        s_pg.url[i] = 0;
        s_loading = 0;
        return;
    }
    if (!loaded && s_pg.lines <= 1 && s_pg.col == 0) {
        /* Nothing came: say why on the page itself, not only in the
         * status line, and keep the address so r can try again. */
        char why[128], where[PAGE_HREF_MAX + 16];
        int i;
        for (i = 0; s_pg.note[i]; i++) why[i] = s_pg.note[i];
        why[i] = 0;
        for (i = 0; s_pg.url[i]; i++) where[i] = s_pg.url[i];
        where[i] = 0;
        {
            /* page_clear forgets these: read first, the last put back so a can still go anyway */
            int untrusted = s_pg.untrusted, wanted = s_pg.wanted_cert;
            const char *kind, *human = web_fail_says(why, &kind);
            if (wanted) {
                char alert[48];
                fmt_str(alert, sizeof alert, "TLS alert %d, %s", wanted, wanted == 116 ? "certificate_required"
                        : wanted == 42 ? "bad_certificate" : "handshake_failure");
                explain("not on the list", alert, "This site wants a certificate of your own, and you don't have any.",
                        "Look buddy, you're not on the list. You're probably not supposed to be here.", "");
                A->wire("[page] not on the list: it wanted a certificate of ours\n");
            } else if (untrusted)
                explain("who is this?", "Certificate not trusted", esc(why),
                        "This site could not prove who it is. Somebody may be pretending to be it, or the site is set "
                        "up wrong, or this laptop's clock is.",
                        "<kbd>a</kbd> goes there anyway, unchecked: type nothing private. ");
            else if (!kind[0]) {
                fmt_str(s_mypage, MADE_MAX, "<title>stopped</title><h2>Stopped.</h2><p>" AGAIN
                        "<kbd>backspace</kbd> goes back, <kbd>g</kbd> goes somewhere else.</p>");
                http_page_html(s_mypage, &s_pg);
            } else {
                char t[96];
                explain("could not open it", kind, why[0] ? esc(why) : "Nothing answered.", human, AGAIN);
                fmt_str(t, sizeof t, "[page] explained: %s\n", kind);
                A->wire(t);
            }
            script_none();
            s_pg.untrusted = untrusted;  /* so a can still go anyway        */
        }
        for (i = 0; where[i]; i++) s_pg.url[i] = where[i];
        s_pg.url[i] = 0;
        fmt_str(s_pg.note, sizeof s_pg.note, "%s", why);
        s_pg.note_col = C_ACCENT;
    }
    /* A site's own words for it are left as they are (its "are you human?"
     * page is a 403 too), and the status line says what the code means. */
    if (loaded && s_pg.status && !s_raw_len && (s_pg.status >= 300 || !s_pg.bytes)) code_page();
    if (loaded && s_pg.status >= 300) {
        http_code_line(s_pg.note, sizeof s_pg.note, s_pg.status);
        s_pg.note_col = C_ACCENT;
    }
    s_loading = 0;
    if (s_pg.status >= 200 && s_pg.status < 300) {
        if (s_pg.secure && s_pg.checked)
            fmt_str(s_pg.note, sizeof s_pg.note, "%s, vouched for by %s",
                    s_pg.pq ? "encrypted, post-quantum" : "encrypted", s_pg.who);
        else if (s_pg.secure)
            fmt_str(s_pg.note, sizeof s_pg.note, "%s -- NOT checked, could be anybody",
                    s_pg.pq ? "encrypted, post-quantum" : "encrypted");
        else
            fmt_str(s_pg.note, sizeof s_pg.note, "%u bytes, not encrypted", s_pg.bytes);
        s_pg.note_col = s_pg.secure && !s_pg.checked ? C_ACCENT : C_DIM;
        if (script_note()[0] && (!s_pg.secure || s_pg.checked)) {
            fmt_str(s_pg.note, sizeof s_pg.note, "%s", script_note());
            s_pg.note_col = C_DIM;
        }
        if (s_pg.cut && (!s_pg.secure || s_pg.checked)) page_cut(&s_pg);   /* a box cut as the page came */
    }
}

static void go(const char *url) { go_with(url, 0); }

/* A page that asked to be loaded again (<meta refresh>): chat pages without
 * JavaScript show new messages this way.  Only short waits are kept --
 * thirty seconds or less, or ten to go somewhere else -- so a page that
 * merely refreshes its news now and then is left alone.  The same page
 * comes back where it was scrolled to. */
static int refresh_wanted(void)
{
    if (!s_pg.refresh) return 0;
    return s_pg.refresh_url[0] ? s_pg.refresh <= 10 : s_pg.refresh <= 30;
}

static void refresh_page(void)
{
    char u[PAGE_HREF_MAX + 16];
    int top = s_top, sel = s_sel, same = 1, i;
    if (s_pg.refresh_url[0]) {
        if (!url_resolve(s_pg.url, s_pg.refresh_url, u, sizeof u)) { s_pg.refresh = 0; return; }
    } else {
        for (i = 0; s_pg.url[i] && i < (int)sizeof u - 1; i++) u[i] = s_pg.url[i];
        u[i] = 0;
    }
    for (i = 0; u[i] || s_pg.url[i]; i++) if (u[i] != s_pg.url[i]) { same = 0; break; }
    go(u);
    if (same) {
        s_top = top < s_pg.lines ? top : 0;
        s_sel = sel <= s_pg.nlinks ? sel : 0;
    }
}

/* ---- forms ----------------------------------------------------------------- */
/* A form as it is sent: pieces -- a field's name or value in the page's
 * pool, or words of our own -- each written out its way, a few KB at a
 * time as the connection takes them (Post, web.h): a box of half a
 * megabyte needs no copy.  URL-encoded, letters and digits go as they
 * are, a space as +, anything else as %XX; multipart, as they are, a line
 * end as CR LF, and in a name a quote or line end as %22, %0A. */
enum { PC_RAW, PC_URL, PC_CRLF, PC_NAME };
typedef struct { const char *p; u32 n; u8 how; } Piece;
#define PIECES (PAGE_FIELDS * 5 + 2)
static Piece s_pc[PIECES];
static int   s_npc, s_pi;                /* the pieces, the one being sent   */
static u32   s_po;                       /* and how far into it              */
static char  s_bound[40], s_ctype[72];

static __attribute__((noinline)) void piece(const char *p, u32 n, int how)
{
    if (s_npc < PIECES) { s_pc[s_npc].p = p; s_pc[s_npc].n = n; s_pc[s_npc++].how = (u8)how; }
}
static __attribute__((noinline)) void piece_s(const char *p) { u32 n = 0; while (p[n]) n++; piece(p, n, PC_RAW); }

static u32 form_part(u8 *out, u32 cap, int first)
{
    static const char hexd[] = "0123456789ABCDEF";
    u32 n = 0;
    if (first) { s_pi = 0; s_po = 0; }
    while (s_pi < s_npc) {
        const Piece *p = &s_pc[s_pi];
        u8 c, b[6];
        int k = 0, how = p->how;
        if (s_po >= p->n) { s_pi++; s_po = 0; continue; }
        c = (u8)p->p[s_po];
        if (how == PC_URL && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                              c == '-' || c == '_' || c == '.' || c == '*')) b[k++] = c;
        else if (how == PC_URL && c == ' ') b[k++] = '+';
        else if ((how == PC_URL || how == PC_CRLF) && c == '\n') {
            if (how == PC_URL) { b[k++] = '%'; b[k++] = '0'; b[k++] = 'D'; b[k++] = '%'; b[k++] = '0'; b[k++] = 'A'; }
            else { b[k++] = '\r'; b[k++] = '\n'; }
        } else if (how == PC_URL || (how == PC_NAME && (c == '"' || c == '\n' || c == '\r'))) {
            b[k++] = '%'; b[k++] = (u8)hexd[c >> 4]; b[k++] = (u8)hexd[c & 15];
        } else b[k++] = c;
        if (n + (u32)k > cap) break;
        memcpy(out + n, b, (u32)k);
        n += (u32)k;
        s_po++;
    }
    return n;
}

/* Send the form that field belongs to: every named box and hidden value
 * in it, and the button, if a button was what sent it. */
static void submit(PageField *by)
{
    PageForm *form;
    if (by->form == FORM_NONE) return;                 /* nothing to send it to */
    /* From an encrypted page to a plain http address: what was typed would
     * travel where anyone on the way can read it, so ask first.  Anything
     * else is sent as asked, to whatever site the form names. */
    if (!s_send_ok && s_pg.url[4] == 's') {
        char to[PAGE_HREF_MAX + 16];
        const char *act = s_pg.forms[by->form].action;
        Url u;
        if (url_resolve(s_pg.url, act[0] ? act : s_pg.url, to, sizeof to) && url_parse(to, &u) && !u.secure) {
            s_send_armed = (int)(by - s_pg.fields) + 1;
            A->wire("[page] asks first: this form would go unencrypted\n");
            return;
        }
    }
    if (script_submit(&s_pg, by->form)) return;        /* a script took it      */
    form = &s_pg.forms[by->form];
    char url[PAGE_HREF_MAX + 16];
    int i, multi = form->post == 2;
    Post post;
    u32 n;

    if (multi) {
        u8 r[8];
        A->random(r, sizeof r);
        fmt_str(s_bound, sizeof s_bound, "--browzer%x%x%x%x%x%x%x%x", r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
        fmt_str(s_ctype, sizeof s_ctype, "multipart/form-data; boundary=%s", s_bound + 2);
    }
    s_npc = 0;
    for (i = 0; i < s_pg.nfields; i++) {
        PageField *f = &s_pg.fields[i];
        if (f->form != by->form || !f->nlen) continue;
        if (f->kind == FK_SUBMIT && f != by) continue;
        if ((f->kind == FK_CHECK || f->kind == FK_RADIO) && !f->on) continue;
        if (f->kind == FK_SELECT && !f->nopt) continue;
        if (multi) {
            piece_s(s_bound); piece_s("\r\nContent-Disposition: form-data; name=\"");
            piece(s_pg.pool + f->name, f->nlen, PC_NAME); piece_s("\"\r\n\r\n");
            piece(s_pg.pool + f->val, f->vlen, PC_CRLF); piece_s("\r\n");
        } else {
            if (s_npc) piece_s("&");
            piece(s_pg.pool + f->name, f->nlen, PC_URL); piece_s("=");
            piece(s_pg.pool + f->val, f->vlen, PC_URL);
        }
    }
    if (multi) { piece_s(s_bound); piece_s("--\r\n"); }
    if (!url_resolve(s_pg.url, form->action[0] ? form->action : s_pg.url, url, sizeof url)) {
        fmt_str(s_pg.note, sizeof s_pg.note, "The form says to send it nowhere I can find.");
        s_pg.note_col = C_ACCENT;
        return;
    }
    if (form->post) {
        static u8 scratch[4096];
        u32 m = form_part(scratch, sizeof scratch, 1);
        for (n = 0; m; m = form_part(scratch, sizeof scratch, 0)) n += m;   /* how long it is */
        post.type = multi ? s_ctype : "application/x-www-form-urlencoded";
        post.len = n;
        post.part = form_part;
        push_history();
        go_with(url, &post);
    } else {
        /* A GET form: what it says goes after a ? in the address. */
        int k = 0;
        while (url[k] && url[k] != '?' && url[k] != '#') k++;
        url[k++] = '?';
        n = form_part((u8 *)url + k, (u32)((int)sizeof url - 1 - k), 1);
        if (s_pi < s_npc) {
            fmt_str(s_pg.note, sizeof s_pg.note, "Too much to send in an address.");
            s_pg.note_col = C_ACCENT;
            return;
        }
        url[k + (int)n] = 0;
        push_history();
        go(url);
    }
}

/* One character (a key, or a letter as FLOPOS writes them) into the box
 * being typed into, as UTF-8.  0, and said, when the box is full. */
static int type_char(PageField *f, int k)
{
    char b[3];
    int n = 0, i;
    unsigned cp = k >= 0x80 && k < 0x110000 ? a_unicode(k) : 0;   /* not the arrows and such */
    if (cp >= 0x800) {
        b[0] = (char)(0xE0 | (cp >> 12)); b[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        b[2] = (char)(0x80 | (cp & 0x3F)); n = 3;
    } else if (cp) {
        b[0] = (char)(0xC0 | (cp >> 6)); b[1] = (char)(0x80 | (cp & 0x3F)); n = 2;
    } else if (k == '\n' || (k >= 32 && k < 127)) {
        b[0] = (char)k; n = 1;
    }
    if (!n) return 1;
    if (!page_field_room(&s_pg, f, f->vlen + (u32)n)) return 0;   /* and said */
    for (i = 0; i < n; i++) s_pg.pool[f->val + f->vlen++] = b[i];
    return 1;
}

static void unchar(PageField *f)
{
    if (!f->vlen) return;
    f->vlen--;
    while (f->vlen && (s_pg.pool[f->val + f->vlen] & 0xC0) == 0x80) f->vlen--;  /* the whole letter */
    page_field_show(&s_pg, (int)(f - s_pg.fields));
}

/* What was typed into the address bar: an address, or words to look for. */
static void go_typed(const char *t)
{
    char url[PAGE_HREF_MAX + 16];
    int i, n = 0, dot = 0, space = 0, scheme = 0;

    for (i = 0; t[i]; i++) {
        if (t[i] == '.') dot = 1;
        if (t[i] == ' ') space = 1;
        if (t[i] == ':' && t[i + 1] == '/' && t[i + 2] == '/') scheme = 1;
    }
    if (scheme) {
        for (i = 0; t[i] && n < (int)sizeof url - 1; i++) url[n++] = t[i];
    } else if (dot && !space) {
        fmt_str(url, sizeof url, "http://%s", t);
        n = -1;
    } else {
        /* Words: ask DuckDuckGo's plain page, spelled the way a query
         * is spelled. */
        static const char hexd[] = "0123456789ABCDEF";
        const char *pre = "https://lite.duckduckgo.com/lite/?q=";
        for (i = 0; pre[i]; i++) url[n++] = pre[i];
        for (i = 0; t[i] && n < (int)sizeof url - 4; i++) {
            u8 c = (u8)t[i];
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                c == '-' || c == '_' || c == '.' || c == '~') url[n++] = (char)c;
            else if (c == ' ') url[n++] = '+';
            else { url[n++] = '%'; url[n++] = hexd[c >> 4]; url[n++] = hexd[c & 15]; }
        }
    }
    if (n >= 0) url[n] = 0;
    push_history();
    go(url);
}

/* g: the address, ready to change, the caret at its end. */
static void edit_start(void)
{
    int i = 0;
    s_editing = 1;
    s_ui_ctrl_ok = 1;
    s_edit_anc = -1;
    if (!(s_pg.url[0] == 'f' && s_pg.url[1] == 'l' && s_pg.url[2] == 'o' && s_pg.url[3] == 'p'))
        for (; s_pg.url[i] && i < PAGE_HREF_MAX - 1; i++) s_edit[i] = s_pg.url[i];
    s_edit_len = s_edit_cur = i;
}

/* The address field's text from a to b taken out; the caret left at a. */
static void edit_cut(int a, int b)
{
    memmove(s_edit + a, s_edit + b, (u32)(s_edit_len - b));
    s_edit_len -= b - a;
    s_edit_cur = a;
    s_edit_anc = -1;
}

/* Whatever is picked, taken out; 0 if nothing was. */
static int edit_cut_sel(void)
{
    int a, b;
    if (s_edit_anc < 0 || s_edit_anc == s_edit_cur) { s_edit_anc = -1; return 0; }
    a = s_edit_anc < s_edit_cur ? s_edit_anc : s_edit_cur;
    b = s_edit_anc < s_edit_cur ? s_edit_cur : s_edit_anc;
    edit_cut(a, b);
    return 1;
}

/* The caret to at; with shift held the selection grows or shrinks to it. */
static void edit_move(int at, int extend)
{
    if (extend) { if (s_edit_anc < 0) s_edit_anc = s_edit_cur; }
    else s_edit_anc = -1;
    s_edit_cur = at < 0 ? 0 : at > s_edit_len ? s_edit_len : at;
}

/* Words in an address end at its punctuation: / . ? & = and the like. */
static int edit_word_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
}
static int edit_word(int at, int dir)
{
    if (dir < 0) {
        while (at > 0 && !edit_word_char(s_edit[at - 1])) at--;
        while (at > 0 && edit_word_char(s_edit[at - 1])) at--;
    } else {
        while (at < s_edit_len && !edit_word_char(s_edit[at])) at++;
        while (at < s_edit_len && edit_word_char(s_edit[at])) at++;
    }
    return at;
}

static void edit_insert(const char *t, int n)
{
    if (n > PAGE_HREF_MAX - 1 - s_edit_len) n = PAGE_HREF_MAX - 1 - s_edit_len;
    if (n <= 0) return;
    memmove(s_edit + s_edit_cur + n, s_edit + s_edit_cur, (u32)(s_edit_len - s_edit_cur));
    memcpy(s_edit + s_edit_cur, t, (u32)n);
    s_edit_len += n;
    s_edit_cur += n;
}

static void edit_copy(void)
{
    int a = s_edit_anc < s_edit_cur ? s_edit_anc : s_edit_cur;
    int b = s_edit_anc < s_edit_cur ? s_edit_cur : s_edit_anc;
    if (s_edit_anc < 0 || a == b) return;
    A->clip_put(s_edit + a, b - a);      /* the one clipboard: scribe and the shell paste it too */
}

/* One of a set of choices picked: the others with its name let go. */
static void radio_pick(PageField *f)
{
    int i;
    for (i = 0; i < s_pg.nfields; i++) {
        PageField *g = &s_pg.fields[i];
        u32 k;
        if (g->kind != FK_RADIO || g->form != f->form || g->nlen != f->nlen) continue;
        for (k = 0; k < f->nlen && s_pg.pool[g->name + k] == s_pg.pool[f->name + k]; k++) { }
        if (k < f->nlen) continue;
        g->on = g == f;
        page_field_show(&s_pg, i);
    }
}

/* A list's choice changed to number i (kept in range). */
static void choose(PageField *f, int i)
{
    const PageOption *o;
    if (i < 0) i = 0;
    if (i >= f->nopt) i = f->nopt - 1;
    f->sel = (u16)i;
    o = &s_pg.opts[f->opt0 + i];
    f->val = o->val;
    f->vlen = o->vlen;
    page_field_show(&s_pg, (int)(f - s_pg.fields));
}

/* The next choice after the current one whose words start with ch. */
static void choose_letter(PageField *f, int ch)
{
    int i;
    if (ch >= 'A' && ch <= 'Z') ch += 32;
    for (i = 1; i <= f->nopt; i++) {
        int at = (f->sel + i) % f->nopt;
        const PageOption *o = &s_pg.opts[f->opt0 + at];
        int c = o->llen ? (u8)s_pg.pool[o->lab] : 0;
        if (c >= 'A' && c <= 'Z') c += 32;
        if (c == ch) { choose(f, at); return; }
    }
}

/* The picked link is a tick box or one of a set: space is its key. */
static int on_tick(void)
{
    PageField *f = s_sel ? field_of(s_sel) : 0;
    return f && (f->kind == FK_CHECK || f->kind == FK_RADIO);
}

static void follow(void)
{
    char url[PAGE_HREF_MAX + 16];
    PageField *f;
    if (!s_sel) return;
    if (script_click(&s_pg, s_sel)) return;            /* a script took it      */
    if (page_href(&s_pg, s_sel - 1)[0] == 'f' && page_href(&s_pg, s_sel - 1)[1] == 'l') return;   /* flopos:node: only for scripts */
    if ((f = field_of(s_sel)) != 0) {
        if (f->kind == FK_SUBMIT) submit(f);
        else if (f->kind == FK_CHECK) { f->on = !f->on; page_field_show(&s_pg, (int)(f - s_pg.fields)); script_changed(&s_pg, (int)(f - s_pg.fields)); }
        else if (f->kind == FK_RADIO) { radio_pick(f); script_changed(&s_pg, (int)(f - s_pg.fields)); }
        else if (f->kind == FK_SELECT) { s_choosing = (int)(f - s_pg.fields); s_chose_was = f->sel; }
        else s_typing = (int)(f - s_pg.fields);
        return;
    }
    if (!url_resolve(s_pg.url, page_href(&s_pg, s_sel - 1), url, sizeof url)) return;
    {                                            /* the link's words, for a stream's name */
        int i, n = 0, all = s_pg.lines * s_pg.width, sp = 0;
        for (i = 0; i < all && n < (int)sizeof s_link_words - 4; i++) {
            u32 ch = s_pg.cells[i].ch;
            if (s_pg.cells[i].link != s_sel) { sp = n > 0; continue; }   /* a gap in it is a space */
            if (ch == ' ' || !ch) { sp = n > 0; continue; }
            if (ch >= 0x80 && !(ch = a_unicode((int)ch))) continue;   /* the page's codes, as the server's UTF-8 */
            if (sp) { s_link_words[n++] = ' '; sp = 0; }
            if (ch < 0x80) s_link_words[n++] = (char)ch;
            else if (ch < 0x800) { s_link_words[n++] = (char)(0xC0 | ch >> 6); s_link_words[n++] = (char)(0x80 | (ch & 63)); }
            else { s_link_words[n++] = (char)(0xE0 | ch >> 12); s_link_words[n++] = (char)(0x80 | ((ch >> 6) & 63)); s_link_words[n++] = (char)(0x80 | (ch & 63)); }
        }
        s_link_words[n] = 0;
    }
    push_history();
    s_following = 1;
    go(url);
    s_following = 0;
}

typedef struct {
    char url[PAGE_HREF_MAX + 16], title[64], who[48];
    int top, sel, raw_ok, raw_html, secure, checked, pq, hist_n, posted;
    u32 raw_len;
    ConnInfo conn;
} TabNote;


/* The front tab, into the store. */
static void tab_save(void)
{
    static TabNote t;
    int id = s_slot[s_cur] * 2 + 1;
    copy_s(t.url, s_pg.url, sizeof t.url);
    copy_s(t.title, s_pg.title, sizeof t.title);
    copy_s(t.who, s_pg.who, sizeof t.who);
    t.top = s_top; t.sel = s_sel;
    t.raw_len = s_raw_len; t.raw_ok = s_raw_ok; t.raw_html = s_raw_html;
    t.secure = s_pg.secure; t.checked = s_pg.checked; t.pq = s_pg.pq; t.conn = s_pg.conn;
    t.hist_n = s_hist_n; t.posted = s_posted;
    A->tabs_write(id, 0, (const u8 *)&t, sizeof t);
    A->tabs_write(id, sizeof t, (const u8 *)s_hist, sizeof s_hist);
    copy_s(s_ttl[s_cur], s_pg.title[0] ? s_pg.title : s_pg.url, sizeof s_ttl[0]);
}

/* Tab pos to the front: its page drawn again from what was kept. */
static void tab_load(int pos)
{
    static TabNote t;
    int id = s_slot[pos] * 2 + 1;
    s_cur = pos;
    s_typing = -1; s_choosing = -1; s_editing = 0; s_finding = 0;
    s_cert_shown = 0;
    script_none();
    if (A->tabs_read(id, 0, (u8 *)&t, sizeof t) != sizeof t) {     /* a new one */
        s_hist_n = 0; s_raw_ok = 0; s_raw_len = 0; s_posted = 0;
        home();
        return;
    }
    A->tabs_read(id, sizeof t, (u8 *)s_hist, sizeof s_hist);
    s_hist_n = t.hist_n;
    s_raw_len = t.raw_len; s_raw_ok = t.raw_ok; s_raw_html = t.raw_html; s_posted = t.posted;
    if (t.url[0] == 'f' && t.url[1] == 'l') {                        /* one of mine: made again */
        if (t.url[7] == 'b') marks_page(); else home();
    } else if (t.raw_ok) {
        web_replay(&s_pg, s_slot[pos] * 2, t.raw_len, t.raw_html, 0);
        copy_s(s_pg.url, t.url, sizeof s_pg.url);
        if (!s_pg.title[0]) copy_s(s_pg.title, t.title, sizeof s_pg.title);
        copy_s(s_pg.who, t.who, sizeof s_pg.who);
        s_pg.secure = t.secure; s_pg.checked = t.checked; s_pg.pq = t.pq; s_pg.conn = t.conn;
        A->wire("[browzer] tab: drawn again from what was kept\n");
    } else {
        A->wire("[browzer] tab: not kept whole, fetched again\n");
        go(t.url);
    }
    s_top = t.top < s_pg.lines ? t.top : 0;
    s_sel = t.sel <= s_pg.nlinks ? t.sel : 0;
}

static void tab_new(void)
{
    if (s_ntab >= TABS) { say("Six tabs is all there is room for. x closes one.", C_ACCENT); return; }
    tab_save();
    s_cur = s_ntab++;
    A->tabs_write(s_slot[s_cur] * 2, 0, 0, 0);
    A->tabs_write(s_slot[s_cur] * 2 + 1, 0, 0, 0);
    s_ttl[s_cur][0] = 0;
    tab_load(s_cur);
}

static void tab_close(int pos)
{
    int slot = s_slot[pos], i, front = pos == s_cur;
    if (s_ntab < 2) { say("The last tab stays. esc leaves browzer.", C_DIM); return; }
    if (!front) tab_save();
    A->tabs_write(slot * 2, 0, 0, 0);
    A->tabs_write(slot * 2 + 1, 0, 0, 0);
    for (i = pos; i < s_ntab - 1; i++) { s_slot[i] = s_slot[i + 1]; copy_s(s_ttl[i], s_ttl[i + 1], sizeof s_ttl[0]); }
    s_slot[s_ntab - 1] = slot;           /* its place, free for the next new one */
    s_ntab--;
    if (front) tab_load(pos < s_ntab ? pos : s_ntab - 1);
    else if (pos < s_cur) s_cur--;
}

static void tab_to(int pos)
{
    if (pos == s_cur || pos < 0 || pos >= s_ntab) return;
    tab_save();
    tab_load(pos);
}

static void back(void)
{
    char url[PAGE_HREF_MAX + 16];
    int i;
    if (!s_hist_n) return;
    s_hist_n--;
    for (i = 0; s_hist[s_hist_n][i]; i++) url[i] = s_hist[s_hist_n][i];
    url[i] = 0;
    go(url);
}

/* Next or previous link from the one picked, or from the top of what is
 * on screen, and scroll so it can be seen. */
static void pick(int dir)
{
    int id, ln;
    if (!s_pg.nlinks) return;
    if (!s_sel) {
        /* The first link on screen, or the last one going backwards. */
        int best = 0;
        for (id = 1; id <= s_pg.nlinks; id++) {
            ln = link_line(id);
            if (ln < 0) continue;
            if (dir > 0 && ln >= s_top) { best = id; break; }
            if (dir < 0 && ln < s_top + s_vh) best = id;
        }
        s_sel = best ? best : (dir > 0 ? 1 : s_pg.nlinks);
    } else {
        s_sel += dir;
        if (s_sel < 1) s_sel = s_pg.nlinks;
        if (s_sel > s_pg.nlinks) s_sel = 1;
    }
    {
        char t[24];
        fmt_str(t, sizeof t, "[pick] %u\n", (u32)s_sel);
        A->wire(t);                       /* for whoever is testing */
    }
    ln = link_line(s_sel);
    if (ln >= 0 && (ln < s_top || ln >= s_top + s_vh)) {
        s_top = ln - s_vh / 3;
        if (s_top < 0) s_top = 0;
    }
    {                                    /* a box to write in: typing starts at once */
        PageField *f = field_of(s_sel);
        if (f && (f->kind == FK_TEXT || f->kind == FK_PASSWORD || f->kind == FK_AREA)) s_typing = (int)(f - s_pg.fields);
    }
}

static void scroll(int by)
{
    int max = s_pg.lines - s_vh;
    s_top += by;
    if (s_top > max) s_top = max;
    if (s_top < 0) s_top = 0;
    /* A picked link that has scrolled out of sight is let go. */
    if (s_sel) {
        int ln = link_line(s_sel);
        if (ln < s_top || ln >= s_top + s_vh) s_sel = 0;
    }
}

/* The keys that move the page: 1 if k was one, and the page has moved. */
static int page_key(int k)
{
    if (k == UK_HOME) { s_top = 0; s_sel = 0; return 1; }
    k = k == UK_UP ? -1 : k == UK_DOWN ? 1 : k == UK_PGUP ? 1 - s_vh : k == UK_PGDN ? s_vh - 1 : k == UK_END ? s_pg.lines : 0;
    if (k) scroll(k);
    return k;
}

/* While a picture comes (web.c's web_read asks between its pieces): the
 * keys that move the page move it at once, and it is drawn.  Any other
 * key waits for the picture to be in, as it did, and so does every key
 * after it; Esc stops the picture (1) and is the main loop's to read. */
static int keys_meanwhile(void)
{
    int k;
    if (s_key_back >= 0 || s_finding || s_send_armed || s_tabmode || save_active()) return 0;
    k = ui_key();
    if (k < 0) return 0;
    if (!page_key(k)) { s_key_back = k; s_key_back_mods = s_ui_mods; return k == UK_ESC; }
    draw();
    A->wire("[browzer] moved while a picture came\n");
    return 0;
}

/* Ctrl+S: the link picked (not a form's box), or else the page itself
 * -- or the sound that came instead of one -- for save.c. */
static void save_this(void)
{
    char u[PAGE_HREF_MAX + 16];
    const char *h = s_sel && !field_of(s_sel) ? page_href(&s_pg, s_sel - 1) : 0;
    if (!h || (h[0] == 'f' && h[1] == 'l')) h = s_pg.url;   /* flopos:node: only for scripts */
    if (!url_resolve(s_pg.url, h, u, sizeof u)) u[0] = 0;
    save_open(u);
}
/* save.c's: a line in the status line, shown at once. */
void browzer_say(const char *t, u8 col) { say(t, col); progress(); }

void browzer_run(const char *start)
{
    int k;

    term_win_open(term_cols(), term_rows());
    s_w = term_win_width();
    s_h = term_win_height();
    s_vh = s_h - 7;                     /* frame, address, rule; rule, status, keys, frame */
    {                                    /* a cell's pixels, for the pictures */
        int px = A->win_picture ? A->win_picture(0, 0, 0, 0, 0) : 0;
        if ((px >> 16) >= s_w && (px & 0xFFFF) >= s_h) { pic_cw = (px >> 16) / s_w; pic_ch = (px & 0xFFFF) / s_h; }
        pic_maxh = (s_vh - 2) * pic_ch;
    }

    if (!s_ready) {
        s_pg.cells = s_cells;
        s_pg.hpool = s_hpool;
        s_pg.hat = s_hat;
        s_pg.forms = s_forms;
        s_pg.fields = s_fields;
        s_pg.pool = s_pool;
        s_pg.link_field = s_link_field;
        s_pg.link_node = s_link_node;
        web_page_loaded = script_page;
        s_pg.opts = s_opts;
        s_pg.progress = progress;
        web_media_start = media_start;
        web_media_bytes = media_bytes;
        web_media_end = media_end;
        s_ready = 1;
        s_pg.width = 0;
    }

    /* Pages are laid out for a width; if the screen changed since the
     * last visit, the old one is laid out wrong, so it is fetched again. */
    if (s_pg.width != (s_w - 4 < MAX_WIDTH ? s_w - 4 : MAX_WIDTH)) {
        s_pg.width = s_w - 4 < MAX_WIDTH ? s_w - 4 : MAX_WIDTH;
        s_pg.max_lines = MAX_CELLS / s_pg.width;
        if (!start || !start[0]) {
            if (s_pg.url[0] && s_pg.url[0] != 'f') start = s_pg.url;
            else start = 0;
        }
        if (!start) home();
    }
    if (start && start[0]) go_typed(start);
    s_editing = 0;

    for (;;) {
        /* Drawn when something has happened, and otherwise ten times a
         * second for what changes on its own (a stream's seconds in
         * hand).  Not on every pass: a loop with nothing to do should
         * look idle, and the HUD's 'Thunking counts it so. */
        static u32 drawn_at;
        static int stale = 1;
        static u32 pic_t0, pic_laid_at, pic_laid_ms;   /* laying out for a picture: when, and how long with its drawing */
        static int pic_timing;
        /* Waiting for a key: what the line says is no longer going on.  A
         * second's grace, so a page that keeps fetching does not flicker. */
        if (s_pg.note_col == C_BUSY && A->ms() - s_busy_at >= 1000) s_pg.note_col = C_DIM;
        if (stale || A->ms() - drawn_at >= 100) { draw(); drawn_at = A->ms(); stale = 0; }
        if (pic_timing) { pic_laid_at = A->ms(); pic_laid_ms = pic_laid_at - pic_t0; pic_timing = 0; }
        k = ui_key();
        if (k < 0) {
            static u32 loads_seen, due;
            music_feed();
            if (s_loads != loads_seen) { loads_seen = s_loads; due = A->ms() + (u32)s_pg.refresh * 1000u; stale = 1; }
            if (refresh_wanted() && !s_hush && !web_stopped() && !s_editing && s_typing < 0 && s_choosing < 0 && !s_leave_armed &&
                (s32)(A->ms() - due) >= 0)
                refresh_page();
            if (!s_editing && s_typing < 0 && s_choosing < 0 && !s_leave_armed && !s_hush) {
                const char *to;
                u32 lines_were = (u32)s_pg.lines;
                script_tick(&s_pg);
                if ((u32)s_pg.lines != lines_were) stale = 1;
                {
                    /* A picture came: the page is laid out again. On a long page that
                     * takes seconds, so the pictures that come meanwhile share one
                     * laying out: the next is due after twice what the last one took. */
                    static u32 pic_loads;
                    static int owed;
                    int came;
                    if (s_loads != pic_loads) { pic_loads = s_loads; owed = 0; pic_laid_ms = 0; }
                    web_meanwhile = keys_meanwhile;
                    came = s_loading ? 0 : pic_next(&s_pg, pic_maxh, pics_room() ? s_dl : 0, DL_MAX);
                    web_meanwhile = 0;
                    if (came == 3) stale = 1;          /* drawn into the box kept for it: no laying out */
                    else if (came) owed = 1;
                    else web_rest();     /* nothing left to fetch: the connection kept is hung up when it has idled */
                    if (owed && (!came || (came == 1 && A->ms() - pic_laid_at >= 2 * pic_laid_ms))) {
                        pic_t0 = A->ms(); pic_timing = 1;
                        script_relayout(&s_pg);
                        owed = 0; stale = 1;
                    }
                }
                if ((to = script_go()) != 0) { push_history(); go(to); stale = 1; }
            }
            main_pump(0);
            continue;
        }
        stale = 1;

        if (save_active()) { save_key(k); continue; }   /* Ctrl+S: choosing where */

        if (s_choosing >= 0) {           /* up and down through a list      */
            PageField *f = &s_pg.fields[s_choosing];
            if (k == UK_UP) choose(f, f->sel - 1);
            else if (k == UK_DOWN) choose(f, f->sel + 1);
            else if (k == UK_PGUP) choose(f, f->sel - 10);
            else if (k == UK_PGDN) choose(f, f->sel + 10);
            else if (k == UK_HOME) choose(f, 0);
            else if (k == UK_END) choose(f, f->nopt - 1);
            else if (k == UK_ESC) { choose(f, s_chose_was); s_choosing = -1; }
            else if (k == UK_ENTER) { s_choosing = -1; script_changed(&s_pg, (int)(f - s_pg.fields)); }
            else if (k == UK_TAB) { s_choosing = -1; pick(+1); }
            else if (k > 32 && k < 127) choose_letter(f, k);
            continue;
        }

        if (s_typing >= 0) {             /* into a box on the page          */
            PageField *f = &s_pg.fields[s_typing];
            int was = s_typing;
            if (k == UK_ESC) { s_typing = -1; script_changed(&s_pg, was); }
            else if (k == UK_TAB || k == UK_BTAB) { s_typing = -1; script_changed(&s_pg, was); pick(k == UK_TAB ? +1 : -1); }
            else if (k == UK_UP || k == UK_DOWN || k == UK_PGUP || k == UK_PGDN) {   /* the page moves; the box stays picked */
                s_typing = -1; script_changed(&s_pg, was);
                scroll(k == UK_UP ? -1 : k == UK_DOWN ? 1 : k == UK_PGUP ? -(s_vh - 1) : s_vh - 1);
            }
            else if (k == UK_BKSP) unchar(f);
            else if (s_ui_mods & M_CTRL) {                   /* ctrl-enter sends; ctrl-v pastes; other ctrl keys, nothing */
                if (k == UK_ENTER) { s_typing = -1; script_changed(&s_pg, was); submit(f); }
                else if (k == 'v' || k == 'V') {
                    static char got[4100];
                    const char *t = got;
                    int c;
                    A->clip_get(got, (int)sizeof got);
                    while ((c = a_ch_next(&t)) && type_char(f, c == '\n' && f->kind != FK_AREA ? ' ' : c == '\t' ? ' ' : c)) { }
                    page_field_show(&s_pg, s_typing);
                }
            } else if (k == UK_ENTER) {
                if (f->kind == FK_AREA) { type_char(f, '\n'); page_field_show(&s_pg, s_typing); }
                else { s_typing = -1; script_changed(&s_pg, was); submit(f); }
            } else { type_char(f, k); page_field_show(&s_pg, s_typing); }
            continue;
        }

        if (s_finding) {                 /* typing what to find             */
            if (k == UK_ESC) s_finding = 0;
            else if (k == UK_BKSP) { if (s_find_len) s_find_len--; }
            else if (k == UK_ENTER) {
                int i;
                s_finding = 0;
                if (s_find_len) { for (i = 0; i < s_find_len; i++) s_look[i] = s_find[i]; s_look_len = s_find_len; }
                s_hit_line = -1;             /* from the top of the screen      */
                find_step(+1);
            } else if (k >= 32 && k < 0x110000 && s_find_len < FIND_MAX) {
                int g = k < 128 ? k : a_from_unicode((unsigned)k);
                s_find[s_find_len++] = g ? g : '?';
            }
            continue;
        }

        if (s_editing) {
            /* As scribe edits: shift picks, ctrl goes by words, ctrl-a
             * picks it all, ctrl-c, ctrl-x and ctrl-v copy, cut and paste. */
            int sh = s_ui_mods & M_SHIFT, ctrl = s_ui_mods & M_CTRL;
            if (k == UK_ENTER) {
                s_editing = 0; s_ui_ctrl_ok = 0;
                s_edit[s_edit_len] = 0;
                if (s_edit_len) go_typed(s_edit);
            } else if (k == UK_ESC) {
                s_editing = 0; s_ui_ctrl_ok = 0;
            } else if (k == UK_SELALL) {
                s_edit_anc = 0; s_edit_cur = s_edit_len;
            } else if (ctrl && (k == 'c' || k == 'C')) {
                edit_copy();
            } else if (ctrl && (k == 'x' || k == 'X')) {
                edit_copy(); edit_cut_sel();
            } else if (ctrl && (k == 'v' || k == 'V')) {
                static char got[PAGE_HREF_MAX];
                int n = A->clip_get(got, (int)sizeof got), j, o = 0;
                for (j = 0; j < n; j++) if ((u8)got[j] >= 32) got[o++] = got[j];   /* one line: no line ends */
                edit_cut_sel(); edit_insert(got, o);
            } else if (k == UK_LEFT || k == UK_RIGHT) {
                int dir = k == UK_LEFT ? -1 : 1, a = s_edit_anc < s_edit_cur ? s_edit_anc : s_edit_cur;
                int b = s_edit_anc < s_edit_cur ? s_edit_cur : s_edit_anc;
                if (!sh && !ctrl && s_edit_anc >= 0 && a != b) edit_move(dir < 0 ? a : b, 0);   /* to that side of it */
                else edit_move(ctrl ? edit_word(s_edit_cur, dir) : s_edit_cur + dir, sh);
            } else if (k == UK_HOME || k == UK_END) {
                edit_move(k == UK_HOME ? 0 : s_edit_len, sh);
            } else if (k == UK_BKSP || k == UK_DEL) {
                if (edit_cut_sel()) { }
                else if (k == UK_BKSP && s_edit_cur > 0) edit_cut(ctrl ? edit_word(s_edit_cur, -1) : s_edit_cur - 1, s_edit_cur);
                else if (k == UK_DEL && s_edit_cur < s_edit_len) edit_cut(s_edit_cur, ctrl ? edit_word(s_edit_cur, 1) : s_edit_cur + 1);
            } else if (k >= 32 && k < 127 && !ctrl) {
                char c = (char)k;
                edit_cut_sel();
                edit_insert(&c, 1);
            }
            continue;
        }

        /* An unencrypted form waits for y; anything else keeps it. */
        if (s_send_armed) {
            int f = s_send_armed - 1;
            s_send_armed = 0;
            if ((k == 'y' || k == 'Y') && f < s_pg.nfields) { s_send_ok = 1; submit(&s_pg.fields[f]); s_send_ok = 0; }
            else say("Not sent.", C_DIM);
            continue;
        }

        /* Esc, or q, asked whether to leave: only y does.  The laptop's
         * esc key can bounce, so a second esc must not be the answer. */
        if (s_leave_armed) {
            s_leave_armed = 0;
            if (k == 'y' || k == 'Y') { music_stop(); term_win_close(); return; }
            say("Staying.", C_DIM);
            continue;
        }

        if (s_tabmode) {                 /* Shift-T: left and right pick, enter opens */
            if (k == UK_LEFT && s_tabpick > 0) s_tabpick--;
            else if (k == UK_RIGHT && s_tabpick < s_ntab) s_tabpick++;
            else if (k == UK_ENTER) {
                s_tabmode = 0;
                if (s_tabpick == s_ntab) tab_new(); else tab_to(s_tabpick);
            } else if (k == 'n' || k == 'N') { s_tabmode = 0; tab_new(); }
            else if ((k == 'x' || k == 'X' || k == UK_DEL) && s_tabpick < s_ntab) {
                tab_close(s_tabpick);
                if (s_tabpick > s_ntab) s_tabpick = s_ntab;
            } else if (k == UK_ESC || k == 'T' || k == 't') s_tabmode = 0;
            continue;
        }
        if (k != 'd') s_del_armed = 0;
        if (k != 'n' && k != 'N') s_find_said = 0;
        save_told(1);
        if (k == UK_ESC && hit_shown()) { s_hush = 1; s_hit_line = -1; say("", C_DIM); continue; }   /* esc: the lights off first */
        switch (k) {
        case UK_ESC:                     /* once: stop everything the page does, and stay */
            if (!s_hush) {
                s_hush = 1;
                pic_halt();
                A->wire("[browzer] esc: the page starts nothing by itself\n");
                say("Stopped. \1esc\1 again leaves.", C_DIM);
                break;
            }
            __attribute__((fallthrough));    /* twice: to leave */
        case 'q':
            s_leave_armed = 1;
            say("Leave browzer? \1y\1 leaves; any other key stays.", C_ACCENT);
            break;
        case 'c':      cert_show(); break;
        case 'T':      s_tabmode = 1; s_tabpick = s_cur;                 /* Shift-T: the tabs */
                       copy_s(s_ttl[s_cur], s_pg.title[0] ? s_pg.title : s_pg.url, sizeof s_ttl[0]); break;
        case ' ':      if (on_tick()) follow(); else scroll(s_vh - 1); break;   /* else as page down */
        case UK_TAB:   pick(+1); break;
        case UK_BTAB:  pick(-1); break;
        case UK_ENTER: if (on_tick()) say("\1space\1 ticks it.", C_DIM); else follow(); break;
        case UK_BKSP: case UK_LEFT: back(); break;
        case 'g': edit_start(); break;
        case '/': s_finding = 1; s_find_len = 0; break;
        case 'n': find_step(+1); break;
        case 'N': find_step(-1); break;
        case 'r': if (s_pg.url[0]) { char u[PAGE_HREF_MAX + 16]; int i;
                      for (i = 0; s_pg.url[i]; i++) u[i] = s_pg.url[i];
                      u[i] = 0; go(u); } break;
        case 'h': push_history(); home(); break;
        case 's':
            if (s_music) { music_stop(); say("The music has stopped.", C_DIM); A->wire("[browzer] s: the music stopped\n"); }
            else {                       /* what browzer handed to the music player */
                PlayerNow pn;
                A->player_now(&pn);
                if (pn.state && pn.kind == 2) { A->player_key(PLAYER_STOP, 0); say("The music has stopped.", C_DIM); }
            }
            break;
        case 'b': mark_this(); break;
        case UK_SAVE: save_this(); break;   /* Ctrl+S: the link, or the page, into the inventory */
        case 'j':                        /* scripts on this site: on, or off again */
            if (!script_state()) { say("This page has no scripts for j to run.", C_DIM); A->wire("[script] no scripts for j to run\n"); break; }
            if (s_pg.url[0] && s_pg.url[0] != 'f') {
                char u[PAGE_HREF_MAX + 16]; int i;
                if (!script_site_toggle(&s_pg)) { say("SITES.TXT is full: j off on another site makes room.", C_ACCENT); break; }
                for (i = 0; s_pg.url[i]; i++) u[i] = s_pg.url[i];
                u[i] = 0;
                if (s_posted && s_raw_ok && url_parse(u, &s_jurl)) {   /* a form's answer: drawn again from what came, not sent again */
                    static ConnInfo cn;
                    int sec = s_pg.secure, chk = s_pg.checked, pq = s_pg.pq, st = s_pg.status;
                    cn = s_pg.conn;
                    web_replay(&s_pg, s_slot[s_cur] * 2, s_raw_len, s_raw_html, &s_jurl);
                    s_pg.secure = sec; s_pg.checked = chk; s_pg.pq = pq; s_pg.status = st; s_pg.conn = cn;
                    s_top = 0; s_sel = 0;
                    break;
                }
                go(u);
            }
            break;
        case 'm':                        /* the bookmarks; m again, back where you were */
            if (on_marks_page()) back();
            else { push_history(); marks_page(); s_top = 0; s_sel = 0; }
            break;
        case 'p': case 'd':
            if (on_marks_page()) mark_change(k);
            break;
        case 'a':                        /* anyway: past a failed proof     */
            if (s_pg.untrusted && s_pg.url[0]) {
                char u[PAGE_HREF_MAX + 16]; int i;
                for (i = 0; s_pg.url[i]; i++) u[i] = s_pg.url[i];
                u[i] = 0;
                Url h;
                if (url_parse(u, &h)) fmt_str(web_unchecked, sizeof web_unchecked, "%s", h.host);
                go(u);                   /* that site unchecked; anything else it leads to, checked */
                web_unchecked[0] = 0;
                A->conn_check(1);
            }
            break;
        default: (void)page_key(k); break;   /* up, down, page up and down, home, end */
        }
    }
}

/* ---- the app ---------------------------------------------------------------- */
/* browzer [address or words], or browzer fetch address: the words after
 * it are where to go. */
int app_main(const Api *api, int argc, char **argv)
{
    static char start[PAGE_HREF_MAX];
    int a, i, n = 0, fetch = 0, first = 1;

    A = api;
    __asm__ __volatile__("fninit");      /* the songs use the FPU; nothing else here does */
    A->win_ember(2);                     /* frames in ice: cyan, teal, blue, a glint of silver */
    /* `browzer fetch address`: the page read out into the terminal, not
     * shown in a window. */
    if (argc >= 2 && argv[1][0] == 'f' && argv[1][1] == 'e' && argv[1][2] == 't' &&
        argv[1][3] == 'c' && argv[1][4] == 'h' && !argv[1][5]) {
        fetch = 1;
        first = 2;
    }
    for (a = first; a < argc; a++) {
        if (a > first && n < PAGE_HREF_MAX - 1) start[n++] = ' ';
        for (i = 0; argv[a][i] && n < PAGE_HREF_MAX - 1; i++) start[n++] = argv[a][i];
    }
    start[n] = 0;

    if (fetch) {
        if (n) http_fetch(start);
        else { A->colour(A_TEXT); A->print("Fetch what?  browzer fetch example.com"); A->newline(); }
        web_hang_up();
        return 0;
    }
    browzer_run(start);
    web_hang_up();                       /* the connection kept for the next page: closed on leaving */
    return 0;
}
