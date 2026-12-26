/* 以正式桌面與一般帳號執行程序操作。測試只對本程式啟動的 sleep 送訊號。 */
#undef NDEBUG
#include "../linux/monitor/monitor-view.c"
#include "../linux/monitor/process-view.c"
#include "../linux/ui/font.h"
#include <assert.h>
#include <poll.h>

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t canvas[WIDTH*HEIGHT], pixels[WIDTH*HEIGHT];
void occlusion_begin(uint32_t *,int,int);
void occlusion_finish(uint32_t *);
void occlusion_draw_scene(void);
struct ControlRect occlusion_hint_box(enum WinId owner,unsigned title);

static void draw(const char *path) {
  occlusion_begin(canvas,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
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

static void tap(struct ControlRect area) {
  const struct Window *w = window_get(WIN_MONITOR);
  assert(linux_surface_tap(w->x+2+area.x+area.w/2,w->y+36+area.y+area.h/2,
                           WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
}

static void key(unsigned code) {
  assert(linux_surface_key(code,true));
  assert(linux_surface_key(code,false));
}

static pid_t sleeper(bool root) {
  pid_t child = fork();
  assert(child >= 0);
  if (child > 0) return child;
  if (!root) {
    const struct passwd *user = getpwnam("agenticos");
    if (!user || !user->pw_uid || initgroups(user->pw_name,user->pw_gid) ||
        setgid(user->pw_gid) || setuid(user->pw_uid)) _exit(125);
  }
  execl("/bin/sleep","sleep","60",(char *)NULL);
  _exit(126);
}

static void poll_desktop(void) {
  struct pollfd fds[] = {{monitor_fd(),POLLIN,0},{process_view_action_fd(),POLLIN,0}};
  poll(fds,sizeof fds/sizeof *fds,20);
  monitor_poll();
  process_view_poll_action();
}

static int find_sleeper(pid_t target) {
  const struct Snapshot *s = snapshot();
  for (int i = 0; i < s->count; ++i)
    if (s->rows[i].pid == (unsigned)target && !strcmp(s->rows[i].name,"sleep")) return i;
  return -1;
}

static void select_sleeper(pid_t target,int right,int h) {
  if (detail_pid) key(KEY_ESCAPE);
  uint64_t deadline = hal.millis()+6000;
  int row;
  while ((row=find_sleeper(target)) < 0 && hal.millis()<deadline) poll_desktop();
  assert(row >= 0 && actions_available && !detail_pid);
  process_view_scroll_to((size_t)row,right-CONTENT_X,h);
  tap(list_view_row(process_rows(CONTENT_X,right,h),row-first));
  tap(list_view_row(process_rows(CONTENT_X,right,h),row-first));
  assert(detail_process() && detail_pid == (unsigned)target);
}

static void expect_receipt(unsigned notice) {
  assert(process_view_action_pending());
  uint64_t deadline = hal.millis()+6000;
  while (process_view_action_pending() && hal.millis()<deadline) poll_desktop();
  assert(!process_view_action_pending() && process_view_action_fd() == -1 && action.notice == notice);
}

static void expect_signal(pid_t target,int signal) {
  int status;
  pid_t ended;
  uint64_t deadline = hal.millis()+3000;
  while (!(ended=waitpid(target,&status,WNOHANG)) && hal.millis()<deadline) poll_desktop();
  assert(ended == target && WIFSIGNALED(status) && WTERMSIG(status) == signal);
}

static void expect_suspend_state(pid_t target,bool stopped) {
  int status;
  pid_t changed;
  uint64_t deadline = hal.millis()+6000;
  while (!(changed=waitpid(target,&status,WNOHANG|WUNTRACED|WCONTINUED)) && hal.millis()<deadline)
    poll_desktop();
  assert(changed == target);
  assert(stopped ? WIFSTOPPED(status) && WSTOPSIG(status) == SIGSTOP : WIFCONTINUED(status));
  while (hal.millis() < deadline) {
    const struct Process *p = detail_process();
    if (p && (p->state == 'T') == stopped) return;
    poll_desktop();
  }
  assert(!"監視器未更新程序狀態");
}

int main(int argc,char **argv) {
  assert(!geteuid() && argc == 2 && linux_font_load(argv[1]) >= 2);
  desktop_set_language(1);
  draw(NULL);
  window_close(WIN_WIFI);
  pid_t graceful = sleeper(false), forced = sleeper(false), protected = sleeper(true);
  window_open(WIN_MONITOR);
  monitor_open();
  const struct Window *window = window_get(WIN_MONITOR);
  int right = window->w-4-15, h = window->h-40;
  tap(list_view_row(source_list(h),PROCESSES));
  assert(page == PROCESSES);

  select_sleeper(graceful,right,h);
  occlusion_draw_scene();
  assert(occlusion_hint_box(WIN_MONITOR,T_monitor_add).w==40);
  key(KEY_F7);
  assert(signal_choice == SIGNAL_CANCEL);
  occlusion_draw_scene();
  assert(!occlusion_hint_box(WIN_MONITOR,T_monitor_add).w &&
         occlusion_hint_box(WIN_MONITOR,T_back).w);
  tap(list_view_row(source_list(h),DEVICE));
  assert(page == PROCESSES && signal_choice == SIGNAL_CANCEL);
  draw(getenv("AOS_PROCESS_ACTION_SCREENSHOT"));
  key(KEY_ENTER);
  assert(!process_view_confirming() && !process_view_action_pending() && !waitpid(graceful,NULL,WNOHANG));
  occlusion_draw_scene();
  assert(occlusion_hint_box(WIN_MONITOR,T_monitor_add).w==40);

  key(KEY_F7);
  assert(signal_choice == SIGNAL_CANCEL && signal_suspend == SIGNAL_STOP);
  draw(getenv("AOS_PROCESS_SUSPEND_SCREENSHOT"));
  key(KEY_RIGHT);
  assert(signal_choice == SIGNAL_STOP);
  key(KEY_ENTER);
  expect_receipt(T_proc_signal_stop_sent);
  expect_suspend_state(graceful,true);
  key(KEY_F7);
  assert(signal_choice == SIGNAL_CANCEL && signal_suspend == SIGNAL_CONTINUE);
  draw(getenv("AOS_PROCESS_CONTINUE_SCREENSHOT"));
  tap(choice_button(CONTENT_X,right,SIGNAL_CONTINUE));
  expect_receipt(T_proc_signal_continue_sent);
  expect_suspend_state(graceful,false);

  key(KEY_DELETE);
  key(KEY_RIGHT);
  assert(signal_choice == SIGNAL_TERM);
  key(KEY_ENTER);
  expect_receipt(T_proc_signal_term_sent);
  expect_signal(graceful,SIGTERM);

  select_sleeper(forced,right,h);
  key(KEY_DELETE);
  assert(linux_surface_key(KEY_LEFT_SHIFT,true));
  key(KEY_TAB);
  assert(linux_surface_key(KEY_LEFT_SHIFT,false) && signal_choice == SIGNAL_KILL);
  tap(choice_button(CONTENT_X,right,SIGNAL_KILL));
  expect_receipt(T_proc_signal_kill_sent);
  expect_signal(forced,SIGKILL);

  select_sleeper(protected,right,h);
  key(KEY_F7);
  tap(choice_button(CONTENT_X,right,SIGNAL_STOP));
  expect_receipt(T_proc_signal_denied);
  assert(!waitpid(protected,NULL,WNOHANG|WUNTRACED));
  key(KEY_DELETE);
  tap(choice_button(CONTENT_X,right,SIGNAL_KILL));
  expect_receipt(T_proc_signal_denied);
  assert(!waitpid(protected,NULL,WNOHANG));
  assert(!kill(protected,SIGTERM));
  expect_signal(protected,SIGTERM);
  window_close(WIN_MONITOR);
  puts("活動監視器已驗證暫停、繼續、取消、要求結束、強制結束與帳號權限隔離。");
}
