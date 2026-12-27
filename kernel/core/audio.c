// Sound: a Sound Blaster 16 that plays what programs write to /dev/audio, as
// 16-bit stereo at 44100 Hz. Everyone who opens it is heard; we do the mixing.
#include "os.h"

#define SB 0x220
#define IRQ 5
#define HALF AUDIO_WAVE // stereo frames: the card plays one half while we fill the other
#define RING 65536
struct voice {
    struct voice *next;
    int pid;
    u8 *ring;
    u32 r, w, frames; // frames played so far
    bool closed;
};
bool audio_present;
short audio_wave[HALF]; // what was played last, for drawing
static struct voice *voices;
static short dma[2][HALF * 2] __attribute__((aligned(16384))); // must not cross a multiple of 128 KiB
static bool running;
static int half, quiet;

static bool dsp(u8 v) {
    for (int i = 0; i < 10000; i++) if (!(inb(SB + 12) & 0x80)) { outb(SB + 12, v); return true; }
    return false;
}
static bool dsp_reset(void) {
    outb(SB + 6, 1);
    for (int i = 0; i < 100; i++) inb(SB + 6);
    outb(SB + 6, 0);
    for (int i = 0; i < 10000; i++) if (inb(SB + 14) & 0x80) return inb(SB + 10) == 0xaa;
    return false;
}
static void mix_half(int h) {
    int volume = settings.volume * settings.volume; // ears are not linear
    bool any = false;
    for (int i = 0; i < HALF; i++) {
        int l = 0, r = 0;
        for (struct voice *v = voices; v; v = v->next) {
            if (v->w - v->r < 4) continue;
            short *at = (short *)(v->ring + v->r % RING);
            l += at[0];
            r += at[1];
            v->r += 4;
            v->frames++;
            any = true;
        }
        l = CLAMP(l, -32768, 32767);
        r = CLAMP(r, -32768, 32767);
        audio_wave[i] = (l + r) / 2;
        dma[h][i * 2] = l * volume / 10000;
        dma[h][i * 2 + 1] = r * volume / 10000;
    }
    quiet = any ? 0 : quiet + 1;
}
static void start(void) {
    if (running) return;
    __asm__ volatile("cli");
    dsp_reset();
    half = quiet = 0;
    mix_half(0);
    mix_half(1);
    u32 at = (u32)dma >> 1; // the 16-bit channels count in words
    outb(0xd4, 5); // channel 5: stop, set up, go
    outb(0xd8, 0);
    outb(0xd6, 0x59); // reads memory, over and over
    outb(0xc4, at);
    outb(0xc4, at >> 8);
    outb(0x8b, (u32)dma >> 16);
    outb(0xc6, (HALF * 4 - 1) & 255);
    outb(0xc6, (HALF * 4 - 1) >> 8);
    outb(0xd4, 1);
    dsp(0x41);
    dsp(44100 >> 8);
    dsp(44100 & 255);
    dsp(0xb6); // 16-bit output, over and over
    dsp(0x30); // signed, stereo
    dsp((HALF * 2 - 1) & 255);
    dsp((HALF * 2 - 1) >> 8);
    running = true;
    __asm__ volatile("sti");
}
void audio_irq(int irq) {
    if (irq != IRQ || !audio_present) return;
    outb(SB + 4, 0x82);
    if (!(inb(SB + 5) & 2) && !running) return;
    inb(SB + 15);
    if (!running) return;
    mix_half(half);
    half ^= 1;
    for (struct voice *v = voices; v; v = v->next) wakeup(v);
    if (quiet > 4) { // nothing to play: leave the card alone
        dsp(0xd5);
        running = false;
    }
}
void audio_init(void) {
    if (!dsp_reset()) return;
    dsp(0xe1);
    int major = 0;
    for (int i = 0; i < 10000 && !(inb(SB + 14) & 0x80); i++) {}
    major = inb(SB + 10);
    inb(SB + 10);
    if (major < 4) return; // too old for 16 bits
    outb(SB + 4, 0x80);
    outb(SB + 5, 2); // interrupt 5
    outb(SB + 4, 0x81);
    outb(SB + 5, 0x22); // channels 1 and 5
    audio_present = true;
    irq_enable(IRQ);
    klog("sound: sb16");
}
static void tidy(void) { // forgets voices that were closed and have been heard to the end
    __asm__ volatile("cli");
    for (struct voice **p = &voices; *p;) {
        struct voice *v = *p;
        if (v->closed && v->w - v->r < 4) {
            *p = v->next;
            kfree(v->ring);
            kfree(v);
        } else p = &v->next;
    }
    __asm__ volatile("sti");
}
struct voice *audio_open(int pid) {
    tidy();
    struct voice *v = kmalloc(sizeof *v);
    v->ring = kmalloc(RING);
    v->pid = pid;
    __asm__ volatile("cli");
    v->next = voices;
    voices = v;
    __asm__ volatile("sti");
    return v;
}
int audio_write(struct voice *v, const u8 *b, u32 n) {
    for (u32 k = 0; k < n;) {
        if (v->w - v->r == RING) {
            start();
            if (!wait_on(v)) return k ? (int)k : -E_RESTART;
            continue;
        }
        v->ring[v->w % RING] = b[k++];
        __asm__ volatile("" ::: "memory"); // the byte first, then the news of it
        v->w++;
    }
    if (v->w - v->r >= HALF * 4 * 4) start(); // with some to spare: the first two halves go at once
    return n;
}
void audio_close(struct voice *v) {
    v->closed = true;
    if (v->w - v->r >= 4) start();
    else tidy();
}
bool audio_playing(void) { return running && !quiet; }
int audio_position(int pid) { // milliseconds that a program has been heard for, or -1
    for (struct voice *v = voices; v; v = v->next) if (v->pid == pid) return v->frames / 441 * 10;
    return -1;
}
