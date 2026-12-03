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

/* RFB 3.8 Hextile 依序傳送 16×16 格，色彩狀態只屬於目前矩形。 */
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
  if (encoding != 5)
    return false;
  uint32_t bg = 0, fg = 0;
  bool have_bg = false, have_fg = false;
  for (unsigned y = 0; y < h; y += 16) {
    unsigned th = h - y > 16 ? 16 : h - y;
    unsigned solid_width = 0;
    for (unsigned x = 0; x < w; x += 16) {
      unsigned tw = w - x > 16 ? 16 : w - x;
      uint8_t mode;
      if (!read_bytes(&mode, 1))
        return false;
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
        for (unsigned j = 0; j < th; j++)
          if (!read_bytes(pixels + (size_t)(y + j) * stride + x,
                          tw * sizeof *pixels))
            return false;
        have_fg = have_bg = false;
        continue;
      }
      if (mode & ~30u)
        return false;
      if (mode & 2) {
        if (!read_bytes(&bg, 4))
          return false;
        have_bg = true;
      }
      if (!have_bg)
        return false;
      fill(pixels, stride, x, y, tw, th, bg);
      if (mode & 4) {
        if (!read_bytes(&fg, 4))
          return false;
        have_fg = true;
      }
      if (!(mode & 8))
        continue;
      uint8_t count;
      if (!read_bytes(&count, 1))
        return false;
      bool colored = (mode & 16) != 0;
      if (count && !colored && !have_fg)
        return false;
      /* 一格最多 255 筆。色彩與位置在串流連續排列，只需讀取一次。 */
      uint8_t records[UINT8_MAX * 6];
      unsigned record_size = colored ? 6 : 2;
      if (count && !read_bytes(records, count * record_size))
        return false;
      const uint8_t *pos = records;
      for (unsigned j = 0; j < count; j++, pos += record_size) {
        uint32_t pixel = fg;
        if (colored)
          __builtin_memcpy(&pixel, pos, sizeof pixel);
        const uint8_t *geometry = pos + record_size - 2;
        unsigned dx = geometry[0] >> 4, dy = geometry[0] & 15;
        /* 兩個四位元座標必定落在完整格內，文字邊緣常見的單像素可直接寫入。 */
        if (geometry[1] == 0 && tw == 16 && th == 16) {
          pixels[(size_t)(y + dy) * stride + x + dx] = pixel;
          continue;
        }
        unsigned sw = (geometry[1] >> 4) + 1, sh = (geometry[1] & 15) + 1;
        if (dx + sw > tw || dy + sh > th)
          return false;
        fill(pixels, stride, x + dx, y + dy, sw, sh, pixel);
      }
      if (mode & 16)
        have_fg = false;
    }
    if (solid_width)
      fill(pixels, stride, w - solid_width, y, solid_width, th, bg);
  }
  return true;
}

bool rfb_rectangle(uint32_t encoding, uint32_t *pixels, unsigned w, unsigned h,
                   RfbRead read_bytes) {
  return rfb_rectangle_into(encoding, pixels, w, h, w, read_bytes);
}
