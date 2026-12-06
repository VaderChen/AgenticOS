/* 使用桌面的實際畫布、反鋸齒、圖層與軟體像素解析；不開啟 framebuffer。 */
#undef NDEBUG
#include "../kernel/desktop.c"
#include <assert.h>
#include <string.h>

void occlusion_begin(uint32_t *panel, int w, int h) {
  static Display screen;
  screen = (Display){.pixels = panel, .width = w, .height = h, .stride = w};
  display = &screen;
  width = w;
  height = h - LINUX_STATUS_HEIGHT;
  desktop_bar_height = LINUX_STATUS_HEIGHT;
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
  layer_blended = layer_refresh_pending = false;
  linux_protect_retained_regions();
  retained_damage.count = 0;
  memset(panel, 0, (size_t)w * h * sizeof *panel);
  rect(0, 0, width, height, NAV);
}

void occlusion_present(void) { present_screen(); }
void occlusion_draw_scene(void) { draw(); }
bool occlusion_retained_update(void) { return !dirty && layer_refresh_pending; }
struct ControlRect occlusion_hint_box(enum WinId owner,unsigned title) {
  for (size_t i=0; i<control_hint_count; ++i)
    if (control_hints[i].owner == owner && control_hints[i].title == title)
      return control_hints[i].target;
  return (struct ControlRect){0};
}

void check_retained_layer(uint32_t *panel, int w, int h) {
  const uint32_t before[] = {0x102030, 0x142434, 0x182838, 0x1c2c3c};
  uint32_t after[] = {0xabcdef, 0x445566, 0x778899, 0xaabbcc};
  unsigned count, rgba;
  uint64_t revision, next_revision;
  occlusion_begin(panel, w, h);
  assert(!linux_layer_info(&count, &rgba, &revision) && !revision);
  linux_image_blit(12, 18, 2, 2, before, 2, false);
  assert(linux_layer_info(&count, &rgba, &revision) == before && count == 4 && !rgba && revision);
  dirty = true;
  assert(!linux_refresh_image_layer(before, after, 4));
  dirty = false;
  assert(!linux_refresh_image_layer(before, after, 3));
  assert(!linux_refresh_image_layer(after, after, 4));
  assert(linux_layer_info(&count, &rgba, &next_revision) == before && next_revision == revision);
  linux_blend(12, 18, 0xffffff, 255);
  assert(linux_refresh_image_layer(before, after, 4) && layer_refresh_pending);
  assert(linux_layer_info(&count, &rgba, &next_revision) == after && next_revision != revision);
  assert(linux_display_pixel(12, 18 + LINUX_STATUS_HEIGHT) == 0xffffff);
  assert(linux_display_pixel(13, 18 + LINUX_STATUS_HEIGHT) == after[1]);
  after[1] ^= 0xffffff;
  assert(linux_refresh_image_layer(after, after, 4));
  assert(linux_layer_info(&count, &rgba, &revision) == after && revision != next_revision);
  assert(linux_display_pixel(13, 18 + LINUX_STATUS_HEIGHT) == after[1]);
  linux_image_blit(12, 18, 2, 2, after, 2, false);
  assert(linux_layer_info(&count, &rgba, &next_revision) == after && next_revision != revision);

  for (unsigned mode = 0; mode < 3; mode++) {
    occlusion_begin(panel, w, h);
    linux_image_blit(12, 18, 2, 2, before, 2, false);
    if (mode == 0)
      linux_blend(12, 18, 0xffffff, 128);
    else if (mode == 1)
      linux_blend_row(12, 18, 0xffffff, (const uint8_t[]){128}, 1);
    else
      linux_coverage(12, 18, 0xffffff, UINT64_C(0x00000000ffffffff));
    assert(!linux_refresh_image_layer(before, after, 4) && !layer_refresh_pending);
  }
}

void occlusion_finish(uint32_t *out) {
  activity_finish(canvas, width);
  dirty = false;
  for (unsigned y = 0; y < display->height; ++y)
    for (unsigned x = 0; x < display->width; ++x)
      out[(size_t)y * width + x] = linux_display_pixel(x, y);
}

struct DamageRegions occlusion_take_retained_damage(void) {
  struct DamageRegions damage = retained_damage;
  retained_damage.count = 0;
  return damage;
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
