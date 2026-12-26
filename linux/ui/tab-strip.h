#pragma once
#include "controls.h"

struct TabStrip {
  int left, first, shown, width;
  struct ControlRect add, back, forward;
};

static inline struct TabStrip tab_strip_layout(int w, int left, int count, int active, int *start) {
  int right = w-12;
  struct TabStrip strip = {.left=left,.add={right-34,3,34,30}};
  int space = strip.add.x-left-6;
  if (count*96 > space) {
    strip.back = (struct ControlRect){left,3,26,30};
    strip.forward = (struct ControlRect){strip.add.x-32,3,26,30};
    strip.left += 30;
    space -= 62;
  }
  int shown = space/96;
  if (shown < 1) shown = 1;
  strip.shown = shown < count ? shown : count;
  if (!strip.shown) return strip;
  int limit = count-strip.shown;
  if (*start > limit) *start = limit;
  if (active < *start) *start = active;
  if (active >= *start+strip.shown) *start = active-strip.shown+1;
  strip.first = *start;
  strip.width = space/strip.shown;
  if (strip.width > 172) strip.width = 172;
  return strip;
}

static inline struct ControlRect tab_rect(struct TabStrip strip, int slot) {
  return (struct ControlRect){strip.left+slot*strip.width,3,strip.width-4,30};
}

static inline void tab_icon(struct ControlRect r, enum Icon icon) {
  control_row(r.x,r.y,r.w,r.h,false);
  linux_icon(icon,r.x+(r.w-18)/2,r.y+6,18,INK,0);
}
