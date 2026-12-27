// What programs and the kernel agree on. Included by both sides.
//
// A system call is int $0x80 with the number in eax and arguments in ebx, ecx,
// edx, esi, edi. The result comes back in eax; -4095..-1 is a negated errno.
#pragma once

enum {
    SYS_exit = 1, SYS_fork, SYS_exec, SYS_wait, SYS_getpid, SYS_getppid, SYS_kill, SYS_signal, SYS_sigreturn,
    SYS_setpgid, SYS_getpgid, SYS_sbrk, SYS_sleep, SYS_time, SYS_ticks, SYS_yield,
    SYS_open, SYS_close, SYS_read, SYS_write, SYS_seek, SYS_stat, SYS_fstat, SYS_readdir, SYS_mkdir, SYS_unlink,
    SYS_rename, SYS_chdir, SYS_getcwd, SYS_pipe, SYS_dup, SYS_dup2, SYS_setcloexec, SYS_tty, SYS_sync, SYS_control,
    SYS_socket, SYS_connect, SYS_bind, SYS_listen, SYS_accept, SYS_sendto, SYS_recvfrom, SYS_sockopt, SYS_socknames,
    SYS_COUNT
};

enum {
    E_PERM = 1, E_NOENT = 2, E_SRCH = 3, E_INTR = 4, E_IO = 5, E_2BIG = 7, E_NOEXEC = 8, E_BADF = 9, E_CHILD = 10,
    E_AGAIN = 11, E_NOMEM = 12, E_ACCES = 13, E_FAULT = 14, E_EXIST = 17, E_NODEV = 19, E_NOTDIR = 20, E_ISDIR = 21, E_INVAL = 22,
    E_MFILE = 24, E_NOTTY = 25, E_NOSPC = 28, E_SPIPE = 29, E_ROFS = 30, E_PIPE = 32, E_DOM = 33, E_RANGE = 34,
    E_NAMETOOLONG = 36, E_NOSYS = 38, E_NOTEMPTY = 39, E_ADDRINUSE = 98, E_NETDOWN = 100, E_CONNRESET = 104, E_ISCONN = 106, E_NOTCONN = 107,
    E_TIMEDOUT = 110, E_CONNREFUSED = 111
};

enum { OPEN_READ = 1, OPEN_WRITE = 2, OPEN_CREATE = 4, OPEN_TRUNC = 8, OPEN_APPEND = 16, OPEN_EXCL = 32 };

struct sys_stat { unsigned ino, size, mtime, dir, tty; };
struct sys_dirent { unsigned dir, size, mtime; char name[48]; };

enum {
    SIG_HUP = 1, SIG_INT, SIG_QUIT, SIG_ILL, SIG_ABRT = 6, SIG_FPE = 8, SIG_KILL, SIG_SEGV = 11, SIG_PIPE = 13,
    SIG_ALRM, SIG_TERM, SIG_CHLD = 17, SIG_CONT, SIG_STOP, SIG_TSTP, SIG_COUNT = 32
};

// wait: status is code << 8 for an exit, the signal for a death, and
// signal << 8 | 0x7f for a stop.
enum { WAIT_NOHANG = 1, WAIT_STOPPED = 2 };

// Network addresses are plain numbers: 10.0.0.1 is 0x0a000001.
struct sys_addr { unsigned ip, port; };
enum { SOCKET_TCP = 1, SOCKET_UDP, SOCKET_ICMP };
enum { SOCK_TIMEOUT, SOCK_FINISH }; // milliseconds to wait at most; nothing more will be sent

// time(out): out[0] is UTC in seconds since 1970, out[1] the local offset in minutes
// control(argv, reply, cap): a request to the desktop, see apps/control.c
// tty(fd, op, arg)
enum {
    TTY_SIZE,  // returns rows << 16 | columns
    TTY_RAW,   // arg 1: keys arrive one by one, unechoed; arg 0: whole lines
    TTY_SETFG, // arg: process group that owns the keyboard
    TTY_GETFG,
};

#define USER_BASE 0x40000000u
#define USER_END 0xc0000000u
#define USER_STACK (8u << 20) // grows on demand up to this
