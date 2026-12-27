/* kshim.c -- what the kernel would have given its own code, for targets
 * built from src/kernel/ files (x509, tls, revoke): memory, ROOTS.DAT (the
 * file named in FUZZ_ROOTS, made by fuzz.py from its own authority) and
 * WITHDRAW.DAT (the one named in FUZZ_GONE, or none), a clock that
 * says a day after that file was made so undamaged certificates are in
 * date, and random numbers that are the same every time, so that a
 * recorded conversation can be played back. */
#include "flopos.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>

static u8 *s_file[2]; static u32 s_file_len[2];   /* ROOTS.DAT; WITHDRAW.DAT (FUZZ_GONE, if a target names one) */
static u32 s_rand = 1, s_now;

void kshim_reset(void) { s_rand = 1; s_now = 1000; }

void *halloc(usize bytes) { return calloc(1, bytes ? bytes : 1); }
void hgive_back(void *p, usize bytes) { (void)p; (void)bytes; }   /* a leak, as halloc never frees */
int fs_mount(void) { return 1; }
int fs_find(const char *name, FsFile *f)
{
    int k = name[0] == 'W';
    if (!s_file[k]) {
        const char *path = getenv(k ? "FUZZ_GONE" : "FUZZ_ROOTS");
        FILE *fp = path ? fopen(path, "rb") : 0;
        if (!fp) return 0;
        s_file[k] = malloc(400000);
        s_file_len[k] = (u32)fread(s_file[k], 1, 400000, fp);
        fclose(fp);
    }
    f->first = 2 + (u32)k; f->size = s_file_len[k];
    return 1;
}
int fs_read(const FsFile *f, u8 *buf, u32 max)
{
    u32 n = f->size < max ? f->size : max;
    memcpy(buf, s_file[f->first == 3], n);
    return (int)n;
}
int rtc_read(u8 *hour, u8 *min, u8 *sec, u16 *year, u8 *month, u8 *day)
{
    static time_t made;
    struct tm *t;
    if (!made) {
        struct stat st;
        const char *path = getenv("FUZZ_ROOTS");
        made = (path && !stat(path, &st) ? st.st_mtime : time(0)) + 86400;
    }
    t = gmtime(&made);
    *hour = (u8)t->tm_hour; *min = (u8)t->tm_min; *sec = (u8)t->tm_sec;
    *year = (u16)(t->tm_year + 1900); *month = (u8)(t->tm_mon + 1); *day = (u8)t->tm_mday;
    return 1;
}
int rtc_utc(u32 *date, u32 *tod)
{
    u8 h, mi, se, mo, da;
    u16 yr;
    rtc_read(&h, &mi, &se, &yr, &mo, &da);
    *date = (u32)yr * 10000u + (u32)mo * 100u + da;
    *tod = (u32)h * 10000u + (u32)mi * 100u + se;
    return 1;
}
u32  ms_now(void) { return s_now += 7; }
void busy_breathe(void) { }                 /* no screen here */
int busy_share(int pct) { (void)pct; return 0; }
int  net_stop_asked(void) { return 0; }
volatile u8 g_esc_hit;
void net_give_up_at(u32 at) { (void)at; }
void rand_add(u32 v) { (void)v; }
void rand_bytes(u8 *out, int n)
{
    int i;
    for (i = 0; i < n; i++) { s_rand ^= s_rand << 13; s_rand ^= s_rand >> 17; s_rand ^= s_rand << 5; out[i] = (u8)(s_rand >> 9); }
}
void serial_print(const char *s) { (void)s; }
void serial_printf(const char *fmt, ...) { (void)fmt; }
int  ui_key(void) { return -1; }
int  ip_parse(const char *s, u32 *out) { (void)s; (void)out; return 0; }
