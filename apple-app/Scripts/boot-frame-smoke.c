// 在專案根目錄編譯，連結 kernel/boot-splash.c 並指定 -iquote build。
#include "../../kernel/boot-splash.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

struct Patch { unsigned x, y, width, height; };
#include "boot-art.h"
__asm__(".section __TEXT,__const\n.globl _boot_art, _boot_art_end\n_boot_art: .incbin "
        "\"build/boot-art.bin\"\n_boot_art_end:\n");

#ifdef AGENTICOS_LINUX
static unsigned attempts;
static bool decline(const struct BootFrameRequest *request) {
  assert(request->frame == 0 && !memcmp(request->digest, BOOT_RENDER_SHA256, 64));
  attempts++;
  return false;
}
#endif

static void compare(unsigned width, unsigned height, unsigned step) {
  size_t size = (size_t)width * height * 4;
  struct BootPanel panel = {.pixels = malloc(size), .stride = width * 4, .width = width, .height = height,
                            .bytes = 4, .red = {16, 8}, .green = {8, 8}, .blue = {0, 8}};
  struct BootPanel reference = panel;
  reference.pixels = calloc(1, size);
  assert(panel.pixels && reference.pixels);
  struct BootSplash *player = NULL;
  struct BootFrameRequest request = {width, height, 0, {0}};
  assert(!boot_splash_render_frame(&player, &panel, &request));
  memcpy(request.digest, BOOT_RENDER_SHA256, sizeof request.digest);
  request.frame = 1;
  assert(!boot_splash_render_frame(&player, &panel, &request));
#ifdef AGENTICOS_LINUX
  attempts = 0;
  boot_splash_set_renderer(decline);
#endif
  boot_splash_start(&reference, 0);
  for (unsigned i = 0; i < BOOT_FRAMES; i += step) {
    request.frame = i;
    request.width++;
    assert(!boot_splash_render_frame(&player, &panel, &request));
    request.width--;
    assert(boot_splash_render_frame(&player, &panel, &request));
    assert(boot_splash_tick((uint64_t)i * BOOT_FRAME_MS));
    assert(!memcmp(panel.pixels, reference.pixels, size));
    if (i)
      assert(!boot_splash_render_frame(&player, &panel, &request));
  }
  request.frame = BOOT_FRAMES;
  assert(!boot_splash_render_frame(&player, &panel, &request));
#ifdef AGENTICOS_LINUX
  assert(attempts == 1);
#endif
  boot_splash_destroy(player);
  free(reference.pixels);
  free(panel.pixels);
}

int main(void) {
  compare(2360, 1640, 1);
  compare(1023, 1365, 3);
  compare(1280, 720, 1);
}
