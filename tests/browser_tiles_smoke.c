#undef NDEBUG
#include "../linux/browser/tiles.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static const uint8_t *cursor;
static size_t left;
static bool pull(void *out, size_t n) {
  if (n > left)
    return false;
  memcpy(out, cursor, n);
  cursor += n;
  left -= n;
  return true;
}
static bool decode(unsigned encoding, uint32_t *pixels, unsigned w, unsigned h,
                   unsigned stride) {
  if (encoding != 5)
    return rfb_rectangle_into(encoding, pixels, w, h, stride, pull);
  RfbInput input = {.next = cursor, .available = left};
  bool result = rfb_hextile(pixels, w, h, stride, &input);
  cursor = input.next;
  left = input.available;
  return result;
}
static bool decode_packed(unsigned encoding, uint32_t *pixels, unsigned w, unsigned h) {
  return decode(encoding, pixels, w, h, w);
}
static unsigned sample(unsigned n) {
  static uint32_t state = 1234567;
  state = state * 1664525u + 1013904223u;
  return (state >> 8) % n;
}

static void rre_plans(void) {
  enum { WIDTH = 71, HEIGHT = 49 };
  uint8_t wire[1 + 8 + 12 * (RFB_RRE_MAX_PARTS + 1) + 1] = {0};
  uint8_t *data = wire + 1;
  uint32_t reference[WIDTH * HEIGHT];
  uint8_t covered[WIDTH * HEIGHT];
  struct RfbTilePlan plan;
  unsigned accepted = 0, fallback = 0;
  for (unsigned test = 0; test < 5000; ++test) {
    unsigned n = test % (RFB_RRE_MAX_PARTS + 2);
    data[3] = n;
    for (unsigned i = 0; i < n; ++i) {
      uint8_t *part = data + 8 + i * 12;
      part[0] = i + 1;
      part[5] = sample(WIDTH);
      part[7] = sample(HEIGHT);
      part[9] = 1 + sample(WIDTH - part[5]);
      part[11] = 1 + sample(HEIGHT - part[7]);
    }
    size_t bytes = 8 + n * 12;
    assert(!rfb_rre_plan(&plan, WIDTH, HEIGHT, data, bytes - 1));
    cursor = data;
    left = bytes;
    bool valid = decode_packed(2, reference, WIDTH, HEIGHT);
    size_t used = rfb_rre_plan(&plan, WIDTH, HEIGHT, data, bytes + 1);
    if (!used) {
      assert(n >= 3 || !valid);
      ++fallback;
      continue;
    }
    assert(valid && used == bytes && n <= RFB_RRE_MAX_PARTS && !plan.details);
    memset(covered, 0, sizeof covered);
    for (unsigned i = 0; i < plan.bands; ++i) {
      struct RfbBand b = plan.solid[i];
      assert(b.w && b.h && b.x + b.w <= WIDTH && b.y + b.h <= HEIGHT);
      for (unsigned y = b.y; y < b.y + b.h; ++y)
        for (unsigned x = b.x; x < b.x + b.w; ++x) {
          unsigned at = y * WIDTH + x;
          assert(!covered[at] && reference[at] == b.color);
          covered[at] = 1;
        }
    }
    assert(!memchr(covered, 0, sizeof covered));
    ++accepted;
  }
  assert(accepted && fallback);
  printf("RRE 逐像素一致 %u 組，回退 %u 組。\n", accepted, fallback);
}

static void rre_smoke(void) {
  rre_plans();
  static uint32_t picture[300 * 260];
  uint8_t encoded[] = {
      0, 0, 0, 2, 0x33, 0x22, 0x11, 0,
      0x66, 0x55, 0x44, 0, 1, 0, 1, 1, 0, 4, 0, 2,
      0x99, 0x88, 0x77, 0, 1, 1, 1, 2, 0, 2, 0, 1};
  cursor = encoded; left = sizeof encoded;
  assert(decode_packed(2, picture, 300, 260) && left == 0);
  for (unsigned y = 0; y < 260; ++y)
    for (unsigned x = 0; x < 300; ++x) {
      uint32_t want = 0x112233;
      if (x >= 256 && x < 260 && y >= 257 && y < 259) want = 0x445566;
      if (x >= 257 && x < 259 && y == 258) want = 0x778899;
      assert(picture[y * 300 + x] == want);
    }
  for (size_t size = 0; size < sizeof encoded; size++) {
    cursor = encoded; left = size;
    assert(!decode_packed(2, picture, 300, 260));
  }
  encoded[17] = 0; /* 第一個矩形寬度為零。 */
  cursor = encoded; left = sizeof encoded;
  assert(!decode_packed(2, picture, 300, 260));
  encoded[17] = 45; /* x=256，右界超過 300。 */
  cursor = encoded; left = sizeof encoded;
  assert(!decode_packed(2, picture, 300, 260));
  encoded[0] = 255;
  cursor = encoded; left = sizeof encoded;
  assert(!decode_packed(2, picture, 300, 260));
  uint8_t overlapping[8 + 5 * 12] = {0, 0, 0, 5};
  for (unsigned i = 0; i < 5; ++i) {
    overlapping[8 + 12 * i + 9] = 3;
    overlapping[8 + 12 * i + 11] = 3;
  }
  cursor = overlapping; left = sizeof overlapping;
  assert(!decode_packed(2, picture, 3, 3));
  struct RfbTilePlan plan;
  assert(!rfb_rre_plan(&plan, 3, 3, overlapping, sizeof overlapping));
  assert(!rfb_rre_plan(&plan, 300, 260, encoded, sizeof encoded));
  encoded[0] = 0;
  assert(!rfb_rre_plan(&plan, 300, 260, encoded, sizeof encoded));
  const uint8_t solid[] = {0, 0, 0, 0, 5, 6, 7, 0};
  cursor = solid; left = sizeof solid;
  assert(decode_packed(2, picture, 300, 260) && !left);
  assert(picture[0] == 0x070605 && picture[300 * 260 - 1] == 0x070605);
}

