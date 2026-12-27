// Processes: programs in ring 3, each with its own address space. A process
// is a task that spends its time in user mode. It enters the kernel through
// system calls and faults, and is preempted by the timer.
#include "os.h"

#define SEL_CODE 0x1b
#define SEL_DATA 0x23
#define FLAGS_USER 0xcd5u // what a program may choose in eflags
#define ARG_MAX (64 << 10)
#define BIT(s) (1u << (s))

static struct proc *procs;
static u8 fpu_clean[108];

static inline void fpu_save(void *p) { __asm__ volatile("fnsave (%0); frstor (%0)" ::"r"(p) : "memory"); }
static inline void fpu_load(const void *p) { __asm__ volatile("frstor (%0)" ::"r"(p) : "memory"); }

void proc_init(void) {
    __asm__ volatile("fninit");
    fpu_save(fpu_clean);
}
struct proc *proc_next(struct proc *p) { return p ? p->next : procs; }
static struct proc *find(int pid) {
    struct proc *p = procs;
    while (p && p->pid != pid) p = p->next;
    return p;
}
static void link_proc(struct proc *p) {
    struct proc **at = &procs;
    while (*at) at = &(*at)->next;
    *at = p;
}
static void discard(struct proc *p) {
    struct proc **at = &procs;
    while (*at != p) at = &(*at)->next;
    *at = p->next;
    kfree(p);
}

// ---- memory a program hands us ---------------------------------------------------
// Brings in the page at a, if the program has any business there.
bool proc_fault(struct proc *p, u32 a, bool write) {
    bool add = (a >= p->base && a < p->brk) || (a >= USER_END - USER_STACK && a < USER_END);
    return vm_touch(p->pd, a, write, add);
}
static bool user_ok(u32 a, u32 n, bool write) {
    if (!n) return true;
    if (a < USER_BASE || a >= USER_END || n > USER_END - a) return false;
    for (u32 page = a & ~4095u; page < a + n; page += 4096)
        if (!proc_fault(current->proc, page < a ? a : page, write)) return false;
    return true;
}
static int user_strlen(u32 a, int max) { // -1 if it does not end in time
    for (int n = 0; n < max; n++, a++) {
        if ((!n || !(a & 4095)) && !user_ok(a, 1, false)) return -1;
        if (!*(const char *)a) return n;
    }
    return -1;
}

// ---- starting programs -------------------------------------------------------------
struct args { char *buf; u32 len; int argc, envc; };
static bool arg_add(struct args *a, const char *s) {
    u32 n = strlen(s) + 1;
    if (a->len + n > ARG_MAX) return false;
    memcpy(a->buf + a->len, s, n);
    a->len += n;
    return true;
}
static int args_from_user(struct args *a, u32 list, int *count) {
    for (;; list += 4, ++*count) {
        if (!user_ok(list, 4, false)) return -E_FAULT;
        u32 s = *(u32 *)list;
        if (!s) return 0;
        if (user_strlen(s, ARG_MAX) < 0) return -E_FAULT;
        if (*count >= 4096 || !arg_add(a, (const char *)s)) return -E_2BIG;
    }
}

struct elf { u32 magic; u8 class, data, pad[10]; u16 type, machine; u32 version, entry, phoff, shoff, flags; u16 ehsize, phentsize, phnum; };
struct segment { u32 type, offset, vaddr, paddr, filesz, memsz, flags, align; };

