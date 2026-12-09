#include "../../build/boot-art.h"
.section __TEXT,__const
.p2align 3
.globl _font_width, _font_bitmap, _cj_table, _cj_end, _boot_art, _boot_art_end
_font_width: .incbin "../build/width.bin"
_font_bitmap: .incbin "../build/font.bin"
_cj_table: .incbin "../build/cangjie.bin"
_cj_end:
_boot_art: .incbin "../build/boot-art.bin"
_boot_art_end:
