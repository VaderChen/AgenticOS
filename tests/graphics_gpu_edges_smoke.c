/* 逐像素核對 Vulkan 輪廓與面板軟體查表的結果。 */
#undef NDEBUG
#include "../linux/graphics/damage.h"
#include "../linux/graphics/gpu.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { SW = 112, SH = 87, LAYERS = 64, LIMIT = SW * SH };
static uint32_t source[LIMIT], layer[LAYERS];
static struct GraphicsEdgePatch patches[LIMIT];
static unsigned slots[LIMIT], edges;

static uint32_t panel_color(uint32_t rgb, struct PixelFormat format) {
  const uint32_t field[] = {format.blue, format.green, format.red, format.alpha};
  uint32_t panel = 0;
  for (unsigned i = 0; i < 4; ++i) {
    unsigned bits = field[i] & 15;
    unsigned channel = i == 3 ? 255u : (rgb >> (i * 8)) & 255;
    if (bits) panel |= (channel >> (8 - bits)) << (field[i] >> 4);
  }
  return panel;
}

static void check(struct Gpu *gpu, struct FrameSpec f, unsigned sx, unsigned sy, bool tile) {
  struct Region input = tile ? graphics_source_tile(&f) : (struct Region){0, 0, SW, SH};
  size_t source_words = (size_t)input.w * input.h + LAYERS, bytes = (size_t)f.w * f.h * 4;
  uint32_t *data = malloc(source_words * 4 + edges * sizeof *patches);
  uint32_t *expected = malloc(bytes), *actual = malloc(bytes);
  assert(data && expected && actual);
  for (unsigned y = 0; y < input.h; ++y)
    memcpy(data + y * input.w, source + (input.y+y)*SW+input.x, input.w * 4);
  memcpy(data + (size_t)input.w * input.h, layer, sizeof layer);
  memcpy(data + source_words, patches, edges * sizeof *patches);
  uint32_t flags = f.layer_rgba & GFX_OUTPUT_COLOR_MASK;
  struct FrameSpec original = f;
  original.layer_rgba &= GFX_LAYER_RGBA;
  if (flags) original.format = (struct PixelFormat){0x108,0x88,8,0x188};
  assert(tile ? gpu_compose_tile(gpu,&original,&input,data,expected) : gpu_compose(gpu,&original,data,expected));
  if (flags) for (size_t i = 0; i < (size_t)f.w*f.h; ++i)
    expected[i] = panel_color(graphics_adjust_rgb(expected[i]&0xffffffu,flags),f.format);
  assert(gpu_compose_edges(gpu,&f,tile ? &input : NULL,data,actual,edges));
  unsigned width = SW * sx, height = SH * sy;
  for (unsigned y = f.y; y < f.y + f.h; ++y) for (unsigned x = f.x; x < f.x + f.w; ++x) {
    unsigned u = f.rotation == 90 ? y : f.rotation == 180 ? width-1-x :
                 f.rotation == 270 ? width-1-y : x;
    unsigned v = f.rotation == 90 ? height-1-x : f.rotation == 180 ? height-1-y :
                 f.rotation == 270 ? x : y;
    unsigned edge = slots[v/sy*SW+u/sx];
    if (edge) {
      unsigned quadrant = (v%sy >= sy/2 ? 2u : 0u) + (u%sx >= sx/2 ? 1u : 0u);
      uint32_t color = graphics_adjust_rgb(patches[edge-1].rgb[quadrant],flags);
      expected[(size_t)(y-f.y)*f.w+x-f.x] = panel_color(color,f.format);
    }
  }
  assert(!memcmp(expected,actual,bytes));
  free(data);
  free(expected);
  free(actual);
}

int main(void) {
  assert(graphics_adjust_rgb(0xffffffu,graphics_color_flags(COLOR_FILTER_OFF,100))==0xffd16eu);
  assert(graphics_adjust_rgb(0,graphics_color_flags(COLOR_FILTER_INVERT,100))==0xffd16eu);
  struct Gpu *gpu = gpu_open(true);
  assert(gpu);
  for (unsigned x = 0; x < LAYERS; ++x) layer[x] = x*2053u+33;
  for (unsigned i = 0; i < LIMIT; ++i) {
    unsigned x=i%SW,y=i/SW;
    source[i] = y < 18 ? 0x80000000u | (i & 0x7f7f7fu) :
                i%6 ? (i*127793u & 0xffffffu) : 0xfe000000u | (i%LAYERS);
    if ((x + 2*y)%3) continue;
    struct GraphicsEdgePatch patch = {x | y<<16,{0x987ea1,0x173549,0xccbd26,0xf13b51}};
    for (unsigned q=0; q<4; ++q) patch.rgb[q] ^= i;
    patches[edges++] = patch;
    slots[i] = edges;
  }
  const struct PixelFormat formats[] = {
      {0x108,0x88,8,0x188}, {0xb5,0x56,5,0}, {8,0x88,0x108,0}};
  unsigned checks = 0;
  for (unsigned rotation=0; rotation<360; rotation+=90)
    for (unsigned i=0; i<sizeof formats/sizeof *formats; ++i)
      for (unsigned sy=2; sy<=4; sy+=2)
       for (unsigned filter=0; filter<COLOR_FILTER_COUNT; ++filter)
        for (unsigned warmth=0; warmth<=100; warmth+=50) {
        const bool turned = rotation%180 != 0;
        struct FrameSpec f = {.sw=SW,.sh=SH,.dw=turned?SH*sy:SW*2,.dh=turned?SW*2:SH*sy,
                              .rotation=rotation,.format=formats[i],.bar_height=18,
                              .layer_pixels=LAYERS,.layer_rgba=GFX_LAYER_RGBA|graphics_color_flags(filter,warmth)};
        f.w = f.dw;
        f.h = f.dh;
        check(gpu,f,2,sy,false);
        f.x = 3; f.y = 9; f.w = 107; f.h = 77;
        check(gpu,f,2,sy,true);
        f.x = f.dw - 1; f.y = f.dh - 1; f.w = f.h = 1;
        check(gpu,f,2,sy,true);
        checks += 3;
      }
  printf("%s 的 %u 組全幅、局部、單畫素輪廓與色彩調整均與軟體逐像素一致。\n", gpu_name(gpu), checks);
  gpu_close(gpu);
}
