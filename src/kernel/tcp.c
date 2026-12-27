/* ===========================================================================
 * tcp.c -- a conversation that does not lose words.
 *
 * IP delivers packets when it feels like it, in whatever order, or not at
 * all.  TCP turns that into a stream: every byte numbered, every byte
 * acknowledged by the other end, anything unacknowledged sent again after
 * a while, anything arriving out of turn dropped and asked for again.  It
 * is the thing the web, and everything on top of the web, is built on.
 *
 * One conversation at a time, from this end only -- FLOPOS calls out; it
 * does not listen.  That is all a web page needs, and it keeps the whole
 * thing small enough to read in one go.
 *
 * Two numbers matter more than anything else here:
 *
 *   The window we offer is sixteen full segments, about 23 KB.  The 3C589
 *   has only a few kilobytes of receive FIFO, so this used to be three
 *   segments, to keep a server from sending more than the card could hold
 *   while we were busy -- which held a radio station far away to barely
 *   what it needs to play.  Now the timer empties the card into a queue a
 *   thousand times a second (net.c), whatever else is going on.
 *
 *   Pieces that arrive out of turn are kept, not thrown away, and every
 *   answer says which pieces have come (SACK, RFC 2018), so a server
 *   that loses one segment sends that one again -- not, as before, the
 *   whole window after it, one round trip at a time.
 *
 *   The retransmit timeout starts at a second and doubles, eight times,
 *   before the conversation is given up for dead.
 * ===========================================================================
 */
#include "flopos.h"
#include "io.h"

enum { CLOSED, SYN_SENT, ESTAB, FIN_WAIT1, FIN_WAIT2, CLOSE_WAIT, LAST_ACK };

#define F_FIN 0x01
#define F_SYN 0x02
#define F_RST 0x04
#define F_PSH 0x08
#define F_ACK 0x10

#define MSS      1460
#define RX_SIZE  65536                   /* a power of two                 */
#define RX_WIN   (16 * MSS)              /* what we let them have in flight */
#define OOO_MAX  8                       /* pieces held ahead of the next   */
#define TX_SIZE  8192

/* A conversation: all of it but the two buffers' bytes.  There is the
 * open one, and one more that may be set aside while it has nothing to
 * say (tcp_swap); the names below are the open one's. */
typedef struct {
    int state;
    u32 peer;
    u16 lport, rport;
    u32 iss, snd_una, snd_nxt;           /* our numbers                    */
    u32 rcv_nxt;                         /* theirs                         */
    u32 peer_win, peer_mss;
    int peer_fin;
    u32 rx_in, rx_out;                   /* counters; the difference is held */
    /* Pieces that came ahead of rcv_nxt, already in s_rx where they belong
     * (a sequence number's place in s_rx never changes): sorted, apart. */
    struct { u32 start, end; } ooo[OOO_MAX];
    int nooo;
    u32 last_seq;                        /* the piece that came most recently */
    int sack_ok;                         /* they said they understand SACK   */
    int tx_len;                          /* sent-unacked plus unsent       */
    u32 rtx_at, rto;
    int tries;
    u32 probe_at, probe_gap;             /* asking a shut window: when next, how often */
    u32 cwnd, ssthresh;
    int dupacks, recovering;
    u32 recover;                         /* fast recovery lasts until this is acknowledged */
    u32 srtt, rttvar;                    /* in ms; 0 until the first sample */
    int timing;
    u32 time_seq, time_at;
    u32 snd_max;                         /* the furthest ever sent: below it is a resend */
    u32 heard;                           /* segments of theirs taken       */
} Talk;
static Talk s_talk, s_aside;
/* And a third place, for the moment the kernel itself asks an authority
 * whether a certificate still stands (revoke.c): the conversation just
 * proved waits there (tcp_park) while the asking takes the open place and
 * both buffers.  See held_input. */
