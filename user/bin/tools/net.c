// Programs for the network.
#include <net.h>
#include <signal.h>
#include "tools.h"

static bool on_page(void) { char b[16]; return !net_info("host", b, sizeof b) && !strcmp(b, "page"); }
static int number(const char *s, int max) {
    char *end;
    long v = strtol(s, &end, 10);
    if (end == s || *end || v < 0 || v > max) usage();
    return v;
}
static int copy(int from, int to) {
    char b[4096];
    int n;
    while ((n = read(from, b, sizeof b)) > 0) if (write(to, b, n) != n) return -1;
    return n;
}

int t_net(int argc, char **argv) {
    (void)argv;
    if (argc > 1) usage();
    FILE *f = fopen("/proc/net", "r");
    if (!f) return fail("/proc/net");
    bool sockets = false;
    for (char *l; (l = get_line(f));) {
        char *rest = strchr(l, ' ');
        if (!rest) continue;
        *rest++ = 0;
        if (!strcmp(l, "host")) continue;
        if (!strcmp(l, "tcp") || !strcmp(l, "udp") || !strcmp(l, "icmp")) {
            char *far = strchr(rest, ' '), *state = far ? strchr(far + 1, ' ') : NULL;
            if (!state) continue;
            *far++ = *state++ = 0;
            if (!sockets) printf("\n%-6s%-8s%-24s%s\n", "", "port", "with", "state");
            sockets = true;
            printf("%-6s%-8s%-24s%s\n", l, rest, strcmp(far, "0.0.0.0:0") ? far : "-", state);
        } else printf("%-10s%s\n", l, rest);
    }
    fclose(f);
    return 0;
}
int t_dns(int argc, char **argv) {
    if (argc < 2) usage();
    int r = 0;
    for (int i = 1; i < argc; i++) {
        unsigned ip;
        if (net_lookup(argv[i], &ip)) r = fail(argv[i]);
        else printf("%s %s\n", argv[i], net_name(ip));
    }
    return r;
}

static volatile sig_atomic_t stop;
static void on_int(int sig) { (void)sig; stop = 1; }
int t_ping(int argc, char **argv) {
    char *values[26] = {0};
    int count = options(&argc, &argv, "c:", values) ? number(values['c' - 'a'], 1000000) : 4, got = 0, sent = 0;
    if (argc != 2) usage();
    struct net_addr to = {0, 0}, from;
    if (net_lookup(argv[1], &to.ip)) return fail(argv[1]);
    int fd = icmp_open();
    if (fd < 0) return fail("socket");
    signal(SIGINT, on_int);
    printf("%s is %s\n", argv[1], net_name(to.ip));
    if (on_page() && to.ip >> 24 != 127) printf("(Web pages cannot send pings, so the page itself answers.)\n");
    unsigned long low = ~0ul, high = 0, sum = 0;
    while (sent < count && !stop) {
        unsigned char b[64] = {8}, r[128];
        for (int i = 8; i < 64; i++) b[i] = i;
        b[6] = ++sent >> 8, b[7] = sent;
        unsigned long start = ticks(), took;
        if (net_send(fd, b, sizeof b, to) < 0) return fail(argv[1]);
        bool back = false;
        while (!back && !stop && (took = ticks() - start) < 1000) {
            net_timeout(fd, 1000 - took);
            int n = net_receive(fd, r, sizeof r, &from);
            back = n == 64 && from.ip == to.ip && r[6] == b[6] && r[7] == b[7] && !memcmp(r + 8, b + 8, 56);
        }
        if (stop) break;
        took = ticks() - start;
        if (back) {
            got++;
            sum += took;
            if (took < low) low = took;
            if (took > high) high = took;
            printf("%d: answer after %lu ms\n", sent, took);
        } else printf("%d: no answer\n", sent);
        fflush(stdout);
        if (sent < count && took < 1000) msleep(1000 - took);
    }
    printf("%d of %d came back", got, sent);
    if (got) printf(", in %lu to %lu ms, %lu on average", low, high, sum / got);
    printf("\n");
    return !got;
}

