// Hardware: descriptor tables, interrupts, timer, clock, serial, PS/2.
#include "os.h"

#define COM1 0x3f8
struct __attribute__((packed)) table_ptr { u16 limit; u32 base; };

// Code and data for the kernel, the same for programs, and the task segment.
static u64 gdt[] = {0, 0x00cf9a000000ffff, 0x00cf92000000ffff, 0x00cffa000000ffff, 0x00cff2000000ffff, 0};
static u32 tss[26];
static u64 idt[129];
extern u8 isr_stubs[], isr_syscall[];
volatile u32 ticks_ms;
u32 cpu_mhz;
static u32 cycles_per_ms, last_tsc;
bool key_held[256];

// ---- serial log and the channel to the web page -------------------------
char klog_buf[8192];
int klog_len;

static void serial_put(u8 c) {
    for (int i = 0; i < 10000 && !(inb(COM1 + 5) & 0x20); i++) {}
    outb(COM1, c);
}
void klog(const char *fmt, ...) {
    char line[200];
    u32 t = ticks_ms;
    int n = snprintf(line, sizeof line, "[%3u.%03u] ", t / 1000, t % 1000);
    va_list ap;
    va_start(ap, fmt);
    n += vsnprintf(line + n, sizeof line - n - 1, fmt, ap);
    va_end(ap);
    line[n++] = '\n';
    if (klog_len + n < (int)sizeof klog_buf) {
        memcpy(klog_buf + klog_len, line, n);
        klog_len += n;
    }
    for (int i = 0; i < n; i++) serial_put(line[i]);
}
// Messages to the page are framed as STX verb SPACE arg ETX.
void host_send(const char *verb, const char *arg) {
    serial_put(2);
    for (; *verb; verb++) serial_put(*verb);
    serial_put(' ');
    for (; *arg; arg++) serial_put(*arg);
    serial_put(3);
}

// ---- input queue ----------------------------------------------------------
static struct event queue[256];
static volatile u32 qr, qw;
char host_cmd[128];
static char host_queue[8][128]; // commands waiting behind their EV_HOST events
static volatile u32 hr, hw;
bool host_present;

static void push(struct event e) {
    if (qw - qr >= LEN(queue)) return;
    queue[qw % LEN(queue)] = e;
    __asm__ volatile("" ::: "memory");
    qw++;
}
bool event_pop(struct event *e) {
    if (qr == qw) return false;
    *e = queue[qr % LEN(queue)];
    qr++;
    if (e->type == EV_HOST) strlcpy(host_cmd, host_queue[hr++ % LEN(host_queue)], sizeof host_cmd);
    return true;
}
static void key_byte(u8 b) {
    static bool ext;
    if (b == 0xe0) { ext = true; return; }
    int code = (b & 0x7f) | (ext ? 0x80 : 0);
    ext = false;
    key_held[code] = !(b & 0x80);
    push((struct event){.type = EV_KEY, .key = code, .down = !(b & 0x80)});
}
static bool wheel_mouse;
static void mouse_byte(u8 b) {
    static u8 pkt[4];
    static int n;
    if (n == 0 && !(b & 8)) return; // resynchronise
    pkt[n++] = b;
    if (n < (wheel_mouse ? 4 : 3)) return;
    n = 0;
    push((struct event){.type = EV_MOUSE, .relative = true, .buttons = pkt[0] & 7,
                        .x = pkt[1] - ((pkt[0] << 4) & 0x100),
                        .y = -(pkt[2] - ((pkt[0] << 3) & 0x100)),
                        .wheel = wheel_mouse ? (signed char)pkt[3] : 0});
}
// The page sends F1 xlo xhi ylo yhi buttons wheel, or F2 length command...
static void host_byte(u8 b) {
    static u8 pkt[130];
    static int n;
    if (n == 0 && b != 0xf1 && b != 0xf2) return;
    host_present = true;
    pkt[n++] = b;
    if (pkt[0] == 0xf1 && n == 7) {
        n = 0;
        push((struct event){.type = EV_MOUSE, .x = pkt[1] | pkt[2] << 8, .y = pkt[3] | pkt[4] << 8,
                            .buttons = pkt[5], .wheel = (signed char)pkt[6]});
    } else if (pkt[0] == 0xf2 && n >= 2) {
        int len = MIN(pkt[1], (int)sizeof host_cmd - 1);
        if (n < len + 2) return;
        n = 0;
        if (hw - hr >= LEN(host_queue) || qw - qr >= LEN(queue)) return; // full: drop the newest
        char *slot = host_queue[hw++ % LEN(host_queue)];
        memcpy(slot, pkt + 2, len);
        slot[len] = 0;
        push((struct event){.type = EV_HOST});
    }
}