static Talk s_held;
static int  s_held_missed;               /* pieces of theirs that came while it waited */
static u8   s_held_fin;                  /* ... and their hang-up was among them */
static u32  s_back_at;                   /* ... and when it came back for them */
static u8   s_back;                      /* ... until the first of them is here again */
#define s_state     s_talk.state
#define s_peer      s_talk.peer
#define s_lport     s_talk.lport
#define s_rport     s_talk.rport
#define s_iss       s_talk.iss
#define s_snd_una   s_talk.snd_una
#define s_snd_nxt   s_talk.snd_nxt
#define s_rcv_nxt   s_talk.rcv_nxt
#define s_peer_win  s_talk.peer_win
#define s_peer_mss  s_talk.peer_mss
#define s_peer_fin  s_talk.peer_fin
#define s_rx_in     s_talk.rx_in
#define s_rx_out    s_talk.rx_out
#define s_ooo       s_talk.ooo
#define s_nooo      s_talk.nooo
#define s_last_seq  s_talk.last_seq
#define s_sack_ok   s_talk.sack_ok
#define s_tx_len    s_talk.tx_len
#define s_rtx_at    s_talk.rtx_at
#define s_rto       s_talk.rto
#define s_tries     s_talk.tries
#define s_probe_at  s_talk.probe_at
#define s_probe_gap s_talk.probe_gap
#define s_cwnd      s_talk.cwnd
#define s_ssthresh  s_talk.ssthresh
#define s_dupacks   s_talk.dupacks
#define s_recovering s_talk.recovering
#define s_recover   s_talk.recover
#define s_srtt      s_talk.srtt
#define s_rttvar    s_talk.rttvar
#define s_timing    s_talk.timing
#define s_time_seq  s_talk.time_seq
#define s_time_at   s_talk.time_at
#define s_snd_max   s_talk.snd_max
#define s_heard     s_talk.heard
static const char *s_why = "";

static u8 *s_rx;                         /* RX_SIZE, above 1MB: see src/kernel/linker.ld */
static u8 *s_tx;                         /* TX_SIZE, from s_snd_una onwards (on the heap) */

/* Not more than the way there can carry (RFC 5681): the congestion
 * window starts at three segments' worth, doubles each round trip while
 * nothing is lost (slow start), then grows by a segment a round trip; a
 * loss halves it.  And the time to wait before sending again is measured,
 * not guessed (RFC 6298): one segment at a time is timed, never one sent
 * twice (Karn), and the wait is the smoothed time plus four times its
 * wobble.  At least 200 ms, as Linux does -- the RFC's second is for
 * slower clocks than this one. */
#define RTO_MIN 200
#define RTO_MAX 8000

static void rtt_sample(u32 r)
{
    u32 d;
    if (!s_srtt) { s_srtt = r ? r : 1; s_rttvar = r / 2; }
    else {
        d = s_srtt > r ? s_srtt - r : r - s_srtt;
        s_rttvar = (3 * s_rttvar + d) / 4;
        s_srtt = (7 * s_srtt + r) / 8;
        if (!s_srtt) s_srtt = 1;
    }
    s_rto = s_srtt + (4 * s_rttvar > 4 ? 4 * s_rttvar : 4);
    if (s_rto < RTO_MIN) s_rto = RTO_MIN;
    if (s_rto > RTO_MAX) s_rto = RTO_MAX;
}

/* Half of what is on the way, but never under two segments. */
static u32 half_flight(void)
{
    u32 h = (s_snd_nxt - s_snd_una) / 2;
    return h > 2 * s_peer_mss ? h : 2 * s_peer_mss;
}

const char *tcp_why(void) { return s_why; }
int tcp_open(void) { return s_state == ESTAB || s_state == CLOSE_WAIT; }

/* Nothing more will ever arrive: they have finished and all of it has
 * been read, or the conversation is gone. */
int tcp_done(void)
{
    return s_state == CLOSED || (s_peer_fin && s_rx_in == s_rx_out);
}

static u16 get16(const u8 *p) { return (u16)((p[0] << 8) | p[1]); }
static u32 get32(const u8 *p)
{
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}
static void put16(u8 *p, u16 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; }
static void put32(u8 *p, u32 v)
{
    p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v;
}

/* Sequence numbers wrap, so "before" means "less, by a signed difference". */
static int before(u32 a, u32 b) { return (s32)(a - b) < 0; }

static u32 sum16(u32 sum, const u8 *p, int len)
{
    int i;
    for (i = 0; i + 1 < len; i += 2) sum += (u32)((p[i] << 8) | p[i + 1]);
    if (i < len) sum += (u32)(p[i] << 8);
    return sum;
}

/* TCP's checksum covers a pretend header with both addresses in it, so a
 * segment delivered to the wrong machine is caught as well as one that
 * was damaged on the way. */
static u16 tcp_sum(u32 src, u32 dst, const u8 *seg, int len)
{
    u32 sum = (src >> 16) + (src & 0xFFFF) + (dst >> 16) + (dst & 0xFFFF) +
              6 + (u32)len;
    sum = sum16(sum, seg, len);
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (u16)(~sum & 0xFFFF);
}

