#pragma once
#include "../../kernel/input.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 共用插入游標及剪貼文字的輸入規則。 */
/* value 與 preview 都是畫面可顯示的文字，密碼欄位須先遮蔽。 */
void input_draw_line(int x, int y, int right, const char *value, const char *placeholder, bool focused);
void input_caret(int x, int y, int w, int h, uint32_t tint, const char *preview);
bool input_caret_preview(int x, int y, int right);
void input_caret_reset(void);
void input_paste_line(const char *text, void (*character)(char));
/* evdev 掃描碼與桌面鍵盤的英數配置。 */
static inline char text_key(unsigned key, bool shift) {
    static const char plain[] = "\0\0331234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'\x60\0\\zxcvbnm,./\0*\0 ";
    static const char upper[] = "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
    return key < sizeof plain-1 ? (shift ? upper : plain)[key] : keypad_character(key);
}
