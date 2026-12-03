#pragma once
#include <stdbool.h>
#include <stdint.h>

/* 只需判斷像素是否相等，編譯器可用向量指令同時比對多個色值。 */
static inline bool same_pixels(const uint32_t *a, const uint32_t *b, unsigned count) {
  uint32_t different = 0;
  for (unsigned i = 0; i < count; i++)
    different |= a[i] ^ b[i];
  return different == 0;
}