static u32 rx_free(void) { return RX_SIZE - (s_rx_in - s_rx_out); }

static u16 window(void)
{
    u32 w = rx_free();
    return (u16)(w > RX_WIN ? RX_WIN : w);
}

static int segment(u8 flags, u32 seq, const u8 *data, int len)
{
    u8 seg[60 + MSS];
    int hl = 20, i;

    if (len > MSS) len = MSS;
    if (flags & F_SYN) {
        seg[20] = 2; seg[21] = 4; put16(seg + 22, MSS);    /* the biggest we take */
        seg[24] = 1; seg[25] = 1; seg[26] = 4; seg[27] = 2; /* and SACK, please   */
        hl = 28;
    } else if (s_sack_ok && s_nooo && !len) {
        /* Which pieces we hold: the one that just came first. */
        int n = s_nooo < 4 ? s_nooo : 4, first = 0, k;
        for (k = 0; k < s_nooo; k++)
            if (!before(s_last_seq, s_ooo[k].start) && before(s_last_seq, s_ooo[k].end)) first = k;
        seg[20] = 1; seg[21] = 1; seg[22] = 5; seg[23] = (u8)(2 + 8 * n);
        for (k = 0; k < n; k++) {
            int j = k == 0 ? first : (k <= first ? k - 1 : k);
            put32(seg + 24 + 8 * k, s_ooo[j].start);
            put32(seg + 28 + 8 * k, s_ooo[j].end);
        }
        hl = 24 + 8 * n;
    }
    put16(seg + 0, s_lport);
    put16(seg + 2, s_rport);
    put32(seg + 4, seq);
    put32(seg + 8, (flags & F_ACK) ? s_rcv_nxt : 0);
    seg[12] = (u8)((hl / 4) << 4);
    seg[13] = flags;
    put16(seg + 14, window());
    put16(seg + 16, 0);
    put16(seg + 18, 0);
    for (i = 0; i < len; i++) seg[hl + i] = data[i];
    put16(seg + 16, tcp_sum(ip_addr(), s_peer, seg, hl + len));
    return ip_send(6, s_peer, seg, hl + len);
}

static void ack_now(void) { segment(F_ACK, s_snd_nxt, 0, 0); }
static void idle(void);

/* Send whatever is waiting and fits in what they will take. */
static void output(void)
{
    for (;;) {
        u32 flight = s_snd_nxt - s_snd_una;
        u32 win = s_peer_win < s_cwnd ? s_peer_win : s_cwnd;
        u32 room = win > flight ? win - flight : 0;
        int unsent = s_tx_len - (int)flight;
        int n = unsent;

        if (unsent <= 0 || room == 0) return;
        if (n > (int)s_peer_mss) n = (int)s_peer_mss;
        if (n > (int)room) n = (int)room;

        if (flight == 0) s_rtx_at = ms_now() + s_rto;
        segment(F_ACK | F_PSH, s_snd_nxt, s_tx + flight, n);
        s_snd_nxt += (u32)n;
        if (before(s_snd_max, s_snd_nxt)) {         /* new: timed, if nothing is (a resend never is) */
            if (!s_timing && !before(s_snd_nxt - (u32)n, s_snd_max)) { s_timing = 1; s_time_seq = s_snd_nxt; s_time_at = ms_now(); }
            s_snd_max = s_snd_nxt;
        }
    }
}

/* Anything sent and not acknowledged in time is sent again, from the
 * oldest byte -- everything after it too, which is wasteful and simple;
 * one gap with the rest arrived is caught sooner by fast retransmit. */