// Builds the address space for a program. 0 or an error.
static int load_elf(struct node *n, u32 *pd, u32 *entry, u32 *base, u32 *brk) {
    const struct elf *e = (const void *)n->data;
    if (n->size < sizeof *e || e->magic != 0x464c457f || e->class != 1 || e->type != 2 || e->machine != 3 ||
        e->phentsize != sizeof(struct segment) || e->phoff > n->size || (n->size - e->phoff) / sizeof(struct segment) < e->phnum)
        return -E_NOEXEC;
    *base = USER_END;
    *brk = 0;
    for (int pass = 0; pass < 2; pass++) // contents first, then make code read-only
        for (int i = 0; i < e->phnum; i++) {
            struct segment s;
            memcpy(&s, n->data + e->phoff + i * sizeof s, sizeof s);
            if (s.type != 1 || !s.memsz) continue;
            u32 limit = USER_END - USER_STACK - 0x100000;
            if (s.vaddr < USER_BASE || s.vaddr >= limit || s.memsz > limit - s.vaddr || s.filesz > s.memsz ||
                s.offset > n->size || s.filesz > n->size - s.offset) return -E_NOEXEC;
            if (pass) {
                if (!(s.flags & 2)) vm_protect(pd, s.vaddr, s.vaddr + s.memsz);
                continue;
            }
            if (!vm_store(pd, s.vaddr, n->data + s.offset, s.filesz)) return -E_NOMEM;
            *base = MIN(*base, s.vaddr);
            *brk = MAX(*brk, (s.vaddr + s.memsz + 4095) & ~4095u);
        }
    *entry = e->entry;
    return *brk ? 0 : -E_NOEXEC;
}
// Stack of a new program, from the top: strings, envp[], argv[], argc argv envp.
static u32 build_stack(u32 *pd, struct args *a) {
    int n = a->argc + a->envc + 2;
    u32 strings = (USER_END - a->len) & ~15u, sp = strings - n * 4, *list = kmalloc(n * 4), at = 0;
    for (int i = 0; i < n; i++) {
        if (i == a->argc || i == n - 1) continue; // stays NULL
        list[i] = strings + at;
        at += strlen(a->buf + at) + 1;
    }
    u32 head[3] = {a->argc, sp, sp + (a->argc + 1) * 4};
    bool ok = vm_store(pd, strings, a->buf, a->len) && vm_store(pd, sp, list, n * 4) &&
              vm_store(pd, (sp - 12) & ~15u, head, sizeof head);
    kfree(list);
    return ok ? (sp - 12) & ~15u : 0;
}
// Replaces what p runs. On an error p is as it was.
static int exec_image(struct proc *p, struct regs *r, struct node *n, struct args *a) {
    if (!fs_load(n)) return -E_IO;
    for (int depth = 0; n->size > 2 && !n->dir && n->data[0] == '#' && n->data[1] == '!'; depth++) { // script
        char line[128], path[256], *arg;
        int k = 0;
        for (u32 i = 2; i < n->size && n->data[i] != '\n' && k < (int)sizeof line - 1; i++)
            if (k || n->data[i] != ' ') line[k++] = n->data[i];
        while (k && (line[k - 1] == ' ' || line[k - 1] == '\r')) k--;
        line[k] = 0;
        if ((arg = strchr(line, ' '))) *arg++ = 0;
        fs_path(n, path, sizeof path);
        struct args b = {.buf = kmalloc(ARG_MAX), .argc = a->argc + 1 + !!arg, .envc = a->envc};
        u32 skip = a->argc ? strlen(a->buf) + 1 : 0; // argv[0] gives way to the script's path
        if (!a->argc) b.argc++;
        bool ok = arg_add(&b, line) && (!arg || arg_add(&b, arg)) && arg_add(&b, path) && b.len + a->len - skip <= ARG_MAX;
        if (ok) {
            memcpy(b.buf + b.len, a->buf + skip, a->len - skip);
            b.len += a->len - skip;
        }
        kfree(a->buf);
        *a = b;
        n = fs_find(NULL, line);
        if (!ok) return -E_2BIG;
        if (!n || depth > 3) return -E_NOENT;
        if (!fs_load(n)) return -E_IO;
    }
    if (n->dir) return -E_ACCES;
    u32 *pd = vm_new(), entry, base, brk;
    if (!pd) return -E_NOMEM;
    int err = load_elf(n, pd, &entry, &base, &brk);
    u32 sp = err ? 0 : build_stack(pd, a);
    if (!sp) {
        vm_free(pd);
        return err ? err : -E_NOMEM;
    }
    vm_free(p->pd);
    p->pd = pd;
    p->base = base;
    p->brk0 = p->brk = brk;
    p->blocked = 0;
    for (int i = 0; i < SIG_COUNT; i++)
        if (p->handler[i] != 1) p->handler[i] = 0;
    strlcpy(p->name, n->name, sizeof p->name);
    memcpy(p->fpu, fpu_clean, sizeof p->fpu);
    *r = (struct regs){.es = SEL_DATA, .ds = SEL_DATA, .eip = entry, .cs = SEL_CODE, .eflags = 0x202, .uesp = sp, .uss = SEL_DATA};
    return 0;
}
// Starts a program from inside the kernel, which must then call proc_wait.
struct proc *proc_spawn(struct node *n, int argc, char **argv, struct node *cwd, struct term *tty, struct file *fds[3], int *err) {
    static const char *const env[] = {("HOME=" HOME), "PATH=/bin", "USER=sub1inear", "TERM=ansi", "SHELL=/bin/sh"};
    struct args a = {.buf = kmalloc(ARG_MAX)};
    struct proc *p = kmalloc(sizeof *p);
    struct regs r;
    bool ok = true;
    for (; a.argc < argc; a.argc++) ok &= arg_add(&a, argv[a.argc]);
    for (; a.envc < LEN(env); a.envc++) ok &= arg_add(&a, env[a.envc]);
    *err = ok ? exec_image(p, &r, n, &a) : -E_2BIG;
    kfree(a.buf);
    if (*err) {
        kfree(p);
        return NULL;
    }
    p->ppid = -1;
    p->cwd = fs_ref(cwd);
    p->tty = term_ref(tty);
    for (int i = 0; i < 3; i++) p->fd[i] = file_ref(fds[i]);
    p->task = task_spawn_user(p->name, &r, p);
    p->pid = p->pgid = p->task->pid;
    link_proc(p);
    return p;
}
int proc_wait(struct proc *p) {
    while (!p->zombie) {
        current->chan = p;
        task_block();
    }
    current->chan = NULL;
    int status = p->status;
    discard(p);
    return status;
}

