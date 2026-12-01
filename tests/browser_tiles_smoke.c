#include "../linux/browser/tiles.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static const uint8_t *cursor;
static size_t left;
static bool pull(void *out, size_t n) {
  if (n > left)
    return false;
  memcpy(out, cursor, n);
  cursor += n;
  left -= n;
  return true;
}
int main(void) {
  /* 四個邊緣格涵蓋背景沿用、雙色、獨立色彩與原始像素。 */
  const uint8_t data[] = {14, 3, 2,  1, 0, 12, 11, 10, 0, 1, 0x12, 0x12, 0,
                          24, 1, 99, 0, 0, 0,  0,  0,  1, 8, 0,    0,    0};
  uint32_t frame[17 * 17] = {0};
  cursor = data;
  left = sizeof data;
  assert(rfb_rectangle(5, frame, 17, 17, pull) && !left);
  assert(frame[0] == 0x010203 && frame[16] == 0x010203 &&
         frame[2 * 17 + 1] == 0x0a0b0c && frame[4 * 17 + 2] == 0x0a0b0c);
  assert(frame[16 * 17] == 99 && frame[16 * 17 + 16] == 8);
  const uint8_t damaged[] = {26, 0, 0, 0, 0, 1, 1, 2, 3, 0, 0xff, 0xff};
  cursor = damaged;
  left = sizeof damaged;
  assert(!rfb_rectangle(5, frame, 16, 16, pull));
  uint8_t blank[(960 / 16) * ((520 + 15) / 16) + 4] = {2};
  cursor = blank;
  left = sizeof blank;
  static uint32_t screen[960 * 520];
  assert(rfb_rectangle(5, screen, 960, 520, pull) && !left);
  printf("960×520 單色畫格，原始 %zu B，Hextile %zu B\n", sizeof screen,
         sizeof blank);
  return 0;
}
