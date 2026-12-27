// Plays .wav files, and .tune files: music written down as text.
//
//   title Ode to Joy
//   tempo 120               beats a minute
//   voice lead square 60    a name, an instrument, how loud (0-100)
//   lead: =0.5 e5 e5 f5 g5*2 - c4+e4+g4
//
// A note is a letter, # or b, and an octave; *2 makes it two beats long, and
// =0.5 sets the length of those after it. - is a rest, + makes a chord, and
// [ ... ]x3 repeats. Lines of one voice follow each other. For the instrument
// "drums" the notes are k (kick), s (snare) and h (hat).
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "sys.h"

#define RATE 44100
static FILE *out;
static const char *name;
static int fail(const char *why) { fflush(stdout); fprintf(stderr, "play: %s: %s\n", name, why); return 1; }
static void *need(void *p) { if (!p) fprintf(stderr, "play: out of memory\n"), exit(1); return p; }

// ---- output --------------------------------------------------------------------------------
static short block[1024 * 2];
static int filled;
static unsigned long done, length; // frames
static int shown, report;
static void announce(const char *title) { // to the Music window, or to whoever is watching
    char ms[16], reply[8];
    done = 0;
    sprintf(ms, "%lu", length / 441 * 10);
    char *argv[] = {"music", "--playing", ms, (char *)title, NULL};
    if (report) sys(control, argv, reply, sizeof reply);
    else printf("%s\n", title);
    fflush(stdout);
}
static int flush_block(void) {
    if (filled && fwrite(block, 4, filled, out) != (size_t)filled) return 0;
    done += filled;
    filled = 0;
    if (!report && isatty(1) && shown != (int)(done / RATE)) {
        shown = done / RATE;
        int all = (length + RATE / 2) / RATE;
        printf("\r%d:%02d of %d:%02d", shown / 60, shown % 60, all / 60, all % 60);
        fflush(stdout);
    }
    return 1;
}
static int put(int l, int r) {
    block[filled * 2] = l < -32768 ? -32768 : l > 32767 ? 32767 : l;
    block[filled * 2 + 1] = r < -32768 ? -32768 : r > 32767 ? 32767 : r;
    return ++filled < 1024 || flush_block();
}

// ---- .wav -------------------------------------------------------------------------------------
static unsigned get(const unsigned char *b, int n) { unsigned v = 0; while (n--) v = v << 8 | b[n]; return v; }
static int play_wav(FILE *f, const char *title) {
    unsigned char h[40];
    int channels = 0, bits = 0;
    unsigned rate = 0, size = 0;
    if (fread(h, 1, 12, f) != 12 || memcmp(h + 8, "WAVE", 4)) return fail("not a WAV file");
    for (;;) { // chunks, until the one with the sound
        if (fread(h, 1, 8, f) != 8) return fail("there is no sound in it");
        size = get(h + 4, 4);
        if (!memcmp(h, "data", 4)) break;
        unsigned take = !memcmp(h, "fmt ", 4) ? (size < sizeof h ? size : sizeof h) : 0;
        if (take) {
            if (take < 16 || fread(h, 1, take, f) != take) return fail("broken");
            int kind = get(h, 2);
            channels = get(h + 2, 2), rate = get(h + 4, 4), bits = get(h + 14, 2);
            if ((kind != 1 && kind != 0xfffe) || channels < 1 || channels > 8 || rate < 1000 || rate > 400000 || bits % 8 || bits < 8 || bits > 32)
                return fail("only plain, uncompressed sound works");
        }
        for (unsigned skip = size - take + (size & 1); skip; skip--) if (getc(f) == EOF) return fail("broken");
    }
    if (!channels) return fail("broken");
    int bytes = bits / 8, frame = bytes * channels;
    unsigned frames = size / frame, step = (unsigned)((double)rate / RATE * 65536 + 0.5), at = 0;
    length = (unsigned long)((double)frames * RATE / rate);
    announce(title);
    int now[2] = {0, 0}, next[2] = {0, 0}, left = frames;
    unsigned char b[32];
    for (int i = 0; i < 2; i++, at = 65536)
        for (; at >= 65536 || i == 0; at -= 65536) {
            now[0] = next[0], now[1] = next[1];
            if (left > 0 && fread(b, 1, frame, f) == (size_t)frame) {
                for (int c = 0; c < 2; c++) {
                    const unsigned char *p = b + (c < channels ? c : 0) * bytes;
                    next[c] = bytes == 1 ? (*p - 128) << 8 : (short)get(p + bytes - 2, 2);
                }
                left--;
            } else { next[0] = next[1] = 0; left--; }
            if (i == 0) break;
            while (at - 65536 < 65536) { // between this frame and the next
                unsigned part = at - 65536;
                if (left < -1) return flush_block() ? 0 : fail("could not play on");
                if (!put(now[0] + (int)((next[0] - now[0]) * (long)(part >> 2) / 16384), now[1] + (int)((next[1] - now[1]) * (long)(part >> 2) / 16384))) return fail("could not play on");
                at += step;
            }
        }
    return 0;
}