// ---- the end ---------------------------------------------------------------------------
static void proc_exit(int status) {
    struct proc *p = current->proc;
    for (int i = 0; i < NFILES; i++) file_close(p->fd[i]), p->fd[i] = NULL;
    fs_unref(p->cwd);
    if (p->tty && p->tty->leader == p->pid && p->tty->win) p->tty->win->closing = true;
    term_unref(p->tty);
    p->tty = NULL;
    vm_use(NULL);
    vm_free(p->pd);
    p->pd = NULL;
    for (struct proc *c = procs, *next; c; c = next) { // orphans clean up after themselves
        next = c->next;
        if (c->ppid != p->pid) continue;
        c->ppid = 0;
        if (c->zombie) discard(c);
        else if (c->stopped) proc_signal(c, SIG_HUP), proc_signal(c, SIG_CONT);
    }
    p->status = status;
    p->zombie = true;
    p->task = NULL;
    current->proc = NULL;
    struct proc *parent = find(p->ppid);
    wakeup(p);
    if (parent) {
        proc_signal(parent, SIG_CHLD);
        wakeup(parent);
    } else if (p->ppid != -1)
        discard(p);
    task_exit();
}

// ---- signals -----------------------------------------------------------------------------
static bool ignored(struct proc *p, int sig) {
    if (sig == SIG_KILL || sig == SIG_STOP) return false;
    return p->handler[sig] == 1 || (!p->handler[sig] && (sig == SIG_CHLD || sig == SIG_CONT));
}
static bool pending(struct proc *p) { return p->pending & (~p->blocked | BIT(SIG_KILL) | BIT(SIG_STOP)); }
void proc_signal(struct proc *p, int sig) {
    if (p->zombie || sig <= 0 || sig >= SIG_COUNT) return;
    if (sig == SIG_CONT || sig == SIG_KILL) {
        p->pending &= ~(BIT(SIG_STOP) | BIT(SIG_TSTP));
        p->stopped = p->stop_seen = false;
        task_wake(p->task);
    }
    if (ignored(p, sig)) return;
    p->pending |= BIT(sig);
    if (!p->stopped && pending(p)) task_wake(p->task);
}
int proc_signal_group(int pgid, int sig) {
    int n = 0;
    for (struct proc *p = procs; p; p = p->next)
        if (p->pgid == pgid && !p->zombie) proc_signal(p, sig), n++;
    return n;
}
// The terminal is gone. Whoever still belongs to it hears about it.
void proc_hangup(struct term *t) {
    for (struct proc *p = procs; p; p = p->next) {
        if (p->tty != t) continue;
        if (p->ppid == -1) p->ppid = 0;
        proc_signal(p, SIG_HUP);
        proc_signal(p, SIG_CONT);
    }
}
// Sleeps until wakeup(chan). False if a signal wants attention instead.
bool wait_on(void *chan) {
    struct proc *p = current->proc;
    if (p && pending(p)) return false;
    current->chan = chan;
    task_block();
    current->chan = NULL;
    return !p || !pending(p);
}

