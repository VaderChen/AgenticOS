#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { CURSOR_HEIGHT = 16, CURSOR_WIDTH = CURSOR_HEIGHT / 2 };

struct DesktopCursor {
  unsigned x, y;
  uint32_t outline, fill;
};

enum CursorOutput { CURSOR_SOFTWARE, CURSOR_PREPARED, CURSOR_HARDWARE, CURSOR_FAILED };

static inline bool desktop_cursor_covers(unsigned x,unsigned y) {
  return y < CURSOR_HEIGHT && x <= y / 2;
}

static inline bool desktop_cursor_outline(unsigned x,unsigned y) {
  return !x || x == y / 2;
}
