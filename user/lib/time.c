#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "abi.h"

extern int __syscall(int n, ...);
static const char days[7][10] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
static const char months[12][10] = {"January", "February", "March", "April", "May", "June", "July", "August",
                                    "September", "October", "November", "December"};

static time_t now(int *offset) { // seconds since 1970 in UTC, and the local offset in seconds
    unsigned v[2];
    __syscall(SYS_time, v, 0, 0);
    if (offset) *offset = (int)v[1] * 60;
    return v[0];
}
time_t time(time_t *t) {
    time_t v = now(NULL);
    if (t) *t = v;
    return v;
}
clock_t clock(void) { return ticks(); }
double difftime(time_t a, time_t b) { return (double)a - (double)b; }

static int leap(int y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); }
static int before_year(int y) { y--; return y * 365 + y / 4 - y / 100 + y / 400; }
static int before_month(int m, int y) {
    static const short at[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    return at[m] + (m > 1 && leap(y));
}
struct tm *gmtime(const time_t *t) {
    static struct tm r;
    int d = *t / 86400, s = *t % 86400, y = 1970 + d / 366, n = d + before_year(1970), m = 11;
    while (before_year(y + 1) <= n) y++;
    r.tm_yday = n - before_year(y);
    while (before_month(m, y) > r.tm_yday) m--;
    r.tm_year = y - 1900;
    r.tm_mon = m;
    r.tm_mday = r.tm_yday - before_month(m, y) + 1;
    r.tm_wday = (d + 4) % 7;
    r.tm_hour = s / 3600;
    r.tm_min = s / 60 % 60;
    r.tm_sec = s % 60;
    r.tm_isdst = 0;
    return &r;
}
struct tm *localtime(const time_t *t) {
    int offset;
    now(&offset);
    time_t local = *t + offset;
    return gmtime(&local);
}
time_t mktime(struct tm *t) {
    int offset, y = t->tm_year + 1900 + t->tm_mon / 12, m = t->tm_mon % 12;
    if (m < 0) m += 12, y--;
    now(&offset);
    int d = before_year(y) - before_year(1970) + before_month(m, y) + t->tm_mday - 1;
    double s = d * 86400.0 + t->tm_hour * 3600.0 + t->tm_min * 60.0 + t->tm_sec - offset;
    if (s < 0 || s > 4294967294.0) return (time_t)-1;
    time_t v = (time_t)s;
    *t = *localtime(&v);
    return v;
}
char *asctime(const struct tm *t) {
    static char b[40];
    sprintf(b, "%.3s %.3s%3d %.2d:%.2d:%.2d %d\n", days[t->tm_wday], months[t->tm_mon], t->tm_mday, t->tm_hour, t->tm_min,
            t->tm_sec, 1900 + t->tm_year);
    return b;
}
char *ctime(const time_t *t) { return asctime(localtime(t)); }
size_t strftime(char *s, size_t max, const char *fmt, const struct tm *t) {
    size_t n = 0;
    for (; *fmt; fmt++) {
        char b[64] = {*fmt, 0};
        int h12 = t->tm_hour % 12 ? t->tm_hour % 12 : 12, w1 = (t->tm_wday + 6) % 7;
        if (*fmt == '%') switch (*++fmt) {
        case 'a': sprintf(b, "%.3s", days[t->tm_wday]); break;
        case 'A': strcpy(b, days[t->tm_wday]); break;
        case 'b': case 'h': sprintf(b, "%.3s", months[t->tm_mon]); break;
        case 'B': strcpy(b, months[t->tm_mon]); break;
        case 'c': strftime(b, sizeof b, "%a %b %d %H:%M:%S %Y", t); break;
        case 'd': sprintf(b, "%02d", t->tm_mday); break;
        case 'e': sprintf(b, "%2d", t->tm_mday); break;
        case 'F': strftime(b, sizeof b, "%Y-%m-%d", t); break;
        case 'H': sprintf(b, "%02d", t->tm_hour); break;
        case 'I': sprintf(b, "%02d", h12); break;
        case 'j': sprintf(b, "%03d", t->tm_yday + 1); break;
        case 'l': sprintf(b, "%d", h12); break;
        case 'm': sprintf(b, "%02d", t->tm_mon + 1); break;
        case 'M': sprintf(b, "%02d", t->tm_min); break;
        case 'n': strcpy(b, "\n"); break;
        case 'p': strcpy(b, t->tm_hour < 12 ? "AM" : "PM"); break;
        case 'S': sprintf(b, "%02d", t->tm_sec); break;
        case 't': strcpy(b, "\t"); break;
        case 'T': case 'X': strftime(b, sizeof b, "%H:%M:%S", t); break;
        case 'U': sprintf(b, "%02d", (t->tm_yday + 7 - t->tm_wday) / 7); break;
        case 'w': sprintf(b, "%d", t->tm_wday); break;
        case 'W': sprintf(b, "%02d", (t->tm_yday + 7 - w1) / 7); break;
        case 'x': strftime(b, sizeof b, "%m/%d/%y", t); break;
        case 'y': sprintf(b, "%02d", t->tm_year % 100); break;
        case 'Y': sprintf(b, "%d", t->tm_year + 1900); break;
        case 'Z': break;
        case '%': break;
        case 0: fmt--; b[0] = 0; break;
        }
        size_t k = strlen(b);
        if (n + k >= max) return 0;
        memcpy(s + n, b, k);
        n += k;
    }
    if (n < max) s[n] = 0;
    return n;
}
