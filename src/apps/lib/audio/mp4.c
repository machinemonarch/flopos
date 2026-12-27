/* ===========================================================================
 * mp4.c -- AAC in MP4 files (.m4a, .mp4), and the box reading HLS shares.
 *
 * An MP4 file (ISO 14496-12) is boxes: a size, a four-letter type, and the
 * body, some of them boxes in turn.  moov is the index -- each track, what
 * its sound is (an esds holding AAC's AudioSpecificConfig), and where each
 * sample lies: their sizes (stsz), how many to a chunk (stsc), and where
 * each chunk starts (stco, co64).  mdat holds the samples themselves.
 *
 * The samples are taken in order, skipping what lies between (another
 * track's, in a video), each handed to aac.c as a bare block.  The index
 * says where each moment lies, so a jump lands on the very block
 * (mp4_seek).  Only the first AAC track is played.
 *
 * The index is not copied out: each table is read where it lies, a
 * window of it at a time -- out of the bytes in hand (a whole file, or
 * the piece just read), or, where the file can be read anywhere (the
 * player's), by asking for that piece (mp4_want, mp4_got).  So a file of
 * any length plays and jumps, index first or last: 4 GB less a byte,
 * FAT32's most, has an index of tens of MB.  A stream read once
 * (browzer's) has its index copied whole into memory lent (mp4_room).
 * ===========================================================================
 */
/* Small rather than fast (the player is built -O2): a few hundred cycles
 * a block here, against aac.c's hundred thousand. */
#pragma GCC optimize ("Os")
#include "decode.h"

void *memcpy(void *d, const void *s, u32 n);

static u32 be32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static int is4(const u8 *p, const char *t) { return p[0] == t[0] && p[1] == t[1] && p[2] == t[2] && p[3] == t[3]; }

/* ---- boxes ------------------------------------------------------------------- */
const u8 *mp4_box(const u8 *p, u32 n, u32 *at, const char *t, u32 *len, const u8 **type)
{
    while (*at + 8 <= n) {
        u32 i = *at, sz = be32(p + i), h = 8;
        if (sz == 1) {                               /* a 64-bit size */
            if (i + 16 > n || be32(p + i + 8)) return 0;
            sz = be32(p + i + 12); h = 16;
        } else if (sz == 0) sz = n - i;              /* to the end */
        if (sz < h || sz > n - i) return 0;
        *at = i + sz;
        if (!t || is4(p + i + 4, t)) {
            *len = sz - h;
            if (type) *type = p + i + 4;
            return p + i + h;
        }
    }
    return 0;
}

const u8 *mp4_in(const u8 *p, u32 n, const char *t, u32 *len)
{
    u32 at = 0;
    return mp4_box(p, n, &at, t, len, 0);
}

/* An MPEG-4 descriptor's length: up to four bytes of seven bits. */
static u32 desc_len(const u8 *p, u32 n, u32 *at)
{
    u32 v = 0, k;
    for (k = 0; k < 4 && *at < n; k++) {
        u8 b = p[(*at)++];
        v = v << 7 | (b & 127);
        if (!(b & 128)) return v;
    }
    return 0xFFFFFFFFu;
}

static u32 bits_at(const u8 *c, u32 *pos, int k)
{
    u32 v = 0;
    for (; k > 0; k--, (*pos)++) v = v << 1 | ((c[*pos >> 3] >> (7 - (*pos & 7))) & 1);
    return v;
}

/* esds: mp3, or AAC and its AudioSpecificConfig.  HE-AAC gives its LC
 * core (the treble it adds is not played: see aac.c). */
