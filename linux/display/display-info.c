#include "display-info.h"
#include "../monitor/gpu-clients.h"
#include "../webview/client.h"
#include "../browser/client.h"
#include "../input/clipboard.h"
#include "../ui/collection.h"
#include "../ui/controls.h"
#include "display-gpu.h"
#include "../input/keyboard.h"
#include "strings.h"
#include "../ui/surface.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

struct Timing {
  unsigned count, over;
  uint64_t median, p95, peak;
};

static int compare_time(const void *a,const void *b) {
  uint64_t x=*(const uint64_t *)a,y=*(const uint64_t *)b;
  return (x>y)-(x<y);
}

/* 只有顯示設定或狀態查詢需要排序，送出畫格時只寫入環形緩衝區。 */
static struct Timing timing(const struct DisplayInfo *info) {
  const struct DisplaySubmissions *s=info->submissions;
  if (!s || !s->count) return (struct Timing){0};
  unsigned n=s->count,over=0;
  uint64_t sorted[DISPLAY_SUBMIT_CAPACITY];
  for (unsigned i=0;i<n;i++) {
    sorted[i]=s->us[i];
    if (info->refresh_millihertz && sorted[i]>1000000000/info->refresh_millihertz) ++over;
  }
  qsort(sorted,n,sizeof sorted[0],compare_time);
  return (struct Timing){n,over,sorted[(n-1)/2],sorted[(95*n-1)/100],sorted[n-1]};
}

#include <string.h>

static void visible_name(char *out,size_t length,const char *value) {
  out[0] = 0;
  clipboard_append(out,length,value ? value : "");
  for (char *p = out; *p; ++p)
    if (*p == '\n' || *p == '\t') *p = ' ';
}

/* 只在查詢時攤平環形緩衝，最舊樣本在前。 */
size_t display_sample_line(char *out,size_t capacity) {
  struct DisplayInfo info = linux_display_info();
  const struct DisplaySubmissions *s = info.submissions;
  if (!s || !s->count || s->count > DISPLAY_SUBMIT_CAPACITY) return 0;
  int n = snprintf(out,capacity,"{\"source\":\"desktop_submit\",\"refresh_millihertz\":%" PRIu64 ",\"samples_us\":[",
                   info.refresh_millihertz);
  if (n < 0 || (size_t)n >= capacity) return 0;
  size_t used = (size_t)n;
  unsigned first = s->next + DISPLAY_SUBMIT_CAPACITY - s->count;
  for (unsigned i=0; i<s->count; ++i) {
    n = snprintf(out+used,capacity-used,"%s%" PRIu64,i ? "," : "",s->us[(first+i)%DISPLAY_SUBMIT_CAPACITY]);
    if (n < 0 || (size_t)n >= capacity-used) return 0;
    used += (size_t)n;
  }
  if (capacity-used < 3) return 0;
  memcpy(out+used,"]}",3);
  return used+2;
}

