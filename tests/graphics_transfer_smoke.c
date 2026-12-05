/* 走正式的 Vulkan 用戶端路徑，從 Linux 查共享畫格實際駐留的頁面。 */
#define _GNU_SOURCE
#undef NDEBUG
#include "graphics_start_fixture.h"
#include "../linux/graphics/orb-raster.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

enum { W = 960, H = 600, DW = 2 * H, DH = 2 * W };
static uint32_t source[W * H], layer[W * H], reference[DW * DH];

static size_t resident_bytes(const void *pixels) {
  FILE *maps = fopen("/proc/self/maps", "r");
  assert(maps);
  char line[512];
  unsigned long start, end;
  while (fgets(line, sizeof line, maps)) {
    if (sscanf(line, "%lx-%lx", &start, &end) != 2 ||
        (uintptr_t)pixels < start || (uintptr_t)pixels >= end) continue;
    assert(strstr(line, "agenticos-frame"));
    size_t page = (size_t)sysconf(_SC_PAGESIZE), count = (end - start) / page;
    unsigned char *pages = malloc(count);
    assert(pages && !mincore((void *)start, end - start, pages));
    size_t bytes = 0;
    for (size_t i = 0; i < count; i++) if (pages[i] & 1) bytes += page;
    free(pages);
    fclose(maps);
    return bytes;
  }
  abort();
}

static void check_continuous_updates(struct FrameSpec whole, bool orb) {
  struct FrameSpec part = whole;
  part.x = orb ? 324 : 37; part.y = orb ? 530 : 211;
  part.w = orb ? 512 : 26; part.h = orb ? 830 : 35;
  size_t samples = (size_t)part.w * part.h;
  if (orb) {
    part.layer_pixels = 0;
    part.orb = (struct OrbSpec){.cx=480, .cy=300, .span=200, .tick=415,
                                .left=0x2610c6, .middle=0xf83145, .right=0x17fa91};
    struct OrbRaster layout;
    assert(graphics_orb_layout(&part, &layout));
    samples = graphics_orb_samples(&layout);
  }
  graphics_release_transfer();
  const uint32_t *p = graphics_frame(&part, source, layer, NULL, orb);
  uint32_t *expected = malloc(samples * sizeof *expected);
  assert(p && expected);
  memcpy(expected, p, samples * sizeof *expected);
  size_t working = resident_bytes(p);
  graphics_release_transfer();
  p = graphics_frame(&whole, source, layer, NULL, false);
  assert(p && !memcmp(p, reference, sizeof reference));
  size_t full = resident_bytes(p);
  assert(working > 0 && working < full / 2);
  for (unsigned i = 0; i < 150; i++) {
    p = graphics_frame(&part, source, layer, NULL, orb);
    assert(p && !memcmp(p, expected, samples * sizeof *p));
    graphics_idle(10000 + i * 32);
    assert(!memcmp(p, expected, samples * sizeof *p));
    if (!i) assert(resident_bytes(p) == full);
  }
  size_t reduced = resident_bytes(p);
  assert(reduced == working);
  p = graphics_frame(&whole, source, layer, NULL, false);
  assert(p && !memcmp(p, reference, sizeof reference));
  graphics_idle(16000);
  graphics_idle(18000);
  assert(!resident_bytes(p));
  printf("%s連續 150 次，先前全幅 %zu，使用中 %zu，重新全幅一致，待機 0。\n",
         orb ? "光球" : "局部", full, reduced);
  free(expected);
}

static void check_window_interruption(struct FrameSpec whole) {
  graphics_release_transfer();
  const uint32_t *p = graphics_frame(&whole, source, layer, NULL, false);
  assert(p);
  size_t full = resident_bytes(p);
  struct FrameSpec row = whole;
  row.x = 44; row.y = 51; row.w = 7; row.h = 4;
  for (unsigned i = 0; i < 135; i++) {
    if (i == 124) {
      /* 回收期間切回整張畫面，後續小畫格仍可沿用剛擴大的共享空間。 */
      p = graphics_frame(&whole, source, layer, NULL, false);
      assert(p && !memcmp(p, reference, sizeof reference));
      graphics_idle(21000 + i * 32);
      assert(resident_bytes(p) == full);
    }
    p = graphics_frame(&row, source, layer, NULL, false);
    assert(p && !memcmp(p, reference + (size_t)row.y * DW + row.x, row.w * sizeof *p));
    graphics_idle(21001 + i * 32);
    if (i >= 124) assert(resident_bytes(p) == full);
  }
}

static unsigned edge_calls;
static unsigned write_edge(const struct FrameSpec *f, struct GraphicsEdgePatch *patches, unsigned capacity) {
  assert(f->rotation == 90 && capacity);
  ++edge_calls;
  patches[0] = (struct GraphicsEdgePatch){60u | 90u << 16, {0x123456,0x234567,0x345678,0x456789}};
  return 1;
}