static void tick(void)
{
    if (s_state == CLOSED) return;
    if (s_snd_nxt == s_snd_una) {
        /* Nothing on the way, something waiting, and they said they have
         * no room.  The word that they have room again is a bare
         * acknowledgement, and if it is lost both ends wait for ever; so
         * every so often one byte is offered, which they answer with where
         * their window stands (RFC 9293 3.8.6.1).  Never given up on while
         * they answer: tcp_write has its own limit. */
        if (s_peer_win || !s_tx_len || (s_state != ESTAB && s_state != CLOSE_WAIT)) { s_probe_at = 0; return; }
        if (!s_probe_at) { s_probe_gap = s_rto; s_probe_at = ms_now() + s_probe_gap; return; }
        if (before(ms_now(), s_probe_at)) return;
        segment(F_ACK, s_snd_nxt, s_tx, 1);
        if (s_probe_gap < 8000) s_probe_gap *= 2;
        s_probe_at = ms_now() + s_probe_gap;
        return;
    }
    if (before(ms_now(), s_rtx_at)) return;

    if (++s_tries > 8) {
        s_state = CLOSED;
        s_why = "the other end stopped answering";
        serial_printf("[tcp] the other end stopped answering (card: %s)\n", net_state());
        return;
    }
    s_rto *= 2;
    if (s_rto > RTO_MAX) s_rto = RTO_MAX;
    s_rtx_at = ms_now() + s_rto;
    /* A loss by silence: back to one segment, and nothing sent twice is
     * timed. */
    s_ssthresh = half_flight();
    s_cwnd = s_peer_mss;
    s_dupacks = s_recovering = 0;
    s_timing = 0;

    if (s_state == SYN_SENT) {
        segment(F_SYN, s_iss, 0, 0);
    } else if (s_state == FIN_WAIT1 || s_state == LAST_ACK) {
        if (s_tx_len) { s_snd_nxt = s_snd_una; output(); }
        else segment(F_FIN | F_ACK, s_snd_una, 0, 0);
    } else {
        s_snd_nxt = s_snd_una;
        output();
    }
}

/* A piece that came out of turn: kept, joined to any it touches. */
static void ooo_add(u32 a, u32 b)
{
    int i, j;
    for (i = 0; i < s_nooo; ) {
        if (!before(s_ooo[i].end, a) && !before(b, s_ooo[i].start)) {
            if (before(s_ooo[i].start, a)) a = s_ooo[i].start;
            if (before(b, s_ooo[i].end)) b = s_ooo[i].end;
            for (j = i; j < s_nooo - 1; j++) s_ooo[j] = s_ooo[j + 1];
            s_nooo--;
        } else i++;
    }
    if (s_nooo == OOO_MAX) s_nooo--;     /* the furthest is forgotten      */
    for (i = s_nooo; i > 0 && before(a, s_ooo[i - 1].start); i--) s_ooo[i] = s_ooo[i - 1];
    s_ooo[i].start = a;
    s_ooo[i].end = b;
    s_nooo++;
}

/* The next byte expected has moved to *upto: the pieces it reaches join. */
static void ooo_take(u32 *upto)
{
    int j;
    while (s_nooo && !before(*upto, s_ooo[0].start)) {
        if (before(*upto, s_ooo[0].end)) *upto = s_ooo[0].end;
        for (j = 0; j < s_nooo - 1; j++) s_ooo[j] = s_ooo[j + 1];
        s_nooo--;
    }
}

/* The conversation set aside is idle: nothing is owed either way.  Asked
 * whether we are still there (a keep-alive: a number already taken), it
 * is told so.  Anything that is news -- their goodbye, more bytes -- and
 * it is over: they are told that, once, and it is closed.  Their hang-up
 * is believed at the exact number only, as the open one's is. */
static __attribute__((optimize("Os"), noinline)) void aside_input(u32 from, const u8 *seg, int len)
{
    Talk open;
    u32 seq = get32(seg + 4);
    int hl = (seg[12] >> 4) * 4, old;
    if (hl < 20 || hl > len || tcp_sum(from, ip_addr(), seg, len) != 0) return;
    if (seg[13] & F_RST) { if (seq == s_aside.rcv_nxt) s_aside.state = CLOSED; return; }
    old = before(seq, s_aside.rcv_nxt);
    if (!old && !(seg[13] & (F_FIN | F_SYN)) && len == hl) return;   /* an acknowledgement, no more */
    open = s_talk; s_talk = s_aside;
    if (old) ack_now();
    else { segment(F_RST | F_ACK, s_snd_nxt, 0, 0); s_state = CLOSED; }
    s_aside = s_talk; s_talk = open;
}

/* The open conversation and the one set aside change places; either may
 * be none.  Only while the open one has nothing to say or hear: all it
 * sent acknowledged, all that came read, no goodbye.  0, and nothing
 * changed, if it is not so. */
__attribute__((optimize("Os"))) int tcp_swap(void)
{
    Talk k;
    if (s_state != CLOSED && (s_state != ESTAB || s_peer_fin || s_tx_len || s_snd_una != s_snd_nxt ||
                              s_rx_in != s_rx_out || s_nooo)) return 0;
    k = s_talk; s_talk = s_aside; s_aside = k;
    return 1;
}

