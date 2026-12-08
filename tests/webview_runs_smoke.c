#undef NDEBUG
#include "../linux/webview/protocol.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static uint32_t run_color(uint32_t index) {
  return index % 2 ? 0xff123456 : 0x007a29ed;
}

static void check_runs(const uint32_t *lengths, uint32_t runs) {
  uint32_t count = 0;
  for (uint32_t i = 0; i < runs; i++)
    count += lengths[i];
  size_t bytes = (size_t)count * sizeof(uint32_t);
  for (size_t offset = 0; offset < sizeof(uint32_t); offset++) {
    // 像素剛好結束在配置邊界，讓 sanitizer 能發現分組比較讀過尾端。
    uint8_t *allocation = malloc(offset + bytes);
    uint32_t *encoded = malloc((count / 2 + 1) * sizeof *encoded);
    uint32_t *resumed = malloc((count / 2 + 1) * sizeof *resumed);
    uint32_t *decoded = malloc(bytes);
    assert(allocation && encoded && resumed && decoded);
    uint8_t *pixels = allocation + offset;
    uint32_t pos = 0;
    for (uint32_t i = 0; i < runs; i++) {
      uint32_t color = run_color(i);
      for (uint32_t j = 0; j < lengths[i]; j++, pos++)
        memcpy(pixels + (size_t)pos * sizeof color, &color, sizeof color);
    }
    encoded[count / 2] = 0xabcddcba;
    uint32_t words = web_pack_runs(encoded, pixels, count);
    assert(encoded[count / 2] == 0xabcddcba);
    assert(words == (runs * 4 <= count ? runs * 2 : 0));
    struct WebRunPack staged = {0};
    for (uint32_t capacity = 0; capacity <= count / 2; ++capacity) {
      resumed[capacity] = 0xbaadfeedu;
      int complete = web_pack_into(resumed, pixels, count, capacity, &staged);
      assert(resumed[capacity] == 0xbaadfeedu);
      assert(!(staged.words & 1) && staged.words <= capacity);
      if (complete) {
        assert(words == staged.words && !memcmp(encoded, resumed, words * sizeof *encoded));
        break;
      }
      assert(staged.pixel < count && (capacity < count / 2 || !words));
    }
    struct WebPacket packet = {WEB_FRAME, count, 1, (uint32_t)bytes};
    if (words) {
      packet.type |= WEB_RLE_FLAG;
      packet.bytes = words * sizeof *encoded;
      for (uint32_t i = 0; i < runs; i++) {
        assert(encoded[2 * i] == lengths[i]);
        assert(encoded[2 * i + 1] == run_color(i));
      }
      assert(web_unpack_runs(decoded, count, encoded, words));
      assert(memcmp(decoded, pixels, bytes) == 0);
    }
    assert(web_valid_frame(&packet));
    free(decoded);
    free(resumed);
    free(encoded);
    free(allocation);
  }
}

static void check_span_budget(void) {
  enum { PIXELS = 192 * 128 };
  uint32_t *old = calloc(PIXELS,sizeof *old);
  uint8_t *storage = calloc(1,1+PIXELS*sizeof *old);
  assert(old && storage);
  uint8_t *next = storage+1;
  uint32_t color = 0xffaa3377;
  struct WebPixelSpan spans[WEB_RAW_MAX_SPANS];
  uint32_t words = 0;
  memcpy(next,&color,sizeof color);
  memcpy(next+(PIXELS-1)*sizeof color,&color,sizeof color);
  struct WebPixelSpan outer = web_changed_pixels(old,next,PIXELS);
  assert(outer.start==0 && outer.count==PIXELS);
  assert(!web_split_pixels(old,next,outer,131,spans,&words));
  assert(web_split_pixels(old,next,outer,132,spans,&words)==2 && words==132);
  assert(spans[0].start==0 && spans[0].count==64 &&
         spans[1].start==PIXELS-64 && spans[1].count==64);
  memset(next,0xff,PIXELS*sizeof color);
  assert(!web_split_pixels(old,next,outer,1536,spans,&words));
  memset(next,0,PIXELS*sizeof color);
  for (unsigned i=0; i<PIXELS; i+=128)
    memcpy(next+i*sizeof color,&color,sizeof color);
  assert(!web_split_pixels(old,next,outer,PIXELS,spans,&words));
  free(storage);
  free(old);
}

int main(void) {
  assert(web_pack_runs(NULL, NULL, 0) == 0);
  for (uint32_t n = 1; n <= 34; n++) {
    check_runs(&n, 1);
    // 讓每一組八像素的中間或尾端都有機會遇到下一個顏色。
    const uint32_t mixed[] = {n, 1, 2, 7, 8, 9, 16, 17, n};
    check_runs(mixed, sizeof mixed / sizeof *mixed);
  }
  // 兩段打包成四個字。原始七像素應回退，八像素剛好減半，九像素可壓縮。
  for (uint32_t n = 4; n <= 6; n++) {
    const uint32_t boundary[] = {3, n};
    check_runs(boundary, 2);
  }
  const uint32_t noisy[] = {1, 2, 1, 1, 2, 1, 1, 2};
  check_runs(noisy, sizeof noisy / sizeof *noisy);
  check_span_budget();
  puts("WebView 色段、封包邊界與未對齊像素驗證通過");
  return 0;
}
