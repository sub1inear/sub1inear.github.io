// Bring-up order: CPU, memory, filesystem, video, input, tasks, desktop.
#include "os.h"

extern u8 __kernel_end[];

static u32 find_memory(void) {
    struct { u64 base, len; u32 type, acpi; } *m = (void *)0x5100;
    for (u32 i = 0; i < BOOTINFO->mmap_count; i++)
        if (m[i].type == 1 && m[i].base == 0x100000) return (u32)(m[i].base + MIN(m[i].len, (u64)0x3ff00000));
    return 64 << 20;
}
void kmain(void) {
    cpu_init();
    klog(OS_NAME " " OS_VERSION ", kernel o(n) i686");
    klog("cpu: %s, %u MHz", cpu_vendor(), cpu_mhz);
    u32 top = find_memory();
    mem_init((u32)__kernel_end, top);
    klog("memory: %u MiB, kernel image %u KiB", top >> 20, ((u32)__kernel_end - 0x100000) / 1024);
    task_init();
    fs_init();
    gfx_init();
    input_init();
    rnd_seed(now_epoch() * 2654435761u ^ rdtsc());
    shell_init();
    klog("sched: cooperative, O(tasks). Nobody is perfect.");
    boot_sequence();
    if (back.w > 800) {
        app_open("about");
        wins[0]->x = back.w - wins[0]->w - 28;
        wins[0]->y = BAR_H + TITLE_H + 20;
        struct term *t = term_open(70, 19, "neofetch\n");
        t->win->x = 112;
        t->win->y = MAX(BAR_H + TITLE_H + 60, back.h - t->win->h - 40);
    } else
        app_open("about");
    task_spawn("wm", wm_task, NULL);
    host_send("ready", "");
    for (;;) task_block(); // init has nothing left to do
}
