/* ===========================================================================
 * meta.c -- what a file holds, read from its own bytes.
 *
 * For the one file the inventory has picked out: a recording's title,
 * artist, album and year, its length, rate and channels; a song's name,
 * channels, positions and patterns; a picture's size; a PDF's pages; a
 * text's lines and words.  Only the pieces needed are read -- the start,
 * a tag, the end -- through the reader the inventory hands in, a few
 * kilobytes at a time, and never more than READS_MAX of them.
 *
 * The formats, from their own specifications: ID3 v1 and v2.2-2.4 (id3.org),
 * MPEG audio frame headers and the Xing and VBRI headers, Ogg (RFC 3533)
 * with Vorbis's and Opus's (RFC 7845) headers and comments, FLAC's
 * metadata blocks, RIFF WAVE with its INFO list, AAC's ADTS frames, the
 * MP4 box tree (ISO 14496-12) with iTunes's ilst, the four trackers' file
 * headers (MOD, XM, S3M, IT), PNG, GIF, BMP and JPEG headers, and PDF's
 * page tree.
 *
 * A file may say anything: every length and offset it gives is held
 * against the bytes really there before it is used, so a file made to
 * mislead gives a wrong line at worst.  test/fuzz/meta.c feeds it garbage.
 * ===========================================================================
 */
#include "app.h"
#include "meta.h"
#pragma GCC optimize("Os")       /* small over fast: once a file picked, and reading it is the wait */

/* ---- reading, a window at a time ------------------------------------------ */
#define READS_MAX 64                     /* 4 KB each: 256 KB of a file at most */
static MetaRead s_rd;
static u32 s_size, s_reads;
static int s_stop;                       /* 1: the reader said stop; 2: read enough */
static u8  s_win[4096];
static u32 s_wat, s_wn;                  /* the window: s_wn bytes from s_wat; s_wat ~0: none */

static u32 grab(u32 at, void *out, u32 n)
{
    u8 *o = (u8 *)out;
    u32 got = 0;
    while (got < n && !s_stop && at < s_size) {
        u32 k, i;
        if (s_wat == ~0u || at < s_wat || at - s_wat >= s_wn) {
            u32 blk = at & ~2047u;
            int r;
            s_wat = ~0u;
            if (++s_reads > READS_MAX) { s_stop = 2; break; }
            r = s_rd(blk, s_win, sizeof s_win);
            if (r < 0) { s_stop = 1; break; }
            s_wat = blk;
            s_wn = (u32)r > sizeof s_win ? (u32)sizeof s_win : (u32)r;
            if (s_wn > s_size - blk) s_wn = s_size - blk;
            if (at - blk >= s_wn) break;
        }
        k = s_wn - (at - s_wat);
        if (k > n - got) k = n - got;
        for (i = 0; i < k; i++) o[got + i] = s_win[at - s_wat + i];
        got += k;
        at += k;
    }
    return got;
}
static int need(u32 at, void *out, u32 n) { return at <= s_size && n <= s_size - at && grab(at, out, n) == n; }
static int byte_at(u32 at) { u8 b; return need(at, &b, 1) ? b : -1; }

static u32 be16(const u8 *p) { return (u32)p[0] << 8 | p[1]; }
static u32 be24(const u8 *p) { return (u32)p[0] << 16 | (u32)p[1] << 8 | p[2]; }
static u32 be32(const u8 *p) { return (u32)p[0] << 24 | be24(p + 1); }
static u32 le16(const u8 *p) { return p[0] | (u32)p[1] << 8; }
static u32 le32(const u8 *p) { return le16(p) | le16(p + 2) << 16; }
static int same(const u8 *p, const char *t) { for (; *t; p++, t++) if (*p != (u8)*t) return 0; return 1; }
static int up(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }

/* ---- what is said, as FLOPOS text -------------------------------------------- */
static char *s_o;
static u32 s_ocap, s_on;
static void put(const char *t) { while (*t && s_on + 1 < s_ocap) s_o[s_on++] = *t++; s_o[s_on] = 0; }
static void putn(u32 v)
{
    char d[12];
    int k = 11;
    d[k] = 0;
    do d[--k] = (char)('0' + v % 10); while ((v /= 10) && k);
    put(d + k);
}
static void two(u32 v) { char d[3] = { (char)('0' + v / 10 % 10), (char)('0' + v % 10), 0 }; put(d); }
static void put_time(u32 s) { if (s >= 3600) { putn(s / 3600); put(":"); two(s / 60 % 60); } else putn(s / 60); put(":"); two(s % 60); }
static void put_khz(u32 hz)
{
    u32 f = hz % 1000, d = 100;
    putn(hz / 1000);
    if (f) { put("."); while (f) { char c[2] = { (char)('0' + f / d), 0 }; put(c); f %= d; d /= 10; } }
    put(" kHz");
}
static void put_ch(u32 n) { if (n == 1) put("mono"); else if (n == 2) put("stereo"); else { putn(n); put(" channels"); } }
static void sep(void) { if (s_on && s_o[s_on - 1] != '\n') put(", "); }

/* A Unicode character onto d (cap bytes, at used): as the font has it,
 * '?' if it has no such; control characters as spaces. */
static u32 put_cp(char *d, u32 at, u32 cap, u32 cp)
{
    char t[4];
    int c, k, i;
    if (cp < 0x20 || cp == 0x7F) cp = ' ';
    c = cp < 0x7F ? (int)cp : a_from_unicode(cp);
    if (!c) c = '?';
    k = a_ch_put(t, c);
    if (at + (u32)k + 1 > cap) return at;
    for (i = 0; i < k; i++) d[at++] = t[i];
    d[at] = 0;
    return at;
}

