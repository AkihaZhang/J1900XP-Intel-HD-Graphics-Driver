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
    mov dx, offset blocks
    call puts
    mov ax, [ctrl+18]
    call decimal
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
    /* Match the miniport's real-mode linear address limits. */
    movzx eax, ax
    shl eax, 4
    movzx edx, bx
    add eax, edx
    cmp eax, 0x400
    jb badlist
    cmp eax, 0xffffe
    ja badlist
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
    mov word ptr [fmt], offset unknown
    mov word ptr [effective], 0
    mov byte ptr [src], '-'
    mov byte ptr [cand], '-'
    cmp word ptr [ctrl+4], 0x0200
    jb no_lfb
    test word ptr [info], 0x80
    jz no_lfb
    mov ax, [info+40]
    or ax, [info+42]
    jz no_lfb

    /* Always print the actual firmware pitch. For VBE 3.0, if the linear
       pitch is zero flag the miniport's fallback to the older fields. */
    mov si, offset info + 31
    mov ax, [info+16]
    mov [effective], ax
    mov byte ptr [src], 'B'
    cmp word ptr [ctrl+4], 0x0300
    jb pitch_ready
    mov byte ptr [src], 'F'
    mov ax, [info+50]
    test ax, ax
    jz pitch_ready
    mov byte ptr [src], 'L'
    mov si, offset info + 54
    mov [effective], ax
pitch_ready:
    call decimal
    call space
    mov ax, [info+42]
    call hex
    mov ax, [info+40]
    call hex
    jmp details
no_lfb:
    mov dx, offset none
    call puts
details:
    call space
    xor ax, ax
    mov al, [info+24]
    call decimal
    mov dl, '/'
    call putc
    xor ax, ax
    mov al, [info+27]
    call decimal
    call space
    mov dl, [src]
    call putc
    call space
    cmp byte ptr [src], '-'
    je no_fields
    cmp byte ptr [info+27], 6
    jne no_fields
    call channel
    mov dl, '/'
    call putc
    add si, 2
    call channel
    mov dl, '/'
    call putc
    add si, 2
    call channel
    sub si, 4
    call classify
    jmp print_format
no_fields:
    mov dl, '-'
    call putc
print_format:
    call space
    mov dx, [fmt]
    call puts
    call space
    mov dl, [cand]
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
    mov dx, offset good_title
    call puts
    mov ax, [good]
    call decimal
    mov dx, offset fallback_title
    call puts
    mov ax, [fallback]
    call decimal
    mov dx, offset id_title
    call puts
    mov ax, 512
    sub ax, [budget]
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

/* SI points at two bytes: channel width, least significant bit. */
channel:
    xor ax, ax
    mov al, [si]
    call decimal
    mov dl, '@'
    call putc
    xor ax, ax
    mov al, [si+1]
    call decimal
    ret

/* Compare all three RGB masks. The candidate mark also checks the mode
   fields used by the XP miniport, except PCI resources and live registers. */
classify:
    cmp byte ptr [info+25], 16
    jne try32
    cmp word ptr [si], 0x0b05
    jne reject
    cmp word ptr [si+2], 0x0506
    jne reject
    cmp word ptr [si+4], 0x0005
    jne reject
    mov word ptr [fmt], offset rgb565
    mov cx, 1
    jmp validate
try32:
    cmp byte ptr [info+25], 32
    jne reject
    cmp word ptr [si], 0x1008
    jne reject
    cmp word ptr [si+2], 0x0808
    jne reject
    cmp word ptr [si+4], 0x0008
    jne reject
    mov word ptr [fmt], offset xrgb
    mov cx, 2
validate:
    cmp word ptr [mode], 0x100
    jb reject
    cmp word ptr [mode], 0x1ff
    ja reject
    test word ptr [info], 8        /* color (graphical, supported, LFB checked) */
    jz reject
    cmp byte ptr [info+24], 1
    jne reject
    test word ptr [info+40], 4095
    jnz reject
    mov ax, [info+18]
    cmp ax, 640
    jb reject
    cmp ax, 2560
    ja reject
    cmp word ptr [info+20], 480
    jb reject
    cmp word ptr [info+20], 1600
    ja reject
    shl ax, cl
    cmp [effective], ax
    jb reject
    mov ax, [effective]
    cmp ax, 16384
    ja reject
    test ax, 63
    jnz reject
    /* pitch * height <= TotalMemory * 65536. */
    mul word ptr [info+20]
    cmp dx, [ctrl+18]
    ja reject
    jb enough
    test ax, ax
    jnz reject
enough:
    /* Inclusive end = base + byte_count - 1, with a full 32-bit carry check. */
    sub ax, 1
    sbb dx, 0
    add ax, [info+40]
    adc dx, [info+42]
    jc reject
    cmp byte ptr [src], 'F'
    je maybe
    mov byte ptr [cand], '+'
    inc word ptr [good]
    ret
maybe:
    mov byte ptr [cand], '?'
    inc word ptr [fallback]
reject:
    ret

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
blocks:    .ascii " VRAM_64K=$"
cols:      .ascii "\r\nMODE ATTR SIZE BPP PITCH LFB_PITCH BASE PL/MM SRC R/G/B FORMAT CAND\r\n$"
none:      .ascii "- -$"
unknown:   .ascii "-$"
rgb565:    .ascii "RGB565$"
xrgb:      .ascii "XRGB8888$"
good_title: .ascii "  Candidates(+): $"
fallback_title: .ascii "  Fallback(?): $"
id_title: .ascii "  IDs: $"
total:     .ascii "Graphics modes listed: $"
failed:    .ascii " query failed AX=$"
newline:   .ascii "\r\n$"
nocontrol: .ascii "No valid VBE controller data.\r\n$"
invalid:   .ascii "Invalid or truncated VBE mode list.\r\n$"
.balign 4
mode:      .word 0
shown:     .word 0
good:      .word 0
fallback:  .word 0
effective: .word 0
fmt:       .word 0
src:       .byte 0
cand:      .byte 0
budget:    .word 512
.balign 4
ctrl:      .ascii "VBE2"
           .space 508
info:      .space 256