/* ---- a conversation waiting while an authority is asked (revoke.c) ---------
 * Idle like the set-aside one, but for seconds at most and with nothing
 * of its own kept: no buffer, no timer.  So what the other end sends
 * meanwhile -- a ticket that came late -- is not answered at all: to
 * them it is a piece lost on the way, and their own resend brings it
 * again once we are back.  Only their reset, at the exact number, is
 * believed at once.  Their goodbye (a server that gives a connection
 * which asks nothing a second and no more) is noted: tcp_unpark says so,
 * and the call is made again instead of a request sent into nothing. */
static __attribute__((optimize("Os"), noinline)) void held_input(u32 from, const u8 *seg, int len)
{
    int hl = (seg[12] >> 4) * 4;
    u32 seq = get32(seg + 4);
    if (hl < 20 || hl > len || tcp_sum(from, ip_addr(), seg, len) != 0) return;
    if (seg[13] & F_RST) { if (seq == s_held.rcv_nxt) s_held.state = CLOSED; return; }
    if (before(seq, s_held.rcv_nxt) || !((seg[13] & F_FIN) || len > hl)) return;
    s_held_missed++;
    if ((seg[13] & F_FIN) && seq - s_held.rcv_nxt <= RX_SIZE) s_held_fin = 1;
}

/* The open conversation steps aside so another can be opened; only while
 * nothing is owed either way (as tcp_swap), and one at a time.  Pieces
 * that came ahead of their turn are let go: they come again.  0, and
 * nothing changed, if it cannot. */
__attribute__((optimize("Os"))) int tcp_park(void)
{
    if (s_held.state != CLOSED || s_state != ESTAB || s_peer_fin || s_tx_len || s_snd_una != s_snd_nxt ||
        s_rx_in != s_rx_out) return 0;
    s_nooo = 0;
    s_held = s_talk;
    s_held_missed = 0;
    s_held_fin = 0;
    s_state = CLOSED;
    return 1;
}

/* And back: whatever was opened meanwhile is closed, and the one that
 * waited is the open one again.  If pieces of theirs went unanswered,
 * they are told three times over where we stand, which every TCP takes
 * as "that piece was lost, send it now" (RFC 5681 3.2) instead of
 * waiting out its own clock.  0 if it ended while it waited; 2 if it is
 * the open one again but they said goodbye meanwhile, so that nothing
 * more can be asked of it. */
__attribute__((optimize("Os"))) int tcp_unpark(void)
{
    int i;
    if (s_state != CLOSED) tcp_close();
    if (s_held.state == CLOSED) return 0;
    s_talk = s_held;
    s_held.state = CLOSED;
    if (s_held_fin) return 2;
    for (i = 0; s_held_missed && i < 3; i++) ack_now();
    s_back = s_held_missed != 0;
    s_back_at = ms_now();
    return 1;
}

/* Bytes that came and are not read yet; with none, waits up to wait_ms
 * for the first, or for the conversation to end. */
__attribute__((optimize("Os"))) int tcp_pending(int wait_ms)
{
    u32 until = ms_now() + (u32)wait_ms;
    for (;;) {
        ip_poll();
        if (s_rx_in != s_rx_out) return (int)(s_rx_in - s_rx_out);
        if (s_state != ESTAB || s_peer_fin || !before(ms_now(), until) || net_stop_asked()) return 0;
        idle();
    }
}

/* Is the other end still there?  A keep-alive -- the last number they
 * already have, no bytes -- which every TCP answers with where it stands
 * (RFC 9293 3.8.4); asked twice in wait_ms.  1 if it answered. */
__attribute__((optimize("Os"))) int tcp_alive(int wait_ms)
{
    u32 t0 = ms_now(), h = s_heard;
    int asked = 0;
    while (s_state == ESTAB && !s_peer_fin && s_heard == h && ms_now() - t0 < (u32)wait_ms && !net_stop_asked()) {
        if (asked < 2 && ms_now() - t0 >= (u32)(asked * wait_ms / 2)) { segment(F_ACK, s_snd_nxt - 1, 0, 0); asked++; }
        idle();
    }
    return s_state == ESTAB && !s_peer_fin && s_heard != h;
}

