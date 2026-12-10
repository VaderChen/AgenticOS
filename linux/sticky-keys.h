#pragma once
#include <stdbool.h>
#include <stddef.h>

void sticky_keys_load(void);
bool sticky_keys_enabled(void);
bool sticky_keys_shift(void);
size_t sticky_keys_request(const char *request,char *reply,size_t capacity);
void sticky_keys_panel_open(void);
void sticky_keys_panel_draw(int width,bool focused);
void sticky_keys_panel_tap(int x,int y,int width);
void sticky_keys_panel_key(unsigned key);
