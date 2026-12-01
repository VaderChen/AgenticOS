#include "boot-splash.h"

struct Patch {
  unsigned x, y, width, height;
};
#include "boot-art.h"
extern const uint8_t boot_art[];

static struct BootPanel panel;
static uint32_t native_colors[sizeof colors / sizeof *colors];
static unsigned edge_x[BOOT_W + 1], edge_y[BOOT_H + 1], current;
static uint64_t started;
static bool playing;

static uint32_t component(unsigned v, struct BootChannel c) {
  if (!c.bits || c.bits > 16 || c.offset > 32 - c.bits)
    return 0;
  return ((v * ((1u << c.bits) - 1) + 127) / 255) << c.offset;
}
/* 相同顏色的來源像素一次寫成面板矩形。只修改可見畫面，保留列尾與虛擬頁。 */
static void fill(unsigned x, unsigned y, unsigned w, unsigned h, uint32_t color) {
  for (unsigned row = 0; row < h; row++) {
    uint8_t *p = panel.pixels + (y + row) * panel.stride + (size_t)x * panel.bytes;
    if (panel.bytes == 4 && !((uintptr_t)p & 3)) {
      uint32_t *line = (uint32_t *)p;
      for (unsigned i = 0; i < w; i++)
        line[i] = color;
    } else {
      for (unsigned i = 0; i < w; i++)
        for (unsigned b = 0; b < panel.bytes; b++)
          *p++ = (uint8_t)(color >> (8 * b));
    }
  }
}
static void span(unsigned x, unsigned until, unsigned y, uint32_t color) {
  unsigned l = edge_x[x], r = edge_x[until], t = edge_y[y], b = edge_y[y + 1];
  if (l == r || t == b)
    return;
  switch (panel.rotation) {
  case 90:
    fill(panel.width - b, l, b - t, r - l, color);
    break;
  case 180:
    fill(panel.width - r, panel.height - b, r - l, b - t, color);
    break;
  case 270:
    fill(t, panel.height - r, b - t, r - l, color);
    break;
  default:
    fill(l, t, r - l, b - t, color);
  }
}
static unsigned color_index(const uint8_t *data) {
#if BOOT_INDEX_BYTES == 1
  return data[0];
#else
  return data[0] | ((unsigned)data[1] << 8);
#endif
}
static void draw(struct Patch area, const uint8_t *data) {
  for (unsigned y = area.y; y < area.y + area.height; y++) {
    unsigned x = area.x;
    while (x < area.x + area.width) {
      unsigned begin = x, index = color_index(data);
      do {
        x++;
        data += BOOT_INDEX_BYTES;
      } while (x < area.x + area.width && color_index(data) == index);
      span(begin, x, y, native_colors[index]);
    }
  }
}
void boot_splash_start(const struct BootPanel *target, uint64_t now) {
  playing = false;
  if (!target->pixels || !target->width || !target->height || target->bytes < 2 ||
      target->bytes > 4 || target->stride < (size_t)target->width * target->bytes)
    return;
  panel = *target;
  bool quarter = panel.rotation == 90 || panel.rotation == 270;
  unsigned w = quarter ? panel.height : panel.width, h = quarter ? panel.width : panel.height;
  unsigned dw = w, dh = (uint64_t)w * BOOT_H / BOOT_W;
  if (dh > h) {
    dh = h;
    dw = (uint64_t)h * BOOT_W / BOOT_H;
  }
  for (unsigned x = 0; x <= BOOT_W; x++)
    edge_x[x] = (w - dw) / 2 + (uint64_t)x * dw / BOOT_W;
  for (unsigned y = 0; y <= BOOT_H; y++)
    edge_y[y] = (h - dh) / 2 + (uint64_t)y * dh / BOOT_H;
  for (unsigned i = 0; i < sizeof colors / sizeof *colors; i++) {
    uint32_t c = colors[i];
    native_colors[i] = component(c >> 16, panel.red) | component((c >> 8) & 255, panel.green) |
                       component(c & 255, panel.blue) | component(255, panel.alpha);
  }
  fill(0, 0, panel.width, panel.height, native_colors[0]);
  draw(base, boot_art);
  if (panel.present)
    panel.present();
  current = 0;
  started = now;
  playing = true;
}
bool boot_splash_tick(uint64_t now) {
  if (!playing)
    return false;
  uint64_t frame = (now - started) / BOOT_FRAME_MS;
  if (frame >= BOOT_FRAMES) {
    playing = false;
    return false;
  }
  if (frame != current) {
    size_t offset = (size_t)base.width * base.height + (frame - 1) * motion.width * motion.height;
    draw(motion, boot_art + offset * BOOT_INDEX_BYTES);
    if (panel.present)
      panel.present();
    current = (unsigned)frame;
  }
  return true;
}
unsigned boot_splash_wait(uint64_t now, unsigned normal_ms) {
  if (!playing)
    return normal_ms;
  uint64_t next = started + (current + 1) * BOOT_FRAME_MS;
  if (next <= now)
    return 0;
  return next - now < normal_ms ? (unsigned)(next - now) : normal_ms;
}
