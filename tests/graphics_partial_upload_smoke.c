/* 將大範圍局部上傳與完整來源送入同一個 Vulkan 裝置，交替測量並逐像素比對。 */
#undef NDEBUG
#include "../linux/graphics/gpu.h"
#include "../linux/graphics/layer-upload.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

enum { W=960, H=600, COUNT=W*H, START=GFX_LAYER_BLOCK_PIXELS, WIDTH=448, HEIGHT=480,
       LAYERS=START+WIDTH*HEIGHT, ROUNDS=31, REPEAT=6 };
static uint32_t screen[COUNT], colors[LAYERS], input[COUNT+LAYERS], output[2][4*COUNT];

static double micros(void) {
  struct timespec t;
  assert(!clock_gettime(CLOCK_MONOTONIC,&t));
  return t.tv_sec*1e6+t.tv_nsec*.001;
}

static int compare(const void *a,const void *b) {
  double x=*(const double *)a,y=*(const double *)b;
  return (x>y)-(x<y);
}

static void measure(struct Gpu *gpu,unsigned rotation,unsigned rgba,bool scale) {
  bool quarter=rotation%180!=0;
  unsigned factor=scale?2:1;
  struct FrameSpec f={.sw=W,.sh=H,.dw=(quarter?H:W)*factor,.dh=(quarter?W:H)*factor,
    .format={264,136,8,392},.bar_height=28,.layer_pixels=LAYERS,.layer_rgba=rgba};
  struct Region panel=graphics_project(&f,30,10,930,550);
  f.x=panel.x; f.y=panel.y; f.w=panel.w; f.h=panel.h;
  struct FrameSpec packed=f;
  packed.layer_rgba|=GFX_EXACT_SOURCE;
  struct Region tile=graphics_source_tile(&packed);
  struct DamageHistory history={0};
  graphics_damage(&history,&f,screen,colors);
  const struct LayerRow *rows=graphics_layer_rows(&history,&f);
  assert(compact_layer_region(&packed,rows,tile,START));
  packed.layer_pixels=0;
  double times[2][ROUNDS];
  unsigned rounds=rotation||scale?1:ROUNDS;
  unsigned repeat=rounds==1?1:REPEAT;
  for (unsigned i=0;i<rounds+1;++i) {
    for (unsigned j=0;j<2;++j) {
      unsigned compact=(i+j)%2;
      double begin=micros();
      for (unsigned n=0;n<repeat;++n) {
        if (compact) {
          copy_layer_tile(&f,&tile,screen,colors,rows,input);
          assert(gpu_compose_tile(gpu,&packed,&tile,input,output[1]));
        } else {
          memcpy(input,screen,sizeof screen);
          memcpy(input+COUNT,colors,sizeof colors);
          assert(gpu_compose(gpu,&f,input,output[0]));
        }
      }
      if (i) times[compact][i-1]=(micros()-begin)/repeat;
    }
    assert(!memcmp(output[0],output[1],(size_t)f.w*f.h*sizeof(uint32_t)));
  }
  if (rounds>1) {
    for (unsigned i=0;i<2;++i) qsort(times[i],rounds,sizeof(double),compare);
    printf("%s 輸入 %zu → %zu 位元組，耗時中位數 %.2f → %.2f 微秒\n",rgba?"RGBA":"RGB",
           sizeof input,(size_t)tile.w*tile.h*4,times[0][rounds/2],times[1][rounds/2]);
  }
  free(history.screen);
  free(history.layer);
}

int main(void) {
  struct Gpu *gpu=gpu_open(false);
  assert(gpu);
  puts(gpu_name(gpu));
  for (unsigned i=0;i<LAYERS;++i) colors[i]=i*0x5839c1u;
  for (unsigned i=0;i<COUNT;++i) {
    unsigned x=i%W,y=i/W;
    screen[i]=(i*8831u&0xffffffu)|(y<28?0x80000000u:0);
    if (y>=40 && y<40+HEIGHT && x>=100 && x<100+WIDTH)
      screen[i]=GFX_LAYER_TAG+START+(y-40)*WIDTH+x-100;
  }
  screen[103*W+150]=GFX_ORB_PIXEL;
  screen[104*W+160]=GFX_LAYER_TAG+LAYERS;
  for (unsigned rotation=0;rotation<360;rotation+=90)
    for (unsigned scale=0;scale<2;++scale)
      for (unsigned rgba=0;rgba<2;++rgba) measure(gpu,rotation,rgba,scale);
  gpu_close(gpu);
  puts("四種方向、原尺寸與兩倍放大、兩種色序的 Vulkan 輸出一致。");
}