void tcp_input(u32 from, const u8 *seg, int len)
{
    u32 seq, ack;
    u8 flags;
    int hl, dlen, ack_wanted = 0;
    const u8 *data;

    if (len < 20) return;
    if (s_aside.state != CLOSED && from == s_aside.peer && get16(seg) == s_aside.rport && get16(seg + 2) == s_aside.lport) {
        aside_input(from, seg, len);
        return;
    }
    if (s_held.state != CLOSED && from == s_held.peer && get16(seg) == s_held.rport && get16(seg + 2) == s_held.lport) {
        held_input(from, seg, len);
        return;
    }
    if (s_state == CLOSED) return;
    if (from != s_peer || get16(seg) != s_rport || get16(seg + 2) != s_lport)
        return;
    if (tcp_sum(from, ip_addr(), seg, len) != 0) return;   /* damaged      */
    s_heard++;

    seq = get32(seg + 4);
    ack = get32(seg + 8);
    hl = (seg[12] >> 4) * 4;
    flags = seg[13];
    if (hl < 20 || hl > len) return;
    data = seg + hl;
    dlen = len - hl;

    /* A hang-up is believed only at the exact number expected.  One that
     * is merely near (inside what we would accept) gets an answer saying
     * where we are; the real other end then hangs up again at the right
     * number, and a stranger guessing cannot (RFC 5961). */
    if (flags & F_RST) {
        if (s_state == SYN_SENT) {
            if (!((flags & F_ACK) && ack == s_iss + 1)) return;
        } else if (seq != s_rcv_nxt) {
            if (!before(seq, s_rcv_nxt) && before(seq, s_rcv_nxt + window() + 1)) {
                static u32 last;
                if (ms_now() - last >= 100) { last = ms_now(); ack_now(); }
            }
            return;
        }
        s_state = CLOSED;
        s_why = "the other end hung up";
        return;
    }

    if (s_state == SYN_SENT) {
        int i;
        if ((flags & (F_SYN | F_ACK)) != (F_SYN | F_ACK) || ack != s_iss + 1)
            return;
        /* The one option worth reading: how much they take at a time. */
        for (i = 20; i + 1 < hl; ) {
            u8 kind = seg[i];
            if (kind == 0) break;
            if (kind == 1) { i++; continue; }
            if (seg[i + 1] < 2) break;
            if (kind == 2 && seg[i + 1] == 4 && i + 3 < hl) {
                s_peer_mss = get16(seg + i + 2);
                if (s_peer_mss > MSS) s_peer_mss = MSS;
                if (s_peer_mss < 64) s_peer_mss = 64;
            }
            if (kind == 4 && seg[i + 1] == 2) s_sack_ok = 1;
            i += seg[i + 1];
        }
        s_rcv_nxt = seq + 1;
        s_snd_una = ack;
        s_peer_win = get16(seg + 14);
        s_state = ESTAB;
        if (!s_tries) rtt_sample(ms_now() - s_time_at);   /* the hello, if sent once */
        s_tries = 0;
        s_cwnd = (s_peer_mss > 1095 ? 3 : 4) * s_peer_mss;   /* RFC 5681's first window */
        s_ssthresh = 65535;
        ack_now();
        return;
    }

    /* What they have received of ours. */
    if (flags & F_ACK) {
        if (before(s_snd_una, ack) && !before(s_snd_nxt, ack)) {
            int done = (int)(ack - s_snd_una);
            int data_done = done > s_tx_len ? s_tx_len : done;
            int i;
            for (i = 0; i + data_done < s_tx_len; i++) s_tx[i] = s_tx[i + data_done];
            s_tx_len -= data_done;
            s_snd_una = ack;
            if (s_timing && !before(ack, s_time_seq)) { rtt_sample(ms_now() - s_time_at); s_timing = 0; }
            if (s_recovering) {
                if (!before(ack, s_recover)) { s_recovering = 0; s_cwnd = s_ssthresh; }
                else segment(F_ACK | F_PSH, s_snd_una, s_tx, s_tx_len < (int)s_peer_mss ? s_tx_len : (int)s_peer_mss);   /* the next hole */
            } else if (s_cwnd < s_ssthresh) s_cwnd += (u32)done < s_peer_mss ? (u32)done : s_peer_mss;
            else {
                u32 grow = s_peer_mss * s_peer_mss / s_cwnd;
                s_cwnd += grow ? grow : 1;
            }
            if (s_cwnd > 65535) s_cwnd = 65535;
            s_dupacks = 0;
            s_tries = 0;
            s_rtx_at = ms_now() + s_rto;
            if (s_snd_una == s_snd_nxt && s_tx_len == 0) {
                if (s_state == FIN_WAIT1) s_state = FIN_WAIT2;
                else if (s_state == LAST_ACK) s_state = CLOSED;
            }
        } else if (ack == s_snd_una && dlen == 0 && s_snd_nxt != s_snd_una && s_tx_len > 0 &&
                   get16(seg + 14) == s_peer_win && !(flags & (F_SYN | F_FIN))) {
            /* The same acknowledgement again: something after the gap
             * came, the gap did not.  At the third, the gap is sent at
             * once rather than after the wait (fast retransmit), and the
             * window halved rather than shut (fast recovery). */
            if (++s_dupacks == 3 && !s_recovering) {
                s_ssthresh = half_flight();
                s_cwnd = s_ssthresh + 3 * s_peer_mss;
                s_recovering = 1;
                s_recover = s_snd_nxt;
                s_timing = 0;
                segment(F_ACK | F_PSH, s_snd_una, s_tx, s_tx_len < (int)s_peer_mss ? s_tx_len : (int)s_peer_mss);
            } else if (s_recovering) s_cwnd += s_peer_mss;
        }
        if (!before(ack, s_snd_una)) s_peer_win = get16(seg + 14);   /* an old one's window is old too */
    }

    /* What they have sent us, put where it belongs.  If it is the next
     * byte expected, it and any pieces held after it are ready to read;
     * if something before it went missing, it is kept, and the answer
     * says what is missing. */
    if (dlen > 0) {
        /* Worked in distances, never by comparing wrapped numbers: a
         * piece numbered half the number space away once got past both
         * clamps and was copied from two gigabytes beyond the packet. */
        u32 skip = before(seq, s_rcv_nxt) ? s_rcv_nxt - seq : 0;   /* already held */
        u32 room = rx_free(), off = seq + skip - s_rcv_nxt;
        if (skip < (u32)dlen && off < room) {
            u32 n = (u32)dlen - skip, a = s_rcv_nxt + off, b, i;
            const u8 *src = data + skip;
            if (n > room - off) n = room - off;
            b = a + n;
            for (i = 0; i < n; i++)
                s_rx[(s_rx_in + off + i) & (RX_SIZE - 1)] = src[i];
            if (a == s_rcv_nxt) {
                u32 upto = b;
                if (s_back) {            /* the first of what it missed while it waited (tcp_unpark) */
                    serial_printf("[tcp] back from waiting: %u missed, here again after %u ms\n", (u32)s_held_missed, ms_now() - s_back_at);
                    s_back = 0;
                }
                ooo_take(&upto);
                s_rx_in += upto - s_rcv_nxt;
                s_rcv_nxt = upto;
            } else
                ooo_add(a, b);
            s_last_seq = a;
        }
        ack_wanted = 1;
    }

    if ((flags & F_FIN) && seq + (u32)dlen == s_rcv_nxt) {
        s_rcv_nxt++;
        s_peer_fin = 1;
        if (s_state == ESTAB) s_state = CLOSE_WAIT;
        else if (s_state == FIN_WAIT1 || s_state == FIN_WAIT2) s_state = CLOSED;
        ack_wanted = 1;
    }

    if (ack_wanted) ack_now();
    output();
}

