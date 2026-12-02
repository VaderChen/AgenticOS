#pragma once
#include <stdbool.h>
/* 實體鍵採 Linux input-event-codes 的編號，與目前鍵盤配置及 CPU 無關。 */
enum {
    KEY_ESCAPE = 1,
    KEY_BACKSPACE = 14,
    KEY_TAB = 15,
    KEY_ENTER = 28,
    KEY_LEFT_SHIFT = 42,
    KEY_RIGHT_SHIFT = 54,
    KEY_SPACE = 57,
    KEY_CAPSLOCK = 58,
    KEY_F1 = 59,
    KEY_F2,
    KEY_F3,
    KEY_F4,
    KEY_F5,
    KEY_F6,
    KEY_F7,
    KEY_F8,
    KEY_F9,
    KEY_F10,
    KEY_KP_ENTER = 96,
    KEY_UP = 103,
    KEY_PAGEUP = 104,
    KEY_LEFT = 105,
    KEY_RIGHT = 106,
    KEY_DOWN = 108,
    KEY_PAGEDOWN = 109,
    KEY_DELETE = 111
};
void on_key(unsigned key, bool down);
