#pragma once
#include <stdbool.h>

void hardware_open(void);
void hardware_close(void);
void hardware_poll(void);
void hardware_draw(int width, int height);
void hardware_tap(int x, int y, int width, int height);
bool hardware_key(unsigned key, bool down);
