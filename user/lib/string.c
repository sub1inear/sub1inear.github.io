#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

void *memcpy(void *d, const void *s, size_t n) {
    void *r = d;
    size_t words = n / 4;
    __asm__ volatile("rep movsl; mov %3, %%ecx; rep movsb" : "+D"(d), "+S"(s), "+c"(words) : "r"(n & 3) : "memory");
    return r;
}
void *memmove(void *d, const void *s, size_t n) {
    if (d <= s || (char *)d >= (char *)s + n) return memcpy(d, s, n);
    char *a = (char *)d + n;
    const char *b = (const char *)s + n;
    while (n--) *--a = *--b;
    return d;
}
void *memset(void *d, int c, size_t n) {
    void *r = d;
    size_t words = n / 4;
    __asm__ volatile("rep stosl; mov %3, %%ecx; rep stosb" : "+D"(d), "+c"(words)
                     : "a"((c & 255) * 0x01010101u), "r"(n & 3) : "memory");
    return r;
}
void *memchr(const void *s, int c, size_t n) {
    for (const unsigned char *p = s; n--; p++)
        if (*p == (unsigned char)c) return (void *)p;
    return NULL;
}
int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *p = a, *q = b;
    for (; n--; p++, q++)
        if (*p != *q) return *p - *q;
    return 0;
}
size_t strlen(const char *s) { const char *p = s; while (*p) p++; return p - s; }
int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) a++, b++;
    return (unsigned char)*a - (unsigned char)*b;
}
int strncmp(const char *a, const char *b, size_t n) {
    while (n && *a && *a == *b) a++, b++, n--;
    return n ? (unsigned char)*a - (unsigned char)*b : 0;
}
int strcoll(const char *a, const char *b) { return strcmp(a, b); }
size_t strxfrm(char *d, const char *s, size_t n) {
    size_t l = strlen(s);
    if (l < n) memcpy(d, s, l + 1);
    return l;
}
char *strcpy(char *d, const char *s) { return memcpy(d, s, strlen(s) + 1); }
char *strncpy(char *d, const char *s, size_t n) {
    size_t i = 0;
    for (; i < n && s[i]; i++) d[i] = s[i];
    for (; i < n; i++) d[i] = 0;
    return d;
}
char *strcat(char *d, const char *s) { strcpy(d + strlen(d), s); return d; }
char *strncat(char *d, const char *s, size_t n) {
    char *e = d + strlen(d);
    while (n-- && *s) *e++ = *s++;
    *e = 0;
    return d;
}
char *strchr(const char *s, int c) {
    for (;; s++) {
        if (*s == (char)c) return (char *)s;
        if (!*s) return NULL;
    }
}
char *strrchr(const char *s, int c) {
    const char *hit = NULL;
    do if (*s == (char)c) hit = s; while (*s++);
    return (char *)hit;
}
size_t strspn(const char *s, const char *set) { size_t n = 0; while (s[n] && strchr(set, s[n])) n++; return n; }
size_t strcspn(const char *s, const char *set) { size_t n = 0; while (s[n] && !strchr(set, s[n])) n++; return n; }
char *strpbrk(const char *s, const char *set) { s += strcspn(s, set); return *s ? (char *)s : NULL; }
char *strstr(const char *s, const char *sub) {
    size_t n = strlen(sub);
    for (; n && (s = strchr(s, *sub)); s++)
        if (!strncmp(s, sub, n)) break;
    return (char *)s;
}
char *strtok(char *s, const char *set) {
    static char *rest;
    if (!s) s = rest;
    if (!s) return NULL;
    s += strspn(s, set);
    if (!*s) return rest = NULL;
    rest = s + strcspn(s, set);
    if (*rest) *rest++ = 0;
    else rest = NULL;
    return s;
}
char *strdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    return p ? memcpy(p, s, n) : NULL;
}
char *strerror(int e) {
    static const struct { int e; const char *s; } all[] = {
        {0, "No error"}, {EPERM, "Not permitted"}, {ENOENT, "No such file or directory"}, {ESRCH, "No such process"},
        {EINTR, "Interrupted"}, {EIO, "Input/output error"}, {E2BIG, "Arguments too long"}, {ENOEXEC, "Not a program"},
        {EBADF, "Bad file descriptor"}, {ECHILD, "No child processes"}, {EAGAIN, "Try again"}, {ENOMEM, "Out of memory"},
        {EACCES, "Permission denied"}, {EFAULT, "Bad address"}, {EEXIST, "File exists"}, {ENODEV, "No such device"}, {ENOTDIR, "Not a directory"},
        {EISDIR, "Is a directory"}, {EINVAL, "Invalid argument"}, {EMFILE, "Too many open files"}, {ENOTTY, "Not a terminal"},
        {ENOSPC, "No space left"}, {ESPIPE, "Cannot seek"}, {EROFS, "Read-only file"}, {EPIPE, "Broken pipe"},
        {EDOM, "Argument out of domain"}, {ERANGE, "Result out of range"}, {ENAMETOOLONG, "Name too long"},
        {ENOSYS, "Not implemented"}, {ENOTEMPTY, "Directory not empty"},
        {EADDRINUSE, "Port already in use"}, {ENETDOWN, "No network"}, {ECONNRESET, "Connection reset"}, {EISCONN, "Already connected"},
        {ENOTCONN, "Not connected"}, {ETIMEDOUT, "Timed out"}, {ECONNREFUSED, "Connection refused"}, {ENOHOST, "No such host"}};
    for (size_t i = 0; i < sizeof all / sizeof *all; i++)
        if (all[i].e == e) return (char *)all[i].s;
    return "Unknown error";
}

int isdigit(int c) { return c >= '0' && c <= '9'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int isalpha(int c) { return islower(c) || isupper(c); }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int iscntrl(int c) { return (c >= 0 && c < 32) || c == 127; }
int isgraph(int c) { return c > 32 && c < 127; }
int isprint(int c) { return c >= 32 && c < 127; }
int ispunct(int c) { return isgraph(c) && !isalnum(c); }
int isspace(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
int isxdigit(int c) { return isdigit(c) || ((c | 32) >= 'a' && (c | 32) <= 'f'); }
int tolower(int c) { return isupper(c) ? c + 32 : c; }
int toupper(int c) { return islower(c) ? c - 32 : c; }
