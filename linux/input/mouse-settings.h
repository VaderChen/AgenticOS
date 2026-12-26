#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct MouseMotion {
  unsigned revision;
  int x_remainder, y_remainder;
};

void mouse_settings_load(void);
void mouse_scale_motion(struct MouseMotion *motion,int64_t raw_x,int64_t raw_y,
                        int width,int height,int *dx,int *dy);
int mouse_wheel_direction(int steps);
size_t mouse_settings_request(const char *request,char *reply,size_t capacity);
void mouse_settings_panel_open(void);
void mouse_settings_panel_draw(int width,bool focused);
void mouse_settings_panel_tap(int x,int y,int width);
void mouse_settings_panel_key(unsigned key,bool reverse);
