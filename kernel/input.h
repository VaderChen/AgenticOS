#pragma once
#include <stdbool.h>
/* 實體鍵採 Linux input-event-codes 的編號，與目前鍵盤配置及 CPU 無關。 */
enum {
    KEY_ESCAPE = 1,
    KEY_1 = 2,
    KEY_2 = 3,
    KEY_3 = 4,
    KEY_4 = 5,
    KEY_5 = 6,
    KEY_6 = 7,
    KEY_7 = 8,
    KEY_8 = 9,
    KEY_9 = 10,
    KEY_0 = 11,
    KEY_MINUS = 12,
    KEY_EQUAL = 13,
    KEY_BACKSPACE = 14,
    KEY_TAB = 15,
    KEY_W = 17,
    KEY_E = 18,
    KEY_R = 19,
    KEY_T = 20,
    KEY_Y = 21,
    KEY_U = 22,
    KEY_I = 23,
    KEY_O = 24,
    KEY_P = 25,
    KEY_LEFTBRACE = 26,
    KEY_RIGHTBRACE = 27,
    KEY_ENTER = 28,
    KEY_LEFT_CTRL = 29,
    KEY_A = 30,
    KEY_S = 31,
    KEY_D = 32,
    KEY_F = 33,
    KEY_G = 34,
    KEY_H = 35,
    KEY_J = 36,
    KEY_K = 37,
    KEY_L = 38,
    KEY_LEFT_SHIFT = 42,
    KEY_Z = 44,
    KEY_CUT = 45,
    KEY_COPY = 46,
    KEY_PASTE = 47,
    KEY_B = 48,
    KEY_N = 49,
    KEY_M = 50,
    KEY_PERIOD = 52,
    KEY_SLASH = 53,
    KEY_RIGHT_SHIFT = 54,
    KEY_KP_MULTIPLY = 55,
    KEY_LEFT_ALT = 56,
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
    KEY_NUM_LOCK = 69,
    KEY_KP_7 = 71,
    KEY_KP_8 = 72,
    KEY_KP_9 = 73,
    KEY_KP_MINUS = 74,
    KEY_KP_4 = 75,
    KEY_KP_5 = 76,
    KEY_KP_6 = 77,
    KEY_KP_PLUS = 78,
    KEY_KP_1 = 79,
    KEY_KP_2 = 80,
    KEY_KP_3 = 81,
    KEY_KP_0 = 82,
    KEY_KP_DECIMAL = 83,
    KEY_F11 = 87,
    KEY_F12 = 88,
    KEY_KP_ENTER = 96,
    KEY_RIGHT_CTRL = 97,
    KEY_KP_DIVIDE = 98,
    KEY_PRINT_SCREEN = 99,
    KEY_RIGHT_ALT = 100,
    KEY_HOME = 102,
    KEY_UP = 103,
    KEY_PAGEUP = 104,
    KEY_LEFT = 105,
    KEY_RIGHT = 106,
    KEY_END = 107,
    KEY_DOWN = 108,
    KEY_PAGEDOWN = 109,
    KEY_INSERT = 110,
    KEY_DELETE = 111,
    KEY_KP_EQUAL = 117,
    KEY_KP_COMMA = 121,
    KEY_LEFT_SUPER = 125,
    KEY_RIGHT_SUPER = 126
};
static inline char keypad_character(unsigned key) {
    if (key >= KEY_KP_7 && key <= KEY_KP_DECIMAL)
        return "789-456+1230."[key - KEY_KP_7];
    switch (key) {
    case KEY_KP_MULTIPLY: return '*';
    case KEY_KP_DIVIDE: return '/';
    case KEY_KP_EQUAL: return '=';
    case KEY_KP_COMMA: return ',';
    default: return 0;
    }
}
static inline unsigned keypad_navigation(unsigned key) {
    static const unsigned navigation[] = {
        KEY_HOME, KEY_UP, KEY_PAGEUP, KEY_KP_MINUS, KEY_LEFT, 0, KEY_RIGHT,
        KEY_KP_PLUS, KEY_END, KEY_DOWN, KEY_PAGEDOWN, KEY_INSERT, KEY_DELETE
    };
    return key >= KEY_KP_7 && key <= KEY_KP_DECIMAL ? navigation[key - KEY_KP_7] : key;
}
void on_key(unsigned key, bool down);
