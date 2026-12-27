/* inscount.c -- how many instructions a program runs, function by function
 * (for a PC where perf is shut off and there is no valgrind).
 *
 *     inscount SYMS INSNS FROM PROGRAM [ARG ...]
 *
 * SYMS: "address type name" lines, by address (nm -n).  INSNS: one line an
 * instruction of the program, "address length kind target" in hex, kind 0
 * for most, 1 for a conditional branch to target, 2 for what always goes
 * elsewhere (jumps, calls, returns, int).  FROM: the function where counting
 * starts, the first time it runs (so the tables made before are left out).
 *
 * The program is stopped only at each branch taken (the processor's branch
 * trap, PTRACE_SINGLEBLOCK), not at each instruction: from where it last
 * stopped it ran straight on to the first branch that goes where it now is,
 * or to the first that always goes somewhere, and every instruction on the
 * way is counted.  Where two branches on that road go to the same place,
 * so the stop would not say which was taken, it steps one instruction at a
 * time instead, to the first branch taken.  (A string instruction counts
 * once, whatever its count.)
 * Prints "count name" for each function that ran, and "count *" for all;
 * with INSCOUNT_ADDRS=FILE set, each instruction's count to FILE too
 * ("address count", hex and decimal), to read beside objdump -d.
 *
 * INSCOUNT_CACHE=D1,WAYS,LINE,L2,WAYS (bytes; e.g. 8192,2,32,262144,4, the
 * Pentium P54C's data cache and an L2): every instruction is stepped
 * instead, and each line of INSNS may go on with the memory it reaches:
 * "S N" (S: 1 a string copy, 2 a string store, N bytes an element; else
 * 0 0), then any number of "base index scale disp size rw" (registers 0-7
 * as eax ecx edx ebx esp ebp esi edi, 8 none; rw 1 read, 2 written, 3
 * both).  Its fetches go through an 8 KB 2-way code cache, its reads and
 * writes through the data cache as given (LRU; like the P54C's it takes
 * no line on a write that misses), and the misses of both through the L2.
 * Each function's line is then "count name code-misses reads read-misses
 * writes write-misses L2-misses", and INSCOUNT_ADDRS's lines go on with
 * the instruction's read and write misses.  An L2 of size 0: none (each
 * miss goes to memory, as on the 430CDT); INSCOUNT_LINES=FILE: each data
 * line's misses ("address reads writes"). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ptrace.h>
#include <sys/wait.h>
#include <sys/user.h>
#include <stddef.h>

#ifndef PTRACE_SINGLEBLOCK
#define PTRACE_SINGLEBLOCK 33
#endif

static unsigned long addr[65536];
static char *name[65536];
static unsigned long long hits[65536];
static int nsym;

/* the instructions, by their place from lo */
static unsigned long lo, hi;
static unsigned char *len, *kind;
static unsigned long *target;
static int *fn;                          /* each instruction's function */
static unsigned long long *each;       /* each instruction's count */
static unsigned char *amb;               /* a road from here: 1 plain, 2 two branches to one place */

