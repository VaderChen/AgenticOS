#include "boot-art.h"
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
.global reef_fish
reef_fish: .incbin "assets/reef-fish.rgb"
.global reef_rgb, reef_rgb_end
reef_rgb: .incbin "assets/reef.rgb.z"
reef_rgb_end:
.balign 8
.global boot_art, boot_art_end
boot_art: .incbin "build/boot-art.bin"
boot_art_end:
/* 讓組譯輸入隨動畫資料更新，避免重用舊的 .incbin 內容。 */
.asciz BOOT_ART_SHA256
#ifdef ASSETS_SHA256
.asciz ASSETS_SHA256
#endif
.global local_chat_html,local_chat_script
local_chat_html:
.ascii "<!doctype html><html><head><meta charset=utf-8><style>"
.incbin "linux/chat-web/style.css"
.incbin "linux/chat-web/local.html"
.byte 0
local_chat_script:
.incbin "linux/chat-web/vendor-js/marked.js"
.ascii "\n;\n"
.incbin "linux/chat-web/messages.js"
.ascii "\nconst emojiData='"
.incbin "linux/chat-web/vendor-js/NotoEmoji.woff2.b64"
.ascii "';\n"
.incbin "linux/chat-web/local.js"
.byte 0
.section .note.GNU-stack,"",%progbits
