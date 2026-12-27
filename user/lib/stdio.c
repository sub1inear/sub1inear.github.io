#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "decimal.h"

enum { F_READ = 1, F_WRITE = 2, F_EOF = 4, F_ERR = 8, F_LINE = 16, F_NONE = 32, F_OWN = 64, F_STRING = 128,
       F_WRITING = 256, F_CHECKED = 512, F_HEAP = 1024 };
FILE __std[3] = {{.fd = 0, .flags = F_READ, .back = -1, .next = &__std[1]},
                 {.fd = 1, .flags = F_WRITE, .back = -1, .next = &__std[2]},
                 {.fd = 2, .flags = F_WRITE | F_NONE | F_CHECKED, .back = -1}};
static FILE *files = __std;

// ---- buffers ------------------------------------------------------------------------
static int flush(FILE *f) {
    int n = f->pos, done = 0;
    if (!(f->flags & F_WRITING)) return 0;
    f->pos = 0;
    while (done < n) {
        int k = write(f->fd, f->buf + done, n - done);
        if (k < 0 && errno == EINTR) continue;
        if (k < 0) { f->flags |= F_ERR; return EOF; }
        done += k;
    }
    return 0;
}
static void prepare(FILE *f) { // on first use
    if (!(f->flags & F_CHECKED)) f->flags |= F_CHECKED | (isatty(f->fd) ? F_LINE : 0);
    if (f->buf) return;
    f->cap = f->flags & F_NONE ? 1 : BUFSIZ;
    f->buf = malloc(f->cap);
    f->flags |= F_OWN;
    if (!f->buf) {
        static unsigned char spare[1];
        f->buf = spare, f->cap = 1, f->flags &= ~F_OWN;
    }
}
static int fill(FILE *f) {
    if (!(f->flags & F_READ) || (f->flags & (F_STRING | F_EOF))) {
        f->flags |= f->flags & (F_READ | F_STRING) ? F_EOF : F_ERR;
        return EOF;
    }
    if (f->flags & F_WRITING) flush(f), f->flags &= ~F_WRITING;
    prepare(f);
    if (f->flags & F_LINE) flush(stdout); // the prompt before the question
    int n;
    do n = read(f->fd, f->buf, f->cap); while (n < 0 && errno == EINTR);
    f->pos = 0;
    f->len = n > 0 ? n : 0;
    if (n <= 0) f->flags |= n ? F_ERR : F_EOF;
    return n > 0 ? 0 : EOF;
}
int fgetc(FILE *f) {
    if (f->back >= 0) { int c = f->back; f->back = -1; return c; }
    if ((f->flags & F_WRITING) || f->pos >= f->len) if (fill(f)) return EOF;
    return f->buf[f->pos++];
}
int fputc(int c, FILE *f) {
    if (!(f->flags & F_WRITING)) {
        if (!(f->flags & F_WRITE)) { f->flags |= F_ERR; return EOF; }
        prepare(f);
        if (f->len > f->pos || f->back >= 0) lseek(f->fd, f->pos - f->len - (f->back >= 0), SEEK_CUR);
        f->pos = f->len = 0;
        f->back = -1;
        f->flags |= F_WRITING;
    }
    f->buf[f->pos++] = c;
    if (f->pos == f->cap || (c == '\n' && (f->flags & F_LINE)))
        if (flush(f)) return EOF;
    return (unsigned char)c;
}
int getc(FILE *f) { return fgetc(f); }
int getchar(void) { return fgetc(stdin); }
int putc(int c, FILE *f) { return fputc(c, f); }
int putchar(int c) { return fputc(c, stdout); }
int ungetc(int c, FILE *f) {
    if (c == EOF || f->back >= 0) return EOF;
    f->flags &= ~F_EOF;
    return f->back = (unsigned char)c;
}
int fflush(FILE *f) {
    if (f) return flush(f);
    int r = 0;
    for (f = files; f; f = f->next) r |= flush(f);
    return r;
}

