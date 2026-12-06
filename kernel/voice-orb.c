#include "voice-orb.h"

static int limit(int v, int max) { return v < 0 ? 0 : v > max ? max : v; }
static int absolute(int v) { return v < 0 ? -v : v; }
/* 週期 4096、振幅 64 的定點正弦近似，保留子影格相位。 */
static int wave(int phase) {
  unsigned p = (unsigned)phase & 4095;
  int x = (int)(p & 2047);
  int v = (x * (2048 - x) + 8192) >> 14;
  return p < 2048 ? v : -v;
}
static int ribbon_wave(int phase) {
  unsigned p = (unsigned)phase & 4095;
  int x = (int)(p & 2047);
  int v = (x * (2048 - x) + 512) >> 10;
  return p < 2048 ? v : -v;
}
static int root(unsigned n) {
  unsigned r = 0, bit = 1u << 16;
  while (bit > n)
    bit >>= 2;
  while (bit) {
    if (n >= r + bit) {
      n -= r + bit;
      r = (r >> 1) + bit;
    } else
      r >>= 1;
    bit >>= 2;
  }
  return (int)r;
}
static int haze(int distance, int width) {
  int v = limit(255 - absolute(distance) * 255 / width, 255);
  return v * v / 255;
}
struct Light {
  int r, g, b;
};
static void glow(struct Light *p, int amount, unsigned color) {
  p->r += (int)(color >> 16) * amount / 255;
  p->g += (int)((color >> 8) & 255) * amount / 255;
  p->b += (int)(color & 255) * amount / 255;
}
static int mix(int a, int b, int t) { return a + (b - a) * t / 255; }
static unsigned blend(unsigned a, unsigned b, int t) {
  return (unsigned)mix((a >> 16) & 255, (b >> 16) & 255, t) << 16 |
         (unsigned)mix((a >> 8) & 255, (b >> 8) & 255, t) << 8 |
         (unsigned)mix(a & 255, b & 255, t);
}
/* 一組色票以兩個主色構成；第三色依該時段的亂數平滑加入或淡出。 */
static uint32_t scramble(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352du;
  x ^= x >> 15;
  x *= 0x846ca68bu;
  return x ^ (x >> 16);
}
struct Hues {
  int left, middle, right, third;
};
static struct Hues choose(uint32_t seed, unsigned epoch) {
  uint32_t a = scramble(seed + epoch * 0x9e3779b9u), b = scramble(a + 0xba14u);
  int first = (int)(a & 1023);
  return (struct Hues){first, 570 + (int)(b % 281),
                       240 + (int)((a >> 12) % 241), (b >> 31) ? 255 : 0};
}
static unsigned hue(int angle) {
  static const unsigned wheel[] = {0xff996b, 0xf8cd73, 0x77d492, 0x51d7c4,
                                   0x58ccec, 0x8793ff, 0xc88aeb, 0xf28baa};
  unsigned p = (unsigned)angle & 1023;
  return blend(wheel[p / 128], wheel[(p / 128 + 1) % 8], (int)(p % 128) * 2);
}
static int shift_hue(int a, int b, int t) {
  int delta = ((b - a + 1536) & 1023) - 512;
  return a + delta * t / 255;
}
struct VoicePalette voice_palette(uint64_t elapsed_ms, uint32_t seed) {
  enum { PALETTE_MS = 8580 };
  unsigned epoch = (unsigned)(elapsed_ms / PALETTE_MS);
  int t = (int)(elapsed_ms % PALETTE_MS) * 255 / (PALETTE_MS - 1);
  t = t * t * (765 - 2 * t) / (255 * 255);
  struct Hues a = choose(seed, epoch), b = choose(seed, epoch + 1);
  int base = shift_hue(a.left, b.left, t);
  unsigned left = hue(base), right = hue(base + mix(a.right, b.right, t));
  unsigned accent = hue(base + mix(a.middle, b.middle, t));
  return (struct VoicePalette){
      left, blend(blend(left, right, 128), accent, mix(a.third, b.third, t)),
      right};
}
static unsigned ribbon_light(int y, int center, int fold, int width, int fade,
                             unsigned tint, struct VoicePalette colors) {
  enum { UNIT = 16 };
  struct Light p = {7, 12, 25};
  int distance = y * UNIT - center;
  int gain = fade * limit((92 - absolute(y)) * 10, 255) / 255;
  glow(&p, haze(distance, 52 * UNIT) * gain / 410, tint);
  glow(&p, haze(distance - fold, width) * gain / 295, tint);
  glow(&p, haze(distance - fold + width / 4, 4 * UNIT) * gain / 220, blend(tint, 0xffffff, 72));
  glow(&p, haze(distance + fold, width + 8 * UNIT) * gain / 490, blend(tint, colors.left, 80));
  glow(&p, haze(distance + fold + width / 3, 5 * UNIT) * gain / 445, blend(tint, colors.right, 90));
  return (unsigned)limit(p.r, 255) << 16 | (unsigned)limit(p.g, 255) << 8 |
         (unsigned)limit(p.b, 255);
}
void voice_glow(uint32_t *dst, int stride, int cx, int cy, int span,
                uint64_t elapsed_ms, unsigned level, uint32_t seed, bool rgb, bool is_ribbon) {
  struct VoicePalette colors = voice_palette(elapsed_ms, seed);
  unsigned ice = blend(colors.left, 0xe7f4ff, 110);
  unsigned pearl = blend(colors.middle, 0xcee8f4, 125);
  unsigned rim_color = blend(colors.right, 0xffffff, 60);
  int t = (int)(elapsed_ms % 28160) * 16 / 55, loud = (int)level;
  int radius = 34 + loud / 12;
  enum { RX = 240, RY = 92 };
  int vertical = is_ribbon ? VOICE_RIBBON_HEIGHT : RY;
  int half_height = span * vertical / RX;
  static uint32_t field[2 * RY + 1][2 * RX + 1];
  for (int x = -RX; x <= RX; x++) {
    int ax = absolute(x);
    int fade = limit((235 - ax) * 3, 255);
    if (!fade) {
      for (int j = 0; j <= 2 * RY; j++)
        field[j][x + RX] = ORB_SKY;
      continue;
    }
    int drift = wave(x*8 + t) * (11 + loud / 8) / 64;
    int center = drift + wave(x*16 + t / 2) * 5 / 64 - x / 25;
    int fold = wave(x*8 - 2 * t + 52*16) * (9 + loud / 9) / 64;
    int ripple = wave(x*16 + t);
    int ribbon = 12 + (64 + ripple) / 10 + loud / 10;
    int pos = limit((x + 210) * 510 / 420 + wave(t + x*4) / 2, 510);
    unsigned tint = pos < 255 ? blend(colors.left, colors.middle, pos)
                              : blend(colors.middle, colors.right, pos - 255);
    if (is_ribbon) {
      center = ribbon_wave(x*14 + t) * (22 + loud / 5) / 64 +
               ribbon_wave(x*23 - t / 2 + 880) / 8;
      fold = ribbon_wave(x*16 - t + 1230) * (12 + loud / 8) / 64;
      int fine_width = 192 + (1024 + ribbon_wave(x*16 + t)) / 10 + loud * 16 / 10;
      for (int y = -RY; y <= RY; y++)
        field[y + RY][x + RX] = ribbon_light(y,center,fold,fine_width,fade,tint,colors);
      continue;
    }
    int ember = haze(x + 55 - wave(t) / 3, 38),
        aurora = haze(x - 113 + wave(t + 30*16) / 3, 69);
    int tilt = x / 11;
    for (int y = -RY; y <= RY; y++) {
      struct Light p = {7, 12, 25};
      int mist = haze(y - center, 44 + loud / 7) * fade / 255;
      glow(&p, mist * (34 + loud / 5) / 100, tint);
      int veil = haze(y - center - fold, ribbon) * fade / 255;
      glow(&p, veil * 2 / 3, tint);
      int edge =
          haze(y - center - fold + ribbon / 3, 4 + loud / 20) * fade / 255;
      glow(&p, edge / 3, blend(tint, 0xffffff, 74));
      int tail = haze(y - center + fold + 6, 9) * fade / 255;
      glow(&p, tail / 3, blend(tint, colors.left, 85));
      glow(&p, ember * haze(y - center - fold, 22) / 260, colors.middle);
      glow(&p, aurora * haze(y - center + fold - 7, 29) / 350, colors.right);
      if (ax < 99) {
        int ry = (y - tilt) * 3;
        int e = root((unsigned)(x * x + ry * ry));
        int ring = 62 + wave(t + x*16 / 3) / 25 + loud / 9;
        int halo = haze(e - ring, 24), rim = haze(e - ring, 5);
        int r2 = x * x + y * y;
        glow(&p, halo * (50 + loud / 3) / 100, colors.right);
        glow(&p, rim * 2 / 3, rim_color);
        int coverage =
            limit((radius * radius - r2 + radius) * 255 / (2 * radius), 255);
        if (coverage) {
          struct Light outside = p;
          int depth = radius * radius - r2;
          int z = root((unsigned)(depth > 0 ? depth : 0));
          int light =
              limit((z * 5 - x * 2 - y * 3) * 210 / (radius * 7) + 35, 255);
          int fresnel = (radius - z) * 255 / radius;
          unsigned base =
              blend(0x101a33, blend(colors.left, colors.middle, 100), light);
          p = (struct Light){(int)(base >> 16), (int)((base >> 8) & 255),
                             (int)(base & 255)};
          glow(&p, fresnel * fresnel / 340, ice);
          int band = haze(y + x / 4 - ripple / 25 + radius / 3, 10);
          glow(&p, band * z / (radius * 3), pearl);
          int dx = x + radius / 3, dy = y + radius / 2;
          glow(&p, haze(dx * dx + 2 * dy * dy, radius * radius / 4) / 2, pearl);
          if (y >= tilt)
            glow(&p, halo / 4, colors.right);
          p.r = mix(outside.r, p.r, coverage);
          p.g = mix(outside.g, p.g, coverage);
          p.b = mix(outside.b, p.b, coverage);
        }
      }
      uint32_t r = (uint32_t)limit(p.r, 255), g = (uint32_t)limit(p.g, 255),
               b = (uint32_t)limit(p.b, 255);
      field[y + RY][x + RX] = r << 16 | g << 8 | b;
    }
  }
  /* 無 Vulkan 時以次畫素覆蓋率和平滑取樣消除整數放大的階梯。 */
  for (int j = -half_height; j <= half_height; j++) {
    int fy = RY * 256 + (int)((int64_t)j * (RX * RY * 256) / (span * vertical)), y = fy / 256,
        y1 = y < 2 * RY ? y + 1 : y;
    for (int i = -span; i <= span; i++) {
      int fx = RX * 256 + i * RX * 256 / span, x = fx / 256,
          x1 = x < 2 * RX ? x + 1 : x;
      unsigned top = blend(field[y][x], field[y][x1], fx & 255);
      unsigned low = blend(field[y1][x], field[y1][x1], fx & 255);
      unsigned c = blend(top, low, fy & 255);
      dst[(cy + j) * stride + cx + i] =
          rgb ? ((c & 255) << 16) | (c & 0xff00) | (c >> 16) : c;
    }
  }
}
