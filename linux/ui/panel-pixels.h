#pragma once
#include "../../kernel/boot-splash.h"
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static inline bool panel_pixels_readable(const struct BootPanel *panel) {
  if (!panel->pixels || !panel->width || !panel->height || panel->bytes < 2 || panel->bytes > 4 ||
      panel->stride < (size_t)panel->width*panel->bytes) return false;
  const struct BootChannel channels[] = {panel->red,panel->green,panel->blue};
  for (unsigned i = 0; i < sizeof channels/sizeof *channels; ++i) {
    const struct BootChannel channel = channels[i];
    if (!channel.bits || channel.bits > 16 || channel.offset > panel->bytes*8-channel.bits)
      return false;
  }
  return true;
}

static inline uint8_t panel_color_channel(uint32_t pixel,struct BootChannel channel) {
  uint32_t mask = (1u << channel.bits)-1;
  return (uint8_t)((((pixel >> channel.offset) & mask)*255u + mask/2)/mask);
}

/* 呼叫端先驗證面板格式及座標。 */
static inline uint32_t panel_pixel_rgb(const struct BootPanel *panel,const uint8_t *address) {
  uint32_t native = 0;
  memcpy(&native,address,panel->bytes);
  return ((uint32_t)panel_color_channel(native,panel->red)<<16) |
         ((uint32_t)panel_color_channel(native,panel->green)<<8) |
         panel_color_channel(native,panel->blue);
}
