#pragma once
#include <stdbool.h>
#include <stddef.h>

void monitor_open(void);
void monitor_close(void);
void monitor_poll(void);
bool monitor_local_snapshot(char *output, size_t capacity);
void monitor_draw(int w, int h);
bool monitor_tap(int x, int y, int w, int h);
bool monitor_editing(void);
bool monitor_next(void);
void monitor_character(char ch);
const char *monitor_caption(void);
