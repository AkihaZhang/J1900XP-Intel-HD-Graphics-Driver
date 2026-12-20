/* DOS .COM, VBE inquiry only. No video mode, register or framebuffer writes. */
.intel_syntax noprefix
.code16
.text
.global _start
_start:
    push cs
    pop ds
    push cs
    pop es
    cld
    mov di, offset ctrl
    mov ax, 0x4f00
    int 0x10
    push cs
    pop ds
    cld
    cmp ax, 0x004f
    jne badctrl
    cmp word ptr [ctrl], 0x4556
    jne badctrl
    cmp word ptr [ctrl+2], 0x4153
    jne badctrl
    mov dx, offset title
    call puts
    mov ax, [ctrl+4]
    call hex
    mov dx, offset cols
    call puts
    mov ax, [ctrl+14]
    or ax, [ctrl+16]
    jz badlist
nextmode:
    mov bx, [ctrl+14]
    mov ax, [ctrl+16]
    cmp bx, 0xfffe
    ja badlist
    mov es, ax
    mov cx, es:[bx]
    cmp cx, 0xffff
    je finish
    cmp word ptr [budget], 0
    je badlist
    dec word ptr [budget]
    add word ptr [ctrl+14], 2
    jc badlist
    mov [mode], cx

    push cs
    pop es
    mov di, offset info
    xor ax, ax
    mov cx, 128
    rep stosw
    mov di, offset info
    mov cx, [mode]
    mov ax, 0x4f01
    int 0x10
    push cs
    pop ds
    cld
    cmp ax, 0x004f
    jne badmode
    mov ax, [info]
    and ax, 0x11
    cmp ax, 0x11                  /* supported graphics modes only */
    jne nextmode
    inc word ptr [shown]
    mov ax, [mode]
    call hex
    call space
    mov ax, [info]
    call hex
    call space
    mov ax, [info+18]
    call decimal
    mov dl, 'x'
    call putc
    mov ax, [info+20]
    call decimal
    call space
    xor ax, ax
    mov al, [info+25]
    call decimal
    call space
    mov ax, [info+16]
    call decimal
    call space
    cmp word ptr [ctrl+4], 0x0200
    jb no_lfb
    test word ptr [info], 0x80
    jz no_lfb
    mov ax, [info+40]
    or ax, [info+42]
    jz no_lfb
    mov ax, [info+16]
    cmp word ptr [ctrl+4], 0x0300
    jb print_pitch
    mov ax, [info+50]
print_pitch:
    call decimal                 /* 0 means not reported */
    jmp eol
no_lfb:
    mov dl, '-'
    call putc
eol:
    mov dx, offset newline
    call puts
    jmp nextmode
badmode:
    push ax
    mov ax, [mode]
    call hex
    mov dx, offset failed
    call puts
    pop ax
    call hex
    jmp eol
finish:
    mov dx, offset total
    call puts
    mov ax, [shown]
    call decimal
    mov dx, offset newline
    call puts
    mov ax, 0x4c00
    int 0x21
badctrl:
    mov dx, offset nocontrol
    call puts
    mov ax, 0x4c01
    int 0x21
badlist:
    mov dx, offset invalid
    call puts
    mov ax, 0x4c02
    int 0x21

puts:
    mov ah, 9
    int 0x21
    ret
space:
    mov dl, ' '
putc:
    mov ah, 2
    int 0x21
    ret
hex:
    mov bx, ax
    mov cx, 4
hex1:
    rol bx, 4
    mov dl, bl
    and dl, 15
    cmp dl, 10
    jb digit
    add dl, 7
digit:
    add dl, '0'
    call putc
    loop hex1
    ret
decimal:
    xor cx, cx
    mov bx, 10
divide:
    xor dx, dx
    div bx
    push dx
    inc cx
    or ax, ax
    jne divide
printnum:
    pop dx
    add dl, '0'
    call putc
    loop printnum
    ret

title:     .ascii "J19VBE  VBE(hex)=$"
cols:      .ascii "\r\nMODE ATTR SIZE BPP PITCH LFB_PITCH\r\n$"
total:     .ascii "Graphics modes listed: $"
failed:    .ascii " query failed AX=$"
newline:   .ascii "\r\n$"
nocontrol: .ascii "No valid VBE controller data.\r\n$"
invalid:   .ascii "Invalid or truncated VBE mode list.\r\n$"
.balign 4
mode:      .word 0
shown:     .word 0
budget:    .word 512
.balign 4
ctrl:      .ascii "VBE2"
           .space 508
info:      .space 256