size_t display_info_line(char *out,size_t capacity,unsigned version) {
  static const char *const states[] = {
    [GFX_STATE_SOFTWARE]="software", [GFX_STATE_STARTING]="starting",
    [GFX_STATE_RETRY]="retrying", [GFX_STATE_VULKAN]="vulkan"
  };
  static const char *const kinds[] = {
    [GFX_DEVICE_UNKNOWN]="unknown", [GFX_DEVICE_INTEGRATED]="integrated_gpu",
    [GFX_DEVICE_DISCRETE]="discrete_gpu", [GFX_DEVICE_VIRTUAL]="virtual_gpu", [GFX_DEVICE_CPU]="cpu"
  };
  static const char *const frames[] = {
    [DISPLAY_NO_FRAME]="none", [DISPLAY_SOFTWARE_FRAME]="software", [DISPLAY_VULKAN_FRAME]="vulkan"
  };
  struct DisplayInfo info = linux_display_info();
  char device[256], output[sizeof info.output], suffix[384] = "\n";
  visible_name(device,sizeof device,info.device);
  visible_name(output,sizeof output,info.output);
  unsigned flags = info.frame_flags;
  if (version < 5) flags &= ~DISPLAY_FRAME_DRM_KMS;
  if (version >= 3) {
    char submit[24] = "-";
    if (info.last_submit_us != UINT64_MAX) snprintf(submit,sizeof submit,"%" PRIu64,info.last_submit_us);
    if (version >= 4) {
      const struct DisplayFrameWork *work = &info.last_work;
      /* 舊版只允許 DRM/KMS 沒有共享輸出。和 v4 的掃描輸出一樣，省略無法表達的傳輸。 */
      bool hide_direct = version < 8 && work->direct_panel_bytes && !work->vulkan.output_bytes;
      struct GraphicsTransfer transfer = (info.frame_flags != flags || hide_direct) ?
        (struct GraphicsTransfer){0} : work->vulkan;
      char reused[96] = "";
      if (version >= 6)
        snprintf(reused,sizeof reused,"\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64,
                 work->reused_pixels,info.scanout.presented_frames,info.scanout.reused_frames,info.scanout.reused_pixels);
      snprintf(suffix,sizeof suffix,"\t%u\t%" PRIu64 "\t%s\t%u\t%" PRIu64
               "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "%s\n",flags,info.refresh_millihertz,submit,
               work->regions,work->pixels,transfer.requests,transfer.input_bytes,transfer.output_bytes,reused);
    } else snprintf(suffix,sizeof suffix,"\t%u\t%" PRIu64 "\t%s\n",flags,info.refresh_millihertz,submit);
  } else if (version == 2) snprintf(suffix,sizeof suffix,"\t%u\n",flags);
  if (version >= 7) {
    struct Timing t=timing(&info);
    size_t end=strlen(suffix)-1;
    snprintf(suffix+end,sizeof suffix-end,"\t%u\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%u\n",
             t.count,t.median,t.p95,t.peak,t.over);
  }
  if (version >= 8) {
    size_t end=strlen(suffix)-1;
    snprintf(suffix+end,sizeof suffix-end,"\t%" PRIu64 "\n",info.last_work.direct_panel_bytes);
  }
  int used = snprintf(out,capacity,"v%u\t%u\t%u\t%u\t%u\t%u\t%u\t%d\t%s\t%s\t%s\t%s\t%s%s",
    version,
    info.width,info.height,info.output_width,info.output_height,info.bits,info.rotation,
    info.awake,states[info.state],kinds[info.kind],frames[info.last_frame],device,output,suffix);
  return used > 0 && (size_t)used < capacity ? (size_t)used : 0;
}

static void display_row_height(int x,int y,int w,int h,unsigned label,const char *value) {
  int right = text_width(value)+6;
  if (right > w*3/5) right = w*3/5;
  row_label(x+11,y,w-right-24,h,tr(label),DIM,1,false);
  row_label(x+w-right-11,y,right,h,value,INK,1,false);
}
static void display_row(int x,int y,int w,unsigned label,const char *value) {
  display_row_height(x,y,w,25,label,value);
}

static unsigned compositor_label(const struct DisplayInfo *info) {
  if (info->state != GFX_STATE_VULKAN) return T_display_software_composition;
  static const unsigned names[] = {
    [GFX_DEVICE_UNKNOWN]=T_display_vulkan_unknown, [GFX_DEVICE_INTEGRATED]=T_display_vulkan_integrated,
    [GFX_DEVICE_DISCRETE]=T_display_vulkan_discrete, [GFX_DEVICE_VIRTUAL]=T_display_vulkan_virtual,
    [GFX_DEVICE_CPU]=T_display_vulkan_cpu
  };
  return names[info->kind];
}

static unsigned frame_detail_label(unsigned flags) {
  if (flags & DISPLAY_FRAME_VULKAN_FALLBACK) return T_display_frame_fallback;
  if (flags & DISPLAY_FRAME_CPU_COLOR)
    return flags & DISPLAY_FRAME_CPU_MAGNIFIER ? T_display_frame_cpu_both : T_display_frame_cpu_color;
  return flags & DISPLAY_FRAME_CPU_MAGNIFIER ? T_display_frame_cpu_magnifier : 0;
}

enum { INFO_CARD_HEIGHT=192, INFO_GAP=10, TIMING_HEIGHT=126, STATS_ROW=22, CANVAS_HEIGHT=32,
       WEB_STATS_HEIGHT=36+5*STATS_ROW+CANVAS_HEIGHT, BROWSER_STATS_HEIGHT=36+3*STATS_ROW+CANVAS_HEIGHT,
       CLIENTS_HEIGHT=36+GPU_ROLES*3*STATS_ROW, CLIENTS_WIDE=640 };
