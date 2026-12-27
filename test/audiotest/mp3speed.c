/* mp3speed.c -- the mp3 decoder as the player builds it, run on this PC.
 *
 * Built by mp3speed.py with the player's own flags (32 bits, x87, tuned
 * for the Pentium) and nothing of the PC's C library: it starts itself,
 * reads the file and writes the samples with Linux's system calls, so the
 * decoder's instructions are counted as the laptop runs them.
 *
 *     mp3speed [--stereo] [--card [--p230]] [--tenths N] FILE OUT.raw
 *
 * Writes the 16-bit samples (in stereo, left and right by turns) to OUT.raw;
 * exit 0 if the file decoded to its end.  --tenths N: stop after N tenths
 * of a second of music (for counting instructions, which is slow).
 * --card: each piece decoded then goes the way the player hands it to the
 * card (player.c's make and put, audio.c's audio_write): copied out, put
 * through the kernel's rerate.c (built here as the kernel builds it),
 * copied into a ring as large as the kernel's, and kept in a history as
 * the player keeps it; and what rerate.c made is written to OUT.raw.
 * --p230: rerate.c as for a card at 24,000 (229 frames in, 230 out). */
#include "decode.h"

static int sys3(int n, int a, int b, int c)
{
    int r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "b"(a), "c"(b), "d"(c) : "memory");
    return r;
}
#define SYS_EXIT 1
#define SYS_READ 3
#define SYS_WRITE 4
#define SYS_OPEN 5

/* what gcc may call for copies (the player's own), and the guard the player's flags ask for */
void *memcpy(void *d, const void *s, unsigned n)
{
    void *to = d;
    u32 words = n >> 2, rest = n & 3;
    __asm__ __volatile__("cld; rep movsl; movl %3, %%ecx; rep movsb"
                         : "+D"(d), "+S"(s), "+c"(words) : "g"(rest) : "memory");
    return to;
}
void *memset(void *d, int v, unsigned n) { u8 *a = d; while (n--) *a++ = (u8)v; return d; }
unsigned long __stack_chk_guard = 0x5a17c0deu;
void __stack_chk_fail(void) { sys3(SYS_EXIT, 3, 0, 0); for (;;) ; }

static u8  s_file[16u << 20];
static s16 s_out[8192];

/* ---- the way to the card (--card) ---------------------------------------- */
#define RERATE_MAX 64                    /* flopos.h's */
void rerate_start(int channels, int places);
int  rerate_run(const s16 *in, int n, s16 *out);
static u8  s_fout[3456 * 2 + 16];        /* player.c's */
static u8  s_hist[131072];               /* its history, when no memory is lent */
static u32 s_hist_n;
static u8  s_ring[524288];               /* audio.c's queue */
static u32 s_head;
static s16 s_rout[2 * (RERATE_MAX * 481 / 480 + 2)];
static s16 s_made[2 * 8192];             /* what rerate.c made, for OUT.raw (not when counting) */
static int s_madeb, s_keep;

static inline void memcpy8(void *d, const void *s, unsigned n)   /* io.h's */
{
    __asm__ __volatile__("cld; rep movsb" : "+D"(d), "+S"(s), "+c"(n) :: "memory");
}
static void copy4(void *d, const void *s, u32 n)                 /* audio.c's */
{
    u32 w = n >> 2;
    __asm__ __volatile__("cld; rep movsl; movl %3, %%ecx; rep movsb"
                         : "+D"(d), "+S"(s), "+c"(w) : "g"(n & 3) : "memory");
}
static void ring_put(const u8 *p, int n)        /* audio.c's */
{
    int k = 0;
    while (k < n) {
        u32 m = (u32)(n - k);
        if (m > sizeof s_ring - s_head) m = sizeof s_ring - s_head;
        copy4(s_ring + s_head, p + k, m);
        k += (int)m;
        s_head = (s_head + m) % sizeof s_ring;
    }
}
static void audio_write(const u8 *p, int n, int fsz)     /* audio.c's, its rerate.c part */
{
    int k = 0;
    while (k < n) {
        int fr = (n - k) / fsz, got;
        s16 *o = sizeof s_ring - s_head >= sizeof s_rout ? (s16 *)(s_ring + s_head) : s_rout;
        if (fr > RERATE_MAX) fr = RERATE_MAX;
        got = rerate_run((const s16 *)(p + k), fr, o);
        if (o == s_rout) ring_put((const u8 *)s_rout, got * fsz);
        else s_head = (s_head + (u32)(got * fsz)) % sizeof s_ring;
        if (s_keep) memcpy8(s_made + s_madeb / 2, o, (unsigned)(got * fsz));
        s_madeb += got * fsz;
        k += fr * fsz;
    }
}
static void put(const u8 *b, u32 n, int fsz)    /* player.c's */
{
    u32 i = 0;
    while (i < n) {
        u32 at = (s_hist_n + i) & (sizeof s_hist - 1), m = n - i;
        if (m > sizeof s_hist - at) m = sizeof s_hist - at;
        memcpy(s_hist + at, b + i, m);
        i += m;
    }
    audio_write(b, (int)n, fsz);
    s_hist_n += n;
}

