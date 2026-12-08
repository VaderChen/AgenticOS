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

uint32_t display_output_colors(void);
void night_light_load(void);
bool night_light_enabled(void);
void night_light_panel_open(void);
void night_light_panel_draw(int width,bool focused);
bool night_light_panel_tap(int x,int y,int width);
bool night_light_panel_key(unsigned key,bool reverse);
bool night_light_panel_motion(int x,int width,bool down,bool focused);
