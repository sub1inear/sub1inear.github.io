// Direct access to the kernel's system calls.
#pragma once
#include "abi.h"

static inline int sys5(int n, int a, int b, int c, int d, int e) {
    int r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "b"(a), "c"(b), "d"(c), "S"(d), "D"(e) : "memory");
    return r;
}
#define sys(n, a, b, c) sys5(SYS_##n, (int)(a), (int)(b), (int)(c), 0, 0)
extern void __sigreturn(void);
