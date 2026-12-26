#pragma once
#include <stdbool.h>
#include <stdint.h>

void power_profile_open(void);
void power_profile_close(void);
void power_profile_draw(int w,int h);
void power_profile_tap(int x,int y,int w,int h);
bool power_profile_key(unsigned key,bool down,bool shift,int h);
void power_profile_scroll(int x,int y,int lines,int w,int h);
bool power_profile_motion(int y,bool down,int w,int h);
void power_profile_hover(int x,int y,int w,int h);
int power_profile_fd(void);
bool power_profile_pending(void);
void power_profile_poll(uint64_t now,short events);
