#include "../kernel/boot-splash.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __APPLE__
__asm__(".section __TEXT,__const\n.globl _boot_art, _boot_art_end\n_boot_art: .incbin "
        "\"build/boot-art.bin\"\n_boot_art_end:\n");
#else
__asm__(".pushsection .rodata\n.global boot_art, boot_art_end\nboot_art: .incbin "
        "\"build/boot-art.bin\"\nboot_art_end:\n.popsection");
#endif
static unsigned presents;
static void present(void) { presents++; }

/* 使用 FFmpeg 從原 GIF 解出的 RGB 畫格驗證每個像素，不共用播放器的幾何轉換。 */
static void verify(FILE *raw, unsigned w, unsigned h, unsigned rotation, unsigned bytes) {
  unsigned wide = w + 16, quarter = rotation == 90 || rotation == 270;
  unsigned pw = quarter ? h : wide, ph = quarter ? wide : h;
  size_t stride = (size_t)pw * bytes + 9, frame_size = (size_t)w * h * 3;
  uint8_t *storage = malloc(stride * ph + 2), *frame = malloc(frame_size);
  assert(storage && frame);
  memset(storage, 0xa5, stride * ph + 2);
  struct BootPanel p = {storage + 1, stride,  pw,     ph,     bytes,
                        rotation,    {16, 8}, {8, 8}, {0, 8}, {24, bytes == 4 ? 8u : 0u},
                        present};
  if (bytes == 2) {
    p.red = (struct BootChannel){11, 5};
    p.green = (struct BootChannel){5, 6};
    p.blue = (struct BootChannel){0, 5};
  }
  rewind(raw);
  presents = 0;
  boot_splash_start(&p, 1000);
  unsigned n = 0;
  while (fread(frame, 1, frame_size, raw) == frame_size) {
    assert(boot_splash_tick(1000 + n * 50) && presents == n + 1);
    assert(boot_splash_wait(1000 + n * 50 + 7, 80) == 43);
    for (unsigned y = 0; y < h; y++)
      for (unsigned x = 0; x < wide; x++) {
        unsigned px = x, py = y;
        if (rotation == 90) {
          px = h - y - 1;
          py = x;
        }
        if (rotation == 180) {
          px = wide - x - 1;
          py = h - y - 1;
        }
        if (rotation == 270) {
          px = y;
          py = wide - x - 1;
        }
        const uint8_t *rgb = x < 8 || x >= w + 8 ? frame : frame + 3 * ((size_t)y * w + x - 8);
        uint32_t value = bytes == 2 ? ((rgb[0] * 31u + 127) / 255 << 11) |
                                          ((rgb[1] * 63u + 127) / 255 << 5) |
                                          ((rgb[2] * 31u + 127) / 255)
                                    : ((uint32_t)rgb[0] << 16) | ((uint32_t)rgb[1] << 8) | rgb[2];
        if (bytes == 4)
          value |= 0xff000000u;
        assert(!memcmp(p.pixels + py * stride + px * bytes, &value, bytes));
      }
    n++;
  }
  assert(n > 1 && feof(raw) && !boot_splash_tick(1000 + n * 50) &&
         boot_splash_wait(1000 + n * 50, 80) == 80);
  assert(storage[0] == 0xa5 && storage[stride * ph + 1] == 0xa5);
  for (unsigned row = 0; row < ph; row++)
    for (size_t i = (size_t)pw * bytes; i < stride; i++)
      assert(p.pixels[row * stride + i] == 0xa5);
  free(storage);
  free(frame);
}
int main(int argc, char **argv) {
  if (argc != 4)
    return 2;
  FILE *raw = fopen(argv[1], "rb");
  assert(raw);
  for (unsigned angle = 0; angle < 360; angle += 90)
    for (unsigned size = 2; size <= 4; size++)
      verify(raw, (unsigned)atoi(argv[2]), (unsigned)atoi(argv[3]), angle, size);
  fclose(raw);
  puts("已逐像素比對原 GIF、四種旋轉、三種像素格式、置中邊界與桌面交接。");
}
