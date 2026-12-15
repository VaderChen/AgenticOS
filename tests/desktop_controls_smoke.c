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
  if (!strcmp(argv[1],"focus-expiry")) {
    assert(!desktop_widgets_request("focus\tstart",response,8));
    assert(desktop_widgets_request("focus\tstart",response,sizeof response));
    desktop_design_tick(hal.millis()+1500001);
    assert(desktop_widgets_request("focus\tstatus",response,sizeof response));
    assert(!strcmp(response,"v1\tfinished\t0\t1500000\n"));
    assert(!desktop_widgets_request("focus\tresume",response,sizeof response));
    assert(desktop_widgets_request("focus\tstart",response,sizeof response));
    assert(!strcmp(response,"v1\trunning\t1500000\t1500000\n"));
    puts("番茄鐘到期與重新開始通過");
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