static int translate(int sc, bool down, bool *shifted) {
    static const char lower[] = "\0\0331234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
    static const char upper[] = "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
    // Modifiers are tracked here, not read from key_held: by the time an event
    // is handled the key may already be up again.
    static bool caps, shift[2], ctrl[2];
    switch (sc) {
    case 0x2a: case 0x36: shift[sc == 0x36] = down; return 0;
    case 0x1d: case 0x9d: ctrl[sc == 0x9d] = down; return 0;
    }
    if (!down) return 0;
    *shifted = shift[0] || shift[1];
    if (ctrl[0] || ctrl[1]) switch (sc) {
    case 0xcb: return K_CTRL | K_LEFT;
    case 0xcd: return K_CTRL | K_RIGHT;
    case 0xc7: return K_CTRL | K_HOME;
    case 0xcf: return K_CTRL | K_END;
    }
    switch (sc) {
    case 0x3a: caps = !caps; return 0;
    case 0xc8: return K_UP;
    case 0xd0: return K_DOWN;
    case 0xcb: return K_LEFT;
    case 0xcd: return K_RIGHT;
    case 0xc7: return K_HOME;
    case 0xcf: return K_END;
    case 0xc9: return K_PGUP;
    case 0xd1: return K_PGDN;
    case 0xd3: return K_DEL;
    case 0x3b: return K_F1;
    case 0x3c: return K_F2;
    case 0x3f: return K_F5;
    case 0x9c: return '\n';
    case 0xb5: return '/';
    }
    if (sc >= LEN(lower) - 1) return 0;
    int c = shift[0] || shift[1] ? upper[sc] : lower[sc];
    if (caps && lower[sc] >= 'a' && lower[sc] <= 'z') c ^= 0x20;
    if (ctrl[0] || ctrl[1]) return c ? K_CTRL | (c | 0x20) : 0;
    return c;
}

int key_translate(int sc, bool down) {
    bool shifted = false;
    int k = translate(sc, down, &shifted);
    return shifted && (k & ~K_CTRL) >= K_UP ? k | K_SHIFT : k;
}

