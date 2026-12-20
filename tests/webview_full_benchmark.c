#define main receive_main
/* 已收齊兩張同尺寸畫格。比較連續更新與分區更新的偵測、合成範圍及歷史同步。 */
#include "webview_receive_smoke.c"
#undef main
#include <time.h>
enum { W=960,H=600,N=W*H,FRAMES=180 };
static uint32_t buffers[2][N],canvas[N];
static double now_cpu(void) {
  struct timespec t;
  assert(!clock_gettime(CLOCK_PROCESS_CPUTIME_ID,&t));
  return t.tv_sec*1000000.0+t.tv_nsec*.001;
}
static double replay_full(int mode,bool fast) {
  struct FrameSpec f={.sw=W,.sh=H,.dw=W,.dh=H,.layer_pixels=N};
  struct DamageHistory d={0};
  const struct DamageRegions source={0};
  struct DamageRegions out={0};
  struct LayerPatch parts[GFX_LAYER_PATCH_LIMIT];
  wc->frame_width=wc->header.x=W;
  wc->frame_height=wc->header.y=H;
  wc->header.type=WEB_FRAME;
  for (unsigned i=0;i<N;i++) {
    unsigned x=i%W,y=i/W;
    canvas[i]=GFX_LAYER_TAG+i;
    buffers[0][i]=i;
    bool bands=(y>=8 && y<238 && x>=81 && x<89) || (y>=336 && y<592 && x>=529 && x<537);
    unsigned margin=mode==3?320:160;
    bool pane=y>=8 && y<592 && x>=margin && x<W-margin;
    bool columns=(x>=8 && x<16) || (x>=W-16 && x<W-8);
    buffers[1][i]=i^(mode==5 ? columns : mode>=3 ? pane : mode==2 ? bands : mode==1 || (x>=64 && x<448 && y>=8 && y<56) || (x>=512 && x<896 && y>=544 && y<592));
  }
  graphics_damage_refresh(&d,&f,canvas,buffers[0],1,(struct LayerUpdate){0});
  double start=now_cpu();
  for(unsigned i=0;i<FRAMES;i++) {
    wc->front=buffers[i%2];wc->back=buffers[1-i%2];wc->damage_span_count=0;wc->strided_damage=false;
    if(fast) assert(full_frame_changed());
    else wc->frame_damage=web_changed_pixels(wc->front,wc->back,N);
    unsigned n=webview_frame_patches(parts,GFX_LAYER_PATCH_LIMIT);
    if (fast && mode>=2) {
      unsigned pixels=n?0:wc->frame_damage.count;
      for(unsigned j=0;j<n;j++) pixels+=parts[j].width*parts[j].rows;
      if (!i) printf("案例 %d，%u 分區，提交 %u 像素\n",mode,n,pixels);
    } else assert(n==(fast&&!mode?96u:0u));
    struct WebPixelSpan a=wc->frame_damage;
    struct LayerUpdate u={.first=a.start,.end=a.start+a.count,.patches=parts,.patch_count=n,.base_revision=i+1};
    graphics_damage_with_layer_update(&d,&f,canvas,wc->back,&out,&source,i+2,u);
    assert(out.count);
  }
  double elapsed=now_cpu()-start;
  assert(!memcmp(d.layer,buffers[0],sizeof buffers[0]) && !memcmp(d.screen,canvas,sizeof canvas));
  free(d.layer);free(d.screen);
  return elapsed/FRAMES;
}
/* 窄長捲軸交替改色，量測解碼、判斷可見區與同步歷史畫格的整體成本。 */
static void replay_bar(bool raw) {
  struct FrameSpec f={.sw=W,.sh=H,.dw=W,.dh=H,.layer_pixels=N};
  struct DamageHistory d={0};
  const struct DamageRegions source={0};
  struct DamageRegions out={0};
  struct LayerPatch parts[GFX_LAYER_PATCH_LIMIT];
  uint32_t runs[2][H*4+2];
  for(unsigned k=0;k<2;k++) {
    for(unsigned y=0;y<H;y++) {
      runs[k][4*y]=y?W-8:W-16;
      runs[k][4*y+1]=0;
      runs[k][4*y+2]=8;
      runs[k][4*y+3]=k+1;
    }
    runs[k][H*4]=8;
    runs[k][H*4+1]=0;
  }
  for(unsigned i=0;i<N;i++) {
    canvas[i]=GFX_LAYER_TAG+i;
    buffers[0][i]=(i%W>=W-16 && i%W<W-8);
    buffers[1][i]=buffers[0][i]*2;
  }
  wc->frame_width=wc->header.x=W;
  wc->frame_height=wc->header.y=H;
  wc->front=buffers[0];
  graphics_damage_refresh(&d,&f,canvas,wc->front,1,(struct LayerUpdate){0});
  double start=now_cpu();
  unsigned pixels=0;
  for(unsigned i=0;i<FRAMES;i++) {
    wc->damage_span_count=0;wc->strided_damage=false;
    bool changed=false;
    if(raw) {
      wc->back=buffers[1-i%2];
      changed=full_frame_changed();
      wc->front=wc->back;
    } else paint_runs(runs[1-i%2],4*H+2,0,N,runs[i%2],4*H+2,&changed);
    assert(changed);
    unsigned n=webview_frame_patches(parts,GFX_LAYER_PATCH_LIMIT);
    struct WebPixelSpan a=wc->frame_damage;
    if(!n)pixels+=a.count;
    for(unsigned j=0;j<n;j++)pixels+=parts[j].width*parts[j].rows;
    struct LayerUpdate u={.first=a.start,.end=a.start+a.count,.patches=parts,.patch_count=n,.base_revision=i+1};
    graphics_damage_with_layer_update(&d,&f,canvas,wc->front,&out,&source,i+2,u);
    assert(out.count);
  }
  double elapsed=now_cpu()-start;
  assert(!memcmp(d.layer,wc->front,sizeof buffers[0]));
  printf("%s 捲軸 %.2f 微秒／幀，提交 %u 像素／幀\n",raw?"原始":"色段",elapsed/FRAMES,pixels/FRAMES);
  free(d.layer);free(d.screen);
}
/* 相同的單段差分交替重播，量測實際送交桌面的像素及同步歷史畫格成本。 */
static void replay_delta(bool dense) {
  enum { START=413, LENGTH=30000 };
  static uint32_t packets[2][LENGTH+1];
  struct FrameSpec f={.sw=W,.sh=H,.dw=W,.dh=H,.layer_pixels=N};
  struct DamageHistory d={0};
  struct DamageRegions out={0},source={0};
  struct LayerPatch parts[GFX_LAYER_PATCH_LIMIT];
  for (unsigned i=0;i<N;++i) {
    canvas[i]=GFX_LAYER_TAG+i;
    buffers[0][i]=i;
  }
  for (unsigned k=0;k<2;++k) {
    packets[k][0]=START;
    for (unsigned j=0;j<LENGTH;++j)
      packets[k][j+1]=(START+j)^(k && (dense || !j || j==8093 || j==LENGTH-1));
  }
  wc->frame_width=W;
  wc->frame_height=H;
  wc->front=buffers[0];
  wc->header=(struct WebPacket){WEB_FRAME|WEB_RAW_DELTA_FLAG,W,H,sizeof packets[0]};
  assert(web_valid_frame(&wc->header));
  graphics_damage_refresh(&d,&f,canvas,wc->front,1,(struct LayerUpdate){0});
  unsigned pixels=0;
  double start=now_cpu();
  for (unsigned i=0;i<FRAMES;++i) {
    wc->back=packets[1-i%2];
    wc->damage_span_count=0;
    wc->strided_damage=false;
    bool changed=false;
    assert(apply_raw_delta(&changed) && changed);
    unsigned n=webview_frame_patches(parts,GFX_LAYER_PATCH_LIMIT);
    struct WebPixelSpan a=webview_frame_damage();
    if (!n) pixels+=a.count;
    for(unsigned j=0;j<n;++j) pixels+=parts[j].width*parts[j].rows;
    struct LayerUpdate u={.first=a.start,.end=a.start+a.count,.patches=parts,.patch_count=n,.base_revision=i+1};
    graphics_damage_with_layer_update(&d,&f,canvas,wc->front,&out,&source,i+2,u);
    assert(out.count);
  }
  double elapsed=now_cpu()-start;
  assert(!memcmp(d.layer,wc->front,sizeof buffers[0]));
  for (unsigned i=0;i<N;i++) assert(wc->front[i]==i);
  printf("%s單段差分 %.2f 微秒／幀，提交 %u 像素／幀\n",dense?"密集":"分散",elapsed/FRAMES,pixels/FRAMES);
  free(d.layer);free(d.screen);
}
int main(void){
  replay_delta(false);
  replay_delta(true);
  replay_bar(true);
  replay_bar(false);
  const char *cases[]={"分散","密集","分離窄條","中央 320","中央 640","雙欄"};
  for(int k=0;k<6;k++) for(int i=0;i<3;i++){
    double a=replay_full(k,i%2),b=replay_full(k,1-i%2);
    printf("%s 連續 %.2f 分區 %.2f 微秒\n",cases[k],i%2?b:a,i%2?a:b);
  }
}
