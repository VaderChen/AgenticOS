/* 透過接收端實際的通訊端與 ACK，比較相同畫布的局部改色及整張更新。 */
#define main receive_smoke_main
#include "webview_receive_smoke.c"
#undef main
#include <time.h>

static uint64_t stamp(void) {
  struct timespec t;
  assert(clock_gettime(CLOCK_PROCESS_CPUTIME_ID,&t)==0);
  return (uint64_t)t.tv_sec*1000000000+t.tv_nsec;
}
static void replay(bool delta, unsigned width) {
  enum { W=1920,H=1080,N=W*H,FRAMES=256 };
  unsigned left=(N-width)/2;
  const uint32_t base[]={1,3,N-2,1,1,3};
  if(delta && width==N)width-=2;
  const uint32_t blank[]={0,0,N,1};
  const uint32_t mark[]={0,0,left,1,width,2,N-left-width,1};
  const uint32_t fill[]={0,0,N,2};
  const uint32_t reset[]={2,2,N-2,1};
  const uint32_t patch[]={2,2,left-1,1,width,2,N-left-width-1,1};
  const uint32_t change[]={2,2,N-2,2};
  int peer=connect_peer();
  wc->allow_delta=true;
  struct WebPacket p={WEB_FRAME|WEB_RLE_FLAG,W,H,delta?24:8};
  deliver(peer,&p,sizeof p);
  deliver(peer,delta?base:blank+2,p.bytes);
  ack(peer);
  if(delta)p.type|=WEB_RLE_DELTA_FLAG;
  uint64_t begin=stamp(),pixels=0;
  for(unsigned i=0;i<FRAMES;i++){
    const uint32_t *runs=i%2?blank:width==N?fill:mark;
    if(delta)runs=i%2?reset:width==N-2?change:patch;
    p.bytes=(runs==mark||runs==patch?24:8)+(delta?8:0);
    deliver(peer,&p,sizeof p);
    deliver(peer,runs+(delta?0:2),p.bytes);
    ack(peer);
    assert(!wc->failed && wc->front[N/2]==(i%2?1u:2u));
    pixels+=webview_frame_damage().count;
  }
  uint64_t ns=stamp()-begin;
  for(unsigned i=delta;i<N-delta;i++)assert(wc->front[i]==1);
  printf("%s %u px, %.2f us/frame, %llu px/frame\n",delta?"delta":"compact",width,
    (double)ns/(1000*FRAMES),(unsigned long long)(pixels/FRAMES));
  close(peer);
  webview_close();
}
int main(void) {
  for(unsigned i=0;i<2;i++){
    replay(i,3);
    replay(i,1920*16);
    replay(i,1920*1080);
  }
  return 0;
}