static int clients_height(int w) {
  return CLIENTS_HEIGHT+(w<CLIENTS_WIDE ? 24*(GPU_ROLES+1) : 0);
}
static struct ControlRect info_card(int w,int y,bool compositor) {
  bool stacked=w<530;
  int width=stacked ? w-32 : (w-32-INFO_GAP)/2;
  int x=16+(compositor && !stacked ? width+INFO_GAP : 0);
  return (struct ControlRect){x,y+(compositor && stacked ? INFO_CARD_HEIGHT+INFO_GAP : 0),width,INFO_CARD_HEIGHT};
}
/* 捲動範圍、繪製和背景取樣共用相同的卡片位置。 */
struct StatsLayout { int timing,web,browser,clients,end; };
static struct StatsLayout stats_layout(int w,int y) {
  struct ControlRect card=info_card(w,y,true);
  int timing=card.y+card.h+INFO_GAP;
  int web=timing+TIMING_HEIGHT+INFO_GAP;
  int browser=web+WEB_STATS_HEIGHT+INFO_GAP;
  int clients=browser+BROWSER_STATS_HEIGHT+INFO_GAP;
  return (struct StatsLayout){timing,web,browser,clients,clients+clients_height(w)};
}
int display_info_bottom(int w,int y) {
  return stats_layout(w,y).end;
}
static bool intersects_view(int y,int height,int top,int bottom) {
  return bottom>top && y<bottom && y+height>top;
}

/* 只有真的畫出等待提示時才需要在取樣完成後強制重繪。 */
static bool clients_placeholder;
void display_info_tick(int w,int y,int top,int bottom,uint64_t now) {
  static struct GpuClients last={.count=255};
  static struct WebviewStats web;
  static struct BrowserBuffers browser;
  static uint64_t sample_at,stats_at;
  struct StatsLayout layout=stats_layout(w,y);
  bool redraw=false;
  if (now>=stats_at) {
    if (intersects_view(layout.web,WEB_STATS_HEIGHT,top,bottom)) {
      struct WebviewStats current=webview_stats();
      redraw|=memcmp(&web,&current,sizeof web)!=0;
      web=current;
    }
    if (intersects_view(layout.browser,BROWSER_STATS_HEIGHT,top,bottom)) {
      struct BrowserBuffers current=browser_buffers();
      redraw|=memcmp(&browser,&current,sizeof browser)!=0;
      browser=current;
    }
    stats_at=now+1000;
  }
  if (!intersects_view(layout.clients,clients_height(w),top,bottom)) sample_at=0;
  else if (now>=sample_at) {
    struct GpuClients current;
    if (gpu_clients_read(&current,false)) {
      /* 閒置時只比較速率是否可用，取樣間隔的微小誤差不改變 0.00 ms/s。 */
      for (unsigned n=0;n<current.count;n++)
        if (!current.delta_ns[n] && current.interval_ms[n]) current.interval_ms[n]=1;
      redraw|=clients_placeholder || memcmp(&last,&current,sizeof last)!=0;
      clients_placeholder=false;
      last=current;
      sample_at=now+1000;
    } else sample_at=now+80;
  }
  if (redraw) desktop_invalidate();
}
struct ControlRect display_info_retry_button(int w,int y) {
  struct ControlRect r=info_card(w,y,true);
  return (struct ControlRect){r.x+r.w-40,r.y+129,30,26};
}
struct ControlRect display_info_gpu_button(int w,int y) {
  struct ControlRect r=info_card(w,y,true);
  return (struct ControlRect){r.x+10,r.y+159,r.w-20,26};
}
static void draw_timing(int w,int y,const struct DisplayInfo *info) {
  struct Timing t=timing(info);
  int x=27,width=w-54;
  control_card(16,y,w-32,TIMING_HEIGHT);
  row_label(x,y+2,width,26,tr(T_display_submit_history),INK,1,false);
  if (!t.count || width<1) return;
  char text[128];
  snprintf(text,sizeof text,"P50 %.1f   P95 %.1f   Max %.1f ms",
           t.median/1000.0,t.p95/1000.0,t.peak/1000.0);
  row_label_pixels(x,y+28,width,20,text,INK,width<320 ? 12 : 14,false);
  uint64_t period=info->refresh_millihertz ? 1000000000/info->refresh_millihertz : 0;
  uint64_t scale=t.peak>period ? t.peak : period;
  if (!scale) scale=1;
  const struct DisplaySubmissions *s=info->submissions;
  int base=y+96;
  rect(x,base,width,1,LINE);
  for (unsigned i=0;i<t.count;i++) {
    unsigned slot=DISPLAY_SUBMIT_CAPACITY-t.count+i;
    uint64_t us=s->us[(s->next+slot)%DISPLAY_SUBMIT_CAPACITY];
    int left=slot*width/DISPLAY_SUBMIT_CAPACITY;
    int bar=(slot+1)*width/DISPLAY_SUBMIT_CAPACITY-left;
    int h=1+(int)(42.0*us/scale);
    rect(x+left,base-h,bar>2 ? bar-1 : 1,h,period && us>period ? INK : ACCENT);
  }
  if (period) {
    int line=base-1-(int)(42.0*period/scale);
    for (int i=0;i+3<width;i+=6) rect(x+i,line,3,1,DIM);
    snprintf(text,sizeof text,"%u / %u",t.over,t.count);
  } else snprintf(text,sizeof text,"—");
  display_row(16,y+98,w-32,T_display_over_period,text);
}

