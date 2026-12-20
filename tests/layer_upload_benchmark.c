/* 僅量測共享頁上傳前的列解析與複製。編譯時用 -I 選擇待測的圖層實作。 */
#include "layer-upload.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

enum { WIDTH = 1366, HEIGHT = 576, COUNT = WIDTH * HEIGHT, ROUNDS = 85, REPEATS = 15 };
static uint32_t screen[COUNT], colors[COUNT], output[COUNT];
static struct DamageHistory history;

static double micros(void) {
  struct timespec t;
  if (clock_gettime(CLOCK_MONOTONIC, &t)) abort();
  return t.tv_sec * 1e6 + t.tv_nsec * 0.001;
}

static int compare_time(const void *a, const void *b) {
  double x = *(const double *)a, y = *(const double *)b;
  return (x > y) - (x < y);
}

static void prepare(unsigned mode) {
  for (unsigned y = 0; y < HEIGHT; ++y) {
    for (unsigned x = 0; x < WIDTH; ++x) {
      unsigned i = y * WIDTH + x;
      uint32_t pixel = GFX_LAYER_TAG + i;
      if ((mode == 0 && x > 330 && x < 950) || (mode == 1 && x % 256 < 40) ||
          (mode == 2 && x == 799)) pixel = i;
      if (mode == 3) pixel = x % 3 ? GFX_LAYER_TAG + i * 93 % COUNT : i;
      if (mode == 4 && x > 720) pixel -= 500;
      if (mode == 6 && x > 330 && x < 950) pixel = i;
      if (mode == 7 && (x < 370 || x >= 1015 || x == 680)) pixel = i;
      screen[i] = pixel;
    }
  }
}

static void measure(const char *label, unsigned rgba, unsigned crop) {
  struct FrameSpec f = {.sw=WIDTH, .sh=HEIGHT, .layer_pixels=COUNT, .layer_rgba=rgba};
  f.dw = WIDTH;
  f.dh = HEIGHT;
  graphics_damage(&history, &f, screen, colors);
  const struct LayerRow *rows = graphics_layer_rows(&history, &f);
  if (!rows) abort();
  struct Region box = {crop, 0, WIDTH - 2 * crop, HEIGHT};
  double samples[ROUNDS];
  for (int round = -2; round < ROUNDS; ++round) {
    double start = micros();
    for (unsigned i = 0; i < REPEATS; ++i) {
      copy_layer_tile(&f, &box, screen, colors, rows, output);
      /* 每輪輸出都視為已提交，禁止編譯器合併重複寫入。 */
      __asm__ volatile("" : : "r"(output) : "memory");
    }
    if (round >= 0) samples[round] = (micros() - start) / REPEATS;
  }
  for (unsigned i = 0; i < box.w * box.h; ++i) {
    uint32_t pixel = screen[i / box.w * WIDTH + box.x + i % box.w];
    unsigned index = pixel - GFX_LAYER_TAG;
    if (index < COUNT) {
      uint32_t c = colors[index];
      pixel = rgba ? (c & 255) << 16 | (c & 0xff00) | ((c >> 16) & 255) : c & 0xffffff;
    }
    if (output[i] != pixel) abort();
  }
  qsort(samples, ROUNDS, sizeof *samples, compare_time);
  printf("%s\t%s\t%.2f μs\n", label, rgba ? "RGBA" : "RGB", samples[ROUNDS/2]);
}

int main(void) {
  const char *names[] = {"中央遮擋", "多段遮擋", "單欄遮擋", "分散索引", "圖層跳接", "連續列", "全寬中央遮擋", "窄窗單欄遮擋"};
  for (unsigned i = 0; i < COUNT; ++i) colors[i] = i * 193519u;
  for (unsigned mode = 0; mode < sizeof names / sizeof *names; ++mode) {
    prepare(mode);
    /* 前六組保留左右裁切，另測涵蓋整段混合索引的區塊。 */
    unsigned crop = mode < 6 ? 7 : 0;
    measure(names[mode], 0, crop);
    measure(names[mode], GFX_LAYER_RGBA, crop);
  }
  free(history.screen);
  free(history.layer);
  return 0;
}
