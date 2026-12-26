#define _POSIX_C_SOURCE 200809L
#ifndef AGENTICOS_LINUX
#define AGENTICOS_LINUX
#endif
#include "../linux/connectivity/bluetooth-view.c"
#undef NDEBUG
#include <assert.h>

static int test_fd, raised, sessions;
static uint64_t time_ms = 50000;
static uint64_t sample_time(void) { return time_ms; }
const Hardware hal = {.millis=sample_time};
static enum WinId focused = WIN_BLUETOOTH;
enum WinId window_focus(void) { return focused; }
void linux_open_panel(enum WinId id) { assert(id==WIN_BLUETOOTH); focused=id; ++raised; }
void window_close(enum WinId id) { assert(id==WIN_BLUETOOTH); bluetooth_close(); }
const char *tr(unsigned id) { (void)id; return "藍牙"; }
void label(int x,int y,const char *s,uint32_t c,int scale,int right) {
  (void)x;(void)y;(void)c;(void)scale;(void)right;assert(s);
}
void row_label(int x,int y,int w,int h,const char *s,uint32_t color,int scale,bool centered) {
  (void)centered; assert(w>0 && h>0); label(x,y,s,color,scale,x+w);
}
void rounded(int x,int y,int w,int h,int r,unsigned c) {(void)x;(void)y;(void)w;(void)h;(void)r;(void)c;}
int text_width(const char *s) { return (int)strlen(s)*8; }
int wrap(int x,int y,int right,const char *s,int lo,int hi,uint32_t color) {
  (void)x;(void)right;(void)s;(void)lo;(void)hi;(void)color;return y+20;
}
static unsigned hint_titles[8], hints;
static struct ControlRect hint_boxes[8];
void control_hint(struct ControlRect box,unsigned title) {
  assert(hints < sizeof hint_titles/sizeof *hint_titles);
  hint_boxes[hints]=box;
  hint_titles[hints++]=title;
}
void linux_icon(enum Icon id,int x,int y,int size,uint32_t color,int value) {
  (void)id;(void)x;(void)y;(void)size;(void)color;(void)value;
}
void desktop_invalidate(void) {}
void input_caret_reset(void) {}
void input_draw_line(int x, int y, int right, const char *value, const char *placeholder, bool focused) {
  assert(x < right && y >= 0 && value && !placeholder && focused == bluetooth_editing());
}
static unsigned animations;
void linux_activity(int x, int y, unsigned tint) { (void)x; (void)y; assert(tint == ACCENT); ++animations; }
pid_t desktop_start_helper(const char *path,char *const args[],int *fd,bool merge) {
  assert(!strcmp(path,"/usr/local/libexec/agenticos-bluetooth") && !strcmp(args[1],"--ui") && !merge);
  int pair[2]; assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
  *fd=pair[0]; test_fd=pair[1]; ++sessions;
  assert(fcntl(test_fd,F_SETFL,fcntl(test_fd,F_GETFL)|O_NONBLOCK)==0);
  return 1234; /* waitpid() 對此非子程序會回 ECHILD，方便測試關閉後重新開啟。 */
}
static void events(const char *e) {
  size_t n=strlen(e); assert(write(test_fd,e,n)==(ssize_t)n); bluetooth_poll();
}
static void command(const char *expected) {
  char bytes[512]; ssize_t n=recv(test_fd,bytes,sizeof bytes-1,0);
  assert(n>0); bytes[n]=0;
  if (strcmp(bytes,expected)) fprintf(stderr,"收到 %s預期 %s",bytes,expected);
  assert(!strcmp(bytes,expected));
}
static struct Control get(enum Action which) {
  hints=0;
  bluetooth_draw(720,326);
  for (size_t i=0;i<control_count;++i) if (controls[i].action==which) {
    struct Control button=controls[i];
    unsigned title=which==REFRESH ? T_hardware_refresh : which==BACK ? T_back :
                   which==TURN_ON ? T_bt_turn_on : which==TURN_OFF ? T_bt_turn_off :
                   which==SCAN ? T_bt_scan : which==STOP_SCAN ? T_bt_stop_scan :
                   which==PAIR ? T_bt_pair : which==CONNECT ? T_connect :
                   which==DISCONNECT ? T_bt_disconnect : which==FORGET ? T_bt_forget :
                   which==CANCEL_SEARCH ? T_cancel_action : 0;
    if (title) {
      bool found=false;
      for (unsigned j=0; j<hints; ++j) if (hint_titles[j]==title) {
        struct ControlRect box=hint_boxes[j];
        found=box.x==button.x && box.y==button.y && box.w==button.w && box.h==button.h && box.w==40;
      }
      assert(found);
    }
    return button;
  }
  assert(0); return (struct Control){0};
}
static bool tap(enum Action which) { struct Control c=get(which); return bluetooth_tap(c.x+4,c.y+4,720,326); }
static void key(unsigned code) {
  bluetooth_key(code,true,false);
  bluetooth_key(code,false,false);
}
static void reverse_tab(void) {
  bluetooth_key(KEY_TAB,true,true);
  bluetooth_key(KEY_TAB,false,true);
}
static void no_command(void) {
  char c;
  assert(recv(test_fd,&c,1,0)<0 && (errno==EAGAIN || errno==EWOULDBLOCK));
}
#define START "begin\nadapter\t1\t1\t0\tTablet\n"
#define NEW "device\topaque:ABC/42\t0\t0\t0\tkeyboard\t鍵盤\n"
#define PAIRED "device\topaque:ABC/42\t1\t0\t1\tkeyboard\t鍵盤\n"
#define ONLINE "device\topaque:ABC/42\t1\t1\t1\tkeyboard\t鍵盤\n"

