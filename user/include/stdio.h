#ifndef _STDIO_H
#define _STDIO_H
#include <stdarg.h>
#include <stddef.h>
typedef struct __file FILE;
typedef long fpos_t;
struct __file {
    int fd, flags, back;       /* back: pushed-back character, or -1 */
    unsigned char *buf;
    int cap, pos, len;         /* reading: pos..len is unread; writing: 0..pos waits */
    int pid;                   /* popen */
    FILE *next;
};
extern FILE __std[3];
#define stdin (&__std[0])
#define stdout (&__std[1])
#define stderr (&__std[2])
#define EOF (-1)
#define BUFSIZ 4096
#define FILENAME_MAX 256
#define FOPEN_MAX 28
#define L_tmpnam 32
#define TMP_MAX 1000000
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#define _IOFBF 0
#define _IOLBF 1
#define _IONBF 2
int remove(const char *path), rename(const char *from, const char *to);
FILE *tmpfile(void);
char *tmpnam(char *s);
int fclose(FILE *f), fflush(FILE *f);
FILE *fopen(const char *path, const char *mode), *freopen(const char *path, const char *mode, FILE *f);
FILE *fdopen(int fd, const char *mode), *popen(const char *command, const char *mode);
int pclose(FILE *f), fileno(FILE *f);
void setbuf(FILE *f, char *buf);
int setvbuf(FILE *f, char *buf, int mode, size_t size);
int fprintf(FILE *f, const char *fmt, ...), printf(const char *fmt, ...), sprintf(char *s, const char *fmt, ...);
int snprintf(char *s, size_t n, const char *fmt, ...), vsnprintf(char *s, size_t n, const char *fmt, va_list ap);
int vfprintf(FILE *f, const char *fmt, va_list ap), vprintf(const char *fmt, va_list ap), vsprintf(char *s, const char *fmt, va_list ap);
int fscanf(FILE *f, const char *fmt, ...), scanf(const char *fmt, ...), sscanf(const char *s, const char *fmt, ...);
int vfscanf(FILE *f, const char *fmt, va_list ap);
int fgetc(FILE *f), getc(FILE *f), getchar(void), ungetc(int c, FILE *f);
char *fgets(char *s, int n, FILE *f), *gets(char *s);
int fputc(int c, FILE *f), putc(int c, FILE *f), putchar(int c), fputs(const char *s, FILE *f), puts(const char *s);
size_t fread(void *p, size_t size, size_t n, FILE *f), fwrite(const void *p, size_t size, size_t n, FILE *f);
int fgetpos(FILE *f, fpos_t *pos), fsetpos(FILE *f, const fpos_t *pos), fseek(FILE *f, long off, int whence);
long ftell(FILE *f);
void rewind(FILE *f), clearerr(FILE *f), perror(const char *s);
int feof(FILE *f), ferror(FILE *f);
#endif
