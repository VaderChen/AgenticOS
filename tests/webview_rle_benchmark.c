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
/* 畫布兩端同時更新，保留中間的相同背景。以正常接收與 ACK 計算桌面可用的分區。 */
static void sparse_replay(bool delta) {
  enum { W=1920,H=1080,N=W*H,FRAMES=240 };
  uint32_t runs[]={1,3,1,4,32,1,N-68,0,32,1,1,4,1,3};
  int peer=connect_peer();
  wc->allow_delta=true;
  struct WebPacket p={WEB_FRAME|WEB_RLE_FLAG,W,H,sizeof runs};
  deliver(peer,&p,sizeof p);
  deliver(peer,runs,sizeof runs);
  ack(peer);
  if(delta) {
    runs[2]=runs[3]=4;
    p.type|=WEB_RLE_DELTA_FLAG;
    p.bytes-=6*sizeof *runs;
  }
  uint64_t begin=stamp(),pixels=0;
  for(unsigned i=0;i<FRAMES;++i){
    runs[5]=runs[9]=2-i%2;
    deliver(peer,&p,sizeof p);
    deliver(peer,runs+(delta?2:0),p.bytes);
    ack(peer);
    struct LayerPatch parts[GFX_LAYER_PATCH_LIMIT];
    unsigned count=webview_frame_patches(parts,GFX_LAYER_PATCH_LIMIT);
    if (!count) pixels+=webview_frame_damage().count;
    for(unsigned j=0;j<count;++j)pixels+=parts[j].width*parts[j].rows;
    assert(wc->front[2]==runs[5] && wc->front[N-3]==runs[9]);
  }
  uint64_t duration=stamp()-begin;
  for(unsigned i=0;i<N;++i) {
    unsigned edge=i<N/2?i:N-1-i;
    assert(wc->front[i]==(edge==0?3u:edge==1?4u:edge<34?1u:0u));
  }
  printf("分散更新 %s，%.2f 微秒／幀，歷史圖層更新範圍 %llu 像素／幀\n",
         delta?"增量":"完整",(double)duration/(1000*FRAMES),(unsigned long long)(pixels/FRAMES));
  close(peer);
  webview_close();
}
/* 原始畫格沒有舊色段表，單獨量測比對、寫入及產生更新範圍。 */
static void mixed_replay(bool dense) {
  enum { N=1920*1080,FRAMES=240 };
  uint32_t mark[]={N/8,0,32,1,N-2*(N/8)-64,0,32,1,N/8,0};
  uint32_t fill[]={N,0};
  int peer=connect_peer();
  wc->front=calloc(N,sizeof *wc->front);
  assert(wc->front);
  uint64_t begin=stamp(),pixels=0;
  for(unsigned i=0;i<FRAMES;i++) {
    bool changed=false;
    wc->damage_span_count=0;
    wc->frame_damage=(struct WebPixelSpan){0};
    fill[1]=dense && !(i%2);
    bool full=dense || i%2;
    paint_runs(full?fill:mark,full?2:10,0,N,NULL,0,&changed);
    assert(changed && wc->front[N/8]==1-i%2 && wc->front[N/2]==fill[1]);
    struct LayerPatch parts[GFX_LAYER_PATCH_LIMIT];
    unsigned count=webview_frame_patches(parts,GFX_LAYER_PATCH_LIMIT);
    if (!count) pixels+=webview_frame_damage().count;
    for(unsigned j=0;j<count;++j)pixels+=parts[j].width*parts[j].rows;
  }
  printf("原始轉色段 %s %.2f 微秒／幀，%llu 像素／幀\n",dense?"整幀":"局部",
    (double)(stamp()-begin)/(1000*FRAMES),(unsigned long long)(pixels/FRAMES));
  close(peer);
  webview_close();
}
int main(void) {
  mixed_replay(false);
  mixed_replay(true);
  for(unsigned i=0;i<2;i++){
    sparse_replay(i);
    replay(i,3);
    replay(i,1920*16);
    replay(i,1920*1080);
  }
  return 0;
}
