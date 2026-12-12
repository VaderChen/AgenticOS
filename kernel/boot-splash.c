#include "boot-splash.h"
#ifdef __APPLE__
#include <stdlib.h>
#include <string.h>
#endif

struct Patch {
  unsigned x, y, width, height;
};
#include "boot-art.h"
extern const uint8_t boot_art[], boot_art_end[];

struct BootSplash {
  struct BootPanel panel;
  uint32_t native_colors[sizeof colors / sizeof *colors];
  unsigned edge_x[BOOT_W + 1], edge_y[BOOT_H + 1], current;
  uint64_t started;
  bool playing;
};
static struct BootSplash boot;

static uint32_t component(unsigned v, struct BootChannel c) {
  if (!c.bits || c.bits > 16 || c.offset > 32 - c.bits)
    return 0;
  return ((v * ((1u << c.bits) - 1) + 127) / 255) << c.offset;
}
/* 相同顏色的來源像素一次寫成面板矩形。只修改可見畫面，保留列尾與虛擬頁。 */
static void fill(const struct BootPanel *panel, unsigned x, unsigned y, unsigned w, unsigned h, uint32_t color) {
  for (unsigned row = 0; row < h; row++) {
    uint8_t *p = panel->pixels + (y + row) * panel->stride + (size_t)x * panel->bytes;
    if (panel->bytes == 4 && !((uintptr_t)p & 3)) {
      uint32_t *line = (uint32_t *)p;
      for (unsigned i = 0; i < w; i++)
        line[i] = color;
    } else {
      for (unsigned i = 0; i < w; i++)
        for (unsigned b = 0; b < panel->bytes; b++)
          *p++ = (uint8_t)(color >> (8 * b));
    }
  }
}
static void span(const struct BootSplash *s, unsigned x, unsigned until, unsigned y, uint32_t color) {
  unsigned l = s->edge_x[x], r = s->edge_x[until], t = s->edge_y[y], b = s->edge_y[y + 1];
  if (l == r || t == b)
    return;
  const struct BootPanel *panel = &s->panel;
  switch (panel->rotation) {
  case 90:
    fill(panel, panel->width - b, l, b - t, r - l, color);
    break;
  case 180:
    fill(panel, panel->width - r, panel->height - b, r - l, b - t, color);
    break;
  case 270:
    fill(panel, t, panel->height - r, b - t, r - l, color);
    break;
  default:
    fill(panel, l, t, r - l, b - t, color);
  }
}
static unsigned read_u16(const uint8_t *data) {
  return data[0] | ((unsigned)data[1] << 8);
}
#ifdef AGENTICOS_LINUX
static bool (*host_draw)(const struct BootFrameRequest *);
void boot_splash_set_renderer(bool (*renderer)(const struct BootFrameRequest *)) {
  host_draw = renderer;
}
#endif
static bool draw(const struct BootSplash *s, unsigned frame) {
#if defined(AGENTICOS_LINUX) && defined(BOOT_RENDER_SHA256)
  if (host_draw) {
    struct BootFrameRequest request = {s->panel.width, s->panel.height, frame, {0}};
    __builtin_memcpy(request.digest, BOOT_RENDER_SHA256, sizeof request.digest);
    if (host_draw(&request))
      return true;
    host_draw = NULL;
  }
#endif
  if (!frame)
    fill(&s->panel, 0, 0, s->panel.width, s->panel.height, s->native_colors[0]);
  struct Patch area = frame ? motion : base;
  size_t cursor = offsets[frame];
  size_t limit = frame + 1 < BOOT_FRAMES ? offsets[frame + 1] : BOOT_ART_BYTES;
  if (cursor > limit || limit > BOOT_ART_BYTES)
    return false;
  for (unsigned y = area.y; y < area.y + area.height; y++) {
    unsigned x = area.x;
    while (x < area.x + area.width) {
      if (limit - cursor < 4)
        return false;
      unsigned run = read_u16(boot_art + cursor), index = read_u16(boot_art + cursor + 2);
      if (!run || run > area.x + area.width - x || index >= sizeof colors / sizeof *colors)
        return false;
      span(s, x, x + run, y, s->native_colors[index]);
      x += run;
      cursor += 4;
    }
  }
  return cursor == limit;
}
static bool start(struct BootSplash *s, const struct BootPanel *target, uint64_t now) {
  s->playing = false;
  if (!target->pixels || !target->width || !target->height || target->bytes < 2 ||
      target->bytes > 4 || target->stride < (size_t)target->width * target->bytes ||
      (uintptr_t)boot_art_end - (uintptr_t)boot_art != BOOT_ART_BYTES)
    return false;
  s->panel = *target;
  bool quarter = target->rotation == 90 || target->rotation == 270;
  unsigned w = quarter ? target->height : target->width, h = quarter ? target->width : target->height;
  const uint64_t fitted_height = (uint64_t)w * BOOT_H / BOOT_W;
  unsigned dw = fitted_height > h ? (unsigned)((uint64_t)h * BOOT_W / BOOT_H) : w;
  unsigned dh = fitted_height > h ? h : (unsigned)fitted_height;
  for (unsigned x = 0; x <= BOOT_W; x++)
    s->edge_x[x] = (w - dw) / 2 + (unsigned)((uint64_t)x * dw / BOOT_W);
  for (unsigned y = 0; y <= BOOT_H; y++)
    s->edge_y[y] = (h - dh) / 2 + (unsigned)((uint64_t)y * dh / BOOT_H);
  for (unsigned i = 0; i < sizeof colors / sizeof *colors; i++) {
    uint32_t c = colors[i];
    s->native_colors[i] = component(c >> 16, target->red) | component((c >> 8) & 255, target->green) |
                          component(c & 255, target->blue) | component(255, target->alpha);
  }
  if (!draw(s, 0))
    return false;
  if (target->present)
    target->present();
  s->current = 0;
  s->started = now;
  s->playing = true;
  return true;
}
static bool tick(struct BootSplash *s, uint64_t now) {
  if (!s->playing)
    return false;
  uint64_t frame = (now - s->started) / BOOT_FRAME_MS;
  if (frame >= BOOT_FRAMES) {
    s->playing = false;
    return false;
  }
  if (frame != s->current) {
    if (!draw(s, (unsigned)frame)) {
      s->playing = false;
      return false;
    }
    if (s->panel.present)
      s->panel.present();
    s->current = (unsigned)frame;
  }
  return true;
}
void boot_splash_start(const struct BootPanel *target, uint64_t now) {
  start(&boot, target, now);
}
bool boot_splash_tick(uint64_t now) {
  return tick(&boot, now);
}
unsigned boot_splash_wait(uint64_t now, unsigned normal_ms) {
  if (!boot.playing)
    return normal_ms;
  uint64_t next = boot.started + (boot.current + 1) * BOOT_FRAME_MS;
  if (next <= now)
    return 0;
  return next - now < normal_ms ? (unsigned)(next - now) : normal_ms;
}

