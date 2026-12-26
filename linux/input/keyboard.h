#pragma once
#include <stdbool.h>
#include <stddef.h>
enum {
  KEYBOARD_HEIGHT = 272,
  KEYBOARD_TOP_INSET = 8,
  KEYBOARD_TOOL_HEIGHT = 28,
  KEYBOARD_BAR_HEIGHT = KEYBOARD_TOP_INSET + KEYBOARD_TOOL_HEIGHT + 2
};
bool keyboard_covers(int x,int y,int width,int height);
int keyboard_content_height_for(int x,int y,int width,int height);
bool keyboard_drag_pointer(int x,int y,bool down,bool start,int width,int height);
void keyboard_drag_cancel(void);
void keyboard_draw(int width,int height,const char *accept);
bool keyboard_tap(int x,int y,int width,int height,void (*input)(char),void (*accept)(void));
void keyboard_reset(void);
void keyboard_hide(void);
bool keyboard_visible(void);
void keyboard_toggle(void);
size_t keyboard_request(const char *action,char *out,size_t size);
