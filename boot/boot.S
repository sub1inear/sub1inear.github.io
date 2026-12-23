# Bootloader. BIOS loads the first 512 bytes at 0x7c00; those bytes load the
# rest of this file (stage 2), which gathers a memory map, picks a video mode,
# copies the kernel to 1 MiB and enters 32-bit protected mode.
#
# Disk layout:  sector 0       stage 1
#               sectors 1-15   stage 2
#               sector 16...   kernel (flat binary)
.code16
.global _start
.set BOOTINFO, 0x5000          # struct bootinfo in kernel/os.h
.set MMAP,     0x5100
.set VBEINFO,  0x6000
.set MODEINFO, 0x6200
.set BOUNCE,   0x10000         # 32 KiB staging buffer for disk reads
.set KERNEL,   0x100000

_start:
    ljmp $0, $1f
1:  xor %ax, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    mov $0x7c00, %sp
    cld
    mov %dl, drive
    mov $dap, %si
    mov $0x42, %ah
    int $0x13
    jc disk_error
    jmp stage2

disk_error:
    mov $msg_disk, %si
print:
    lodsb
    test %al, %al
    jz hang
    mov $0x0e, %ah
    mov $7, %bx
    int $0x10
    jmp print
hang:
    hlt
    jmp hang

msg_disk: .asciz "sub1inear: disk read error"
drive:    .byte 0
.balign 4
dap:      .byte 16, 0
dap_n:    .word 15
dap_off:  .word 0x7e00
dap_seg:  .word 0
dap_lba:  .long 1, 0

# Fields patched from outside. The web page writes the first three so the
# desktop matches the browser window, pixel for pixel; tools/build.py writes kernel_sectors.
.org 426
want_scale:     .word 0            # quarters: 4 = 100%, 12 = 300%
want_w:         .word 0
want_h:         .word 0
kernel_sectors: .long 0
.org 510
.word 0xaa55

# ---------------------------------------------------------------- stage 2
stage2:
    mov $0x2401, %ax           # A20 on: ask the BIOS, then the fast gate
    int $0x15
    in $0x92, %al
    or $2, %al
    and $0xfe, %al
    out %al, $0x92

# Load the kernel 64 sectors at a time, letting the BIOS move each chunk high.
    movw $0, dap_off
    movw $(BOUNCE >> 4), dap_seg
    movl $16, dap_lba
load:
    mov kernel_sectors, %eax
    test %eax, %eax
    jz loaded
    cmp $64, %eax
    jbe 1f
    mov $64, %eax
1:  mov %ax, dap_n
    push %eax
    mov drive, %dl
    mov $dap, %si
    mov $0x42, %ah
    int $0x13
    jc disk_error
    mov $move_gdt, %si
    mov $0x4000, %cx           # words
    mov $0x87, %ah
    int $0x15
    jc disk_error
    pop %eax
    sub %eax, kernel_sectors
    add %eax, dap_lba
    addl $0x8000, move_dst     # base bits 0-23; the image stays under 16 MiB
    jmp load
loaded:

# Memory map (E820) -> MMAP, count in bootinfo
    xor %ebx, %ebx
    mov $MMAP, %di
    xor %bp, %bp
1:  mov $0xe820, %eax
    mov $24, %ecx
    mov $0x534d4150, %edx
    int $0x15
    jc 2f
    inc %bp
    add $24, %di
    cmp $32, %bp
    jae 2f
    test %ebx, %ebx
    jnz 1b
2:  movzwl %bp, %eax
    mov %eax, BOOTINFO

# Video: walk the VBE mode list once per wanted size, best first.
    movl $0x32454256, VBEINFO  # "VBE2"
    mov $VBEINFO, %di
    mov $0x4f00, %ax
    int $0x10
    cmp $0x4f, %ax
    jne no_video
    mov $sizes, %bp
next_size:
    cmpw $0, (%bp)
    je no_video
    lfs VBEINFO+14, %si
next_mode:
    mov %fs:(%si), %cx
    add $2, %si
    cmp $0xffff, %cx
    je 3f
    push %cx
    mov $MODEINFO, %di
    mov $0x4f01, %ax
    int $0x10
    pop %cx
    cmp $0x4f, %ax
    jne next_mode
    testb $0x80, MODEINFO      # linear framebuffer?
    jz next_mode
    cmpb $32, MODEINFO+25
    jne next_mode
    mov MODEINFO+18, %ax
    cmp (%bp), %ax
    jne next_mode
    mov MODEINFO+20, %ax
    cmp 2(%bp), %ax
    jne next_mode
    mov %cx, %bx
    or $0x4000, %bx
    mov $0x4f02, %ax
    int $0x10
    movzwl MODEINFO+18, %eax
    mov %eax, BOOTINFO+4
    movzwl MODEINFO+20, %eax
    mov %eax, BOOTINFO+8
    movzwl MODEINFO+16, %eax
    mov %eax, BOOTINFO+12
    mov MODEINFO+40, %eax
    mov %eax, BOOTINFO+16
    movzwl want_w, %eax
    mov %eax, BOOTINFO+20
    movzwl want_h, %eax
    mov %eax, BOOTINFO+24
    movzwl want_scale, %eax
    mov %eax, BOOTINFO+28

    cli
    lgdt gdt_ptr
    mov %cr0, %eax
    or $1, %al
    mov %eax, %cr0
    ljmp $8, $protected
3:  add $4, %bp
    jmp next_size

no_video:
    mov $msg_video, %si
    jmp print
msg_video: .asciz "sub1inear: no 32-bit VESA mode"

.balign 4
sizes: .word 1280,720, 1024,768, 800,600, 640,480, 0,0

.balign 8
move_gdt:                      # descriptor table for int 15h/87h
    .quad 0, 0
    .word 0xffff, BOUNCE & 0xffff
    .byte BOUNCE >> 16, 0x93, 0, 0
    .word 0xffff
move_dst:
    .long 0x93000000 | KERNEL
    .word 0
    .quad 0, 0

gdt:
    .quad 0
    .quad 0x00cf9a000000ffff
    .quad 0x00cf92000000ffff
gdt_ptr:
    .word . - gdt - 1
    .long gdt

.code32
protected:
    mov $16, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs
    mov %ax, %ss
    mov $KERNEL, %eax
    jmp *%eax
.org 8192
