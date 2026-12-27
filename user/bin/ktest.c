// Exercises the kernel's promises to programs. Prints "ok" or what broke.
#include "sys.h"

static int len(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void say(const char *s) { sys(write, 1, s, len(s)); }
static int failures;
static void check(int ok, const char *what) {
    if (ok) return;
    failures++;
    say("FAILED: ");
    say(what);
    say("\n");
}
static int wait_for(int pid) {
    int st = -1, r;
    while ((r = sys(wait, pid, &st, 0)) == -E_INTR) {}
    return r == pid ? st : -1;
}
#define CHILD(body) ({ int pid_ = sys(fork, 0, 0, 0); if (!pid_) { body; sys(exit, 0, 0, 0); } pid_; })

static int shared = 1;
static const int constant = 7;
static char bss[300000];
static volatile int got;
static void handler(int sig) { got = sig; }
static int recurse(int n) { volatile char pad[1000]; pad[0] = n; return n ? recurse(n - 1) + pad[0] * 0 + 1 : 0; }

int main(int argc, char **argv, char **envp) {
    int st, fd[2];
    char b[64];
    check(argc >= 1 && argv[argc] == 0 && envp[0], "argv and envp");
    if (argc > 1) return argv[1][0] - '0'; // run by exec below

    for (int i = 0; i < 300000; i += 4096) check(bss[i] == 0, "bss is zero"), bss[i] = 1;
    st = wait_for(CHILD(shared = 2; sys(exit, shared + 40, 0, 0)));
    check(st == 42 << 8 && shared == 1, "fork has its own memory");
    check(wait_for(CHILD(*(volatile int *)0 = 1)) == SIG_SEGV, "null pointer is caught");
    check(wait_for(CHILD(*(volatile int *)0x100000 = 1)) == SIG_SEGV, "kernel memory is out of reach");
    check(wait_for(CHILD(*(volatile int *)&constant = 1)) == SIG_SEGV, "constants are read-only");
    check(wait_for(CHILD(__asm__ volatile("cli"))) == SIG_SEGV, "no privileged instructions");
    check(wait_for(CHILD(__asm__ volatile("outb %%al, $0x64" ::"a"(0xfe)))) == SIG_SEGV, "no port access");
    check(wait_for(CHILD(__asm__ volatile("ud2"))) == SIG_ILL, "bad instruction");
    check(wait_for(CHILD(volatile int z = 0; z = 10 / z)) == SIG_FPE, "division by zero");
    check(sys(write, 1, 0x100000, 4) == -E_FAULT && sys(read, 0, 0x100000, 4) == -E_FAULT, "bad buffers are refused");
    check(sys(stat, 0xbffffffe, b, 0) == -E_FAULT || sys(stat, 0xbffffffe, b, 0) == -E_NOENT, "path at the edge");
    check(sys(time, &constant, 0, 0) == -E_FAULT, "the kernel respects read-only memory");
    check(recurse(4000) == 4000, "the stack grows");
    check(sys(write, 99, b, 1) == -E_BADF && sys5(9999, 0, 0, 0, 0, 0) == -E_NOSYS, "bad calls are refused");

    // a pipe carries more than it can hold, in order
    sys(pipe, fd, 0, 0);
    int pid = CHILD(sys(close, fd[0], 0, 0); for (int i = 0; i < 20000; i++) sys(write, fd[1], &i, 4));
    sys(close, fd[1], 0, 0);
    int want = 0, v, n;
    while ((n = sys(read, fd[0], &v, 4)) == 4) check(v == want, "pipe order"), want++;
    check(n == 0 && want == 20000 && wait_for(pid) == 0, "pipe delivers everything, then ends");
    sys(close, fd[0], 0, 0);
    sys(pipe, fd, 0, 0);
    sys(close, fd[0], 0, 0);
    check(wait_for(CHILD(sys(write, fd[1], "x", 1))) == SIG_PIPE, "writing to nobody");
    sys(close, fd[1], 0, 0);

    // signals
    sys(signal, SIG_TERM, handler, __sigreturn);
    double x = 1.5;
    sys(kill, sys(getpid, 0, 0, 0), SIG_TERM, 0);
    check(got == SIG_TERM && x * 2 == 3.0, "handler runs and returns");
    pid = CHILD(for (;;) {}); // never enters the kernel
    unsigned t0, t1;
    sys(ticks, &t0, 0, 0);
    sys(sleep, 50, 0, 0);
    sys(ticks, &t1, 0, 0);
    check(t1 - t0 >= 50 && t1 - t0 < 500, "a busy loop does not starve others");
    check(sys(wait, pid, &st, WAIT_NOHANG) == 0, "still running");
    sys(kill, pid, SIG_STOP, 0);
    check(sys(wait, pid, &st, WAIT_STOPPED) == pid && st == (SIG_STOP << 8 | 0x7f), "stop");
    sys(kill, pid, SIG_CONT, 0);
    sys(kill, pid, SIG_KILL, 0);
    check(wait_for(pid) == SIG_KILL, "kill");
    check(sys(wait, -1, &st, 0) == -E_CHILD, "no children left");

    // floating point survives preemption
    int kids[4];
    for (int k = 0; k < 4; k++)
        kids[k] = CHILD(double s = k; for (int i = 0; i < 300000; i++) s += 0.5; sys(exit, s != k + 150000.0, 0, 0));
    for (int k = 0; k < 4; k++) check(wait_for(kids[k]) == 0, "floating point state is private");

    // files
    sys(unlink, "/tmp/k", 0, 0);
    int f = sys(open, "/tmp/k", OPEN_READ | OPEN_WRITE | OPEN_CREATE, 0);
    check(f >= 0 && sys(write, f, "hello world", 11) == 11 && sys(seek, f, 6, 0) == 6, "write and seek");
    check(sys(read, f, b, 64) == 5 && b[0] == 'w', "read back");
    check(sys(unlink, "/tmp/k", 0, 0) == 0 && sys(seek, f, 0, 0) == 0 && sys(read, f, b, 5) == 5, "an open file outlives its name");
    sys(close, f, 0, 0);
    check(sys(open, "/tmp/k", OPEN_READ, 0) == -E_NOENT, "gone");

    // exec, and that nothing leaks when done a lot
    char *args[] = {"ktest", "5", 0};
    st = wait_for(CHILD(sys(exec, "/bin/ktest", args, envp)));
    check(st == 5 << 8, "exec");
    for (int i = 0; i < 200; i++) check(wait_for(CHILD(bss[i * 1000] = 2)) == 0, "fork again");
    if (!failures) say("ok\n");
    return failures != 0;
}
