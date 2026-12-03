/* 核對每一個反鋸齒取樣，包含四角鏡射、純色內部與被裁切的圖形。 */
#undef NDEBUG
#include "../linux/windows.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { W = 167, H = 149, COLOR = 0x16a1cd };
static uint64_t masks[H][W];
static void paint(int x, int y, uint64_t mask) {
  if ((unsigned)x >= W || (unsigned)y >= H) return;
  assert(!(masks[y][x] & mask));
  masks[y][x] |= mask;
}
void rect(int x, int y, int w, int h, uint32_t color) {
  assert(color == COLOR);
  for (int j = 0; j < h; ++j)
    for (int i = 0; i < w; ++i) paint(x + i, y + j, UINT64_MAX);
}
void linux_coverage(int x, int y, unsigned color, uint64_t samples) {
  assert(color == COLOR);
  paint(x, y, samples);
}

static uint64_t expected(int x, int y, int w, int h, int r) {
  if (x < 0 || y < 0 || x >= w || y >= h) return 0;
  if (r < 1 || r > w / 2 || r > h / 2) return UINT64_MAX;
  if ((x >= r && x < w - r) || (y >= r && y < h - r)) return UINT64_MAX;
  int cx = 16 * (x < r ? r : w - r), cy = 16 * (y < r ? r : h - r);
  uint64_t mask = 0;
  for (int j = 0; j < 8; ++j)
    for (int i = 0; i < 8; ++i) {
      int dx = 16 * x + 2 * i + 1 - cx, dy = 16 * y + 2 * j + 1 - cy;
      if (dx * dx + dy * dy <= r * r * 256) mask |= UINT64_C(1) << (j * 8 + i);
    }
  return mask;
}
static void check(int left, int top, int w, int h, int r) {
  memset(masks, 0, sizeof masks);
  rounded(left, top, w, h, r, COLOR);
  for (int y = 0; y < H; ++y)
    for (int x = 0; x < W; ++x)
      assert(masks[y][x] == expected(x - left, y - top, w, h, r));
}

int main(void) {
  for (int r = 1; r <= 93; ++r) {
    check(3, 2, 2 * r, 2 * r, r);
    check(7, 9, 2 * r + 13, 2 * r + 7, r);
  }
  check(-51, -53, 193, 179, 83);
  check(65, 63, 198, 205, 93);
  check(4, 19, 31, 3, 3);
  check(-3, 0, 0, 11, 0);
  check(15, 16, 25, 10, -1);
  puts("裁切、退回矩形與 1 至 93 像素半徑的取樣逐位元一致。");
}