int t_nc(int argc, char **argv) {
    unsigned flags = options(&argc, &argv, "l", NULL);
    int fd;
    if (flags) {
        if (argc != 2) usage();
        int l = tcp_listen(number(argv[1], 65535));
        if (l < 0) return fail(argv[1]);
        if ((fd = tcp_accept(l, NULL)) < 0) return fail("accept");
        close(l);
    } else {
        if (argc != 3) usage();
        if ((fd = tcp_connect(argv[1], number(argv[2], 65535))) < 0) return fail(argv[1]);
    }
    int child = fork();
    if (child < 0) return fail("fork");
    if (!child) { // what is typed goes out, while the other half prints what comes in
        signal(SIGPIPE, SIG_IGN);
        copy(0, fd);
        net_finish(fd);
        _exit(0);
    }
    int r = copy(fd, 1);
    if (r) fail("connection");
    if (r || isatty(0)) kill(child, SIGTERM); // otherwise there may be more to send
    waitpid(child, NULL, 0);
    return !!r;
}

// ---- wget ----------------------------------------------------------------------------------
struct url { bool secure; char host[128], path[1024]; int port; };
static bool parse(const char *s, struct url *u) {
    u->secure = !strncmp(s, "https://", 8);
    if (u->secure) s += 8;
    else if (!strncmp(s, "http://", 7)) s += 7;
    else if (strstr(s, "://")) return false;
    int n = strcspn(s, ":/?#");
    if (!n || n >= (int)sizeof u->host) return false;
    memcpy(u->host, s, n);
    u->host[n] = 0;
    s += n;
    u->port = u->secure ? 443 : 80;
    if (*s == ':') {
        char *end;
        long p = strtol(s + 1, &end, 10);
        if (p < 1 || p > 65535 || (*end && !strchr("/?#", *end))) return false;
        u->port = p;
        s = end;
    }
    n = strcspn(s, "#");
    if (n + 2 > (int)sizeof u->path) return false;
    snprintf(u->path, sizeof u->path, "%s%.*s", *s == '/' ? "" : "/", n, s);
    for (char *p = u->path; *p; p++) if (*p <= ' ') return false;
    return true;
}
static char *header(char *line, const char *name) { // the value, if the line is this one
    for (; *name; name++, line++) if (tolower((unsigned char)*line) != *name) return NULL;
    if (*line++ != ':') return NULL;
    return line + strspn(line, " \t");
}
static char *http_line(FILE *f) { char *l = get_line(f); if (l) l[strcspn(l, "\r")] = 0; return l; }
static bool body(FILE *in, FILE *out, long size, bool show, long *total) { // size: -1 if unknown
    char b[4096];
    while (size) {
        int n = fread(b, 1, size < 0 || size > (long)sizeof b ? sizeof b : (size_t)size, in);
        if (n <= 0) return size < 0 && !ferror(in);
        if (fwrite(b, 1, n, out) != (size_t)n) return false;
        if (size > 0) size -= n;
        *total += n;
        if (show) fprintf(stderr, "\r%ld KiB", *total / 1024);
    }
    return true;
}
int t_wget(int argc, char **argv) {
    char *values[26] = {0}, next[1200], name[64];
    unsigned flags = options(&argc, &argv, "qO:", values);
    bool quiet = flags & 1u << ('q' - 'a'), page = on_page();
    if (argc != 2) usage();
    struct url u;
    snprintf(next, sizeof next, "%s", argv[1]);
    for (int hops = 0; hops < 8; hops++) {
        if (!parse(next, &u)) return failf("cannot make sense of %s", next);
        unsigned ip;
        if (net_lookup(u.host, &ip)) return fail(u.host);
        // On the web, the page fetches things for us: it listens on port 80, and does the encryption too.
        char near[32] = "";
        net_info("address", near, sizeof near);
        bool through = page && ip >> 24 != 127 && strcmp(net_name(ip), near);
        if (u.secure && !through) return failf("https needs encryption, which only the web version of this OS can borrow");
        int fd = tcp_connect(net_name(ip), through ? 80 : u.port);
        if (fd < 0) return fail(u.host);
        char port[8] = "", ask[1500];
        if (u.port != (u.secure ? 443 : 80)) snprintf(port, sizeof port, ":%d", u.port);
        int n = through ? snprintf(ask, sizeof ask, "GET http%s://%s%s%s HTTP/1.1\r\nHost: %s%s\r\n\r\n", u.secure ? "s" : "", u.host, port, u.path, u.host, port)
                        : snprintf(ask, sizeof ask, "GET %s HTTP/1.1\r\nHost: %s%s\r\nConnection: close\r\n\r\n", u.path, u.host, port);
        net_timeout(fd, 30000);
        FILE *in = fdopen(fd, "r");
        if (write(fd, ask, n) != n || !in) return fail(u.host);
        char *l = http_line(in);
        if (!l) return ferror(in) ? fail(u.host) : failf("%s: no answer", u.host);
        if (strncmp(l, "HTTP/1.", 7) || strlen(l) < 12) return failf("%s: not a web server", u.host);
        int status = atoi(l + 9);
        char reason[80];
        snprintf(reason, sizeof reason, "%s", l + 9);
        bool chunked = false, moved = false;
        long size = -1, total = 0;
        while ((l = http_line(in)) && *l) {
            char *v;
            if ((v = header(l, "content-length"))) size = atol(v);
            else if ((v = header(l, "transfer-encoding"))) chunked = strstr(v, "chunked");
            else if ((v = header(l, "location")) && status / 100 == 3) {
                moved = true;
                if (strstr(v, "://")) snprintf(next, sizeof next, "%s", v);
                else if (!strncmp(v, "//", 2)) snprintf(next, sizeof next, "http%s:%s", u.secure ? "s" : "", v);
                else {
                    int keep = *v == '/' || !strrchr(u.path, '/') ? 0 : (int)(strrchr(u.path, '/') - u.path) + 1;
                    snprintf(next, sizeof next, "http%s://%s%s%.*s%s", u.secure ? "s" : "", u.host, port, keep, u.path, v);
                }
            }
        }
        if (moved) { fclose(in); continue; }
        if (through && !strcmp(reason, "502 Fetch Error")) return failf("%s could not be fetched. Most sites do not let other web pages read them.", u.host);
        if (status != 200) return failf("%s: %s", u.host, reason);
        const char *file = values['o' - 'a'];
        if (!file) {
            u.path[strcspn(u.path, "?")] = 0;
            snprintf(name, sizeof name, "%.47s", strrchr(u.path, '/') + 1);
            file = *name ? name : "index.html";
        }
        FILE *out = strcmp(file, "-") ? fopen(file, "w") : stdout;
        if (!out) return fail(file);
        bool show = !quiet && isatty(2) && out != stdout, good = true;
        if (chunked) {
            long k;
            while (good && (l = http_line(in)) && (k = strtol(l, NULL, 16)) > 0) good = body(in, out, k, show, &total) && http_line(in);
            good = good && l;
        } else good = body(in, out, size, show, &total);
        bool broken = ferror(out);
        fclose(in);
        if (show) fprintf(stderr, "\r");
        if ((out == stdout ? fflush(out) : fclose(out)) || broken) return fail(file);
        if (!good) return failf("%s: the connection broke after %ld bytes", u.host, total);
        if (!quiet && out != stdout) fprintf(stderr, "%s: %ld bytes\n", file, total);
        return 0;
    }
    return failf("%s: sent around in circles", argv[1]);
}