static int run(int argc, char **argv)
{
    AudioIn in;
    Decoder d;
    int fd, k = 0, two = 0, i, tenths = 0, card = 0, places = 481;
    u32 n = 0, want = ~0u, got = 0;
    if (argc > 1 && argv[1][0] == '-' && argv[1][2] == 's') { two = 1; argv++; argc--; }
    if (argc > 1 && argv[1][0] == '-' && argv[1][2] == 'c') { card = 1; argv++; argc--; }
    if (argc > 1 && argv[1][0] == '-' && argv[1][2] == 'p') { places = 230; argv++; argc--; }   /* --p230: the card at 24,000 */
    if (argc > 2 && argv[1][0] == '-' && argv[1][2] == 't') {
        for (i = 0; argv[2][i] >= '0' && argv[2][i] <= '9'; i++) tenths = tenths * 10 + argv[2][i] - '0';
        argv += 2; argc -= 2;
    }
    if (argc < 3) return 2;
    if ((fd = sys3(SYS_OPEN, (int)argv[1], 0, 0)) < 0) return 2;
    while ((k = sys3(SYS_READ, fd, (int)(s_file + n), (int)(sizeof s_file - 64 - n))) > 0) n += (u32)k;
    if ((fd = sys3(SYS_OPEN, (int)argv[2], 01 | 0100 | 01000, 0644)) < 0) return 2;
    for (i = 0; i < (int)sizeof in; i++) ((u8 *)&in)[i] = 0;
    for (i = 0; i < (int)sizeof d; i++) ((u8 *)&d)[i] = 0;
    in.buf = s_file; in.len = n; in.done = 1;
    if (mp3_open(&in, &d) != 1) return 1;
    d.stereo = two && d.can_stereo && d.channels == 2;
    if (tenths) want = (u32)d.rate * (u32)tenths / 10u * (d.stereo ? 2u : 1u);
    s_keep = !tenths;
    if (card) {
        /* as the player asks: what s_fout takes, 860 frames (stereo, 16 bits) */
        int fsz = d.stereo ? 4 : 2;
        rerate_start(d.stereo ? 2 : 1, places);
        /* decoded straight into s_fout (file_tend; make() does nothing more) */
        while (got < want && (k = d.decode(&d, &in, (s16 *)s_fout, (int)(want - got < 1720u ? want - got : 1720u))) > 0) {
            s_madeb = 0;
            put(s_fout, (u32)k * 2u, fsz);
            sys3(SYS_WRITE, fd, (int)s_made, s_madeb);
            got += (u32)k;
        }
        return got < want && k == AUDIO_BAD;
    }
    while (got < want && (k = d.decode(&d, &in, s_out, want - got < 8192u ? (int)(want - got) : 8192)) > 0) {
        sys3(SYS_WRITE, fd, (int)s_out, k * 2);
        got += (u32)k;
    }
    return got < want && k == AUDIO_BAD;
}

/* the stack as Linux leaves it: argc, then the arguments; run on a stack
 * like the player's box gives it (kernel player.c: 16 bytes under a page's
 * start), so its lines fall in the cache where they do on the laptop */
__attribute__((used)) void start(int *sp) { sys3(SYS_EXIT, run(sp[0], (char **)(sp + 1)), 0, 0); }
u8 mp3speed_stack[65536] __attribute__((aligned(4096)));
__asm__(".globl _start\n_start:\n\tmov %esp, %eax\n\tmov $mp3speed_stack+65536-16, %esp\n\tpush %eax\n\tcall start\n");
