#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { APP_LAUNCHER_FRAME = 0x20 };
enum { SHORTCUT_REQUEST_LIMIT = 2055, SHORTCUT_REPLY_LIMIT = 8192 };
void quick_launch_open(void);
void quick_launch_open_conversations(bool pending);
void quick_launch_open_settings(void);
void quick_launch_open_shortcuts(void);
void quick_launch_open_recents(void);
bool quick_launch_conversations(void);
bool quick_launch_shortcuts(void);
size_t quick_launch_shortcuts_request(const char *request,char *reply,size_t capacity);
unsigned quick_launch_title(void);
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
