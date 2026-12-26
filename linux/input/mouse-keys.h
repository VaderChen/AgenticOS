#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void mouse_keys_load(void);
bool mouse_keys_enabled(void);
void mouse_keys_toggle(void);
void mouse_keys_cancel(void);
void mouse_keys_detach(int device);
bool mouse_keys_dragging(void);
bool mouse_keys_press(int device,unsigned key,uint64_t now);
void mouse_keys_release(int device,unsigned key);
void mouse_keys_tick(uint64_t now,bool available);
unsigned mouse_keys_wait(uint64_t now,unsigned wait);
size_t mouse_keys_request(const char *request,char *reply,size_t capacity);
void mouse_keys_panel_open(void);
void mouse_keys_panel_draw(int width,bool focused);
void mouse_keys_panel_tap(int x,int y,int width);
void mouse_keys_panel_key(unsigned key,bool reverse);
