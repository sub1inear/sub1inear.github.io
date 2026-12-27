// Cooperative multitasking. Each task has its own stack and runs until it
// yields, sleeps or blocks. When nothing is runnable the CPU halts.
#include "os.h"

#define STACK 32768
extern void context_switch(u32 *save, u32 load);
extern u8 isr_return[];
struct task *current, *tasks;
u32 idle_us;
static int last_pid;
static u32 slice_start;

int new_pid(void) { return ++last_pid; }

// TSC delta to microseconds. Slices are short, so 32 bits are plenty.
u32 tsc_us(u32 delta) { return delta / (cpu_mhz ? cpu_mhz : 1); }

void task_init(void) {
    tasks = current = kmalloc(sizeof *current);
    current->pid = new_pid();
    strlcpy(current->name, "init", sizeof current->name);
    slice_start = rdtsc();
}
static void trampoline(void) {
    current->fn(current->arg);
    task_exit();
}
static struct task *add(const char *name) {
    struct task *t = kmalloc(sizeof *t), **p = &tasks;
    t->pid = new_pid();
    strlcpy(t->name, name, sizeof t->name);
    t->stack = kmalloc(STACK);
    t->esp = (u32)t->stack + STACK;
    while (*p) p = &(*p)->next;
    *p = t;
    return t;
}
static void start_at(struct task *t, u32 pc) {
    t->esp -= 20; // edi, esi, ebx, ebp, return address
    ((u32 *)t->esp)[4] = pc;
}
struct task *task_spawn(const char *name, void (*fn)(void *), void *arg) {
    struct task *t = add(name);
    t->fn = fn;
    t->arg = arg;
    t->esp -= 8;
    start_at(t, (u32)trampoline);
    return t;
}
struct task *task_spawn_user(const char *name, struct regs *r, struct proc *p) {
    struct task *t = add(name);
    t->proc = p;
    t->esp -= sizeof *r;
    *(struct regs *)t->esp = *r;
    start_at(t, (u32)isr_return);
    return t;
}
static void reap(void) {
    for (struct task **p = &tasks; *p;) {
        struct task *t = *p;
        if (t->state == T_DEAD && t != current) {
            *p = t->next;
            kfree(t->stack);
            kfree(t);
        } else
            p = &t->next;
    }
}
void yield(void) {
    current->cpu_us += tsc_us(rdtsc() - slice_start);
    struct task *t = current;
    for (;;) {
        // One full lap, starting after the current task.
        struct task *first = t;
        do {
            t = t->next ? t->next : tasks;
            if (t->state == T_SLEEP && (int)(ticks_ms - t->wake) >= 0) t->state = T_READY;
            if (t->state == T_READY) goto found;
        } while (t != first);
        u32 idle = rdtsc();
        __asm__ volatile("hlt");
        idle_us += tsc_us(rdtsc() - idle);
    }
found:
    slice_start = rdtsc();
    if (t != current) {
        struct task *prev = current;
        current = t;
        if (prev->proc) __asm__ volatile("fnsave (%0)" ::"r"(prev->proc->fpu) : "memory");
        if (t->proc) {
            vm_use(t->proc->pd);
            cpu_kernel_stack((u32)t->stack + STACK);
            __asm__ volatile("frstor (%0)" ::"r"(t->proc->fpu));
        }
        context_switch(&prev->esp, t->esp);
        slice_start = rdtsc();
    }
    reap();
}
void sleep_ms(u32 ms) {
    current->wake = ticks_ms + ms;
    current->state = T_SLEEP;
    yield();
}
void task_block(void) {
    current->state = T_BLOCKED;
    yield();
}
void task_wake(struct task *t) {
    if (t->state == T_BLOCKED || t->state == T_SLEEP) t->state = T_READY;
}
void wakeup(void *chan) {
    for (struct task *t = tasks; t; t = t->next)
        if (t->state == T_BLOCKED && t->chan == chan) t->state = T_READY;
}
void task_exit(void) {
    current->state = T_DEAD;
    for (;;) yield();
}
