// Cooperative multitasking. Each task has its own stack and runs until it
// yields, sleeps or blocks. When nothing is runnable the CPU halts.
#include "os.h"

#define STACK 32768
extern void context_switch(u32 *save, u32 load);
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
struct task *task_spawn(const char *name, void (*fn)(void *), void *arg) {
    struct task *t = kmalloc(sizeof *t), **p = &tasks;
    t->pid = new_pid();
    strlcpy(t->name, name, sizeof t->name);
    t->fn = fn;
    t->arg = arg;
    t->stack = kmalloc(STACK);
    u32 *sp = (u32 *)((u8 *)t->stack + STACK) - 2;
    *--sp = (u32)trampoline;
    sp -= 4; // edi, esi, ebx, ebp
    t->esp = (u32)sp;
    while (*p) p = &(*p)->next;
    *p = t;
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
void task_exit(void) {
    current->state = T_DEAD;
    for (;;) yield();
}
