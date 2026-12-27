/* streamspeed.c -- browzer's stream refill (feed() in browzer.c) run on this PC.
 *
 * Built by streamspeed.py with browzer's own flags (32 bits, x87, tuned for
 * the Pentium) and nothing of the PC's C library, like mp3speed.c.
 *
 *     streamspeed [--tenths N] FILE OUT.raw
 *
 * Any format audio_detect knows.  Two channels are decoded in stereo, as
 * browzer asks on a card that plays it; each piece is then taken the way
 * feed() takes it -- at most 1152 samples a call, each side resampled to
 * 22,050 a second, 8 bits, by turns again -- and the bytes for the card
 * are written to OUT.raw.  --tenths N: stop after N tenths of a second (for
 * counting instructions, which is slow; inscount starts at refill()). */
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

void *memcpy(void *d, const void *s, unsigned n)
{
    void *to = d;
    u32 words = n >> 2, rest = n & 3;
    __asm__ __volatile__("cld; rep movsl; movl %3, %%ecx; rep movsb"
                         : "+D"(d), "+S"(s), "+c"(words) : "g"(rest) : "memory");
    return to;
}
void *memmove(void *d, const void *s, unsigned n)
{
    u8 *a = d; const u8 *b = s;
    if (a < b) while (n--) *a++ = *b++;
    else while (n--) a[n] = b[n];
    return d;
}
void *memset(void *d, int v, unsigned n) { u8 *a = d; while (n--) *a++ = (u8)v; return d; }
int memcmp(const void *x, const void *y, unsigned n)
{
    const u8 *a = x, *b = y;
    for (; n; n--, a++, b++) if (*a != *b) return *a - *b;
    return 0;
}
unsigned long __stack_chk_guard = 0x5a17c0deu;
void __stack_chk_fail(void) { sys3(SYS_EXIT, 3, 0, 0); for (;;) ; }

static u8 s_file[16u << 20];
static Decoder s_dec;
static AudioIn s_in;
static Resampler s_rs, s_rs2;
static int s_bpf = 1, s_rate = 22050;

/* One call of feed()'s loop, as browzer.c has it: bytes for the card, or
 * AUDIO_MORE / 0 at the end. */
__attribute__((noinline)) int refill(u8 *out)
{
    static s16 pcm[1152];
    int want = (int)((3400u / (u32)s_bpf - 4) * (u32)s_dec.rate / (u32)s_rate) * s_bpf, n, k;
    if (want > 1152) want = 1152;
    n = s_dec.decode(&s_dec, &s_in, pcm, want);
    if (n <= 0) return n;
    if (s_bpf == 2) {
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
    return k;
}

static int run(int argc, char **argv)
{
    static u8 out[3400];
    int fd, k, i, tenths = 0;
    u32 n = 0, want = ~0u, got = 0;
    if (argc > 2 && argv[1][0] == '-' && argv[1][2] == 't') {
        for (i = 0; argv[2][i] >= '0' && argv[2][i] <= '9'; i++) tenths = tenths * 10 + argv[2][i] - '0';
        argv += 2; argc -= 2;
    }
    if (argc < 3) return 2;
    if ((fd = sys3(SYS_OPEN, (int)argv[1], 0, 0)) < 0) return 2;
    while ((k = sys3(SYS_READ, fd, (int)(s_file + n), (int)(sizeof s_file - 64 - n))) > 0) n += (u32)k;
    if ((fd = sys3(SYS_OPEN, (int)argv[2], 01 | 0100 | 01000, 0644)) < 0) return 2;
    s_in.buf = s_file; s_in.len = n; s_in.done = 1;
    if (audio_detect(&s_in, &s_dec, "") != 1) return 1;
    s_dec.stereo = 0;
    if (s_dec.can_stereo && s_dec.channels == 2) { s_bpf = 2; s_dec.stereo = 1; }
    rs_init(&s_rs, s_dec.rate, s_rate); rs_init(&s_rs2, s_dec.rate, s_rate);
    if (tenths) want = (u32)s_rate * (u32)tenths / 10u * (u32)s_bpf;   /* bytes for the card */
    while (got < want && (k = refill(out)) > 0) {
        sys3(SYS_WRITE, fd, (int)out, k);
        got += (u32)k;
    }
    return got < want && k == AUDIO_BAD;
}

__attribute__((used)) void start(int *sp) { sys3(SYS_EXIT, run(sp[0], (char **)(sp + 1)), 0, 0); }
u8 streamspeed_stack[65536] __attribute__((aligned(4096)));
__asm__(".globl _start\n_start:\n\tmov %esp, %eax\n\tmov $streamspeed_stack+65536-16, %esp\n\tpush %eax\n\tcall start\n");
