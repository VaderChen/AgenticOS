bits 64
default rel
section .text
global kernel_entry
extern desktop
kernel_entry:
    cli
    lea rsp, [stack_end]
    sub rsp, 32
    lgdt [gdtr]
    push 8
    lea rax, [cs_ready]
    push rax
    retfq
cs_ready:
    mov ax, 16
    mov ds, ax
    mov es, ax
    mov ss, ax
    cld
    call desktop
halt:
    cli
    hlt
    jmp halt
extern lapic_eoi
global timer_irq, spurious_irq
timer_irq:
    push rax
    mov rax, [lapic_eoi]
    test rax, rax
    jz .x2
    mov dword [rax], 0
    jmp .done
.x2:
    push rcx
    push rdx
    mov ecx, 0x80b
    xor eax, eax
    xor edx, edx
    wrmsr
    pop rdx
    pop rcx
.done:
    pop rax
spurious_irq:
    iretq
global fault_stop
fault_stop:
    mov dx, 0xe9
    mov al, '!'
    out dx, al
    jmp halt
section .rdata
align 8
gdt:
    dq 0, 0x00af9a000000ffff, 0x00cf92000000ffff
gdtr:
    dw $-gdt-1
    dq gdt
global font_width, font_bitmap, cj_table, cj_end
font_width: incbin "build/width.bin"
font_bitmap: incbin "build/font.bin"
align 4
cj_table: incbin "build/cangjie.bin"
cj_end:
global boot_art, boot_art_end
boot_art: incbin "build/boot-art.bin"
boot_art_end:
section .bss
align 16
resb 65536
stack_end:
