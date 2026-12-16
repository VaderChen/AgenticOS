/* 透過正式桌面通道檢查已解鎖、鎖定與空間不足的回覆。 */
#undef NDEBUG
#include "../linux/desktop-open.h"
#include "../linux/desktop-design.h"
#include "../linux/theme-runtime.h"
#include "../linux/keyboard.h"
#include "../linux/surface.h"
#include "../linux/windows.h"
#include "../linux/font.h"
#include "../kernel/system.h"
#include "../kernel/ui.h"
#include "../kernel/kernel.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
void occlusion_begin(uint32_t *,int,int);
int main(int argc,char **argv) {
  assert(argc==2);
  bool locked=!strcmp(argv[1],"locked"),small=!strcmp(argv[1],"small");
  int w=small?320:1440,h=small?240:900;
  static uint32_t panel[1440*900];
  assert(linux_font_load("/fonts")>=2);
  windows_size(w,h-LINUX_STATUS_HEIGHT);
  occlusion_begin(panel,w,h);
  desktop_set_language(1);
  char response[WIDGET_REPLY_LIMIT];
  assert(!desktop_widgets_request("list",response,12));
  assert(!desktop_widgets_request("show\tbad-id",response,sizeof response));
  assert(!desktop_widgets_request("hide\tclock\textra",response,sizeof response));
  assert(!keyboard_request("toggle",response,sizeof response));
  if (!strcmp(argv[1],"focus-widget")) {
    on_frame('@',"desktop");
    assert(desktop_widgets_request("show\tpomodoro",response,sizeof response));
    uint64_t until=hal.millis()+5000;
    while (theme_widget_pending(THEME_WIDGET_POMODORO)) {
      uint64_t now=hal.millis();
      assert(now<until);
      struct pollfd f=theme_waiter(now);
      assert(poll(&f,1,(int)theme_wait(now,25))>=0 || errno==EINTR);
      theme_poll(f.revents,hal.millis());
    }
    assert(desktop_widgets_request("list",response,sizeof response));
    char *card=strstr(response,"\npomodoro\t");
    int x,y,width,height;
    assert(card && sscanf(card,"\npomodoro\t%*d\t%*d\t%*d\t%*d\t%d\t%d\t%d\t%d",&x,&y,&width,&height)==4);
    assert(width>=128 && height>=64);
    int px=x+width-45,py=y+height-19;
    const unsigned cycle[]={45,60,5,15,25};
    for (unsigned i=0;i<5;++i) {
      desktop_design_draw(windows_width(),windows_height());
      desktop_design_tap(px,py,windows_width(),windows_height(),true);
      assert(desktop_design_pointer(px,py,false,windows_width(),windows_height()));
      assert(desktop_widgets_request("focus\tstatus",response,sizeof response));
      char expected[80];
      snprintf(expected,sizeof expected,"v1\tidle\t%u\t%u\n",cycle[i]*60000,cycle[i]*60000);
      assert(!strcmp(response,expected));
    }
    assert(desktop_widgets_request("focus\tstart",response,sizeof response));
    desktop_design_draw(windows_width(),windows_height());
    desktop_design_tap(px,py,windows_width(),windows_height(),true);
    assert(desktop_design_pointer(px,py,false,windows_width(),windows_height()));
    assert(desktop_widgets_request("focus\tstatus",response,sizeof response));
    assert(strstr(response,"v1\trunning\t")==response && strstr(response,"\t1500000\n"));
    puts("桌面番茄鐘循環切換五種時長與計時保護通過");
    return 0;
  }
  if (!strcmp(argv[1],"focus-expiry")) {
    assert(!desktop_widgets_request("focus\tstart",response,8));
    assert(desktop_widgets_request("focus\tstart",response,sizeof response));
    desktop_design_tick(hal.millis()+1500001);
    assert(desktop_widgets_request("focus\tstatus",response,sizeof response));
    assert(!strcmp(response,"v1\tfinished\t0\t1500000\n"));
    assert(!desktop_widgets_request("focus\tresume",response,sizeof response));
    assert(desktop_widgets_request("focus\tstart",response,sizeof response));
    assert(!strcmp(response,"v1\trunning\t1500000\t1500000\n"));
    assert(!desktop_widgets_request("focus\tset-5",response,sizeof response));
    desktop_design_tick(hal.millis()+1500001);
    assert(desktop_widgets_request("focus\tset-5",response,sizeof response));
    assert(!strcmp(response,"v1\tidle\t300000\t300000\n"));
    assert(desktop_widgets_request("focus\tstart",response,sizeof response));
    desktop_design_tick(hal.millis()+300001);
    assert(desktop_widgets_request("focus\tstatus",response,sizeof response));
    assert(!strcmp(response,"v1\tfinished\t0\t300000\n"));
    assert(!desktop_widgets_request("focus\tset-0",response,sizeof response));
    puts("番茄鐘到期、切換時長與重新開始通過");
    return 0;
  }
  desktop_open_start();
  struct pollfd fds[DESKTOP_OPEN_FDS+1];
  desktop_open_waiters(fds);
  assert(fds[0].fd>=0);
  puts("ready");
  fflush(stdout);
  for (;;) {
    uint64_t now=hal.millis();
    desktop_open_waiters(fds);
    fds[DESKTOP_OPEN_FDS]=theme_waiter(now);
    if (poll(fds,DESKTOP_OPEN_FDS+1,(int)theme_wait(now,25))<0 && errno!=EINTR) return 1;
    now=hal.millis();
    theme_poll(fds[DESKTOP_OPEN_FDS].revents,now);
    desktop_open_poll(fds,now,!locked);
  }
}
