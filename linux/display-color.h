#pragma once
#include "graphics/protocol.h"
#include <stdbool.h>
#include <stddef.h>

void display_color_load(void);
enum DisplayColorFilter display_color_mode(void);
bool display_color_toggle(void);
size_t display_color_request(const char *request,char *reply,size_t capacity);
void display_color_panel_open(void);
void display_color_panel_draw(int width);
bool display_color_panel_tap(int x,int y,int width);
bool display_color_panel_key(unsigned key,bool reverse);
