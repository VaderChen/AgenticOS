#pragma once
#include <stdbool.h>
#include <stdint.h>

bool tool_catalog_active(void);
void tool_catalog_open(void);
void tool_catalog_close(void);
char *tool_catalog_editor(void);
bool tool_catalog_find(void);
bool tool_catalog_input_hit(int x,int y,int w);
void tool_catalog_end_search(void);
bool tool_catalog_copy(bool down);
bool tool_catalog_frame(const char *text);
void tool_catalog_draw(int w,int h);
void tool_catalog_tap(int x,int y,int w,int h);
bool tool_catalog_key(unsigned key,bool down,int w,int h);
void tool_catalog_scroll(int lines,int w,int h);
bool tool_catalog_motion(int y,bool down,int w,int h);
void tool_catalog_hover(int x,int y,int w,int h);
void tool_catalog_tick(uint64_t now);
