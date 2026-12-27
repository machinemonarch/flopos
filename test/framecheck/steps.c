/* steps.c -- run a program one instruction at a time and count them, by
 * the phase it marks with int3 (the number in eax; see count.c).
 *
 *     steps PROGRAM FRAMES   ->  "background N  letters N  card N" per frame */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ptrace.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    unsigned long long n[10] = { 0 };
    int phase = 0, st, frames;
    pid_t pid;
    if (argc < 3) return 2;
    frames = atoi(argv[2]);
    pid = fork();
    if (!pid) { ptrace(PTRACE_TRACEME, 0, 0, 0); execl(argv[1], argv[1], (char *)0); _exit(127); }
    waitpid(pid, &st, 0);
    for (;;) {
        /* Not counting: on at full speed to the next mark. */
        if (ptrace(phase ? PTRACE_SINGLESTEP : PTRACE_CONT, pid, 0, 0) < 0) break;
        if (waitpid(pid, &st, 0) < 0 || WIFEXITED(st) || WIFSIGNALED(st)) break;
        if (phase) n[phase]++;
        if (WIFSTOPPED(st) && WSTOPSIG(st) == SIGTRAP) {
            siginfo_t si;
            ptrace(PTRACE_GETSIGINFO, pid, 0, &si);
            if (si.si_code == SI_KERNEL) {               /* int3: a new phase */
                struct user_regs_struct r;
                ptrace(PTRACE_GETREGS, pid, 0, &r);
                phase = (int)(r.rax & 0xFF);
                if (phase == 9) break;
                if (phase > 9) phase = 0;
            }
        } else if (WIFSTOPPED(st)) { fprintf(stderr, "signal %d\n", WSTOPSIG(st)); kill(pid, SIGKILL); return 1; }
    }
    printf("background %llu  letters %llu  card %llu\n", n[1] / frames, n[2] / frames, n[3] / frames);
    return 0;
}