static u32 utf8_next(const u8 *p, u32 n, u32 *i)
{
    u32 b = p[(*i)++], cp, k, extra;
    if (b < 0x80) return b;
    extra = b >= 0xF0 ? 3 : b >= 0xE0 ? 2 : b >= 0xC0 ? 1 : 0;
    if (!extra || b >= 0xF8) return '?';
    cp = b & (0x3Fu >> extra);
    for (k = 0; k < extra; k++) {
        if (*i >= n || (p[*i] & 0xC0) != 0x80) return '?';
        cp = cp << 6 | (p[(*i)++] & 0x3F);
    }
    return cp > 0xFFFF ? '?' : cp;
}

/* A tag's text: enc 0 Latin-1, 1 UTF-16 with its byte order mark, 2
 * UTF-16 big-endian, 3 UTF-8, 4 UTF-16 little-endian.  Up to its first
 * zero, 60 letters at most, no spaces at the ends. */
#define FIELD 248
static void tag_text(char *d, const u8 *p, u32 n, int enc)
{
    u32 i = 0, at = 0, letters = 0, cp;
    int le = enc == 4;
    d[0] = 0;
    if (enc == 1) {
        le = 1;
        if (n >= 2 && p[0] == 0xFE && p[1] == 0xFF) { le = 0; i = 2; }
        else if (n >= 2 && p[0] == 0xFF && p[1] == 0xFE) i = 2;
    }
    while (i < n && letters < 60) {
        if (enc == 0) cp = p[i++];
        else if (enc == 3) cp = utf8_next(p, n, &i);
        else {
            if (i + 1 >= n) break;
            cp = le ? le16(p + i) : be16(p + i);
            i += 2;
            if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < n) {
                u32 lo = le ? le16(p + i) : be16(p + i);
                if (lo >= 0xDC00 && lo < 0xE000) { cp = '?'; i += 2; }   /* past what the font knows */
            }
        }
        if (!cp) break;
        if (!at && cp == ' ') continue;
        at = put_cp(d, at, FIELD, cp);
        letters++;
    }
    while (at && d[at - 1] == ' ') d[--at] = 0;
}

static struct { char title[FIELD], artist[FIELD], album[FIELD], year[8]; } T;

static void set_year(const u8 *p, u32 n)
{
    u32 i;
    if (T.year[0] || n < 4) return;
    for (i = 0; i < 4; i++) if (p[i] < '0' || p[i] > '9') return;
    for (i = 0; i < 4; i++) T.year[i] = (char)p[i];
    T.year[4] = 0;
}
static void set(char *field, const u8 *p, u32 n, int enc) { if (!field[0]) tag_text(field, p, n, enc); }

/* ---- ID3 ---------------------------------------------------------------------- */
static u8 s_tag[65536];                  /* an ID3v2 tag's start, unsynchronised if need be */
static u32 s_tagn, s_tagsize;
static int s_unsynced;

static u32 unsync(u8 *p, u32 n)          /* FF 00 back to FF */
{
    u32 i, o = 0;
    for (i = 0; i < n; i++) { p[o++] = p[i]; if (p[i] == 0xFF && i + 1 < n && p[i + 1] == 0) i++; }
    return o;
}
static u32 syncsafe(const u8 *p) { return (u32)(p[0] & 0x7F) << 21 | (u32)(p[1] & 0x7F) << 14 | (u32)(p[2] & 0x7F) << 7 | (p[3] & 0x7F); }

/* n bytes of the tag's body from pos: from what is in hand, or the file. */
static int tag_get(u32 pos, u8 *out, u32 n)
{
    u32 i;
    if (pos <= s_tagn && n <= s_tagn - pos) { for (i = 0; i < n; i++) out[i] = s_tag[pos + i]; return 1; }
    return !s_unsynced && pos <= s_tagsize && n <= s_tagsize - pos && need(10 + pos, out, n);
}

