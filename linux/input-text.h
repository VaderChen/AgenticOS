#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 共用插入游標及剪貼文字的輸入規則。 */
void input_caret(int x, int right, int y, int height, const char *text);
void input_caret_reset(void);
void input_caret_frame(void);
void input_caret_tick(uint64_t now);
unsigned input_caret_wait(uint64_t now, unsigned idle);
void input_paste_line(const char *text, void (*character)(char));
/* evdev 掃描碼與桌面鍵盤的英數配置。 */
static inline char text_key(unsigned key, bool shift) {
    static const char plain[] = "\0\0331234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'\x60\0\\zxcvbnm,./\0*\0 ";
    static const char upper[] = "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
    return key < sizeof plain-1 ? (shift ? upper : plain)[key] : 0;
}
