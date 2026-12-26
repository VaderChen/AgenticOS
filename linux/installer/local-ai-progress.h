#pragma once
#include "../ui/controls.h"
#include "../ui/surface.h"
#include "strings.h"
#include <stdio.h>
#include <string.h>

static inline bool local_ai_progress_parse(const char *value, unsigned *phase,
                                           int *percent) {
  static const struct {
    const char *code;
    unsigned label;
  } stages[] = {
      {"image-engine", T_image_install_engine}, {"image-device", T_image_install_device},
      {"prepare", T_local_ai_prepare}, {"packages-cpu", T_local_ai_packages},
      {"packages-nvidia", T_local_ai_nvidia}, {"model", T_local_ai_model},
      {"reuse", T_local_ai_reuse}, {"inspect", T_local_ai_inspect},
      {"verify", T_local_ai_verify}, {"service", T_local_ai_service},
      {"ready", T_local_ai_ready}, {"failed", T_local_ai_failed},
      {"disk", T_local_ai_disk},
  };
  char code[24], extra;
  int n;
  if (sscanf(value, "%23s %3d %c", code, &n, &extra) != 2 || n < -1 || n > 100)
    return false;
  for (size_t i = 0; i < sizeof stages / sizeof stages[0]; ++i) {
    if (strcmp(code, stages[i].code))
      continue;
    *phase = stages[i].label;
    *percent = n;
    return true;
  }
  return false;
}

static inline void local_ai_progress_draw(int x, int y, int width,
                                          unsigned phase, int percent) {
  if (!phase || width < 40)
    return;
  if (percent < 0) {
    linux_activity(x,y+2,ACCENT);
    wrap(x+30,y,x+width,tr(phase),y,y+60,INK);
    return;
  }
  wrap(x,y,x+width,tr(phase),y,y+48,INK);
  rounded(x,y+52,width,8,4,LINE);
  int fill = width * percent / 100;
  if (fill)
    rounded(x, y + 52, fill, 8, fill < 8 ? fill / 2 : 4, ACCENT);
  char number[8];
  snprintf(number, sizeof number, "%d%%", percent);
  label(x, y + 68, number, DIM, 1, x + width);
}
