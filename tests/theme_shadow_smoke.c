/* 核對逐點與整列陰影，包含拖曳放開和後端切換後的遮罩快取。 */
#undef NDEBUG
#include "../linux/ui/theme-runtime.h"
#include "../linux/graphics/client.h"
#include "../linux/display/host-display.h"
#include "../linux/ui/font.h"
#include "../linux/ui/surface.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { W=640, H=90 };
static uint8_t pixels[H][W], reference[H][W];
static bool hosted, hardware, video;
enum { BAND_Y=10, BAND_HEIGHT=60 };
static unsigned outer_rows, long_strips, short_retries;
static bool decline_long;
static unsigned strips, declined, corners, corner_fallbacks, bands, band_fallbacks, tall_sides;

bool linux_host_fullscreen_supported(void) { return hosted; }
bool graphics_supports_theme_effects(void) { return hardware; }
bool graphics_supports_video_effects(void) { return video; }
bool linux_layer_dma(void) { return video; }
bool wallpaper_video_owns_dma(void) { return video; }

const uint32_t *graphics_theme_shadow(unsigned radius) {
  static uint32_t samples[(GFX_THEME_SHADOW_RADIUS+GFX_THEME_SHADOW_SPREAD+1) *
                          (GFX_THEME_SHADOW_RADIUS+GFX_THEME_SHADOW_SPREAD+1)];
  if (!hardware) return NULL;
  for (size_t i=0; i<sizeof samples / sizeof *samples; ++i)
    samples[i] = (i+radius)%43;
  return samples;
}

static unsigned backdrop_requests;
static uint32_t transfer[64];

const uint32_t *graphics_theme_backdrop(const uint32_t *samples,unsigned cols,unsigned rows,
                                        unsigned tint,uint8_t opacity) {
  ++backdrop_requests;
  if (!hardware) return NULL;
  assert((cols-2)*(rows-2)<=sizeof transfer / sizeof *transfer);
  for (unsigned y=0; y<rows-2; ++y)
    for (unsigned x=0; x<cols-2; ++x)
      transfer[y*(cols-2)+x]=samples[y*cols+x]^samples[(y+2)*cols+x+2]^tint^opacity;
  return transfer;
}

static void check_panel_backdrop(void) {
  uint32_t grid[24], expected[16];
  for (unsigned i=0; i<24; ++i) grid[i]=i*12345u;
  hosted=hardware=true;
  const uint32_t *first=theme_panel_backdrop(grid,6,4,0x123456,128);
  assert(first && first!=transfer && backdrop_requests==1);
  memcpy(expected,first,8*sizeof *first);
  memset(transfer,0xff,sizeof transfer);
  assert(!memcmp(expected,theme_panel_backdrop(grid,6,4,0x123456,128),8*sizeof *first));
  assert(backdrop_requests==1);
  grid[23]^=1;
  const uint32_t *changed=theme_panel_backdrop(grid,6,4,0x123456,128);
  assert(changed[7]==(expected[7]^1) && backdrop_requests==2);
  theme_panel_backdrop(grid,4,6,0x123456,128);
  /* 標題與另一個面板輪流重繪時，兩份結果都不能指向共用傳輸區。 */
  uint32_t interleaved[8];
  memcpy(interleaved,transfer,sizeof interleaved);
  memset(transfer,0xff,sizeof transfer);
  const uint32_t *repeat=theme_panel_backdrop(grid,6,4,0x123456,128);
  assert(repeat && repeat[7]==(expected[7]^1));
  assert(!memcmp(theme_panel_backdrop(grid,4,6,0x123456,128),interleaved,sizeof interleaved));
  assert(backdrop_requests==3);
  theme_panel_backdrop(grid,4,6,0x123455,128);
  theme_panel_backdrop(grid,4,6,0x123455,127);
  assert(backdrop_requests==5);
  hardware=false;
  assert(!theme_panel_backdrop(grid,4,6,0x123455,127));
  hardware=true;
  assert(theme_panel_backdrop(grid,4,6,0x123455,127) && backdrop_requests==7);
  hosted=false;
  assert(theme_panel_backdrop(grid,4,6,0x123455,127)==transfer && backdrop_requests==8);

  /* 改動每個取樣位置，包含完整向量區塊和最後不足一塊的位置。 */
  hosted=true;
  uint32_t larger[66]={0};
  const unsigned grids[][2]={{8,8},{11,6}};
  for (unsigned g=0; g<sizeof grids / sizeof *grids; ++g) {
    unsigned cols=grids[g][0],rows=grids[g][1];
    assert(theme_panel_backdrop(larger,cols,rows,0,128));
    unsigned requests=backdrop_requests;
    for (unsigned i=0; i<cols*rows; ++i) {
      larger[i]++;
      ++requests;
      assert(theme_panel_backdrop(larger,cols,rows,0,128));
      assert(theme_panel_backdrop(larger,cols,rows,0,128));
      assert(backdrop_requests==requests);
    }
  }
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
  if (y<BAND_Y || y>=BAND_Y+BAND_HEIGHT) ++outer_rows;
  assert(count > 0 && alpha[0] && alpha[count-1]);
  for (int i=0; i<count; ++i)
    if (alpha[i]) linux_blend(x+i,y,rgb,alpha[i]);
}

