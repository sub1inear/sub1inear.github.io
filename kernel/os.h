// Everything the kernel shares between files.
#pragma once
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "abi.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;

#define OS_NAME "sub1inear OS"
#define OS_VERSION "1.0"
#define HOME "/home/sub1inear"
#define LEN(a) ((int)(sizeof(a) / sizeof(*(a))))
#define ABS(a) ((a) < 0 ? -(a) : (a))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define CLAMP(v, lo, hi) MAX(lo, MIN(v, hi))

// ---------------------------------------------------------------- core/lib.c
void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
void fill32(u32 *d, u32 v, int n);
void copy32(u32 *d, const u32 *s, int n);
int strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, int n);
char *strchr(const char *s, int c);
char *strstr(const char *s, const char *sub);
void strlcpy(char *d, const char *s, int cap);
bool starts(const char *s, const char *prefix);
int atoi(const char *s);
int vsnprintf(char *buf, int cap, const char *fmt, va_list ap);
int snprintf(char *buf, int cap, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
u32 rnd(void);
int rnd_range(int lo, int hi); // [lo, hi)
void rnd_seed(u32 s);
float log2f_(float x);
float sqrtf_(float x);
int isqrt(int v);

// ---------------------------------------------------------------- core/mem.c
void mem_init(u32 start, u32 end);
void *kmalloc(u32 n);     // zeroed; panics when memory runs out
void *kmalloc_try(u32 n); // the same, but may return NULL
void *krealloc(void *p, u32 n);
void kfree(void *p);
u32 mem_total(void), mem_used(void);

// ---------------------------------------------------------------- core/vm.c
void vm_init(u32 start, u32 end); // the RAM that programs may use
u32 vm_total(void), vm_available(void);
u32 *vm_new(void); // NULL when out of memory
void vm_free(u32 *pd);
u32 *vm_fork(u32 *pd);
void vm_use(u32 *pd); // NULL: the kernel's own
bool vm_touch(u32 *pd, u32 a, bool write, bool add);
bool vm_store(u32 *pd, u32 a, const void *src, u32 n);
void vm_protect(u32 *pd, u32 a, u32 end), vm_unmap(u32 *pd, u32 a, u32 end);

// ---------------------------------------------------------------- core/cpu.c
struct regs { // as entry.S leaves them on the stack; the last two only from user mode
    u32 cr2, es, ds, edi, esi, ebp, esp, ebx, edx, ecx, eax, vec, err, eip, cs, eflags, uesp, uss;
};
void cpu_kernel_stack(u32 top); // where to go on the next entry from user mode
struct bootinfo {
    u32 mmap_count, width, height, pitch, fb, want_w, want_h, want_scale;
};
#define BOOTINFO ((struct bootinfo *)0x5000)

static inline void outb(u16 p, u8 v) { __asm__ volatile("outb %0,%1" ::"a"(v), "Nd"(p)); }
static inline void outw(u16 p, u16 v) { __asm__ volatile("outw %0,%1" ::"a"(v), "Nd"(p)); }
static inline u8 inb(u16 p) { u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline u16 inw(u16 p) { u16 v; __asm__ volatile("inw %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline void outl(u16 p, u32 v) { __asm__ volatile("outl %0,%1" ::"a"(v), "Nd"(p)); }
static inline u32 inl(u16 p) { u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline u32 rdtsc(void) { u32 a, d; __asm__ volatile("rdtsc" : "=a"(a), "=d"(d)); (void)d; return a; }

void cpu_init(void);
void input_init(void);
const char *cpu_vendor(void);
extern volatile u32 ticks_ms;
extern u32 cpu_mhz;
u32 now_epoch(void); // local time, seconds since 1970
extern int tz_minutes;
struct tm { int year, mon, day, hour, min, sec, wday; };
void to_tm(u32 epoch, struct tm *t);
extern const char *const month_names[12];
void reboot(void) __attribute__((noreturn));
void poweroff(void) __attribute__((noreturn));

void klog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
extern char klog_buf[8192];
extern int klog_len;
void host_send(const char *verb, const char *arg); // message to the web page

enum { EV_KEY, EV_MOUSE, EV_HOST };
struct event {
    u8 type, buttons;
    bool down, relative;
    int key, x, y, wheel; // key: scancode | 0x80 if extended
};
bool event_pop(struct event *e);
extern char host_cmd[128]; // set by event_pop for EV_HOST
extern bool host_present; // the web page has spoken to us
extern bool key_held[256];

enum { K_UP = 256, K_DOWN, K_LEFT, K_RIGHT, K_HOME, K_END, K_PGUP, K_PGDN, K_DEL, K_F1, K_F2, K_F5, K_CTRL = 0x1000, K_SHIFT = 0x2000 }; // K_SHIFT: with arrows and such, for windows that ask
// Feed every key event in order. Returns ASCII, K_*, or 0; ctrl-c is K_CTRL|'c'.
int key_translate(int scancode, bool down);

// ---------------------------------------------------------------- core/task.c
struct term;
enum { T_READY, T_SLEEP, T_BLOCKED, T_DEAD };
struct task {
    int pid, state;
    char name[20];
    u32 esp, wake, cpu_us;
    void *stack;
    void (*fn)(void *);
    void *arg;
    bool kill;
    void *chan;        // what a blocked task waits for
    struct proc *proc; // NULL for the kernel's own tasks
    struct task *next;
};
extern struct task *current, *tasks;
extern u32 idle_us;
int new_pid(void);
void task_init(void);
struct task *task_spawn(const char *name, void (*fn)(void *), void *arg);
struct task *task_spawn_user(const char *name, struct regs *r, struct proc *p);
void yield(void);
void sleep_ms(u32 ms);
void task_block(void);
void task_wake(struct task *t);
void wakeup(void *chan); // everyone who waits for it
void task_exit(void) __attribute__((noreturn));
u32 tsc_us(u32 delta);

// ---------------------------------------------------------------- core/fs.c
struct node {
    char name[48];
    bool dir;
    struct node *parent, **kids;
    int nkids, kidcap;
    u8 *data;
    u32 size, cap; // cap == 0: data lives in the kernel image, copy on write
    u32 mtime;
    // For saving /home. System files come from the kernel image; the disk
    // holds only what is different.
    bool own;          // made or changed here, not as in the image
    bool system;       // the image has something by this name
    u8 dirty;          // contents are not on disk yet
    struct extent *ext; // where they are, if data is NULL or not dirty
    int nexts;
    u32 saved_size;
    struct hidden { struct hidden *next; char name[48]; } *hidden; // removed system files
    int refs;  // open files and working directories; the last one frees a removed node
    bool gone; // removed
    bool null; // /dev/null: takes everything, holds nothing
    int (*gen)(char *buf, int cap); // /proc-style generated file
};
extern struct node *fs_root;
void fs_init(void);
struct node *fs_child(struct node *dir, const char *name);
struct node *fs_find(struct node *cwd, const char *path);
struct node *fs_create(struct node *cwd, const char *path, bool dir); // or existing
bool fs_write(struct node *n, const void *data, u32 len, bool append);
bool fs_write_at(struct node *n, u32 off, const void *data, u32 len);
bool fs_load(struct node *n); // makes n->data valid
void fs_remove(struct node *n);
void fs_restore(const char *path); // as it is in the system image
extern u32 fs_changes; // goes up with every change, for those who show files
struct node *fs_ref(struct node *n);
void fs_unref(struct node *n);
bool fs_move(struct node *n, struct node *dir, const char *name);
char *fs_read(struct node *n, u32 *len); // kmalloc'd, NUL-terminated
void fs_path(struct node *n, char *buf, int cap);

// ---------------------------------------------------------------- core/disk.c
void disk_init(void);
void disk_changed(void), disk_forget(struct node *n);
bool disk_load(struct node *n), disk_room(u32 bytes);
bool disk_sync(void); // false if not everything is saved
void disk_erase(void);
bool disk_usage(u32 *used, u32 *total); // in bytes; false without a disk

// ---------------------------------------------------------------- core/file.c
enum { F_NODE, F_PIPE, F_TTY, F_SOCK, F_AUDIO };
#define E_RESTART 512 // inside the kernel: a signal came first, repeat the call after it
struct file {
    int type, refs, flags;
    u32 off, size;
    char *text; // contents of a generated file
    struct node *node;
    struct pipe *pipe;
    struct term *term;
    struct sock *sock;
    struct voice *voice;
};
struct file *file_sock(struct sock *s), *file_audio(int pid), *file_node(struct node *n, int flags), *file_tty(struct term *t), *file_ref(struct file *f);
void file_pipe(struct file *ends[2]); // read, write
void file_close(struct file *f);
int file_read(struct file *f, void *b, u32 n), file_write(struct file *f, const void *b, u32 n);
int file_seek(struct file *f, int off, int whence);

// ---------------------------------------------------------------- net/
void net_init(void), card_irq(int irq), irq_enable(int irq);
struct sock *sock_open(int type);
void sock_close(struct sock *s), sock_names(struct sock *s, struct sys_addr out[2]); // ours, theirs
int sock_connect(struct sock *s, u32 ip, u16 port), sock_bind(struct sock *s, u16 port), sock_listen(struct sock *s), sock_accept(struct sock *s, struct sock **out);
int sock_send(struct sock *s, const u8 *b, u32 n, const struct sys_addr *to), sock_receive(struct sock *s, u8 *b, u32 n, struct sys_addr *from);
int sock_option(struct sock *s, int what, u32 v), gen_net(char *b, int cap);

// ---------------------------------------------------------------- core/audio.c
#define AUDIO_WAVE 2048
extern bool audio_present;
extern short audio_wave[AUDIO_WAVE];
void audio_init(void), audio_irq(int irq);
struct voice *audio_open(int pid);
int audio_write(struct voice *v, const u8 *b, u32 n), audio_position(int pid);
void audio_close(struct voice *v);
bool audio_playing(void);

// ---------------------------------------------------------------- core/proc.c
#define NFILES 32
struct proc {
    int pid, ppid, pgid; // ppid: 0 if nobody waits for it, -1 if the kernel does
    char name[20];
    struct task *task;
    u32 *pd, base, brk0, brk; // memory from base to brk appears when touched
    struct file *fd[NFILES];
    u32 cloexec;
    struct node *cwd;
    struct term *tty;
    u32 pending, blocked, handler[SIG_COUNT], restorer; // handler: 0 default, 1 ignore
    bool stopped, stop_seen, zombie, pausable; // pausable: its starter will continue it
    int status;
    u8 fpu[108];
    struct proc *next;
};
void proc_init(void);
void proc_enter(struct regs *r);
bool proc_fault(struct proc *p, u32 a, bool write);
struct proc *proc_spawn(struct node *n, int argc, char **argv, struct node *cwd, struct term *tty, struct file *fds[3], int *err);
int proc_wait(struct proc *p); // only for what proc_spawn returned
struct proc *proc_next(struct proc *p);
void proc_signal(struct proc *p, int sig);
int proc_signal_group(int pgid, int sig);
void proc_hangup(struct term *t);
bool wait_on(void *chan);

// ---------------------------------------------------------------- gui/gfx.c
typedef struct {
    u32 *px;
    int w, h, x0, y0, x1, y1; // logical size and clip rectangle, exclusive
    int pw, ph;               // real pixels
} Surf;
typedef struct { int w, h, pw, ph; const u32 *offs; const u8 *bits; } Font;
extern Font F_TEXT, F_BOLD, F_HEAD;
extern Surf screen, back;
extern int gfx_scale; // real pixels per four logical ones

#define C_BG 0x171717
#define C_PANEL 0x1f2023
#define C_RAISED 0x2c2d30
#define C_EDGE 0x43474b
#define C_DIM 0x8d9298
#define C_TEXT 0xe4e2de
#define C_WHITE 0xf5f5f5
extern u32 accent, accent_dim, accent_hot; // chosen in the settings
#define C_ACCENT accent
#define C_ACCENT_DIM accent_dim
#define C_GREEN 0x3db74e
#define C_YELLOW 0xe8c04a
#define C_BLUE 0x4c8fdb
#define C_RED 0xd95f4b

void gfx_init(void);
void gfx_mode(int w, int h, int scale);
Surf surf_new(int w, int h);
void clip_set(Surf *s, int x, int y, int w, int h);
void clip_reset(Surf *s);
u32 mix(u32 bg, u32 fg, int a); // a: 0..255
void fill(Surf *s, int x, int y, int w, int h, u32 c);
void fill_a(Surf *s, int x, int y, int w, int h, u32 c, int a);
void frame(Surf *s, int x, int y, int w, int h, u32 c);
void fill_round(Surf *s, int x, int y, int w, int h, int r, u32 c);
void fill_tab(Surf *s, int x, int y, int w, int h, int r, u32 c); // rounded on top only
void blit(Surf *d, int x, int y, Surf *s);
void shade(Surf *s, int x, int y, int w, int h, int a);
void hline(Surf *s, int x, int y, int w, u32 c), vline(Surf *s, int x, int y, int h, u32 c);
void grip(Surf *s, int x, int y, u32 c);
void graph(Surf *s, int x, int y, int w, int h, float (*f)(float), int thick, u32 c, int a);
int utf8_glyph(const char **p);
int text_cols(const char *s);
void draw_glyph(Surf *s, Font *f, int x, int y, int g, u32 c);
int text(Surf *s, Font *f, int x, int y, const char *str, u32 c); // returns end x
int textf(Surf *s, Font *f, int x, int y, u32 c, const char *fmt, ...) __attribute__((format(printf, 6, 7)));
void flush(int x, int y, int w, int h); // back -> screen

struct image {
    u16 w, h, frames, delay, bpp, colors, show_w, show_h; // show: natural logical size
    u32 pal[];
};
struct image *image_find(const char *name);
void draw_image(Surf *s, struct image *im, int x, int y, int w, int h, int frame);
void draw_wallpaper(Surf *s);
void draw_pixels(Surf *s, const u32 *px, int iw, int ih, int x, int y, int w, int h);
int glyph_utf8(int g, char *b); // returns its length

// ---------------------------------------------------------------- gui/picture.c
u32 *picture_load(struct node *n, int *w, int *h);
bool picture_save(struct node *n, const u32 *px, int w, int h);

float curve_log(float t); // the logo curve, 0..1 -> 0..1

// ---------------------------------------------------------------- gui/wm.c
typedef struct win Win;
struct win {
    int x, y, w, h; // content size; the title bar sits above y
    int minw, minh, pid;
    Surf s;
    char title[56];
    const char *app;
    void (*draw)(Win *);
    void (*key)(Win *, int key);
    void (*resized)(Win *);
    void (*closed)(Win *);
    void (*context)(Win *); // right click
    bool watches; // redraw when files change
    bool fixed;   // cannot be resized
    bool shift_keys;     // wants to know about shift with the arrow keys
    bool keep_selection; // a right click is no click
    void *data;
    bool dirty, closing, minimized, maximized;
    int rx, ry, rw, rh; // geometry to restore after maximize
    int anim_ms;        // redraw interval, 0 = only when dirty
    u32 next_frame, cpu_us;
    // input as seen by draw()
    int mx, my, wheel;
    bool down, clicked;
    int active; // widget holding the mouse
    const char *embeds[12]; // more page content to keep alive, out of sight
    const char *embed; // page content shown over embed_h rows from embed_y
    int embed_y, embed_h;
    void (*link)(Win *, const char *url); // takes over links in documents
    // For drawing no more than necessary:
    bool fresh;    // the surface is new and blank
    int dy, dh;    // rows that draw() changed; it may narrow this
    int nhot;      // areas that react to the mouse, noted by ui_hover
    struct { short x, y, w, h; } hot[128];
};
#define TITLE_H 28
#define BAR_H 28
extern Win *wins[24];
extern int nwins;
void display_set(int w, int h, int scale); // takes effect in the wm task
Win *win_new(const char *app, const char *title, int w, int h, void (*draw)(Win *));
void win_focus(Win *w);
void win_place(Win *w, int x, int y);
void damage_title(Win *w); // after changing w->title
void wm_task(void *arg);
void key_press(int k); // as if typed
void toast(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void open_url(const char *url);
void damage(int x, int y, int w, int h);
struct menu_item { const char *label; void (*run)(Win *w); bool off; }; // no label: a line
void menu_open(const struct menu_item *items, int n, Win *w); // at the mouse; w is passed on
extern bool desktop_restart; // open the first windows again

// ---------------------------------------------------------------- gui/settings.c
extern struct settings { bool clock12, seconds, tz_manual, doodles; int accent, tz, engine, volume; char wallpaper[96]; } settings;
extern const struct accent { const char *name; u32 main, dim, hot; } accents[];
extern const int naccents;
void settings_load(void), settings_save(void); // save also applies
void settings_page_tz(int minutes);
void format_clock(char *b, int cap, u32 epoch, bool seconds);

// ---------------------------------------------------------------- gui/desktop.c
void desktop_refresh(bool always); // or only if the folder changed
void desktop_draw(void), desktop_draw_held(void), desktop_tick(void);
void desktop_hover(int x, int y), desktop_release(void), desktop_menu(int x, int y);
bool desktop_press(int x, int y);
void desktop_restyle(void); // colours or wallpaper changed
void desktop_start(void), desktop_reset(void);

// ---------------------------------------------------------------- gui/dialog.c
// done gets the context back, which is copied, and what was typed.
void ask_text(const char *title, const char *label, const char *value, const char *context, void (*done)(const char *, const char *));
void ask_confirm(const char *title, const char *label, const char *button, const char *context, void (*done)(const char *, const char *));

// ---------------------------------------------------------------- gui/ui.c
bool ui_hover(Win *w, int x, int y, int bw, int bh);
bool ui_button(Win *w, int x, int y, const char *label, bool primary); // height 28
int ui_button_w(const char *label);
bool ui_row(Win *w, int x, int y, int bw, int bh, bool selected);
int ui_slider(Win *w, int id, int x, int y, int bw, int v, int lo, int hi);
int ui_scroll(Win *w, int id, int x, int y, int bw, int bh, int pos, int content); // clamps
struct field { char s[256]; int pos; bool all; }; // one line of text; all: selected
void field_set(struct field *f, const char *s), field_key(struct field *f, int key);
void ui_field(Win *w, int x, int y, int bw, struct field *f, bool focus); // height 28
void clipboard_set(const char *s, int n); // also tells the web page
void clipboard_init(void), clipboard_paste(int n); // the page left n bytes in our buffer
void code_colors(const char *line, u32 *colors, int cap); // one for each column
const char *clipboard_get(void);
const char *ui_link_at_mouse(void); // in the document drawn last, or NULL
void ui_bar(Win *w, int x, int y, int bw, int bh, int pct, u32 c);
// Remembers where lines of a document fall, so only the visible part is laid
// out. Zero it when the text changes.
struct md_index { int width, height, n; struct { int off, y; } at[256]; };
int ui_markdown(Win *w, struct md_index *m, const char *src, int x, int y, int width); // returns bottom y

// ---------------------------------------------------------------- apps/term.c
struct cell { u8 g, fg, bg, attr; }; // bg: 0 or colour + 1; attr: A_BOLD...
struct term {
    Win *win;
    int leader; // the shell; when it ends, so does the window
    int cols, rows, cx, cy, top, lines, scroll; // cy, top: absolute line numbers
    struct cell *cells, *shown; // shown: what the window has now
    int bar;                    // and the state of its scrollbar
    int fg, bg, attr, esc, escn, escv[8];
    int keys[4096], kr, kw;
    int sel_from, sel_to; // selected cells, counted from the first line ever; equal: none
    int refs, fgpg; // fgpg: the process group that has the keyboard, or 0
    bool raw, eof, hidden, escq; // hidden: no cursor; escq: ESC [ ?
    int cleared; // lines before this one are in use
    char line[512]; // being typed up to len, then waiting to be read up to ready
    int len, ready, taken;
};
struct term *term_open(int cols, int rows, const char *first_command);
void term_write(struct term *t, const char *s, int n);
int term_read(struct term *t, char *b, int n); // for programs
struct term *term_ref(struct term *t);
void term_unref(struct term *t);
void term_clear(struct term *t);

// ---------------------------------------------------------------- apps/control.c
void control_init(void);
int control(struct node *cwd, int argc, char **argv, char *reply, int cap);
void control_host(const char *line); // a command from the web page

// ---------------------------------------------------------------- apps
struct app { const char *name, *about; void (*open)(void); };
extern const struct app apps[];
extern const int napps;
bool app_open(const char *name);
void open_reader(const char *dir, const char *title, const char *slug);
void open_file(struct node *n);
void open_editor(struct node *n);
bool open_picture(struct node *n); // false if it is none
void open_paint_file(struct node *n), open_paint(void), open_calc(void);
void open_music(void), open_music_file(struct node *n), music_playing(int pid, int length, const char *title);
bool music_file(struct node *n); // can it be played?
void open_files(const char *path), open_settings(void);
void file_glyph(struct node *n, char *b, int cap), file_label(struct node *n, char *b, int cap);
void file_move_into(struct node *n, struct node *dir), file_trash(struct node *n);
void file_ask_rename(const char *path), file_ask_new(const char *dir, bool folder);
void open_browser(void), browser_go(const char *address);
void browser_reply(const char *what, u32 load, int len);
extern const struct engine { const char *name, *url, *about; } engines[]; // for searching
extern const int nengines;
int draw_doodle(Win *w, const char *name, int top, int h);
void draw_art(Surf *s, const char *const *rows, int n, int x, int y, int scale, u32 tint);
void open_settings_at(const char *section); // from the web page
void open_rift(void), open_ardudemon(void), open_dungeon(void), open_search(void), open_monitor(void);
