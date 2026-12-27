#ifndef _STDARG_H
#define _STDARG_H
#ifdef __clang__
typedef __builtin_va_list va_list;
#define va_start(ap, last) __builtin_va_start(ap, last)
#define va_arg(ap, type) __builtin_va_arg(ap, type)
#define va_end(ap) __builtin_va_end(ap)
#else
typedef char *va_list;
#define __va_size(x) ((sizeof(x) + 3) & ~3)
#define va_start(ap, last) ((void)((ap) = (char *)&(last) + __va_size(last)))
#define va_arg(ap, type) (*(type *)((ap) += __va_size(type), (ap) - __va_size(type)))
#define va_end(ap) ((void)0)
#endif
#endif
