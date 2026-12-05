#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { APP_LAUNCHER_FRAME = 0x20 };
void quick_launch_open(void);
void quick_launch_open_conversations(void);
bool quick_launch_conversations(void);
void quick_launch_close(void);
char *quick_launch_editor(void);
bool quick_launch_input_hit(int x,int y,int w);
void quick_launch_draw(int w,int h);
void quick_launch_tap(int x,int y,int w,int h);
bool quick_launch_key(unsigned key,bool down,bool shift,int h);
void quick_launch_scroll(int lines,int h);
bool quick_launch_motion(int y,bool down,int w,int h);
void quick_launch_hover(int x,int y,int w,int h);
void quick_launch_tick(uint64_t now);
void quick_launch_frame(const char *text);