// ---- .tune ------------------------------------------------------------------------------------------
enum { SQUARE, TRIANGLE, SAW, SINE, PIANO, ORGAN, DRUMS, NKINDS };
static const char *const kinds[] = {"square", "triangle", "saw", "sine", "piano", "organ", "drums"};
#define TABLE 1024
static short tables[NKINDS][TABLE];
struct event { unsigned start, frames; int key; }; // key: half tones from C0, or the drum
struct part { char name[20]; int kind, loud, n, cap; struct event *e; double at, beat; };
static struct part parts[12];
static int nparts;
static double tempo;

static void make_tables(void) {
    static const double harmonics[][8] = {
        [SQUARE] = {1, 0, 1 / 3., 0, 1 / 5., 0, 1 / 7.}, [TRIANGLE] = {1, 0, -1 / 9., 0, 1 / 25., 0, -1 / 49.}, [SAW] = {1, 1 / 2., 1 / 3., 1 / 4., 1 / 5., 1 / 6., 1 / 7., 1 / 8.},
        [SINE] = {1}, [PIANO] = {1, 0.55, 0.3, 0.22, 0.1, 0.07, 0.03, 0.02}, [ORGAN] = {1, 0.7, 0, 0.5, 0, 0, 0, 0.3}};
    for (int k = 0; k < DRUMS; k++) {
        double v[TABLE], top = 0;
        for (int i = 0; i < TABLE; i++) {
            v[i] = 0;
            for (int h = 0; h < 8; h++) if (harmonics[k][h]) v[i] += harmonics[k][h] * sin(2 * 3.14159265358979 * i * (h + 1) / TABLE);
            if (fabs(v[i]) > top) top = fabs(v[i]);
        }
        for (int i = 0; i < TABLE; i++) tables[k][i] = v[i] / top * 32767;
    }
}
static const char *notes(struct part *p, const char *s, int depth) { // returns where it stopped; NULL: it makes no sense
    while (*s) {
        if (isspace((unsigned char)*s) || *s == '|') { s++; continue; }
        if (*s == ']') return depth ? s : NULL;
        if (*s == '[') {
            const char *end = notes(p, s + 1, depth + 1);
            if (!end || *end != ']' || depth > 4) return NULL;
            int times = 2;
            char *after = (char *)end + 1;
            if (*after == 'x') times = strtol(after + 1, &after, 10);
            if (times < 1 || times > 100) return NULL;
            while (--times) if (!notes(p, s + 1, depth + 1)) return NULL;
            s = after;
            continue;
        }
        char *end;
        if (*s == '=') {
            p->beat = strtod(s + 1, &end);
            if (end == s + 1 || p->beat <= 0 || p->beat > 64) return NULL;
            s = end;
            continue;
        }
        int keys[8], n = 0;
        if (*s == '-') s++;
        else for (;;) {
            static const signed char tones[] = {9, 11, 0, 2, 4, 5, 7}; // a to g
            if (n == 8) return NULL;
            if (p->kind == DRUMS) {
                const char *d = strchr("ksh", *s);
                if (!*s || !d) return NULL;
                keys[n++] = *s++;
            } else {
                if (*s < 'a' || *s > 'g') return NULL;
                int key = tones[*s++ - 'a'];
                if (*s == '#') key++, s++;
                else if (*s == 'b') key--, s++;
                if (*s < '0' || *s > '8') return NULL;
                keys[n++] = key + 12 * (*s++ - '0');
            }
            if (*s != '+') break;
            s++;
        }
        double beats = p->beat;
        if (*s == '*') {
            beats = strtod(s + 1, &end);
            if (end == s + 1 || beats <= 0 || beats > 64) return NULL;
            s = end;
        }
        if (*s && !isspace((unsigned char)*s) && *s != ']' && *s != '|') return NULL;
        double unit = 60. / tempo * RATE;
        for (int i = 0; i < n; i++) {
            if (p->n == 20000) return NULL;
            if (p->n == p->cap) p->e = need(realloc(p->e, (p->cap = p->cap * 2 + 64) * sizeof *p->e));
            p->e[p->n++] = (struct event){(unsigned)(p->at * unit), (unsigned)(beats * unit), keys[i]};
        }
        p->at += beats;
        if (p->at * unit > 3600. * RATE) return NULL; // an hour is enough
    }
    return depth ? NULL : s;
}
struct sound { int kind, loud, key, on; unsigned phase, step, age, frames, end; int level; };
static struct sound sounds[24];
static int by_start(const void *a, const void *b) {
    const struct { struct event e; int part; } *x = a, *y = b;
    return x->e.start < y->e.start ? -1 : x->e.start > y->e.start;
}
static int play_tune(FILE *f, const char *file) {
    static struct { struct event e; int part; } *all;
    static char line[4096];
    char title[80], why[64];
    snprintf(title, sizeof title, "%s", file);
    for (int i = 0; i < nparts; i++) free(parts[i].e);
    memset(parts, 0, sizeof parts);
    memset(sounds, 0, sizeof sounds);
    nparts = 0;
    tempo = 120;
    if (!tables[SINE][TABLE / 4]) make_tables();
    for (int n = 1; fgets(line, sizeof line, f); n++) {
        char word[20], kind[20];
        int loud = 60, used = 0;
        char *p = line + strspn(line, " \t");
        p[strcspn(p, "\r\n")] = 0;
        sprintf(why, "line %d makes no sense", n);
        if (!*p || (*p == '#')) continue;
        if (!strncmp(p, "title ", 6)) { snprintf(title, sizeof title, "%s", p + 6); continue; }
        if (!strncmp(p, "tempo ", 6)) {
            tempo = atof(p + 6);
            if (tempo < 20 || tempo > 600 || nparts) return fail(nparts ? "the tempo has to come before the voices" : why);
            continue;
        }
        if (sscanf(p, "voice %19s %19s %d", word, kind, &loud) >= 2) {
            struct part *q = &parts[nparts];
            if (nparts == 12 || loud < 0 || loud > 100) return fail(why);
            for (q->kind = 0; q->kind < NKINDS && strcmp(kinds[q->kind], kind); q->kind++) {}
            if (q->kind == NKINDS) return fail(why);
            strcpy(q->name, word);
            q->loud = loud;
            q->beat = 1;
            nparts++;
            continue;
        }
        if (sscanf(p, "%19[^: ]:%n", word, &used) != 1 || !used) return fail(why);
        int i = 0;
        while (i < nparts && strcmp(parts[i].name, word)) i++;
        if (i == nparts || !notes(&parts[i], p + used, 0)) return fail(why);
    }
    int total = 0, k = 0;
    for (int i = 0; i < nparts; i++) total += parts[i].n;
    if (!total) return fail("there are no notes in it");
    free(all);
    all = need(malloc(total * sizeof *all));
    length = 0;
    for (int i = 0; i < nparts; i++)
        for (int j = 0; j < parts[i].n; j++) {
            all[k].e = parts[i].e[j];
            all[k++].part = i;
            if (all[k - 1].e.start + all[k - 1].e.frames > length) length = all[k - 1].e.start + all[k - 1].e.frames;
        }
    length += RATE / 2; // let the last one fade
    qsort(all, total, sizeof *all, by_start);
    announce(title);
    unsigned noise = 1;
    k = 0;
    for (unsigned long t = 0; t < length; t++) {
        while (k < total && all[k].e.start <= t) { // a free sound, or the one that is nearly over
            struct sound *s = sounds;
            for (int i = 0; i < 24; i++) {
                if (!sounds[i].on) { s = &sounds[i]; break; }
                if (sounds[i].level < s->level) s = &sounds[i];
            }
            struct part *q = &parts[all[k].part];
            *s = (struct sound){.kind = q->kind, .loud = q->loud, .key = all[k].e.key, .on = 1, .frames = all[k].e.frames, .level = 1 << 20};
            s->step = (unsigned)(16.351597831287414 * pow(2, s->key / 12.) / RATE * 4294967296.);
            k++;
        }
        int l = 0;
        for (struct sound *s = sounds; s < sounds + 24; s++) {
            if (!s->on) continue;
            int v;
            if (s->kind == DRUMS) {
                noise = noise * 1664525 + 1013904223;
                if (s->key == 'k') { s->phase += 5000000 + (s->level << 2) * 2; v = tables[SINE][s->phase >> 22]; }
                else v = (int)noise >> 17;
                if (!(s->age & 63)) s->level -= s->level >> (s->key == 'h' ? 4 : 5);
            } else {
                v = tables[s->kind][s->phase >> 22];
                s->phase += s->step;
                if (!(s->age & 63)) {
                    if (s->age >= s->frames) s->level -= (s->level >> 4) + 256; // let go
                    else if (s->kind == PIANO) s->level -= s->level >> 10;
                    else if (s->kind != ORGAN && s->level > 700000) s->level -= s->level >> 8;
                }
            }
            v = v * (s->level >> 10) >> 10;
            if (s->age < 128 && s->kind != DRUMS) v = v * (int)s->age >> 7; // no click at the start
            l += v * s->loud / 256;
            s->age++;
            if (s->level < 2000) s->on = 0;
        }
        if (!put(l, l)) return fail("could not play on");
    }
    return flush_block() ? 0 : fail("could not play on");
}

