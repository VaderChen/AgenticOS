#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { MEMORY_PANEL_FRAME = 0x0c };
void memory_view_open(void);
void memory_view_close(void);
void memory_view_reset(void);
void memory_view_changed(void);
void memory_view_frame(const char *text);
void memory_view_tick(uint64_t now);
void memory_view_draw(int w,int h);
void memory_view_tap(int x,int y,int w,int h);
void memory_view_scroll(int lines,int w,int h);
void memory_view_hover(int x,int y,int w,int h);
bool memory_view_motion(int y,bool down,int w,int h);
bool memory_view_key(unsigned key,bool down,bool reverse,bool shortcut,int w,int h);
bool memory_view_focus_input(int x,int y,int w,int h);
bool memory_view_search_accept(void);
char *memory_view_editor(void);
