#include "window_occlusion_raster.c"
#include "../linux/shell/desktop-open.h"
#include <stdio.h>
#include "../linux/wallpaper/aquarium-clock.h"
#include <unistd.h>
#include <poll.h>
enum { W=1280,H=720 };
static uint32_t rgb[W*H],out[W*H];
static void paint(const char *name){
  occlusion_begin(rgb,W,H);
  occlusion_draw_scene();
  occlusion_finish(out);
  if(!name)return;
  FILE *f=fopen(name,"wb");assert(f);
  fprintf(f,"P6\n%d %d\n255\n",W,H);
  for(int j=0;j<W*H;j++){
    fputc(out[j]>>16&255,f);fputc(out[j]>>8&255,f);fputc(out[j]&255,f);
  }
  assert(!fclose(f));
}
static void aquarium_timing(void){
  for(unsigned hz=60;hz<=240;hz+=30){
    uint64_t base=UINT64_C(86400000)*365+123;
    uint64_t last=aq_frame_at(base);
    unsigned renders=0;
    for(unsigned i=1;i<=10*hz;i++){
      uint64_t now=base+i*1000/hz,frame=aq_frame_at(now);
      assert(aq_frame_start(frame)<=now && aq_frame_start(frame+1)>now);
      if(frame!=last)renders++;
      last=frame;
    }
    assert(renders==300);
  }
  assert(aq_frame_at(999)==29 && aq_frame_at(1000)==30);
  assert(aq_frame_at(2000)==60);
}
int main(void){
  aquarium_timing();
  assert(linux_font_load("/fonts")>=2);
  screen_idle_start(hal.millis());
  desktop_set_language(1);
  paint(NULL);
  char reply[256];
  on_frame(APP_LAUNCHER_FRAME,"aquariums\t3");
  on_frame(APP_LAUNCHER_FRAME,"aquarium-open\t2");
  paint("/tmp/settings.ppm");
  assert(occlusion_hint_box(WIN_DISPLAY,T_aquarium_preview).w>40);
  assert(occlusion_hint_box(WIN_DISPLAY,T_aquarium_type).w>80);
  screen_idle_panel_key(KEY_ENTER,false);
  paint("/tmp/menu.ppm");
  assert(occlusion_hint_box(WIN_DISPLAY,T_aquarium_fresh).w>80);
  screen_idle_panel_key(KEY_UP,false);
  screen_idle_panel_key(KEY_ENTER,false);
  screen_idle_panel_tap(26,120,700);
  assert(screen_saver_request("status",reply,sizeof reply) && strstr(reply,"freshwater"));
  screen_idle_panel_tap(270,72,700);
  screen_idle_panel_tap(270,150,700);
  screen_idle_panel_tap(26,120,700);
  assert(screen_saver_request("status",reply,sizeof reply) && strstr(reply,"marine"));
  assert(screen_saver_request("set\tfreshwater\t1",reply,sizeof reply));
  assert(screen_saver_request("wallpaper\tmarine",reply,sizeof reply));
  assert(screen_saver_wallpaper());
  window_close(WIN_DISPLAY);
  home_mode=HOME_DESKTOP;
  paint("/tmp/wall.ppm");
  assert(screen_saver_wait(hal.millis()+50,500)==0);
  uint64_t input=hal.millis();
  screen_saver_input(input);
  assert(screen_saver_wait(input+50,500)==100);
  screen_saver_input(input+90);
  assert(screen_saver_wait(input+150,500)==90 && screen_saver_wait(input+240,500)==0);
  screen_idle_start(hal.millis());
  assert(screen_saver_request("status",reply,sizeof reply));
  assert(strstr(reply,"freshwater") && strstr(reply,"\"wallpaper\":\"marine\""));
  uint64_t now=hal.millis();
  screen_idle_activity(now);
  assert(screen_idle_wait(now,70000)==60000);
  screen_idle_poll(now+60000,true);
  assert(!screen_saver_active());
  screen_idle_poll(now+61000,false);
  screen_idle_poll(now+120999,false);
  assert(!screen_saver_active());
  screen_idle_poll(now+121000,false);
  assert(screen_saver_active());
  paint("/tmp/idle.ppm");
  assert(!desktop_bar_height && screen_saver_wait(hal.millis()+50,500)==0);
  uint32_t *previous=malloc(sizeof out);
  memcpy(previous,out,sizeof out);
  poll(NULL,0,90);
  uint64_t tick=hal.millis();
  assert(screen_saver_refresh(tick) && occlusion_retained_update());
  assert(!screen_saver_refresh(tick));
  occlusion_finish(out);
  assert(memcmp(previous,out,sizeof out)!=0);
  free(previous);
  on_key(KEY_ENTER,true);on_key(KEY_ENTER,false);
  assert(!screen_saver_active());
  assert(screen_saver_request("preview\tmarine",reply,sizeof reply));
  assert(strstr(reply,"\"playing\":\"marine\"") && strstr(reply,"\"screen_saver\":\"freshwater\""));
  assert(strstr(reply,"\"max_fps\":30"));
  paint("/tmp/preview.ppm");
  assert(screen_saver_refresh(hal.millis()+50));
  desktop_invalidate();
  assert(!screen_saver_refresh(hal.millis()+100));
  linux_pointer(123,123,true,false);
  linux_pointer(123,123,false,false);
  assert(!screen_saver_active());
  on_frame(APP_LAUNCHER_FRAME,"aquariums\t1");
  assert(!screen_saver_wallpaper() && !screen_saver_request("preview\tmarine",reply,sizeof reply));
  on_frame(APP_LAUNCHER_FRAME,"aquariums\t3");
  linux_open_wallpaper();
  paint(NULL);
  assert(occlusion_hint_box(WIN_DISPLAY,T_aquarium_title).w>0);
  assert(screen_saver_request("set\tmarine\tkeep",reply,sizeof reply));
  assert(strstr(reply,"\"screen_saver\":\"marine\"") && strstr(reply,"\"minutes\":1"));
  assert(!screen_saver_request("set\tmarine\t7",reply,sizeof reply));
  assert(screen_saver_request("preview\tfreshwater",reply,sizeof reply));
  assert(screen_saver_request("preview\toff",reply,sizeof reply) && !screen_saver_active());
  assert(strstr(reply,"\"playing\":\"off\"") && strstr(reply,"\"screen_saver\":\"marine\""));
  desktop_open_start();
  FILE *ready=fopen("/tmp/ready","w");assert(ready && !fclose(ready));
  uint64_t end=hal.millis()+9000;
  while(hal.millis()<end && access("/tmp/done",F_OK)){
    struct pollfd waiters[DESKTOP_OPEN_FDS];
    desktop_open_waiters(waiters);
    poll(waiters,DESKTOP_OPEN_FDS,20);
    desktop_open_poll(waiters,hal.millis(),true);
  }
  assert(!access("/tmp/done",F_OK));
  puts("水族箱安裝、選單、閒置、暫停、自動喚醒、切換場景與移除通過");
}
