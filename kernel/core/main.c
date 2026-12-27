// Bring-up order: CPU, memory, filesystem, video, input, tasks, desktop.
#include "os.h"

extern u8 __kernel_end[];

static u32 find_memory(void) {
    struct { u64 base, len; u32 type, acpi; } *m = (void *)0x5100;
    for (u32 i = 0; i < BOOTINFO->mmap_count; i++)
        if (m[i].type == 1 && m[i].base == 0x100000) return (u32)(m[i].base + MIN(m[i].len, (u64)0x3ff00000));
    return 64 << 20;
}

// Waits until ms after t0. False if a key press or click cut it short.
static bool wait_until(u32 t0, u32 ms) {
    while (ticks_ms - t0 < ms) {
        struct event e;
        while (event_pop(&e)) {
            if (e.type == EV_HOST) control_host(host_cmd);
            else if (e.type == EV_KEY) key_translate(e.key, e.down); // keeps track of Shift and Ctrl
            if (e.type == EV_KEY ? e.down : e.type != EV_HOST && (e.buttons & 1)) return false;
        }
        __asm__ volatile("hlt");
    }
    return true;
}
// Shows the kernel log line by line. It takes 0.8 s, and any key skips it.
static void show_log(void) {
    int y = 20, i = 0;
    u32 t = ticks_ms;
    clip_reset(&back);
    fill(&back, 0, 0, back.w, back.h, C_BG);
    flush(0, 0, back.w, back.h);
    for (const char *p = klog_buf; *p && y < back.h - 30; y += 20) {
        char l[160];
        int n = 0;
        for (; *p && *p != '\n'; p++)
            if (n < (int)sizeof l - 1) l[n++] = *p;
        l[n] = 0;
        if (*p) p++;
        char *body = strstr(l, "] ");
        if (!body) continue;
        body[1] = 0;
        int x = text(&back, &F_TEXT, 20, y, l, C_EDGE);
        text(&back, &F_TEXT, x + 8, y, body + 2, C_TEXT);
        flush(0, y, back.w, 20);
        if (!wait_until(t, ++i * 60)) return;
    }
    wait_until(t, 800);
}

void kmain(void) {
    cpu_init();
    klog(OS_NAME " " OS_VERSION " i686");
    klog("cpu: %s, %u MHz", cpu_vendor(), cpu_mhz);
    u32 top = find_memory();
    u32 pool = top - MIN(top / 4, 128u << 20); // the rest is for programs
    mem_init((u32)__kernel_end, pool);
    vm_init(pool, top);
    klog("memory: %u MiB, %u MiB for programs, kernel image %u KiB", top >> 20, vm_total() >> 20,
         ((u32)__kernel_end - 0x100000) / 1024);
    task_init();
    proc_init();
    fs_init();
    disk_init();
    gfx_init();
    input_init();
    rnd_seed(now_epoch() * 2654435761u ^ rdtsc());
    control_init();
    show_log();
    if (back.w > 800) {
        app_open("about");
        wins[0]->x = back.w - wins[0]->w - 28;
        wins[0]->y = BAR_H + TITLE_H + 20;
        struct term *t = term_open(70, 19, "neofetch");
        t->win->x = 112;
        t->win->y = MAX(BAR_H + TITLE_H + 60, back.h - t->win->h - 40);
    } else
        app_open("about");
    task_spawn("wm", wm_task, NULL);
    host_send("ready", "");
    for (;;) task_block(); // init has nothing left to do
}