#ifdef __APPLE__
struct BootSplash *boot_splash_create(const struct BootPanel *target, uint64_t now) {
  struct BootSplash *s = malloc(sizeof *s);
  if (s && !start(s, target, now)) {
    free(s);
    return NULL;
  }
  return s;
}
bool boot_splash_update(struct BootSplash *s, uint64_t now) {
  unsigned previous = s->current;
  return tick(s, now) && s->current != previous;
}
void boot_splash_destroy(struct BootSplash *s) {
  free(s);
}
bool boot_splash_render_frame(struct BootSplash **player, const struct BootPanel *panel,
                              const struct BootFrameRequest *request) {
#ifdef BOOT_RENDER_SHA256
  if (request->width != panel->width || request->height != panel->height ||
      request->frame >= BOOT_FRAMES || memcmp(request->digest, BOOT_RENDER_SHA256, sizeof request->digest))
    return false;
  if (!request->frame) {
    boot_splash_destroy(*player);
    *player = boot_splash_create(panel, 0);
    return *player != NULL;
  }
  if (!*player || (*player)->panel.pixels != panel->pixels || (*player)->panel.stride != panel->stride ||
      (*player)->panel.width != panel->width || (*player)->panel.height != panel->height ||
      request->frame <= (*player)->current)
    return false;
  return boot_splash_update(*player, (uint64_t)request->frame * BOOT_FRAME_MS);
#else
  (void)player;
  (void)panel;
  (void)request;
  return false;
#endif
}
#endif
