# Program entry and the few things C cannot say.
.section .text.entry, "ax"
.global _start
_start:                        # the kernel leaves argc, argv and envp on the stack
    pop %eax
    pop %ecx
    pop %edx
    and $-16, %esp
    sub $4, %esp
    mov %edx, environ
    push %edx
    push %ecx
    push %eax
    call main
    push %eax
    call exit

.text
.global __sigreturn, __syscall, setjmp, longjmp, __ftoi
__ftoi:                        # /bin/cc: the top of the FPU's stack to EAX, cut off
    sub $16, %esp
    fnstcw (%esp)
    movzwl (%esp), %eax
    or $0x0c00, %eax
    mov %ax, 4(%esp)
    fldcw 4(%esp)
    fistpll 8(%esp)            # 64 bits, so that every unsigned fits
    fldcw (%esp)
    mov 8(%esp), %eax
    add $16, %esp
    ret
__sigreturn:                   # signal handlers return here
    mov $9, %eax               # SYS_sigreturn
    int $0x80

# int __syscall(int number, a, b, c)
__syscall:
    push %ebx
    mov 8(%esp), %eax
    mov 12(%esp), %ebx
    mov 16(%esp), %ecx
    mov 20(%esp), %edx
    int $0x80
    pop %ebx
    ret

setjmp:
    mov 4(%esp), %eax
    mov %ebx, (%eax)
    mov %esi, 4(%eax)
    mov %edi, 8(%eax)
    mov %ebp, 12(%eax)
    lea 4(%esp), %ecx
    mov %ecx, 16(%eax)
    mov (%esp), %ecx
    mov %ecx, 20(%eax)
    xor %eax, %eax
    ret
longjmp:
    mov 4(%esp), %edx
    mov 8(%esp), %eax
    test %eax, %eax
    jnz 1f
    inc %eax
1:  mov (%edx), %ebx
    mov 4(%edx), %esi
    mov 8(%edx), %edi
    mov 12(%edx), %ebp
    mov 16(%edx), %esp
    jmp *20(%edx)
