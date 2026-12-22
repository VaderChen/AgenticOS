#!/bin/sh
# 在 Mac 上使用正式的面板提交與裁切程式碼，替換只有 Linux 提供的傳輸介面。
set -eu
cd "$(dirname "$0")/../.."
work=$(mktemp -d "${TMPDIR:-/tmp}/aos-panel-input.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
client=linux/graphics/client.c
{
cat <<'C'
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "client.h"
#include "damage.h"
#include "pixels.h"
enum { W=64,H=48,N=W*H };
static uint32_t storage[2*N],screen[N],other[N];
static unsigned copies,reply;
static int connection, startup_memory=-1;
static bool transfer_released, supports_packed_output, supports_edges, supports_color_filters;
static bool supports_warmth, supports_exact_source=true, supports_ui_panel;
static struct { size_t end; } retained;
static bool receive(void *p,size_t n,int ms) {
  assert(n==4 && ms>0);
  memcpy(p,&reply,4);
  return true;
}
static void *copy(void *dst,const void *src,size_t bytes) {
  if (dst==storage) ++copies;
  return memcpy(dst,src,bytes);
}
bool graphics_dma_active(void) {return true;}
bool graphics_supports_wallpaper_upload(void) {return true;}
#undef memcpy
#define memcpy copy
#define send(fd,p,n,flags) (n)
#define fallocate(...) 0
#define transfer_failed() abort()
#define record_transfer(r,n,end) ((void)(end))
#define count_transfer(...) ((void)0)
#define mark_transfer(...) ((void)0)
#define copy_layer_tile(...) abort()
#define submit_wallpaper(...) true
C
sed -n '/^static uint8_t \*shared;/,/^static size_t capacity;/p
/^bool graphics_upload_wallpaper(/,/^}/p
/^enum LayerPacking /,/^bool graphics_frame_dma_panel(/p
/^bool graphics_frame_dma_panel(/,/^}/ { /^bool graphics_frame_dma_panel(/!p; }' "$client"
cat <<'C'
static void check(struct FrameSpec f,const uint32_t *source,bool unchanged,unsigned expected) {
  copies=0;
  assert(graphics_frame_dma_panel(&f,source,unchanged)==(reply==GFX_OK));
  assert(copies==expected);
  if (!reply && f.w==f.dw && f.h==f.dh) assert(!memcmp(storage,source,sizeof screen));
}
int main(void) {
  shared=(uint8_t *)storage;
  capacity=sizeof storage;
  for (unsigned i=0;i<N;++i) {screen[i]=i;other[i]=N-i;}
  struct FrameSpec f={.sw=W,.sh=H,.dw=W,.dh=H,.w=W,.h=H,.layer_pixels=N};
  check(f,screen,true,1);
  check(f,screen,true,0);
  screen[54]++;
  check(f,screen,false,1);
  check(f,other,true,1);
  f.sw=H; f.sh=W;
  check(f,other,true,1);
  f.h=12;
  check(f,other,true,1);
  f.h=H;
  check(f,other,true,1);
  check(f,other,true,0);
  assert(graphics_upload_wallpaper(screen,W,H,0,N));
  check(f,other,true,1);
  reply=GFX_DMA_UNSUPPORTED;
  check(f,other,true,0);
  reply=GFX_OK;
  check(f,other,true,1);
  puts("面板輸入重用、內容更新、來源替換、尺寸變更、區域更新、共享區覆寫及失敗回退通過");
}
C
} > "$work/check.c"
cc -O2 -std=c11 -Wl,-dead_strip -iquote linux/graphics "$work/check.c" linux/graphics/damage.c -o "$work/check"
"$work/check"
