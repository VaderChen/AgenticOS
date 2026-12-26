// 使用真實的視窗管理器與獨立通道，模擬各 WebView 引擎回覆。
#undef NDEBUG
#include "../linux/webview/client.c"
#include "../linux/apps/app-view.c"
#include "../linux/ui/font.h"
#include <assert.h>
#include "../linux/shell/desktop-open.h"
#include <poll.h>
void occlusion_begin(uint32_t *,int,int);
static uint32_t canvas[960*600];
static int start(unsigned slot) {
  int pair[2];
  assert(socketpair(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK,0,pair)==0);
  clients[slot].channel=pair[0];
  clients[slot].opened=hal.millis();
  app_view_message('o',"Test");
  app_view_message(APP_DOCUMENT_FRAME,"window\tstudio.example");
  app_view_message('b',"<button>OK</button>");
  assert(app_view_owner()==content_window(slot) && wc==clients+slot);
  assert(window_focus()==app_view_owner() && wc->attached);
  struct WebPacket hello={.type=WEB_READY};
  assert(write(pair[1],&hello,sizeof hello)==sizeof hello);
  webview_poll_frame();
  assert(wc->ready);
  return pair[1];
}
int main(int argc,char **argv) {
  assert(linux_font_load("/fonts")>=2);
  desktop_set_language(1);
  occlusion_begin(canvas,960,600);
  linux_surface_draw(960,600-LINUX_STATUS_HEIGHT);
  window_close(WIN_WIFI);
  int peers[CONTENT_LIMIT];
  for(unsigned i=0;i<CONTENT_LIMIT;i++) peers[i]=start(i);
  app_view_message('o',"Overflow");
  app_view_message(APP_DOCUMENT_FRAME,"window\tstudio.example");
  app_view_message('b',"overflow");
  for(unsigned i=0;i<CONTENT_LIMIT;i++) {
    assert(!strcmp(app_window_title(content_window(i)),"Test"));
    assert(clients[i].ready && clients[i].attached);
  }
  window_close(content_window(1));
  close(peers[1]);
  window_open(WIN_CONTENT);
  assert(wc==clients && wc->ready && !clients[1].attached);
  peers[1]=start(1);
  char reply[WINDOWS_REPLY_LIMIT];
  strcpy(views[1].title,"Test\tB\n安全");
  assert(windows_request("list-details",reply,sizeof reply));
  assert(strstr(reply,"app2\t0\t0\t1\t1\tstudio.example\tTest B 安全\n"));
  assert(windows_request("list-all",reply,sizeof reply) && strstr(reply,"app2\t0\t0\t1\n"));
  if(argc==2 && !strcmp(argv[1],"serve")){
    desktop_open_start();
    FILE *ready=fopen("/tmp/window-ready","w");
    assert(ready && !fclose(ready));
    uint64_t until=hal.millis()+20000;
    while(hal.millis()<until && access("/tmp/window-done",F_OK)){
      struct pollfd waiters[DESKTOP_OPEN_FDS];
      desktop_open_waiters(waiters);
      poll(waiters,DESKTOP_OPEN_FDS,20);
      desktop_open_poll(waiters,hal.millis(),true);
    }
    assert(!access("/tmp/window-done",F_OK));
  }
  for(unsigned i=0;i<CONTENT_LIMIT;i++) {
    window_close(content_window(i));
    close(peers[i]);
  }
  puts("WebView 多視窗通道、焦點、上限與重開測試通過");
}
