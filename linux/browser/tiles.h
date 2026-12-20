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

/* 只為少數細節格預留像素。色帶和格子完全分離，座標相對於矩形左上角。 */
enum { RFB_BANDS = 16, RFB_DETAILS = 8, RFB_RRE_MAX_PARTS = 16 };
struct RfbBand { unsigned x, y, w, h; uint32_t color; };
struct RfbDetail { unsigned x, y, w, h; uint32_t pixels[16 * 16]; };
struct RfbTilePlan {
  unsigned bands, details;
  struct RfbBand solid[RFB_BANDS];
  struct RfbDetail tile[RFB_DETAILS];
};
/* 僅使用已收齊的資料。傳回消耗的位元組數，零代表改用原解碼器。 */
size_t rfb_rre_plan(struct RfbTilePlan *plan, unsigned w, unsigned h,
                    const uint8_t *data, size_t bytes);
size_t rfb_hextile_plan(struct RfbTilePlan *plan, unsigned w, unsigned h,
                        const uint8_t *data, size_t bytes);
/* 規劃時可補讀，但只能在原緩衝區尾端追加，先前格子的資料須維持有效。
 * 成功時傳回用掉的位元組數，失敗時由呼叫端從原起點重讀。 */
size_t rfb_hextile_plan_input(struct RfbTilePlan *plan, unsigned w, unsigned h,
                              RfbInput *input);
