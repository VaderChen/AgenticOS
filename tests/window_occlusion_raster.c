/* 使用桌面的實際畫布、反鋸齒、圖層與軟體像素解析；不開啟 framebuffer。 */
#undef NDEBUG
#include "../kernel/desktop.c"
#include <assert.h>
#include <string.h>

void occlusion_test_composition(bool begin) {
  if (begin) strcpy(composing,"su3");
  else {
    assert(!strcmp(composing,"su3"));
    desktop_discard_input();
  }
}

void occlusion_begin(uint32_t *panel, int w, int h) {
  static Display screen;
  screen = (Display){.pixels = panel, .width = w, .height = h, .stride = w};
  display = &screen;
  width = w;
  height = h - LINUX_STATUS_HEIGHT;
  desktop_bar_height = LINUX_STATUS_HEIGHT;
  desktop_pixels = canvas = panel + LINUX_STATUS_HEIGHT * w;
  canvas_viewport(0,0,0,0,width,height);
  linux_image_occlusion(0,0,0,0);
  // 比照 bind_linux_display，在換尺寸之前清空舊索引，並按新畫布重建。
  begin_edges();
  unsigned cols = (w + EDGE_TILE - 1) / EDGE_TILE;
  unsigned slots = cols * ((h + EDGE_TILE - 1) / EDGE_TILE);
  if (!tile_index || tile_columns != cols || tile_slots != slots) {
    free(tile_index);
    tile_columns = cols;
    tile_slots = slots;
    tile_index = calloc(tile_slots, sizeof *tile_index);
    assert(tile_index);
  }
  activity_begin(0,false,60000);
  layer = NULL;
  layer_count = layer_rgba = 0;
  layer_blended = layer_refresh_pending = false;
  linux_protect_retained_regions();
  retained_damage.count = 0;
  retained_canvas_written = false;
  memset(panel, 0, (size_t)w * h * sizeof *panel);
  rect(0, 0, width, height, NAV);
}

struct ControlRect occlusion_text_box(enum WinId owner) {
  for (size_t i=0;i<control_hint_count;++i)
    if (control_hints[i].owner==owner && control_hints[i].text) return control_hints[i].target;
  return (struct ControlRect){0};
}
enum CursorShape occlusion_pointer_at(int x,int y) {
  pointer_visible=true;
  pointer_x=x;
  pointer_y=y+desktop_bar_height;
  enum CursorShape shape=desktop_pointer_shape();
  if (shape==POINTER_TEXT) assert(!hovered_control().title);
  return shape;
}

void occlusion_present(void) { present_screen(); }
void occlusion_deliver_messages(void) { deliver_desktop_messages(); }
void occlusion_draw_scene(void) {
  draw();
  layer_refresh_pending = false;
}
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
  linux_image_blit(12, 18, 2, 2, before, 2, false, true);
  assert(linux_layer_info(&count, &rgba, &revision) == before && count == 4 && !rgba && revision);
  dirty = true;
  assert(!linux_refresh_image_layer(before, after, 4));
  dirty = false;
  assert(!linux_refresh_image_layer(before, after, 3));
  assert(!linux_refresh_image_layer(after, after, 4));
  assert(linux_layer_info(&count, &rgba, &next_revision) == before && next_revision == revision);
  linux_blend(12, 18, 0xffffff, 255);
  struct LayerPatch parts[]={{1,1,1,1},{2,1,1,1}};
  assert(linux_refresh_image_patches(before,after,4,1,2,parts,2) && layer_refresh_pending);
  parts[0].first=0; /* 提交時不能再引用呼叫端的暫存。 */
  assert(linux_layer_update().patch_count==2 && linux_layer_update().patches[0].first==1);
  struct LayerUpdate range = linux_layer_update();
  assert(range.base_revision == revision && range.first == 1 && range.end == 3);
  assert(linux_layer_info(&count, &rgba, &next_revision) == after && next_revision != revision);
  assert(linux_display_pixel(12, 18 + LINUX_STATUS_HEIGHT) == 0xffffff);
  assert(linux_display_pixel(13, 18 + LINUX_STATUS_HEIGHT) == after[1]);
  after[1] ^= 0xffffff;
  assert(linux_refresh_image_layer_range(after, after, 4, 0, 1));
  range = linux_layer_update();
  assert(range.base_revision == revision && range.first == 0 && range.end == 3);
  assert(!range.patch_count && !range.patches);
  assert(linux_refresh_image_layer(after, after, 4));
  assert(!linux_layer_update().end);
  assert(linux_layer_info(&count, &rgba, &revision) == after && revision != next_revision);
  assert(linux_display_pixel(13, 18 + LINUX_STATUS_HEIGHT) == after[1]);
  linux_image_blit(12, 18, 2, 2, after, 2, false, true);
  assert(linux_layer_info(&count, &rgba, &next_revision) == after && next_revision != revision);

  for (unsigned mode = 0; mode < 3; mode++) {
    occlusion_begin(panel, w, h);
    linux_image_blit(12, 18, 2, 2, before, 2, false, true);
    if (mode == 0)
      linux_blend(12, 18, 0xffffff, 128);
    else if (mode == 1)
      linux_blend_row(12, 18, 0xffffff, (const uint8_t[]){128}, 1);
    else
      linux_coverage(12, 18, 0xffffff, UINT64_C(0x00000000ffffffff));
    assert(!linux_refresh_image_layer(before, after, 4) && !layer_refresh_pending);
  }

  occlusion_begin(panel,w,h);
  const uint32_t colors[] = {0xff332211,0xffccbbaa,0,0xff778899,0xff030201,0};
  linux_image_blit_scaled(12,18,4,4,before,2,2);
  linux_image_blit_scaled(19,18,5,4,after,2,2);
  linux_image_blit(27,18,2,2,colors,3,true,true);
  assert(linux_layer_info(&count,&rgba,&revision) == before && count == 4 && !rgba);
  unsigned y = 18 + LINUX_STATUS_HEIGHT;
  assert(linux_display_pixel(15,y+3) == before[3]);
  assert(linux_display_pixel(23,y+3) == after[3]);
  assert(linux_display_pixel(27,y) == 0x112233 && linux_display_pixel(28,y+1) == 0x010203);
  dirty = false;
  const uint32_t next[] = {1,2,3,4};
  assert(linux_refresh_image_layer_range(before,next,4,0,1));
  assert(linux_display_pixel(15,y+3) == next[3] && linux_display_pixel(23,y+3) == after[3]);
  linux_image_detach(next);
  assert(!linux_layer_info(&count,&rgba,&revision) && dirty);
}