// ---- interrupts -------------------------------------------------------------
static void panic(struct regs *r) {
    static const char *const names[] = {"divide error", "debug", "nmi", "breakpoint", "out of memory",
        "bound range", "invalid opcode", "no fpu", "double fault", "", "bad tss", "segment not present",
        "stack fault", "general protection fault", "page fault"};
    __asm__ volatile("cli");
    klog("panic: vector %u error %x eip %x", r->vec, r->err, r->eip);
    if (back.px) {
        clip_reset(&back);
        fill(&back, 0, 0, back.w, back.h, C_BG);
        int x = MAX(24, back.w / 8), y = back.h / 5;
        fill(&back, x, y, 14 * F_HEAD.w, F_HEAD.h + 6, C_RED);
        text(&back, &F_HEAD, x + F_HEAD.w, y + 3, "kernel panic", C_BG);
        y += F_HEAD.h + 30;
        textf(&back, &F_BOLD, x, y, C_WHITE, "%s in task %d (%s)",
              r->vec < (u32)LEN(names) ? names[r->vec] : "unknown exception", current ? current->pid : 0,
              current ? current->name : "none");
        y += 36;
        textf(&back, &F_TEXT, x, y, C_DIM, "eip %08x  err %08x  flags %08x  cr2 %08x", r->eip, r->err, r->eflags, r->cr2);
        textf(&back, &F_TEXT, x, y + 20, C_DIM, "eax %08x  ebx %08x  ecx %08x", r->eax, r->ebx, r->ecx);
        textf(&back, &F_TEXT, x, y + 40, C_DIM, "edx %08x  esi %08x  edi %08x", r->edx, r->esi, r->edi);
        text(&back, &F_TEXT, x, y + 84, "Press any key to reboot.", C_ACCENT);
        flush(0, 0, back.w, back.h);
    }
    while (inb(0x64) & 1) inb(0x60);
    for (;;)
        if ((inb(0x64) & 0x21) == 1 && !(inb(0x60) & 0x80)) reboot();
}
// Time comes from the TSC. The timer interrupt only wakes us up, because an
// emulator in a busy browser tab drops interrupts and would run slow.
static void clock_update(void) {
    if (!cycles_per_ms) return;
    u32 ms = (rdtsc() - last_tsc) / cycles_per_ms;
    last_tsc += ms * cycles_per_ms;
    ticks_ms += ms;
}
// Counts TSC cycles across a 20 ms one-shot on PIT channel 2.
static void clock_init(void) {
    u32 div = 1193182 / 50;
    outb(0x61, (inb(0x61) & ~2) | 1);
    outb(0x43, 0xb0);
    outb(0x42, div & 0xff);
    outb(0x42, div >> 8);
    u32 start = rdtsc();
    while (!(inb(0x61) & 0x20)) {}
    last_tsc = rdtsc();
    cycles_per_ms = MAX(1u, (last_tsc - start) / 20);
    cpu_mhz = MAX(1u, cycles_per_ms / 1000);
}
void irq_enable(int irq) {
    u16 port = irq < 8 ? 0x21 : 0xa1;
    outb(port, inb(port) & ~(1 << (irq & 7)));
    if (irq >= 8) outb(0x21, inb(0x21) & ~4);
}
static void on_irq(int irq) {
    clock_update();
    if (irq == 1 || irq == 12) {
        u8 st;
        while ((st = inb(0x64)) & 1) {
            u8 b = inb(0x60);
            st & 0x20 ? mouse_byte(b) : key_byte(b);
        }
    } else if (irq == 4)
        while (inb(COM1 + 5) & 1) host_byte(inb(COM1));
    else if (irq) card_irq(irq), audio_irq(irq);
    if (irq >= 8) outb(0xa0, 0x20);
    outb(0x20, 0x20);
}
void isr_dispatch(struct regs *r) {
    if (r->vec >= 32 && r->vec < 48) on_irq(r->vec - 32);
    if (r->cs & 3) proc_enter(r);
    else if (r->vec == 14 && current && current->proc && proc_fault(current->proc, r->cr2, r->err & 2)) return;
    else if (r->vec == 16) __asm__ volatile("fnclex"); // left over from a program
    else if (r->vec < 32) panic(r);
}
void cpu_kernel_stack(u32 top) { tss[1] = top; }
void cpu_init(void) {
    u32 base = (u32)tss;
    tss[2] = 16;
    tss[25] = sizeof tss << 16; // no port permissions
    gdt[5] = (u64)(base >> 24) << 56 | (u64)0x89 << 40 | (u64)(base & 0xffffff) << 16 | (sizeof tss - 1);
    struct table_ptr p = {sizeof gdt - 1, (u32)gdt};
    __asm__ volatile("lgdt %0; ljmp $8, $1f; 1: mov %1, %%ds; mov %1, %%es; mov %1, %%ss" ::"m"(p), "r"(16));
    for (int i = 0; i < 48; i++) {
        u32 a = (u32)isr_stubs + 16 * i;
        idt[i] = (u64)((a & 0xffff0000) | 0x8e00) << 32 | 8 << 16 | (a & 0xffff);
    }
    u32 call = (u32)isr_syscall;
    idt[128] = (u64)((call & 0xffff0000) | 0xee00) << 32 | 8 << 16 | (call & 0xffff); // open to programs
    p = (struct table_ptr){sizeof idt - 1, (u32)idt};
    __asm__ volatile("ltr %w0" ::"r"(0x28));
    __asm__ volatile("lidt %0" ::"m"(p));

    // PIC: move IRQs to vectors 32-47; allow timer, keyboard, cascade, COM1, mouse.
    static const u8 init[][2] = {{0x20, 0x11}, {0xa0, 0x11}, {0x21, 32}, {0xa1, 40}, {0x21, 4},
                                 {0xa1, 2}, {0x21, 1}, {0xa1, 1}, {0x21, 0xe8}, {0xa1, 0xef}};
    for (int i = 0; i < LEN(init); i++) outb(init[i][0], init[i][1]);

    u32 div = 1193182 / 250;
    outb(0x43, 0x34);
    outb(0x40, div & 0xff);
    outb(0x40, div >> 8);

    outb(COM1 + 1, 0);
    outb(COM1 + 3, 0x80);
    outb(COM1, 1); // 115200 baud
    outb(COM1 + 1, 0);
    outb(COM1 + 3, 3);
    outb(COM1 + 2, 7);
    outb(COM1 + 4, 0xb);
    outb(COM1 + 1, 1);
    clock_init();
    __asm__ volatile("sti");
}

