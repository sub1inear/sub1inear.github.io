#ifndef _STRING_H
#define _STRING_H
#include <stddef.h>
void *memchr(const void *s, int c, size_t n), *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n), *memset(void *d, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n), strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n), strcoll(const char *a, const char *b);
char *strcat(char *d, const char *s), *strncat(char *d, const char *s, size_t n), *strcpy(char *d, const char *s);
char *strncpy(char *d, const char *s, size_t n), *strchr(const char *s, int c), *strrchr(const char *s, int c);
char *strpbrk(const char *s, const char *set), *strstr(const char *s, const char *sub), *strtok(char *s, const char *set);
char *strerror(int e), *strdup(const char *s);
size_t strlen(const char *s), strspn(const char *s, const char *set), strcspn(const char *s, const char *set);
size_t strxfrm(char *d, const char *s, size_t n);
#endif
