// The list of apps. Add an entry here to put a new one on the desktop.
#include "os.h"

static void open_term(void) { term_open(90, 26, NULL); }
static void open_about(void) { open_reader(HOME "/about.md", "about", NULL); }
static void open_projects(void) { open_reader(HOME "/projects", "projects", NULL); }
static void open_blog(void) { open_reader(HOME "/blog", "blog", NULL); }
static void open_timeline(void) { open_reader(HOME "/timeline.md", "timeline", NULL); }

const struct app apps[] = {
    {"term", "Terminal", ">_", "a shell with pipes and files", open_term},
    {"about", "About", "hi", "who made this", open_about},
    {"projects", "Projects", "{}", "things I have built", open_projects},
    {"blog", "Blog", "Aa", "every post from the old site", open_blog},
    {"timeline", "Timeline", "├●", "how it all happened", open_timeline},
    {"browser", "Browser", "<>", "read Wikipedia and open web pages", open_browser},
    {"search", "Search", "lg", "race linear against binary search", open_search},
    {"rift", "Rift", "3D", "play Rift, my laser tag game", open_rift},
    {"ardudemon", "ArduDemon", "AD", "play ArduDemon, my dungeon crawler", open_ardudemon},
    {"dungeon", "Dungeon", "▓░", "how ArduDemon builds its levels", open_dungeon},
    {"monitor", "Monitor", "%", "tasks, windows and memory", open_monitor},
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
