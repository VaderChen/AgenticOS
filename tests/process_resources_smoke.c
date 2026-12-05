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

static int tree_row_for(unsigned pid) {
  int count = visible_processes();
  assert(tree_ready());
  for (int i = 0; i < count; i++)
    if (visible_process(i)->pid == pid) return i;
  return -1;
}

static void fixture_process(unsigned pid,unsigned parent,unsigned start,int cpu,const char *name) {
  char line[180];
  snprintf(line,sizeof line,"P\t%u\t%u\t%u\tS\t1\t0\t%d\t512\t1024\t1\t%s",pid,start,parent,cpu,name);
  assert(process_view_append(line));
}

static void verify_tree_projection(int left,int right) {
  assert(!detail_pid && !*filter.text);
  order = BY_PID;
  descending = false;
  process_view_begin();
  fixture_process(1,0,1,1,"init");
  fixture_process(5,1,12,5,"agenticos");
  fixture_process(7,5,13,10,"agenticos-desktop");
  fixture_process(8,5,14,100,"Chrome Helper");
  fixture_process(9,8,15,15,"renderer");
  fixture_process(11,42,18,22,"private parent");
  char hidden[] = "U\t42";
  assert(process_view_append(hidden));
  fixture_process(12,5,10,8,"older than parent");
  fixture_process(45,46,20,10,"cycle a");
  fixture_process(46,45,20,10,"cycle b");
  process_view_end();
  struct ControlRect toggle = tree_button(left,right);
  tap(toggle.x+8,toggle.y+12);
  assert(tree.enabled && visible_processes() == current.count);
  assert(tree.rows[tree_row_for(7)].depth == 2 && tree.rows[tree_row_for(9)].depth == 3);
  assert(tree.rows[tree_row_for(11)].depth == 0 && tree.rows[tree_row_for(12)].depth == 0);
  assert(tree_row_for(45) >= 0 && tree_row_for(46) >= 0);
  assert(tree.rows[tree_row_for(45)].depth + tree.rows[tree_row_for(46)].depth == 1);

  int row = tree_row_for(5);
  struct Columns c = columns(left,right-24);
  tap(c.name+18,LIST_Y+STEP*row+10);
  assert(tree_row_for(5) == row && tree_row_for(8)<0 && tree_row_for(9)<0);
  key(KEY_RIGHT);
  assert(tree_row_for(8)>=0 && tree.selection.pid==5);
  key(KEY_RIGHT);
  assert(tree.selection.pid==7);
  key(KEY_LEFT);
  assert(tree.selection.pid==5);
  key(KEY_LEFT);
  assert(tree_row_for(9)<0);

  shortcut(KEY_LEFT_CTRL,KEY_F);
  clipboard_copy("ChRoMe");
  shortcut(KEY_LEFT_CTRL,KEY_PASTE);
  assert(visible_processes() == 3 && tree.matches == 1);
  assert(visible_process(0)->pid == 1 && visible_process(1)->pid == 5 && visible_process(2)->pid == 8);
  assert(tree_row_for(7) < 0 && tree_row_for(9) < 0);
  key(KEY_ENTER);
  key(KEY_ENTER);
  assert(detail_pid == 8 && detail_start == 14);
  key(KEY_ESCAPE);
  key(KEY_ESCAPE);
  assert(!detail_pid && !*filter.text && tree_row_for(8) < 0);
  draw(getenv("AOS_PROC_TREE_COLLAPSED_SCREENSHOT"));

  /* 同 PID 的新程序使用自己的啟動時間，舊程序的收合不套用到新程序。 */
  process_view_begin();
  fixture_process(1,0,1,1,"init");
  fixture_process(5,1,24,5,"agenticos");
  fixture_process(7,5,25,30,"agenticos-desktop");
  fixture_process(8,5,25,100,"Chrome Helper");
  fixture_process(9,8,25,60,"renderer");
  process_view_end();
  assert(visible_processes()==5 && tree.collapsed_count==0);
  tap(c.cpu+12,HEAD_Y+12);
  assert(visible_processes()==5 && visible_process(0)->pid==1 && visible_process(1)->pid==5);
  assert(visible_process(2)->pid==8 && visible_process(3)->pid==9 && visible_process(4)->pid==7);
  draw(getenv("AOS_PROC_TREE_SCREENSHOT"));
  key(KEY_F6);
  assert(!tree.enabled && !tree.rows && visible_process(0)->pid==8);

  /* 大量父子層級不依賴 C 的遞迴堆疊。 */
  key(KEY_F6);
  process_view_begin();
  for (unsigned i = 1; i <= 5000; i++) fixture_process(i,i-1,i,5,"child");
  process_view_end();
  assert(visible_processes()==5000 && tree.rows[4999].depth==4999);
  assert(visible_process(4999)->pid==5000);
  puts("程序樹的排序、鍵盤操作、搜尋路徑、PID 重用、異常父程序與深層快照均通過。");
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

static void verify_locations(void) {
  assert(resources.locations);
  key(KEY_TAB);
  assert(resources.page == RESOURCE_LOCATIONS && process_view_resources_pending());
  finish();
  char exe[PATH_MAX], cwd[PATH_MAX];
  ssize_t length = readlink("/proc/self/exe",exe,sizeof exe-1);
  assert(length>0 && getcwd(cwd,sizeof cwd));
  exe[length] = 0;
  assert(resources.places[LOC_EXE].state == LOC_OK && !strcmp(resources.places[LOC_EXE].path,exe));
  assert(resources.places[LOC_CWD].state == LOC_OK && !strcmp(resources.places[LOC_CWD].path,cwd));
  key(KEY_DOWN);
  assert(resources.location_focus == LOC_EXE*LOC_ACTIONS+LOC_COPY);
  shortcut(KEY_LEFT_CTRL,KEY_COPY);
  char text[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(text) && !strcmp(text,exe));
  draw(getenv("AOS_PROC_LOCATIONS_SCREENSHOT"));
  key(KEY_UP);
  assert(resources.location_focus == LOC_CWD*LOC_ACTIONS+LOC_OPEN);
  key(KEY_ENTER);
  assert(window_focus() == WIN_FILES);
  uint64_t deadline = hal.millis()+5000;
  while (!files_can_transfer(FILE_SELECT_ALL) && hal.millis()<deadline) {
    struct pollfd listing = {files_fd(),POLLIN,0};
    poll(&listing,1,20);
    files_poll();
  }
  assert(files_can_transfer(FILE_SELECT_ALL));
  draw(getenv("AOS_PROC_LOCATIONS_FILES_SCREENSHOT"));
  window_close(WIN_FILES);
  assert(window_focus() == WIN_MONITOR);
  key(KEY_LEFT);
  assert(resources.page == RESOURCE_SOCKETS);
  finish();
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
  key(KEY_F6);
  int self_row = tree_row_for((unsigned)getpid());
  assert(self_row >= 0);
  int parent_row = tree_row_for((unsigned)getppid());
  if (parent_row >= 0) {
    assert(parent_row < self_row && tree.rows[parent_row].depth + 1 == tree.rows[self_row].depth);
    assert(tree.nodes[tree.rows[self_row].index].parent == tree.rows[parent_row].index);
  }
  key(KEY_F6);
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
  verify_locations();

  key(KEY_F5);
  assert(resources.page == RESOURCE_SOCKETS && process_view_resources_pending());
  key(KEY_LEFT);
  assert(resources.page == RESOURCE_FILES && resources.queued);
  finish();
  assert(resources.count >= 40 && !resources.notice);
  key(KEY_ESCAPE);
  assert(resources.page == RESOURCE_NONE && detail_pid == (unsigned)getpid());
  key(KEY_ESCAPE);
  assert(!detail_pid && visible_processes() == 1 && *filter.text);
  key(KEY_ESCAPE);
  assert(!*filter.text && !filter.indices && window_get(WIN_MONITOR)->open);
  verify_tree_projection(left,right);
  window_close(WIN_MONITOR);
  assert(!tree.nodes && !tree.collapsed && !tree.enabled);
  assert(!process_view_resources_pending());
  puts("程序搜尋、系統輸入法、剪貼簿、執行位置、檔案管理器、通訊端、捲動與返回詳情均通過。");
}
