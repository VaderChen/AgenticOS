/* 檢查設定卡片在不同寬度下的範圍、時間順序及更新週期標示。 */
#undef NDEBUG
#include <assert.h>
#include "../linux/display/display-info.c"

static unsigned reads,web_reads,browser_reads,invalidations;
void desktop_invalidate(void) { invalidations++; }
static bool saw_memory,saw_engine,saw_buffers,pending_read;
unsigned desktop_locale(void) { return 1; }
static int width, bars, guides, latest, card_height=TIMING_HEIGHT;
static uint64_t reclaimed=3145728;
static int meter;
static bool saw_ratio;
struct BrowserBuffers browser_buffers(void) {
  browser_reads++;
  return (struct BrowserBuffers){.frame=4194304-reclaimed,.scratch=2048,.hidden_canvas=4194304,.reclaimed=reclaimed};
}
struct WebviewStats webview_stats(void) {
  web_reads++;
  return (struct WebviewStats){.attached=3,.visible=2,.dma_active=1,.buffers=1048576,.raw=5,.delta=2,
                               .hidden_canvas=4194304,.reclaimed=reclaimed};
}
enum ThemePreset theme_drawing(void) { return 0; }
struct ThemeDrawing theme_drawing_spec(enum ThemePreset id) {
  (void)id;
  return (struct ThemeDrawing){.radius=8};
}
const char *tr(unsigned id) { return id==T_display_submit_history ? "合成至送出" : "超過更新週期"; }
int text_width(const char *s) { return 8*(int)strlen(s); }
void rect(int x,int y,int w,int h,unsigned color) {
  assert(x>=16 && x+w<=width-16 && y>=0 && y+h<=card_height && w>0 && h>0);
  if (color==DIM) ++guides;
  if (color==ACCENT && h==5) meter=w;
  if (y+h==96 && (color==ACCENT || color==INK)) {
    bars++;
    latest=h;
  }
}
void rounded(int x,int y,int w,int h,int radius,unsigned color) {
  (void)radius;
  rect(x,y,w,h,color);
}
void row_label(int x,int y,int w,int h,const char *s,unsigned color,int scale,bool centered) {
  (void)scale; (void)centered;
  assert(*s);
  if (strstr(s,"75%")) saw_ratio=true;
  if (strstr(s,"D128  5.00 ms/s · 12.34 ms")) saw_engine=true;
  if (strstr(s,"D128  20.0 MiB · VRAM 12.0 · GTT 8.0")) saw_buffers=true;
  if (strstr(s,"128.5 / 64.0") && strstr(s,"(3)")) saw_memory=true;
  rect(x,y,w,h,color==DIM ? LINE : color);
}
void row_label_pixels(int x,int y,int w,int h,const char *s,unsigned color,int px,bool centered) {
  assert(strstr(s,"P95"));
  row_label(x,y,w,h,s,color,px,centered);
}
bool gpu_clients_read(struct GpuClients *s,bool allow_cached) {
  if (!allow_cached) reads++;
  if (pending_read) return false;
  *s=(struct GpuClients){.active=15,.partial=4,.count=3,.sampled={3,0,0,0},.rss={134742016,0,0,0},.anon={67108864,0,0,0},
      .buffers={{.bytes={20971520,12582912,8388608},.reporting={1,1,1}}},
      .interval_ms={2000},.delta_ns={10000000},.engine_ns={12340000},.reporting={1},.nodes={{GPU_BROWSER,128,0x10,2},{GPU_WEB,129,0x10,0xde},{GPU_WEB,128,0x10,2}}};
  return true;
}
int main(void) {
  for (int w=280;w<=920;w+=20) {
    struct StatsLayout l=stats_layout(w,300);
    assert(display_info_bottom(w,300)==l.end);
    uint64_t now=(uint64_t)w*1000;
    reads=web_reads=browser_reads=invalidations=0;
    display_info_tick(w,300,0,l.web,now);
    assert(!reads && !web_reads && !browser_reads && !invalidations);
    display_info_tick(w,300,l.web,l.browser,now+1000);
    assert(!reads && web_reads==1 && !browser_reads);
    display_info_tick(w,300,l.browser,l.clients,now+2000);
    assert(!reads && web_reads==1 && browser_reads==1);
    display_info_tick(w,300,l.clients,l.end,now+3000);
    assert(reads==1);
    invalidations=0;
    for (int i=1;i<=1000;++i)
      display_info_tick(w,300,l.clients,l.end,now+3000+i);
    assert(reads==2 && !invalidations);
    display_info_tick(w,300,l.end,l.end+1,now+5000);
    assert(reads==2);
    display_info_tick(w,300,l.clients-100,l.clients+1,now+6000);
    assert(reads==3);
    pending_read=true;
    display_info_tick(w,300,l.clients,l.end,now+7000);
    pending_read=false;
    invalidations=0;
    display_info_tick(w,300,l.clients,l.end,now+7079);
    assert(reads==4 && !invalidations);
    display_info_tick(w,300,l.clients,l.end,now+7080);
    assert(reads==5 && !invalidations);
    pending_read=true;
    width=w;
    card_height=clients_height(width);
    draw_gpu_clients(width,0);
    pending_read=false;
    display_info_tick(w,300,l.clients,l.end,now+8080);
    assert(reads==6 && invalidations==1);
  }
  puts("可見區域邊界、每秒取樣、離開停止與數值未變不重繪通過。");
  struct DisplaySubmissions s={.next=7,.count=DISPLAY_SUBMIT_CAPACITY};
  s.us[6]=25000;
  struct DisplayInfo info={.submissions=&s,.refresh_millihertz=60000};
  for (width=280;width<=900;width+=20) {
    card_height=clients_height(width);
    saw_memory=saw_engine=saw_buffers=false;
    draw_gpu_clients(width,0);
    assert(saw_memory && saw_engine && saw_buffers);
    card_height=BROWSER_STATS_HEIGHT;
    meter=0; saw_ratio=false;
    draw_browser_stats(width,0);
    assert(meter==(width-54)*3/4 && saw_ratio);
    card_height=WEB_STATS_HEIGHT;
    meter=0; saw_ratio=false;
    draw_web_stats(width,0);
    assert(meter==(width-54)*3/4 && saw_ratio);
    meter=0;
    draw_canvas_memory(width,0,0,0);
    assert(!meter);
    draw_canvas_memory(width,0,4096,4096);
    assert(meter==width-54);
    card_height=TIMING_HEIGHT;
    bars=guides=latest=0;
    draw_timing(width,0,&info);
    assert(bars==DISPLAY_SUBMIT_CAPACITY && guides && latest==43);
  }
  info.refresh_millihertz=0;
  guides=0;
  draw_timing(width,0,&info);
  assert(!guides);
  puts("合成時間趨勢圖的範圍、最新樣本和更新週期標示通過。");
}
