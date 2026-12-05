#pragma once
#include <stdbool.h>
#include <string.h>

static inline unsigned file_wire_nibble(unsigned char value) {
  if (value >= '0' && value <= '9') return value-'0';
  if (value >= 'a' && value <= 'f') return value-'a'+10;
  return 16;
}

static inline bool file_wire_decode_path(const char *hex, char *path, size_t capacity) {
  size_t length = strlen(hex);
  if (!length || length%2 || length/2 >= capacity) return false;
  for (size_t i = 0; i < length; i += 2) {
    unsigned high = file_wire_nibble(hex[i]), low = file_wire_nibble(hex[i+1]);
    if (high >= 16 || low >= 16 || !(high | low)) return false;
    path[i/2] = (char)(high*16+low);
  }
  path[length/2] = 0;
  return true;
}
