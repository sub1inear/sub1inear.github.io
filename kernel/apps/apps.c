// What "open NAME" can open. The icons are files in ~/Desktop that say so.
#include "os.h"

static void open_term(void) { term_open(90, 26, NULL); }
static void open_about(void) { open_reader(HOME "/about.md", "about", NULL); }
static void open_projects(void) { open_reader(HOME "/projects", "projects", NULL); }
static void open_blog(void) { open_reader(HOME "/blog", "blog", NULL); }
static void open_timeline(void) { open_reader(HOME "/timeline.md", "timeline", NULL); }
static void open_home(void) { open_files(HOME); }

const struct app apps[] = {
    {"term", "a shell with pipes and files", open_term},
    {"about", "who made this", open_about},
    {"projects", "things I have built", open_projects},
    {"blog", "every post from the old site", open_blog},
    {"timeline", "how it all happened", open_timeline},
    {"browser", "read Wikipedia and open web pages", open_browser},
    {"search", "race linear against binary search", open_search},
    {"rift", "play Rift, my laser tag game", open_rift},
    {"ardudemon", "play ArduDemon, my dungeon crawler", open_ardudemon},
    {"dungeon", "how ArduDemon builds its levels", open_dungeon},
    {"monitor", "tasks, windows and memory", open_monitor},
    {"calc", "calculator", open_calc},
    {"music", "play music", open_music},
    {"paint", "draw pictures", open_paint},
    {"files", "look through the files", open_home},
    {"settings", "colors, clock, storage", open_settings},
};
const int napps = LEN(apps);

bool app_open(const char *name) {
    for (int i = 0; i < napps; i++)
        if (!strcmp(apps[i].name, name)) {
            apps[i].open();
            return true;
        }
    return false;
}