// ---- opening and closing ------------------------------------------------------------------
static int parse_mode(const char *mode, int *flags) {
    int plus = strchr(mode, '+') != NULL;
    *flags = plus ? F_READ | F_WRITE : *mode == 'r' ? F_READ : F_WRITE;
    switch (*mode) {
    case 'r': return plus ? O_RDWR : O_RDONLY;
    case 'w': return (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_TRUNC;
    case 'a': return (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_APPEND;
    }
    errno = EINVAL;
    return -1;
}
FILE *fdopen(int fd, const char *mode) {
    int flags;
    if (parse_mode(mode, &flags) < 0) return NULL;
    FILE *f = calloc(1, sizeof *f);
    if (!f) return NULL;
    *f = (FILE){.fd = fd, .flags = flags | F_HEAP, .back = -1, .next = files};
    return files = f;
}
FILE *fopen(const char *path, const char *mode) {
    int flags, how = parse_mode(mode, &flags), fd = how < 0 ? -1 : open(path, how);
    if (fd < 0) return NULL;
    FILE *f = fdopen(fd, mode);
    if (!f) close(fd);
    return f;
}
static int shut(FILE *f) {
    int r = flush(f);
    if (f->flags & F_OWN) free(f->buf);
    f->buf = NULL;
    f->pos = f->len = 0;
    return close(f->fd) || r ? EOF : 0;
}
int fclose(FILE *f) {
    int r = shut(f);
    for (FILE **p = &files; *p; p = &(*p)->next)
        if (*p == f) { *p = f->next; break; }
    if (f->flags & F_HEAP) free(f);
    else f->flags = F_ERR;
    return r;
}
FILE *freopen(const char *path, const char *mode, FILE *f) {
    int flags, how = parse_mode(mode, &flags), want = f->fd;
    shut(f);
    int fd = how < 0 ? -1 : open(path, how);
    if (fd < 0) return NULL;
    if (fd != want && dup2(fd, want) >= 0) close(fd), fd = want; // stdout stays descriptor 1
    *f = (FILE){.fd = fd, .flags = flags | (f->flags & F_HEAP), .back = -1, .next = f->next};
    return f;
}
char *tmpnam(char *s) {
    static char own[L_tmpnam];
    static int n;
    struct stat st;
    if (!s) s = own;
    do sprintf(s, "/tmp/t%d.%d", getpid(), n++); while (!stat(s, &st));
    return s;
}
FILE *tmpfile(void) {
    char name[L_tmpnam];
    FILE *f = fopen(tmpnam(name), "w+b");
    if (f) unlink(name); // lives until it is closed
    return f;
}
FILE *popen(const char *command, const char *mode) {
    int fd[2], writes = *mode == 'w';
    if (pipe(fd)) return NULL;
    fflush(NULL);
    int pid = fork();
    if (!pid) {
        char *argv[] = {"sh", "-c", (char *)command, NULL};
        dup2(fd[!writes], !writes);
        close(fd[0]);
        close(fd[1]);
        execve("/bin/sh", argv, environ);
        _exit(127);
    }
    close(fd[!writes]);
    FILE *f = pid < 0 ? NULL : fdopen(fd[writes], mode);
    if (!f) close(fd[writes]);
    else f->pid = pid, cloexec(f->fd, 1);
    return f;
}
int pclose(FILE *f) {
    int status, pid = f->pid;
    fclose(f);
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR) return -1;
    return status;
}
int fileno(FILE *f) { return f->fd; }
int setvbuf(FILE *f, char *buf, int mode, size_t size) {
    if (f->buf || mode < _IOFBF || mode > _IONBF) return -1;
    f->flags = (f->flags & ~(F_LINE | F_NONE)) | F_CHECKED | (mode == _IOLBF ? F_LINE : mode == _IONBF ? F_NONE : 0);
    if (buf && size && mode != _IONBF) f->buf = (unsigned char *)buf, f->cap = size;
    return 0;
}
void setbuf(FILE *f, char *buf) { setvbuf(f, buf, buf ? _IOFBF : _IONBF, BUFSIZ); }

// ---- blocks, lines, positions ---------------------------------------------------------------
size_t fread(void *p, size_t size, size_t n, FILE *f) {
    size_t want = size * n, got = 0;
    if (!want) return 0;
    while (got < want) {
        if (f->back < 0 && !(f->flags & F_WRITING) && f->pos < f->len) {
            size_t k = f->len - f->pos;
            if (k > want - got) k = want - got;
            memcpy((char *)p + got, f->buf + f->pos, k);
            f->pos += k;
            got += k;
            continue;
        }
        int c = fgetc(f);
        if (c == EOF) break;
        ((char *)p)[got++] = c;
    }
    return got / size;
}
size_t fwrite(const void *p, size_t size, size_t n, FILE *f) {
    size_t want = size * n, done = 0;
    if (!want) return 0;
    while (done < want && fputc(((const char *)p)[done], f) != EOF) done++;
    return done / size;
}
char *fgets(char *s, int n, FILE *f) {
    int i = 0, c = 0;
    while (i < n - 1 && c != '\n' && (c = fgetc(f)) != EOF) s[i++] = c;
    if (!i || (c == EOF && (f->flags & F_ERR))) return NULL;
    s[i] = 0;
    return s;
}
char *gets(char *s) {
    char *p = s;
    int c;
    while ((c = getchar()) != EOF && c != '\n') *p++ = c;
    if (c == EOF && p == s) return NULL;
    *p = 0;
    return s;
}
int fputs(const char *s, FILE *f) {
    size_t n = strlen(s);
    return fwrite(s, 1, n, f) == n ? 0 : EOF;
}
int puts(const char *s) { return fputs(s, stdout) == EOF || putchar('\n') == EOF ? EOF : 0; }
int fseek(FILE *f, long off, int whence) {
    if (flush(f)) return -1;
    if (whence == SEEK_CUR && !(f->flags & F_WRITING)) off -= f->len - f->pos + (f->back >= 0);
    if (lseek(f->fd, off, whence) < 0) return -1;
    f->pos = f->len = 0;
    f->back = -1;
    f->flags &= ~(F_EOF | F_WRITING);
    return 0;
}
long ftell(FILE *f) {
    long at = lseek(f->fd, 0, SEEK_CUR);
    if (at < 0) return -1;
    return f->flags & F_WRITING ? at + f->pos : at - (f->len - f->pos) - (f->back >= 0);
}
void rewind(FILE *f) { fseek(f, 0, SEEK_SET); f->flags &= ~F_ERR; }
int fgetpos(FILE *f, fpos_t *pos) { return (*pos = ftell(f)) < 0 ? -1 : 0; }
int fsetpos(FILE *f, const fpos_t *pos) { return fseek(f, *pos, SEEK_SET); }
void clearerr(FILE *f) { f->flags &= ~(F_EOF | F_ERR); }
int feof(FILE *f) { return !!(f->flags & F_EOF); }
int ferror(FILE *f) { return !!(f->flags & F_ERR); }
void perror(const char *s) { fprintf(stderr, "%s%s%s\n", s && *s ? s : "", s && *s ? ": " : "", strerror(errno)); }

// ---- printf --------------------------------------------------------------------------------
struct out { FILE *f; char *s; size_t cap, n; };
static void put(struct out *o, char c) {
    if (o->f) fputc(c, o->f);
    else if (o->n + 1 < o->cap) o->s[o->n] = c;
    o->n++;
}
static void pad(struct out *o, char c, int n) { while (n-- > 0) put(o, c); }
struct spec { int left, plus, space, alt, zero, width, prec; };

// sign, then `lead` zeros after the prefix, then the body
static void field(struct out *o, struct spec *p, const char *prefix, const char *body, int n, int zeros) {
    int total = strlen(prefix) + zeros + n;
    if (!p->left && !p->zero) pad(o, ' ', p->width - total);
    while (*prefix) put(o, *prefix++);
    if (!p->left && p->zero) pad(o, '0', p->width - total);
    pad(o, '0', zeros);
    while (n-- > 0) put(o, *body++);
    if (p->left) pad(o, ' ', p->width - total);
}
static void integer(struct out *o, struct spec *p, uint64_t v, int neg, int base, int upper, int is_signed, int pointer) {
    char b[24], *s = b + sizeof b;
    const char *prefix = !is_signed ? "" : neg ? "-" : p->plus ? "+" : p->space ? " " : "";
    if ((p->alt && base == 16 && v) || pointer) prefix = upper ? "0X" : "0x";
    if (p->prec >= 0) p->zero = 0;
    for (; v; ) *--s = (upper ? "0123456789ABCDEF" : "0123456789abcdef")[div_small(&v, base)];
    int n = b + sizeof b - s, zeros = (p->prec < 0 ? 1 : p->prec) - n;
    if (zeros < 0) zeros = 0;
    if (p->alt && base == 8 && !zeros) zeros = 1;
    field(o, p, prefix, s, n, zeros);
}
// Keeps n digits (n may be <= 0), rounding half to even. Returns 1 if it carried into a new digit.
static int round_digits(char *d, int *count, int n) {
    if (n >= *count) return 0;
    int up = 0;
    if (n >= 0) up = d[n] > '5' || (d[n] == '5' && (*count > n + 1 || (n > 0 && (d[n - 1] & 1))));
    *count = n < 0 ? 0 : n;
    if (!up) return 0;
    while (n > 0 && d[n - 1] == '9') n--;
    if (n <= 0) { d[0] = '1'; *count = 1; return 1; }
    d[n - 1]++;
    *count = n;
    return 0;
}
static void floating(struct out *o, struct spec *p, double v, char conv) {
    union { double d; uint64_t u; } x = {v};
    int neg = x.u >> 63, upper = isupper((unsigned char)conv), prec = p->prec < 0 ? 6 : p->prec, count = 0, e = 0;
    const char *sign = neg ? "-" : p->plus ? "+" : p->space ? " " : "";
    conv = tolower((unsigned char)conv);
    if ((x.u >> 52 & 2047) == 2047) {
        p->zero = 0;
        field(o, p, x.u << 12 ? "" : sign, x.u << 12 ? (upper ? "NAN" : "nan") : upper ? "INF" : "inf", 3, 0);
        return;
    }
    char d[DIGITS_MAX];
    if (neg) v = -v;
    if (v != 0) e = __digits(v, d, &count); // 0.DDD * 10^e
    int strip = 0;
    if (conv == 'g') {
        if (!prec) prec = 1;
        e += round_digits(d, &count, prec);
        int exp10 = count ? e - 1 : 0;
        strip = !p->alt;
        if (exp10 < -4 || exp10 >= prec) conv = 'e', prec--;
        else conv = 'f', prec -= exp10 + 1;
    } else
        e += round_digits(d, &count, conv == 'e' ? prec + 1 : e + prec);
    int first = conv == 'e' ? 1 : e; // digits before the point
    if (strip) {
        int have = count - first;
        while (count && d[count - 1] == '0') count--, have--;
        if (prec > have) prec = have > 0 ? have : 0;
    }
    char tail[8] = "";
    if (conv == 'e') {
        int exp10 = count ? e - 1 : 0;
        sprintf(tail, "%c%c%02d", upper ? 'E' : 'e', exp10 < 0 ? '-' : '+', abs(exp10));
    }
    int whole = first > 0 ? first : 1, point = prec > 0 || p->alt;
    int total = strlen(sign) + whole + point + prec + strlen(tail);
    if (!p->left && !p->zero) pad(o, ' ', p->width - total);
    while (*sign) put(o, *sign++);
    if (!p->left && p->zero) pad(o, '0', p->width - total);
    if (first <= 0) put(o, '0');
    for (int i = 0; i < first; i++) put(o, i < count ? d[i] : '0');
    if (point) put(o, '.');
    for (int i = first; i < first + prec; i++) put(o, i >= 0 && i < count ? d[i] : '0');
    for (char *t = tail; *t; t++) put(o, *t);
    if (p->left) pad(o, ' ', p->width - total);
}
static void format(struct out *o, const char *fmt, va_list ap) {
    for (; *fmt; fmt++) {
        if (*fmt != '%') { put(o, *fmt); continue; }
        struct spec p = {.prec = -1};
        for (;;) {
            fmt++;
            if (*fmt == '-') p.left = 1;
            else if (*fmt == '+') p.plus = 1;
            else if (*fmt == ' ') p.space = 1;
            else if (*fmt == '#') p.alt = 1;
            else if (*fmt == '0') p.zero = 1;
            else break;
        }
        if (*fmt == '*') {
            p.width = va_arg(ap, int);
            if (p.width < 0) p.left = 1, p.width = -p.width;
            fmt++;
        } else while (isdigit((unsigned char)*fmt)) p.width = p.width * 10 + *fmt++ - '0';
        if (*fmt == '.') {
            p.prec = 0;
            if (*++fmt == '*') p.prec = va_arg(ap, int), fmt++;
            else while (isdigit((unsigned char)*fmt)) p.prec = p.prec * 10 + *fmt++ - '0';
        }
        int size = 0; // -2 char, -1 short, 2 long long
        for (;; fmt++) {
            if (*fmt == 'h') size--;
            else if (*fmt == 'l') size++;
            else if (*fmt == 'j') size = 2;
            else if (*fmt != 'L' && *fmt != 'z' && *fmt != 't') break;
        }
        switch (*fmt) {
        case 'd': case 'i': {
            long long v = size == 2 ? va_arg(ap, long long) : va_arg(ap, int);
            if (size == -1) v = (short)v;
            if (size == -2) v = (signed char)v;
            integer(o, &p, v < 0 ? -(uint64_t)v : (uint64_t)v, v < 0, 10, 0, 1, 0);
            break;
        }
        case 'u': case 'o': case 'x': case 'X': {
            uint64_t v = size == 2 ? va_arg(ap, unsigned long long) : va_arg(ap, unsigned);
            if (size == -1) v = (unsigned short)v;
            if (size == -2) v = (unsigned char)v;
            integer(o, &p, v, 0, *fmt == 'u' ? 10 : *fmt == 'o' ? 8 : 16, *fmt == 'X', 0, 0);
            break;
        }
        case 'p': integer(o, &p, (uintptr_t)va_arg(ap, void *), 0, 16, 0, 0, 1); break;
        case 'c': {
            char c = va_arg(ap, int);
            p.zero = 0;
            field(o, &p, "", &c, 1, 0);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            int n = 0;
            if (!s) s = "(null)";
            while ((p.prec < 0 || n < p.prec) && s[n]) n++;
            p.zero = 0;
            field(o, &p, "", s, n, 0);
            break;
        }
        case 'n':
            if (size == -1) *va_arg(ap, short *) = o->n;
            else *va_arg(ap, int *) = o->n;
            break;
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': floating(o, &p, va_arg(ap, double), *fmt); break;
        case 0: return;
        default: put(o, *fmt);
        }
    }
}
int vfprintf(FILE *f, const char *fmt, va_list ap) {
    struct out o = {.f = f};
    unsigned char temp[256], *old = f->buf;
    int cap = f->cap, unbuffered = f->flags & F_NONE;
    if (unbuffered) { // still one write for the whole message
        flush(f);
        f->buf = temp, f->cap = sizeof temp, f->pos = f->len = 0;
    }
    format(&o, fmt, ap);
    if (unbuffered) flush(f), f->buf = old, f->cap = cap, f->flags &= ~F_WRITING;
    return f->flags & F_ERR ? -1 : (int)o.n;
}
int vsnprintf(char *s, size_t n, const char *fmt, va_list ap) {
    struct out o = {.s = s, .cap = n};
    format(&o, fmt, ap);
    if (n) s[o.n < n ? o.n : n - 1] = 0;
    return o.n;
}
int vsprintf(char *s, const char *fmt, va_list ap) { return vsnprintf(s, INT_MAX, fmt, ap); }
int vprintf(const char *fmt, va_list ap) { return vfprintf(stdout, fmt, ap); }
#define FORWARD(call) va_list ap; va_start(ap, fmt); int r = call; va_end(ap); return r
int printf(const char *fmt, ...) { FORWARD(vfprintf(stdout, fmt, ap)); }
int fprintf(FILE *f, const char *fmt, ...) { FORWARD(vfprintf(f, fmt, ap)); }
int sprintf(char *s, const char *fmt, ...) { FORWARD(vsnprintf(s, INT_MAX, fmt, ap)); }
int snprintf(char *s, size_t n, const char *fmt, ...) { FORWARD(vsnprintf(s, n, fmt, ap)); }

// ---- scanf ------------------------------------------------------------------------------------
int vfscanf(FILE *f, const char *fmt, va_list ap) {
    int done = 0, n = 0, c;
#define NEXT() (n++, fgetc(f))
#define BACK(ch) (n--, ungetc(ch, f))
    for (; *fmt; fmt++) {
        if (isspace((unsigned char)*fmt)) {
            while (isspace(c = NEXT())) {}
            BACK(c);
            continue;
        }
        if (*fmt != '%' || fmt[1] == '%') {
            if (*fmt == '%') {
                fmt++;
                while (isspace(c = NEXT())) {}
            } else c = NEXT();
            if (c == (unsigned char)*fmt) continue;
            BACK(c);
            return c == EOF && !done ? EOF : done;
        }
        int skip = 0, width = 0, size = 0;
        if (*++fmt == '*') skip = 1, fmt++;
        while (isdigit((unsigned char)*fmt)) width = width * 10 + *fmt++ - '0';
        for (;; fmt++) {
            if (*fmt == 'h') size--;
            else if (*fmt == 'l') size++;
            else if (*fmt == 'L') size = 1;
            else break;
        }
        if (*fmt == 'n') {
            if (!skip) *va_arg(ap, int *) = n;
            continue;
        }
        if (*fmt != 'c' && *fmt != '[') {
            while (isspace(c = NEXT())) {}
            BACK(c);
        }
        if (*fmt == 'c' || *fmt == 's' || *fmt == '[') {
            unsigned char set[256];
            const char conv = *fmt;
            if (conv == 'c' && !width) width = 1;
            if (conv == '[') {
                int not = fmt[1] == '^';
                fmt += 1 + not;
                memset(set, not, sizeof set);
                do {
                    int lo = (unsigned char)*fmt++, hi = lo;
                    if (!lo) return done;
                    if (*fmt == '-' && fmt[1] && fmt[1] != ']') hi = (unsigned char)fmt[1], fmt += 2;
                    for (; lo <= hi; lo++) set[lo] = !not;
                } while (*fmt != ']');
            }
            char *to = skip ? NULL : va_arg(ap, char *);
            int k = 0;
            for (; !width || k < width; k++) {
                c = NEXT();
                if (c == EOF || (conv == 's' && isspace(c)) || (conv == '[' && !set[c])) { BACK(c); break; }
                if (to) to[k] = c;
            }
            if (!k || (conv == 'c' && k < width)) return c == EOF && !done ? EOF : done;
            if (to && conv != 'c') to[k] = 0;
            done += !skip;
            continue;
        }
        // Numbers: take what can belong to one, then convert.
        char b[400], *end;
        int k = 0, real = strchr("eEfgG", *fmt) != NULL, digits = 0;
        int base = *fmt == 'd' || *fmt == 'u' ? 10 : *fmt == 'o' ? 8 : *fmt == 'x' || *fmt == 'X' || *fmt == 'p' ? 16 : *fmt == 'i' ? 0 : 10;
        int point = 0, exponent = 0;
        if (!*fmt) return done;
        if (!width || width > (int)sizeof b - 1) width = sizeof b - 1;
        for (c = 0; k < width; b[k++] = c) {
            c = NEXT();
            char last = k ? b[k - 1] | 32 : 0;
            if ((c == '+' || c == '-') && (!k || (real && last == 'e' && exponent == 1))) { if (exponent) exponent = 2; continue; }
            if (real) {
                if (isdigit(c)) { digits = 1; if (exponent) exponent = 3; continue; }
                if (c == '.' && !point && !exponent) { point = 1; continue; }
                if ((c | 32) == 'e' && digits && !exponent) { exponent = 1; continue; }
            } else {
                if ((c | 32) == 'x' && (base == 16 || !base) && last == ('0' | 32) && digits == 1) { base = 16; continue; }
                if (c == '0' && !base && !digits) { digits = 1; base = 0; continue; }
                int v = isdigit(c) ? c - '0' : isalpha(c) ? (c | 32) - 'a' + 10 : 99;
                if (!base && v < 10) base = digits ? 8 : 10;
                if (v < base) { digits++; continue; }
            }
            BACK(c);
            break;
        }
        b[k] = 0;
        if (!k && c == EOF) return done ? done : EOF;
        if (real) {
            double v = strtod(b, &end);
            if (end == b || (exponent && exponent < 3)) return done;
            if (!skip) {
                if (size > 0) *va_arg(ap, double *) = v;
                else *va_arg(ap, float *) = v;
            }
        } else {
            int is_signed = *fmt == 'd' || *fmt == 'i';
            unsigned long v = is_signed ? (unsigned long)strtol(b, &end, base) : strtoul(b, &end, base);
            if (end == b) return done;
            if (!skip) {
                if (size == -1) *va_arg(ap, short *) = v;
                else if (size == -2) *va_arg(ap, char *) = v;
                else *va_arg(ap, long *) = v;
            }
        }
        done += !skip;
    }
    return done;
}
int fscanf(FILE *f, const char *fmt, ...) { FORWARD(vfscanf(f, fmt, ap)); }
int scanf(const char *fmt, ...) { FORWARD(vfscanf(stdin, fmt, ap)); }
int sscanf(const char *s, const char *fmt, ...) {
    FILE f = {.flags = F_READ | F_STRING, .back = -1, .buf = (unsigned char *)s, .len = strlen(s)};
    FORWARD(vfscanf(&f, fmt, ap));
}
