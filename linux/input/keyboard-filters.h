#pragma once
#include <stdbool.h>
#include <stddef.h>

enum KeyboardFilter { KEY_FILTER_SLOW, KEY_FILTER_BOUNCE, KEY_FILTER_COUNT };

void keyboard_filters_load(void);
unsigned keyboard_filter_delay(enum KeyboardFilter filter);
size_t keyboard_filter_request(const char *request,char *reply,size_t capacity);
void keyboard_filter_panel_open(enum KeyboardFilter filter);
void keyboard_filter_panel_draw(enum KeyboardFilter filter,int width,bool focused);
void keyboard_filter_panel_tap(enum KeyboardFilter filter,int x,int y,int width);
void keyboard_filter_panel_key(enum KeyboardFilter filter,unsigned key,bool reverse);
