/* m4atest.c -- an M4A jumped about in, and read as the player reads it
 * (a piece at a time, its index wherever it lies, mp4_want), against the
 * same file simply played from its start in memory (mp4.c, aac.c;
 * player.c's file_open, file_fetch, file_jump).
 *
 * Built and run by m4atest.py:  m4atest FILE RATE MS...   (RATE: the file's)
 *
 * The reference: the whole file in hand, played from the start.  Then:
 *   - "read": as off a disk -- 512 KB in hand at most, a piece of 32 KB
 *     at a time, the index's pieces as mp4_want asks, a far jump
 *     (in->jump) followed; it must play as the reference, sample for
 *     sample (a file longer than the reference: the same count of
 *     samples, and the same sum of them all).
 *   - "stream", as browzer has it: the index copied into memory lent
 *     (mp4_room); with the index after the samples, mp4_later says
 *     where, the bytes from there go to mp4_index, then the samples.
 *   - each MS, read the same way: d->seek to there (MP4_WAIT: the piece
 *     it wants, then again), played on from the place it gives; from the
 *     second block on it must be the reference's samples from that block
 *     (the first has no block before it to overlap).  Past the
 *     reference's end, the reference is the jump to 3 s before, played on.
 * Prints a line each, "ok ..." or "FAILED ...". */
#include "decode.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CAP   (512u << 10)               /* the player's PL_DATA */
#define FETCH (32u << 10)
static u8 file[96 << 20], buf[CAP], room[1u << 20];
static u32 size, reads;
#define REFN (2u * 48000 * 240)
static s16 ref[REFN], got[2 * 48000 * 60], ref2[2 * 48000 * 60];

static void serve(void)                  /* the index's piece mp4.c wants, as PX_FREAD gives it */
{
    u32 from, n;
    u8 *to = mp4_want(&from, &n);
    if (!to) return;
    reads++;
    if (from >= size) { mp4_got(0); return; }
    if (n > size - from) n = size - from;
    memcpy(to, file + from, n);
    mp4_got(n);
}

/* Read as the player does, from `from`: into out (max), or only counted
 * and summed (out 0).  How many. */
static unsigned long long sum;
static u32 played(Decoder *d, AudioIn *in, u32 from, s16 *out, u32 max)
{
    u32 n = 0, fetch;
    sum = 0;
    in->buf = buf; in->base = from & ~2047u; in->len = 0; in->pos = 0; in->done = 0; in->jump = 0;
    fetch = in->base;
    for (;;) {
        static s16 tmp[4096];
        int k = d->decode(d, in, out ? out + n : tmp, out ? (max - n > 4096 ? 4096 : (int)(max - n)) : 4096);
        if (k > 0) {
            if (!out) { int i; for (i = 0; i < k; i++) sum += (u16)tmp[i]; }
            n += (u32)k;
            if (out && n >= max) return n;
            continue;
        }
        if (k != AUDIO_MORE) return n;
        if (in->jump) {                  /* file_bytes there, the decoder kept */
            u32 to = in->jump;
            in->base = fetch = to & ~2047u; in->len = in->pos = 0; in->done = 0; in->jump = 0;
            continue;
        }
        {
            u32 f, m;
            if (mp4_want(&f, &m)) { serve(); continue; }
        }
        if (in->done) return n;
        if (in->pos > CAP / 2) {         /* keep the unread part */
            memmove(buf, buf + in->pos, in->len - in->pos);
            in->base += in->pos; in->len -= in->pos; in->pos = 0;
        }
        {
            u32 m = size - fetch < FETCH ? size - fetch : FETCH;
            if (CAP - in->len < m) return n;     /* the player's buffer full, and still more wanted */
            memcpy(buf + in->len, file + fetch, m);
            in->len += m; fetch += m;
            if (fetch >= size) in->done = 1;
        }
    }
}

static u32 seek_read(Decoder *d, u32 ms)
{
    u32 to;
    while ((to = d->seek(d, ms)) == MP4_WAIT) serve();
    return to;
}

static u32 compare(const s16 *a, const s16 *b, u32 n, u32 *first, u32 *big)
{
    u32 i, err = 0;
    *first = *big = 0;
    for (i = 0; i < n; i++) {
        int e = a[i] - b[i];
        if (e < 0) e = -e;
        if (e && !err++) *first = i;
        if ((u32)e > *big) *big = (u32)e;
    }
    return err;
}

