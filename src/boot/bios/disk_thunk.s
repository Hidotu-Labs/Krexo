; int bios_edd_read(uint32_t drive, uint64_t lba, uint32_t sectors)
; The disk address packet and real-mode code are linked below 64 KiB. The
; caller copies the data from 0x30000 after BIOS returns to protected mode.
section .text.bios_disk
global bios_edd_read

[bits 32]
bios_edd_read:
    pushfd
    pushad
    cli
    mov [protected_stack], esp
    mov eax, [esp + 40]
    mov [drive], al
    mov eax, [esp + 44]
    mov [packet + 8], eax
    mov eax, [esp + 48]
    mov [packet + 12], eax
    mov ax, [esp + 52]
    mov [packet + 2], ax
    sgdt [protected_gdt]
    sidt [protected_idt]
    lgdt [thunk_gdt_pointer]
    jmp 0x18:protected_16

[bits 16]
protected_16:
    mov ax, 0x20
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov eax, cr0
    and al, 0xfe
    mov cr0, eax
    jmp 0:real_mode

real_mode:
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ax, 0x2000
    mov ss, ax
    mov sp, 0xfff0
    lidt [real_idt]

    mov dl, [drive]
    mov si, packet
    mov ah, 0x42
    cld
    push ds
    sti
    int 0x13
    cli
    pop ds
    setc byte [read_failed]

    lgdt [thunk_gdt_pointer]
    mov eax, cr0
    or al, 1
    mov cr0, eax
    jmp dword 0x08:protected_32

[bits 32]
protected_32:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, [protected_stack]
    lgdt [protected_gdt]
    lidt [protected_idt]
    popad
    movzx eax, byte [read_failed]
    popfd
    ret

align 8
thunk_gdt:
    dq 0
    dq 0x00cf9a000000ffff ; Flat 32-bit code
    dq 0x00cf92000000ffff ; Flat 32-bit data
    dq 0x00009a000000ffff ; 16-bit code, base zero
    dq 0x000092000000ffff ; 16-bit data, base zero
thunk_gdt_pointer:
    dw $ - thunk_gdt - 1
    dd thunk_gdt
real_idt:
    dw 0x3ff
    dd 0

align 4
packet:
    db 16, 0
    dw 0
    dw 0, 0x3000
    dq 0
protected_stack: dd 0
protected_gdt:   times 6 db 0
protected_idt:   times 6 db 0
drive:          db 0
read_failed:    db 0
