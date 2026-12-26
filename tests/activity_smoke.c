#include "../linux/ui/activity.h"
#include "../linux/display/display-timing.h"
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { WIDTH = 48, HEIGHT = 32 };
static uint32_t screen[WIDTH * HEIGHT], frame[WIDTH * HEIGHT];
static const unsigned bg = 0xfcfcfb, accent = 0x0965ce;
static void fill(unsigned value) {
  for (unsigned i = 0; i < WIDTH * HEIGHT; ++i) screen[i] = value;
}
int main(void) {
  /* 毫秒格點可精確長期追蹤整數及分數更新率，逾時只排下一影格。 */
  const unsigned rates[] = {30000,59940,60000,120000,144000};
  for (unsigned i=0; i<sizeof rates/sizeof rates[0]; i++) {
    uint64_t now = 0;
    for (unsigned frame=0; frame<rates[i]; frame++) {
      uint64_t next = display_next_frame(now,rates[i]);
      assert(next > now && next-now <= (1000000+rates[i]-1)/rates[i]);
      now = next;
    }
    assert(now == 1000000);
  }
  assert(display_next_frame(405,60000) == 417);
  assert(display_next_frame(405,120000) == 409);
  fill(bg);
  activity_begin(0,false,120000);
  activity_place(screen, WIDTH, 2, 3, 0, 0, WIDTH, HEIGHT, accent);
  /* 右半部被另一個視窗遮住。 */
  for (int y = 0; y < HEIGHT; ++y)
    for (int x = 12; x < WIDTH; ++x) screen[y * WIDTH + x] = bg;
  activity_finish(screen, WIDTH);
  struct DamageRegions regions = activity_regions();
  assert(regions.count == 1);
  struct Region visible = regions.areas[0];
  assert(visible.w && visible.h && visible.x >= 2 && visible.x + visible.w <= 12);
  assert(visible.y >= 3 && visible.y + visible.h <= 23);
  assert(activity_wait(0, 80) == 9 && !activity_animate(screen, WIDTH, 8));
  int changes = 0;
  for (unsigned t = 9; t <= 1000; ++t) {
    memcpy(frame, screen, sizeof screen);
    if (!activity_animate(screen, WIDTH, t)) continue;
    assert(memcmp(frame, screen, sizeof screen));
    for (int y = 0; y < HEIGHT; ++y)
      for (int x = 0; x < WIDTH; ++x) {
        unsigned p = screen[y * WIDTH + x];
        assert((p >> 24) == 0);
        if (x < 2 || x >= 12 || y < 3 || y >= 23) assert(p == bg);
      }
    ++changes;
  }
  assert(changes == 120);
  assert(activity_animate(screen, WIDTH, 1500));
  assert(activity_wait(1500,80) == 50);
  assert(!activity_animate(screen, WIDTH,1549));
  assert(activity_animate(screen, WIDTH,1550));
  activity_begin(1020,false,60000);
  activity_place(screen, WIDTH, -6, -4, 0, 0, WIDTH, HEIGHT, accent);
  fill(bg);
  activity_finish(screen, WIDTH);
  assert(activity_wait(5000, 80) == 80 && !activity_animate(screen, WIDTH, 5000));
  assert(!activity_regions().count);
  activity_begin(6000,false,60000);
  activity_place(screen, WIDTH, 2, 2, 0, 0, WIDTH, HEIGHT, accent);
  activity_place(screen, WIDTH, 25, 2, 24, 0, WIDTH, HEIGHT, accent);
  activity_finish(screen, WIDTH);
  memcpy(frame, screen, sizeof screen);
  assert(activity_wait(6000,80) == 17);
  assert(activity_animate(screen, WIDTH, 6100));
  regions = activity_regions();
  assert(regions.count == 1);
  visible = regions.areas[0];
  assert(visible.x < 12 && visible.x + visible.w > 25);
  assert(memcmp(frame + 4 * WIDTH, screen + 4 * WIDTH, 22 * sizeof *screen));
  assert(memcmp(frame + 4 * WIDTH + 24, screen + 4 * WIDTH + 24, 23 * sizeof *screen));
  activity_begin(7000,false,60000);
  activity_finish(screen, WIDTH);
  assert(!activity_animate(screen, WIDTH, 9999) && activity_wait(9999, 80) == 80);
  fill(bg);
  activity_begin(8100,true,60000);
  activity_place(screen, WIDTH, 2, 2, 0, 0, WIDTH, HEIGHT, accent);
  activity_finish(screen, WIDTH);
  assert(activity_regions().count == 1 && screen[4 * WIDTH + 12] != bg);
  memcpy(frame, screen, sizeof screen);
  assert(!activity_animate(screen, WIDTH, 10000) && activity_wait(10000, 80) == 80);
  fill(bg);
  activity_begin(9370,true,60000);
  activity_place(screen, WIDTH, 2, 2, 0, 0, WIDTH, HEIGHT, accent);
  activity_finish(screen, WIDTH);
  assert(!memcmp(frame, screen, sizeof screen));
  puts("共用等待動畫通過 120 Hz、分數更新率、剪裁、遮蔽及停止排程測試。");
}
