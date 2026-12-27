// System monitor: CPU, memory, and everything that runs.
#include "os.h"

struct monitor { u8 cpu[120]; int n; u32 last_idle, last_tsc, last_ms; int sel, scroll; };
static bool item(Win *w, int y, int pid, const char *name, u32 us, const char *kind, u32 color) { // was it clicked?
    struct monitor *m = w->data;
    bool hit = ui_row(w, 8, y, w->w - 22, 22, m->sel == pid);
    textf(&w->s, &F_TEXT, 16, y + 2, color, "%5d  %-14s %9u  %s", pid, name, us / 1000, kind);
    return hit;
}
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
    int bottom = w->h - 44, rows = nwins;
    for (struct task *t = tasks; t; t = t->next) rows++;
    m->scroll = ui_scroll(w, 1, w->w - 10, y, 6, bottom - y, m->scroll - w->wheel * 44, rows * 22);
    clip_set(s, 0, y, w->w, bottom - y);
    int top = y;
    bool inside = w->my >= top && w->my < bottom;
    Win *window = NULL;
    struct proc *program = NULL;
    y -= m->scroll;
    for (int i = 0; i < nwins; i++, y += 22) {
        if (y < top - 22 || y > bottom) { if (m->sel == wins[i]->pid) window = wins[i]; continue; }
        if (item(w, y, wins[i]->pid, wins[i]->app, wins[i]->cpu_us, "window", C_TEXT) && inside) m->sel = wins[i]->pid, w->dirty = true;
        if (m->sel == wins[i]->pid) window = wins[i];
    }
    for (int kernel = 0; kernel < 2; kernel++) // programs first
        for (struct task *t = tasks; t; t = t->next) {
            if ((t->proc == NULL) != kernel) continue;
            if (m->sel == t->pid) program = t->proc;
            if (y >= top - 22 && y <= bottom && item(w, y, t->pid, t->name, t->cpu_us, kernel ? "kernel" : t->proc->stopped ? "stopped" : "program", kernel ? C_DIM : C_TEXT) && inside)
                m->sel = kernel ? 0 : t->pid, w->dirty = true;
            y += 22;
        }
    clip_reset(s);
    if (window && ui_button(w, 16, w->h - 36, "Close window", true)) window->closing = true;
    if (program && ui_button(w, 16, w->h - 36, "Stop program", true)) proc_signal(program, SIG_KILL);
    if (!window && !program) text(s, &F_TEXT, 16, w->h - 31, "Select a window or a program.", C_DIM);
}
static void mon_closed(Win *w) { kfree(w->data); }
void open_monitor(void) {
    Win *w = win_new("monitor", "", 440, 480, mon_draw);
    if (!w) return;
    w->data = kmalloc(sizeof(struct monitor));
    w->closed = mon_closed;
    w->anim_ms = 250;
}