static void draw_canvas_memory(int w,int y,uint64_t hidden,uint64_t reclaimed) {
  static const char *const labels[]={"Reclaimed","背景畫布回收","背景の解放量","배경 회수량"};
  char value[64]="—";
  int width=w-54;
  if (width<2) return;
  if (hidden) {
    unsigned percent=(unsigned)((100*reclaimed+hidden/2)/hidden);
    if (width>=340)
      snprintf(value,sizeof value,"%.2f / %.2f MiB · %u%%",reclaimed/1048576.0,hidden/1048576.0,percent);
    else
      snprintf(value,sizeof value,"%.2f MiB · %u%%",reclaimed/1048576.0,percent);
  }
  int right=text_width(value)+6;
  if (right>width*3/5) right=width*3/5;
  row_label(27,y,width-right,STATS_ROW,labels[desktop_locale()],DIM,1,false);
  row_label(27+width-right,y,right,STATS_ROW,value,reclaimed ? ACCENT : DIM,1,true);
  rounded(27,y+STATS_ROW+3,width,5,2,LINE);
  if (hidden && reclaimed) {
    int filled=(int)(reclaimed*width/hidden);
    if (filled>=5) rounded(27,y+STATS_ROW+3,filled,5,2,ACCENT);
    else rect(27,y+STATS_ROW+3,filled ? filled : 1,5,ACCENT);
  }
}

static void draw_web_stats(int w,int y) {
  struct WebviewStats s=webview_stats();
  char value[64];
  control_card(16,y,w-32,WEB_STATS_HEIGHT);
  row_label(27,y+2,w-54,26,tr(T_display_webview),INK,1,false);
  snprintf(value,sizeof value,"%" PRIu64 " / %" PRIu64,s.visible,s.attached);
  display_row_height(16,y+28,w-32,STATS_ROW,T_display_webview_active,value);
  snprintf(value,sizeof value,"%" PRIu64,s.dma_active);
  display_row_height(16,y+28+STATS_ROW,w-32,STATS_ROW,T_display_webview_dma,value);
  snprintf(value,sizeof value,"%.2f MiB",s.buffers/1048576.0);
  display_row_height(16,y+28+2*STATS_ROW,w-32,STATS_ROW,T_display_webview_memory,value);
  snprintf(value,sizeof value,"%" PRIu64 " / %" PRIu64,s.imports,s.rejected);
  display_row_height(16,y+28+3*STATS_ROW,w-32,STATS_ROW,T_display_webview_import,value);
  snprintf(value,sizeof value,"%" PRIu64 " / %" PRIu64,s.raw+s.rle+s.delta,s.delta);
  display_row_height(16,y+28+4*STATS_ROW,w-32,STATS_ROW,T_display_webview_software,value);
  draw_canvas_memory(w,y+28+5*STATS_ROW,s.hidden_canvas,s.reclaimed);
}

