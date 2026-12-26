#include "activity.h"
#include "../display/display-timing.h"
#include "../shell/windows.h"
#include <math.h>
#include <stddef.h>

/* 每個可見視窗及桌面最多各一個等待圖示。紀錄背景，動畫只更新圓環佔用的像素。 */
enum { AREA = ACTIVITY_SIZE * ACTIVITY_SIZE, FIRST_TAG = 0x80 };
_Static_assert(FIRST_TAG + WIN_COUNT < 0xcf, "保留插入游標、圖層與光球的像素代碼");
struct Indicator {
  int x, y;
  uint32_t tint, background[AREA];
};
static struct Indicator tiles[WIN_COUNT + 1];
static struct { uint8_t angle, coverage; } ring[AREA];
static unsigned count, phase, refresh_millihertz;
static struct DamageRegions visible;
static uint64_t frame_time, deadline;
static uint64_t visible_since;
static bool initialized, reduced_motion;

static void prepare_ring(void) {
  for (int i = 0; i < AREA; ++i) {
    float x = i % ACTIVITY_SIZE + .5f - ACTIVITY_SIZE / 2;
    float y = i / ACTIVITY_SIZE + .5f - ACTIVITY_SIZE / 2;
    float cover = 1.7f - fabsf(sqrtf(x*x + y*y) - 7.7f);
    ring[i].coverage = (uint8_t)(255 * fmaxf(0, fminf(1, cover)) + .5f);
    ring[i].angle = (uint8_t)(int)(atan2f(x, -y) * 40.7436654f + 256.5f);
  }
  initialized = true;
}

static unsigned angle_at(uint64_t now) { return (unsigned)(now % ACTIVITY_PERIOD) * 256 / ACTIVITY_PERIOD; }
static uint32_t sample(const struct Indicator *tile, int i) {
  unsigned trail = (phase - ring[i].angle) & 255;
  unsigned strength = 34 + (trail < 208 ? (208 - trail) * 221 / 208 : 0);
  unsigned alpha = (strength * ring[i].coverage + 127) / 255;
  unsigned bg = tile->background[i], rgb = 0;
  for (unsigned shift = 0; shift < 24; shift += 8) {
    unsigned a = (bg >> shift) & 255, b = (tile->tint >> shift) & 255;
    rgb |= ((a * (255-alpha) + b * alpha + 127) / 255) << shift;
  }
  return rgb;
}

void activity_begin(uint64_t now, bool reduce_motion, unsigned millihertz) {
  count = 0;
  visible.count = 0;
  frame_time = now;
  refresh_millihertz = millihertz;
  reduced_motion = reduce_motion;
  phase = reduce_motion ? 0 : angle_at(now);
  deadline = 0;
}
void activity_place(uint32_t *pixels, int stride, int x, int y, int left, int top,
                    int right, int bottom, uint32_t tint) {
  if (count >= sizeof tiles / sizeof tiles[0] || x >= right || y >= bottom ||
      x + ACTIVITY_SIZE <= left || y + ACTIVITY_SIZE <= top) return;
  if (!initialized) prepare_ring();
  struct Indicator *tile = &tiles[count];
  uint32_t tag = (uint32_t)(FIRST_TAG + count++) << 24;
  tile->x = x; tile->y = y; tile->tint = tint;
  for (int i = 0; i < AREA; ++i) {
    int px = x + i % ACTIVITY_SIZE, py = y + i / ACTIVITY_SIZE;
    tile->background[i] = UINT32_MAX;
    if (!ring[i].coverage || px < left || px >= right || py < top || py >= bottom) continue;
    uint32_t *p = pixels + (size_t)py * stride + px;
    tile->background[i] = *p & 0xffffff;
    *p = tag | sample(tile, i);
  }
}
void activity_finish(uint32_t *pixels, int stride) {
  visible.count = 0;
  for (unsigned n = 0; n < count; ++n) {
    struct Indicator *tile = &tiles[n];
    unsigned left = UINT32_MAX, top = UINT32_MAX, right = 0, bottom = 0;
    for (int i = 0; i < AREA; ++i) {
      if (tile->background[i] == UINT32_MAX) continue;
      unsigned x = (unsigned)(tile->x + i % ACTIVITY_SIZE);
      unsigned y = (unsigned)(tile->y + i / ACTIVITY_SIZE);
      uint32_t *p = pixels + (size_t)y * stride + x;
      if ((*p >> 24) == FIRST_TAG + n) {
        *p &= 0xffffff;
        if (x < left) left = x;
        if (y < top) top = y;
        if (x >= right) right = x + 1;
        if (y >= bottom) bottom = y + 1;
      } else tile->background[i] = UINT32_MAX;  /* 後畫的視窗、選單或鍵盤已覆蓋此處。 */
    }
    if (right) graphics_add_region(&visible, (struct Region){left, top, right-left, bottom-top});
  }
  if (visible.count && !reduced_motion) {
    if (!visible_since || frame_time < visible_since) visible_since = frame_time;
    deadline = display_next_frame(frame_time,refresh_millihertz);
  } else {
    visible_since = 0;
  }
}
struct DamageRegions activity_regions(void) { return visible; }
bool activity_animate(uint32_t *pixels, int stride, uint64_t now) {
  if (!deadline || now < deadline) return false;
  phase = angle_at(now);
  for (unsigned n = 0; n < count; ++n) {
    struct Indicator *tile = &tiles[n];
    for (int i = 0; i < AREA; ++i) {
      if (tile->background[i] == UINT32_MAX) continue;
      pixels[(size_t)(tile->y + i / ACTIVITY_SIZE) * stride + tile->x + i % ACTIVITY_SIZE] = sample(tile, i);
    }
  }
  // 只有小圓環在動時，長時間等待不必讓整張桌面每次垂直同步都重做合成。
  // 角度仍取自單調時鐘。輸入、應用畫格與其他動畫有各自的更新時機。
  unsigned rate = refresh_millihertz;
  if (now - visible_since >= 1500 && rate > 20000)
    rate /= (rate + 19999) / 20000;
  deadline = display_next_frame(now,rate);
  return true;
}
unsigned activity_wait(uint64_t now, unsigned maximum) {
  if (!deadline) return maximum;
  if (now >= deadline) return 0;
  uint64_t remaining = deadline - now;
  return remaining < maximum ? (unsigned)remaining : maximum;
}
void activity_visit_pixels(void (*visit)(unsigned, unsigned, void *), void *data) {
  for (unsigned n = 0; n < count; ++n) {
    const struct Indicator *tile = &tiles[n];
    for (int i = 0; i < AREA; ++i)
      if (tile->background[i] != UINT32_MAX)
        visit(tile->x + i % ACTIVITY_SIZE, tile->y + i / ACTIVITY_SIZE, data);
  }
}