static void check_edge_transport(struct FrameSpec f) {
  bool legacy = getenv("AOS_GFX_EDGE_LEGACY") != NULL, applied = true;
  f.x = DW - 2*91 + 1; f.y = 60*2; f.w = 17; f.h = 12;
  const uint32_t *pixels = graphics_frame_edges(&f,source,layer,NULL,write_edge,&applied);
  assert(pixels && applied == !legacy && edge_calls == (legacy ? 0 : 1));
  for (unsigned y = 0; y < f.h; ++y) for (unsigned x = 0; x < f.w; ++x) {
    uint32_t rgb = reference[(f.y+y)*DW+f.x+x];
    if (applied && !x && y < 2) rgb = y ? 0xff234567u : 0xff123456u;
    assert(rgb == pixels[y*f.w+x]);
  }
  puts("已核對 Vulkan 輪廓能力協商、局部輸入偏移與旋轉後的裁切。");
}

int main(void) {
  graphics_test_start(W, H, DW, DH);
  struct FrameSpec f = {.sw = W, .sh = H, .dw = DW, .dh = DH,
                        .rotation = 90, .format = {264, 136, 8, 392}, .bar_height = 26,
                        .layer_pixels = W * H, .w = DW, .h = DH};
  for (unsigned i = 0; i < W * H; i++) {
    source[i] = i % 3 ? 0xfe000000 + i : (i * 7) & 0xffffff;
    layer[i] = (i * 12467u) & 0xffffff;
  }
  const uint32_t *full = graphics_frame(&f, source, layer, NULL, false);
  assert(full);
  memcpy(reference, full, sizeof reference);
  if (getenv("AOS_GFX_EDGE_LEGACY")) {
    check_edge_transport(f);
    graphics_stop();
    return 0;
  }
  size_t active = resident_bytes(full);
  assert(active >= sizeof reference);
  graphics_idle(1000);
  graphics_idle(2999);
  assert(resident_bytes(full) == active);

  f.x = 73; f.y = 201; f.w = 26; f.h = 35;
  for (unsigned i = 0; i < 2; i++) {
    const uint32_t *tile = graphics_frame(&f, source, layer, NULL, false);
    assert(tile);
    for (unsigned y = 0; y < f.h; y++)
      assert(!memcmp(tile + y * f.w, reference + (f.y + y) * DW + f.x, f.w * sizeof *tile));
    if (i == 0) {
      graphics_idle(3000);
      graphics_idle(4999);
      assert(resident_bytes(tile) >= active);
      graphics_idle(5000);
      assert(!resident_bytes(tile));
    } else {
      size_t tile_bytes = resident_bytes(tile);
      assert(tile_bytes > 0);
      if (graphics_supports_tiles()) assert(tile_bytes < active / 8);
      graphics_release_transfer();
      assert(!resident_bytes(tile));
      printf("全幅 %zu 位元組，靜置後 0，重繪局部後 %zu，主動釋放後 0。\n",
             active, tile_bytes);
    }
  }
  /* 待機後直接展開大視窗，第一個局部結果會跨過 4 MiB 的輸出配置門檻。 */
  f.x = 100; f.y = 90; f.w = 900; f.h = 1200;
  const uint32_t *window = graphics_frame(&f, source, layer, NULL, false);
  assert(window);
  size_t window_bytes = resident_bytes(window);
  assert(window_bytes >= (size_t)f.w * f.h * 4 && window_bytes < active);
  for (unsigned y = 0; y < f.h; ++y)
    assert(!memcmp(window + (size_t)y * f.w, reference + (f.y + y) * DW + f.x, f.w * sizeof *window));
  graphics_idle(6000);
  graphics_idle(8000);
  assert(!resident_bytes(window));
  printf("回收後的大視窗共駐留 %zu 位元組，畫素一致，再次待機後 0。\n", window_bytes);
  f.x = f.y = 0; f.w = DW; f.h = DH;
  full = graphics_frame(&f, source, layer, NULL, false);
  assert(full && !memcmp(full, reference, sizeof reference));
  const struct Vertex triangle[] = {{-.8f, -.8f, .3f, {220, 36, 84, 255}},
                                    {.8f, -.8f, .3f, {220, 36, 84, 255}},
                                    {0, .8f, .3f, {220, 36, 84, 255}}};
  uint32_t model[32 * 32];
  const uint32_t *scene = graphics_scene(32, 32, triangle, 3);
  assert(scene && scene[16 * 32 + 16] != scene[0]);
  memcpy(model, scene, sizeof model);
  graphics_release_transfer();
  assert(!resident_bytes(scene));
  scene = graphics_scene(32, 32, triangle, 3);
  assert(scene && !memcmp(scene, model, sizeof model));
  check_continuous_updates(f, false);
  check_continuous_updates(f, true);
  check_window_interruption(f);
  check_edge_transport(f);
  graphics_stop();
  graphics_idle(8000);
  graphics_release_transfer();
  puts("兩次局部更新、恢復後的整張面板與 3D 模型逐像素一致。");
}
