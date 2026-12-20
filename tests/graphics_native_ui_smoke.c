/* 使用實際 Vulkan 管線與獨立的 CPU 期望值核對原尺寸視窗更新。
   覆蓋臨界面積、工作組邊界、任意起點、狀態列、無效引用與兩種圖層色序。 */
#undef NDEBUG
#include "../linux/graphics/gpu.h"
#include "../linux/graphics/damage.h"
#include "../linux/graphics/pixels.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WIDTH = 1349, HEIGHT = 1097, BAR = 19, LAYER = 257, GUARD = 64 };
static uint32_t input[WIDTH * HEIGHT + LAYER], output[WIDTH * HEIGHT + GUARD];

static uint32_t source(unsigned x, unsigned y, unsigned refs) {
  unsigned n = y * WIDTH + x;
  if (y < BAR) return 0xff100000u | n;
  if (!refs && n % 19 == 0) return GFX_LAYER_TAG + 1;
  if (refs && n % 7) return GFX_LAYER_TAG + n % (LAYER + 1);
  return n * 0x23705bu & 0xffffffu;
}

static uint32_t color(unsigned i) { return 0xab000000u | ((i * 0x5938c1u) & 0xffffffu); }

static void compare(struct Gpu *gpu, unsigned width, unsigned height, unsigned refs, bool alpha, bool tile) {
  struct FrameSpec f = {.sw=WIDTH, .sh=HEIGHT, .dw=WIDTH, .dh=HEIGHT,
    .format={264,136,8,alpha ? 392 : 0}, .bar_height=BAR,
    .x=7,.y=tile ? 31 : 0,.w=width,.h=height,.layer_pixels=refs ? LAYER : 0,
    .layer_rgba=(refs==2 ? GFX_LAYER_RGBA : 0) | (tile ? GFX_EXACT_SOURCE : 0)};
  struct Region r = tile ? graphics_source_tile(&f) : (struct Region){0,0,WIDTH,HEIGHT};
  for (unsigned y=0; y<r.h; ++y)
    for (unsigned x=0; x<r.w; ++x)
      input[y*r.w+x] = source(x+r.x,y+r.y,refs);
  for (unsigned i=0; i<f.layer_pixels; ++i) input[r.w*r.h+i]=color(i);
  memset(output,0x55,(width*height+GUARD)*sizeof(*output));
  assert(tile ? gpu_compose_tile(gpu,&f,&r,input,output) : gpu_compose(gpu,&f,input,output));
  for (unsigned y=0; y<height; ++y) for (unsigned x=0; x<width; ++x) {
    uint32_t c = source(x+f.x,y+f.y,refs);
    if (refs && c-GFX_LAYER_TAG < LAYER) {
      c = color(c-GFX_LAYER_TAG);
      if (refs==2) c = __builtin_bswap32(c)>>8;
    }
    uint32_t expected = (c & 0xffffffu) | (alpha ? 0xff000000u : 0);
    if (output[y*width+x]!=expected) {
      fprintf(stderr,"%ux%u 位置 %u,%u 預期 %08x 實際 %08x\n",width,height,x,y,expected,output[y*width+x]);
      abort();
    }
  }
  for (unsigned i=0; i<GUARD; ++i) assert(output[width*height+i]==0x55555555u);
}

/* 一起送出大小不同的區塊，核對非零輸入、輸出起點以及來源的額外邊界。 */
static void compare_batch(struct Gpu *gpu, bool exact, bool alpha) {
  const struct Region regions[] = {{21,4,31,25}, {69,40,209,167}, {416,72,9,31}};
  struct FrameSpec f = {.sw=WIDTH,.sh=HEIGHT,.dw=WIDTH,.dh=HEIGHT,.w=WIDTH,.h=HEIGHT,
    .format={264,136,8,alpha ? 392 : 0},.bar_height=BAR,.layer_rgba=exact ? GFX_EXACT_SOURCE : 0};
  struct BatchLayout layout;
  assert(graphics_batch_layout(&f,regions,3,GFX_LARGE_BATCH_MAX_BYTES,&layout));
  assert(layout.input_bytes<=sizeof input && layout.output_bytes+GUARD*4<=sizeof output);
  memset(input,0,layout.input_bytes);
  memset(output,0x55,layout.output_bytes+GUARD*4);
  for (unsigned i=0;i<3;i++) {
    struct Region r=layout.tiles[i].source;
    uint32_t *at=input+layout.tiles[i].input_offset/4;
    for (unsigned y=0;y<r.h;y++)
      for (unsigned x=0;x<r.w;x++) at[y*r.w+x]=source(r.x+x,r.y+y,0);
  }
  assert(gpu_compose_batch(gpu,&f,regions,3,&layout,(const uint8_t *)input,(uint8_t *)output)==GFX_OK);
  for (unsigned i=0;i<3;i++) {
    struct Region r=regions[i];
    uint32_t *at=output+layout.tiles[i].output_offset/4;
    for (unsigned y=0;y<r.h;y++) for (unsigned x=0;x<r.w;x++) {
      uint32_t expected=(source(x+r.x,y+r.y,0)&0xffffffu)|(alpha?0xff000000u:0);
      assert(at[y*r.w+x]==expected);
    }
  }
  for(unsigned i=0;i<GUARD;i++)assert(output[layout.output_bytes/4+i]==0x55555555u);
}

int main(int argc, char **argv) {
  struct Gpu *gpu = gpu_open(argc==2 && !strcmp(argv[1],"--software"));
  assert(gpu);
  const unsigned sizes[][2] = {{127,1040},{128,255},{128,256},{129,257},{321,181},{557,207},
                              {128,1023},{128,1024},{129,1025},{1311,201},{1341,851}};
  unsigned count=0;
  for (unsigned i=0; i<sizeof sizes/sizeof *sizes; ++i)
    for (unsigned refs=0; refs<3; ++refs)
      for (unsigned bits=0; bits<4; ++bits) {
        compare(gpu,sizes[i][0],sizes[i][1],refs,bits&1,bits&2);
        ++count;
      }
  for (unsigned bits=0; bits<4; ++bits) {
    compare_batch(gpu,bits&1,bits&2);
    ++count;
  }
  printf("%s，%u 組原尺寸合成畫素及邊界通過。\n",gpu_name(gpu),count);
  gpu_close(gpu);
}