/* ---- the cache mode -------------------------------------------------------- */
typedef struct { signed char base, idx; unsigned char scale, size, rw; int disp; } Mop;
static Mop *mops;
static int nmops, capmops;
static int *mfirst;                      /* each instruction's first in mops, -1 none */
static unsigned char *mcount, *sflag, *ssize;
typedef struct { int sets, ways, shift; unsigned long *tag; unsigned long long *age, clock; } Cache;
static Cache ic, dc, l2;
static unsigned long long *cs[6];        /* each function's: code misses, reads, read misses, writes, write misses, L2 misses */
static void cinit(Cache *c, long size, int ways, int line)
{
    c->ways = ways; c->sets = ways > 0 ? (int)(size / line / ways) : 0;
    for (c->shift = 0; (1 << c->shift) < line; c->shift++) ;
    c->tag = calloc((size_t)c->sets * ways, sizeof *c->tag);
    c->age = calloc((size_t)c->sets * ways, sizeof *c->age);
    for (long i = 0; i < (long)c->sets * ways; i++) c->tag[i] = ~0ul;
}
/* 1 if the line of a is in c; fill: take it in if not */
static int cacc(Cache *c, unsigned long a, int fill)
{
    unsigned long ln = a >> c->shift;
    int set = (int)(ln % (unsigned long)c->sets), w, old = 0;
    unsigned long *t = c->tag + (long)set * c->ways;
    unsigned long long *g = c->age + (long)set * c->ways;
    for (w = 0; w < c->ways; w++) if (t[w] == ln) { g[w] = ++c->clock; return 1; }
    if (!fill) return 0;
    for (w = 1; w < c->ways; w++) if (g[w] < g[old]) old = w;
    t[old] = ln; g[old] = ++c->clock;
    return 0;
}
static void l2acc(unsigned long a, int f) { if (!l2.sets || !cacc(&l2, a, 1)) cs[5][f]++; }
/* INSCOUNT_LINES=FILE: each data line's read and write misses ("line-address reads writes", hex and decimal) */
typedef struct { unsigned long ln; unsigned long long m[2]; } Lmiss;
static Lmiss *lmiss;
static const unsigned long lcap = 1ul << 20;
static unsigned long lused;
static void lnote(unsigned long x, int write)
{
    unsigned long h = (x >> dc.shift) * 2654435761ul & (lcap - 1);
    if (!lmiss) return;
    while (lmiss[h].ln != ~0ul && lmiss[h].ln != x) h = (h + 1) & (lcap - 1);
    if (lmiss[h].ln == ~0ul) { if (lused >= lcap / 2) return; lmiss[h].ln = x; lused++; }
    lmiss[h].m[write]++;
}
static unsigned long long *imiss[2];     /* each instruction's read and write misses */
/* INSCOUNT_BRANCH=FILE (cache mode): the P54C's branch target buffer, 256
 * entries in 4 ways, a two-bit history each; a branch not in it is guessed
 * not taken, and one taken goes in.  Each branch's "address runs wrong
 * buffer-hits" to FILE. */