static void draw_browser_stats(int w,int y) {
  struct BrowserBuffers b=browser_buffers();
  const uint64_t bytes[]={b.frame,b.previous,b.scratch};
  const unsigned names[]={T_display_browser_frame,T_display_browser_previous,T_display_browser_scratch};
  control_card(16,y,w-32,BROWSER_STATS_HEIGHT);
  row_label(27,y+2,w-54,26,tr(T_display_browser_memory),INK,1,false);
  for (int i=0;i<3;++i) {
    char value[40];
    snprintf(value,sizeof value,"%.2f MiB",bytes[i]/1048576.0);
    display_row_height(16,y+28+STATS_ROW*i,w-32,STATS_ROW,names[i],value);
  }
  draw_canvas_memory(w,y+28+3*STATS_ROW,b.hidden_canvas,b.reclaimed);
}

static void draw_gpu_clients(int w,int y) {
  struct GpuClients s={0};
  bool ready=gpu_clients_read(&s,true);
  clients_placeholder=!ready;
  const char *apps[]={"Chrome","Netflix","Spotify"};
  const char *labels[]={apps[s.app],"Xvnc","WebView",tr(T_conversation)};
  bool narrow=w<CLIENTS_WIDE;
  int usage=narrow ? 0 : 260;
  char heading[128];
  snprintf(heading,sizeof heading,"RSS / %s · MiB",tr(T_proc_memory_anonymous));
  control_card(16,y,w-32,clients_height(w));
  row_label(27,y+2,w-54-usage,26,tr(T_gpu_devices),INK,1,false);
  if (narrow) {
    row_label(27,y+28,w-54,24,heading,DIM,1,false);
    y+=24;
  } else row_label(w-27-usage,y+2,usage,26,heading,INK,1,true);
  for (unsigned i=0;i<GPU_ROLES;i++) {
    char value[64]="",time[256]="",buffers[256]="";
    unsigned found=0;
    for (unsigned n=0;n<s.count;n++) {
      const struct GpuNode *node=&s.nodes[n];
      if (node->role!=i) continue;
      size_t used=strlen(time);
      char duration[48]="—";
      if (s.interval_ms[n])
        snprintf(duration,sizeof duration,"%.2f ms/s · %.2f ms",s.delta_ns[n]/(1000.0*s.interval_ms[n]),s.engine_ns[n]/1e6);
      else if (s.reporting[n]) snprintf(duration,sizeof duration,"%.2f ms",s.engine_ns[n]/1e6);
      snprintf(time+used,sizeof time-used,"%sD%u  %s%s",used ? "  ·  " : "",node->minor,duration,
               s.reporting[n] && (s.incomplete[n] || (s.partial&(1u<<i))) ? " …" : "");
      const struct GpuBuffers *b=&s.buffers[n];
      char sizes[GPU_MEMORY_FIELDS][24]={"—","—","—"};
      for (unsigned k=0;k<GPU_MEMORY_FIELDS;k++) {
        if (b->reporting[k]) snprintf(sizes[k],sizeof sizes[k],"%.1f",b->bytes[k]/1048576.0);
      }
      used=strlen(buffers);
      snprintf(buffers+used,sizeof buffers-used,"%sD%u  %s MiB%s",used ? "  ·  " : "",node->minor,
               sizes[GPU_RESIDENT],b->reporting[GPU_RESIDENT] && (b->incomplete || (s.partial&(1u<<i))) ? " …" : "");
      if (b->reporting[GPU_VRAM] || b->reporting[GPU_GTT]) {
        used=strlen(buffers);
        snprintf(buffers+used,sizeof buffers-used," · VRAM %s · GTT %s",sizes[GPU_VRAM],sizes[GPU_GTT]);
      }
      if (++found>1) continue;
      unsigned id=node->vendor_hi*256u+node->vendor_lo;
      const char *vendor=id==0x10de?"NVIDIA ":id==0x1002?"AMD ":id==0x8086?"Intel ":"";
      snprintf(value,sizeof value,"%srenderD%u",vendor,node->minor);
    }
    if (found>1) snprintf(value+strlen(value),sizeof value-strlen(value)," +%u",found-1);
    if (found && (s.partial&(1u<<i))) strcat(value," …");
    const char *text=!ready ? "…" : found ? value : (s.active&(1u<<i)) ? tr(T_unknown) : "—";
    int row=y+28+(int)i*(3*STATS_ROW+(narrow ? 24 : 0));
    int label_width=narrow ? (w-54)/3 : (w-54)/4;
    char memory[64]="—";
    if (s.sampled[i])
      snprintf(memory,sizeof memory,"%.1f / %.1f (%u)%s",s.rss[i]/1048576.0,
               s.anon[i]/1048576.0,(unsigned)s.sampled[i],s.partial&(1u<<i) ? " …" : "");
    row_label(27,row,label_width,STATS_ROW,labels[i],DIM,1,false);
    row_label(27+label_width,row,w-54-label_width-usage,STATS_ROW,text,found ? ACCENT : DIM,1,false);
    if (narrow) row_label(27,row+STATS_ROW,w-54,24,memory,DIM,1,false);
    else row_label(w-27-usage,row,usage,STATS_ROW,memory,s.sampled[i] ? INK : DIM,1,true);
    static const char *const headings[]={"GPU engine","繪圖引擎","GPU エンジン","GPU 엔진"};
    int line=row+STATS_ROW+(narrow ? 24 : 0);
    row_label(27,line,label_width,STATS_ROW,headings[desktop_locale()],DIM,1,false);
    row_label(27+label_width,line,w-54-label_width,STATS_ROW,found ? time : "—",DIM,1,false);
    static const char *const resident[]={"DRM resident","DRM 常駐","DRM 常駐","DRM 상주"};
    line+=STATS_ROW;
    row_label(27,line,label_width,STATS_ROW,resident[desktop_locale()],DIM,1,false);
    row_label(27+label_width,line,w-54-label_width,STATS_ROW,found ? buffers : "—",DIM,1,false);
  }
}
void display_info_draw(int w,int y,int viewport_top,int bottom,bool retry_focused,bool gpu_focused) {
  struct StatsLayout layout=stats_layout(w,y);
  if (intersects_view(layout.web,WEB_STATS_HEIGHT,viewport_top,bottom))
    draw_web_stats(w,layout.web);
  if (intersects_view(layout.browser,BROWSER_STATS_HEIGHT,viewport_top,bottom))
    draw_browser_stats(w,layout.browser);
  if (intersects_view(layout.clients,clients_height(w),viewport_top,bottom))
    draw_gpu_clients(w,layout.clients);
  if (viewport_top>=layout.timing+TIMING_HEIGHT || bottom<=y) return;
  struct DisplayInfo info=linux_display_info();
  if (intersects_view(layout.timing,TIMING_HEIGHT,viewport_top,bottom))
    draw_timing(w,layout.timing,&info);
  struct ControlRect out=info_card(w,y,false), comp=info_card(w,y,true);
  if (viewport_top>=comp.y+comp.h) return;
  int width=out.w,x=out.x,right=comp.x;
  control_card(x,y,width,out.h);
  control_card(right,comp.y,width,comp.h);
  row_label(x+11,y+2,width-22,30,tr(T_display_output),INK,1,false);
  row_label(right+11,comp.y+2,width-22,30,tr(T_display_compositor),INK,1,false);
  rect(x+11,y+33,width-22,1,LINE);
  rect(right+11,comp.y+33,width-22,1,LINE);

  char value[64], output[sizeof info.output];
  snprintf(value,sizeof value,"%u × %u",info.width,info.height);
  display_row(x,y+35,width,T_display_logical_size,info.width ? value : "—");
  snprintf(value,sizeof value,"%u × %u",info.output_width,info.output_height);
  display_row(x,y+60,width,T_display_output_size,info.output_width ? value : "—");
  snprintf(value,sizeof value,"%u°",info.rotation);
  display_row(x,y+85,width,T_display_rotation,value);
  snprintf(value,sizeof value,"%u bpp",info.bits);
  display_row(x,y+110,width,T_display_depth,info.bits ? value : "—");
  uint64_t centihertz = (info.refresh_millihertz + 5) / 10;
  unsigned fraction = (unsigned)(centihertz % 100);
  uint64_t hz = centihertz / 100;
  if (!fraction) snprintf(value,sizeof value,"%" PRIu64 " Hz",hz);
  else if (fraction % 10 == 0) snprintf(value,sizeof value,"%" PRIu64 ".%u Hz",hz,fraction/10);
  else snprintf(value,sizeof value,"%" PRIu64 ".%02u Hz",hz,fraction);
  display_row(x,y+135,width,T_display_refresh_rate,info.refresh_millihertz ? value : "—");
  visible_name(output,sizeof output,info.output);
  snprintf(value,sizeof value,"%s%s%s",(info.frame_flags & DISPLAY_FRAME_DRM_KMS) ? "DRM/KMS" : "fbdev",*output ? " · " : "",output);
  display_row(x,y+160,width,T_display_driver,value);

  int top=y;
  y=comp.y;

  display_row(right,y+36,width,T_display_renderer,tr(compositor_label(&info)));
  if (info.state == GFX_STATE_STARTING) {
    linux_activity(right+11,y+70,ACCENT);
    row_label(right+36,y+67,width-47,26,tr(T_display_graphics_starting),DIM,1,false);
  } else if (info.state == GFX_STATE_RETRY) {
    row_label(right+11,y+67,width-22,26,tr(T_display_graphics_retry),DIM,1,false);
  } else if (graphics_retry_failed()) {
    row_label(right+11,y+67,width-22,26,tr(T_display_graphics_retry_failed),DIM,1,false);
  } else if (info.device) {
    char device[256];
    visible_name(device,sizeof device,info.device);
    display_row(right,y+62,width,T_display_accelerator,device);
  }
  else display_row(right,y+62,width,T_display_accelerator,"—");
  if (graphics_gpu_fallback())
    row_label(right+11,y+87,width-22,16,tr(T_display_gpu_fallback),DIM,1,false);
  int frame_width = width-22;
  if (graphics_can_retry()) {
    struct ControlRect retry = display_info_retry_button(w,top);
    frame_width = retry.x-right-17;
    if (retry_focused) control_focus_outline(retry);
    control_icon_action(retry,IC_RELOAD,T_display_retry_graphics,false);
  }
  const char *frame = info.last_frame == DISPLAY_VULKAN_FRAME ? "Vulkan" :
                      info.last_frame == DISPLAY_SOFTWARE_FRAME ? tr(T_display_software_composition) : "—";
  display_row(right,y+103,width,T_display_previous_frame,frame);
  unsigned detail = frame_detail_label(info.frame_flags);
  if (detail) row_label(right+11,y+133,frame_width,18,tr(detail),DIM,1,false);
  else if (info.frame_flags & DISPLAY_FRAME_DRM_KMS) {
    snprintf(value,sizeof value,"%" PRIu64 " / %" PRIu64,info.scanout.reused_frames,info.scanout.presented_frames);
    display_row(right,y+129,frame_width+22,T_display_scanout_reuse,value);
  } else if (info.last_work.direct_panel_bytes) {
    uint64_t bytes = info.last_work.direct_panel_bytes;
    if (bytes < 1024) snprintf(value,sizeof value,"%" PRIu64 " B",bytes);
    else if (bytes < 1048576) snprintf(value,sizeof value,"%.1f KiB",bytes/1024.0);
    else snprintf(value,sizeof value,"%.2f MiB",bytes/1048576.0);
    display_row(right,y+129,frame_width+22,T_display_direct_panel,value);
  }
  struct ControlRect choice = display_info_gpu_button(w,top);
  if (gpu_focused) control_focus_outline(choice);
  control_face(choice.x,choice.y,choice.w,choice.h,false);
  linux_icon(IC_MONITOR,choice.x+7,choice.y+5,16,DIM,0);
  row_label_pixels(choice.x+30,choice.y,choice.w-54,choice.h,tr(T_display_gpu_details),INK,13,false);
  linux_icon(IC_FORWARD,choice.x+choice.w-22,choice.y+4,16,INK,0);
}

