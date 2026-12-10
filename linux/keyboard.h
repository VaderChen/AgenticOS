#pragma once
#include <stdbool.h>
enum { KEYBOARD_HEIGHT = 228, KEYBOARD_BAR_HEIGHT = 32 };
void keyboard_draw(int width,int height,const char *accept);
bool keyboard_tap(int x,int y,int width,int height,void (*input)(char),void (*accept)(void));
void keyboard_reset(void);
void keyboard_hide(void);
bool keyboard_visible(void);
void keyboard_toggle(void);