typedef struct { unsigned long at, to; unsigned long long age; unsigned char st, ok; } Btb;
static Btb btb[64][4];
static unsigned long long bclock, *bruns, *bwrong, *bhit;
static void bguess(unsigned long b, unsigned long next)
{
    Btb *e = btb[b & 63], *w = 0;
    int taken = next != b + len[b - lo], k, wrong;
    for (k = 0; k < 4; k++) if (e[k].ok && e[k].at == b) w = &e[k];
    bruns[b - lo]++;
    if (w) {
        bhit[b - lo]++;
        wrong = taken ? (w->st < 2 || w->to != next) : w->st >= 2;
        w->st = (unsigned char)(taken ? (w->st < 3 ? w->st + 1 : 3) : (w->st ? w->st - 1 : 0));
        if (taken) w->to = next;
        w->age = ++bclock;
    } else {
        wrong = taken;
        if (taken) {
            for (w = &e[0], k = 1; k < 4; k++) if (!e[k].ok || e[k].age < w->age) w = &e[k];
            if (!w->ok) for (k = 0; k < 4; k++) if (!e[k].ok) { w = &e[k]; break; }
            w->ok = 1; w->at = b; w->to = next; w->st = 3; w->age = ++bclock;
        }
    }
    if (wrong) bwrong[b - lo]++;
}
static unsigned long cur;                /* the instruction reaching */
static void dacc(unsigned long a, int size, int write, int f)
{
    unsigned long l0 = a >> dc.shift, l1 = (a + (unsigned long)(size ? size : 1) - 1) >> dc.shift, ln;
    for (ln = l0; ln <= l1; ln++) {
        unsigned long x = ln << dc.shift;
        cs[write ? 3 : 1][f]++;
        if (!cacc(&dc, x, !write)) { cs[write ? 4 : 2][f]++; imiss[write][cur - lo]++; lnote(x, write); l2acc(x, f); }
    }
}
static void iacc(unsigned long a, int n, int f)
{
    unsigned long ln;
    for (ln = a >> ic.shift; ln <= (a + (unsigned long)n - 1) >> ic.shift; ln++)
        if (!cacc(&ic, ln << ic.shift, 1)) { cs[0][f]++; l2acc(ln << ic.shift, f); }
}
static unsigned long reg(const struct user_regs_struct *r, int i)
{
    switch (i) {
    case 0: return (unsigned)r->rax; case 1: return (unsigned)r->rcx; case 2: return (unsigned)r->rdx;
    case 3: return (unsigned)r->rbx; case 4: return (unsigned)r->rsp; case 5: return (unsigned)r->rbp;
    case 6: return (unsigned)r->rsi; case 7: return (unsigned)r->rdi;
    }
    return 0;
}
/* the instruction at ip, about to run with r: its fetch, reads and writes */
static void creach(unsigned long ip, const struct user_regs_struct *r, int f)
{
    int k;
    cur = ip;
    iacc(ip, len[ip - lo], f);
    if (sflag[ip - lo] == 1) dacc((unsigned)r->rsi, ssize[ip - lo], 0, f);
    if (sflag[ip - lo]) dacc((unsigned)r->rdi, ssize[ip - lo], 1, f);
    if (mfirst[ip - lo] < 0) return;
    for (k = 0; k < mcount[ip - lo]; k++) {
        const Mop *m = mops + mfirst[ip - lo] + k;
        unsigned long ea = (unsigned)(m->disp + (m->base < 8 ? (int)reg(r, m->base) : 0) + (m->idx < 8 ? (int)reg(r, m->idx) * m->scale : 0));
        if (m->rw & 1) dacc(ea, m->size, 0, f);
        if (m->rw & 2) dacc(ea, m->size, 1, f);
    }
}

static int road(unsigned long b)
{
    unsigned long seen[256];
    int n = 0, i;
    if (amb[b - lo]) return amb[b - lo];
    for (unsigned long a = b; a >= lo && a < hi && len[a - lo] && n < 256; a += len[a - lo]) {
        if (kind[a - lo]) {
            for (i = 0; i < n; i++) if (seen[i] == target[a - lo] && target[a - lo]) return amb[b - lo] = 2;
            seen[n++] = target[a - lo];
        }
        if (kind[a - lo] == 2) break;
    }
    return amb[b - lo] = 1;
}

static void count(unsigned long b, unsigned long long *total, unsigned long long *other)
{
    if (b >= lo && b < hi && fn[b - lo] >= 0) { hits[fn[b - lo]]++; each[b - lo]++; } else (*other)++;
    (*total)++;
}

static int find(unsigned long a)
{
    int l = 0, h = nsym - 1;
    if (!nsym || a < addr[0]) return -1;
    while (l < h) {
        int m = (l + h + 1) / 2;
        if (addr[m] <= a) l = m; else h = m - 1;
    }
    return l;
}

