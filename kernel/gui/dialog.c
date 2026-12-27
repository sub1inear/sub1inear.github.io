// Small windows that ask for a name or for a yes.
#include "os.h"

struct ask {
    struct field f;
    char label[120], button[24], context[256];
    bool text;
    void (*done)(const char *context, const char *value);
};
static void finish(Win *w) {
    struct ask *a = w->data;
    if (a->text && !a->f.s[0]) return;
    w->closing = true;
    a->done(a->context, a->f.s);
}
static void draw(Win *w) {
    struct ask *a = w->data;
    fill(&w->s, 0, 0, w->w, w->h, C_BG);
    text(&w->s, &F_TEXT, 20, 18, a->label, C_TEXT);
    if (a->text) ui_field(w, 20, 44, w->w - 40, &a->f, true);
    int bw = ui_button_w(a->button), x = w->w - 20 - bw;
    if (ui_button(w, x, w->h - 44, a->button, true)) finish(w);
    if (ui_button(w, x - 10 - ui_button_w("Cancel"), w->h - 44, "Cancel", false)) w->closing = true;
}
static void key(Win *w, int k) {
    struct ask *a = w->data;
    if (k == '\033') w->closing = true;
    else if (k == '\n') finish(w);
    else if (a->text) field_key(&a->f, k);
}
static void closed(Win *w) { kfree(w->data); }
static void open(const char *title, const char *label, const char *value, const char *button, const char *context,
                 void (*done)(const char *, const char *)) {
    Win *w = win_new(title, "", MAX(360, text_cols(label) * 8 + 40), value ? 134 : 100, draw);
    if (!w) return;
    struct ask *a = kmalloc(sizeof *a);
    strlcpy(a->label, label, sizeof a->label);
    strlcpy(a->button, button, sizeof a->button);
    strlcpy(a->context, context, sizeof a->context);
    if (value) a->text = true, field_set(&a->f, value);
    a->done = done;
    w->data = a;
    w->key = key;
    w->closed = closed;
    w->fixed = true;
    win_place(w, (back.w - w->w) / 2, back.h / 3);
}
void ask_text(const char *title, const char *label, const char *value, const char *context, void (*done)(const char *, const char *)) {
    open(title, label, value, "OK", context, done);
}
void ask_confirm(const char *title, const char *label, const char *button, const char *context, void (*done)(const char *, const char *)) {
    open(title, label, NULL, button, context, done);
}