/* The tag at the file's start: its whole length, 0 if there is none. */
static u32 id3v2(u32 *len_ms)
{
    static char y[FIELD];
    u8 h[10], buf[520];
    u32 ver, flags, pos = 0, k, count;
    if (!need(0, h, 10) || !same(h, "ID3") || h[3] < 2 || h[3] > 4 || ((h[6] | h[7] | h[8] | h[9]) & 0x80)) return 0;
    ver = h[3]; flags = h[5];
    s_tagsize = syncsafe(h + 6);
    s_unsynced = 0;
    s_tagn = grab(10, s_tag, s_tagsize < sizeof s_tag ? s_tagsize : (u32)sizeof s_tag);
    if ((flags & 0x80) && ver < 4) { s_tagn = unsync(s_tag, s_tagn); s_unsynced = 1; }
    if ((flags & 0x40) && ver >= 3) {                    /* an extended header, passed over */
        if (s_tagn < 4) return 10 + s_tagsize;
        pos = ver == 3 ? be32(s_tag) + 4 : syncsafe(s_tag);
    }
    for (count = 0; count < 512 && !s_stop; count++) {
        u32 hs = ver == 2 ? 6 : 10, fsz, n, skip = 0;
        u8 fh[10], ff;
        if (pos > s_tagsize || s_tagsize - pos < hs || !tag_get(pos, fh, hs) || !fh[0]) break;
        fsz = ver == 2 ? be24(fh + 3) : ver == 3 ? be32(fh + 4) : syncsafe(fh + 4);
        if (ver == 4 && (fh[4] | fh[5] | fh[6] | fh[7]) & 0x80) fsz = be32(fh + 4);   /* a writer that forgot */
        if (!fsz || fsz > s_tagsize - pos - hs) break;
        ff = ver >= 3 ? fh[9] : 0;
        n = fsz < 512 ? fsz : 512;
        if (ver == 3 && (ff & 0xC0)) n = 0;              /* packed or sealed */
        if (ver == 4 && (ff & 0x0C)) n = 0;
        if (n && fh[0] == 'T' && tag_get(pos + hs, buf, n)) {
            if (ver == 3 && (ff & 0x20)) skip = 1;           /* a group's byte */
            if (ver == 4 && (ff & 0x40)) skip++;
            if (ver == 4 && (ff & 0x01)) skip += 4;          /* the length before it */
            if (ver == 4 && (ff & 0x02)) n = unsync(buf, n);
            if (skip + 1 < n) {
                const u8 *d = buf + skip + 1;
                u32 dn = n - skip - 1;
                int enc = buf[skip] <= 3 ? buf[skip] : 0;
                if (ver == 2) {
                    if (same(fh, "TT2")) set(T.title, d, dn, enc);
                    else if (same(fh, "TP1") || same(fh, "TP2")) set(T.artist, d, dn, enc);
                    else if (same(fh, "TAL")) set(T.album, d, dn, enc);
                    else if (same(fh, "TYE")) { tag_text(y, d, dn, enc); for (k = 0; y[k]; k++) { } set_year((const u8 *)y, k); }
                } else {
                    if (same(fh, "TIT2")) set(T.title, d, dn, enc);
                    else if (same(fh, "TPE1") || same(fh, "TPE2")) set(T.artist, d, dn, enc);
                    else if (same(fh, "TALB")) set(T.album, d, dn, enc);
                    else if (same(fh, "TYER") || same(fh, "TDRC") || same(fh, "TORY") || same(fh, "TLEN")) {
                        u32 v = 0;
                        tag_text(y, d, dn, enc);             /* digits, whatever the encoding */
                        for (k = 0; y[k]; k++) { }
                        if (fh[1] != 'L') set_year((const u8 *)y, k);
                        else {
                            for (k = 0; k < 9 && y[k] >= '0' && y[k] <= '9'; k++) v = v * 10 + (u32)(y[k] - '0');
                            if (v) *len_ms = v;
                        }
                    }
                }
            }
        }
        pos += hs + fsz;
    }
    return 10 + s_tagsize + (ver == 4 && (flags & 0x10) ? 10 : 0);
}

/* The last 128 bytes: what v2 did not say. */
static int id3v1(void)
{
    u8 t[128];
    if (s_size < 128 + 4 || !need(s_size - 128, t, 128) || !same(t, "TAG")) return 0;
    set(T.title, t + 3, 30, 0);
    set(T.artist, t + 33, 30, 0);
    set(T.album, t + 63, 30, 0);
    set_year(t + 93, 4);
    return 1;
}

/* ---- MPEG audio ----------------------------------------------------------------- */
typedef struct { u32 ver, layer, kbps, rate, len, spf, mono; } Frame;   /* ver 0 MPEG-1, 1 MPEG-2, 2 MPEG-2.5 */
static int frame_of(const u8 *b, Frame *f)
{
    static const u16 kb[2][3][15] = {
        { { 0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448 },
          { 0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384 },
          { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 } },
        { { 0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256 },
          { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 },
          { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 } } };
    static const u32 rates[3] = { 44100, 48000, 32000 };
    u32 v = (b[1] >> 3) & 3, l = (b[1] >> 1) & 3, bi = b[2] >> 4, si = (b[2] >> 2) & 3, pad = (b[2] >> 1) & 1;
    if (b[0] != 0xFF || (b[1] & 0xE0) != 0xE0 || v == 1 || !l || !bi || bi == 15 || si == 3) return 0;
    f->ver = v == 3 ? 0 : v == 2 ? 1 : 2;
    f->layer = 4 - l;
    f->kbps = kb[f->ver ? 1 : 0][f->layer - 1][bi];
    f->rate = rates[si] >> f->ver;
    f->mono = (b[3] >> 6) == 3;
    if (f->layer == 1) { f->spf = 384; f->len = (12000 * f->kbps / f->rate + pad) * 4; }
    else { f->spf = f->layer == 3 && f->ver ? 576 : 1152; f->len = f->spf / 8 * 1000 * f->kbps / f->rate + pad; }
    return f->len > 4;
}

/* The first frame from start on that the next one confirms; its facts. */
static int mpeg(u32 start, u32 end, u32 len_ms)
{
    Frame f, g;
    u32 off, frames = 0, secs, audio, lim = end - start > 65536 ? start + 65536 : end;
    int vbr = 0, found = 0;
    u8 b[4], c[4], x[20];
    if (start >= end) return 0;
    for (off = start; off < lim && end - off >= 4 && !found; off++) {
        if (!need(off, b, 4)) return 0;
        if (!frame_of(b, &f)) continue;
        found = end - off < f.len + 4 ||                  /* the only one: taken as it is */
                (need(off + f.len, c, 4) && frame_of(c, &g) && g.ver == f.ver && g.layer == f.layer && g.rate == f.rate);
    }
    if (!found) return 0;
    off--;
    audio = end - off;
    if (f.layer == 3) {                                   /* Xing or Info: how many frames, for a length */
        u32 side = f.ver ? (f.mono ? 9 : 17) : (f.mono ? 17 : 32);
        if (need(off + 4 + side, x, 12) && (same(x, "Xing") || same(x, "Info")) && (be32(x + 4) & 1)) {
            frames = be32(x + 8);
            vbr = same(x, "Xing");
        } else if (need(off + 36, x, 18) && same(x, "VBRI")) { frames = be32(x + 14); vbr = 1; }
    }
    if (frames) secs = (frames > 0xFFFFFFFFu / f.spf ? 0xFFFFFFFFu / f.spf : frames) * f.spf / f.rate;
    else if (vbr || !f.kbps) secs = len_ms / 1000;
    else secs = audio / (f.kbps * 125);
    if (secs) { put_time(secs); sep(); }
    if (vbr && secs) { putn(audio / secs / 125); put(" kbps on average"); }
    else { putn(f.kbps); put(" kbps"); }
    sep(); put_khz(f.rate); sep(); put_ch(f.mono ? 1 : 2);
    put(f.layer == 3 ? ", MP3" : f.layer == 2 ? ", MP2" : ", MP1");
    return 1;
}

