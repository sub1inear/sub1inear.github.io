# Kernel entry point, interrupt stubs and the context switch.
.section .text.entry, "ax"
.global _start
_start:
    cli
    cld
    xor %eax, %eax
    mov $__bss_start, %edi
    mov $__bss_end, %ecx
    sub %edi, %ecx
    rep stosb
    mov $boot_stack_top, %esp
    mov %cr0, %eax
    and $~0xc, %eax            # no FPU emulation, no lazy switching
    or $0x22, %eax
    mov %eax, %cr0
    fninit
    call kmain
1:  hlt
    jmp 1b

.text
# One 16-byte stub per vector, so the IDT is just isr_stubs + 16 * n.
.balign 16
.global isr_stubs
isr_stubs:
.irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47
    .balign 16
    .if (\n == 8) || (\n >= 10 && \n <= 14) || (\n == 17)
    .else
    push $0
    .endif
    push $\n
    jmp isr_common
.endr

.global isr_syscall
isr_syscall:
    push $0
    push $128
    jmp isr_common

.balign 16
isr_common:
    pusha
    push %ds
    push %es
    mov %cr2, %eax
    push %eax
    mov $16, %eax
    mov %eax, %ds
    mov %eax, %es
    cld
    push %esp
    call isr_dispatch
    add $4, %esp
.global isr_return
isr_return:                    # new processes start here, on a made-up frame
    add $4, %esp
    pop %es
    pop %ds
    popa
    add $8, %esp
    iret

# void context_switch(u32 *save_esp, u32 load_esp)
.global context_switch
context_switch:
    mov 4(%esp), %eax
    mov 8(%esp), %edx
    push %ebp
    push %ebx
    push %esi
    push %edi
    mov %esp, (%eax)
    mov %edx, %esp
    pop %edi
    pop %esi
    pop %ebx
    pop %ebp
    ret

.section .rodata
.balign 16
.global rootfs_blob, fonts_blob
rootfs_blob: .incbin "rootfs.bin"
.balign 16
fonts_blob:  .incbin "fonts.bin"

.bss
.balign 16
.skip 32768
boot_stack_top:
