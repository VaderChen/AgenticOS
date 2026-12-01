.section .rodata
.balign 8
.global font_width, font_bitmap, cj_table, cj_end
font_width: .incbin "build/width.bin"
font_bitmap: .incbin "build/font.bin"
cj_table: .incbin "build/cangjie.bin"
cj_end:
.global boot_art
boot_art: .incbin "build/boot-art.bin"
.section .note.GNU-stack,"",%progbits
