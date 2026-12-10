#pragma once
#include <stdbool.h>
#include <stdint.h>
bool ota_view_from_media(void);
void ota_view_poll(uint64_t now);
void ota_view_open(void);
void ota_view_draw(int w, int h);
void ota_view_tap(int x, int y, int w, int h);
bool ota_view_key(unsigned key, bool down, int w, int h);
void ota_view_scroll(int x, int y, int w, int h, int lines);
void ota_view_hover(int x, int y, int w, int h);
bool ota_view_motion(int y, int w, int h, bool down);