int main(int argc, char **argv)
{
    FILE *f;
    char line[512], nm[400], t;
    unsigned long a, b, c, from = 0;
    unsigned int l, k;
    unsigned long long total = 0, other = 0;
    pid_t pid;
    int st, i, on = 0, cache = 0;
    long prev = -1;

    if (argc < 5 || !(f = fopen(argv[1], "r"))) { fprintf(stderr, "inscount SYMS INSNS FROM PROGRAM [ARG ...]\n"); return 2; }
    while (fgets(line, sizeof line, f) && nsym < 65536)
        if (sscanf(line, "%lx %c %399s", &a, &t, nm) == 3 && (t == 't' || t == 'T')) {
            if (!strcmp(nm, argv[3])) from = a;
            addr[nsym] = a; name[nsym] = strdup(nm); nsym++;
        }
    fclose(f);
    if (!from) { fprintf(stderr, "inscount: no function %s\n", argv[3]); return 2; }
    if (!(f = fopen(argv[2], "r"))) return 2;
    lo = ~0ul; hi = 0;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "%lx %x %x %lx", &a, &l, &k, &c) == 4) { if (a < lo) lo = a; if (a + l > hi) hi = a + l; }
    len = calloc(hi - lo, 1); kind = calloc(hi - lo, 1);
    target = calloc(hi - lo, sizeof *target); fn = calloc(hi - lo, sizeof *fn); amb = calloc(hi - lo, 1); each = calloc(hi - lo, sizeof *each);
    mfirst = malloc((hi - lo) * sizeof *mfirst); mcount = calloc(hi - lo, 1); sflag = calloc(hi - lo, 1); ssize = calloc(hi - lo, 1);
    for (a = 0; a < hi - lo; a++) mfirst[a] = -1;
    rewind(f);
    while (fgets(line, sizeof line, f)) {
        int used = 0, sf = 0, sz = 0;
        if (sscanf(line, "%lx %x %x %lx%n", &a, &l, &k, &c, &used) == 4) {
            char *q = line + used;
            int b, x, sc, d, size, rw, n2;
            len[a - lo] = (unsigned char)l; kind[a - lo] = (unsigned char)k; target[a - lo] = c;
            fn[a - lo] = find(a);
            if (sscanf(q, "%d %d%n", &sf, &sz, &n2) == 2) {
                sflag[a - lo] = (unsigned char)sf; ssize[a - lo] = (unsigned char)sz; q += n2;
                while (sscanf(q, "%d %d %d %d %d %d%n", &b, &x, &sc, &d, &size, &rw, &n2) == 6) {
                    if (nmops == capmops) mops = realloc(mops, (capmops = capmops * 2 + 1024) * sizeof *mops);
                    if (mfirst[a - lo] < 0) mfirst[a - lo] = nmops;
                    mops[nmops++] = (Mop){ (signed char)b, (signed char)x, (unsigned char)sc, (unsigned char)size, (unsigned char)rw, d };
                    mcount[a - lo]++;
                    q += n2;
                }
            }
        }
    }
    fclose(f);
    if (getenv("INSCOUNT_CACHE")) {
        long d1 = 8192, dw = 2, ln = 32, s2 = 262144, w2 = 4;
        sscanf(getenv("INSCOUNT_CACHE"), "%ld,%ld,%ld,%ld,%ld", &d1, &dw, &ln, &s2, &w2);
        cinit(&ic, 8192, 2, 32); cinit(&dc, d1, (int)dw, (int)ln); cinit(&l2, s2, (int)w2, (int)ln);
        for (i = 0; i < 6; i++) cs[i] = calloc((size_t)nsym + 1, sizeof **cs);
        imiss[0] = calloc(hi - lo, sizeof **imiss); imiss[1] = calloc(hi - lo, sizeof **imiss);
        cache = 1;
        if (getenv("INSCOUNT_BRANCH")) {
            bruns = calloc(hi - lo, sizeof *bruns); bwrong = calloc(hi - lo, sizeof *bwrong); bhit = calloc(hi - lo, sizeof *bhit);
        }
        if (getenv("INSCOUNT_LINES")) {
            lmiss = malloc(lcap * sizeof *lmiss);
            for (unsigned long k = 0; k < lcap; k++) lmiss[k].ln = ~0ul;
        }
    }

    if (!(pid = fork())) {
        ptrace(PTRACE_TRACEME, 0, 0, 0);
        execv(argv[4], argv + 4);
        _exit(127);
    }
    waitpid(pid, &st, 0);
    while (cache && WIFSTOPPED(st)) {   /* every instruction, through the caches */
        struct user_regs_struct r;
        unsigned long ip;
        static unsigned long pb;         /* the instruction before, if a branch */
        ptrace(PTRACE_GETREGS, pid, 0, &r);
        ip = (unsigned long)r.rip;
        if (!on && ip == from) on = 1;
        if (on) {
            if (pb && bruns) bguess(pb, ip);
            pb = ip >= lo && ip < hi && len[ip - lo] && kind[ip - lo] ? ip : 0;
            count(ip, &total, &other);
            if (ip >= lo && ip < hi && len[ip - lo] && fn[ip - lo] >= 0) creach(ip, &r, fn[ip - lo]);
        }
        if (ptrace(PTRACE_SINGLESTEP, pid, 0, 0) < 0) break;
        waitpid(pid, &st, 0);
    }
    while (!cache && WIFSTOPPED(st)) {
        long ip = ptrace(PTRACE_PEEKUSER, pid, offsetof(struct user_regs_struct, rip), 0);
        if (!on && (unsigned long)ip == from) on = 1;
        if (on && prev >= 0) {
            /* from prev straight on to the branch that brought it to ip */
            b = (unsigned long)prev;
            for (i = 0; i < 1000000; i++) {
                if (b < lo || b >= hi || !len[b - lo]) { other++; total++; break; }
                count(b, &total, &other);
                if (kind[b - lo] == 2 || (kind[b - lo] == 1 && target[b - lo] == (unsigned long)ip)) break;
                b += len[b - lo];
            }
        }
        if (on && (unsigned long)ip >= lo && (unsigned long)ip < hi && len[ip - lo] && road((unsigned long)ip) == 2) {
            /* step by step to the first branch taken */
            unsigned long at = (unsigned long)ip;
            for (;;) {
                count(at, &total, &other);
                if (ptrace(PTRACE_SINGLESTEP, pid, 0, 0) < 0) goto out;
                waitpid(pid, &st, 0);
                if (!WIFSTOPPED(st)) goto out;
                ip = ptrace(PTRACE_PEEKUSER, pid, offsetof(struct user_regs_struct, rip), 0);
                if (at < lo || at >= hi || !len[at - lo] || (unsigned long)ip != at + len[at - lo]) break;
                at = (unsigned long)ip;
            }
            prev = -1;
            continue;                    /* ip: where the branch went, not yet counted */
        }
        prev = on ? ip : -1;
        if (ptrace(PTRACE_SINGLEBLOCK, pid, 0, 0) < 0) break;
        waitpid(pid, &st, 0);
    }
