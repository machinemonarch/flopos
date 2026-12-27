/* fstest.c -- FLOPOS's own file code (src/kernel/fs.c), built for this PC and
 * run against a floppy image in a file.
 *
 *   fstest IMAGE [--cut N] [--bad LBA,LBA,...] < commands
 *
 * A name may hold %XX for a byte (%20 a space).
 * Commands, one a line: write PATH LEN SEED, read PATH, mkdir PATH,
 * rm PATH, mv FROM TO, ls PATH, room.  Each answers one line: "ok ..." or
 * "no WHY".  --cut N stops dead after N sectors have been written, as a
 * power cut would, and leaves the image as it then is.
 * --bad: those sectors will not read (a read of a run holding one fails),
 * as a sector torn by a power cut.
 * Driven by test/fstest/fstest.py; not meant to be read by eye.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define FS_HOST
#include "../../src/kernel/fs.c"

static u8 *s_img;
static long s_len, s_cut = -1;
static const char *s_path;
static u32 s_bad[16], s_nbad;

static int bad(u32 lba, u32 n)
{
    u32 i;
    for (i = 0; i < s_nbad; i++) if (s_bad[i] >= lba && s_bad[i] - lba < n) return 1;
    return 0;
}

static void keep(void)
{
    FILE *f = fopen(s_path, "wb");
    if (!f || fwrite(s_img, 1, (size_t)s_len, f) != (size_t)s_len) { fprintf(stderr, "cannot write the image\n"); exit(2); }
    fclose(f);
}

int disk_read_run(u32 lba, u32 sectors, u8 *dst)
{
    if ((long)(lba + sectors) * 512 > s_len || bad(lba, sectors)) return 0;
    memcpy(dst, s_img + (long)lba * 512, (size_t)sectors * 512);
    return 1;
}

int disk_read_long(u32 lba, u32 sectors, u8 *dst) { return disk_read_run(lba, sectors, dst); }

int disk_read_bytes(u32 lba, u32 bytes, u8 *dst)
{
    if ((long)lba * 512 + (long)(bytes + 511) / 512 * 512 > s_len || bad(lba, (bytes + 511) / 512)) return 0;
    memcpy(dst, s_img + (long)lba * 512, (size_t)bytes);
    return 1;
}

int disk_write_run(u32 lba, u32 sectors, const u8 *src)
{
    u32 k;
    if ((long)(lba + sectors) * 512 > s_len) return 0;
    for (k = 0; k < sectors; k++) {
        if (s_cut == 0) { keep(); printf("cut\n"); exit(3); }
        if (s_cut > 0) s_cut--;
        memcpy(s_img + (long)(lba + k) * 512, src + (size_t)k * 512, 512);
    }
    return 1;
}

void *halloc(u32 bytes) { return calloc(1, bytes); }
void hgive_back(void *p, u32 bytes) { (void)bytes; free(p); }
u32 heap_used(void) { return 0; }
u32 heap_total(void) { return 1u << 30; }

int rtc_read(u8 *h, u8 *mi, u8 *se, u16 *yr, u8 *mo, u8 *da)
{
    *h = 12; *mi = 34; *se = 56; *yr = 2026; *mo = 11; *da = 12;
    return 1;
}

static void fill(u8 *p, u32 n, u32 seed)
{
    u32 x = seed, i;
    for (i = 0; i < n; i++) { x = x * 1103515245u + 12345u; p[i] = (u8)(x >> 16); }
}

static u32 sum(const u8 *p, u32 n)
{
    u32 h = 2166136261u, i;
    for (i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

static void one(const FsItem *it, void *ctx)
{
    (void)ctx;
    printf(" %s%s:%u", it->name, it->folder ? "/" : "", it->size);
}

/* %XX (two hex digits) as that byte, in place. */
static void unescape(char *s)
{
    char *o = s;
    for (; *s; s++) {
        unsigned v;
        if (s[0] == '%' && sscanf(s + 1, "%2x", &v) == 1 && s[1] && s[2] && s[1] != ' ' && s[2] != ' ') { *o++ = (char)v; s += 2; }
        else *o++ = *s;
    }
    *o = 0;
}

static char *U(char *s) { unescape(s); return s; }   /* %20 a space, %86 an å */

int main(int argc, char **argv)
{
    static u8 buf[1 << 21];
    static char line[8192], a[4096], b[4096];
    FILE *f;
    u32 n, seed;
    int r;

    if (argc < 2) return 2;
    s_path = argv[1];
    for (r = 2; r + 1 < argc; r += 2)
        if (!strcmp(argv[r], "--cut")) s_cut = atol(argv[r + 1]);
        else if (!strcmp(argv[r], "--bad")) {
            char *p = argv[r + 1];
            while (*p && s_nbad < 16) { s_bad[s_nbad++] = (u32)strtoul(p, &p, 10); if (*p == ',') p++; }
        }
    f = fopen(s_path, "rb");
    if (!f) return 2;
    fseek(f, 0, SEEK_END); s_len = ftell(f); fseek(f, 0, SEEK_SET);
    s_img = malloc((size_t)s_len);
    if (fread(s_img, 1, (size_t)s_len, f) != (size_t)s_len) return 2;
    fclose(f);

    while (fgets(line, sizeof line, stdin)) {
        a[0] = b[0] = 0;
        if (sscanf(line, "write %4095s %u %u", a, &n, &seed) == 3) {
            fill(buf, n, seed);
            r = inv_write(U(a), buf, n);
        } else if (sscanf(line, "read %4095s", a) == 1) {
            static u8 at[(1 << 21) + 32768];
            u32 k;
            int q = 0;
            r = inv_read(U(a), buf, sizeof buf);
            /* the same, a piece at a time, as a copy reads it: the last
             * file's place is remembered, never past a change */
            for (k = 0; r > 0 && k < (u32)r && q >= 0; k += 32768) q = inv_read_at(a, k, at + k, 32768);
            if (r > 0 && (q < 0 || memcmp(at, buf, (size_t)r))) { printf("no inv_read_at read other bytes\n"); continue; }
            if (r >= 0) { printf("ok %d %u\n", r, sum(buf, (u32)r)); continue; }
            r = 0;
        } else if (sscanf(line, "mkdir %4095s", a) == 1) r = inv_mkdir(U(a));
        else if (sscanf(line, "rm %4095s", a) == 1) r = inv_remove(U(a));
        else if (sscanf(line, "mv %4095s %4095s", a, b) == 2) r = inv_move(U(a), U(b));
        else if (!strncmp(line, "ls", 2)) {
            sscanf(line, "ls %4095s", a);
            printf("ok");
            r = inv_list(U(a), one, 0);
            if (r < 0) printf(" no %s", inv_why());
            printf("\n");
            continue;
        } else if (!strncmp(line, "room", 4)) { printf("ok %u\n", inv_room()); continue; }
        else { printf("no what?\n"); continue; }
        if (r) printf("ok\n"); else printf("no %s\n", inv_why());
    }
    keep();
    return 0;
}
