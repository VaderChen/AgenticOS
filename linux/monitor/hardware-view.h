#pragma once
#include <stdbool.h>
#include <stdint.h>

void hardware_open(void);
void hardware_close(void);
void hardware_poll(void);
int hardware_query_fd(void);
int hardware_event_fd(bool exposed,uint64_t now);
unsigned hardware_event_wait(uint64_t now,unsigned limit);
void hardware_event_poll(uint64_t now,short events);
void hardware_draw(int width, int height);
void hardware_tap(int x, int y, int width, int height);
void hardware_find(void);
void hardware_accept_search(void);
char *hardware_search_editor(void);
bool hardware_focus_input(int x,int y,int width);
void hardware_scroll(int x, int y, int width, int height, int lines);
void hardware_scroll_hover(int x, int y, int width, int height);
bool hardware_scroll_motion(int y, bool down, bool focused, int width, int height);
void hardware_scroll_tick(uint64_t now);
bool hardware_key(unsigned key, bool down);
