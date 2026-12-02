#pragma once
#include <stdbool.h>

void process_view_reset(void);
void process_view_begin(void);
bool process_view_append(char *record);
void process_view_end(void);
void process_view_draw(int x, int right, int h, bool waiting, const char *error);
void process_view_tap(int x, int y, int left, int right, int h);
