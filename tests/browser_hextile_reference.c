/* 測試用的逐格參照解碼器。比較所有 Hextile 旗標及截短資料的結果。 */
#undef NDEBUG
#include "../linux/browser/tiles.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { MAX_W = 99, MAX_H = 35 };
static uint8_t wire[4 * MAX_W * MAX_H + 1024];
static size_t length, cursor, limit;
static uint32_t reference[MAX_W * MAX_H], actual[MAX_W * MAX_H];

static bool pull(void *out, size_t n) {
  if (n > limit - cursor) return false;
  memcpy(out, wire + cursor, n);
  cursor += n;
  return true;
}

/* 每格先填背景，再畫子矩形，最後才把格子投影到畫面。 */
static bool decode_reference(unsigned w, unsigned h) {
  uint32_t bg = 0, fg = 0, tile[16][16];
  bool bg_set = false, fg_set = false;
  for (unsigned y = 0; y < h; y += 16) {
    for (unsigned x = 0; x < w; x += 16) {
      unsigned tw = w - x < 16 ? w - x : 16, th = h - y < 16 ? h - y : 16;
      uint8_t flags;
      if (!pull(&flags, 1)) return false;
      if (flags & 1) {
        for (unsigned row = 0; row < th; ++row)
          for (unsigned col = 0; col < tw; ++col)
            if (!pull(&tile[row][col], 4)) return false;
        bg_set = fg_set = false;
      } else {
        if (flags & 0xe0) return false;
        if (flags & 2) bg_set = pull(&bg, 4);
        if (!bg_set) return false;
        if (flags & 4) {
          fg_set = pull(&fg, 4);
          if (!fg_set) return false;
        }
        for (unsigned row = 0; row < th; ++row)
          for (unsigned col = 0; col < tw; ++col) tile[row][col] = bg;
        if (flags & 8) {
          uint8_t n;
          if (!pull(&n, 1)) return false;
          for (unsigned i = 0; i < n; ++i) {
            uint32_t color = fg;
            if (flags & 16) {
              if (!pull(&color, 4)) return false;
            } else if (!fg_set) return false;
            uint8_t origin, size;
            if (!pull(&origin, 1) || !pull(&size, 1)) return false;
            unsigned sx = origin / 16, sy = origin % 16;
            unsigned end_x = sx + size / 16 + 1, end_y = sy + size % 16 + 1;
            if (end_x > tw || end_y > th) return false;
            for (unsigned row = sy; row < end_y; ++row)
              for (unsigned col = sx; col < end_x; ++col) tile[row][col] = color;
          }
          if (flags & 16) fg_set = false;
        }
      }
      for (unsigned row = 0; row < th; ++row)
        for (unsigned col = 0; col < tw; ++col)
          reference[(y + row) * w + x + col] = tile[row][col];
    }
  }
  return true;
}

static void add_pixel(uint32_t pixel) {
  assert(length + 4 <= sizeof wire);
  memcpy(wire + length, &pixel, 4);
  length += 4;
}
static void add_byte(unsigned byte) {
  assert(length < sizeof wire);
  wire[length++] = (uint8_t)byte;
}
static void encode_band(unsigned w, unsigned h, unsigned target, unsigned count) {
  length = 0;
  unsigned index = 0;
  for (unsigned y = 0; y < h; y += 16) {
    for (unsigned x = 0; x < w; x += 16, ++index) {
      unsigned tw = w - x < 16 ? w - x : 16, th = h - y < 16 ? h - y : 16;
      /* 在同色區段、邊緣與換列前後插入目前的旗標。 */
      const unsigned modes[] = {6, 0, 0, target, 6, 0, target, 6, 1, 6, 24, 6};
      unsigned mode = modes[index % (sizeof modes / sizeof *modes)];
      add_byte(mode);
      if (mode & 1) {
        for (unsigned p = 0; p < tw * th; ++p) add_pixel(index * 65537 + p);
      } else {
        if (mode & 2) add_pixel(0x010101 * (index + 1));
        if (mode & 4) add_pixel(0x563210 + index);
        if (mode & 8) {
          add_byte(count);
          for (unsigned i = 0; i < count; ++i) {
            if (mode & 16) add_pixel(0x385b70 + i);
            add_byte(i ? (tw - 1) * 16 + th - 1 : 0);
            add_byte(i ? 0 : (tw - 1) * 16 + th - 1);
          }
        }
      }
    }
  }
}

static bool compare(unsigned w, unsigned h, size_t bytes) {
  limit = bytes;
  cursor = 0;
  bool valid = decode_reference(w, h);
  RfbInput input = {.next = wire, .available = bytes};
  memset(actual, 0x55, sizeof actual);
  assert(rfb_hextile(actual, w, h, w, &input) == valid);
  if (valid) {
    assert(!input.available);
    assert(!memcmp(actual, reference, (size_t)w * h * sizeof *actual));
  }
  return valid;
}

int main(void) {
  const unsigned widths[] = {49, 67, 99};
  for (unsigned i = 0; i < sizeof widths / sizeof *widths; ++i) {
    for (unsigned flags = 0; flags < 256; ++flags) {
      for (unsigned subrects = 0; subrects <= 2; subrects += 2) {
        encode_band(widths[i], 35, flags, subrects);
        bool valid = compare(widths[i], 35, length);
        assert(valid == ((flags & 1) || flags < 32));
      }
    }
  }
  /* 從合法資料各個截點終止，並驗證缺色、無效子矩形與未完成的原始格。 */
  encode_band(49, 17, 30, 2);
  for (size_t cut = 0; cut < length; ++cut) assert(!compare(49, 17, cut));
  const uint8_t invalid[][12] = {{0}, {2,1,0,0,0,8,1},
      {26,1,0,0,0,1,7,0,0,0,0xff,0xff}, {1,0,0,0}};
  const unsigned sizes[] = {1, 7, 12, 4};
  for (unsigned i = 0; i < 4; ++i) {
    memcpy(wire, invalid[i], sizes[i]);
    assert(!compare(17, 1, sizes[i]));
  }
  puts("Hextile 的 1,536 組旗標／邊界組合、各截點與逐畫素參照結果相符。");
}
