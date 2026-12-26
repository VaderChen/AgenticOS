#define _GNU_SOURCE
#include "window_occlusion_raster.c"
#include "../linux/shell/screen-idle.c"
#include <assert.h>
static uint32_t panel[1280*720];
int main(void) {
  assert(linux_font_load("/fonts")>=2);
  desktop_set_language(1);
  occlusion_begin(panel,1280,720);
  screen_idle_start(hal.millis());
  char state[512];
  screen_saver_install(0);
  assert(screen_saver_request("set\tday-cycle\t1",state,sizeof state));
  screen_idle_start(hal.millis());
  screen_saver_install(0);
  assert(screen_saver_request("status",state,sizeof state) && strstr(state,"\"screen_saver\":\"day-cycle\""));
  assert(screen_saver_request("preview\tday-cycle",state,sizeof state));
  assert(screen_saver_active());
  uint64_t start=hal.millis();
  do {
    screen_saver_begin_frame();
    screen_saver_draw(1280,720,true,true);
    screen_saver_end_frame();
    usleep(2000);
  } while(!day->rendered && hal.millis()-start<4000);
  assert(day->rendered && day->frames.count==240);
  unsigned diff=0;
  for(unsigned i=0;i<DAY_PIXELS;i++){
    if(day->image[i]!=day->base[i]){
      assert(i/DAY_W<day->clouds.sky[i%DAY_W]);
      diff++;
    }
  }
  assert(diff>100 && day->base[500*DAY_W+300]!=0);
  for(int t=0;t<86400;t++)assert(cycle_second(t+1)==(cycle_second(t)+1)%86400);
  assert(screen_saver_request("preview\toff",state,sizeof state));
  screen_saver_begin_frame();
  screen_saver_end_frame();
  assert(!day && day_fd<0 && !day_pid);
  puts("全天縮時設定還原、跨日、雙畫格解碼、天空遮罩及資源回收通過");
}
