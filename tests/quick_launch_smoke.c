/* 透過正式視窗、輸入路徑與合成畫布驗證快速搜尋。 */
#undef NDEBUG
#define desktop_start_helper launch_fixture_helper
#define desktop_open_file launch_fixture_open
#include "../linux/shell/quick-launch.c"
#undef desktop_start_helper
#undef desktop_open_file
#include "../linux/input/clipboard.h"
#include "../linux/ui/font.h"
#include "../linux/input/keyboard.h"
#include <assert.h>
#include <time.h>

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t canvas[WIDTH*HEIGHT];
void occlusion_begin(uint32_t *,int,int);
void occlusion_draw_scene(void);
struct ControlRect occlusion_hint_box(enum WinId,unsigned);

static int fixture_write = -1;
static bool fixture_enabled, real_search;
static unsigned char opened_action;
static char opened_file[PATH_MAX];

pid_t desktop_start_helper(const char *path,char *const args[],int *output,bool merge_errors);
pid_t launch_fixture_helper(const char *path,char *const args[],int *output,bool merge_errors) {
  assert(!strcmp(path,"/opt/agenticos/agenticos") && !strcmp(args[1],"--files") &&
         !strcmp(args[2],"--ui") && !merge_errors);
  assert(!strcmp(args[3],search.scope == LAUNCH_RECENTS ? "recent-launch" : "search-home"));
  if (real_search) return desktop_start_helper(path,args,output,merge_errors);
  if (!fixture_enabled) return -1;
  int sockets[2];
  assert(fixture_write < 0 && !socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,sockets));
  pid_t child = fork();
  assert(child >= 0);
  if (!child) {
    close(sockets[0]);
    close(sockets[1]);
    for (;;) pause();
  }
  *output = sockets[0];
  fixture_write = sockets[1];
  return child;
}
unsigned char launch_fixture_open(unsigned char action,const char *path) {
  opened_action = action;
  snprintf(opened_file,sizeof opened_file,"%s",path);
  return 0;
}
static void file_hit(const char *path,const char *name) {
  char hex[2*PATH_MAX+1], packet[sizeof file_worker.line];
  assert(strlen(path)<PATH_MAX);
  for (size_t i=0; i<strlen(path); ++i) snprintf(hex+2*i,3,"%02x",(unsigned char)path[i]);
  int length=snprintf(packet,sizeof packet,"R\tf\t%s\t%s\t%s\n",hex,name,"/home/user/文件");
  assert(length>0 && (size_t)length<sizeof packet);
  assert(write(fixture_write,packet,(size_t)length)==length);
  quick_launch_tick(hal.millis());
}
static void release_fixture(void) {
  assert(fixture_write >= 0);
  close(fixture_write);
  fixture_write = -1;
  struct timespec interval = {.tv_nsec=1000000};
  for (int n=0; n<300 && file_worker.child>0; ++n) {
    nanosleep(&interval,NULL);
    poll_files(hal.millis());
  }
  assert(file_worker.child==0);
}
static void press(unsigned key) {
  on_key(key,true);
  on_key(key,false);
}
static void toggle(unsigned modifier) {
  on_key(modifier,true);
  on_key(KEY_SPACE,true);
  on_key(KEY_SPACE,true);
  on_key(KEY_SPACE,false);
  on_key(modifier,false);
}
static void tap(int x,int y) {
  assert(linux_surface_tap(x,y,WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
}
static void tap_footer(unsigned title) {
  occlusion_draw_scene();
  struct ControlRect hint=occlusion_hint_box(WIN_QUICK_LAUNCH,title);
  assert(hint.w==40 && hint.h==34);
  tap(hint.x+hint.w/2,hint.y+hint.h/2);
}
static void reply(unsigned nonce,const char *rows) {
  char text[512];
  assert(snprintf(text,sizeof text,"%u\n%s",nonce,rows) < (int)sizeof text);
  on_frame(APP_LAUNCHER_FRAME,text);
}
static void wait_request(void) {
  quick_launch_tick(hal.millis());
  assert(search.due);
  quick_launch_tick(search.due);
  assert(search.waiting);
}
static void request_recents(void) {
  quick_launch_tick(hal.millis());
  assert(search.due);
  quick_launch_tick(search.due);
  assert(!search.waiting && file_worker.fd >= 0);
}
static void screenshot(const char *path) {
  occlusion_draw_scene();
  FILE *file = fopen(path,"wb");
  assert(file && fprintf(file,"P6\n%d %d\n255\n",WIDTH,HEIGHT) > 0);
  for (unsigned y = 0; y < HEIGHT; ++y)
    for (unsigned x = 0; x < WIDTH; ++x) {
      uint32_t rgb = linux_display_pixel(x,y);
      unsigned char bytes[] = {rgb>>16,rgb>>8,rgb};
      assert(fwrite(bytes,1,sizeof bytes,file) == sizeof bytes);
    }
  assert(!fclose(file));
}

int main(int argc,char **argv) {
  assert(argc >= 2 && argc <= 4 && linux_font_load(argv[1]) >= 2);
  occlusion_begin(canvas,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  if (window_get(WIN_WIFI)->open) window_close(WIN_WIFI);
  on_frame('@',"simple");
  toggle(KEY_LEFT_ALT);
  assert(window_focus() == WIN_QUICK_LAUNCH && !keyboard_visible() && !*search.query);
  press(KEY_T);
  press(KEY_A);
  press(KEY_S);
  assert(!strcmp(search.query,"tas"));
  wait_request();
  unsigned task = search.serial;
  assert(search.n_systems == 2 && tools[search.systems[0]].window == WIN_MONITOR);
  press(KEY_DOWN);
  assert(search.selected == 1);
  press(KEY_UP);
  press(KEY_ENTER);
  assert(window_focus() == WIN_MONITOR && !window_get(WIN_QUICK_LAUNCH)->open);
  reply(task,"media.player\t過期內容\n");
  assert(!search.n_apps);
  window_close(WIN_MONITOR);

  on_frame('@',"advanced");
  toggle(KEY_LEFT_SUPER);
  desktop_set_language(1);
  clipboard_copy("媒體\n播放");
  on_key(KEY_LEFT_CTRL,true);
  press(KEY_PASTE);
  on_key(KEY_LEFT_CTRL,false);
  assert(!strcmp(search.query,"媒體 播放") && !keyboard_visible());
  on_frame('V',"語音草稿");
  assert(!strcmp(search.query,"媒體 播放"));
  wait_request();
  unsigned stale = search.serial;
  press(KEY_BACKSPACE);
  assert(!strcmp(search.query,"媒體 播"));
  wait_request();
  reply(stale,"media.h3-video\t舊結果\n");
  assert(!search.n_apps && search.waiting);
  reply(search.serial,"invalid id\t不合法\n");
  assert(search.waiting);
  quick_launch_tick(search.deadline);
  assert(search.failed && !search.waiting);
  tap_footer(T_hardware_refresh);
  assert(search.waiting && !search.failed);
  reply(search.serial,"media.player\t媒體播放\nstudio.notebook\t工作筆記\n");
  assert(search.n_apps == 2 && !search.waiting && !search.n_systems);
  occlusion_draw_scene();
  const struct Window *launch = window_get(WIN_QUICK_LAUNCH);
  tap(launch->x+60,launch->y+61);
  assert(!keyboard_visible());
  keyboard_toggle();
  assert(keyboard_visible());
  tap(launch->x+100,launch->y+36+SEARCH_TOP+ROW_H+8);
  assert(!window_get(WIN_QUICK_LAUNCH)->open && !keyboard_visible());
  on_frame('o',"工作筆記");
  on_frame(APP_DOCK_FRAME,"view\ta\tstudio.notebook");
  assert(window_focus() == WIN_APPS);
  window_close(WIN_APPS);
  assert(strstr(desktop_editor(),"語音草稿"));

  shell_bar_tap(4,WIDTH);
  press(KEY_HOME);
  for (int i = 0; i < 4; ++i) press(KEY_DOWN);
  press(KEY_ENTER);
  assert(window_focus() == WIN_QUICK_LAUNCH && !*search.query);
  desktop_set_language(2);
  desktop_select_input(1);
  press(KEY_S);
  press(KEY_A);
  assert(!*search.query);
  press(KEY_ENTER);
  assert(!strcmp(search.query,"さ") && window_focus() == WIN_QUICK_LAUNCH);
  wait_request();
  unsigned closing = search.serial;
  keyboard_reset();
  reply(closing,"media.player\t晚到的結果\n");
  assert(!window_get(WIN_QUICK_LAUNCH)->open && !*search.query && !search.n_apps);

  fixture_enabled = true;
  desktop_set_language(1);
  toggle(KEY_LEFT_SUPER);
  strcpy(search.query,"報告");
  wait_request();
  assert(fixture_write >= 0 && file_worker.fd >= 0 && search.waiting);
  file_hit("/home/user/文件/報告 1.md","報告 1.md");
  assert(search.n_files == 1 && search.selected == 0 && search.waiting);
  reply(search.serial,"studio.notebook\t報告筆記\n");
  assert(search.n_apps == 1 && search.n_files == 1 && search.selected == 1);
  file_hit("/home/user/文件/報告 2.md","報告 2.md");
  const char summary[] = "S\t0\t0\t0\n";
  assert(write(fixture_write,summary,sizeof summary-1)==sizeof summary-1);
  quick_launch_tick(hal.millis());
  assert(!search.file_partial && !search.file_failed && file_worker.fd < 0);
  if (argc >= 3) screenshot(argv[2]);
  on_key(KEY_LEFT_SHIFT,true);
  press(KEY_ENTER);
  on_key(KEY_LEFT_SHIFT,false);
  assert(opened_action == 'v' && !strcmp(opened_file,"/home/user/文件/報告 1.md"));
  assert(!window_get(WIN_QUICK_LAUNCH)->open && !search.n_files);
  release_fixture();

  toggle(KEY_LEFT_SUPER);
  strcpy(search.query,"舊查詢");
  wait_request();
  file_hit("/home/user/文件/舊查詢.md","舊查詢.md");
  assert(search.n_files == 1);
  strcpy(search.query,"新查詢");
  quick_launch_tick(hal.millis());
  assert(!search.n_files && file_worker.fd < 0);
  (void)send(fixture_write,"stale\n",6,MSG_NOSIGNAL);
  poll_files(hal.millis());
  assert(!search.n_files);
  release_fixture();
  if (!search.waiting) wait_request();
  assert(fixture_write >= 0);
  file_hit("/home/user/文件/新查詢.txt","新查詢.txt");
  const char partial[] = "S\t0\t1\t0\n";
  assert(write(fixture_write,partial,sizeof partial-1)==sizeof partial-1);
  quick_launch_tick(hal.millis());
  assert(search.file_partial && search.n_files == 1 && file_worker.fd < 0);
  press(KEY_ENTER);
  assert(opened_action == 'f' && !strcmp(opened_file,"/home/user/文件/新查詢.txt"));
  assert(!window_get(WIN_QUICK_LAUNCH)->open);
  release_fixture();
  linux_open_settings_search();
  assert(window_focus()==WIN_QUICK_LAUNCH && search.scope==LAUNCH_SETTINGS);
  strcpy(search.query,"brightness");
  quick_launch_tick(hal.millis()+1000);
  assert(count_results()==1 && !strcmp(search.settings[0].id,"display") &&
         !search.due && !search.waiting && file_worker.fd<0);
  on_frame(APP_LAUNCHER_FRAME,"1\nmedia.player\t媒體播放\n");
  assert(count_results()==1 && !search.n_apps);
  press(KEY_ESCAPE);
  assert(search.scope==LAUNCH_ALL && !search.n_settings);
  on_frame('@',"advanced");
  on_frame('C',"destination");
  on_frame('K',"");
  on_frame('V',"目前草稿");
  on_key(KEY_LEFT_CTRL,true); press(KEY_K); on_key(KEY_LEFT_CTRL,false);
  assert(window_focus() == WIN_QUICK_LAUNCH && quick_launch_conversations());
  assert(!strcmp(window_title(WIN_QUICK_LAUNCH),tr(T_chat_search_title)));
  strcpy(search.query,"報告");
  wait_request();
  assert(!search.n_systems && !search.n_apps && file_worker.fd < 0);
  char packet[512];
  snprintf(packet,sizeof packet,"chat-results\t%u\t24\nold-chat\t38\t上月實機測試\t整理硬體測試報告的結果\n",search.serial);
  on_frame(APP_LAUNCHER_FRAME,packet);
  assert(count_results() == 1 && more_chats() && !search.waiting);
  assert(search.chats[0].message == 38 && !strcmp(search.chats[0].id,"old-chat"));
  tap_footer(T_chat_search_more);
  assert(search.waiting && search.requested_chat == 24);
  snprintf(packet,sizeof packet,"chat-results\t%u\t0\ntitle-hit\t0\t報告備忘\t\n",search.serial);
  on_frame(APP_LAUNCHER_FRAME,packet);
  assert(count_results() == 2 && !more_chats() && search.chats[1].message == 0);
  const char *chat_image = getenv("AOS_CHAT_SEARCH_SCREENSHOT");
  if (chat_image) screenshot(chat_image);
  on_frame('C',"another");
  on_key(KEY_LEFT_SHIFT,true); press(KEY_ENTER); on_key(KEY_LEFT_SHIFT,false);
  assert(search.quote_error==T_chat_quote_target && !strcmp(desktop_conversation_draft(),"目前草稿"));
  on_frame('C',"destination");
  occlusion_draw_scene();
  struct ControlRect quote = occlusion_hint_box(WIN_QUICK_LAUNCH,T_chat_quote_excerpt);
  assert(quote.w && quote.h);
  tap(quote.x+quote.w/2,quote.y+quote.h/2);
  assert(!window_get(WIN_QUICK_LAUNCH)->open && !strcmp(desktop_quote_target(),"destination"));
  assert(!strcmp(desktop_conversation_draft(),"目前草稿\n\n> 上月實機測試 · #38\n> 整理硬體測試報告的結果\n\n"));

  char full[DESKTOP_EDIT_BYTES];
  memset(full,'x',sizeof full-1); full[sizeof full-1]=0;
  on_frame('K',""); on_frame('V',full);
  linux_open_conversation_search();
  strcpy(search.query,"報告"); wait_request();
  snprintf(packet,sizeof packet,"chat-results\t%u\t0\nold-chat\t38\t上月實機測試\t摘要\n",search.serial);
  on_frame(APP_LAUNCHER_FRAME,packet);
  on_key(KEY_LEFT_SHIFT,true); press(KEY_ENTER); on_key(KEY_LEFT_SHIFT,false);
  assert(search.quote_error==T_chat_quote_capacity && !strcmp(desktop_conversation_draft(),full));
  on_frame('K',"");
  on_key(KEY_LEFT_SHIFT,true); press(KEY_ENTER); on_key(KEY_LEFT_SHIFT,false);
  assert(!strcmp(desktop_conversation_draft(),"> 上月實機測試 · #38\n> 摘要\n\n"));
  on_frame('K',"");
  on_frame('@',"simple");
  assert(!desktop_quote_target() && !desktop_quote_excerpt("destination","上月實機測試",38,"摘要"));
  on_frame('@',"advanced");
  linux_open_conversation_search();
  strcpy(search.query,"報告"); wait_request();
  snprintf(packet,sizeof packet,"chat-results\t%u\t0\ntitle-hit\t0\t報告備忘\t\n",search.serial);
  on_frame(APP_LAUNCHER_FRAME,packet);
  press(KEY_ENTER);
  assert(!window_get(WIN_QUICK_LAUNCH)->open && !search.chats && search.scope == LAUNCH_ALL);
  assert(linux_open_recent_files() && quick_launch_title()==T_files_recent);
  request_recents();
  for (int i=0; i<RECENT_RESULTS; ++i) {
    char path[80], name[24];
    snprintf(name,sizeof name,"報告-%d.txt",i);
    snprintf(path,sizeof path,"/home/user/文件/%s",name);
    file_hit(path,name);
  }
  assert(write(fixture_write,summary,sizeof summary-1)==sizeof summary-1);
  quick_launch_tick(hal.millis());
  assert(count_results()==RECENT_RESULTS && file_worker.fd<0 && !search.file_failed);
  press(KEY_END);
  on_key(KEY_LEFT_SHIFT,true);
  press(KEY_ENTER);
  on_key(KEY_LEFT_SHIFT,false);
  assert(opened_action=='v' && !strcmp(opened_file,"/home/user/文件/報告-31.txt"));
  assert(!window_get(WIN_QUICK_LAUNCH)->open && !search.files);
  release_fixture();

  const char *recent_path = getenv("AOS_REAL_RECENT_FILE");
  if (recent_path) {
    real_search = true;
    assert(linux_open_recent_files());
    strcpy(search.query,"AGENTICOS-RECENT-FIXTURE");
    request_recents();
    const struct timespec interval = {.tv_nsec=2000000};
    for (int n=0; n<2500 && file_worker.fd>=0; ++n) {
      nanosleep(&interval,NULL);
      quick_launch_tick(hal.millis());
    }
    assert(file_worker.fd<0 && !search.file_failed && count_results()==1);
    const char *image = getenv("AOS_RECENT_FILE_SCREENSHOT");
    if (image) screenshot(image);
    press(KEY_ENTER);
    assert(opened_action=='f' && !strcmp(opened_file,recent_path));
  }
  if (argc == 4) {
    real_search = true;
    toggle(KEY_LEFT_SUPER);
    strcpy(search.query,"agenticos-launch-fixture");
    wait_request();
    const struct timespec interval = {.tv_nsec=2000000};
    for (int n=0; n<2500 && file_worker.fd>=0; ++n) {
      nanosleep(&interval,NULL);
      quick_launch_tick(hal.millis());
    }
    assert(file_worker.fd < 0 && !search.file_failed && search.n_files == 1);
    assert(!strcmp(search.files[0].path,argv[3]));
    press(KEY_ENTER);
    assert(opened_action == 'f' && !strcmp(opened_file,argv[3]));
  }
  puts("快速搜尋的應用程式、逐筆檔案結果、取消、鍵盤開啟與傳遞完整定位路徑驗證通過。");
  puts("最近開啟清單、32 筆上限、重新開啟與在資料夾中顯示驗證通過。");
  return 0;
}