static void wav_header(FILE *f, unsigned bytes) {
    unsigned char h[44] = "RIFF....WAVEfmt \x10\0\0\0\1\0\2\0....\x10\xb1\2\0\4\0\x10\0data";
    unsigned v[][2] = {{4, bytes + 36}, {24, RATE}, {40, bytes}};
    for (int i = 0; i < 3; i++) for (int k = 0; k < 4; k++) h[v[i][0] + k] = v[i][1] >> k * 8;
    fwrite(h, 1, 44, f);
}
int main(int argc, char **argv) {
    const char *to = NULL;
    int i = 1, r = 0;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "-r")) report = 1; // for the Music window
        else if (!strcmp(argv[i], "-o") && i + 1 < argc) to = argv[++i];
        else i = argc;
    }
    if (i >= argc || (to && argc - i > 1)) {
        printf("usage: play [-o OUT.wav] FILE...\n       play .wav and .tune files, or turn one into a .wav\n");
        return 2;
    }
    out = fopen(to ? to : "/dev/audio", "wb");
    if (!out) { name = to ? to : "/dev/audio"; return fail(strerror(errno)); }
    if (to) wav_header(out, 0);
    for (; i < argc; i++) {
        name = argv[i];
        const char *slash = strrchr(name, '/'), *base = slash ? slash + 1 : name;
        FILE *f = fopen(name, "rb");
        if (!f) { r = fail(strerror(errno)); continue; }
        int c = getc(f);
        ungetc(c, f);
        length = done = 0;
        filled = 0;
        shown = -1;
        r |= c == 'R' ? play_wav(f, base) : play_tune(f, base);
        fclose(f);
        if (!report && isatty(1)) printf("\n");
    }
    if (to) { fseek(out, 0, SEEK_SET); wav_header(out, done * 4); }
    if (fclose(out) && !r) return fail(strerror(errno));
    return r;
}
