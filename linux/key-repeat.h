#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void key_repeat_load(void);
bool key_repeat_uses_device(void);
void key_repeat_arm(int device,unsigned key,unsigned focus,uint64_t now);
void key_repeat_release(int device,unsigned key);
void key_repeat_detach(int device);
void key_repeat_cancel(void);
bool key_repeat_pending(void);
int key_repeat_owner(void);
unsigned key_repeat_wait(uint64_t now,unsigned wait);
unsigned key_repeat_due(uint64_t now,unsigned focus);
size_t key_repeat_request(const char *request,char *reply,size_t capacity);
void key_repeat_panel_open(void);
void key_repeat_panel_draw(int width,bool focused);
void key_repeat_panel_tap(int x,int y,int width);
void key_repeat_panel_key(unsigned key,bool reverse);
