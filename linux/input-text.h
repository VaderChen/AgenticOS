#pragma once
#include <stdbool.h>
/* evdev 掃描碼與桌面鍵盤的英數配置。 */
static inline char text_key(unsigned key, bool shift) {
    static const char plain[] = "\0\0331234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'\x60\0\\zxcvbnm,./\0*\0 ";
    static const char upper[] = "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
    return key < sizeof plain-1 ? (shift ? upper : plain)[key] : 0;
}
