/* 透過正式桌面通道檢查已解鎖、鎖定與空間不足的回覆。 */
#undef NDEBUG
#include "../linux/shell/desktop-open.h"
#include "../linux/shell/desktop-design.h"
#include "../linux/ui/theme-runtime.h"
#include "../linux/input/keyboard.h"
#include "../linux/ui/surface.h"
#include "../linux/shell/windows.h"
#include "../linux/ui/font.h"
#include "../kernel/system.h"
#include "../kernel/ui.h"
#include "../kernel/kernel.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
void occlusion_begin(uint32_t *,int,int);
/* 只在測試時以 -Dhal=controls_test_clock 單獨編譯 desktop-design.c。
   計時只由測試程序的標準輸入推進，桌面通道和主機系統時鐘維持原狀。 */
static uint64_t virtual_ms;
static uint64_t widget_time(void) { return virtual_ms ? virtual_ms : hal.millis(); }
const Hardware controls_test_clock={.millis=widget_time};
static void tap(int x,int y) {
  desktop_design_draw(windows_width(),windows_height());
  desktop_design_tap(x,y,windows_width(),windows_height(),true);
  assert(desktop_design_pointer(x,y,false,windows_width(),windows_height()));
}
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
  bool clocked=!strcmp(argv[1],"serve-clock") || !strcmp(argv[1],"focus-clock-widget");
  if (clocked) virtual_ms=1000;
  if (!strcmp(argv[1],"focus-widget") || !strcmp(argv[1],"focus-clock-widget")) {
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
      tap(px,py);
      assert(desktop_widgets_request("focus\tstatus",response,sizeof response));
      char expected[80];
      snprintf(expected,sizeof expected,"v1\tidle\t%u\t%u\n",cycle[i]*60000,cycle[i]*60000);
      assert(!strcmp(response,expected));
    }
    assert(desktop_widgets_request("focus\tstart",response,sizeof response));
    tap(px,py);
    assert(desktop_widgets_request("focus\tstatus",response,sizeof response));
    assert(strstr(response,"v1\trunning\t")==response && strstr(response,"\t1500000\n"));
    int mode=x+width-70,start=x+25,reset=x+56;
    tap(reset,py);
    tap(mode,y+19);
    assert(desktop_widgets_request("focus\tstatus",response,sizeof response));
    assert(!strcmp(response,"v2\tidle\t1500000\t1500000\tfocus\t1\t1500000\n"));
    tap(start,py);
    tap(mode,y+19);
    assert(desktop_widgets_request("focus\tstatus",response,sizeof response));
    assert(strstr(response,"v2\trunning\t")==response);
    if (clocked) {
      virtual_ms+=1500000;
      desktop_design_tick(virtual_ms);
      assert(desktop_widgets_request("focus\tstatus",response,sizeof response));
      assert(!strcmp(response,"v2\trunning\t300000\t300000\tshort_break\t1\t1500000\n"));
      tap(start,py);
      tap(px,py);
      assert(desktop_widgets_request("focus\tstatus",response,sizeof response));
      assert(!strcmp(response,"v2\tpaused\t1500000\t1500000\tfocus\t2\t1500000\n"));
    }
    tap(reset,py);
    tap(mode,y+19);
    assert(desktop_widgets_request("focus\tstatus",response,sizeof response));
    assert(!strcmp(response,"v1\tidle\t1500000\t1500000\n"));
    if (clocked) {
      int gx,gy;
      assert(desktop_widgets_request("list",response,sizeof response));
      assert(sscanf(response,"v2\t%*d\t%*d\t%*d\t%d\t%d",&gx,&gy)==2);
      assert((x-gx)%64==0 && (y-gy)%64==0);
      for (int rows=2;rows>0;--rows) {
        char place[96];
        snprintf(place,sizeof place,"place\tpomodoro\t%d\t%d\t2\t%d",(x-gx)/64,(y-gy)/64,rows);
        assert(desktop_widgets_request(place,response,sizeof response));
        card=strstr(response,"\npomodoro\t");
        int left,top;
        assert(card && sscanf(card,"\npomodoro\t%*d\t%*d\t%*d\t%*d\t%d\t%d\t%d\t%d",
                              &left,&top,&width,&height)==4);
        assert(left==x && top==y && width==128 && height==rows*64);
        tap(x+64,y+19);
        tap(x+25,y+height-19);
        virtual_ms+=1500000;
        desktop_design_tick(virtual_ms);
        assert(desktop_widgets_request("focus\tstatus",response,sizeof response));
        assert(!strcmp(response,"v2\trunning\t300000\t300000\tshort_break\t1\t1500000\n"));
        if (rows==1) tap(x+64,y+19);
        else tap(x+93,y+height-19);
        assert(desktop_widgets_request("focus\tstatus",response,sizeof response));
        assert(!strcmp(response,"v2\trunning\t1500000\t1500000\tfocus\t2\t1500000\n"));
        tap(x+56,y+height-19);
        tap(x+64,y+19);
      }
      puts("兩格寬的番茄鐘在一格與兩格高度都能切換模式與跳過休息");
    }
    puts("桌面番茄鐘五種時長、模式開關、輪次重設與計時保護通過");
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
  struct pollfd fds[DESKTOP_OPEN_FDS+2];
  desktop_open_waiters(fds);
  assert(fds[0].fd>=0);
  puts("ready");
  fflush(stdout);
  for (;;) {
    uint64_t now=hal.millis();
    desktop_open_waiters(fds);
    fds[DESKTOP_OPEN_FDS]=theme_waiter(now);
    fds[DESKTOP_OPEN_FDS+1]=(struct pollfd){clocked ? 0 : -1,POLLIN,0};
    if (poll(fds,DESKTOP_OPEN_FDS+2,(int)theme_wait(now,25))<0 && errno!=EINTR) return 1;
    if (clocked && fds[DESKTOP_OPEN_FDS+1].revents) {
      char line[32];
      unsigned elapsed;
      if (!fgets(line,sizeof line,stdin)) return 0;
      assert(sscanf(line,"%u",&elapsed)==1);
      virtual_ms+=elapsed;
      desktop_design_tick(virtual_ms);
      puts("tick");
      fflush(stdout);
    }
    now=hal.millis();
    theme_poll(fds[DESKTOP_OPEN_FDS].revents,now);
    desktop_open_poll(fds,now,!locked);
  }
}
