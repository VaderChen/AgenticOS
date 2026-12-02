#pragma once
#include <stdbool.h>
void browser_open(void),browser_close(void),browser_poll(void),browser_draw(int w,int h);
bool browser_tap(int x,int y,int w,int h),browser_key(unsigned key,bool down);
void browser_enter(void);
int browser_update_fd(void);