/* ---- Ogg: Vorbis and Opus ------------------------------------------------------------ */
static u8 s_pk[16384];                   /* a packet's start, or a block of comments */

static void comment(const u8 *p, u32 n)
{
    static const char *const keys[] = { "TITLE", "ARTIST", "ALBUM", "DATE", "ALBUMARTIST", "PERFORMER" };
    u32 k, i, eq;
    for (eq = 0; eq < n && p[eq] != '='; eq++) { }
    if (eq >= n) return;
    for (k = 0; k < sizeof keys / sizeof *keys; k++) {
        for (i = 0; keys[k][i] && i < eq && up(p[i]) == keys[k][i]; i++) { }
        if (keys[k][i] || i != eq) continue;
        if (k == 0) set(T.title, p + eq + 1, n - eq - 1, 3);
        else if (k == 2) set(T.album, p + eq + 1, n - eq - 1, 3);
        else if (k == 3) set_year(p + eq + 1, n - eq - 1);
        else set(T.artist, p + eq + 1, n - eq - 1, 3);
        return;
    }
}

/* Vorbis comments (little-endian lengths): the maker's name, then each
 * KEY=value.  A block cut short is read as far as it goes. */
static void comments(const u8 *p, u32 n)
{
    u32 at, count, i, len;
    if (n < 8 || le32(p) > n - 8) return;
    at = 4 + le32(p);
    count = le32(p + at);
    at += 4;
    for (i = 0; i < count && i < 512 && n - at >= 4; i++) {
        len = le32(p + at);
        at += 4;
        if (len > n - at) len = n - at;
        comment(p + at, len);
        at += len;
    }
}

static int ogg(void)
{
    u8 ph[27 + 255];
    u32 pos = 0, pages, serial = 0, pkn = 0, packets = 0, rate = 0, chans = 0, pre = 0, kind = 0, secs = 0, i;
    for (pages = 0; pages < 64 && packets < 2 && !s_stop; pages++) {
        u32 nseg, data;
        if (!need(pos, ph, 27) || !same(ph, "OggS") || !need(pos + 27, ph + 27, ph[26])) break;
        nseg = ph[26];
        if (!pages) serial = le32(ph + 14);
        data = pos + 27 + nseg;
        for (i = 0; i < nseg && packets < 2; i++) {
            u32 len = ph[27 + i], room = (u32)sizeof s_pk - pkn;
            if (le32(ph + 14) == serial) {
                pkn += grab(data, s_pk + pkn, len < room ? len : room);
                if (len < 255) {                     /* the packet ends here */
                    if (!packets) {
                        if (pkn >= 30 && same(s_pk, "\001vorbis")) { kind = 1; chans = s_pk[11]; rate = le32(s_pk + 12); }
                        else if (pkn >= 19 && same(s_pk, "OpusHead")) { kind = 2; chans = s_pk[9]; pre = le16(s_pk + 10); rate = le32(s_pk + 12); }
                        else return 0;
                    } else if (kind == 1 && pkn > 7 && same(s_pk, "\003vorbis")) comments(s_pk + 7, pkn - 7);
                    else if (kind == 2 && pkn > 8 && same(s_pk, "OpusTags")) comments(s_pk + 8, pkn - 8);
                    packets++;
                    pkn = 0;
                }
            }
            data += len;
        }
        pos = data;
    }
    if (!kind) return 0;
    {                                                    /* the last page's granule: how far it reaches */
        u32 at = s_size >= 27 ? s_size - 27 : 0, low = s_size > 65536 + 27 ? s_size - 65536 - 27 : 0;
        for (; at >= low && !s_stop; at--) {
            if (byte_at(at) == 'O' && need(at, ph, 27) && same(ph, "OggS") && le32(ph + 14) == serial) {
                u32 lo = le32(ph + 6), hi = le32(ph + 10);
                if (!hi && lo) {
                    if (kind == 2) secs = lo > pre ? (lo - pre) / 48000 : 0;
                    else if (rate) secs = lo / rate;
                }
                break;
            }
            if (!at) break;
        }
    }
    if (secs) { put_time(secs); sep(); putn(s_size / secs / 125); put(" kbps on average, "); }
    if (kind == 1 && rate) { put_khz(rate); sep(); }
    put_ch(chans ? chans : 1);
    put(kind == 1 ? ", Vorbis" : ", Opus");
    return 1;
}

/* ---- FLAC ------------------------------------------------------------------------------ */
static int flac(u32 at)
{
    u32 pos = at + 4, blocks, rate = 0, chans = 0, bits = 0, total = 0, secs;
    u8 bh[4], si[18];
    if (!need(at, bh, 4) || !same(bh, "fLaC")) return 0;
    for (blocks = 0; blocks < 64 && !s_stop; blocks++) {
        u32 type, len;
        if (!need(pos, bh, 4)) break;
        type = bh[0] & 0x7F;
        len = be24(bh + 1);
        if (len > s_size - pos - 4) break;
        if (type == 0 && len >= 18 && need(pos + 4, si, 18)) {
            rate = (u32)si[10] << 12 | (u32)si[11] << 4 | si[12] >> 4;
            chans = ((si[12] >> 1) & 7) + 1;
            bits = (((u32)si[12] & 1) << 4 | si[13] >> 4) + 1;
            total = (si[13] & 0x0F) ? 0 : be32(si + 14);
        } else if (type == 4) comments(s_pk, grab(pos + 4, s_pk, len < sizeof s_pk ? len : (u32)sizeof s_pk));
        pos += 4 + len;
        if (bh[0] & 0x80) break;
    }
    if (!rate) return 0;
    secs = total / rate;
    if (secs) { put_time(secs); sep(); putn((s_size - at) / secs / 125); put(" kbps on average, "); }
    put_khz(rate); sep(); put_ch(chans); sep(); putn(bits); put("-bit, FLAC");
    return 1;
}