int main(int argc, char **argv)
{
    FILE *f;
    Decoder d, e;
    AudioIn in;
    u32 nref, per, i, bad = 0, blk, rate;
    int a, long_one;
    unsigned long long refsum = 0;
    if (argc < 3 || !(f = fopen(argv[1], "rb"))) { fprintf(stderr, "m4atest FILE RATE MS...\n"); return 2; }
    size = (u32)fread(file, 1, sizeof file, f);
    fclose(f);
    rate = (u32)atoi(argv[2]);
    blk = rate >= 32000 ? 512 : 1024;                    /* samples a block gives, each side (aac.c halves from 32 kHz) */
    memset(&d, 0, sizeof d); memset(&in, 0, sizeof in);
    mp4_room(0, 0);
    in.buf = file; in.len = size; in.pos = 0; in.done = 1; in.base = 0;
    if (mp4_open(&in, &d) != 1) { printf("FAILED: the whole file does not open\n"); return 1; }
    d.stereo = d.can_stereo && d.channels == 2;
    per = d.stereo ? 2 : 1;
    nref = 0;
    for (;;) {                                           /* the reference: all of it (summed), the first 240 s kept */
        static s16 tmp[4096];
        int k = d.decode(&d, &in, tmp, 4096);
        if (k <= 0) break;
        for (a = 0; a < k; a++) { refsum += (u16)tmp[a]; if (nref + (u32)a < REFN) ref[nref + a] = tmp[a]; }
        nref += (u32)k;
    }
    long_one = nref > REFN;
    if (!long_one) {   /* browzer's stream: its index copied into memory lent; one after the samples asked for apart */
        u32 at, from, n, err, first, big;
        int r;
        Decoder s;
        memset(&s, 0, sizeof s);
        mp4_room(room, sizeof room);
        in.buf = buf; in.len = size < FETCH ? size : FETCH; in.pos = 0; in.done = in.len == size; in.base = 0;
        memcpy(buf, file, in.len);
        while ((r = mp4_open(&in, &s)) == AUDIO_MORE && in.len < size && in.len + FETCH <= CAP) {   /* more of the stream, as much as it keeps */
            u32 m = size - in.len < FETCH ? size - in.len : FETCH;
            memcpy(buf + in.len, file + in.len, m); in.len += m; in.done = in.len == size;
        }
        at = 0;
        if (r != 1 && (from = mp4_later(&at)) && from < size) {   /* the index alone, then the samples */
            in.buf = file + from; in.len = size - from; in.pos = 0; in.done = 1; in.base = from;
            r = mp4_index(&in, &s) ? 2 : 0;
        }
        if (!r) { printf("FAILED stream: it does not open\n"); bad++; }
        else {
            s.stereo = d.stereo;
            n = played(&s, &in, r == 2 ? at : 0, got, sizeof got / sizeof got[0]);
            err = compare(got, ref, n < nref ? n : nref, &first, &big);
            if (n < 48000 || err) { printf("FAILED stream: %u of %u samples differ, from %u\n", err, n, first); bad++; }
            else printf("ok stream%s: %u samples the same\n", r == 2 ? ", its index asked for apart" : "", n);
        }
        mp4_room(0, 0);
    }
    {   /* as off a disk */
        u32 n, err, first, big;
        int r;
        memset(&e, 0, sizeof e);
        mp4_room(0, 0);
        in.buf = buf; in.len = size < CAP ? size : CAP; in.pos = 0; in.done = in.len == size; in.base = 0;
        memcpy(buf, file, in.len);
        reads = 0;
        while ((r = mp4_open(&in, &e)) == AUDIO_MORE) {
            u32 f2, m;
            if (!mp4_want(&f2, &m)) break;
            serve();
        }
        if (r != 1) { printf("FAILED read: mp4_open %d\n", r); bad++; }
        else {
            u32 opened = reads;
            e.stereo = d.stereo;
            if (long_one) {
                n = played(&e, &in, 0, 0, 0);
                if (n != nref || sum != refsum || e.len_ms != d.len_ms) { printf("FAILED read: %u of %u samples, sums %s, %u ms vs %u\n", n, nref, sum == refsum ? "same" : "differ", e.len_ms, d.len_ms); bad++; }
                else printf("ok read: all %u samples the same sum, %u ms; the index in %u reads to open, %u in all\n", n, e.len_ms, opened, reads);
            } else {
                n = played(&e, &in, 0, got, sizeof got / sizeof got[0]);
                err = compare(got, ref, n < nref ? n : nref, &first, &big);
                if (n < 48000 || err || e.len_ms != d.len_ms) { printf("FAILED read: %u of %u samples differ, from %u; %u ms vs %u\n", err, n, first, e.len_ms, d.len_ms); bad++; }
                else printf("ok read: %u samples the same; the index in %u reads to open, %u in all\n", n, opened, reads);
            }
        }
    }
    for (a = 3; a < argc; a++) {
        u32 ms = (u32)atoi(argv[a]), k, to, n, err, first, big, cmp, kept = nref < REFN ? nref : REFN;
        const s16 *want;
        k = (u32)((double)ms * (double)rate / 1024000.0);    /* the block it lands on, as mp4.c counts */
        if ((k + 1) * blk * per + 10000 < kept) {          /* the reference from the block after */
            want = ref + (k + 1) * blk * per;
            cmp = kept - (k + 1) * blk * per;
        } else {                                            /* past the kept reference: 3 s before, played on */
            u32 back = ms > 3000 ? ms - 3000 : 0, kb = (u32)((double)back * (double)rate / 1024000.0), skip = (k + 1 - kb) * blk * per, m;
            if ((to = seek_read(&e, back)) >= size) { printf("FAILED %u ms: no place 3 s before (%u)\n", ms, to); bad++; continue; }
            m = played(&e, &in, to, ref2, sizeof ref2 / sizeof ref2[0]);
            if (skip + 10000 > m) { printf("FAILED %u ms: 3 s before gave only %u samples\n", ms, m); bad++; continue; }
            want = ref2 + skip;
            cmp = m - skip;
        }
        if ((to = seek_read(&e, ms)) >= size) { printf("FAILED %u ms: no place (%u)\n", ms, to); bad++; continue; }
        n = played(&e, &in, to, got, sizeof got / sizeof got[0]);
        if (n <= blk * per) { printf("FAILED %u ms: %u samples\n", ms, n); bad++; continue; }
        n -= blk * per;
        if (n > cmp) n = cmp;
        err = compare(got + blk * per, want, n, &first, &big);
        if (n < 10000 || err) { printf("FAILED %u ms: %u of %u samples differ, from %u, by up to %u\n", ms, err, n, first, big); bad++; continue; }
        printf("ok %u ms: block %u, %u samples the same\n", ms, k, n);
    }
    return bad ? 1 : 0;
}
