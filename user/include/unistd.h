/* What this system offers beyond ANSI C. */
#ifndef _UNISTD_H
#define _UNISTD_H
#include <stddef.h>
#ifndef __noreturn
#ifdef __clang__
#define __noreturn __attribute__((noreturn))
#else
#define __noreturn
#endif
#endif
extern char **environ;
struct stat { unsigned st_ino, st_size, st_mtime, st_isdir, st_istty; };
struct dirent { unsigned d_isdir, d_size, d_mtime; char d_name[48]; };
typedef struct { int fd; struct dirent entry; } DIR;
#define O_RDONLY 1
#define O_WRONLY 2
#define O_RDWR 3
#define O_CREAT 4
#define O_TRUNC 8
#define O_APPEND 16
#define O_EXCL 32
#define WNOHANG 1
#define WUNTRACED 2
#define WIFEXITED(s) (((s) & 127) == 0)
#define WEXITSTATUS(s) ((s) >> 8 & 255)
#define WIFSTOPPED(s) (((s) & 127) == 127)
#define WSTOPSIG(s) ((s) >> 8 & 255)
#define WIFSIGNALED(s) (!WIFEXITED(s) && !WIFSTOPPED(s))
#define WTERMSIG(s) ((s) & 127)
int open(const char *path, int flags), close(int fd), read(int fd, void *p, size_t n), write(int fd, const void *p, size_t n);
long lseek(int fd, long off, int whence);
int stat(const char *path, struct stat *st), fstat(int fd, struct stat *st), mkdir(const char *path), unlink(const char *path);
int chdir(const char *path), pipe(int fd[2]), dup(int fd), dup_from(int fd, int lowest), dup2(int fd, int to), isatty(int fd);
int cloexec(int fd, int on);
char *getcwd(char *s, size_t n);
DIR *opendir(const char *path);
struct dirent *readdir(DIR *d);
int closedir(DIR *d);
int fork(void), getpid(void), getppid(void), setpgid(int pid, int group), getpgid(int pid);
int execve(const char *path, char *const argv[], char *const envp[]), execvp(const char *file, char *const argv[]);
int wait(int *status), waitpid(int pid, int *status, int flags);
__noreturn void _exit(int status);
void *sbrk(int by);
unsigned sleep(unsigned seconds);
int msleep(unsigned ms), sync(void);
unsigned long ticks(void); /* milliseconds since boot */
int tty_size(int fd, int *rows, int *cols), tty_raw(int fd, int on), tcsetpgrp(int fd, int group), tcgetpgrp(int fd);
#endif
