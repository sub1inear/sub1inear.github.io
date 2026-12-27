// The network, for programs: sockets, and names through DNS.
#include <errno.h>
#include <net.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "sys.h"

static int check(int r) { return r < 0 && r > -4096 ? (errno = -r, -1) : r; }
static int give_up(int fd) { // closes it, keeping errno
    int e = errno;
    close(fd);
    errno = e;
    return -1;
}
int net_send(int fd, const void *p, size_t n, struct net_addr to) { return check(sys5(SYS_sendto, fd, (int)p, n, to.ip, to.port)); }
int net_receive(int fd, void *p, size_t n, struct net_addr *from) { return check(sys5(SYS_recvfrom, fd, (int)p, n, (int)from, 0)); }
int net_timeout(int fd, unsigned ms) { return check(sys(sockopt, fd, SOCK_TIMEOUT, ms)); }
int net_finish(int fd) { return check(sys(sockopt, fd, SOCK_FINISH, 0)); }
int icmp_open(void) { return check(sys(socket, SOCKET_ICMP, 0, 0)); }
int udp_open(int port) {
    int fd = check(sys(socket, SOCKET_UDP, 0, 0));
    return fd < 0 || check(sys(bind, fd, port, 0)) >= 0 ? fd : give_up(fd);
}
int tcp_listen(int port) {
    int fd = check(sys(socket, SOCKET_TCP, 0, 0));
    if (fd < 0) return -1;
    return check(sys(bind, fd, port, 0)) < 0 || check(sys(listen, fd, 0, 0)) < 0 ? give_up(fd) : fd;
}
int tcp_accept(int fd, struct net_addr *from) { return check(sys(accept, fd, from, 0)); }
int tcp_connect(const char *host, int port) {
    unsigned ip;
    if (net_lookup(host, &ip)) return -1;
    int fd = check(sys(socket, SOCKET_TCP, 0, 0));
    if (fd < 0) return -1;
    net_timeout(fd, 20000);
    if (check(sys(connect, fd, ip, port)) < 0) return give_up(fd);
    net_timeout(fd, 0);
    return fd;
}

char *net_name(unsigned ip) {
    static char b[16];
    sprintf(b, "%u.%u.%u.%u", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255);
    return b;
}
int net_info(const char *key, char *value, size_t size) {
    char line[128];
    size_t n = strlen(key);
    FILE *f = fopen("/proc/net", "r");
    if (!f) return -1;
    int r = -1;
    while (r && fgets(line, sizeof line, f))
        if (!strncmp(line, key, n) && line[n] == ' ') {
            line[strcspn(line, "\n")] = 0;
            snprintf(value, size, "%s", line + n + 1);
            r = 0;
        }
    fclose(f);
    return r;
}
static int numeric(const char *s, unsigned *ip) {
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char *end;
        if (*s < '0' || *s > '9') return 0;
        unsigned long part = strtoul(s, &end, 10);
        if (part > 255 || *end != (i < 3 ? '.' : 0)) return 0;
        v = v << 8 | part;
        s = end + 1;
    }
    *ip = v;
    return 1;
}
static int skip_name(const unsigned char *b, int at, int n) { // where the name ends; past n if it is broken
    while (at < n && b[at]) {
        if (b[at] >= 0xc0) return at + 2; // the rest is elsewhere
        at += b[at] + 1;
    }
    return at + 1;
}
static int answer(const unsigned char *b, int n, unsigned id, unsigned *ip) { // 1 found, 0 not our answer, -1 no such name
    if (n < 12 || (unsigned)(b[0] << 8 | b[1]) != id || !(b[2] & 0x80)) return 0;
    int at = 12;
    for (int i = b[4] << 8 | b[5]; i > 0 && at < n; i--) at = skip_name(b, at, n) + 4;
    for (int i = b[6] << 8 | b[7]; i > 0 && at < n; i--) {
        at = skip_name(b, at, n);
        if (at + 10 > n) break;
        int type = b[at] << 8 | b[at + 1], len = b[at + 8] << 8 | b[at + 9];
        at += 10;
        if (type == 1 && len == 4 && at + 4 <= n) {
            *ip = (unsigned)b[at] << 24 | b[at + 1] << 16 | b[at + 2] << 8 | b[at + 3];
            return 1;
        }
        at += len;
    }
    return -1;
}
int net_lookup(const char *name, unsigned *ip) {
    if (numeric(name, ip)) return 0;
    if (!strcmp(name, "localhost")) return *ip = 0x7f000001, 0;
    char text[32];
    unsigned char q[300], b[600];
    struct net_addr server = {0, 53}, from;
    if (net_info("dns", text, sizeof text) || !numeric(text, &server.ip) || !server.ip) return errno = ENETDOWN, -1;
    unsigned id = (ticks() * 40503u ^ getpid()) & 0xffff;
    memset(q, 0, sizeof q);
    q[0] = id >> 8, q[1] = id, q[2] = 1, q[5] = 1; // one question, please ask around
    int n = 12;
    for (const char *p = name; *p;) {
        int len = strcspn(p, ".");
        if (!len || len > 63 || n + len > 260) return errno = ENOHOST, -1;
        q[n++] = len;
        memcpy(q + n, p, len);
        n += len;
        p += len;
        if (*p) p++;
    }
    n++;
    q[n + 1] = q[n + 3] = 1; // an address, on the internet
    n += 4;
    int fd = udp_open(0), r = 0;
    if (fd < 0) return -1;
    for (int i = 0; i < 4 && !r; i++) {
        net_timeout(fd, 1000 << i);
        if (net_send(fd, q, n, server) < 0) return give_up(fd);
        for (int k; !r && (k = net_receive(fd, b, sizeof b, &from)) >= 0;) if (from.ip == server.ip) r = answer(b, k, id, ip);
        if (!r && errno != ETIMEDOUT) return give_up(fd);
    }
    close(fd);
    if (r > 0) return 0;
    errno = r ? ENOHOST : ETIMEDOUT;
    return -1;
}
