#include "tiles.h"

static void fill(uint32_t *pixels, unsigned stride, unsigned x, unsigned y,
                 unsigned w, unsigned h, uint32_t color) {
  for (unsigned row = 0; row < h; row++)
    for (unsigned col = 0; col < w; col++)
      pixels[(size_t)(y + row) * stride + x + col] = color;
}

/* RFB 3.8 Hextile 依序傳送 16×16 格，色彩狀態只屬於目前矩形。 */
bool rfb_rectangle(uint32_t encoding, uint32_t *pixels, unsigned w, unsigned h,
                   RfbRead read_bytes) {
  if (!w || !h || w > 1920 || h > 1200)
    return false;
  if (encoding == 0)
    return read_bytes(pixels, (size_t)w * h * sizeof *pixels);
  if (encoding != 5)
    return false;
  uint32_t bg = 0, fg = 0;
  bool have_bg = false, have_fg = false;
  for (unsigned y = 0; y < h; y += 16) {
    unsigned th = h - y > 16 ? 16 : h - y;
    for (unsigned x = 0; x < w; x += 16) {
      unsigned tw = w - x > 16 ? 16 : w - x;
      uint8_t mode;
      if (!read_bytes(&mode, 1))
        return false;
      if (mode & 1) {
        for (unsigned j = 0; j < th; j++)
          if (!read_bytes(pixels + (size_t)(y + j) * w + x,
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
      fill(pixels, w, x, y, tw, th, bg);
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
      for (unsigned j = 0; j < count; j++) {
        uint32_t pixel = fg;
        if (mode & 16) {
          if (!read_bytes(&pixel, 4))
            return false;
        } else if (!have_fg)
          return false;
        uint8_t pos[2];
        if (!read_bytes(pos, sizeof pos))
          return false;
        unsigned dx = pos[0] >> 4, dy = pos[0] & 15, sw = (pos[1] >> 4) + 1,
                 sh = (pos[1] & 15) + 1;
        if (dx + sw > tw || dy + sh > th)
          return false;
        fill(pixels, w, x + dx, y + dy, sw, sh, pixel);
      }
      if (mode & 16)
        have_fg = false;
    }
  }
  return true;
}
