/* 核對每一個反鋸齒取樣，包含四角鏡射、純色內部與被裁切的圖形。 */
#undef NDEBUG
#include "../linux/shell/windows.h"
#include "../linux/display/host-display.h"
#include "../linux/ui/controls.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { W = 167, H = 149, COLOR = 0x16a1cd };
static bool hosted, average, allow_bitmap;
static unsigned bitmaps;
static int declined_corner = -1;
static unsigned attempts;
bool linux_coverage_uses_average(void) { return average; }
bool linux_host_fullscreen_supported(void) { return hosted; }
static uint64_t masks[H][W];
static void paint(int x, int y, uint64_t mask) {
  if ((unsigned)x >= W || (unsigned)y >= H) return;
  assert(!(masks[y][x] & mask));
  masks[y][x] |= mask;
}
void rect(int x, int y, int w, int h, uint32_t color) {
  assert(color == COLOR);
  for (int j = 0; j < h; ++j)
    for (int i = 0; i < w; ++i) paint(x + i, y + j, UINT64_MAX);
}
void linux_coverage(int x, int y, unsigned color, uint64_t samples) {
  assert(color == COLOR);
  paint(x, y, samples);
}

void linux_blend_row(int x,int y,unsigned color,const uint8_t *alpha,int count) {
  assert(color==COLOR && average && hosted);
  for (int col=0; col<count; ++col) {
    unsigned a=alpha[col], hits=(a*64+127)/255;
    assert(a==(hits*255+32)/64);
    if (hits) paint(x+col,y,UINT64_MAX >> (64-hits));
  }
}

bool linux_try_blend_single_pass_bitmap(int x,int y,unsigned color,const uint8_t *alpha,int w,int h,int pitch) {
  if (!allow_bitmap || (int)(attempts++ % 4) == declined_corner) return false;
  ++bitmaps;
  for (int row=0; row<h; ++row) linux_blend_row(x,y+row,color,alpha+row*pitch,w);
  return true;
}

static uint64_t expected(int x, int y, int w, int h, int r) {
  if (x < 0 || y < 0 || x >= w || y >= h) return 0;
  if (r < 1 || r > w / 2 || r > h / 2) return UINT64_MAX;
  if ((x >= r && x < w - r) || (y >= r && y < h - r)) return UINT64_MAX;
  int cx = 16 * (x < r ? r : w - r), cy = 16 * (y < r ? r : h - r);
  uint64_t mask = 0;
  for (int j = 0; j < 8; ++j)
    for (int i = 0; i < 8; ++i) {
      int dx = 16 * x + 2 * i + 1 - cx, dy = 16 * y + 2 * j + 1 - cy;
      if (dx * dx + dy * dy <= r * r * 256) mask |= UINT64_C(1) << (j * 8 + i);
    }
  return mask;
}
static void check(int left, int top, int w, int h, int r) {
  memset(masks, 0, sizeof masks);
  rounded(left, top, w, h, r, COLOR);
  for (int y = 0; y < H; ++y)
    for (int x = 0; x < W; ++x)
      if (average)
        assert(__builtin_popcountll(masks[y][x]) == __builtin_popcountll(expected(x-left,y-top,w,h,r)));
      else assert(masks[y][x] == expected(x-left,y-top,w,h,r));
}

static void check_opaque(struct ControlRect cover) {
  const int left = -3, top = 8, w = 101, h = 76, r = 13;
  memset(masks, 0, sizeof masks);
  rounded_behind(left,top,w,h,r,COLOR,&cover);
  for (int y = 0; y < H; ++y)
    for (int x = 0; x < W; ++x) {
      bool skipped = x >= cover.x && x < cover.x+cover.w && y >= cover.y && y < cover.y+cover.h &&
                     y >= top+r && y < top+h-r;
      uint64_t want = skipped ? 0 : expected(x-left,y-top,w,h,r);
      if (average) assert(__builtin_popcountll(masks[y][x])==__builtin_popcountll(want));
      else assert(masks[y][x]==want);
    }
}

static void check_scrolled_card(int x,int y,int w,int h,int radius) {
  struct ControlRect opaque = {x+1,y+radius,w-2,h-2*radius};
  memset(masks,0,sizeof masks);
  rounded_behind(x,y,w,h,radius,COLOR,&opaque);
  unsigned saved = 0;
  for (int j=0; j<H; ++j)
    for (int i=0; i<W; ++i) {
      uint64_t outer = expected(i-x,j-y,w,h,radius);
      if (masks[j][i] == outer) continue;
      /* 每個省掉的底色像素都必須被內層完整覆蓋，包含裁切到邊界的卡片。 */
      assert(masks[j][i] == 0 && outer == UINT64_MAX);
      assert(expected(i-x-1,j-y-1,w-2,h-2,radius-1) == UINT64_MAX);
      ++saved;
    }
  assert(saved > 0);
}

int main(void) {
  check_scrolled_card(7,13,90,72,9);
  check_scrolled_card(-20,-4000,140,4200,12);
  check_scrolled_card(30,-4200,170,4270,1);
  check_opaque((struct ControlRect){9,19,63,54});
  check_opaque((struct ControlRect){-20,0,160,120});
  check_opaque((struct ControlRect){0,0,0,0});
  check_opaque((struct ControlRect){130,25,14,12});
  for (int r = 1; r <= 93; ++r) {
    hosted = false;
    check(3, 2, 2 * r, 2 * r, r);
    hosted = true;
    check(3, 2, 2 * r, 2 * r, r);
    check(7, 9, 2 * r + 13, 2 * r + 7, r);
  }
  check_opaque((struct ControlRect){9,19,63,54});
  average = true;
  for (int r=1; r<=32; ++r) {
    allow_bitmap=false;
    check(-5,-7,2*r+5,2*r+8,r);
    unsigned before=bitmaps;
    allow_bitmap=true;
    check(3,2,2*r,2*r,r);
    check(-5,-7,2*r+5,2*r+8,r);
    check(W-r,H-r,2*r+4,2*r+3,r);
    assert(bitmaps==before+12);
  }
  check_opaque((struct ControlRect){9,19,63,54});
  check_opaque((struct ControlRect){-20,0,160,120});
  for (declined_corner=0; declined_corner<4; ++declined_corner) {
    attempts=0;
    check(3,2,77,63,12);
  }
  declined_corner=-1;
  allow_bitmap=average=false;
  check(-51, -53, 193, 179, 83);
  check(65, 63, 198, 205, 93);
  check(4, 19, 31, 3, 3);
  check(-3, 0, 0, 11, 0);
  check(15, 16, 25, 10, -1);
  puts("半徑 1 至 93 的取樣逐位元一致。四角遮罩、個別圓角回退與捲動卡片的覆蓋率一致。");
}