enum { GPU_BACK, GPU_PREVIOUS, GPU_NEXT, GPU_APPLY, GPU_CONTROLS };
static struct {
  struct DisplayGpu cards[DISPLAY_GPU_MAX];
  unsigned count, draft, focus;
  bool save_failed;
} gpu_panel;

void display_gpu_panel_open(void) {
  gpu_panel.count = display_gpu_list(gpu_panel.cards,DISPLAY_GPU_MAX);
  gpu_panel.draft = 0;
  gpu_panel.focus = GPU_NEXT;
  gpu_panel.save_failed = false;
  const char *saved = display_gpu_load();
  for (unsigned i = 0; i < gpu_panel.count; ++i)
    if (!strcmp(saved,gpu_panel.cards[i].pci)) gpu_panel.draft = i+1;
}

static struct ControlRect gpu_control(unsigned choice,int w) {
  switch (choice) {
  case GPU_BACK: return control_quick_button(14,8);
  case GPU_PREVIOUS: return control_quick_button(25,98);
  case GPU_NEXT: return control_quick_button(w-65,98);
  default: return (struct ControlRect){25,154,w-50,36};
  }
}

static const char *gpu_label(unsigned choice,char *name,size_t length) {
  if (!choice) return tr(T_display_gpu_auto);
  const struct DisplayGpu *gpu = &gpu_panel.cards[choice-1];
  const char *vendor = gpu->vendor == 0x1002 ? "AMD" : gpu->vendor == 0x10de ? "NVIDIA" :
                       gpu->vendor == 0x8086 ? "Intel" : "PCI";
  snprintf(name,length,"%s · %s",vendor,gpu->pci);
  return name;
}