// ---- httpd ------------------------------------------------------------------------------------
static const char *type_of(const char *path) {
    static const char *const types[][2] = {{".html", "text/html; charset=utf-8"}, {".png", "image/png"}, {".bmp", "image/bmp"}, {".css", "text/css"}, {".js", "text/javascript"}};
    const char *dot = strrchr(path, '.');
    for (int i = 0; dot && i < 5; i++) if (!strcmp(dot, types[i][0])) return types[i][1];
    return "text/plain; charset=utf-8";
}
static void serve(int fd, struct net_addr from) {
    char path[300], *l;
    net_timeout(fd, 10000);
    FILE *in = fdopen(fd, "r"), *out = fdopen(dup(fd), "w");
    if (!in || !out || !(l = http_line(in)) || strncmp(l, "GET /", 5)) return;
    int n = 0;
    path[n++] = '.';
    for (char *p = l + 4; *p && !strchr(" ?#", *p) && n < 280; p++) { // %20 and the like
        char hex[3] = {0};
        if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) memcpy(hex, p + 1, 2), path[n++] = strtol(hex, NULL, 16), p += 2;
        else path[n++] = *p;
    }
    path[n] = 0;
    while ((l = http_line(in)) && *l) {}
    struct stat st;
    bool inside = !strstr(path, "/.."); // nothing outside the folder
    int status = 200;
    if (inside && !stat(path, &st) && st.st_isdir && path[n - 1] != '/') {
        fprintf(out, "HTTP/1.1 301 Moved\r\nLocation: %s/\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", path + 1);
        status = 301;
    } else {
        bool dir = inside && !stat(path, &st) && st.st_isdir;
        if (dir) {
            char index[320];
            snprintf(index, sizeof index, "%sindex.html", path);
            struct stat other;
            if (!stat(index, &other)) snprintf(path, sizeof path, "%.299s", index), dir = false;
        }
        FILE *f = inside && !dir ? fopen(path, "r") : NULL;
        if (dir) {
            fprintf(out, "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nConnection: close\r\n\r\n<title>%s</title><h1>%s</h1><ul>\n", path + 1, path + 1);
            DIR *d = opendir(path);
            for (struct dirent *e; d && (e = readdir(d));) fprintf(out, "<li><a href=\"%s%s\">%s</a>\n", e->d_name, e->d_isdir ? "/" : "", e->d_name);
            if (d) closedir(d);
            fprintf(out, "</ul>\n");
        } else if (f) {
            fstat(fileno(f), &st);
            fprintf(out, "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %u\r\nConnection: close\r\n\r\n", type_of(path), st.st_size);
            char b[4096];
            for (int k; (k = fread(b, 1, sizeof b, f)) > 0;) if (fwrite(b, 1, k, out) != (size_t)k) break;
        } else {
            status = 404;
            fprintf(out, "HTTP/1.1 404 Not Found\r\nContent-Type: text/plain\r\nConnection: close\r\n\r\nThere is no %s here.\n", path + 1);
        }
    }
    fclose(out);
    printf("%s %d %s\n", net_name(from.ip), status, path + 1);
    fflush(stdout);
}
int t_httpd(int argc, char **argv) {
    char *values[26] = {0};
    options(&argc, &argv, "p:", values);
    if (argc > 2) usage();
    int port = values['p' - 'a'] ? number(values['p' - 'a'], 65535) : 8080;
    if (argc == 2 && chdir(argv[1])) return fail(argv[1]);
    int l = tcp_listen(port);
    if (l < 0) return fail("listen");
    printf("Serving on http://localhost:%d/ until Ctrl-C.\n", port);
    fflush(stdout);
    for (;;) {
        struct net_addr from;
        int fd = tcp_accept(l, &from);
        if (fd < 0) { if (errno == EINTR) continue; return fail("accept"); }
        while (waitpid(-1, NULL, WNOHANG) > 0) {}
        int child = fork();
        if (!child) { close(l); serve(fd, from); _exit(0); }
        close(fd);
    }
}
