// Requests to the desktop: open this, close that, change the display. They
// come from programs (SYS_control) and from the web page around the emulator.
#include "os.h"

struct reply { char *b; int n, cap; };
__attribute__((format(printf, 2, 3))) static void say(struct reply *r, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    if (r->n < r->cap - 1) r->n += vsnprintf(r->b + r->n, r->cap - r->n, fmt, ap);
    va_end(ap);
}
typedef int (*request)(struct node *cwd, int argc, char **argv, struct reply *r);
#define R(name) static int r_##name(struct node *cwd, int argc, char **argv, struct reply *r)
#define UNUSED (void)cwd, (void)argc, (void)argv, (void)r

static void join(char *b, int cap, int argc, char **argv) {
    *b = 0;
    for (int i = 1, n = 0; i < argc && n < cap - 1; i++) n += snprintf(b + n, cap - n, "%s%s", i > 1 ? " " : "", argv[i]);
}
R(open) {
    if (argc < 2) {
        say(r, "usage: open APP | FILE | URL\n\n");
        for (int i = 0; i < napps; i++) say(r, "  %-10s %s\n", apps[i].name, apps[i].about);
        return 0;
    }
    if (strstr(argv[1], "://")) { open_url(argv[1]); return 0; }
    if (!strcmp(argv[1], "blog") && argc > 2) { open_reader(HOME "/blog", "blog", argv[2]); return 0; }
    if (app_open(argv[1])) return 0;
    struct node *n = fs_find(cwd, argv[1]);
    if (!n) { say(r, "open: %s: no such app or file\n", argv[1]); return 1; }
    open_file(n);
    return 0;
}
R(blog) {
    UNUSED;
    if (argc > 1) open_reader(HOME "/blog", "blog", argv[1]);
    else app_open("blog");
    return 0;
}
R(edit) {
    struct node *n = argc > 1 ? fs_create(cwd, argv[1], false) : NULL;
    if (n && !n->dir && !n->gen) { open_editor(n); return 0; }
    if (argc > 1) say(r, "edit: %s: cannot be edited\n", argv[1]);
    else say(r, "usage: edit FILE\n");
    return 1;
}
R(browse) {
    UNUSED;
    if (argc > 1 && starts(argv[1], "--")) { // answers from the web page
        browser_reply(argv[1] + 2, argc > 2 ? atoi(argv[2]) : 0, argc > 3 ? atoi(argv[3]) : 0);
        return 0;
    }
    char address[256];
    join(address, sizeof address, argc, argv);
    open_browser();
    if (*address) browser_go(address);
    return 0;
}
R(display) {
    UNUSED;
    if (argc == 4) display_set(CLAMP(atoi(argv[1]), 480, 16000), CLAMP(atoi(argv[2]), 480, 12000), atoi(argv[3]) / 25);
    else say(r, "%dx%d at %d%%\n", screen.w, screen.h, gfx_scale * 25);
    return 0;
}
R(ps) {
    UNUSED;
    static const char *const st[] = {"ready", "sleep", "wait", "dead"};
    say(r, "  PID KIND     STATE    CPU ms  NAME\n");
    for (struct task *t = tasks; t; t = t->next)
        say(r, "%5d %-8s %-6s %8u  %s\n", t->pid, t->proc ? "program" : "kernel",
            t == current ? "run" : t->proc && t->proc->stopped ? "stop" : st[t->state], t->cpu_us / 1000, t->name);
    for (int i = 0; i < nwins; i++)
        say(r, "%5d window   %-6s %8u  %s\n", wins[i]->pid, wins[i]->minimized ? "hidden" : "open", wins[i]->cpu_us / 1000, wins[i]->app);
    return 0;
}
R(notify) {
    UNUSED;
    char b[160];
    join(b, sizeof b, argc, argv);
    toast("%s", b);
    return 0;
}
R(clipboard) { // the page has put text into our mailbox and wants it pasted
    UNUSED;
    if (argc != 2) return 1;
    clipboard_paste(atoi(argv[1]));
    key_press(K_CTRL | 'v');
    return 0;
}
R(tz) {
    UNUSED;
    if (argc > 1) settings_page_tz(CLAMP(atoi(argv[1]), -900, 900));
    else say(r, "UTC%s%d minutes\n", tz_minutes < 0 ? "" : "+", tz_minutes);
    return 0;
}
R(music) {
    UNUSED;
    if (argc == 4 && !strcmp(argv[1], "--playing") && current->proc) music_playing(current->proc->pid, atoi(argv[2]), argv[3]);
    else open_music();
    return 0;
}
R(volume) {
    UNUSED;
    if (argc > 1) settings.volume = CLAMP(atoi(argv[1]), 0, 100), settings_save();
    else say(r, "%d\n", settings.volume);
    return 0;
}
// Hands a file to the page (or the test harness) on the other end of COM1.
R(host) {
    struct node *n = argc > 1 ? fs_find(cwd, argv[1]) : NULL;
    if (!n || n->dir) { say(r, "host: no such file\n"); return 1; }
    char *b = fs_read(n, NULL);
    host_send("file", b);
    kfree(b);
    return 0;
}
R(reset) {
    UNUSED;
    if (argc == 2 && !strcmp(argv[1], "--desktop")) { desktop_reset(); return 0; }
    if (argc != 2 || strcmp(argv[1], "--all")) {
        say(r, "reset --desktop   icons, settings and windows; your files stay\nreset --all       everything you made or changed, then reboot\n");
        return 1;
    }
    disk_erase();
    reboot();
}
R(reboot) { UNUSED; disk_sync(); reboot(); }
R(shutdown) { UNUSED; disk_sync(); poweroff(); }
R(crash) { UNUSED; __asm__ volatile("ud2"); return 0; }

