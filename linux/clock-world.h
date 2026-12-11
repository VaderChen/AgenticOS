#pragma once
#include <stdbool.h>

void clock_world_tick(bool visible);
void clock_world_poll(short events);
int clock_world_fd(void);
bool clock_world_pending(void);
void clock_world_leave(void);
char *clock_world_editor(void);
void clock_world_draw(int w, int h);
void clock_world_tap(int x, int y, int w, int h);
bool clock_world_key(unsigned key, bool down, bool reverse, int h);
void clock_world_scroll(int lines, int h);
void clock_world_hover(int x, int y, int w, int h);
bool clock_world_motion(int y, bool down, int w, int h);

const char *clock_world_widget_row(unsigned index,const char **time);
