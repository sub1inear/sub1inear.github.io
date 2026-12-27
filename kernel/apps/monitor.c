// System monitor: CPU, memory, tasks and windows.
#include "os.h"

struct monitor { u8 cpu[120]; int n; u32 last_idle, last_tsc, last_ms; int sel; };
static void mon_draw(Win *w) {
    struct monitor *m = w->data;
    Surf *s = &w->s;
    fill(s, 0, 0, w->w, w->h, C_BG);
    if (ticks_ms - m->last_ms >= 500) {
        u32 total = tsc_us(rdtsc() - m->last_tsc), idle = idle_us - m->last_idle;
        if (m->last_ms) m->cpu[m->n++ % LEN(m->cpu)] = total ? 100 - MIN(100u, idle / (total / 100 + 1)) : 0;
        m->last_ms = ticks_ms;
        m->last_tsc = rdtsc();
        m->last_idle = idle_us;
    }
    int x = 16, y = 12, cw = w->w - 32, gh = 84, now = m->n ? m->cpu[(m->n - 1) % LEN(m->cpu)] : 0;
    text(s, &F_BOLD, x, y, "CPU", C_WHITE);
    textf(s, &F_TEXT, x + 40, y, C_ACCENT, "%d%%", now);
    y += 24;
    fill(s, x, y, cw, gh, C_PANEL);
    for (int i = 1; i < 4; i++) fill(s, x, y + gh * i / 4, cw, 1, C_RAISED);
    for (int px = 0; px < cw; px++) {
        int i = m->n - LEN(m->cpu) + px * LEN(m->cpu) / cw;
        if (i < 0) continue;
        int h = m->cpu[i % LEN(m->cpu)] * (gh - 2) / 100 + 1;
        fill_a(s, x + px, y + gh - h, 1, h, C_ACCENT_DIM, 130);
        fill(s, x + px, y + gh - h, 1, 2, C_ACCENT);
    }
    y += gh + 12;
    text(s, &F_BOLD, x, y, "Memory", C_WHITE);
    textf(s, &F_TEXT, x + 64, y, C_DIM, "%u of %u MiB", mem_used() >> 20, mem_total() >> 20);
    ui_bar(w, x, y + 22, cw, 6, mem_used() / (mem_total() / 100), C_GREEN);
    y += 42;
    text(s, &F_TEXT, x, y, "  PID  NAME              CPU ms", C_DIM);
    y += 22;
    int bottom = w->h - 44;
    bool found = false;
    for (struct task *t = tasks; t && y < bottom; t = t->next, y += 22) {
        if (ui_row(w, x - 8, y, cw + 16, 22, m->sel == t->pid)) m->sel = 0;
        textf(s, &F_TEXT, x, y + 2, C_DIM, "%5d  %-14s %9u  task", t->pid, t->name, t->cpu_us / 1000);
    }
    for (int i = 0; i < nwins && y < bottom; i++, y += 22) {
        if (ui_row(w, x - 8, y, cw + 16, 22, m->sel == wins[i]->pid)) m->sel = wins[i]->pid;
        found |= m->sel == wins[i]->pid;
        textf(s, &F_TEXT, x, y + 2, C_TEXT, "%5d  %-14s %9u  window", wins[i]->pid, wins[i]->app, wins[i]->cpu_us / 1000);
    }
    fill(s, 0, bottom, w->w, 44, C_BG);
    if (ui_button(w, x, w->h - 36, "Close window", found) && found)
        for (int i = 0; i < nwins; i++)
            if (wins[i]->pid == m->sel) wins[i]->closing = true;
    if (!found) text(s, &F_TEXT, x + 134, w->h - 31, "Select a window first.", C_DIM);
}
static void mon_closed(Win *w) { kfree(w->data); }
void open_monitor(void) {
    Win *w = win_new("monitor", "", 440, 480, mon_draw);
    if (!w) return;
    w->data = kmalloc(sizeof(struct monitor));
    w->closed = mon_closed;
    w->anim_ms = 250;
}
