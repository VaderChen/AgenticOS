#pragma once
#include <stdbool.h>
void browser_open(void),browser_close(void),browser_poll(void),browser_draw(int w,int h);
bool browser_tap(int x,int y,int w,int h),browser_key(unsigned key,bool down);
void browser_enter(void);
void browser_screen_changed(bool awake);
int browser_update_fd(void);