static int esds(const u8 *p, u32 n, Mp4Sound *s)
{
    u32 at = 4, l, oti, pos = 0, aot, sfi, ch;
    u8 f;
    const u8 *c;
    if (at >= n || p[at++] != 3) return 0;          /* ES_Descriptor */
    if ((l = desc_len(p, n, &at)) > n - at || at + 3 > n) return 0;
    f = p[at + 2]; at += 3;
    if (f & 0x80) at += 2;
    if (f & 0x40) { if (at >= n) return 0; at += 1 + p[at]; }
    if (f & 0x20) at += 2;
    if (at >= n || p[at++] != 4) return 0;          /* DecoderConfigDescriptor */
    if ((l = desc_len(p, n, &at)) > n - at || l < 13) return 0;
    oti = p[at];
    if (oti == 0x69 || oti == 0x6B) { s->mp3 = 1; return 1; }
    if (oti != 0x40 && oti != 0x66 && oti != 0x67) return 0;
    at += 13;
    if (at >= n || p[at++] != 5) return 0;          /* DecoderSpecificInfo */
    if ((l = desc_len(p, n, &at)) > n - at || l < 2) return 0;
    c = p + at;
    aot = bits_at(c, &pos, 5);
    if (aot == 31) { if (l < 3) return 0; aot = 32 + bits_at(c, &pos, 6); }
    if ((sfi = bits_at(c, &pos, 4)) == 15) return 0;   /* a rate ADTS and aac.c cannot say */
    ch = bits_at(c, &pos, 4);
    if (aot == 5 || aot == 29) {                    /* HE-AAC: its core underneath */
        if (l < 4) return 0;
        if (bits_at(c, &pos, 4) == 15) { if (l < 7) return 0; (void)bits_at(c, &pos, 24); }
        aot = bits_at(c, &pos, 5);
    }
    if (aot < 1 || aot > 4 || ch < 1 || ch > 7 || sfi >= 12) return 0;
    s->mp3 = 0; s->prof = (int)aot; s->sfi = (int)sfi; s->ch = (int)ch;
    return 1;
}

/* An stsd box's body (dl bytes): its first sample entry, mp3 or AAC. */
static int stsd(const u8 *b, u32 dl, Mp4Sound *s)
{
    u32 sl, k, el, wl;
    const u8 *e;
    if (dl < 8 + 8 + 28) return 0;
    b += 8; dl -= 8;                                 /* the first sample entry */
    sl = be32(b);
    if (sl < 8 + 28 || sl > dl) return 0;
    if (is4(b + 4, ".mp3")) { s->mp3 = 1; return 1; }
    if (!is4(b + 4, "mp4a")) return 0;
    k = 28 + (b[16] == 0 && b[17] == 1 ? 16 : b[16] == 0 && b[17] == 2 ? 36 : 0);   /* the entry's version */
    if (8 + k > sl) return 0;
    e = mp4_in(b + 8 + k, sl - 8 - k, "esds", &el);
    if (!e) {                                        /* QuickTime's way: inside a wave box */
        const u8 *w = mp4_in(b + 8 + k, sl - 8 - k, "wave", &wl);
        e = w ? mp4_in(w, wl, "esds", &el) : 0;
    }
    return e && esds(e, el, s);
}

int mp4_sound(const u8 *trak, u32 n, Mp4Sound *s)
{
    u32 l, k, dl;
    const u8 *mdia = mp4_in(trak, n, "mdia", &l), *b;
    if (!mdia) return 0;
    b = mp4_in(mdia, l, "hdlr", &k);
    if (!b || k < 12 || !is4(b + 8, "soun")) return 0;
    b = mp4_in(trak, n, "tkhd", &k);
    if (!b || k < 24) return 0;
    s->track = be32(b + (b[0] == 1 ? 20 : 12));
    return (b = mp4_in(mdia, l, "minf", &dl)) && (b = mp4_in(b, dl, "stbl", &dl)) &&
           (b = mp4_in(b, dl, "stsd", &dl)) && stsd(b, dl, s);
}

/* ---- a file -------------------------------------------------------------------- */
static u8 *s_room;
static u32 s_room_cap;

/* The tables' windows: the file's bytes from `from`, n of them. */
static u8 s_wz[16384], s_wo[4096], s_wc[4096];
static struct { u8 *b; u32 cap, from, n; } W[3] = { { s_wz, sizeof s_wz, 0, 0 }, { s_wo, sizeof s_wo, 0, 0 }, { s_wc, sizeof s_wc, 0, 0 } };
enum { WZ, WO, WC };                     /* the sizes' (and the boxes', while it opens), the chunks', the runs' */

