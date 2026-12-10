/* 核對逐點與整列陰影，包含拖曳放開和後端切換後的遮罩快取。 */
#undef NDEBUG
#include "../linux/theme-runtime.h"
#include "../linux/graphics/client.h"
#include "../linux/host-display.h"
#include "../linux/font.h"
#include "../linux/surface.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { W=640, H=90 };
static uint8_t pixels[H][W], reference[H][W];
static bool hosted, hardware;
static unsigned strips, declined;

bool linux_host_fullscreen_supported(void) { return hosted; }
bool graphics_supports_theme_effects(void) { return hardware; }

const uint32_t *graphics_theme_shadow(unsigned radius) {
  static uint32_t samples[(GFX_THEME_SHADOW_RADIUS+GFX_THEME_SHADOW_SPREAD+1) *
                          (GFX_THEME_SHADOW_RADIUS+GFX_THEME_SHADOW_SPREAD+1)];
  if (!hardware) return NULL;
  for (size_t i=0; i<sizeof samples / sizeof *samples; ++i)
    samples[i] = (i+radius)%43;
  return samples;
}

void linux_protect_retained_rect(int x,int y,int w,int h) {
  (void)x; (void)y; (void)w; (void)h;
}

void linux_blend(int x,int y,unsigned rgb,uint8_t alpha) {
  assert(rgb == 0x080b18);
  if (x >= 0 && x < W && y >= 0 && y < H) {
    assert(!pixels[y][x]);
    pixels[y][x] = alpha;
  }
}

void linux_blend_row(int x,int y,unsigned rgb,const uint8_t *alpha,int count) {
  assert(count > 0 && alpha[0] && alpha[count-1]);
  for (int i=0; i<count; ++i)
    if (alpha[i]) linux_blend(x+i,y,rgb,alpha[i]);
}

bool linux_try_blend_bitmap(int x,int y,unsigned rgb,const uint8_t *alpha,int w,int h,int pitch) {
  assert(hosted && w>0 && h>0 && pitch>=w);
  if ((x+y)&1) { ++declined; return false; }
  ++strips;
  for (int row=0; row<h; ++row) linux_blend_row(x,y+row,rgb,alpha+row*pitch,w);
  return true;
}

int main(void) {
  const struct { int x,y,w,h,r; } frames[] = {
    {0,0,3,3,0}, {1,-3,7,9,32}, {2,4,46,23,11}, {-3,7,594,69,32}, {637,80,8,8,4},
    {25,-11,71,113,8}, {7,3,65,35,1}, {18,19,47,14,6}
  };
  for (int phase=0; phase<3; ++phase) {
    hardware = phase == 1;
    for (size_t i=0; i<sizeof frames / sizeof *frames; ++i) {
      int x=frames[i].x, y=frames[i].y, w=frames[i].w, h=frames[i].h, r=frames[i].r;
      hosted = false;
      memset(pixels,0,sizeof pixels);
      theme_shadow(x,y,w,h,r);
      memcpy(reference,pixels,sizeof reference);
      hosted = true;
      for (int pass=0; pass<3; ++pass) {
        bool moving = pass == 1;
        memset(pixels,0,sizeof pixels);
        theme_window_shadow(x,y,w,h,r,moving);
        for (int row=0; row<H; ++row)
          for (int col=0; col<W; ++col) {
            unsigned a = reference[row][col];
            assert(pixels[row][col] == (moving && a <= 3 ? 0 : a));
          }
      }
    }
  }
  assert(strips && declined);
  puts("陰影遮罩分塊、逐列混色、裁切、拖曳與放開後還原均已通過。");
  return 0;
}
