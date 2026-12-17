#include "tiles.h"

static void fill(uint32_t *pixels, unsigned stride, unsigned x, unsigned y,
                 unsigned w, unsigned h, uint32_t color) {
  /* 單像素與窄直線直接依列距寫入，每列只有一個目的像素。 */
  if (w == 1) {
    for (unsigned row = 0; row < h; ++row)
      pixels[(size_t)(y + row) * stride + x] = color;
    return;
  }
  for (unsigned row = 0; row < h; row++)
    for (unsigned col = 0; col < w; col++)
      pixels[(size_t)(y + row) * stride + x + col] = color;
}

/* 固定寬度讓編譯器一次寫完整個 16 像素的背景列。 */
static void fill_tile(uint32_t *tile, unsigned stride, unsigned w, unsigned h,
                      uint32_t color) {
  if (w != 16 || h != 16) {
    fill(tile, stride, 0, 0, w, h, color);
    return;
  }
  for (unsigned row = 0; row < 16; row++)
    for (unsigned col = 0; col < 16; col++)
      tile[(size_t)row * stride + col] = color;
}

static unsigned network_u16(const uint8_t *bytes) {
  return ((unsigned)bytes[0] << 8) | bytes[1];
}

/* RRE 先填滿背景，再依傳送順序覆蓋各色矩形；顏色採協定已協商的位元組序。 */
static bool read_rre(uint32_t *pixels, unsigned w, unsigned h, unsigned stride,
                     RfbRead read_bytes) {
  uint8_t header[4];
  uint32_t color;
  if (!read_bytes(header, sizeof header) || !read_bytes(&color, sizeof color))
    return false;
  uint32_t count = (uint32_t)network_u16(header) << 16 | network_u16(header + 2);
  size_t area = (size_t)w * h;
  if (count > area)
    return false;
  fill(pixels, stride, 0, 0, w, h, color);
  /* 允許子矩形重疊，並限制單次更新重複覆寫畫面的工作量。 */
  size_t remaining = 4 * area;
  for (uint32_t i = 0; i < count; i++) {
    uint8_t box[8];
    if (!read_bytes(&color, sizeof color) || !read_bytes(box, sizeof box))
      return false;
    unsigned x = network_u16(box), y = network_u16(box + 2);
    unsigned rw = network_u16(box + 4), rh = network_u16(box + 6);
    size_t writes = (size_t)rw * rh;
    if (!writes || x + rw > w || y + rh > h || writes > remaining)
      return false;
    remaining -= writes;
    fill(pixels, stride, x, y, rw, rh, color);
  }
  return true;
}

bool rfb_rectangle_into(uint32_t encoding, uint32_t *pixels, unsigned w, unsigned h,
                        unsigned stride, RfbRead read_bytes) {
  if (!w || !h || w > 1920 || h > 1200 || stride < w || stride > 1920)
    return false;
  if (encoding == 0) {
    if (stride == w)
      return read_bytes(pixels, (size_t)w * h * sizeof *pixels);
    for (unsigned y = 0; y < h; y++)
      if (!read_bytes(pixels + (size_t)y * stride, w * sizeof *pixels))
        return false;
    return true;
  }
  if (encoding == 2)
    return read_rre(pixels, w, h, stride, read_bytes);
  return false;
}

static inline const uint8_t *take(RfbInput *input, size_t bytes) {
  if (bytes > input->available && (!input->refill || !input->refill(input, bytes)))
    return NULL;
  const uint8_t *next = input->next;
  input->next += bytes;
  input->available -= bytes;
  return next;
}

static inline bool paint_subrect(uint32_t *tile, unsigned stride, unsigned tw,
                                 unsigned th, unsigned dx, unsigned dy,
                                 unsigned shape, uint32_t color) {
  unsigned w = (shape >> 4) + 1, h = (shape & 15) + 1;
  if (dx + w > tw || dy + h > th)
    return false;
  /* 字形邊緣常有短橫線，直接寫入兩端，避免逐像素迴圈。 */
  if (h == 1 && w <= 4) {
    uint32_t *row = tile + (size_t)dy * stride + dx;
    row[0] = color;
    row[w - 1] = color;
    if (w > 2) {
      row[1] = color;
      row[w - 2] = color;
    }
    return true;
  }
  fill(tile, stride, dx, dy, w, h, color);
  return true;
}

