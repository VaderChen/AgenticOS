#pragma once
#include "graphics/client.h"

enum DisplayFrame { DISPLAY_NO_FRAME, DISPLAY_SOFTWARE_FRAME, DISPLAY_VULKAN_FRAME };
struct DisplayInfo {
  unsigned width, height, output_width, output_height, bits, rotation;
  enum GraphicsState state;
  enum GraphicsDeviceKind kind;
  enum DisplayFrame last_frame;
  bool awake;
  const char *device;
  char output[17];
};

struct DisplayInfo linux_display_info(void);
size_t display_info_line(char *out,size_t capacity);
void display_info_draw(int w,int y);