/* Wait a little, keeping everything else alive: the network read, the
 * timers run, the screen drawn now and then. */
static void idle(void)
{
    ip_poll();
    tick();
    main_pump(0);
}

__attribute__((optimize("Os"))) int tcp_connect(u32 to, u16 port, int wait_ms)   /* once a call: small */
{
    u32 until, r;

    if (s_state != CLOSED) tcp_close();
    if (!s_rx) s_rx = (u8 *)halloc(RX_SIZE);
    if (!s_tx) s_tx = (u8 *)halloc(TX_SIZE);

    /* Where the numbering starts and which port is ours come from the
     * random pool, so nobody out of sight can work them out. */
    {
        u8 b[6];
        rand_bytes(b, 6);
        r = (u32)b[0] | (u32)b[1] << 8 | (u32)b[2] << 16 | (u32)b[3] << 24;
        s_lport = (u16)(49152 + (((u32)b[4] | (u32)b[5] << 8) & 0x3FFF));
        while (s_lport == s_aside.lport || s_lport == s_held.lport)   /* never the set-aside one's, nor the waiting one's */
            s_lport = (u16)(49152 + ((s_lport + 1) & 0x3FFF));
    }
    s_peer = to;
    s_rport = port;
    s_iss = r;
    s_snd_una = s_iss;
    s_snd_nxt = s_snd_max = s_iss + 1;
    s_rcv_nxt = 0;
    s_back = 0;
    s_peer_win = MSS;
    s_peer_mss = 536;
    s_peer_fin = 0;
    s_rx_in = s_rx_out = 0;
    s_nooo = 0;
    s_sack_ok = 0;
    s_tx_len = 0;
    s_tries = 0;
    s_probe_at = 0;
    s_rto = 1000;                        /* RFC 6298's first guess, until measured */
    s_srtt = s_rttvar = 0;
    s_cwnd = MSS; s_ssthresh = 65535;
    s_dupacks = s_recovering = s_timing = 0;
    s_why = "";
    s_state = SYN_SENT;

    if (!ip_route(to, 2000)) {
        s_state = CLOSED;
        s_why = "nobody on the way there answered";
        return 0;
    }
    s_rtx_at = ms_now() + s_rto;
    s_time_at = ms_now();
    segment(F_SYN, s_iss, 0, 0);

    until = ms_now() + (u32)wait_ms;
    while (s_state == SYN_SENT && before(ms_now(), until) && !net_stop_asked()) idle();

    if (s_state == ESTAB) return 1;
    if (s_state == SYN_SENT) { s_why = "nobody answered"; s_state = CLOSED; }
    return 0;
}