static struct {
    AudioIn *in;
    u32 copy0, copyn;                    /* the index copied to s_room: the file's bytes from copy0 */
    int want, asked, dead;               /* a window to fill (1 + which), the one asked for; it would not read */
    u32 want_at, want_end, asked_at, asked_end;
    u32 zat, cat, oat, oes;              /* where the sizes, the runs and the chunks' places begin; a place's bytes */
    u32 nsamp, nchunk, nrun, fixed;      /* fixed: every sample this long, or 0 */
    u32 rate;                            /* samples a second (1024 to a block) */
    u32 i, c, left, at;                  /* the next block, its chunk, how many left in it, where */
    u32 r, rnext, rper;                  /* the run of chunks alike: the chunk after it (from 0), blocks a chunk */
    u32 sk, sph, sr, ss, sc, si, sat, send, sper;   /* a jump on its way to block sk: how far it has got */
    int walking, has;                    /* the boxes being read; what the track has shown */
    u32 wpos, mend, tend;                /* the next box, moov's end, the track's */
    Mp4Sound snd;
} X;

static u32 s_later, s_samples;           /* a stream's index after its samples: where they end, begin */

void mp4_room(u8 *room, u32 cap)
{
    if (room != s_room) X.copyn = 0;     /* an index copied to the room before: gone */
    s_room = room; s_room_cap = cap; X.walking = 0; X.want = X.asked = 0;
}

/* The file's bytes [a, a + n): where they are in hand, or 0 and window w
 * wanted from there. */
static const u8 *need(u32 a, u32 n, int w)
{
    AudioIn *in = X.in;
    u32 k;
    if ((k = a - in->base) < in->len && in->len - k >= n) return in->buf + k;
    if ((k = a - X.copy0) < X.copyn && X.copyn - k >= n) return s_room + k;
    if ((k = a - W[w].from) < W[w].n && W[w].n - k >= n) return W[w].b + k;
    if (n > W[w].cap - 2047) X.dead = 1;            /* more than a window holds */
    X.want = w + 1; X.want_at = a; X.want_end = a + n;
    return 0;
}

/* Bytes not in hand: AUDIO_MORE while they can come (read, or more of a
 * stream while it opens), else 0. */
static int whole(void) { return X.in->done && !X.in->base; }   /* all of the file in hand */

static int miss(void)
{
    if (X.dead) return 0;
    if (!s_room && !whole()) return AUDIO_MORE;   /* to be read: mp4_want */
    X.want = 0;
    return X.walking && !X.in->done ? AUDIO_MORE : 0;
}

u8 *mp4_want(u32 *from, u32 *n)
{
    if (!X.want || X.dead) return 0;
    X.asked = X.want; X.asked_end = X.want_end;
    *from = X.asked_at = X.want_at & ~2047u;
    *n = W[X.want - 1].cap;
    return W[X.want - 1].b;
}

void mp4_got(u32 n)
{
    int w = X.asked - 1;
    if (w < 0) return;
    W[w].from = X.asked_at; W[w].n = n;
    if (X.asked_end - X.asked_at > n) X.dead = 1;     /* the file ends before them */
    X.want = X.asked = 0;
}

/* The boxes from X.wpos, to the end of the first track of AAC that has
 * its tables: 1, 0 if there is none, or miss()'s AUDIO_MORE. */
