/* 以正式繪圖工作程序比對磨砂像素與共享記憶體傳輸量。 */
#define _POSIX_C_SOURCE 200809L
#undef NDEBUG
#include "graphics_start_fixture.h"
#include "../linux/graphics/damage.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>

enum { W = 641, H = 37, STEP = GFX_THEME_SAMPLE_STEP,
       COLS = (W+STEP-1)/STEP+3, ROWS = (H+STEP-1)/STEP+3,
       BIG_W = 900, BIG_H = 180, BIG_COLS = (BIG_W+STEP-1)/STEP+3,
       BIG_ROWS = (BIG_H+STEP-1)/STEP+3, TINT = 0x618096, OPACITY = 150 };
static uint32_t samples[COLS*ROWS], expected[2][W*H], big_samples[BIG_COLS*BIG_ROWS];
static uint32_t snapshot[BIG_W*BIG_H];

static const uint32_t *render(struct Region area, unsigned tint, uint8_t opacity, bool refract) {
  const uint32_t *pixels = graphics_theme_glass(samples,COLS,ROWS,area,tint,opacity,refract);
  assert(pixels);
  return pixels;
}

static void check_stationary_panels(void) {
  const struct Region areas[] = {{17,29,W,H},{29,104,W,H}};
  struct GraphicsTransfer before = graphics_transfer_totals();
  for (unsigned frame = 0; frame < 120; ++frame) {
    for (unsigned pane = 0; pane < 2; ++pane) {
      const uint32_t *pixels = render(areas[pane],TINT,OPACITY,true);
      if (!frame) memcpy(expected[pane],pixels,sizeof expected[pane]);
      else assert(!memcmp(expected[pane],pixels,sizeof expected[pane]));
    }
  }
  assert(memcmp(expected[0],expected[1],sizeof expected[0]));
  struct GraphicsTransfer after = graphics_transfer_totals();
  uint64_t requests = after.requests - before.requests;
  uint64_t bytes = after.output_bytes - before.output_bytes;
  assert(requests == 4 && bytes == requests * sizeof expected[0]);
  assert(after.input_bytes - before.input_bytes == requests * sizeof samples);
  printf("兩個磨砂區域各重畫 120 次，%u 張輸出逐像素一致，提交 %" PRIu64
         " 次，讀回 %" PRIu64 " / %zu 位元組。\n",240u,requests,bytes,240*sizeof expected[0]);
}

static void check_misses(void) {
  const struct Region area = {17,29,W,H};
  graphics_release_transfer();
  memcpy(expected[0],render(area,TINT,OPACITY,false),sizeof expected[0]);
  assert(!memcmp(expected[0],render(area,TINT,OPACITY,false),sizeof expected[0]));
  uint64_t requests = graphics_transfer_totals().requests;
  const struct Region moved = {23,117,W,H};
  assert(!memcmp(expected[0],render(moved,TINT,OPACITY,false),sizeof expected[0]));
  assert(graphics_transfer_totals().requests == requests);
  assert(!graphics_theme_glass(samples,COLS-1,ROWS,area,TINT,OPACITY,false));
  assert(graphics_transfer_totals().requests == requests);
  assert(memcmp(expected[0],render(area,0xc04e7a,OPACITY,false),sizeof expected[0]));
  assert(memcmp(expected[0],render(area,TINT,191,false),sizeof expected[0]));
  for (unsigned i = 0; i < 3; ++i) {
    samples[COLS*ROWS-1] ^= 0xffffff;
    samples[COLS+2] += 0x111111;
    assert(memcmp(expected[0],render(area,TINT,OPACITY,false),sizeof expected[0]));
  }
  assert(graphics_transfer_totals().requests == requests+5);

  requests = graphics_transfer_totals().requests;
  struct Region big = {0,0,BIG_W,BIG_H};
  const uint32_t *pixels = graphics_theme_glass(big_samples,BIG_COLS,BIG_ROWS,big,TINT,OPACITY,false);
  assert(pixels);
  memcpy(snapshot,pixels,sizeof snapshot);
  pixels = graphics_theme_glass(big_samples,BIG_COLS,BIG_ROWS,big,TINT,OPACITY,false);
  assert(pixels && !memcmp(snapshot,pixels,sizeof snapshot));
  assert(graphics_theme_glass(big_samples,BIG_COLS,BIG_ROWS,big,TINT,OPACITY,false));
  assert(graphics_transfer_totals().requests == requests+3);
  puts("位移、背景、色調、不透明度和超出快取容量皆通過。");
}

static void check_release(void) {
  const struct Region area = {17,29,W,H};
  memcpy(expected[0],render(area,TINT,OPACITY,true),sizeof expected[0]);
  for (unsigned i = 0; i < 2; ++i)
    assert(!memcmp(expected[0],render(area,TINT,OPACITY,true),sizeof expected[0]));
  uint64_t requests = graphics_transfer_totals().requests;
  graphics_idle(10000);
  graphics_idle(12000);
  assert(!memcmp(expected[0],render(area,TINT,OPACITY,true),sizeof expected[0]));
  assert(graphics_transfer_totals().requests == requests+1);
  render(area,TINT,OPACITY,true);
  render(area,TINT,OPACITY,true);
  requests = graphics_transfer_totals().requests;
  graphics_stop();
  assert(!graphics_theme_glass(samples,COLS,ROWS,area,TINT,OPACITY,true));
  /* 桌面停止服務後會在後續事件迴圈回收程序。 */
  const struct timespec pause = {.tv_nsec=10000000};
  uint64_t deadline = graphics_test_now()+2000;
  while (waitpid(-1,NULL,WNOHANG) >= 0) {
    assert(graphics_test_now() < deadline);
    nanosleep(&pause,NULL);
  }
  assert(errno == ECHILD);
  graphics_test_start(960,540,960,540);
  assert(!memcmp(expected[0],render(area,TINT,OPACITY,true),sizeof expected[0]));
  assert(graphics_transfer_totals().requests == requests+1);
  puts("待機釋放與繪圖服務重啟後重新繪製通過。");
}

int main(void) {
  graphics_test_start(960,540,960,540);
  printf("Vulkan 裝置 %s\n",graphics_device());
  for (unsigned i = 0; i < COLS*ROWS; ++i) samples[i] = (i*0x11ec91u)&0xffffffu;
  check_stationary_panels();
  check_misses();
  check_release();
  graphics_stop();
}