struct sigframe { u32 ret, sig; struct regs regs; u32 blocked; u8 fpu[108]; };
// Runs before every return to user mode.
static void deliver(struct regs *r, bool restart, u32 call) {
    struct proc *p = current->proc;
    while (pending(p)) {
        u32 set = p->pending & (~p->blocked | BIT(SIG_KILL) | BIT(SIG_STOP));
        int sig = set & BIT(SIG_KILL) ? SIG_KILL : __builtin_ctz(set);
        p->pending &= ~BIT(sig);
        if (ignored(p, sig)) continue;
        if (sig == SIG_STOP || (sig == SIG_TSTP && !p->handler[sig])) {
            p->stopped = true;
            p->stop_seen = false;
            p->status = sig << 8 | 0x7f;
            struct proc *parent = find(p->ppid);
            if (parent) proc_signal(parent, SIG_CHLD), wakeup(parent);
            else if (p->ppid == -1 && !p->pausable) p->stopped = false; // nobody could ever continue it
            while (p->stopped) task_block();
            continue;
        }
        if (!p->handler[sig]) proc_exit(sig);
        if (restart) r->eax = -E_INTR, restart = false;
        struct sigframe f = {.ret = p->restorer, .sig = sig, .regs = *r, .blocked = p->blocked};
        fpu_save(f.fpu);
        u32 sp = ((r->uesp - sizeof f) & ~15u) - 4;
        if (sp > r->uesp || !user_ok(sp, sizeof f, true)) proc_exit(SIG_SEGV);
        memcpy((void *)sp, &f, sizeof f);
        p->blocked |= BIT(sig);
        r->uesp = sp;
        r->eip = p->handler[sig];
        r->eflags &= ~0x400u;
    }
    if (restart) r->eip -= 2, r->eax = call; // nothing came of it: do the call again
}
static int sigreturn(struct regs *r) { // the handler's return took f.ret off the stack
    struct sigframe f;
    if (!user_ok(r->uesp - 4, sizeof f, false)) proc_exit(SIG_SEGV);
    memcpy(&f, (void *)(r->uesp - 4), sizeof f);
    f.regs.cs = SEL_CODE;
    f.regs.ds = f.regs.es = f.regs.uss = SEL_DATA;
    f.regs.eflags = (f.regs.eflags & FLAGS_USER) | 0x202;
    current->proc->blocked = f.blocked;
    fpu_load(f.fpu);
    *r = f.regs;
    return r->eax;
}

