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

/* 兩種 RRE 路徑共用邊界和累計覆蓋量限制。 */
static bool rre_part(struct RfbBand *part, const uint8_t *box, unsigned w, unsigned h,
                     size_t *remaining) {
  part->x = network_u16(box);
  part->y = network_u16(box + 2);
  part->w = network_u16(box + 4);
  part->h = network_u16(box + 6);
  size_t writes = (size_t)part->w * part->h;
  if (!writes || part->x + part->w > w || part->y + part->h > h || writes > *remaining)
    return false;
  *remaining -= writes;
  return true;
}

static bool append_band(struct RfbTilePlan *plan, unsigned x, unsigned y,
                        unsigned w, unsigned h, uint32_t color) {
  if (!w || !h) return true;
  if (plan->bands == RFB_BANDS) return false;
  plan->solid[plan->bands++] = (struct RfbBand){x,y,w,h,color};
  return true;
}

/* 每次覆蓋後只留下舊色塊未被遮住的部分。上下兩帶保留全寬，
 * 中間只留左右兩側。所有色塊互斥，能在畫布鎖外獨立比對。 */
size_t rfb_rre_plan(struct RfbTilePlan *plan, unsigned w, unsigned h,
                    const uint8_t *data, size_t bytes) {
  if (bytes < 8 || !w || !h || w > 1920 || h > 1200) return 0;
  uint32_t count = (uint32_t)network_u16(data) << 16 | network_u16(data + 2);
  if (count > RFB_RRE_MAX_PARTS || count > w*h || bytes < 8 + count*12) return 0;
  size_t remaining = (size_t)4 * w * h;
  uint32_t color;
  __builtin_memcpy(&color, data + 4, sizeof color);
  plan->bands = 1;
  plan->details = 0;
  plan->solid[0] = (struct RfbBand){0,0,w,h,color};
  for (unsigned i = 0; i < count; ++i) {
    const uint8_t *wire = data + 8 + i*12;
    struct RfbBand patch, previous[RFB_BANDS];
    if (!rre_part(&patch, wire + 4, w, h, &remaining)) return 0;
    __builtin_memcpy(&patch.color, wire, sizeof patch.color);
    const unsigned n = plan->bands;
    __builtin_memcpy(previous, plan->solid, n * sizeof *previous);
    plan->bands = 0;
    for (unsigned k = 0; k < n; ++k) {
      struct RfbBand b = previous[k];
      unsigned left = b.x > patch.x ? b.x : patch.x;
      unsigned top = b.y > patch.y ? b.y : patch.y;
      unsigned right = b.x+b.w < patch.x+patch.w ? b.x+b.w : patch.x+patch.w;
      unsigned bottom = b.y+b.h < patch.y+patch.h ? b.y+b.h : patch.y+patch.h;
      if (left >= right || top >= bottom) {
        if (!append_band(plan, b.x,b.y,b.w,b.h,b.color)) return 0;
      } else if (!append_band(plan, b.x,b.y,b.w,top-b.y,b.color) ||
                 !append_band(plan, b.x,bottom,b.w,b.y+b.h-bottom,b.color) ||
                 !append_band(plan, b.x,top,left-b.x,bottom-top,b.color) ||
                 !append_band(plan, right,top,b.x+b.w-right,bottom-top,b.color)) return 0;
    }
    if (!append_band(plan, patch.x,patch.y,patch.w,patch.h,patch.color)) return 0;
  }
  return 8 + count*12;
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
    struct RfbBand part;
    if (!rre_part(&part, box, w, h, &remaining)) return false;
    fill(pixels, stride, part.x, part.y, part.w, part.h, color);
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

static inline bool solid_run(struct RfbTilePlan *plan, uint32_t *pixels, unsigned stride,
                             unsigned x, unsigned y, unsigned w, unsigned h, uint32_t color) {
  if (!plan) {
    fill(pixels, stride, x, y, w, h, color);
    return true;
  }
  for (unsigned i = 0; i < plan->bands; ++i) {
    struct RfbBand *band = &plan->solid[i];
    if (band->x == x && band->w == w && band->y + band->h == y && band->color == color) {
      band->h += h;
      return true;
    }
  }
  if (plan->bands == RFB_BANDS) return false;
  plan->solid[plan->bands++] = (struct RfbBand){x, y, w, h, color};
  return true;
}

/* 跨格細線沿線段方向合併。垂直色帶沿用逐列合併，水平色帶只往右延伸，
 * 避免併入上方背景後改變本列的寬度，讓後續格子無法接續。 */
static bool stripe_run(struct RfbTilePlan *plan, unsigned x, unsigned y, unsigned w, unsigned h,
                       uint32_t color, bool horizontal) {
  if (!w || !h) return true;
  if (!horizontal) return solid_run(plan, NULL, 0, x, y, w, h, color);
  for (unsigned i = 0; i < plan->bands; ++i) {
    struct RfbBand *band = &plan->solid[i];
    if (band->y == y && band->h == h && band->x + band->w == x && band->color == color) {
      band->w += w;
      return true;
    }
  }
  return append_band(plan, x, y, w, h, color);
}

/* 來源只在預讀區內有效。確認整個矩形可容納後才解碼細節，避免密集頁面重畫前幾格。 */
struct TileSource {
  const uint8_t *data;
  uint32_t bg, fg;
  unsigned count;
  bool raw, colored;
};

static inline void copy_raw(uint32_t *dst, unsigned stride, unsigned tw, unsigned th,
                            const uint8_t *rows) {
  size_t row_bytes = tw * sizeof *dst;
  /* 文字和照片常以原始格傳送。完整列固定為 64 位元組，讓編譯器直接向量搬移。 */
  if (tw == 16) {
    for (unsigned j = 0; j < th; j++)
      __builtin_memcpy(dst + (size_t)j * stride, rows + j * 64, 64);
  } else {
    for (unsigned j = 0; j < th; j++)
      __builtin_memcpy(dst + (size_t)j * stride, rows + j * row_bytes, row_bytes);
  }
}

static inline bool paint_tile(uint32_t *tile, unsigned stride, unsigned tw, unsigned th,
                              const uint8_t *pos, uint32_t bg, uint32_t fg,
                              unsigned count, bool colored) {
  unsigned record_size = colored ? 6 : 2;
  /* 首筆色帶橫跨整列或整欄時，只填兩側背景，保留後續矩形的覆寫順序。 */
  const uint8_t *first = count ? pos + record_size - 2 : NULL;
  if (first && (first[1] >> 4) + 1u == tw) {
    unsigned top = first[0] & 15, end = top + (first[1] & 15) + 1;
    if ((first[0] >> 4) || end > th)
      return false;
    fill(tile, stride, 0, 0, tw, top, bg);
    fill(tile, stride, 0, end, tw, th - end, bg);
  } else if (first && (first[1] & 15) + 1u == th) {
    unsigned left = first[0] >> 4, end = left + (first[1] >> 4) + 1;
    if ((first[0] & 15) || end > tw)
      return false;
    fill(tile, stride, 0, 0, left, th, bg);
    fill(tile, stride, end, 0, tw - end, th, bg);
  } else {
    fill_tile(tile, stride, tw, th, bg);
  }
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
    return true;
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
  return true;
}

static inline bool defer_tile(struct RfbTilePlan *plan, struct TileSource *sources,
                              unsigned x, unsigned y, unsigned w, unsigned h, struct TileSource src,
                              bool wide) {
  if (!src.raw && !src.count)
    return stripe_run(plan, x, y, w, h, src.bg, wide);
  if (src.count == 1) {
    const uint8_t *box = src.data + (src.colored ? 4 : 0);
    unsigned dx = box[0] >> 4, dy = box[0] & 15;
    unsigned sw = (box[1] >> 4) + 1, sh = (box[1] & 15) + 1;
    if (dx + sw > w || dy + sh > h) return false;
    if (sw == w || sh == h) {
      uint32_t color = src.fg;
      if (src.colored) __builtin_memcpy(&color, src.data, sizeof color);
      /* 整格都是前景時，依整個矩形的長軸決定相鄰方向。 */
      if (sw == w && sh == h) return stripe_run(plan, x, y, w, h, color, wide);
      bool horizontal = sw == w;
      unsigned right = dx + sw, bottom = dy + sh;
      return stripe_run(plan, x, y, horizontal ? w : dx, horizontal ? dy : h, src.bg, horizontal) &&
             stripe_run(plan, x + dx, y + dy, sw, sh, color, horizontal) &&
             stripe_run(plan, horizontal ? x : x + right, horizontal ? y + bottom : y,
                        horizontal ? w : w - right, horizontal ? h - bottom : h, src.bg, horizontal);
    }
  }
  if (plan->details == RFB_DETAILS) return false;
  struct RfbDetail *part = &plan->tile[plan->details];
  part->x = x;
  part->y = y;
  part->w = w;
  part->h = h;
  sources[plan->details++] = src;
  return true;
}

/* 兩種輸出共用同一組旗標、顏色繼承和邊界檢查。一般解碼時編譯器可消去色帶分支。 */
static inline __attribute__((always_inline)) bool decode_tiles(
    uint32_t *pixels, unsigned w, unsigned h, unsigned stride,
    RfbInput *input, struct RfbTilePlan *plan, struct TileSource *sources) {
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
        if (!solid_run(plan, pixels, stride, x - solid_width, y, solid_width, th, bg)) return false;
        solid_width = 0;
      }
      if (mode & 1) {
        size_t row_bytes = tw * sizeof *pixels;
        const uint8_t *rows = take(input, row_bytes * th);
        if (!rows)
          return false;
        if (plan) {
          struct TileSource src = {.data = rows, .raw = true};
          if (!defer_tile(plan, sources, x, y, tw, th, src, w >= h)) return false;
        } else {
          copy_raw(pixels + (size_t)y * stride + x, stride, tw, th, rows);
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
      if (mode & 4) {
        const uint8_t *color = take(input, sizeof fg);
        if (!color)
          return false;
        __builtin_memcpy(&fg, color, sizeof fg);
        have_fg = true;
      }
      if (!(mode & 8)) {
        solid_width = tw;
        continue;
      }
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
      if (plan) {
        struct TileSource src = {.data = pos, .bg = bg, .fg = fg, .count = count, .colored = colored};
        if (!defer_tile(plan, sources, x, y, tw, th, src, w >= h)) return false;
      } else if (!paint_tile(pixels + (size_t)y * stride + x, stride, tw, th,
                             pos, bg, fg, count, colored)) {
        return false;
      }
      if (mode & 16)
        have_fg = false;
    }
    if (solid_width && !solid_run(plan, pixels, stride, w - solid_width, y, solid_width, th, bg))
      return false;
  }
  return true;
}