/* RFB 3.8 Hextile 依序傳送 16×16 格，色彩狀態只屬於目前矩形。 */
bool rfb_hextile(uint32_t *pixels, unsigned w, unsigned h, unsigned stride,
                RfbInput *input) {
  if (!w || !h || w > 1920 || h > 1200 || stride < w || stride > 1920)
    return false;
  uint32_t bg = 0, fg = 0;
  bool have_bg = false, have_fg = false;
  for (unsigned y = 0; y < h; y += 16) {
    unsigned th = h - y > 16 ? 16 : h - y;
    unsigned solid_width = 0;
    for (unsigned x = 0; x < w; x += 16) {
      unsigned tw = w - x > 16 ? 16 : w - x;
      const uint8_t *flag = take(input, 1);
      if (!flag)
        return false;
      uint8_t mode = *flag;
      /* 相鄰空白格沿用同一背景，合成一個橫向區段後逐列連續寫入。 */
      if (mode == 0 && have_bg) {
        solid_width += tw;
        continue;
      }
      if (solid_width) {
        fill(pixels, stride, x - solid_width, y, solid_width, th, bg);
        solid_width = 0;
      }
      if (mode & 1) {
        size_t row_bytes = tw * sizeof *pixels;
        const uint8_t *rows = take(input, row_bytes * th);
        if (!rows)
          return false;
        uint32_t *dst = pixels + (size_t)y * stride + x;
        /* 文字和照片常以原始格傳送。完整列固定為 64 位元組，讓編譯器直接向量搬移。 */
        if (tw == 16) {
          for (unsigned j = 0; j < th; j++)
            __builtin_memcpy(dst + (size_t)j * stride, rows + j * 64, 64);
        } else {
          for (unsigned j = 0; j < th; j++)
            __builtin_memcpy(dst + (size_t)j * stride, rows + j * row_bytes, row_bytes);
        }
        have_fg = have_bg = false;
        continue;
      }
      if (mode & ~30u)
        return false;
      if (mode & 2) {
        const uint8_t *color = take(input, sizeof bg);
        if (!color)
          return false;
        __builtin_memcpy(&bg, color, sizeof bg);
        have_bg = true;
      }
      if (!have_bg)
        return false;
      uint32_t *tile = pixels + (size_t)y * stride + x;
      fill_tile(tile, stride, tw, th, bg);
      if (mode & 4) {
        const uint8_t *color = take(input, sizeof fg);
        if (!color)
          return false;
        __builtin_memcpy(&fg, color, sizeof fg);
        have_fg = true;
      }
      if (!(mode & 8))
        continue;
      const uint8_t *number = take(input, 1);
      if (!number)
        return false;
      uint8_t count = *number;
      bool colored = (mode & 16) != 0;
      if (count && !colored && !have_fg)
        return false;
      /* 最多 255 筆子矩形，整組在接收緩衝區內連續排列。 */
      unsigned record_size = colored ? 6 : 2;
      const uint8_t *pos = take(input, count * record_size);
      if (!pos)
        return false;
      if (colored && tw == 16 && th == 16) {
        for (unsigned j = 0; j < count; j++, pos += 6) {
          uint32_t pixel;
          __builtin_memcpy(&pixel, pos, sizeof pixel);
          unsigned dx = pos[4] >> 4, dy = pos[4] & 15;
          unsigned shape = pos[5];
          if (!shape) {
            /* 四位元座標一定落在完整格裡。 */
            tile[(size_t)dy * stride + dx] = pixel;
          } else if (!paint_subrect(tile, stride, 16, 16, dx, dy, shape, pixel))
            return false;
        }
        have_fg = false;
        continue;
      }
      for (unsigned j = 0; j < count; j++, pos += record_size) {
        uint32_t pixel = fg;
        if (colored)
          __builtin_memcpy(&pixel, pos, sizeof pixel);
        const uint8_t *geometry = pos + record_size - 2;
        unsigned dx = geometry[0] >> 4, dy = geometry[0] & 15;
        if (!paint_subrect(tile, stride, tw, th, dx, dy, geometry[1], pixel))
          return false;
      }
      if (mode & 16)
        have_fg = false;
    }
    if (solid_width)
      fill(pixels, stride, w - solid_width, y, solid_width, th, bg);
  }
  return true;
}
