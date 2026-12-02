#pragma once
#include <stdbool.h>
bool install_view_active(void);
void install_view_poll(void);
void install_view_draw(int w, int h);
void install_view_tap(int x, int y, int w, int h);
bool install_view_key(unsigned key, bool down);
