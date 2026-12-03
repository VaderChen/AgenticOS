#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef bool (*RfbRead)(void *buffer, size_t bytes);
/* 原始矩形與 RRE。pixels 指向矩形左上角，stride 是目的畫布的列距。 */
bool rfb_rectangle_into(uint32_t encoding, uint32_t *pixels, unsigned width,
                        unsigned height, unsigned stride, RfbRead read_bytes);

typedef struct RfbInput RfbInput;
struct RfbInput {
  const uint8_t *next;
  size_t available;
  /* 保留尚未消耗的資料。成功時 next 至少有 minimum 個連續位元組。 */
  bool (*refill)(RfbInput *input, size_t minimum);
};
/* 解碼期間直接讀取輸入片段，下次補資料前不保留對它的引用。 */
bool rfb_hextile(uint32_t *pixels, unsigned w, unsigned h, unsigned stride,
                RfbInput *input);
