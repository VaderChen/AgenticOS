/* 在 Linux 測試容器以同一帳號查詢自己的檔案與本機通訊端。 */
#undef NDEBUG
#include "../linux/process-view.c"
#include "../linux/clipboard.h"
#include "../linux/font.h"
#include "../linux/shell-menu.h"
#include <assert.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/prctl.h>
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

static void press(unsigned scan) {
  on_key(scan,true);
  on_key(scan,false);
}

static void shortcut(unsigned modifier,unsigned scan) {
  on_key(modifier,true);
  press(scan);
  on_key(modifier,false);
}

static void verify_process_search(int left,int right) {
  enum { SCAN_A = 30 };
  shortcut(KEY_LEFT_CTRL,KEY_F);
  assert(monitor_search_editor() && desktop_clipboard_editor() == monitor_search_editor());
  press(KEY_D);
  assert(!strcmp(monitor_search_editor(),"d") && visible_processes() >= 1);
  press(KEY_BACKSPACE);
  assert(!*monitor_search_editor());

  desktop_select_input(1);
  press(SCAN_A);
  press(KEY_ENTER);
  assert(monitor_search_editor() && !strcmp(monitor_search_editor(),"日"));
  assert(visible_processes() == 1 && visible_process(0)->pid == (unsigned)getpid());
  draw(getenv("AOS_PROC_SEARCH_SCREENSHOT"));

  struct ControlRect clear = clear_search_button(search_field(left,right));
  tap(clear.x+12,clear.y+14);
  assert(monitor_search_editor() && !*monitor_search_editor() && visible_processes() == snapshot()->count);
  desktop_select_input(0);
  clipboard_copy("DESKTOP");
  shortcut(KEY_LEFT_CTRL,KEY_PASTE);
  assert(visible_processes() == 1 && visible_process(0)->pid == (unsigned)getpid());
  press(KEY_ESCAPE);
  assert(!monitor_search_editor() && !*filter.text && !filter.indices);

  struct ControlRect field = search_field(left,right);
  tap(field.x+40,field.y+12);
  assert(monitor_search_editor());
  char pid[24];
  snprintf(pid,sizeof pid,"%u",(unsigned)getpid());
  clipboard_copy(pid);
  shortcut(KEY_LEFT_CTRL,KEY_PASTE);
  press(KEY_ENTER);
  assert(!monitor_search_editor() && !detail_pid && visible_processes() == 1);
  press(KEY_ENTER);
  assert(detail_pid == (unsigned)getpid());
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
  assert(!prctl(PR_SET_NAME,"日 desktop",0,0,0));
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
  int right = window->w-4-15;
  const int left = 186;
  verify_process_search(left,right);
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
  assert(!detail_pid && visible_processes() == 1 && *filter.text);
  key(KEY_ESCAPE);
  assert(!*filter.text && !filter.indices && window_get(WIN_MONITOR)->open);
  window_close(WIN_MONITOR);
  assert(!process_view_resources_pending());
  puts("程序搜尋、系統輸入法、剪貼簿、開啟檔案、通訊端、捲動與返回詳情均通過。");
}