// ---- system calls ----------------------------------------------------------------------------
static int sys_fork(struct regs *r) {
    struct proc *p = current->proc, *c = kmalloc(sizeof *c);
    *c = *p;
    c->next = NULL;
    c->pd = vm_fork(p->pd);
    if (!c->pd) {
        kfree(c);
        return -E_NOMEM;
    }
    c->ppid = p->pid;
    c->pending = 0;
    fs_ref(c->cwd);
    term_ref(c->tty);
    for (int i = 0; i < NFILES; i++)
        if (c->fd[i]) file_ref(c->fd[i]);
    fpu_save(c->fpu);
    struct regs copy = *r;
    copy.eax = 0;
    c->task = task_spawn_user(c->name, &copy, c);
    c->pid = c->task->pid;
    link_proc(c);
    return c->pid;
}
static int sys_exec(struct regs *r, u32 path, u32 argv, u32 envp) {
    struct proc *p = current->proc;
    int len = user_strlen(path, 256);
    if (len <= 0) return len ? -E_FAULT : -E_NOENT;
    struct node *n = fs_find(p->cwd, (const char *)path);
    if (!n) return -E_NOENT;
    struct args a = {.buf = kmalloc(ARG_MAX)};
    int err = args_from_user(&a, argv, &a.argc);
    if (!err) err = args_from_user(&a, envp, &a.envc);
    if (!err) err = exec_image(p, r, n, &a);
    kfree(a.buf);
    if (err) return err;
    vm_use(p->pd);
    fpu_load(p->fpu);
    strlcpy(current->name, p->name, sizeof current->name);
    for (int i = 0; i < NFILES; i++)
        if (p->cloexec & BIT(i)) file_close(p->fd[i]), p->fd[i] = NULL;
    p->cloexec = 0;
    return 0;
}
static int sys_wait(int pid, u32 status, int flags) {
    struct proc *p = current->proc;
    if (status && !user_ok(status, 4, true)) return -E_FAULT;
    for (;;) {
        bool any = false;
        for (struct proc *c = procs; c; c = c->next) {
            if (c->ppid != p->pid || (pid > 0 && c->pid != pid) || (pid == 0 && c->pgid != p->pgid) ||
                (pid < -1 && c->pgid != -pid)) continue;
            any = true;
            bool stop = c->stopped && !c->stop_seen && (flags & WAIT_STOPPED);
            if (!c->zombie && !stop) continue;
            int id = c->pid;
            if (status) *(int *)status = c->status;
            if (c->zombie) discard(c);
            else c->stop_seen = true;
            return id;
        }
        if (!any) return -E_CHILD;
        if (flags & WAIT_NOHANG) return 0;
        if (!wait_on(p)) return -E_RESTART;
    }
}
static int sys_kill(int pid, int sig) {
    if (sig < 0 || sig >= SIG_COUNT) return -E_INVAL;
    int hits = 0;
    for (struct proc *p = procs; p; p = p->next) {
        if (p->zombie || !(pid > 0 ? p->pid == pid : pid == 0 ? p->pgid == current->proc->pgid
                           : pid == -1 ? p != current->proc : p->pgid == -pid)) continue;
        proc_signal(p, sig);
        hits++;
    }
    for (int i = 0; i < nwins && !hits; i++) // windows have numbers of their own
        if (wins[i]->pid == pid) wins[i]->closing = true, hits++;
    return hits ? 0 : -E_SRCH;
}
static int sys_sbrk(int by) {
    struct proc *p = current->proc;
    u32 old = p->brk, limit = USER_END - USER_STACK - 0x100000;
    if (by >= 0 ? (u32)by > limit - old : (u32)-by > old - p->brk0) return -E_NOMEM;
    if (by > 0 && (u32)by > vm_available()) return -E_NOMEM;
    p->brk = old + by;
    if (by < 0) vm_unmap(p->pd, (p->brk + 4095) & ~4095u, old);
    return old;
}
static int sys_control(u32 argv, u32 reply, u32 cap) {
    struct args a = {.buf = kmalloc(ARG_MAX)};
    int r = args_from_user(&a, argv, &a.argc);
    if (!r && (a.argc > 32 || !user_ok(reply, cap, true) || !cap)) r = -E_INVAL;
    if (!r) {
        char *v[33] = {0}, *p = a.buf;
        for (int i = 0; i < a.argc; i++, p += strlen(p) + 1) v[i] = p;
        r = control(current->proc->cwd, a.argc, v, (char *)reply, MIN(cap, 1u << 20));
        if (r < 0) r = -E_NOSYS;
    }
    kfree(a.buf);
    return r;
}
static int fd_new(struct file *f, int from) {
    struct proc *p = current->proc;
    for (int i = from; i < NFILES; i++)
        if (!p->fd[i]) {
            p->fd[i] = f;
            p->cloexec &= ~BIT(i);
            return i;
        }
    file_close(f);
    return -E_MFILE;
}
static int sys_open(const char *path, int flags) {
    struct proc *p = current->proc;
    if (!strcmp(path, "/dev/tty")) return p->tty ? fd_new(file_tty(p->tty), 0) : -E_NOENT;
    struct node *n = fs_find(p->cwd, path);
    if (n && n->gen && !strcmp(n->name, "audio")) return !audio_present ? -E_NODEV : flags & OPEN_READ ? -E_INVAL : fd_new(file_audio(p->pid), 0);
    if (n && (flags & OPEN_CREATE) && (flags & OPEN_EXCL)) return -E_EXIST;
    if (!n && (flags & OPEN_CREATE)) n = fs_create(p->cwd, path, false);
    if (!n) return -E_NOENT;
    if (n->dir && (flags & OPEN_WRITE)) return -E_ISDIR;
    if (n->gen && !n->null && (flags & OPEN_WRITE)) return -E_ROFS;
    if ((flags & OPEN_TRUNC) && (flags & OPEN_WRITE)) fs_write(n, "", 0, false);
    return fd_new(file_node(n, flags), 0);
}
static void fill_stat(struct sys_stat *st, struct node *n) {
    *st = (struct sys_stat){.ino = (u32)n, .size = n->dir ? (u32)n->nkids : n->size, .mtime = n->mtime, .dir = n->dir};
}
static int sys_unlink(struct node *n) {
    if (!n) return -E_NOENT;
    if (n == fs_root || n->gen) return -E_PERM;
    if (n->nkids) return -E_NOTEMPTY;
    fs_remove(n);
    return 0;
}
static int sys_rename(const char *from, const char *to) {
    struct node *cwd = current->proc->cwd, *n = fs_find(cwd, from), *old = fs_find(cwd, to);
    if (!n) return -E_NOENT;
    if (n == old) return 0;
    if (n == fs_root || n->gen) return -E_PERM;
    int cut = strlen(to);
    while (cut && to[cut - 1] == '/') cut--;
    int end = cut;
    while (cut && to[cut - 1] != '/') cut--;
    char dir[256], name[48];
    if (end - cut >= (int)sizeof name || cut >= (int)sizeof dir) return -E_NAMETOOLONG;
    strlcpy(dir, to, cut + 1);
    strlcpy(name, to + cut, end - cut + 1);
    if (!*name || !strcmp(name, ".") || !strcmp(name, "..")) return -E_INVAL;
    struct node *d = cut ? fs_find(cwd, dir) : cwd;
    if (!d || !d->dir) return -E_NOENT;
    for (struct node *q = d; q; q = q->parent)
        if (q == n) return -E_INVAL; // into itself
    if (old) {
        if (old->dir != n->dir) return old->dir ? -E_ISDIR : -E_NOTDIR;
        int err = sys_unlink(old);
        if (err) return err;
    }
    return fs_move(n, d, name) ? 0 : -E_INVAL;
}
static int sys_tty(struct file *f, int op, int arg) {
    if (f->type != F_TTY) return -E_NOTTY;
    struct term *t = f->term;
    if (!t->win) return -E_IO;
    switch (op) {
    case TTY_SIZE: return t->rows << 16 | t->cols;
    case TTY_RAW: t->raw = arg; return 0;
    case TTY_SETFG: t->fgpg = arg; wakeup(t); return 0;
    case TTY_GETFG: return t->fgpg;
    }
    return -E_INVAL;
}