void display_gpu_panel_draw(int w,bool focused) {
  row_label(66,8,w-80,36,tr(T_display_gpu),INK,1,false);
  control_card(14,55,w-28,148);
  row_label(25,61,w-50,26,tr(T_display_gpu_hint),DIM,1,false);
  struct ControlRect back = gpu_control(GPU_BACK,w), prev = gpu_control(GPU_PREVIOUS,w);
  struct ControlRect next = gpu_control(GPU_NEXT,w), apply = gpu_control(GPU_APPLY,w);
  if (focused) control_focus_outline(gpu_control(gpu_panel.focus,w));
  control_icon_action(back,IC_BACK,T_back,false);
  control_draw_icon(prev,IC_BACK,false,gpu_panel.count != 0);
  control_draw_icon(next,IC_FORWARD,false,gpu_panel.count != 0);
  char label[64];
  row_label(75,98,w-150,36,gpu_label(gpu_panel.draft,label,sizeof label),INK,1,true);
  control_action(apply.x,apply.y,apply.w,IC_CHECK,tr(T_display_gpu_apply),true);
  if (gpu_panel.save_failed)
    row_label(25,210,w-50,24,tr(T_display_gpu_save_failed),DIM,1,false);
}

static void gpu_step(bool forward) {
  unsigned choices = gpu_panel.count+1;
  gpu_panel.draft = (gpu_panel.draft+(forward ? 1 : choices-1))%choices;
  gpu_panel.save_failed = false;
}

