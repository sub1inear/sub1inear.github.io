// The Music app: what is in ~/Music, played by /bin/play.
#include "os.h"

#define FOLDER HOME "/Music"
static struct {
    Win *win;
    struct proc *proc; // playing now
    char path[128], title[80];
    int length, scroll, serial; // serial: which song, so that the end of an old one means nothing
    bool paused, next;          // next: it ended by itself
    float bars[32];
} music;

static bool playable(const char *s) { int n = strlen(s); return n > 4 && (!strcmp(s + n - 4, ".wav") || (n > 5 && !strcmp(s + n - 5, ".tune"))); }
bool music_file(struct node *n) { return !n->dir && playable(n->name); }
static void wait_task(void *arg) {
    int mine = music.serial;
    struct proc *p = arg;
    bool ended = !(proc_wait(p) & 127); // and not by a signal
    if (mine == music.serial) music.proc = NULL, music.next = ended;
}
static void stop(void) {
    if (music.proc) {
        proc_signal(music.proc, SIG_KILL);
        proc_signal(music.proc, SIG_CONT);
    }
    music.proc = NULL;
    music.serial++;
    music.next = music.paused = false;
    music.length = 0;
}
static void play(struct node *n) {
    stop();
    fs_path(n, music.path, sizeof music.path);
    strlcpy(music.title, n->name, sizeof music.title);
    if (!audio_present) { toast("There is no sound card."); return; }
    char *argv[] = {"play", "-r", music.path};
    struct file *null = file_node(fs_find(NULL, "/dev/null"), OPEN_READ | OPEN_WRITE), *fds[] = {null, null, null};
    int err;
    music.proc = proc_spawn(fs_find(NULL, "/bin/play"), 3, argv, fs_find(NULL, HOME), NULL, fds, &err);
    file_close(null);
    if (!music.proc) return;
    music.proc->pausable = true;
    task_spawn("music", wait_task, music.proc);
}
void music_playing(int pid, int length, const char *title) { // the player says what it found in the file
    if (!music.proc || music.proc->pid != pid) return;
    music.length = length;
    strlcpy(music.title, title, sizeof music.title);
}
static void step(int by) { // another song from the same folder
    struct node *dir = fs_find(NULL, FOLDER), *list[100];
    int n = 0, at = -1;
    char p[128];
    for (int i = 0; dir && i < dir->nkids && n < LEN(list); i++) {
        if (!music_file(dir->kids[i])) continue;
        fs_path(dir->kids[i], p, sizeof p);
        if (!strcmp(p, music.path)) at = n;
        list[n++] = dir->kids[i];
    }
    if (n) play(list[at < 0 ? 0 : (at + by + n) % n]);
}
static void pause(void) {
    if (!music.proc) { step(0); return; }
    music.paused = !music.paused;
    proc_signal(music.proc, music.paused ? SIG_STOP : SIG_CONT);
}
static void draw(Win *w) {
    Surf *s = &w->s;
    if (music.next) music.next = false, step(1);
    int top = 168, pos = music.proc ? MAX(audio_position(music.proc->pid), 0) : 0;
    w->anim_ms = music.proc && !music.paused ? 50 : 500;
    fill(s, 0, 0, w->w, w->h, C_BG);
    // What is heard right now, as loudness per slice of the last moment.
    bool sounding = audio_playing() && music.proc;
    for (int i = 0, bw = (w->w - 32) / LEN(music.bars); i < LEN(music.bars); i++) {
        int peak = 0, each = AUDIO_WAVE / LEN(music.bars);
        for (int k = i * each; sounding && k < (i + 1) * each; k++) peak = MAX(peak, ABS(audio_wave[k]));
        music.bars[i] = MAX(music.bars[i] * 0.8f, peak / 32768.f);
        int h = 3 + music.bars[i] * 56;
        fill_round(s, 16 + i * bw, 40 - h / 2 + 4, MAX(bw - 3, 2), h, 1, music.proc ? C_ACCENT : C_EDGE);
    }
    text(s, &F_BOLD, 16, 82, *music.title && music.proc ? music.title : "Nothing is playing", music.proc ? C_WHITE : C_DIM);
    if (music.length) {
        textf(s, &F_TEXT, w->w - 16 - 13 * 8, 82, C_DIM, "%2d:%02d / %d:%02d", pos / 60000, pos / 1000 % 60, music.length / 60000, music.length / 1000 % 60);
        ui_bar(w, 16, 106, w->w - 32, 4, pos / (music.length / 100 + 1), C_ACCENT);
    } else ui_bar(w, 16, 106, w->w - 32, 4, 0, C_ACCENT);
    int x = 16;
    if (ui_button(w, x, 124, "Previous", false)) step(-1);
    x += ui_button_w("Previous") + 8;
    const char *label = music.proc && !music.paused ? "Pause" : "Play";
    if (ui_button(w, x, 124, label, true)) pause();
    x += ui_button_w("Pause") + 8;
    if (ui_button(w, x, 124, "Next", false)) step(1);
    x += ui_button_w("Next") + 20;
    if (x + 80 < w->w) {
        int v = ui_slider(w, 1, x, 129, w->w - 24 - x, settings.volume, 0, 100);
        if (v != settings.volume) settings.volume = v, w->dirty = true;
        static bool held;
        if (held && !w->active) settings_save();
        held = w->active == 1;
    }
    struct node *dir = fs_find(NULL, FOLDER);
    int n = 0, room = w->h - top;
    for (int i = 0; dir && i < dir->nkids; i++) n += music_file(dir->kids[i]);
    hline(s, 0, top - 4, w->w, C_RAISED);
    music.scroll = ui_scroll(w, 2, w->w - 10, top, 6, room, music.scroll - w->wheel * 30, n * 28);
    clip_set(s, 0, top, w->w, room);
    int y = top - music.scroll;
    for (int i = 0; dir && i < dir->nkids; i++) {
        struct node *k = dir->kids[i];
        if (!music_file(k)) continue;
        char p[128];
        fs_path(k, p, sizeof p);
        bool on = music.proc && !strcmp(p, music.path);
        if (y > top - 28 && y < w->h && ui_row(w, 0, y, w->w - 14, 28, on) && w->my >= top) play(k);
        text(s, &F_TEXT, 16, y + 5, k->name, on ? C_WHITE : C_TEXT);
        y += 28;
    }
    if (!n) text(s, &F_TEXT, 16, top + 10, "Put .wav and .tune files into ~/Music.", C_DIM);
    clip_reset(s);
}
static void key(Win *w, int k) {
    if (k == ' ') pause();
    if (k == K_RIGHT || k == K_DOWN) step(1);
    if (k == K_LEFT || k == K_UP) step(-1);
    if (k == '\033') w->closing = true;
}
static void closed(Win *w) { (void)w; stop(); music.win = NULL; }
void open_music(void) {
    if (music.win) { win_focus(music.win); return; }
    if (!(music.win = win_new("music", "", 420, 380, draw))) return;
    music.win->key = key;
    music.win->closed = closed;
    music.win->watches = true;
}
void open_music_file(struct node *n) { open_music(); if (music.win) play(n); }