/* ---- WAV ------------------------------------------------------------------------------- */
static int wav(void)
{
    u8 c[16], f[16];
    u32 pos = 12, n, fmt = 0, chans = 0, rate = 0, per = 0, bits = 0, data = 0;
    for (n = 0; n < 64 && s_size - pos >= 8 && !s_stop; n++) {
        u32 len;
        if (!need(pos, c, 8)) break;
        len = le32(c + 4);
        if (same(c, "fmt ") && len >= 16 && need(pos + 8, f, 16)) {
            fmt = le16(f); chans = le16(f + 2); rate = le32(f + 4); per = le32(f + 8); bits = le16(f + 14);
        } else if (same(c, "data")) data = len < s_size - pos - 8 ? len : s_size - pos - 8;
        else if (same(c, "LIST") && len >= 4 && len <= s_size - pos - 8 && need(pos + 8, f, 4) && same(f, "INFO")) {
            u32 at = pos + 12, end = pos + 8 + len, k;
            for (k = 0; k < 32 && end - at >= 8 && need(at, f, 8); k++) {
                u32 sl = le32(f + 4), take;
                u8 v[64];
                if (sl > end - at - 8) break;
                take = sl < sizeof v ? sl : (u32)sizeof v;
                if (need(at + 8, v, take)) {
                    if (same(f, "INAM")) set(T.title, v, take, 0);
                    else if (same(f, "IART")) set(T.artist, v, take, 0);
                    else if (same(f, "IPRD")) set(T.album, v, take, 0);
                    else if (same(f, "ICRD")) set_year(v, take);
                }
                at += 8 + sl + (sl & 1);
            }
        }
        if (len > s_size - pos - 8) break;
        pos += 8 + len + (len & 1);
        if (pos > s_size) break;
    }
    if (!rate) return 0;
    if (per && data / per) { put_time(data / per); sep(); }
    put_khz(rate); sep(); put_ch(chans);
    if (bits) { sep(); putn(bits); put("-bit"); }
    if (fmt == 0x55) put(", MP3 inside");
    else if (fmt != 1 && fmt != 0xFFFE) { put(", format "); putn(fmt); }
    return 1;
}

/* ---- AAC: ADTS frames, and MP4 ---------------------------------------------------------- */
static const u32 s_aacrate[12] = { 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000 };

static int adts(u32 start)
{
    u8 h[7];
    u32 pos = start, k, bytes = 0, rate = 0, chans = 0;
    for (k = 0; k < 64 && s_size - pos >= 7 && need(pos, h, 7); k++) {
        u32 sfi = (h[2] >> 2) & 15, len = ((u32)(h[3] & 3) << 11) | (u32)h[4] << 3 | h[5] >> 5;
        if (h[0] != 0xFF || (h[1] & 0xF6) != 0xF0 || sfi > 11 || len < 7) break;
        if (!k) { rate = s_aacrate[sfi]; chans = ((u32)(h[2] & 1) << 2) | h[3] >> 6; }
        bytes += len;
        if (len > s_size - pos) { k++; break; }
        pos += len;
    }
    if (!k || !rate) return 0;
    {
        u32 per = bytes / k * rate / 1024, secs = per ? (s_size - start) / per : 0;   /* frames of 1024 samples */
        if (secs) { put("about "); put_time(secs); sep(); }
        if (per / 125) { put("about "); putn(per / 125); put(" kbps, "); }
    }
    put_khz(rate);
    if (chans) { sep(); put_ch(chans); }
    put(", AAC");
    return 1;
}

static u32 s_ts, s_dur, s_rate4, s_ch4, s_boxes;
static int s_aac;
static void boxes(u32 from, u32 to, int depth)
{
    u32 pos = from;
    while (to - pos >= 8 && pos < to && s_boxes++ < 400 && !s_stop) {
        u8 b[16], v[40];
        u32 sz, hs = 8, in;
        if (!need(pos, b, 8)) return;
        sz = be32(b);
        if (sz == 1) { if (!need(pos + 8, b + 8, 8) || be32(b + 8)) return; sz = be32(b + 12); hs = 16; }
        else if (!sz) sz = to - pos;
        if (sz < hs || sz > to - pos) return;
        in = pos + hs;
        if (depth < 8 && (same(b + 4, "moov") || same(b + 4, "trak") || same(b + 4, "mdia") || same(b + 4, "minf") ||
                          same(b + 4, "stbl") || same(b + 4, "udta") || same(b + 4, "ilst"))) boxes(in, pos + sz, depth + 1);
        else if (depth < 8 && same(b + 4, "meta") && sz >= hs + 12) {
            if (need(in + 4, v, 4) && !same(v, "hdlr")) in += 4;   /* a full box: its version and flags first */
            boxes(in, pos + sz, depth + 1);
        } else if (same(b + 4, "mvhd") && sz >= hs + 32 && need(in, v, 32)) {
            if (!v[0]) { s_ts = be32(v + 12); s_dur = be32(v + 16); }
            else if (!be32(v + 24)) { s_ts = be32(v + 20); s_dur = be32(v + 28); }
        } else if (same(b + 4, "stsd") && sz >= hs + 8 + 36 && need(in + 8, v, 36)) {
            if (same(v + 4, "mp4a")) { s_aac = 1; s_ch4 = be16(v + 24); s_rate4 = be32(v + 32) >> 16; }
        } else if (b[4] == 0xA9 || same(b + 4, "aART")) {     /* an iTunes item: its data box holds the text */
            u8 t[256];
            u32 dl;
            if (sz >= hs + 16 && need(in, v, 16) && same(v + 4, "data") && (dl = be32(v)) >= 16 && dl <= sz - hs) {
                u32 take = dl - 16 < sizeof t ? dl - 16 : (u32)sizeof t;
                if (need(in + 16, t, take)) {
                    if (same(b + 5, "nam")) set(T.title, t, take, 3);
                    else if (same(b + 5, "ART") || same(b + 4, "aART")) set(T.artist, t, take, 3);
                    else if (same(b + 5, "alb")) set(T.album, t, take, 3);
                    else if (same(b + 5, "day")) set_year(t, take);
                }
            }
        }
        pos += sz;
    }
}

