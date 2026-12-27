// Choices that last. They live in ~/.settings as plain "name value" lines, so
// the Settings app, an editor or a script can all change them.
#include "os.h"

#define PATH HOME "/.settings"
struct settings settings;
u32 accent = 0xe87932, accent_dim = 0x9e451c, accent_hot = 0xf59450;
const struct accent accents[] = {
    {"Orange", 0xe87932, 0x9e451c, 0xf59450}, {"Green", 0x3db74e, 0x1f6b2b, 0x62d072}, {"Blue", 0x4c8fdb, 0x27548a, 0x73adf0},
    {"Purple", 0xb57edc, 0x6c4588, 0xcb9cec}, {"Teal", 0x43b5ab, 0x24706a, 0x69d1c8},  {"Red", 0xd95f4b, 0x8a3527, 0xf07f6c},
    {"Yellow", 0xe8c04a, 0x8f7326, 0xffdc73}, {"Gray", 0xb9b8b4, 0x5c6066, 0xe4e2de},
};
const int naccents = LEN(accents);
static int page_tz; // what the web page says

static void apply(void) {
    const struct accent *a = &accents[settings.accent];
    accent = a->main;
    accent_dim = a->dim;
    accent_hot = a->hot;
    tz_minutes = settings.tz_manual ? settings.tz : page_tz;
    desktop_restyle();
}
void settings_load(void) {
    struct settings s = {.wallpaper = "curve", .doodles = true, .volume = 70};
    struct node *n = fs_find(NULL, PATH);
    char *text = n && !n->dir ? fs_read(n, NULL) : NULL;
    for (char *p = text; p && *p;) {
        char *end = p, *v;
        while (*end && *end != '\n') end++;
        char stop = *end;
        *end = 0;
        if ((v = strchr(p, ' '))) {
            *v++ = 0;
            if (!strcmp(p, "clock")) s.clock12 = atoi(v) == 12;
            else if (!strcmp(p, "seconds")) s.seconds = !strcmp(v, "on");
            else if (!strcmp(p, "timezone")) s.tz_manual = strcmp(v, "auto") != 0, s.tz = s.tz_manual ? CLAMP(atoi(v), -720, 840) : 0;
            else if (!strcmp(p, "doodles")) s.doodles = !strcmp(v, "on");
            else if (!strcmp(p, "volume")) s.volume = CLAMP(atoi(v), 0, 100);
            else if (!strcmp(p, "search")) { for (int i = 0; i < nengines; i++) if (!strcmp(v, engines[i].name)) s.engine = i; }
            else if (!strcmp(p, "wallpaper")) strlcpy(s.wallpaper, v, sizeof s.wallpaper);
            else if (!strcmp(p, "accent"))
                for (int i = 0; i < naccents; i++) if (!strcmp(v, accents[i].name)) s.accent = i;
        }
        p = stop ? end + 1 : end;
    }
    kfree(text);
    if (!memcmp(&s, &settings, sizeof s)) return;
    settings = s;
    apply();
}
void settings_save(void) {
    char b[400], tz[16] = "auto";
    if (settings.tz_manual) snprintf(tz, sizeof tz, "%d", settings.tz);
    int n = snprintf(b, sizeof b, "clock %d\nseconds %s\ntimezone %s\naccent %s\nwallpaper %s\nsearch %s\ndoodles %s\nvolume %d\n", settings.clock12 ? 12 : 24,
                     settings.seconds ? "on" : "off", tz, accents[settings.accent].name, settings.wallpaper,
                     engines[settings.engine].name, settings.doodles ? "on" : "off", settings.volume);
    struct node *f = fs_create(NULL, PATH, false);
    if (!f || !fs_write(f, b, n, false)) toast("Could not save the settings.");
    apply();
}
void settings_page_tz(int minutes) {
    page_tz = minutes;
    if (!settings.tz_manual) tz_minutes = minutes;
}
void format_clock(char *b, int cap, u32 epoch, bool seconds) {
    struct tm t;
    char s[4] = "";
    to_tm(epoch, &t);
    if (seconds) snprintf(s, sizeof s, ":%02d", t.sec);
    if (settings.clock12) snprintf(b, cap, "%d:%02d%s %s", (t.hour + 11) % 12 + 1, t.min, s, t.hour < 12 ? "AM" : "PM");
    else snprintf(b, cap, "%02d:%02d%s", t.hour, t.min, s);
}
