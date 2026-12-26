#!/bin/sh
# 比對逐點與批次混色，包含截斷的線段、主題切換與原生端拒絕遮罩的情況。
set -eu
cd "$(dirname "$0")/../.."
work=$(mktemp -d "${TMPDIR:-/tmp}/aos-widget-line.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
{
cat <<'C'
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static bool hosted, reject;
static unsigned tint, batches;
static int origin;
static uint8_t pixels[64][384];
static bool linux_host_fullscreen_supported(void) { return hosted; }
static unsigned theme_resolve(unsigned color) { return color ^ tint; }
static void linux_blend(int x,int y,unsigned color,uint8_t a) {
  assert(color == (0x554433u ^ tint));
  x -= origin;
  y -= origin;
  if ((unsigned)y<64 && (unsigned)x<384)
    pixels[y][x] = (pixels[y][x]*(255-a) + 255*a + 127)/255;
}
static bool linux_try_blend_single_pass_bitmap(int x,int y,unsigned rgb,const uint8_t *mask,int w,int h,int pitch) {
  if (reject) return false;
  ++batches;
  for (int j=0;j<h;++j)
    for (int i=0;i<w;++i)
      if (mask[j*pitch+i]) linux_blend(x+i,y+j,rgb,mask[j*pitch+i]);
  return true;
}
C
sed -n '/^struct AaMask {/,/^void ds_hud_corners/{ /^void ds_hud_corners/!p; }' linux/shell/desktop-design.c
cat <<'C'
static void check(float x0,float y0,float x1,float y1,float width,uint8_t alpha,bool grip) {
  static struct LineCache line;
  static uint8_t ref[64][384];
  for (int run=0;run<3;run++) {
    tint=run*123;
    for (int pass=0;pass<2;pass++) {
      memset(pixels,13,sizeof pixels);
      hosted=pass;
      reject=run==2;
      batches=0;
      if (grip) draw_resize_grip(x0,y0,0x554433);
      else if (hosted) cached_line(&line,x0,y0,x1,y1,width,0x554433,alpha);
      else ds_aa_line(x0,y0,x1,y1,width,0x554433,alpha);
      if (!pass) memcpy(ref,pixels,sizeof ref);
      else {
        assert(!memcmp(ref,pixels,sizeof ref));
        if (reject || x1-x0>320) assert(!batches);
        else assert(batches==1);
      }
    }
  }
}
int main(void) {
  for (origin=-256; origin<=4096; origin+=31) {
    check(origin+35,origin+35,0,0,0,0,true);
    check(origin+4,origin+3,0,0,0,0,true);
    check(origin-3,origin+21,origin+241,origin+21,1.7f,255,false);
    check(origin+1,origin+33.625f,origin+24,origin+4.25f,1.7f,255,false);
    check(origin+2,origin+3,origin+2,origin+3,1.3f,180,false);
    check(origin+2,origin+3,origin+372,origin+52,2.5f,128,false);
  }
  puts("小工具握把、折線、色彩切換、遮罩回退及裁切比對通過");
}
C
} >"$work/main.c"
cc -O2 -Wall -Wextra -Werror "$work/main.c" -lm -o "$work/check"
"$work/check"
