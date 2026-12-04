.section .rodata
.balign 8
.global font_width, font_bitmap, cj_table, cj_end
font_width: .incbin "build/width.bin"
font_bitmap: .incbin "build/font.bin"
cj_table: .incbin "build/cangjie.bin"
cj_end:
.balign 8
.global zy_table, zy_end
zy_table: .incbin "build/zhuyin.bin"
zy_end:
.balign 8
.global zy_readings, zy_readings_end, zy_phrases, zy_phrases_end, zy_text
zy_readings: .incbin "build/zhuyin-readings.bin"
zy_readings_end:
.balign 8
zy_phrases: .incbin "build/zhuyin-phrases.bin"
zy_phrases_end:
zy_text: .incbin "build/zhuyin-text.bin"
.global zhuyin_license
zhuyin_license: .incbin "assets/McBopomofo-MIT.txt"
.global boot_art
boot_art: .incbin "build/boot-art.bin"
.section .note.GNU-stack,"",%progbits
