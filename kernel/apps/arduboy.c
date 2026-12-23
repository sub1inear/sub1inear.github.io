// The real Arduboy games, running in the Ardens emulator. This kernel does not
// emulate an AVR; it owns the window and tells the web page where its contents
// are, and the page puts Ardens there (see embed_sync in gui/wm.c).
#include "os.h"

#define BAR 36
struct game { const char *id, *title, *repo, *keys; };
static const struct game games[] = {
    {"rift", "laser tag", "https://github.com/sub1inear/rift", "arrows move   A or Z = A   S or X = B"},
    {"ardudemon", "dungeon crawler", "https://github.com/sub1inear/ardudemon", "arrows move   A or Z = A   S or X = B"},
};
static void draw(Win *w) {
    const struct game *g = w->data;
    Surf *s = &w->s;
    int h = w->h - BAR, mid = h / 2 - 9;
    w->embed_h = h;
    fill(s, 0, 0, w->w, h, 0x000000);
    // Seen while another window is in front, or when there is no web page.
    const char *msg = host_present ? "Click to play" : "This game runs in the web version.";
    text(s, &F_TEXT, (w->w - text_cols(msg) * 8) / 2, mid, msg, C_DIM);
    fill(s, 0, h, w->w, BAR, C_BG);
    int bw = ui_button_w("Source");
    if (text_cols(g->keys) * 8 + bw + 40 < w->w) text(s, &F_TEXT, 12, h + 9, g->keys, C_DIM);
    if (ui_button(w, w->w - bw - 20, h + 4, "Source", false)) open_url(g->repo);
}
static void open_game(const struct game *g) {
    for (int i = 0; i < nwins; i++) // one copy of each: they share a save file
        if (wins[i]->embed && !strcmp(wins[i]->embed, g->id)) {
            win_focus(wins[i]);
            return;
        }
    bool wide = back.w > 800;
    int k = wide ? MIN(5, (back.h - 120) / 64) : 1; // a multiple of 128x64 stays sharp
    Win *w = win_new(g->id, g->title, wide ? 128 * k : back.w, wide ? 64 * k + BAR : back.w + BAR, draw);
    if (!w) return;
    w->data = (void *)g;
    w->embed = g->id;
    w->embed_h = w->h - BAR;
}
void open_rift(void) { open_game(&games[0]); }
void open_ardudemon(void) { open_game(&games[1]); }