static int walk(void)
{
    for (;;) {
        u32 at = X.wpos, sz, h = 8, l;
        const u8 *p, *t;
        if (X.tend && at >= X.tend) {                /* a track's end */
            if (X.has == 31) return 1;
            X.tend = 0;
        }
        if (X.mend && at >= X.mend) return 0;
        if (!(p = need(at, 8, WZ))) return miss();
        sz = be32(p);
        if (sz == 1) {                               /* a 64-bit size */
            if (!(p = need(at, 16, WZ))) return miss();
            if (be32(p + 8)) return 0;
            sz = be32(p + 12); h = 16;
        }
        if (sz < h || sz > 0xFFFFFFFFu - at) return 0;   /* 0 too: to the file's end, no index after it */
        t = p + 4; l = sz - h;
        X.wpos = at + sz;                            /* past it, unless it is gone into */
        if (!X.mend) {                               /* the top: moov, past all else */
            if (!is4(t, "moov")) {
                if (s_room && !X.in->done && is4(t, "mdat")) {   /* a stream: the index after the samples (mp4_later) */
                    s_samples = at; s_later = at + sz;
                    return 0;
                }
                continue;
            }
            if (s_room && !whole()) {                /* a stream: all of it, copied */
                if (!(p = need(at, sz, WZ))) return miss();
                if (sz > s_room_cap) return 0;
                memcpy(s_room, p, sz);
                X.copy0 = at; X.copyn = sz;
            }
            X.mend = at + sz;
        } else if (is4(t, "trak")) {
            X.tend = at + sz; X.has = 0;
        } else if (!X.tend) {
            continue;
        } else if (is4(t, "hdlr") || is4(t, "stsd")) {
            if (sz > 8192) continue;
            if (!(p = need(at, sz, WZ))) return miss();
            if (t[3] == 'r' ? l >= 12 && is4(p + h + 8, "soun") : stsd(p + h, l, &X.snd) && !X.snd.mp3)
                X.has |= t[3] == 'r' ? 1 : 2;
            continue;
        } else if (is4(t, "stsz") || is4(t, "stsc") || is4(t, "stco") || is4(t, "co64")) {
            u32 b = at + h, e;
            if (l < 12) continue;
            if (!(p = need(b, 12, WZ))) return miss();
            e = be32(p + 4);                         /* stsz: every sample's size, or 0; the rest: how many */
            if (t[3] == 'z') {
                X.fixed = e; X.nsamp = be32(p + 8); X.zat = b + 12;
                if (X.nsamp > 0x10000000u || e > 8192 || (!e && X.nsamp > (l - 12) / 4)) continue;
            } else if (t[3] == 'c') {
                X.nrun = e; X.cat = b + 8;
                if (!e || e > (l - 8) / 12) continue;
            } else {
                X.oes = t[3] == '4' ? 8 : 4;         /* co64: the low half (FAT32's files are under 4 GB) */
                X.nchunk = e; X.oat = b + 8 + X.oes - 4;
                if (!e || e > (l - 8) / X.oes) continue;
            }
            X.has |= t[3] == 'z' ? 4 : t[3] == 'c' ? 8 : 16;
            continue;
        } else if (!is4(t, "mdia") && !is4(t, "minf") && !is4(t, "stbl")) {
            continue;
        }
        X.wpos = at + h;                             /* into it */
    }
}

/* The cursor on a block (X.at where it lies), or past the last; 0 while
 * a table's bytes are wanted. */
static int place(void)
{
    const u8 *p;
    while (!X.left) {
        u32 nc = X.c + 1, r = X.r + 1;
        if (nc >= X.nchunk || (nc >= X.rnext && r >= X.nrun)) { X.i = X.nsamp; return 1; }
        if (nc >= X.rnext) {                         /* the next run of chunks alike */
            if (!(p = need(X.cat + r * 12, r + 1 < X.nrun ? 24 : 12, WC))) return 0;
            X.r = r; X.rper = be32(p + 4);
            X.rnext = r + 1 < X.nrun ? be32(p + 12) - 1 : X.nchunk;
            continue;
        }
        if (!(p = need(X.oat + nc * X.oes, 4, WO))) return 0;
        X.c = nc; X.at = be32(p); X.left = X.rper;
    }
    return 1;
}

static int mp4_decode(Decoder *d, AudioIn *in, s16 *out, int max)
{
    int n = 0;
    const u8 *p;
    X.in = in;
    if (d->stereo) max &= ~1;            /* stereo: whole pairs */
    while (n < max) {
        u32 len, avail, abs = in->base + in->pos;    /* where in->pos is in the file */
        int k = aac_take(out + n, max - n);
        if (k) { n += k; continue; }
        if (!place()) return n ? n : miss();
        if (X.i >= X.nsamp) return n ? n : AUDIO_END;
        if (X.fixed) len = X.fixed;
        else if (!(p = need(X.zat + X.i * 4, 4, WZ))) return n ? n : miss();
        else len = be32(p);
        if (X.at < abs || len > 8192) {              /* behind us, or not a block: passed over */
            X.at += len; X.i++; X.left--;
            continue;
        }
        avail = in->len - in->pos;
        if (X.at > abs) {                            /* pass over what lies between */
            u32 gap = X.at - abs;
            if (gap > avail) {
                if (gap - avail > 65536 && !s_room && !in->done) in->jump = X.at;   /* far: straight there */
                in->pos = in->len;
                return n ? n : (in->done ? AUDIO_END : AUDIO_MORE);
            }
            in->pos += gap; avail -= gap;
        }
        if (len > avail) return n ? n : (in->done ? AUDIO_END : AUDIO_MORE);
        if (len) (void)aac_raw(in->buf + in->pos, len, d->stereo);
        in->pos += len;
        X.at += len; X.i++; X.left--;
    }
    return n;
}

