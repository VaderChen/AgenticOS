/* 以獨立的逐色頻計算核對 Vulkan 磨砂格點、折射與顆粒。 */
#define _POSIX_C_SOURCE 200809L
#undef NDEBUG
#include "../linux/graphics/gpu.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { W=1920,H=1080,COLS=W/8+3,ROWS=H/8+3 };
static uint32_t input[COLS*ROWS], filtered[COLS*ROWS], output[W*H+16];

static unsigned mix(unsigned a,unsigned b,unsigned weight) {
  unsigned result=0;
  for (unsigned shift=0;shift<24;shift+=8) {
    unsigned x=(a>>shift)&255, y=(b>>shift)&255;
    result|=((x*(255-weight)+y*weight+127)/255)<<shift;
  }
  return result;
}

static int coord(int p,int size,bool refract) {
  if (!refract) return p;
  int other=size-1-p;
  p+=(p<10 ? (10-p)/3 : 0)-(other<10 ? (10-other)/3 : 0);
  return p<0 ? 0 : p>=size ? size-1 : p;
}

static void check(struct Gpu *g,unsigned w,unsigned h,unsigned opacity,bool refract,unsigned loops) {
  const unsigned cols=(w+7)/8+3,rows=(h+7)/8+3;
  struct FrameSpec f={.sw=cols,.sh=rows,.dw=w,.dh=h,.w=w,.h=h,
    .layer_rgba=GFX_THEME_GLASS_PIXELS,
    .orb={.cx=97,.cy=11,.tick=refract,.level=opacity,.left=0xe00391}};
  assert(graphics_theme_effect_frame(&f));
  for(unsigned y=0;y<rows-2;y++) for(unsigned x=0;x<cols-2;x++) {
    unsigned a=y*cols+x, rgb=0;
    for(unsigned s=0;s<24;s+=8) {
      unsigned sum=0;
      for(unsigned j=0;j<3;j++) for(unsigned i=0;i<3;i++)
        sum+=(input[a+j*cols+i]>>s)&255;
      rgb|=(sum/9)<<s;
    }
    filtered[a]=mix(rgb,f.orb.left,opacity);
  }
  memset(output,0xab,(w*h+16)*4);
  assert(gpu_compose(g,&f,input,output));
  for(unsigned y=0;y<h;y++) for(unsigned x=0;x<w;x++) {
    unsigned u=coord(x,w,refract), v=coord(y,h,refract), k=v/8*cols+u/8;
    unsigned top=mix(filtered[k],filtered[k+1],u%8*32);
    unsigned bottom=mix(filtered[k+cols],filtered[k+cols+1],u%8*32);
    unsigned rgb=mix(top,bottom,v%8*32);
    unsigned seed=(x+f.orb.cx)*0x85ebca6bu ^ (y+f.orb.cy)*0xc2b2ae35u;
    unsigned grain=(seed^(seed>>16))&3;
    if(refract && grain!=1) rgb=mix(rgb,grain ? 0xffffff : 0,3);
    if(output[y*w+x]!=rgb) {
      fprintf(stderr,"%ux%u (%u,%u) 預期 %06x，實際 %08x\n",w,h,x,y,rgb,output[y*w+x]);
      abort();
    }
  }
  for(unsigned i=0;i<16;i++) assert(output[w*h+i]==0xababababu);
  if(!loops) return;
  struct timespec start,end;
  clock_gettime(CLOCK_MONOTONIC,&start);
  for(unsigned i=0;i<loops;i++) assert(gpu_compose(g,&f,input,output));
  clock_gettime(CLOCK_MONOTONIC,&end);
  printf("%ux%u 折射=%d %.1f 微秒\n",w,h,refract,
         ((end.tv_sec-start.tv_sec)*1e6+(end.tv_nsec-start.tv_nsec)/1e3)/loops);
}

int main(int argc,char **argv) {
  struct Gpu *g=gpu_open(argc>1 && !strcmp(argv[1],"--software"));
  assert(g);
  puts(gpu_name(g));
  unsigned seed=127;
  for(unsigned i=0;i<COLS*ROWS;i++) {
    seed=1664525u*seed+1013904223u;
    input[i]=seed;
  }
  const unsigned sizes[][2]={{1,1},{2,7},{8,8},{9,10},{16,17},{31,33},{641,37},{900,181}};
  for(unsigned r=0;r<2;r++)
    for(unsigned i=0;i<sizeof sizes/sizeof *sizes;i++)
      for(unsigned opacity=0;opacity<=255;opacity+=51)
        check(g,sizes[i][0],sizes[i][1],opacity,r,0);
  if(argc>1 && !strcmp(argv[1],"--bench"))
    for(unsigned r=0;r<2;r++) {
      check(g,900,360,142,r,200);
      check(g,W,H,142,r,100);
    }
  puts("磨砂混色、折射、顆粒與輸出邊界通過");
  gpu_close(g);
}
