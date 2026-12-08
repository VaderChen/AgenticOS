#pragma once
#include <stdbool.h>
#include <stddef.h>

void display_motion_load(void);
bool display_motion_reduced(void);
size_t display_motion_request(const char *request,char *reply,size_t capacity);
void display_motion_panel_open(void);
void display_motion_panel_draw(int width);
bool display_motion_panel_tap(int x,int y,int width);
bool display_motion_panel_key(unsigned key,bool reverse);