int main(void) {
  bluetooth_open(); bluetooth_open(); assert(sessions==1);
  command("watch\n");
  animations = 0; bluetooth_draw(720, 360); assert(animations == 1);
  tap(SCAN); assert(scan_on_ready && bluetooth_indicator()==BT_UNKNOWN);
  tap(CANCEL_SEARCH); assert(!scan_on_ready);
  key(KEY_ENTER); assert(scan_on_ready);
  events("begin\nadapter\t0\t0\t0\t\nend\n"); assert(bluetooth_indicator()==BT_OFF);
  assert(!scan_on_ready && !*pending);
  tap(REFRESH); command("refresh\n"); events("result\trefresh\tok\t\n");
  events("begin\nadapter\t1\t0\t0\tTablet\nend\n");
  key(KEY_TAB); assert(active_action(panel_actions())==TURN_ON);
  key(KEY_ENTER); command("power\ton\n"); events("result\tpower\tok\t\n");
  events(START NEW "end\n"); assert(active_action(panel_actions())==CHOOSE);
  key(KEY_TAB); assert(active_action(panel_actions())==TURN_OFF);
  key(KEY_TAB); assert(active_action(panel_actions())==SCAN);
  key(KEY_SPACE); command("scan\n");
  events("result\tscan\tok\t\nbegin\nadapter\t1\t1\t1\tTablet\n" NEW "end\n");
  assert(bluetooth_indicator()==BT_SEARCHING);
  key(KEY_TAB); key(KEY_TAB); assert(active_action(panel_actions())==STOP_SCAN);
  key(KEY_ENTER); command("stop\n");
  events("result\tstop\tok\t\n" START NEW "end\n");
  key(KEY_DOWN); key(KEY_ENTER); assert(active_action(panel_actions())==PAIR);
  key(KEY_ENTER); command("pair\topaque:ABC/42\n");
  focused=WIN_NONE;
  events("prompt\ttok1\tconfirm\topaque:ABC/42\t000013\n");
  assert(raised==1 && !strcmp(prompt.value,"000013"));
  assert(active_action(panel_actions())==REJECT);
  key(KEY_TAB); assert(active_action(panel_actions())==ACCEPT);
  key(KEY_SPACE); command("reply\ttok1\taccept\n");
  events("clear\nresult\tpair\tok\t\n" START PAIRED "end\n");
  /* 畫出「連線」後裝置在背景連上，此時觸控原按鈕不會變成斷線。 */
  struct Control stale=get(CONNECT);
  events(START ONLINE "end\n");
  bluetooth_tap(stale.x+4,stale.y+4,720,326);
  no_command();
  tap(DISCONNECT); command("disconnect\topaque:ABC/42\n");
  events("result\tdisconnect\tok\t\n" START PAIRED "end\n");
  tap(CONNECT); command("connect\topaque:ABC/42\n");
  events("result\tconnect\tok\t\n" START ONLINE "end\n"); assert(bluetooth_indicator()==BT_CONNECTED);
  key(KEY_DELETE); assert(forget_confirm && active_action(panel_actions())==CANCEL_FORGET);
  key(KEY_ENTER); assert(!forget_confirm);
  key(KEY_DELETE); key(KEY_TAB); assert(active_action(panel_actions())==REMOVE);
  key(KEY_SPACE); command("forget\topaque:ABC/42\n");
  events("result\tforget\tok\t\n" START "end\n"); assert(!*detail);

  events("prompt\ttok2\tpasskey\topaque:ABC/42\t\n"); assert(tap(EDIT));
  key(KEY_TAB); assert(!bluetooth_editing() && active_action(panel_actions())==REJECT);
  key(KEY_TAB); assert(bluetooth_editing());
  key(KEY_KP_0); key(KEY_KP_0); key(KEY_A); key(KEY_KP_1); key(KEY_0); key(KEY_2); key(KEY_KP_4);
  assert(!strcmp(prompt.input,"001024"));
  reverse_tab(); assert(active_action(panel_actions())==ACCEPT);
  key(KEY_SPACE); command("reply\ttok2\taccept\t001024\n");
  events("result\treply\terror\tauth_failed\n");
  assert(bluetooth_editing() && !*prompt.input);
  events("clear\nprompt\ttok3\tpin\topaque:ABC/42\t\n");
  bluetooth_character('A'); bluetooth_character('B'); bluetooth_character('\b'); bluetooth_character('2');
  assert(bluetooth_submit()); command("reply\ttok3\taccept\tA2\n");
  events("clear\nprompt\ttok4\tauthorize\topaque:ABC/42\t\n");
  key(KEY_ESCAPE); command("reply\ttok4\treject\n");
  events("clear\nprompt\ttok5\tdisplay\topaque:ABC/42\t000123\n");
  assert(!can_accept()); key(KEY_ESCAPE); command("reply\ttok5\treject\n");
  events("clear\n");
  events("begin\nadapter\t1\t1\t0\t");
  for (int i=0;i<90;++i) events("藍");
  events("\nend\n");
  assert(strlen(shown.name)==255 && !strcmp(shown.name+252,"藍"));
  events(START);
  for(int i=0;i<120;i++) {
    char line[96]; snprintf(line,sizeof line,"device\tdev-%d\t0\t0\t0\tgeneric\t裝置 %03d\n",i,i); events(line);
  }
  assert(shown.count==0); events("end\n"); assert(shown.count==120);
  get(CHOOSE);
  key(KEY_PAGEDOWN);
  assert(cursor==4 && first_visible==1 && cursor_visible());
  key(KEY_ENTER); assert(!strcmp(detail,"dev-4"));
  key(KEY_ESCAPE); key(KEY_HOME); assert(cursor==0 && first_visible==0);
  bluetooth_scroll(200,100,720,326,5);
  assert(first_visible==5 && cursor==0 && scroll_bar_visible(&list_scroll));
  key(KEY_ENTER); assert(!*detail && cursor_visible());
  bluetooth_scroll(200,100,720,326,5);
  struct ScrollBar bar = device_bar(720,326);
  int scroll_x = bar.track.x+bar.track.w/2;
  bluetooth_tap(scroll_x,bar.thumb.y+2,720,326);
  assert(list_scroll.dragging);
  assert(bluetooth_motion(bar.track.y+bar.track.h-1,true,720,326));
  assert(first_visible==bar.last);
  assert(bluetooth_motion(bar.track.y+bar.track.h-1,false,720,326));
  time_ms += SCROLLBAR_IDLE_MS;
  bluetooth_poll();
  assert(!scroll_bar_visible(&list_scroll));
  key(KEY_END); assert(cursor==119 && cursor_visible());
  key(KEY_HOME); assert(cursor==0 && first_visible==0);
  tap(TURN_OFF); command("power\toff\n"); events("result\tpower\terror\tnot_authorized\n");
  assert(error_id==T_bt_denied);
  events("begin\nadapter\t1\t1\t0\tbad\n");
  assert(shown.count==120);
  close(test_fd); bluetooth_poll(); assert(unavailable && !shown.count);
  tap(REFRESH); assert(sessions==2); command("watch\n");
  tap(SCAN); events(START "end\n"); command("scan\n");
  events(START "end\n"); no_command();
  close(test_fd); bluetooth_close(); bluetooth_poll();
  bluetooth_open(); tap(SCAN); bluetooth_close(); close(test_fd); bluetooth_poll();
  bluetooth_open(); command("watch\n"); events(START "end\n"); assert(!*pending && !scan_on_ready);
  events("adapter\t1\t1\t1\tTablet\nupsert\ta\t0\t0\t0\tkeyboard\t甲\n");
  assert(shown.count==1 && bluetooth_indicator()==BT_SEARCHING);
  events("upsert\tb\t0\t0\t0\tmouse\tA device\n");
  assert(shown.count==2 && !strcmp(shown.devices[cursor].id,"a") && cursor_visible());
  key(KEY_ENTER); assert(!strcmp(detail,"a") && active_action(panel_actions())==PAIR);
  events("upsert\ta\t1\t1\t1\tkeyboard\t已連線\n");
  assert(!strcmp(detail,"a") && device("a")->connected && active_action(panel_actions())==BACK);
  key(KEY_ENTER);
  no_command();
  key(KEY_ENTER); assert(!strcmp(detail,"a") && active_action(panel_actions())==DISCONNECT);
  events("remove\ta\nremove\ta\n"); assert(shown.count==1 && !*detail && device("b"));
  close(test_fd); bluetooth_close(); bluetooth_poll();
  assert(!visible && !child && !shown.devices && !staging.devices && !controls);
  puts("藍牙視窗已驗證搜尋、配對、認證、鍵盤焦點、即時裝置更新與連續捲動。");
}
