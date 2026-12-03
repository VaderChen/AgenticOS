/* 使用桌面的實際畫布、反鋸齒、圖層與軟體像素解析；不開啟 framebuffer。 */
#include "../kernel/desktop.c"
#include <assert.h>
#include <string.h>

void occlusion_begin(uint32_t *panel, int w, int h) {
  static Display screen;
  screen = (Display){.pixels = panel, .width = w, .height = h, .stride = w};
  display = &screen;
  width = w;
  height = h - LINUX_STATUS_HEIGHT;
  desktop_pixels = canvas = panel + LINUX_STATUS_HEIGHT * w;
  if (!tile_index) {
    tile_columns = (w + EDGE_TILE - 1) / EDGE_TILE;
    tile_slots = tile_columns * ((h + EDGE_TILE - 1) / EDGE_TILE);
    tile_index = calloc(tile_slots, sizeof *tile_index);
    assert(tile_index);
  }
  begin_edges();
  activity_begin(0);
  layer = NULL;
  layer_count = layer_rgba = 0;
  memset(panel, 0, (size_t)w * h * sizeof *panel);
  rect(0, 0, width, height, NAV);
}

void occlusion_finish(uint32_t *out) {
  activity_finish(canvas, width);
  for (unsigned y = 0; y < display->height; ++y)
    for (unsigned x = 0; x < display->width; ++x)
      out[(size_t)y * width + x] = linux_display_pixel(x, y);
}

uint64_t occlusion_edges_hash(void) {
  uint64_t hash = UINT64_C(14695981039346656037);
  for (unsigned i = 0; i < edge_count; ++i) {
    if (!linux_edge_visible(i)) continue;
    const struct EdgePixel *edge = &edges[i];
    uint32_t quad[4];
    linux_edge_colors(edge, quad);
    hash = (hash ^ ((uint32_t)edge->x << 16 | edge->y)) * UINT64_C(1099511628211);
    for (unsigned q = 0; q < 4; ++q)
      hash = (hash ^ quad[q]) * UINT64_C(1099511628211);
  }
  return hash;
}
