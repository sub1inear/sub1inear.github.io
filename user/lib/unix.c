// System calls as C functions: -1 and errno on failure.
#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "abi.h"

int errno;
char **environ;
extern int __syscall(int n, ...);
extern void __sigreturn(void);
static int check(int r) {
    if (r < 0 && r > -4096) return errno = -r, -1;
    return r;
}
int open(const char *path, int flags) { return check(__syscall(SYS_open, path, flags, 0)); }
int close(int fd) { return check(__syscall(SYS_close, fd, 0, 0)); }
int read(int fd, void *p, size_t n) { return check(__syscall(SYS_read, fd, p, n)); }
int write(int fd, const void *p, size_t n) {
    size_t done = 0;
    while (done < n) {
        int k = __syscall(SYS_write, fd, (const char *)p + done, n - done);
        if (k < 0) return done ? (int)done : check(k);
        done += k;
    }
    return n;
}
long lseek(int fd, long off, int whence) { return check(__syscall(SYS_seek, fd, off, whence)); }
int stat(const char *path, struct stat *st) { return check(__syscall(SYS_stat, path, st, 0)); }
int fstat(int fd, struct stat *st) { return check(__syscall(SYS_fstat, fd, st, 0)); }
int mkdir(const char *path) { return check(__syscall(SYS_mkdir, path, 0, 0)); }
int unlink(const char *path) { return check(__syscall(SYS_unlink, path, 0, 0)); }
int remove(const char *path) { return unlink(path); }
int rename(const char *from, const char *to) { return check(__syscall(SYS_rename, from, to, 0)); }
int chdir(const char *path) { return check(__syscall(SYS_chdir, path, 0, 0)); }
int pipe(int fd[2]) { return check(__syscall(SYS_pipe, fd, 0, 0)); }
int dup(int fd) { return check(__syscall(SYS_dup, fd, 0, 0)); }
int dup_from(int fd, int lowest) { return check(__syscall(SYS_dup, fd, lowest, 0)); }
int dup2(int fd, int to) { return check(__syscall(SYS_dup2, fd, to, 0)); }
int cloexec(int fd, int on) { return check(__syscall(SYS_setcloexec, fd, on, 0)); }
int isatty(int fd) { struct stat st; return !fstat(fd, &st) && st.st_istty; }
char *getcwd(char *s, size_t n) { return check(__syscall(SYS_getcwd, s, n, 0)) < 0 ? NULL : s; }
DIR *opendir(const char *path) {
    struct stat st;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    DIR *d = fstat(fd, &st) || !st.st_isdir ? (errno = ENOTDIR, NULL) : malloc(sizeof *d);
    if (d) d->fd = fd, cloexec(fd, 1);
    else close(fd);
    return d;
}
struct dirent *readdir(DIR *d) { return check(__syscall(SYS_readdir, d->fd, &d->entry, 0)) > 0 ? &d->entry : NULL; }
int closedir(DIR *d) {
    int r = close(d->fd);
    free(d);
    return r;
}
int fork(void) { return check(__syscall(SYS_fork, 0, 0, 0)); }
int getpid(void) { return __syscall(SYS_getpid, 0, 0, 0); }
int getppid(void) { return __syscall(SYS_getppid, 0, 0, 0); }
int setpgid(int pid, int group) { return check(__syscall(SYS_setpgid, pid, group, 0)); }
int getpgid(int pid) { return check(__syscall(SYS_getpgid, pid, 0, 0)); }
int execve(const char *path, char *const argv[], char *const envp[]) { return check(__syscall(SYS_exec, path, argv, envp)); }
int execvp(const char *file, char *const argv[]) {
    if (strchr(file, '/')) return execve(file, argv, environ);
    const char *path = getenv("PATH");
    for (const char *p = path ? path : "/bin"; *p;) {
        char full[256];
        size_t n = strcspn(p, ":");
        if (n + strlen(file) + 2 <= sizeof full) {
            memcpy(full, p, n);
            full[n] = '/';
            strcpy(full + n + 1, file);
            execve(full, argv, environ);
            if (errno != ENOENT) return -1;
        }
        p += n;
        if (*p) p++;
    }
    errno = ENOENT;
    return -1;
}
int waitpid(int pid, int *status, int flags) { return check(__syscall(SYS_wait, pid, status, flags)); }
int wait(int *status) { return waitpid(-1, status, 0); }
void _exit(int status) { for (;;) __syscall(SYS_exit, status, 0, 0); }
void *sbrk(int by) { return (void *)check(__syscall(SYS_sbrk, by, 0, 0)); }
int msleep(unsigned ms) { return check(__syscall(SYS_sleep, ms, 0, 0)); }
unsigned long ticks(void) {
    unsigned long t;
    __syscall(SYS_ticks, &t, 0, 0);
    return t;
}
unsigned sleep(unsigned seconds) {
    unsigned long t = ticks();
    if (!msleep(seconds * 1000)) return 0;
    unsigned spent = (ticks() - t) / 1000;
    return spent < seconds ? seconds - spent : 0;
}
int sync(void) { return check(__syscall(SYS_sync, 0, 0, 0)); }
int kill(int pid, int sig) { return check(__syscall(SYS_kill, pid, sig, 0)); }
int raise(int sig) { return kill(getpid(), sig); }
void (*signal(int sig, void (*handler)(int)))(int) {
    int r = __syscall(SYS_signal, sig, handler, __sigreturn);
    return r == -E_INVAL ? errno = EINVAL, SIG_ERR : (void (*)(int))r;
}
int tty_size(int fd, int *rows, int *cols) {
    int v = check(__syscall(SYS_tty, fd, TTY_SIZE, 0));
    if (v < 0) return -1;
    *rows = v >> 16;
    *cols = v & 0xffff;
    return 0;
}
int tty_raw(int fd, int on) { return check(__syscall(SYS_tty, fd, TTY_RAW, on)); }
int tcsetpgrp(int fd, int group) { return check(__syscall(SYS_tty, fd, TTY_SETFG, group)); }
int tcgetpgrp(int fd) { return check(__syscall(SYS_tty, fd, TTY_GETFG, 0)); }