static bool gpu_activate(unsigned action) {
  if (action == GPU_BACK) return false;
  if (action != GPU_APPLY) {
    gpu_step(action == GPU_NEXT);
    return true;
  }
  const char *pci = gpu_panel.draft ? gpu_panel.cards[gpu_panel.draft-1].pci : "";
  gpu_panel.save_failed = !linux_select_display_gpu(pci);
  return gpu_panel.save_failed;
}

bool display_gpu_panel_tap(int x,int y,int w) {
  for (unsigned i = 0; i < GPU_CONTROLS; ++i)
    if (control_contains(gpu_control(i,w),x,y)) {
      gpu_panel.focus = i;
      return gpu_activate(i);
    }
  return true;
}

bool display_gpu_panel_key(unsigned key,bool reverse) {
  if (key == KEY_ESCAPE) return false;
  if (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE)
    return gpu_activate(gpu_panel.focus);
  if (key == KEY_TAB || key == KEY_UP || key == KEY_DOWN) {
    bool back = key == KEY_UP || (key == KEY_TAB && reverse);
    gpu_panel.focus = (gpu_panel.focus+(back ? GPU_CONTROLS-1 : 1))%GPU_CONTROLS;
  } else if (key == KEY_LEFT || key == KEY_RIGHT) {
    gpu_step(key == KEY_RIGHT);
  }
  return true;
}