/* Queue it all, sending as the window allows; returns how much went. */
int tcp_write(const u8 *data, int len)
{
    int done = 0;
    u32 until = ms_now() + 20000;

    while (done < len && tcp_open()) {
        int room = TX_SIZE - s_tx_len, n = len - done, i;
        if (n > room) n = room;
        for (i = 0; i < n; i++) s_tx[s_tx_len + i] = data[done + i];
        s_tx_len += n;
        done += n;
        output();
        if (done < len) {
            if (!before(ms_now(), until) || net_stop_asked()) break;
            idle();
        }
    }
    return done;
}

/* Up to max bytes.  0 when they have finished and everything is read;
 * -1 when nothing came in time; -2 when the conversation is gone. */
int tcp_read(u8 *buf, int max, int wait_ms)
{
    u32 until = ms_now() + (u32)wait_ms;

    for (;;) {
        u32 held;
        ip_poll();                       /* what came meanwhile, answered now */
        held = s_rx_in - s_rx_out;
        if (held) {
            u32 before_free = rx_free(), i;
            u32 n = held < (u32)max ? held : (u32)max;
            for (i = 0; i < n; i++) buf[i] = s_rx[(s_rx_out + i) & (RX_SIZE - 1)];
            s_rx_out += n;
            /* If our window had shut, tell them it is open again, or they
             * will sit there waiting to be told. */
            if (before_free < MSS && rx_free() >= MSS) ack_now();
            return (int)n;
        }
        if (s_peer_fin) return 0;
        if (s_state == CLOSED) return -2;
        if (!before(ms_now(), until) || net_stop_asked()) return -1;
        idle();
    }
}

__attribute__((optimize("Os"))) void tcp_close(void)
{
    u32 until = ms_now() + 3000;

    if (s_state == CLOSED || s_state == SYN_SENT) { s_state = CLOSED; return; }

    /* Whatever is still waiting to go, then our end of the goodbye --
     * unless Esc asked to stop (conn.c): then it is a hang-up, said once,
     * and nothing is waited for. */
    while (s_tx_len && tcp_open() && before(ms_now(), until) && !net_stop_asked()) idle();
    if (s_state == CLOSED) return;
    if (net_stop_asked()) { segment(F_RST | F_ACK, s_snd_nxt, 0, 0); s_state = CLOSED; return; }

    segment(F_FIN | F_ACK, s_snd_nxt, 0, 0);
    s_snd_nxt++;
    if (before(s_snd_max, s_snd_nxt)) s_snd_max = s_snd_nxt;   /* the goodbye counts as sent */
    s_state = (s_state == CLOSE_WAIT) ? LAST_ACK : FIN_WAIT1;
    s_rtx_at = ms_now() + s_rto;

    while (s_state != CLOSED && s_state != FIN_WAIT2 && before(ms_now(), until) && !net_stop_asked())
        idle();
    s_state = CLOSED;
}