// ---- PS/2 -------------------------------------------------------------------
static void ps2_wait(void) { for (int i = 0; i < 20000 && (inb(0x64) & 2); i++) {} }
static int ps2_read(void) {
    for (int i = 0; i < 20000; i++)
        if (inb(0x64) & 1) return inb(0x60);
    return -1;
}
static void ps2_cmd(u8 c) { ps2_wait(); outb(0x64, c); }
static int mouse_cmd(u8 c) {
    ps2_cmd(0xd4);
    ps2_wait();
    outb(0x60, c);
    return ps2_read();
}
void input_init(void) {
    __asm__ volatile("cli");
    while (inb(0x64) & 1) inb(0x60);
    ps2_cmd(0xa8);
    ps2_cmd(0x20);
    int cfg = ps2_read();
    ps2_cmd(0x60);
    ps2_wait();
    outb(0x60, ((cfg < 0 ? 0x40 : cfg) | 3) & ~0x30);
    bool mouse = mouse_cmd(0xf6) == 0xfa;
    if (mouse) {
        static const u8 knock[] = {0xf3, 200, 0xf3, 100, 0xf3, 80, 0xf2}; // enables the wheel
        for (int i = 0; i < LEN(knock); i++) mouse_cmd(knock[i]);
        wheel_mouse = ps2_read() == 3;
        mouse_cmd(0xf4);
    }
    while (inb(0x64) & 1) inb(0x60);
    __asm__ volatile("sti");
    klog("ps2: keyboard%s", !mouse ? "" : wheel_mouse ? ", wheel mouse" : ", mouse");
}

// ---- clock ------------------------------------------------------------------
int tz_minutes;
const char *const month_names[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                     "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
static u8 cmos(u8 r) { outb(0x70, r); return inb(0x71); }
static int days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    int era = y / 400, yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
u32 now_epoch(void) {
    static u32 base, at;
    if (!base) {
        while (cmos(10) & 0x80) {}
        int v[6]; // sec min hour day month year
        static const u8 reg[] = {0, 2, 4, 7, 8, 9};
        for (int i = 0; i < 6; i++) {
            v[i] = cmos(reg[i]);
            if (!(cmos(11) & 4)) v[i] = (v[i] & 15) + (v[i] >> 4) * 10;
        }
        base = days_from_civil(2000 + v[5], v[4], v[3]) * 86400u + v[2] * 3600 + v[1] * 60 + v[0];
        at = ticks_ms;
    }
    return base + (ticks_ms - at) / 1000 + tz_minutes * 60;
}
void to_tm(u32 e, struct tm *t) {
    int days = e / 86400, s = e % 86400;
    t->hour = s / 3600;
    t->min = s / 60 % 60;
    t->sec = s % 60;
    t->wday = (days + 4) % 7;
    int z = days + 719468, era = z / 146097, doe = z - era * 146097;
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    t->day = doy - (153 * mp + 2) / 5 + 1;
    t->mon = mp < 10 ? mp + 3 : mp - 9;
    t->year = yoe + era * 400 + (t->mon <= 2);
}

const char *cpu_vendor(void) {
    static char v[13];
    u32 a = 0, b, c, d;
    __asm__("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    memcpy(v, &b, 4);
    memcpy(v + 4, &d, 4);
    memcpy(v + 8, &c, 4);
    return v;
}
void reboot(void) {
    host_send("reboot", "");
    __asm__ volatile("cli");
    ps2_wait();
    outb(0x64, 0xfe);
    for (;;) __asm__ volatile("hlt");
}
void poweroff(void) {
    clip_reset(&back);
    fill(&back, 0, 0, back.w, back.h, 0);
    const char *msg = "It is now safe to close this tab.";
    text(&back, &F_TEXT, (back.w - text_cols(msg) * F_TEXT.w) / 2, back.h / 2, msg, C_ACCENT);
    flush(0, 0, back.w, back.h);
    host_send("poweroff", "");
    __asm__ volatile("cli");
    outw(0x604, 0x2000); // ACPI power off under QEMU
    for (;;) __asm__ volatile("hlt");
}
