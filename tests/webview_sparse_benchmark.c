/* 重播高彩度畫面中的短區域更新。計時包含定位、分區及封包寫入，
   不含網路、GPU 或顯示端。每組先用正式接收器逐像素比對。 */
#undef NDEBUG
#include "../linux/webview/protocol.h"
#include <assert.h>
#include <stdio.h>
#include <time.h>

enum { WIDTH=1280, HEIGHT=96, PIXELS=WIDTH*HEIGHT, LIMIT=WEB_RAW_DELTA_MAX/4 };
static uint32_t prior[PIXELS],next[PIXELS],packet[LIMIT],decoded[PIXELS];

static __attribute__((noinline)) unsigned encode(void) {
  struct WebPixelSpan spans[WEB_RAW_MAX_SPANS];
  struct WebPixelSpan outer=web_changed_pixels(prior,next,PIXELS);
  unsigned words=0;
  unsigned count=web_split_pixels(prior,next,outer,LIMIT,spans,&words);
  if (!count) return 0;
  assert(words<=LIMIT);
  unsigned pos=0;
  for (unsigned i=0;i<count;i++) {
    packet[pos++]=spans[i].start;
    packet[pos++]=spans[i].count;
    memcpy(packet+pos,next+spans[i].start,spans[i].count*sizeof *packet);
    pos+=spans[i].count;
  }
  assert(pos==words);
  return pos;
}

static void measure(unsigned width) {
  memcpy(next,prior,sizeof prior);
  unsigned lines=width==1 ? 2 : HEIGHT;
  for (unsigned j=0;j<lines;j++) {
    unsigned x=width==WIDTH ? 0 : j*37%(WIDTH-width);
    unsigned at=width==1 ? j*(PIXELS-1) : j*WIDTH+x;
    for (unsigned i=0;i<width;i++) next[at+i]^=0xfabcd;
  }
  unsigned words=encode();
  assert((words==0)==(width==WIDTH));
  if (words) {
    struct WebPixelSpan extent;
    memcpy(decoded,prior,sizeof prior);
    assert(web_apply_raw_spans(decoded,PIXELS,packet,words,&extent)==WEB_SPANS_CHANGED);
    assert(!memcmp(decoded,next,sizeof next));
  }
  enum { ITERATIONS=1500 };
  clock_t start=clock();
  for (unsigned i=0;i<ITERATIONS;i++) {
    __asm__ volatile("":::"memory");
    assert(words==encode());
  }
  printf("%u %u %u %.3f\n",lines,width,words*4,1e6*(clock()-start)/CLOCKS_PER_SEC/ITERATIONS);
}

int main(void) {
  for (unsigned i=0;i<PIXELS;i++) prior[i]=i*234971u;
  const unsigned widths[]={1,2,12,40,160,WIDTH};
  for (unsigned i=0;i<sizeof widths/sizeof *widths;i++) measure(widths[i]);
  return 0;
}