static int syscall(struct regs *r) {
    struct proc *p = current->proc;
    u32 a = r->ebx, b = r->ecx, c = r->edx;
    struct file *f = NULL;
    struct node *n = NULL;
#define PATH(x) do { int len_ = user_strlen(x, 256); if (len_ <= 0) return len_ ? -E_FAULT : -E_NOENT; } while (0)
    switch (r->eax) { // calls whose first argument is a descriptor or a path
    case SYS_close: case SYS_read: case SYS_write: case SYS_seek: case SYS_fstat: case SYS_readdir: case SYS_dup:
    case SYS_dup2: case SYS_setcloexec: case SYS_tty:
    case SYS_connect: case SYS_bind: case SYS_listen: case SYS_accept: case SYS_sendto: case SYS_recvfrom: case SYS_sockopt: case SYS_socknames:
        if (a >= NFILES || !(f = p->fd[a])) return -E_BADF;
        if (r->eax >= SYS_connect && f->type != F_SOCK) return -E_INVAL;
        break;
    case SYS_open: case SYS_stat: case SYS_mkdir: case SYS_unlink: case SYS_rename: case SYS_chdir:
        PATH(a);
        n = fs_find(p->cwd, (const char *)a);
    }
    switch (r->eax) {
    case SYS_exit: proc_exit((a & 255) << 8); break;
    case SYS_fork: return sys_fork(r);
    case SYS_exec: return sys_exec(r, a, b, c);
    case SYS_wait: return sys_wait(a, b, c);
    case SYS_getpid: return p->pid;
    case SYS_getppid: return MAX(p->ppid, 0);
    case SYS_kill: return sys_kill(a, b);
    case SYS_signal: {
        if (!a || a >= SIG_COUNT || a == SIG_KILL || a == SIG_STOP) return -E_INVAL;
        int old = p->handler[a];
        p->handler[a] = b;
        p->restorer = c;
        return old;
    }
    case SYS_sigreturn: return sigreturn(r);
    case SYS_setpgid: {
        struct proc *q = a ? find(a) : p;
        if (!q || (q != p && q->ppid != p->pid)) return -E_SRCH;
        q->pgid = b ? (int)b : q->pid;
        return 0;
    }
    case SYS_getpgid: {
        struct proc *q = a ? find(a) : p;
        return q ? q->pgid : -E_SRCH;
    }
    case SYS_sbrk: return sys_sbrk(a);
    case SYS_sleep:
        if (pending(p)) return -E_INTR;
        sleep_ms(MIN(a, 0x7fffffffu));
        return pending(p) ? -E_INTR : 0;
    case SYS_time:
        if (!user_ok(a, 8, true)) return -E_FAULT;
        ((u32 *)a)[0] = now_epoch() - tz_minutes * 60;
        ((int *)a)[1] = tz_minutes;
        return 0;
    case SYS_ticks:
        if (!user_ok(a, 4, true)) return -E_FAULT;
        *(u32 *)a = ticks_ms;
        return 0;
    case SYS_yield: yield(); return 0;
    case SYS_open: return sys_open((const char *)a, b);
    case SYS_close:
        p->fd[a] = NULL;
        file_close(f);
        return 0;
    case SYS_read:
        c = MIN(c, 1u << 20);
        return user_ok(b, c, true) ? file_read(f, (void *)b, c) : -E_FAULT;
    case SYS_write:
        c = MIN(c, 1u << 20);
        return user_ok(b, c, false) ? file_write(f, (const void *)b, c) : -E_FAULT;
    case SYS_seek: return file_seek(f, b, c);
    case SYS_stat: case SYS_fstat: {
        if (!user_ok(b, sizeof(struct sys_stat), true)) return -E_FAULT;
        struct sys_stat *st = (void *)b;
        if (f) n = f->type == F_NODE ? f->node : NULL;
        else if (!n) return -E_NOENT;
        if (n) fill_stat(st, n);
        else *st = (struct sys_stat){.ino = (u32)f, .tty = f->type == F_TTY};
        return 0;
    }
    case SYS_readdir: {
        if (f->type != F_NODE || !f->node->dir) return -E_NOTDIR;
        if (!user_ok(b, sizeof(struct sys_dirent), true)) return -E_FAULT;
        if (f->off >= (u32)f->node->nkids) return 0;
        n = f->node->kids[f->off++];
        struct sys_dirent *d = (void *)b;
        *d = (struct sys_dirent){.dir = n->dir, .size = n->size, .mtime = n->mtime};
        strlcpy(d->name, n->name, sizeof d->name);
        return 1;
    }
    case SYS_mkdir: return n ? -E_EXIST : fs_create(p->cwd, (const char *)a, true) ? 0 : -E_NOENT;
    case SYS_unlink: return sys_unlink(n);
    case SYS_rename: PATH(b); return sys_rename((const char *)a, (const char *)b);
    case SYS_chdir:
        if (!n) return -E_NOENT;
        if (!n->dir) return -E_NOTDIR;
        fs_ref(n);
        fs_unref(p->cwd);
        p->cwd = n;
        return 0;
    case SYS_getcwd: {
        char path[256];
        fs_path(p->cwd, path, sizeof path);
        u32 len = strlen(path) + 1;
        if (len > b) return -E_RANGE;
        if (!user_ok(a, len, true)) return -E_FAULT;
        memcpy((void *)a, path, len);
        return len - 1;
    }
    case SYS_pipe: {
        if (!user_ok(a, 8, true)) return -E_FAULT;
        struct file *ends[2];
        file_pipe(ends);
        int in = fd_new(ends[0], 0), out = fd_new(ends[1], 0);
        if (out < 0) {
            if (in >= 0) file_close(p->fd[in]), p->fd[in] = NULL;
            return -E_MFILE;
        }
        ((int *)a)[0] = in;
        ((int *)a)[1] = out;
        return 0;
    }
    case SYS_dup: return b < NFILES ? fd_new(file_ref(f), b) : -E_INVAL;
    case SYS_dup2:
        if (b >= NFILES) return -E_BADF;
        if (a == b) return b;
        file_ref(f);
        file_close(p->fd[b]);
        p->fd[b] = f;
        p->cloexec &= ~BIT(b);
        return b;
    case SYS_setcloexec:
        p->cloexec = b ? p->cloexec | BIT(a) : p->cloexec & ~BIT(a);
        return 0;
    case SYS_tty: return sys_tty(f, b, c);
    case SYS_control: return sys_control(a, b, c);
    case SYS_sync: return disk_sync() ? 0 : -E_NOSPC;
    case SYS_socket: {
        struct sock *s = sock_open(a);
        return s ? fd_new(file_sock(s), 0) : -E_INVAL;
    }
    case SYS_connect: return sock_connect(f->sock, b, c);
    case SYS_bind: return sock_bind(f->sock, b);
    case SYS_listen: return sock_listen(f->sock);
    case SYS_accept: {
        struct sock *s;
        if (b && !user_ok(b, sizeof(struct sys_addr), true)) return -E_FAULT;
        int err = sock_accept(f->sock, &s);
        if (err) return err;
        struct sys_addr names[2];
        sock_names(s, names);
        if (b) *(struct sys_addr *)b = names[1];
        return fd_new(file_sock(s), 0);
    }
    case SYS_sendto: {
        struct sys_addr to = {r->esi, r->edi};
        c = MIN(c, 1u << 20);
        return user_ok(b, c, false) ? sock_send(f->sock, (const u8 *)b, c, &to) : -E_FAULT;
    }
    case SYS_recvfrom:
        c = MIN(c, 1u << 20);
        if (!user_ok(b, c, true) || (r->esi && !user_ok(r->esi, sizeof(struct sys_addr), true))) return -E_FAULT;
        return sock_receive(f->sock, (u8 *)b, c, (struct sys_addr *)r->esi);
    case SYS_sockopt: return sock_option(f->sock, b, c);
    case SYS_socknames:
        if (!user_ok(b, 2 * sizeof(struct sys_addr), true)) return -E_FAULT;
        sock_names(f->sock, (struct sys_addr *)b);
        return 0;
    }
    return -E_NOSYS;
}

// Every interrupt, fault or call that arrived from user mode ends here.
void proc_enter(struct regs *r) {
    struct proc *p = current->proc;
    __asm__ volatile("sti"); // we are on our own kernel stack, and may sleep
    bool restart = false;
    u32 call = r->eax;
    if (r->vec == 128) {
        int v = syscall(r);
        restart = v == -E_RESTART;
        r->eax = v;
    } else if (r->vec == 14 && proc_fault(p, r->cr2, r->err & 2)) {
    } else if (r->vec < 32) {
        int sig = r->vec == 0 || r->vec == 16 ? SIG_FPE : r->vec == 6 ? SIG_ILL : SIG_SEGV;
        if (r->vec == 16) __asm__ volatile("fnclex");
        if (p->handler[sig] == 1 || (p->blocked & BIT(sig))) proc_exit(sig);
        proc_signal(p, sig);
    } else
        yield();
    deliver(r, restart, call);
    __asm__ volatile("cli");
}
