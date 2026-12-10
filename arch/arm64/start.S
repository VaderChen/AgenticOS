.text
.globl kernel_entry
kernel_entry:
    msr daifset, #15
    adrp x1, stack_end
    add x1, x1, :lo12:stack_end
    mov sp,x1
    bl desktop
1:  wfi
    b 1b

.balign 2048
.globl arm_vectors
arm_vectors:
.set slot,0
.rept 16
    .if (slot % 4) == 1
        b arm_irq
    .else
        b 1f
    .endif
    .space 124
    .set slot,slot+1
.endr
1:  msr daifset,#15
2:  wfi
    b 2b


arm_irq:
    stp x0,x1,[sp,#-32]!
    stp x2,x3,[sp,#16]
    adrp x0,arm_cpuif
    ldr x0,[x0,:lo12:arm_cpuif]
    ldr w1,[x0,#12]
    and w2,w1,#1023
    cmp w2,#1020
    b.hs irq_done
    cmp w2,#27
    b.ne irq_eoi
    adrp x3,arm_interval
    ldr w3,[x3,:lo12:arm_interval]
    msr cntv_tval_el0,x3
    isb
irq_eoi:
    str w1,[x0,#16]
    dsb sy
irq_done:
    ldp x2,x3,[sp,#16]
    ldp x0,x1,[sp],#32
    eret
.section .rdata,"dr"
.globl font_width, font_bitmap, cj_table, cj_end
font_width: .incbin "build/width.bin"
font_bitmap: .incbin "build/font.bin"
.balign 4
cj_table: .incbin "build/cangjie.bin"
cj_end:
.globl boot_art, boot_art_end
boot_art: .incbin "build/boot-art.bin"
boot_art_end:
.bss
.balign 16
.space 65536
stack_end:
