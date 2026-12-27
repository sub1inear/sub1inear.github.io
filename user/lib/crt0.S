# Program entry: the kernel leaves argc, argv and envp on the stack.
.section .text.entry, "ax"
.global _start, __sigreturn
_start:
    pop %eax
    pop %ecx
    pop %edx
    and $-16, %esp
    sub $4, %esp
    push %edx
    push %ecx
    push %eax
    call main
    mov %eax, %ebx
    mov $1, %eax               # SYS_exit
    int $0x80
__sigreturn:                   # signal handlers return here
    mov $9, %eax               # SYS_sigreturn
    int $0x80
