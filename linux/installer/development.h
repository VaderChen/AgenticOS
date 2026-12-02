#pragma once
#include <stdbool.h>
void development_open(void);
void development_poll(void);
void development_draw(int w, int h);
void development_tap(int x, int y, int w, int h);
bool development_key(unsigned key, bool down);
