#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* 私有通道只接受這次操作的 PNG。標頭為操作碼和大端序的內文長度。 */
enum {
  IMAGE_HEADER_BYTES = 5, IMAGE_MAX_BYTES = 3*1024*1024-1536,
  IMAGE_READY = 'R', IMAGE_GET = 'G', IMAGE_PUT = 'P', IMAGE_CLEAR = 'C',
  IMAGE_DATA = 'I', IMAGE_ACK = 'A', IMAGE_EMPTY = 'N'
};
static inline uint32_t image_wire_u32(const uint8_t *data) {
  return ((uint32_t)data[0] << 24) | ((uint32_t)data[1] << 16) |
         ((uint32_t)data[2] << 8) | data[3];
}
static inline void image_wire_header(uint8_t *data,uint8_t opcode,uint32_t length) {
  data[0] = opcode;
  data[1] = length >> 24;
  data[2] = length >> 16;
  data[3] = length >> 8;
  data[4] = length;
}
static inline bool image_wire_png_header(const uint8_t data[24],size_t length) {
  static const uint8_t prefix[] = {137,80,78,71,13,10,26,10,0,0,0,13,'I','H','D','R'};
  if (length < 45 || length > IMAGE_MAX_BYTES || memcmp(data,prefix,sizeof prefix)) return false;
  uint32_t width = image_wire_u32(data+16), height = image_wire_u32(data+20);
  return width && height && width <= 8192 && height <= 8192 && width*height <= 8*1024*1024;
}
static inline bool image_wire_png(const uint8_t *data,size_t length) {
  return length>=24 && image_wire_png_header(data,length);
}