out:
    for (i = 0; i < nsym; i++) if (hits[i]) {
        if (cache) printf("%llu %s %llu %llu %llu %llu %llu %llu\n", hits[i], name[i], cs[0][i], cs[1][i], cs[2][i], cs[3][i], cs[4][i], cs[5][i]);
        else printf("%llu %s\n", hits[i], name[i]);
    }
    if (other) printf("%llu ?\n", other);
    if (getenv("INSCOUNT_ADDRS") && (f = fopen(getenv("INSCOUNT_ADDRS"), "w"))) {
        for (a = lo; a < hi; a++) if (each[a - lo]) {
            if (cache) fprintf(f, "%lx %llu %llu %llu\n", a, each[a - lo], imiss[0][a - lo], imiss[1][a - lo]);
            else fprintf(f, "%lx %llu\n", a, each[a - lo]);
        }
        fclose(f);
    }
    if (bruns && (f = fopen(getenv("INSCOUNT_BRANCH"), "w"))) {
        for (a = lo; a < hi; a++) if (bruns[a - lo]) fprintf(f, "%lx %llu %llu %llu\n", a, bruns[a - lo], bwrong[a - lo], bhit[a - lo]);
        fclose(f);
    }
    if (lmiss && (f = fopen(getenv("INSCOUNT_LINES"), "w"))) {
        for (unsigned long k = 0; k < lcap; k++) if (lmiss[k].ln != ~0ul) fprintf(f, "%lx %llu %llu\n", lmiss[k].ln, lmiss[k].m[0], lmiss[k].m[1]);
        fclose(f);
    }
    printf("%llu *\n", total);
    return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}
