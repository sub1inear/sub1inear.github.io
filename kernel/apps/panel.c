// Settings.
#include "os.h"

struct panel { int section; };
static const char *const sections[] = {"Appearance", "Clock", "Sound", "Browser", "Storage", "About"};
static const struct { const char *name, *label; } papers[] = {{"curve", "O(log n)"}, {"growth", "Growth rates"}, {"grid", "Grid"}, {"plain", "Plain"}};

static bool choice(Win *w, int *x, int y, const char *label, bool on) {
    bool hit = ui_button(w, *x, y, label, on);
    *x += ui_button_w(label) + 8;
    return hit && !on;
}
static void reset_desktop(const char *c, const char *v) { (void)c, (void)v; desktop_reset(); }
static void reset_all(const char *c, const char *v) { (void)c, (void)v; disk_erase(); reboot(); }
static void draw(Win *w) {
    struct panel *p = w->data;
    Surf *s = &w->s;
    int side = w->w > 460 ? 140 : 0, x = side + 24, y = 20, cx;
    bool save = false;
    fill(s, 0, 0, w->w, w->h, C_BG);
    w->anim_ms = 0;
    if (side) {
        fill(s, 0, 0, side, w->h, C_PANEL);
        for (int i = 0; i < LEN(sections); i++) {
            if (ui_row(w, 0, 8 + i * 30, side, 30, i == p->section)) p->section = i, w->dirty = true;
            text(s, &F_TEXT, 16, 14 + i * 30, sections[i], i == p->section ? C_WHITE : C_TEXT);
        }
    } else {
        cx = 10;
        for (int i = 0; i < LEN(sections); i++) {
            if (cx > 10 && cx + ui_button_w(sections[i]) > w->w) cx = 10, y += 34;
            if (choice(w, &cx, y - 10, sections[i], i == p->section)) p->section = i, w->dirty = true;
        }
        x = 14;
        y += 40;
    }
    int width = w->w - x - 20;
    text(s, &F_HEAD, x, y, sections[p->section], C_WHITE);
    y += 42;
    switch (p->section) {
    case 0:
        text(s, &F_BOLD, x, y, "Accent color", C_ACCENT);
        y += 26;
        cx = x;
        for (int i = 0; i < naccents; i++, cx += 40) {
            if (cx + 32 > x + width) cx = x, y += 40;
            bool hot = ui_hover(w, cx, y, 32, 32);
            if (i == settings.accent) fill_round(s, cx - 3, y - 3, 38, 38, 10, C_WHITE), fill_round(s, cx - 1, y - 1, 34, 34, 9, C_BG);
            fill_round(s, cx, y, 32, 32, 8, hot ? accents[i].hot : accents[i].main);
            if (hot && w->clicked) settings.accent = i, save = true;
        }
        y += 52;
        text(s, &F_BOLD, x, y, "Wallpaper", C_ACCENT);
        y += 26;
        cx = x;
        for (int i = 0; i < LEN(papers); i++) {
            if (cx > x && cx + ui_button_w(papers[i].label) > x + width) cx = x, y += 36;
            if (choice(w, &cx, y, papers[i].label, !strcmp(settings.wallpaper, papers[i].name)))
                strlcpy(settings.wallpaper, papers[i].name, sizeof settings.wallpaper), save = true;
        }
        break;
    case 1: {
        char now[24];
        w->anim_ms = 500;
        format_clock(now, sizeof now, now_epoch(), true);
        text(s, &F_HEAD, x, y, now, C_ACCENT);
        y += 44;
        cx = x;
        if (choice(w, &cx, y, "24-hour", !settings.clock12)) settings.clock12 = false, save = true;
        if (choice(w, &cx, y, "12-hour", settings.clock12)) settings.clock12 = true, save = true;
        y += 40;
        cx = x;
        if (choice(w, &cx, y, "Hide seconds", !settings.seconds)) settings.seconds = false, save = true;
        if (choice(w, &cx, y, "Show seconds", settings.seconds)) settings.seconds = true, save = true;
        y += 48;
        text(s, &F_BOLD, x, y, "Time zone", C_ACCENT);
        y += 26;
        cx = x;
        if (choice(w, &cx, y, "From the browser", !settings.tz_manual)) settings.tz_manual = false, settings.tz = 0, save = true;
        if (choice(w, &cx, y, "Set by hand", settings.tz_manual)) settings.tz_manual = true, settings.tz = tz_minutes, save = true;
        y += 40;
        int off = ABS(tz_minutes);
        if (settings.tz_manual) {
            if (ui_button(w, x, y, "–", false) && settings.tz > -720) settings.tz -= 15, save = true;
            if (ui_button(w, x + 128, y, "+", false) && settings.tz < 840) settings.tz += 15, save = true;
            textf(s, &F_TEXT, x + 44, y + 5, C_TEXT, "UTC%s%d:%02d", tz_minutes < 0 ? "-" : "+", off / 60, off % 60);
        } else textf(s, &F_TEXT, x, y + 5, C_DIM, "UTC%s%d:%02d", tz_minutes < 0 ? "-" : "+", off / 60, off % 60);
        break;
    }
    case 2: {
        static bool held;
        text(s, &F_BOLD, x, y, "Volume", C_ACCENT);
        y += 30;
        int v = ui_slider(w, 1, x + 4, y, MIN(width, 320) - 60, settings.volume, 0, 100);
        textf(s, &F_TEXT, x + MIN(width, 320) - 40, y, C_TEXT, "%d%%", v);
        if (v != settings.volume) settings.volume = v, w->dirty = true;
        if (held && !w->active) save = true;
        held = w->active == 1;
        y += 40;
        if (audio_present && ui_button(w, x, y, "Try it", false)) control_host("play /usr/share/sounds/ding.tune");
        if (!audio_present) text(s, &F_TEXT, x, y, "There is no sound card.", C_DIM);
        break;
    }
    case 3:
        text(s, &F_BOLD, x, y, "Search engine", C_ACCENT);
        y += 26;
        cx = x;
        for (int i = 0; i < nengines; i++) {
            if (cx > x && cx + ui_button_w(engines[i].name) > x + width) cx = x, y += 36;
            if (choice(w, &cx, y, engines[i].name, i == settings.engine)) settings.engine = i, save = true;
        }
        y += 36;
        text(s, &F_TEXT, x, y, engines[settings.engine].about, C_DIM);
        y += 40;
        text(s, &F_BOLD, x, y, "Doodles on holidays", C_ACCENT);
        y += 26;
        cx = x;
        if (choice(w, &cx, y, "On", settings.doodles)) settings.doodles = true, save = true;
        if (choice(w, &cx, y, "Off", !settings.doodles)) settings.doodles = false, save = true;
        break;
    case 4: {
        u32 used, total;
        if (disk_usage(&used, &total)) {
            textf(s, &F_TEXT, x, y, C_TEXT, "%u KiB of %u MiB used", used >> 10, total >> 20);
            ui_bar(w, x, y + 24, MIN(width, 360), 6, used / (total / 100), C_ACCENT);
        } else text(s, &F_TEXT, x, y, "Changes last until you reboot.", C_TEXT);
        y += 50;
        text(s, &F_BOLD, x, y, "Start over", C_ACCENT);
        y += 26;
        if (ui_button(w, x, y, "Reset desktop", false))
            ask_confirm("reset", "Reset icons, settings and windows? Your files stay.", "Reset", "", reset_desktop);
        text(s, &F_TEXT, x, y + 34, "Your files stay.", C_DIM);
        y += 68;
        if (ui_button(w, x, y, "Erase everything", false))
            ask_confirm("reset", "Delete all your files and settings, and reboot?", "Erase", "", reset_all);
        text(s, &F_TEXT, x, y + 34, "Also removes every file you made.", C_DIM);
        break;
    }
    case 5:
        text(s, &F_TEXT, x, y, OS_NAME " " OS_VERSION, C_TEXT);
        textf(s, &F_TEXT, x, y + 24, C_DIM, "%s at %u MHz", cpu_vendor(), cpu_mhz);
        textf(s, &F_TEXT, x, y + 48, C_DIM, "%u MiB of memory", (mem_total() + vm_total()) >> 20);
        textf(s, &F_TEXT, x, y + 72, C_DIM, "%d×%d at %d%%", back.w, back.h, gfx_scale * 25);
        text(s, &F_TEXT, x, y + 96, "Written from scratch in C.", C_DIM);
        break;
    }
    if (save) settings_save(), w->dirty = true;
}
static void key(Win *w, int k) {
    struct panel *p = w->data;
    if (k == K_DOWN) p->section = MIN(p->section + 1, LEN(sections) - 1);
    if (k == K_UP) p->section = MAX(p->section - 1, 0);
    if (k == '\033') w->closing = true;
}
static void closed(Win *w) { kfree(w->data); }
void open_settings_at(const char *section) {
    open_settings();
    Win *w = wins[nwins - 1];
    if (w->draw != draw) return;
    for (int i = 0; i < LEN(sections); i++) if (!strcmp(sections[i], section)) ((struct panel *)w->data)->section = i;
}
void open_settings(void) {
    Win *w = win_new("settings", "", 600, 380, draw);
    if (!w) return;
    w->data = kmalloc(sizeof(struct panel));
    w->key = key;
    w->closed = closed;
    w->watches = true;
}