static void strided(unsigned encoding, const void *data, size_t bytes, unsigned w, unsigned h) {
  enum { STRIDE = 23, ROWS = 20 };
  uint32_t canvas[ROWS * STRIDE], packed[ROWS * STRIDE];
  assert(w + 3 < STRIDE && h + 1 < ROWS);
  memset(canvas, 0xa5, sizeof canvas);
  cursor = data; left = bytes;
  assert(!decode(encoding, canvas + STRIDE + 3, w, h, w - 1) && left == bytes);
  assert(decode_packed(encoding, packed, w, h) && left == 0);
  cursor = data; left = bytes;
  assert(decode(encoding, canvas + STRIDE + 3, w, h, STRIDE) && left == 0);
  for (unsigned y = 0; y < ROWS; ++y)
    for (unsigned x = 0; x < STRIDE; ++x) {
      uint32_t expected = (y >= 1 && y < 1 + h && x >= 3 && x < 3 + w)
                        ? packed[(y - 1) * w + x - 3] : 0xa5a5a5a5;
      assert(canvas[y * STRIDE + x] == expected);
    }
}

int main(void) {
  rre_smoke();
  /* 在非連續列的右邊界驗證短橫線與一般填色的交界。 */
  for (unsigned width = 1; width <= 5; width++) {
    uint8_t line[] = {14, 0,0,0,0, 1,0,0,0, 1, (9 - width) * 16 + 1, (width - 1) * 16};
    uint32_t rows[3 * 12];
    memset(rows, 0xff, sizeof rows);
    cursor = line;
    left = sizeof line;
    assert(decode(5, rows, 9, 3, 12) && !left);
    for (unsigned y = 0; y < 3; y++)
      for (unsigned x = 0; x < 12; x++)
        assert(rows[y * 12 + x] == (x >= 9 ? UINT32_MAX : (unsigned)(y == 1 && x >= 9 - width)));
    line[10] += 16;
    cursor = line;
    left = sizeof line;
    assert(!decode(5, rows, 9, 3, 12));
  }
  /* 四個邊緣格涵蓋背景沿用、雙色、獨立色彩與原始像素。 */
  const uint8_t data[] = {14, 3, 2,  1, 0, 12, 11, 10, 0, 1, 0x12, 0x12, 0,
                          24, 1, 99, 0, 0, 0,  0,  0,  1, 8, 0,    0,    0};
  uint32_t frame[17 * 17] = {0};
  cursor = data;
  left = sizeof data;
  assert(decode_packed(5, frame, 17, 17) && !left);
  assert(frame[0] == 0x010203 && frame[16] == 0x010203 &&
         frame[2 * 17 + 1] == 0x0a0b0c && frame[4 * 17 + 2] == 0x0a0b0c);
  assert(frame[16 * 17] == 99 && frame[16 * 17 + 16] == 8);
  strided(5, data, sizeof data, 17, 17);
  strided(0, frame, sizeof frame, 17, 17);
  const uint8_t rre[] = {0,0,0,1, 0x66,0x77,0,0, 0xaa,0xbb,0xcc,0,
                         0,1,0,2,0,3,0,4};
  strided(2, rre, sizeof rre, 17, 17);
  const uint8_t damaged[] = {26, 0, 0, 0, 0, 1, 1, 2, 3, 0, 0xff, 0xff};
  cursor = damaged;
  left = sizeof damaged;
  assert(!decode_packed(5, frame, 16, 16));
  /* 最長的獨立色彩清單含 255 筆，重疊區應保留最後一筆的顏色。 */
  uint8_t colored[6 + 255 * 6] = {26, 0, 0, 0, 0, 255};
  for (unsigned i = 0; i < 255; ++i) {
    colored[6 + i * 6] = (uint8_t)i;
    colored[6 + i * 6 + 2] = 0x12;
    colored[6 + i * 6 + 4] = 0xff;
  }
  cursor = colored;
  left = sizeof colored;
  assert(decode_packed(5, frame, 16, 16) && !left);
  assert(frame[255] == 0x1200fe && frame[254] == 0);
  cursor = colored;
  left = sizeof colored - 1;
  assert(!decode_packed(5, frame, 16, 16));
  colored[sizeof colored - 1] = 1;
  cursor = colored;
  left = sizeof colored;
  assert(!decode_packed(5, frame, 16, 16));
  /* 同色橫列必須在背景改色、子矩形、列尾及最右側的不完整格正確收束。 */
  const uint8_t solids[] = {2, 1, 0, 0, 0, 0, 0, 2, 2, 0, 0, 0,
                            0, 0, 14, 1, 0, 0, 0, 3, 0, 0, 0, 1, 0, 0, 0};
  uint32_t bands[17 * 49];
  cursor = solids;
  left = sizeof solids;
  assert(decode_packed(5, bands, 49, 17) && !left);
  for (unsigned y = 0; y < 17; ++y)
    for (unsigned x = 0; x < 49; ++x) {
      unsigned expected = y < 16 ? (x < 48 ? 1 : 2) : (x < 32 ? 2 : x == 32 ? 3 : 1);
      assert(bands[y * 49 + x] == expected);
    }
  uint8_t blank[(960 / 16) * ((520 + 15) / 16) + 4] = {2};
  cursor = blank;
  left = sizeof blank;
  static uint32_t screen[960 * 520];
  assert(decode_packed(5, screen, 960, 520) && !left);
  printf("960×520 單色畫格，原始 %zu B，Hextile %zu B\n", sizeof screen,
         sizeof blank);
  return 0;
}
