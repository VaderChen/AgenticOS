#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct BootChannel {
  unsigned offset, bits;
};
struct BootPanel {
  uint8_t *pixels;
  size_t stride;
  unsigned width, height, bytes, rotation;
  struct BootChannel red, green, blue, alpha;
  void (*present)(void);
};

void boot_splash_start(const struct BootPanel *panel, uint64_t now);
bool boot_splash_tick(uint64_t now);
unsigned boot_splash_wait(uint64_t now, unsigned normal_ms);

#ifdef __APPLE__
struct BootSplash;
struct BootSplash *boot_splash_create(const struct BootPanel *panel, uint64_t now);
bool boot_splash_update(struct BootSplash *player, uint64_t now);
void boot_splash_destroy(struct BootSplash *player);
#endif
