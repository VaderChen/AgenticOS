// Freestanding Linux AArch64 ELF. The host supplies the Linux userspace ABI.
.text
.global _start
.type _start, %function
_start:
    sub sp, sp, #400
    add x0, sp, #0
    mov x8, #160          // uname(struct utsname *)
    svc #0
    cbnz x0, .Lfail

    add x1, sp, #0        // sysname
    bl .Lprint_field
    cbnz x0, .Lfail
    mov w4, #32
    bl .Lprint_byte
    cbnz x0, .Lfail
    add x1, sp, #260      // machine, the fifth 65-byte field
    bl .Lprint_field
    cbnz x0, .Lfail
    mov w4, #10
    bl .Lprint_byte
    cbnz x0, .Lfail
    mov x0, #0
    b .Lexit

.Lfail:
    mov x0, #1
.Lexit:
    mov x8, #93           // exit
    svc #0

.Lprint_field:
    add x3, x1, #0
    mov x2, #0
.Lscan:
    ldrb w5, [x3]
    cbz w5, .Lwrite
    add x3, x3, #1
    add x2, x2, #1
    b .Lscan
.Lprint_byte:
    strb w4, [sp, #399]
    add x1, sp, #399
    mov x2, #1
.Lwrite:
    mov x0, #1            // stdout
    mov x8, #64           // write
    svc #0
    sub x0, x0, x2
    ret
.size _start, .-_start