/* The block ms in: the cursor set to it, and where it lies; MP4_WAIT
 * while the tables' bytes are read (asked again then, it goes on). */
static u32 mp4_seek(Decoder *d, u32 ms)
{
    u32 k = (u32)((double)ms * (double)X.rate / 1024000.0);
    const u8 *p;
    (void)d;
    if (k >= X.nsamp) return 0xFFFFFFFFu;
    if (k != X.sk) { X.sk = k; X.sph = 0; X.sr = 0; X.ss = 0; }
    while (!X.sph) {                                 /* the runs of chunks alike, to k's */
        u32 first, end, per;
        unsigned long long all;
        if (X.sr >= X.nrun) { X.sk = 0xFFFFFFFFu; return 0xFFFFFFFFu; }
        if (!(p = need(X.cat + X.sr * 12, X.sr + 1 < X.nrun ? 24 : 12, WC))) goto wait;
        first = be32(p) - 1; per = be32(p + 4);
        end = X.sr + 1 < X.nrun ? be32(p + 12) - 1 : X.nchunk;
        if (end > X.nchunk) end = X.nchunk;
        if (first < end && per) {
            all = (unsigned long long)(end - first) * per;
            if (k - X.ss < all) {
                X.sc = first + (k - X.ss) / per;
                X.si = k - (k - X.ss) % per;         /* the chunk's first block */
                X.send = end; X.sper = per;
                X.sph = 1;
                break;
            }
            X.ss += (u32)all;
        }
        X.sr++;
    }
    if (X.sph == 1) {                                /* where the chunk begins */
        if (!(p = need(X.oat + X.sc * X.oes, 4, WO))) goto wait;
        X.sat = be32(p); X.sph = 2;
    }
    if (X.fixed) { X.sat += (k - X.si) * X.fixed; X.si = k; }
    for (; X.si < k; X.si++) {                       /* and the blocks before it there */
        if (!(p = need(X.zat + X.si * 4, 4, WZ))) goto wait;
        X.sat += be32(p);
    }
    X.left = X.sper - (k - X.ss) % X.sper;
    X.i = k; X.c = X.sc; X.r = X.sr; X.rnext = X.send; X.rper = X.sper; X.at = X.sat;
    X.sk = 0xFFFFFFFFu;
    aac_raw_flush();
    return X.at;
wait:
    return miss() == AUDIO_MORE ? MP4_WAIT : 0xFFFFFFFFu;
}

static int ready(Decoder *d)
{
    if (!aac_raw_open(X.snd.sfi, X.snd.ch, d)) return 0;
    X.i = 0; X.c = X.r = 0xFFFFFFFFu; X.rnext = 0; X.left = 0; X.sk = 0xFFFFFFFFu;
    d->kind = "AAC (MP4)";
    X.rate = (u32)aac_rate(X.snd.sfi);
    d->len_ms = (u32)((double)X.nsamp * 1024000.0 / (double)X.rate);   /* 1024 samples a block */
    d->decode = mp4_decode;
    d->seek = mp4_seek;
    return 1;
}

/* An MP4 file starting at in->pos: ready once its index is found.  Called
 * again after AUDIO_MORE, it goes on where it was. */
int mp4_open(AudioIn *in, Decoder *d)
{
    int r;
    X.in = in;
    if (!X.walking) {
        X.walking = 1;
        X.wpos = in->base + in->pos; X.mend = X.tend = 0;
        X.copyn = 0; X.dead = 0; X.want = X.asked = 0;
        W[0].n = W[1].n = W[2].n = 0;
        s_later = 0;
    }
    r = walk();
    if (r == AUDIO_MORE) return r;
    X.walking = 0;
    return r == 1 && ready(d);
}

u32 mp4_later(u32 *samples) { *samples = s_samples; return s_later; }

/* The bytes after a stream's samples, all of them: the index among them. */
int mp4_index(AudioIn *in, Decoder *d)
{
    X.walking = 0;
    return mp4_open(in, d) == 1;
}