bool rfb_hextile(uint32_t *pixels, unsigned w, unsigned h, unsigned stride,
                RfbInput *input) {
  if (!w || !h || w > 1920 || h > 1200 || stride < w || stride > 1920)
    return false;
  return decode_tiles(pixels, w, h, stride, input, NULL, NULL);
}

size_t rfb_hextile_plan(struct RfbTilePlan *plan, unsigned w, unsigned h,
                        const uint8_t *data, size_t bytes) {
  if (!w || !h || w > 1920 || h > 1200 || bytes < ((w + 15) / 16) * ((h + 15) / 16))
    return 0;
  RfbInput input = {.next = data, .available = bytes};
  return rfb_hextile_plan_input(plan, w, h, &input);
}

size_t rfb_hextile_plan_input(struct RfbTilePlan *plan, unsigned w, unsigned h,
                              RfbInput *input) {
  if (!w || !h || w > 1920 || h > 1200) return 0;
  const uint8_t *start = input->next;
  plan->bands = plan->details = 0;
  struct TileSource sources[RFB_DETAILS];
  if (!decode_tiles(NULL, w, h, 16, input, plan, sources)) return 0;
  for (unsigned i = 0; i < plan->details; ++i) {
    struct RfbDetail *t = &plan->tile[i];
    const struct TileSource *src = &sources[i];
    if (src->raw)
      copy_raw(t->pixels, 16, t->w, t->h, src->data);
    else if (!paint_tile(t->pixels, 16, t->w, t->h, src->data, src->bg, src->fg,
                         src->count, src->colored))
      return 0;
  }
  return (size_t)(input->next - start);
}
