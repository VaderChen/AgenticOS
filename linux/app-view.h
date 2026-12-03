#pragma once
#include <stdbool.h>
void app_view_message(char kind, const char *text);
void app_view_close(void);
void app_view_poll(void);
const char *app_view_title(void);
bool app_view_prepare_web(int w, int h);
void app_view_draw(int w, int h);
void app_view_tap(int x, int y, int w, int h);
bool app_view_key(unsigned code, bool down);
void linux_image_blit(int x, int y, int w, int h, const unsigned *pixels,
                      unsigned stride, bool rgba);
