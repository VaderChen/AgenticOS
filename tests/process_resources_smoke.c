/* 在 Linux 測試容器以同一帳號查詢自己的檔案與本機通訊端。 */
#undef NDEBUG
#include "../linux/process-view.c"
#include "../linux/font.h"
#include "../linux/shell-menu.h"
#include <assert.h>
#include <netinet/in.h>
#include <poll.h>
#include <time.h>

enum { WIDTH = 960, HEIGHT = 600, DESKTOP_HEIGHT = HEIGHT-LINUX_STATUS_HEIGHT };
static uint32_t frame[WIDTH*HEIGHT], pixels[WIDTH*HEIGHT];
void occlusion_begin(uint32_t *,int,int);
void occlusion_finish(uint32_t *);

static void draw(const char *path) {
  occlusion_begin(frame,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,DESKTOP_HEIGHT);
  occlusion_finish(pixels);
  if (!path) return;
  FILE *file = fopen(path,"wb");
  assert(file);
  fprintf(file,"P6\n%d %d\n255\n",WIDTH,HEIGHT);
  for (size_t i = 0; i < WIDTH*HEIGHT; ++i) {
    fputc(pixels[i]>>16&255,file);
    fputc(pixels[i]>>8&255,file);
    fputc(pixels[i]&255,file);
  }
  assert(!fclose(file));
}

static void tap(int x,int y) {
  const struct Window *w = window_get(WIN_MONITOR);
  assert(linux_surface_tap(w->x+2+x,w->y+36+y,WIDTH,DESKTOP_HEIGHT));
}

static void key(unsigned scan) {
  assert(linux_surface_key(scan,true));
  linux_surface_key(scan,false);
}

static void finish(void) {
  uint64_t deadline = hal.millis()+9500;
  while (process_view_resources_pending() && hal.millis()<deadline) {
    struct pollfd input = {process_view_resources_fd(),POLLIN,0};
    poll(&input,1,20);
    process_view_poll_resources();
  }
  assert(!process_view_resources_pending() && resources.ended);
}

int main(int argc,char **argv) {
  assert(argc == 2 && getuid() != 0 && linux_font_load("/fonts") >= 2);
  int handle[40];
  for (size_t i = 0; i < sizeof handle/sizeof *handle; ++i) {
    handle[i] = open(argv[1],O_RDWR | O_CREAT | O_CLOEXEC,0600);
    assert(handle[i]>=0);
  }
  int listener = socket(AF_INET,SOCK_STREAM | SOCK_CLOEXEC,0);
  assert(listener >= 0);
  struct sockaddr_in loopback = {.sin_family=AF_INET,.sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
  assert(!bind(listener,(struct sockaddr *)&loopback,sizeof loopback) && !listen(listener,1));
  socklen_t length = sizeof loopback;
  assert(!getsockname(listener,(struct sockaddr *)&loopback,&length));
  char address[32];
  snprintf(address,sizeof address,"127.0.0.1:%u",ntohs(loopback.sin_port));

  desktop_set_language(1);
  draw(NULL);
  window_close(WIN_WIFI);
  linux_open_panel(WIN_MONITOR);
  tap(38,98);
  uint64_t deadline = hal.millis()+5000;
  int own = -1;
  while (own < 0 && hal.millis()<deadline) {
    struct pollfd sample = {monitor_fd(),POLLIN,0};
    poll(&sample,1,20);
    monitor_poll();
    const struct Snapshot *s = snapshot();
    for (int i = 0; i < s->count; ++i)
      if (s->rows[i].pid == (unsigned)getpid()) own = i;
  }
  assert(own >= 0 && resources.available);
  const struct Window *window = window_get(WIN_MONITOR);
  int right = window->w-4-15, h = window->h-40;
  const int left = 186;
  process_view_scroll_to((size_t)own,h);
  tap(left+42,LIST_Y+(own-first)*STEP+12);
  assert(detail_pid == (unsigned)getpid() && detail_process());
  struct ControlRect files = resource_button(left,right,RESOURCE_FILES);
  tap(files.x+18,files.y+15);
  assert(resources.page == RESOURCE_FILES && process_view_resources_pending());
  finish();
  assert(resources.count >= 40 && !resources.notice);
  for (size_t i = 0; i < sizeof handle/sizeof *handle; ++i) {
    bool present = false;
    for (size_t j = 0; j < resources.count; ++j)
      if (resources.rows[j].fd == (unsigned)handle[i] && !strcmp(resources.rows[j].title,argv[1]))
        present = true;
    assert(present);
  }
  key(KEY_END);
  assert(resources.first > 0);
  draw(getenv("AOS_PROC_FILES_SCREENSHOT"));
  key(KEY_TAB);
  assert(resources.page == RESOURCE_SOCKETS);
  finish();
  bool present = false;
  for (size_t j = 0; j < resources.count; ++j)
    if (resources.rows[j].fd == (unsigned)listener && !strcmp(resources.rows[j].title,"TCP  LISTEN") &&
        !strcmp(resources.rows[j].address,address)) present = true;
  assert(present);
  draw(getenv("AOS_PROC_SOCKETS_SCREENSHOT"));

  key(KEY_F5);
  assert(resources.page == RESOURCE_SOCKETS && process_view_resources_pending());
  key(KEY_TAB);
  assert(resources.page == RESOURCE_FILES && resources.queued);
  finish();
  assert(resources.count >= 40 && !resources.notice);
  key(KEY_ESCAPE);
  assert(resources.page == RESOURCE_NONE && detail_pid == (unsigned)getpid());
  key(KEY_ESCAPE);
  assert(!detail_pid);
  window_close(WIN_MONITOR);
  assert(!process_view_resources_pending());
  puts("程序開啟檔案、通訊端、捲動、切換、刷新與返回詳情均通過。");
}