static int mp4(void)
{
    s_ts = s_dur = s_rate4 = s_ch4 = s_boxes = 0;
    s_aac = 0;
    boxes(0, s_size, 0);
    if (!s_ts && !s_aac) return 0;
    if (s_ts && s_dur / s_ts) { put_time(s_dur / s_ts); sep(); }
    if (s_rate4) { put_khz(s_rate4); sep(); }
    if (s_ch4) { put_ch(s_ch4); sep(); }
    put(s_aac ? "AAC" : "MP4");
    return 1;
}

/* ---- songs: MOD, XM, S3M, IT --------------------------------------------------------------
 * A song goes round its own loop, so its length is in positions (the
 * patterns in the order they play), not minutes. */
static void song_name(const u8 *p, u32 n) { tag_text(T.title, p, n, 0); }
static void many(u32 n, const char *what) { sep(); putn(n); put(" "); put(what); if (n != 1) put("s"); }
static void song(const char *kind, u32 chans, u32 pos, u32 pats, u32 inst, const char *what)
{
    put(kind);
    if (chans) many(chans, "channel");
    many(pos, "position");
    many(pats, "pattern");
    if (inst) many(inst, what);
}

static int mod(void)
{
    u8 h[1084];
    u32 ch = 0, i, pats = 0, n = 0;
    if (s_size < 1084 || !need(0, h, 1084)) return 0;
    if (same(h + 1080, "M.K.") || same(h + 1080, "M!K!") || same(h + 1080, "FLT4") || same(h + 1080, "4CHN")) ch = 4;
    else if (same(h + 1080, "FLT8") || same(h + 1080, "CD81") || same(h + 1080, "OKTA")) ch = 8;
    else if (h[1081] == 'C' && h[1082] == 'H' && h[1083] == 'N' && h[1080] >= '1' && h[1080] <= '9') ch = h[1080] - '0';
    else if (h[1082] == 'C' && h[1083] == 'H' && h[1080] >= '1' && h[1080] <= '3' && h[1081] >= '0' && h[1081] <= '9')
        ch = (h[1080] - '0') * 10 + h[1081] - '0';
    if (!ch) return 0;
    for (i = 0; i < 128; i++) if (h[952 + i] >= pats) pats = h[952 + i] + 1u;
    for (i = 0; i < 31; i++) if (be16(h + 20 + i * 30 + 22)) n++;
    song_name(h, 20);
    song("Amiga module", ch, h[950] <= 128 ? h[950] : 128, pats, n, "sample");
    return 1;
}

static int xm(void)
{
    u8 h[80];
    if (!need(0, h, 80) || !same(h, "Extended Module: ")) return 0;
    song_name(h + 17, 20);
    song("FastTracker song", le16(h + 68), le16(h + 64), le16(h + 70), le16(h + 72), "instrument");
    return 1;
}

static int s3m(void)
{
    u8 h[0x60], o[256];
    u32 ch = 0, i, ord = 0, n;
    if (!need(0, h, 0x60) || !same(h + 0x2C, "SCRM")) return 0;
    for (i = 0; i < 32; i++) if (h[0x40 + i] < 16) ch++;
    n = le16(h + 0x20) < sizeof o ? le16(h + 0x20) : (u32)sizeof o;
    if (need(0x60, o, n)) for (i = 0; i < n; i++) ord += o[i] < 254;
    song_name(h, 28);
    song("Scream Tracker song", ch, ord, le16(h + 0x24), le16(h + 0x22), "instrument");
    return 1;
}

/* IT keeps no count of its channels: the patterns are looked through for
 * the highest one used, as far as the reading allows. */
static int it(void)
{
    u8 h[0xC0], ph[8];
    u32 nord, ninst, nsmp, npat, i, maxch = 0, at;
    int all = 1;
    if (!need(0, h, 0xC0) || !same(h, "IMPM")) return 0;
    nord = le16(h + 0x20); ninst = le16(h + 0x22); nsmp = le16(h + 0x24); npat = le16(h + 0x26);
    if (nord > 256 || ninst > 256 || nsmp > 256 || npat > 256) return 0;
    at = 0xC0 + nord + ninst * 4 + nsmp * 4;
    for (i = 0; i < npat && !s_stop; i++) {
        u8 m[64] = { 0 };
        u32 p, len, end, k;
        if (!need(at + i * 4, ph, 4)) { all = 0; break; }
        p = le32(ph);
        if (!p) continue;                                  /* an empty pattern */
        if (!need(p, ph, 8)) { all = 0; break; }
        len = le16(ph);
        if (len > s_size - p - 8) { all = 0; break; }
        for (k = p + 8, end = p + 8 + len; k < end; ) {
            int cv = byte_at(k++), mk;
            u32 c;
            if (cv < 0) { all = 0; break; }
            if (!cv) continue;
            c = (u32)(cv - 1) & 63;
            if (cv & 128) { if ((mk = byte_at(k++)) < 0) { all = 0; break; } m[c] = (u8)mk; }
            k += (m[c] & 1) + ((m[c] >> 1) & 1) + ((m[c] >> 2) & 1) + ((m[c] >> 3) & 1) * 2u;
            if (c + 1 > maxch) maxch = c + 1;
        }
        if (!all) break;
    }
    if (s_stop == 1) return 0;
    {
        u8 o[256];
        u32 ord = 0;
        if (need(0xC0, o, nord)) for (i = 0; i < nord; i++) ord += o[i] < 254;
        song_name(h + 4, 26);
        song("Impulse Tracker song", all ? maxch : 0, ord, npat, (le16(h + 0x2C) & 4) ? ninst : nsmp,
             (le16(h + 0x2C) & 4) ? "instrument" : "sample");
    }
    return 1;
}

