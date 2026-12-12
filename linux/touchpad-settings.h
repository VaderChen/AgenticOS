#pragma once
#include <stdbool.h>
#include <stddef.h>

void touchpad_settings_load(void);
unsigned touchpad_preferences(void);
void touchpad_settings_devices(unsigned count,unsigned swipe_count);
size_t touchpad_settings_request(const char *request,char *reply,size_t capacity);
void touchpad_settings_panel_open(void);
void touchpad_settings_panel_draw(int width,bool focused);
void touchpad_settings_panel_tap(int x,int y,int width);
void touchpad_settings_panel_key(unsigned key,bool reverse);
