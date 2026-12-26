/* 焦點外框、列間空白與捲動後的命中位置須一致。 */
#undef NDEBUG
#define linux_desktop_clock_text sample_clock
#define clock_world_widget_row sample_world
#include "../linux/shell/desktop-design.c"
#undef linux_desktop_clock_text
#undef clock_world_widget_row
#include <assert.h>
void occlusion_begin(uint32_t *,int,int);
void occlusion_finish(uint32_t *);
void sample_clock(const char **clock,const char **date) {
  *clock="11:25"; *date="2026 / 12 / 13";
}
const char *sample_world(unsigned i,const char **clock) {
  static const char *cities[]={"台北","東京","紐約","倫敦"};
  static const char *times[]={"11:25","12:25","22:25","03:25"};
  if (i>=4) return NULL;
  *clock=times[i];
  return cities[i];
}
static void card(enum ThemeWidget id,int x,int y,int w,int h) {
  struct ControlRect box={x,y,w,h};
  struct Scene scene={0};
  widget_prompt_boxes(&scene,box);
  widget_preview=true;
  draw_widget_card(id,box,&scene,(struct DesktopIndicators){.volume=100,.charge=87});
  widget_preview=false;
}
static void sample_memory(char *text,int memory,int swap) {
  FILE *file=fmemopen(text,strlen(text),"r");
  assert(file);
  widget_memory_readings(file);
  fclose(file);
  assert(widget_metrics.memory==memory && widget_metrics.swap==swap);
}
static void resource_smoke(void) {
  sample_memory("MemTotal: 1000 kB\nMemAvailable: 0 kB\nSwapTotal: 512 kB\nSwapFree: 128 kB\n",100,75);
  sample_memory("MemTotal: 1000 kB\nSwapTotal: 0 kB\nSwapFree: 0 kB\n",-1,-1);
  sample_memory("MemTotal: 1000 kB\nMemAvailable: 9999 kB\nSwapTotal: 1024 kB\n",-1,-1);
  sample_memory("MemAvailable: 640 kB\nMemTotal: 1000 kB\nSwapTotal: 32 kB\nSwapFree: 32 kB\n",36,0);
  sample_memory("MemTotal: 800 kB\nMemAvailable: 400 kB\nSwapFree: 0 kB\nSwapTotal: 200 kB\n",50,100);
  widget_memory_readings(NULL);
  assert(widget_metrics.memory==-1 && widget_metrics.swap==-1);
  gallery_group(3);
  gallery.selected=3;
  assert(gallery_selected()==THEME_WIDGET_RESOURCES);
  widget_sample_metrics(10000);
  assert(widget_metrics.resources_at==10000 && !widget_metrics.device_at && !widget_metrics.network_at);
  widget_sample_metrics(11999);
  assert(widget_metrics.resources_at==10000);
  widget_sample_metrics(12000);
  assert(widget_metrics.resources_at==12000);
  gallery.selected=1;
  widget_sample_metrics(12001);
  assert(widget_metrics.network_at==12001 && !widget_metrics.rates && widget_metrics.resources_at==12000);
  gallery_group(0);
}
static void layout_smoke(uint32_t *frame) {
  static uint32_t out[1024*768];
  desktop_set_language(1);
  widget_metrics.ready=true;
  widget_metrics.cpu_level=48;
  widget_metrics.memory=76;
  widget_metrics.swap=12;
  widget_data.have_weather=true;
  widget_data.temperature=26;
  widget_data.weather_at=time(NULL);
  strcpy(widget_data.city,"台北市");
  widget_data.rate=32.3;
  strcpy(widget_data.rate_date,"2026-12-13");
  for (int scale=100;scale<=150;scale+=25) {
    linux_font_set_percent(scale);
    occlusion_begin(frame,1024,768);
    for (int i=0;i<THEME_WIDGET_COUNT;++i)
      card(i,30,30,widget_specs[i].cols*64-8,widget_specs[i].rows*64-8);
    for (int h=56;h<=184;h+=64) {
      struct ControlRect box={12,12,184,h};
      struct ControlRect body=widget_body(box,7),track=widget_slider_track(box);
      assert(track.y>=body.y && track.y+track.h<=box.y+h);
      assert(widget_slider_value(box,track.x)==0 && widget_slider_value(box,track.x+track.w)==100);
      for (int i=0;i<3;++i) {
        struct ControlRect r=widget_row(body,i,3);
        assert(r.y>=body.y && r.y+r.h<=body.y+body.h);
        if (i<2) assert(r.y+r.h==widget_row(body,i+1,3).y);
      }
    }
    occlusion_begin(frame,1024,768);
    int codes[]={0,2,61,71,95,45};
    for (int i=0;i<6;++i) {
      widget_data.weather_code=codes[i];
      widget_data.aqi=i ? 32 : -1;
      card(THEME_WIDGET_WEATHER,15+(i%3)*200,15+(i/3)*136,184,120);
    }
    card(THEME_WIDGET_CLOCK,620,15,248,120);
    strcpy(widget_data.next_event,"下午 3:00  團隊會議");
    card(THEME_WIDGET_CLOCK,620,151,248,120);
    widget_data.next_event[0]=0;
    card(THEME_WIDGET_RESOURCES,885,15,120,184);
    card(THEME_WIDGET_VOLUME,885,215,120,56);
    card(THEME_WIDGET_WORLD,15,290,248,120);
    card(THEME_WIDGET_POMODORO,280,290,184,120);
    card(THEME_WIDGET_EXCHANGE,480,290,184,120);
    card(THEME_WIDGET_DEVICE,680,290,312,120);
    card(THEME_WIDGET_RESOURCES,15,430,184,120);
    card(THEME_WIDGET_VOLUME,216,430,248,56);
    card(THEME_WIDGET_RECENT,216,494,248,56);
    card(THEME_WIDGET_WORLD,480,430,120,120);
    card(THEME_WIDGET_MEDIA,620,430,376,120);
    widget_metrics.cpu_level=widget_metrics.memory=widget_metrics.swap=100;
    card(THEME_WIDGET_RESOURCES,15,568,120,160);
    widget_metrics.swap=-1;
    card(THEME_WIDGET_RESOURCES,155,568,120,160);
    card(THEME_WIDGET_RESOURCES,295,568,184,120);
    widget_metrics.cpu_level=48;
    widget_metrics.memory=76;
    widget_metrics.swap=12;
    occlusion_finish(out);
    for (int i=0;i<6;++i) {
      int ink=0;
      for (int y=84;y<110;++y) for (int x=12;x<172;++x) {
        unsigned pixel=out[(LINUX_STATUS_HEIGHT+15+i/3*136+y)*1024+15+i%3*200+x];
        ink+=(pixel&255)<190;
      }
      assert(ink>8);
    }
    if (scale==150 && getenv("WIDGET_CAPTURE")) fwrite(out,1,sizeof out,stdout);
  }
}
int main(void) {
  static uint32_t frame[1024*768];
  assert(linux_font_load("/fonts")>=2);
  windows_size(1024,768-LINUX_STATUS_HEIGHT);
  occlusion_begin(frame,1024,768);
  window_open(WIN_WIDGET_GALLERY);
  resource_smoke();
  for (unsigned scale=100;scale<=150;scale+=25) {
    linux_font_set_percent(scale);
    for (int g=0;g<DS_LEN(gallery_groups);++g) {
      gallery_group(g);
      struct ListView list=gallery_list(730,380);
      assert(list.rows>=2);
      struct ControlRect a=gallery_item(list,0),b=gallery_item(list,1);
      assert(a.y+a.h+4<b.y && a.h>=linux_font_pixels(13)+linux_font_pixels(11)+12);
      desktop_widget_gallery_tap(a.x+5,a.y+5,730,380);
      desktop_widget_gallery_draw(730,380);
      desktop_widget_gallery_tap(a.x+5,b.y-1,730,380);
      assert(gallery.selected==0);
      desktop_widget_gallery_tap(b.x+5,b.y+5,730,380);
      assert(gallery.selected==1);
      gallery_select(gallery_count()-1,list.rows);
      desktop_widget_gallery_draw(730,380);
      assert(gallery.selected-gallery.top<list.rows);
      desktop_widget_gallery_tap(a.x+5,a.y+5,730,380);
      assert(gallery.selected==gallery.top);
    }
  }
  layout_smoke(frame);
  if (!getenv("WIDGET_CAPTURE")) puts("Widget 四個分類、三種字級、焦點留白與捲動命中通過");
}