/* ---- pictures -------------------------------------------------------------------------- */
static void picture(u32 w, u32 h, u32 bits, const char *kind)
{
    putn(w); put(" x "); putn(h);
    if (bits) { sep(); putn(bits); put("-bit colour"); }
    sep(); put(kind);
}

static int image(const u8 *h, u32 n)
{
    if (n >= 26 && same(h, "\211PNG\r\n\032\n") && same(h + 12, "IHDR")) {
        static const u8 per[7] = { 1, 0, 3, 1, 2, 0, 4 };   /* samples a pixel, by colour type */
        u32 t = h[25] < 7 ? per[h[25]] : 0;
        picture(be32(h + 16), be32(h + 20), t ? (t == 1 && h[25] == 3 ? h[24] : h[24] * t) : 0, "PNG");
        return 1;
    }
    if (n >= 11 && (same(h, "GIF87a") || same(h, "GIF89a"))) { picture(le16(h + 6), le16(h + 8), (h[10] & 0x80) ? (h[10] & 7) + 1u : 0, "GIF"); return 1; }
    if (n >= 30 && h[0] == 'B' && h[1] == 'M') {
        u32 hs = le32(h + 14), hh;
        if (hs == 12) { picture(le16(h + 18), le16(h + 20), le16(h + 24), "BMP"); return 1; }
        if (hs < 40) return 0;
        hh = le32(h + 22);
        picture(le32(h + 18), hh & 0x80000000u ? 0u - hh : hh, le16(h + 28), "BMP");
        return 1;
    }
    if (n >= 3 && h[0] == 0xFF && h[1] == 0xD8 && h[2] == 0xFF) {
        u32 pos = 2, k;
        u8 m[10];
        for (k = 0; k < 256 && need(pos, m, 4) && m[0] == 0xFF; k++) {
            u32 mk = m[1], len = be16(m + 2);
            if (mk == 0xFF) { pos++; continue; }               /* filling */
            if (mk == 0x01 || (mk >= 0xD0 && mk <= 0xD7)) { pos += 2; continue; }
            if (mk == 0xD9 || mk == 0xDA || len < 2) break;   /* the picture's data: no size came first */
            if (mk >= 0xC0 && mk <= 0xCF && mk != 0xC4 && mk != 0xC8 && mk != 0xCC) {
                if (!need(pos + 4, m, 6)) break;
                picture(be16(m + 3), be16(m + 1), m[0] * (u32)m[5], "JPEG");
                return 1;
            }
            pos += 2 + len;
        }
        put("JPEG");
        return 1;
    }
    return 0;
}

/* ---- PDF: the page tree's root says how many pages ---------------------------------------- */
static u32 find(const u8 *p, u32 n, u32 from, const char *t)
{
    u32 k, i;
    for (k = from; k < n; k++) {
        for (i = 0; t[i] && k + i < n && p[k + i] == (u8)t[i]; i++) { }
        if (!t[i]) return k;
    }
    return n;
}
static int is_ws(u8 c) { return c == ' ' || c == '\r' || c == '\n' || c == '\t' || c == '\f' || !c; }
static u32 number_after(const u8 *p, u32 n, u32 k, u32 *v)   /* 1 if digits follow, after spaces */
{
    u32 got = 0;
    while (k < n && is_ws(p[k])) k++;
    *v = 0;
    while (k < n && p[k] >= '0' && p[k] <= '9' && got < 7) { *v = *v * 10 + (p[k++] - '0'); got++; }
    return got != 0;
}

/* In p: a /Type /Pages dictionary with no /Parent (the root), its /Count. */
static u32 pages_in(const u8 *p, u32 n)
{
    u32 k = 0;
    while ((k = find(p, n, k, "/Type")) < n) {
        u32 j = k + 5, a, b, depth, c, v;
        while (j < n && is_ws(p[j])) j++;
        k += 5;
        if (find(p, j + 6 < n ? j + 6 : n, j, "/Pages") != j) continue;
        int open = 0, shut = 0;
        for (a = k, depth = 0; a > 1 && k - a < 2048; a--) {   /* back to the << that opens it */
            if (p[a - 1] == '>' && p[a - 2] == '>') depth++;
            if (p[a - 1] == '<' && p[a - 2] == '<') { if (!depth) { open = 1; break; } depth--; }
        }
        for (b = k, depth = 0; b + 1 < n && b - k < 4096; b++) {   /* on to the >> that closes it */
            if (p[b] == '<' && p[b + 1] == '<') { depth++; b++; }
            else if (p[b] == '>' && p[b + 1] == '>') { if (!depth) { shut = 1; break; } depth--; b++; }
        }
        if (!open || !shut) continue;
        if (find(p, b, a, "/Parent") < b) continue;
        c = find(p, b, a, "/Count");
        if (c < b && number_after(p, b, c + 6, &v)) return v ? v : 0;
    }
    return 0;
}

