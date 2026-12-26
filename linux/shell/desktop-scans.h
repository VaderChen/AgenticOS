#pragma once
#include <stdbool.h>

/* evdev 的 F13 至 F24 位於一般鍵盤區以外，中間的多媒體鍵不在遠端鍵盤範圍內。 */
enum { DESKTOP_F13 = 183, DESKTOP_F24 = 194, DESKTOP_SCAN_COUNT = DESKTOP_F24 + 1 };
static inline bool desktop_scan_supported(unsigned code) {
  return (code > 0 && code < 128) || (code >= DESKTOP_F13 && code <= DESKTOP_F24);
}