static const struct { const char *name; request f; } requests[] = {
    {"blog", r_blog}, {"browse", r_browse}, {"clipboard", r_clipboard}, {"crash", r_crash}, {"display", r_display}, {"edit", r_edit}, {"host", r_host},
    {"music", r_music}, {"notify", r_notify}, {"open", r_open}, {"ps", r_ps}, {"reboot", r_reboot}, {"reset", r_reset}, {"shutdown", r_shutdown}, {"tz", r_tz}, {"volume", r_volume},
};
int control(struct node *cwd, int argc, char **argv, char *b, int cap) { // -1: no such request
    struct reply r = {b, 0, cap};
    *b = 0;
    if (!argc) return -1;
    for (int i = 0; i < LEN(requests); i++)
        if (!strcmp(requests[i].name, argv[0])) return requests[i].f(cwd, argc, argv, &r);
    return app_open(argv[0]) ? 0 : -1; // about, projects, rift...
}

// ---- the web page -----------------------------------------------------------------------
// Plain requests are carried out at once, unless lines before them still wait.
// Anything else is a line for the shell, which runs them one after the other.
static char queue[32][128];
static u32 qr, qw;
static void host_task(void *arg) {
    (void)arg;
    for (;;) {
        while (qr == qw) wait_on(queue);
        char *argv[] = {"sh", "-c", queue[qr % LEN(queue)]};
        struct file *null = file_node(fs_find(NULL, "/dev/null"), OPEN_READ | OPEN_WRITE), *fds[] = {null, null, null};
        int err;
        struct proc *p = proc_spawn(fs_find(NULL, "/bin/sh"), 3, argv, fs_find(NULL, HOME), NULL, fds, &err);
        file_close(null);
        if (p) proc_wait(p);
        qr++;
    }
}
static bool special(const char *s) {
    while (*s && !strchr("|&;<>()$`\\\"'", *s)) s++;
    return *s;
}
void control_host(const char *line) {
    if (qr == qw && !special(line)) {
        char b[128], reply[256], *argv[16];
        int argc = 0;
        strlcpy(b, line, sizeof b);
        for (char *p = b; *p && argc < 16;) {
            while (*p == ' ') *p++ = 0;
            if (!*p) break;
            argv[argc++] = p;
            while (*p && *p != ' ') p++;
        }
        if (control(fs_find(NULL, HOME), argc, argv, reply, sizeof reply) >= 0) return;
    }
    if (qw - qr >= LEN(queue)) return;
    strlcpy(queue[qw++ % LEN(queue)], line, sizeof queue[0]);
    wakeup(queue);
}
void control_init(void) { task_spawn("host", host_task, NULL); }