static int pdf(void)
{
    static u8 head[16384], tail[16384];
    u32 nh = grab(0, head, sizeof head), nt = 0, pages = 0, k, v;
    if (nh < 8 || !same(head, "%PDF-")) return 0;
    k = find(head, nh < 2048 ? nh : 2048, 0, "/Linearized");
    if (k < nh && (k = find(head, nh < 4096 ? nh : 4096, k, "/N ")) < nh && number_after(head, nh, k + 3, &v)) pages = v;
    if (!pages) pages = pages_in(head, nh);
    if (!pages && s_size > nh) {
        u32 from = s_size > sizeof tail ? s_size - (u32)sizeof tail : nh;
        nt = grab(from, tail, s_size - from);
        pages = pages_in(tail, nt);
    }
    if (pages) { putn(pages); put(pages == 1 ? " page" : " pages"); sep(); }
    put("PDF ");
    for (k = 5; k < 8 && k < nh && ((head[k] >= '0' && head[k] <= '9') || head[k] == '.'); k++) { char c[2] = { (char)head[k], 0 }; put(c); }
    return 1;
}

/* ---- text: lines and words -------------------------------------------------------------- */
static int text(void)
{
    u8 b[512];
    u32 at = 0, lines = 0, words = 0, k, n;
    int in = 0, last = '\n';
    if (s_size > READS_MAX * 4096u - 4096) return 0;      /* too long to read through here */
    while (at < s_size && (n = grab(at, b, sizeof b)) != 0) {
        for (k = 0; k < n; k++) {
            int sp = b[k] == ' ' || b[k] == '\n' || b[k] == '\r' || b[k] == '\t';
            if (b[k] == '\n') lines++;
            if (!sp && !in) words++;
            in = !sp;
            last = b[k];
        }
        at += n;
    }
    if (s_stop || at < s_size) return 0;
    if (last != '\n') lines++;
    putn(lines); put(lines == 1 ? " line, " : " lines, ");
    putn(words); put(words == 1 ? " word" : " words");
    return 1;
}

/* ---- the whole ------------------------------------------------------------------------------- */
static int ends(const char *name, const char *e)
{
    int n = 0, k = 0, j;
    while (name[n]) n++;
    while (e[k]) k++;
    if (n <= k || name[n - k - 1] != '.') return 0;
    for (j = 0; j < k; j++) if (up(name[n - k + j]) != up(e[j])) return 0;
    return 1;
}

int meta_describe(const char *name, u32 size, MetaRead rd, char *out, u32 cap)
{
    u8 h[64];
    u32 n, start, len_ms = 0, end;
    int r = 0, said;
    s_rd = rd; s_size = size; s_reads = 0; s_stop = 0; s_wat = ~0u; s_tagn = s_tagsize = 0;
    s_o = out; s_ocap = cap; s_on = 0;
    T.title[0] = T.artist[0] = T.album[0] = T.year[0] = 0;
    if (!cap) return 0;
    out[0] = 0;
    if (!size || cap < 16) return 0;
    n = grab(0, h, sizeof h);
    if (s_stop == 1) return -1;
    for (; n < sizeof h; n++) h[n] = 0;
    n = size < sizeof h ? size : (u32)sizeof h;

    /* What is said comes first in out, what it is after the '\n': the
     * second is written first, into the far end, and moved up after. */
    s_o = out + cap / 2; s_ocap = cap - cap / 2;
    if (same(h, "OggS")) r = ogg();
    else if (same(h, "fLaC")) r = flac(0);
    else if (same(h, "RIFF") && n >= 12 && same(h + 8, "WAVE")) r = wav();
    else if (n >= 12 && same(h + 4, "ftyp")) r = mp4();
    else if (same(h, "Extended Module: ")) r = xm();
    else if (same(h, "IMPM")) r = it();
    else if (n >= 0x30 && same(h + 0x2C, "SCRM")) r = s3m();
    else if (same(h, "%PDF-")) r = pdf();
    else if (image(h, n)) r = 1;
    else if (same(h, "ID3") || ends(name, "mp3") || ends(name, "mp2") || ends(name, "mpa") || ends(name, "aac") ||
             (h[0] == 0xFF && (h[1] & 0xE0) == 0xE0)) {
        start = id3v2(&len_ms);
        end = size;
        if (start && start < size) {                      /* what follows the tag */
            u8 b[4];
            if (need(start, b, 4) && same(b, "fLaC")) { r = flac(start); goto done; }
            if (need(start, b, 4) && b[0] == 0xFF && (b[1] & 0xF6) == 0xF0) { r = adts(start); goto done; }
        }
        if (start >= size) start = 0;
        if (id3v1()) end = size - 128;
        if (!start && h[0] == 0xFF && (h[1] & 0xF6) == 0xF0) r = adts(0);
        else r = mpeg(start, end, len_ms);
        if (!r && (T.title[0] || T.artist[0])) r = 1;      /* a tag, and no sound found: the tag still says */
    } else if (mod()) r = 1;
    else if (ends(name, "md") || ends(name, "txt")) r = text();
done:
    if (s_stop == 1) { out[0] = 0; return -1; }
    {                                                    /* the said line in front */
        char *tech = out + cap / 2;
        u32 tn = s_on, i;
        s_o = out; s_ocap = cap / 2; s_on = 0;
        if (T.title[0]) { put("\""); put(T.title); put("\""); }
        if (T.artist[0]) { put(s_on ? " by " : "By "); put(T.artist); }
        if (T.album[0]) { put(s_on ? ", from " : "From "); put(T.album); }
        if (T.year[0]) { put(s_on ? ", " : ""); put(T.year); }
        said = s_on != 0;
        s_ocap = cap;
        if (said || tn) put("\n");
        for (i = 0; i < tn && s_on + 1 < cap; i++) s_o[s_on++] = tech[i];
        s_o[s_on] = 0;
    }
    return (r || said) && s_on > 1 ? 1 : 0;
}