void check_browser_layer(uint32_t *panel, int w, int h) {
  uint32_t source[] = {0x001122,0x334455,0x667788,0x99aabb};
  unsigned count, rgba;
  uint64_t revision;
  const unsigned y = LINUX_STATUS_HEIGHT;
  const struct DamageRegions changed = {.count=1,.areas={{1,0,1,1}}};
  occlusion_begin(panel,w,h);
  draw_browser_frame(8,6,source,2,2,true);
  const uint32_t *snapshot = linux_layer_info(&count,&rgba,&revision);
  assert(snapshot && snapshot != source && count == 4 && revision && !rgba);
  struct FrameSpec frame = {.sw=w,.sh=h,.dw=w,.dh=h,.layer_pixels=count,.bar_height=y};
  struct DamageHistory history = {0}, reference = {0};
  graphics_damage_from(&history,&frame,panel,snapshot,NULL,NULL,revision);
  graphics_damage_from(&reference,&frame,panel,snapshot,NULL,NULL,revision);
  dirty = false;
  source[1] = 0xabcdef;
  assert(linux_display_pixel(4,y) == 0x334455);
  assert(linux_refresh_browser_frame(source,2,2,&changed));
  struct LayerUpdate update = linux_layer_update();
  assert(update.patch_count==1 && update.patches[0].first==1 && update.patches[0].stride==2);
  assert(update.base_revision == revision && update.first == 1 && update.end == 2 && update.projected);
  source[3] = 0x876543;
  const struct DamageRegions second = {.count=1,.areas={{1,1,1,1}}};
  assert(linux_refresh_browser_frame(source,2,2,&second));
  update = linux_layer_update();
  assert(update.base_revision==revision && update.projected && update.first==1 && update.end==4);
  assert(update.patch_count==2 && update.patches[0].first==1 && update.patches[1].first==3);
  linux_layer_info(&count,&rgba,&revision);
  struct DamageRegions dirty_rects = retained_damage;
  struct Region reported = graphics_damage_with_layer_update(&history,&frame,panel,snapshot,NULL,&dirty_rects,revision,update);
  struct Region compared = graphics_damage_from(&reference,&frame,panel,snapshot,NULL,NULL,revision);
  assert(reported.w && compared.w && reported.x <= compared.x && reported.y <= compared.y);
  assert(reported.x+reported.w >= compared.x+compared.w && reported.y+reported.h >= compared.y+compared.h);
  assert(history.layer[1] == source[1] && history.layer[3] == source[3]);
  assert(linux_refresh_image_layer_range(snapshot,snapshot,count,0,1));
  assert(!linux_layer_update().patch_count && !linux_layer_update().patches);
  assert(!linux_layer_update().projected);
  assert(linux_refresh_browser_frame(source,2,2,&changed));
  assert(!linux_layer_update().projected);
  free(history.screen);
  free(history.layer);
  free(reference.screen);
  free(reference.layer);
  assert(linux_display_pixel(4,y) == 0xabcdef && linux_display_pixel(3,y) == source[0]);
  assert(linux_display_pixel(7,y+3) == source[3]);
  /* 先前半透明繪製依賴來源色，後續畫格需重新混色。 */
  linux_blend(4,0,0xffffff,128);
  assert(!linux_refresh_browser_frame(source,2,2,&changed));
  release_browser_layer();
  assert(!linux_layer_info(&count,&rgba,&revision) && dirty);

  occlusion_begin(panel,w,h);
  draw_browser_frame(2,2,source,2,2,true);
  assert(!linux_layer_info(&count,&rgba,&revision));
  assert(linux_display_pixel(1,y) == source[1]);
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
  retained_canvas_written = false;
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
