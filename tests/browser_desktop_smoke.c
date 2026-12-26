/* 在隔離環境用正式桌面通道接收外部 CLI 與 MCP 要求，並驗證 Chrome 回傳畫面。 */
#undef NDEBUG
#define browser_pointer_middle forward_middle
#include "../linux/browser/client.c"
#undef browser_pointer_middle
#include "../linux/shell/desktop-open.h"
#include <assert.h>

void occlusion_begin(uint32_t *panel, int w, int h);

void browser_test_middle(int x, int y, int w, int h, bool dropped);

/* 在桌面與瀏覽器的交界逐次核對，避免誤送與漏送剛好抵銷。 */
static unsigned middle_calls;
bool browser_pointer_middle(int x,int y,int w,int h) {
  middle_calls++;
  return forward_middle(x,y,w,h);
}

static volatile sig_atomic_t reload_requested;
static volatile sig_atomic_t middle_requested;
static void request_reload(int signo) {
  if (signo==SIGUSR2) middle_requested = 1;
  else reload_requested = 1;
}

int main(void) {
  assert(signal(SIGUSR1,request_reload) != SIG_ERR);
  assert(signal(SIGUSR2,request_reload) != SIG_ERR);
  enum { W = 1280, H = 800 };
  static uint32_t panel[W*H];
  windows_size(W,H-LINUX_STATUS_HEIGHT);
  occlusion_begin(panel,W,H);
  desktop_open_start();
  struct pollfd fds[DESKTOP_OPEN_FDS+1];
  desktop_open_waiters(fds);
  assert(fds[0].fd >= 0);
  puts("LOCKED");
  fflush(stdout);
  bool available = false;
  unsigned requests = 0;
  unsigned frames = 0;
  uint64_t deadline = monotonic_ms()+15000;
  while (monotonic_ms() < deadline) {
    desktop_open_waiters(fds);
    if (!available && requests == 2 && fds[1].fd < 0) {
      assert(linkfd < 0);
      available = true;
      puts("READY");
      fflush(stdout);
    }

    fds[DESKTOP_OPEN_FDS]=(struct pollfd){.fd=browser_update_fd(),.events=POLLIN};
    int events = poll(fds,DESKTOP_OPEN_FDS+1,10);
    if (events < 0 && errno == EINTR) continue;
    assert(events >= 0);
    if (fds[0].revents & POLLIN) requests++;
    desktop_open_poll(fds,monotonic_ms(),available);
    browser_poll();
    if (middle_requested && frames) {
      middle_requested = 0;
      assert(window_focus()==WIN_BROWSER);
      const struct Window *win=window_get(WIN_BROWSER);
      int x=win->x+win->w/2, y=win->y+36+(win->h-40)/2;
      assert(window_at(x,y)==WIN_BROWSER);
      browser_test_middle(x,y+LINUX_STATUS_HEIGHT,W,H,true);
      assert(middle_calls==0);
      browser_test_middle(-1,-1,W,H,false);
      assert(middle_calls==0);
      window_open(WIN_SETTINGS);
      assert(window_at(x,y)==WIN_SETTINGS);
      browser_test_middle(x,y+LINUX_STATUS_HEIGHT,W,H,false);
      assert(middle_calls==0);
      window_close(WIN_SETTINGS);
      assert(window_at(x,y)==WIN_BROWSER);
      browser_test_middle(x,y+LINUX_STATUS_HEIGHT,W,H,false);
      assert(middle_calls==1);
      puts("MIDDLE");
      fflush(stdout);
      deadline=monotonic_ms()+6000;
    }
    if (reload_requested && frames) {
      reload_requested = 0;
      assert(window_focus()==WIN_BROWSER);
      assert(browser_key(KEY_F5,true) && browser_key(KEY_F5,false));
      puts("F5");
      fflush(stdout);
      deadline=monotonic_ms()+6000;
    }
    if (fds[DESKTOP_OPEN_FDS].revents & POLLIN) {
      pthread_mutex_lock(&lock);
      if (first_content && width && height) frames++;
      pthread_mutex_unlock(&lock);
      if (frames == 1) {
        assert(window_focus()==WIN_BROWSER);
        puts("FRAME");
        fflush(stdout);
        deadline=monotonic_ms()+6000;
      }
    }
  }
  assert(available && frames);
  printf("Chrome 已接收 %u 次畫面更新。\n",frames);
  browser_close();
  return 0;
}