bool linux_try_blend_single_pass_bitmap(int x,int y,unsigned rgb,const uint8_t *alpha,int w,int h,int pitch) {
  assert((hosted || video) && w>0 && h>0 && pitch>=w);
  bool band=w>GFX_THEME_SHADOW_SPREAD+GFX_THEME_SHADOW_RADIUS;
  if (band) assert(hosted);
  if (w<=GFX_THEME_SHADOW_SPREAD && h>128) {
    assert(hosted);
    ++long_strips;
    if (decline_long) return false;
  } else if (decline_long && h==128) ++short_retries;
  if ((x+y)&1) {
    if (band) ++band_fallbacks;
    ++declined;
    if (w>GFX_THEME_SHADOW_SPREAD) ++corner_fallbacks;
    return false;
  }
  ++strips;
  if (band) ++bands;
  if (h>32) { assert(hosted); ++tall_sides; }
  if (w>GFX_THEME_SHADOW_SPREAD) {
    assert(hosted);
    ++corners;
    for (int row=0; row<h; ++row)
      for (int col=0; col<w; ++col)
        if (alpha[row*pitch+col]) linux_blend(x+col,y+row,rgb,alpha[row*pitch+col]);
  } else {
    for (int row=0; row<h; ++row) linux_blend_row(x,y+row,rgb,alpha+row*pitch,w);
  }
  return true;
}

int main(void) {
  const struct { int x,y,w,h,r; } frames[] = {
    {0,0,3,3,0}, {1,-3,7,9,32}, {2,4,46,23,11}, {-3,7,594,69,32}, {637,80,8,8,4},
    {8,10,4112,43,8}, {9,10,4112,43,8}, {9,10,4113,43,8},
    {12,-105,565,257,13}, {13,-105,565,257,13}, {25,-11,71,113,8}, {7,3,65,35,1}, {18,19,47,14,6}
  };
  for (int phase=0; phase<3; ++phase) {
    hardware = phase == 1;
    /* 每個圓角半徑都涵蓋直邊開始批次處理的前後兩種高度與混色回退。 */
    for (int r=2; r<=GFX_THEME_SHADOW_RADIUS; ++r) {
      for (int i=0; i<4; ++i) {
        int x=9+(i&1), y=7, w=2*r+(i&1), h=2*r+3+(i>>1);
        hosted = video = false;
        memset(pixels,0,sizeof pixels);
        theme_shadow(x,y,w,h,r);
        memcpy(reference,pixels,sizeof reference);
        hosted = true;
        memset(pixels,0,sizeof pixels);
        theme_window_shadow(x,y,w,h,r,false);
        assert(!memcmp(pixels,reference,sizeof pixels));
      }
    }
    for (size_t i=0; i<sizeof frames / sizeof *frames; ++i) {
      int x=frames[i].x, y=frames[i].y, w=frames[i].w, h=frames[i].h, r=frames[i].r;
      hosted = video = false;
      memset(pixels,0,sizeof pixels);
      theme_shadow(x,y,w,h,r);
      memcpy(reference,pixels,sizeof reference);
      for (int backend=0; backend<2; ++backend) {
        hosted = backend == 0;
        video = backend == 1;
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
  }
  /* 高度為奇數時，測試後端只接受其中一條色帶，兩端的回退要各自生效。 */
  for (int x=8; x<=9; ++x) {
    hosted=video=false;
    memset(pixels,0,sizeof pixels);
    theme_shadow(x,BAND_Y,170,BAND_HEIGHT+1,8);
    memcpy(reference,pixels,sizeof reference);
    hosted=true;
    memset(pixels,0,sizeof pixels);
    unsigned accepted=bands, rejected=band_fallbacks;
    theme_shadow(x,BAND_Y,170,BAND_HEIGHT+1,8);
    assert(bands==accepted+1 && band_fallbacks==rejected+1);
    assert(!memcmp(pixels,reference,sizeof pixels));
  }
  /* 整批成功時，色帶兩端也應由圓角遮罩完成，不能再逐列補畫。 */
  hosted=true;
  video=false;
  memset(pixels,0,sizeof pixels);
  outer_rows=0;
  unsigned before=bands;
  theme_shadow(10,BAND_Y,170,BAND_HEIGHT,8);
  assert(bands==before+2 && outer_rows==0);
  /* 同時涵蓋超過快取長度的直邊、最後一列與長條混色被拒絕的情況。 */
  for (int pass=0; pass<2; ++pass) {
    hosted=false;
    memset(pixels,0,sizeof pixels);
    theme_shadow(10,-2048,170,2067,8);
    memcpy(reference,pixels,sizeof reference);
    hosted=true;
    decline_long=pass!=0;
    long_strips=short_retries=0;
    memset(pixels,0,sizeof pixels);
    theme_shadow(10,-2048,170,2067,8);
    assert(!memcmp(pixels,reference,sizeof pixels));
    assert(long_strips==2 && short_retries==(decline_long ? 32u : 0u));
  }
  decline_long=false;
  assert(strips && declined && corners && corner_fallbacks);
  assert(bands && band_fallbacks && tall_sides);
  check_panel_backdrop();
  puts("陰影、拖曳還原、面板背景取樣、GPU 緩衝區重用與回退均已通過。");
  return 0;
}
