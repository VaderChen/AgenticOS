/* 在 Linux 以原生桌面畫布、一般帳號的 Rust 程序與正式桌面通道驗證。 */
#undef NDEBUG
#define main agenticos_platform_main
#include "../linux/shell/platform.c"
#undef main
#include "../linux/ui/controls.h"
#include "../linux/monitor/monitor-view.h"
#include "strings.h"
#include <assert.h>
#include <pwd.h>
#include <sys/wait.h>

enum { W = 960, H = 600, BODY = H-LINUX_STATUS_HEIGHT };
static uint32_t canvas[W*H];
static const char cli[] = "/opt/agenticos/agenticos";
void occlusion_begin(uint32_t *,int,int);
void occlusion_draw_scene(void);
struct ControlRect occlusion_hint_box(enum WinId,unsigned);

static void key(unsigned scan) { on_key(scan,true); on_key(scan,false); }

static void tap(int x,int y) {
  linux_pointer(x,y+LINUX_STATUS_HEIGHT,false,true);
  linux_pointer(x,y+LINUX_STATUS_HEIGHT,true,true);
  linux_pointer(x,y+LINUX_STATUS_HEIGHT,false,true);
}

static void tap_hint(unsigned title) {
  occlusion_draw_scene();
  struct ControlRect r = occlusion_hint_box(WIN_DISPLAY,title);
  assert(r.w > 0 && r.h > 0);
  tap(r.x+r.w/2,r.y+r.h/2);
}

static void pump(void) {
  enum { WALL = DESKTOP_OPEN_FDS, PICKER, COUNT };
  struct pollfd waiters[COUNT];
  desktop_open_waiters(waiters);
  waiters[WALL] = (struct pollfd){wallpaper_fd(),POLLIN,0};
  waiters[PICKER] = (struct pollfd){file_picker_fd(),POLLIN,0};
  poll(waiters,COUNT,5);
  desktop_open_poll(waiters,now(),true);
  if (waiters[WALL].revents || wallpaper_reap_pending()) wallpaper_poll();
  if (waiters[PICKER].revents || file_picker_reap_pending()) file_picker_poll();
}

static void settle(void) {
  uint64_t end = now()+8000;
  do {
    occlusion_draw_scene();
    if (wallpaper_fd() < 0 && !wallpaper_reap_pending() &&
        file_picker_fd() < 0 && !file_picker_reap_pending()) return;
    pump();
  } while (now() < end);
  assert(!"等待桌布載入逾時");
}

static int command(char *const args[],char *out,size_t capacity) {
  int fd,status;
  pid_t child = desktop_start_helper(cli,args,&fd,false);
  assert(child > 0 && fcntl(fd,F_SETFL,O_NONBLOCK) == 0);
  shutdown(fd,SHUT_WR);
  size_t length = 0;
  uint64_t end = now()+8000;
  do {
    pump();
    ssize_t n = read(fd,out+length,capacity-length-1);
    if (!n) break;
    if (n > 0) {
      length += n;
      assert(length < capacity-1);
    } else assert(errno == EAGAIN || errno == EINTR);
  } while (now() < end);
  assert(now() < end && !close(fd));
  out[length] = 0;
  assert(waitpid(child,&status,0) == child && WIFEXITED(status));
  return WEXITSTATUS(status);
}

static uint32_t pixel(int x,int y) { return linux_display_pixel(x,y+LINUX_STATUS_HEIGHT); }

int main(int argc,char **argv) {
  assert(argc == 2 && linux_font_load("/usr/share/fonts/agenticos") >= 2);
  occlusion_begin(canvas,W,H);
  windows_size(W,BODY);
  desktop_set_language(1);
  on_frame('@',"advanced");
  occlusion_draw_scene();
  window_close(WIN_WIFI);
  desktop_open_start();
  assert(windows_desktop_available() && window_focus() == WIN_NONE);
  char *draft = desktop_clipboard_editor();
  assert(draft);
  strcpy(draft,"draft");
  char output[512];
  char *show[] = {"agenticos","--wallpaper","show",NULL};
  assert(!command(show,output,sizeof output));
  settle();
  assert(windows_desktop_showing() && !desktop_clipboard_editor() && pixel(W-20,6) == 0x26384b);
  desktop_clipboard_paste("hidden");
  key(KEY_A);

  char *image[] = {"agenticos","--wallpaper","image",argv[1],"fit",NULL};
  assert(!command(image,output,sizeof output));
  settle();
  uint32_t center = pixel(W/2,BODY/2);
  assert((center >> 16) > 180 && (center & 0xff) < 60 && pixel(W/2,6) == 0x26384b);
  unsigned count,rgba;
  uint64_t first,again;
  const uint32_t *layer = linux_layer_info(&count,&rgba,&first);
  assert(layer && first && count == W*BODY && !rgba);
  occlusion_draw_scene();
  assert(linux_layer_info(&count,&rgba,&again) == layer && again == first);
  printf("完整圖片置中，留白正確。原生合成沿用 %u 個像素與同一影像版本。\n",count);

  char *bad[] = {"agenticos","--wallpaper","image","/etc/passwd","fill",NULL};
  assert(command(bad,output,sizeof output) != 0);
  assert(pixel(W/2,BODY/2) == center);
  key(KEY_ESCAPE);
  settle();
  assert(!windows_desktop_showing() && !strcmp(desktop_clipboard_editor(),"draft"));
  assert(!linux_layer_info(&count,&rgba,&again));
  puts("離開空桌面後釋放圖層並還原原先的對話草稿。");

  char *open[] = {"agenticos","--wallpaper","open",NULL};
  assert(!command(open,output,sizeof output));
  settle();
  assert(window_focus() == WIN_DISPLAY);
  tap_hint(T_wallpaper_fill);
  settle();
  char *status[] = {"agenticos","--wallpaper","status","--json",NULL};
  assert(!command(status,output,sizeof output) && strstr(output,"\"mode\":\"fill\""));
  tap_hint(T_wallpaper_choose);
  settle();
  assert(window_focus() == WIN_FILE_PICKER);
  key(KEY_HOME);
  key(KEY_ENTER);
  settle();
  assert(window_focus() == WIN_DISPLAY && !window_get(WIN_FILE_PICKER)->open);
  assert(!command(show,output,sizeof output));
  settle();
  assert(pixel(W/2,6) == center);
  const struct passwd *user = getpwnam("agenticos");
  assert(user);
  char profile[PATH_MAX];
  snprintf(profile,sizeof profile,"%s/.local/state/agenticos/wallpaper",user->pw_dir);
  struct stat meta;
  assert(!stat(profile,&meta) && meta.st_uid == user->pw_uid && (meta.st_mode & 0777) == 0600);

  char *color[] = {"agenticos","--wallpaper","color","#174453",NULL};
  assert(!command(color,output,sizeof output));
  settle();
  assert(pixel(W/2,6) == 0x174453 && !linux_layer_info(&count,&rgba,&again));
  char *reset[] = {"agenticos","--wallpaper","default",NULL};
  assert(!command(reset,output,sizeof output));
  settle();
  assert(pixel(W/2,6) == 0x26384b);
  puts("桌布預覽、檔案選擇器、填滿、純色與還原均通過。");
  key(KEY_ESCAPE);
  window_close(WIN_DISPLAY);
  on_frame('@',"simple");
  assert(shell_dock_workspace(W,BODY).w == W);
  assert(!command(show,output,sizeof output));
  settle();
  assert(windows_desktop_showing() && shell_dock_workspace(W,BODY).w < W);
  key(KEY_ESCAPE);
  assert(!windows_desktop_showing() && shell_dock_workspace(W,BODY).w == W);
  puts("從對話模式也可顯示桌布與 Dock，按 Esc 回到原畫面。");

  on_frame('@',"desktop");
  settle();
  assert(desktop_mode() == HOME_DESKTOP && !windows_desktop_showing());
  assert(!command(image,output,sizeof output));
  settle();
  assert(pixel(W/2,BODY/2) == center && linux_layer_info(&count,&rgba,&again));
  assert(!command(color,output,sizeof output));
  settle();
  window_open(WIN_ABOUT);
  occlusion_draw_scene();
  assert(pixel(W-20,6) == 0x174453 && desktop_mode() == HOME_DESKTOP);
  window_close(WIN_ABOUT);
  on_frame('@',"advanced");
  settle();
  assert(desktop_agent() && !strcmp(desktop_clipboard_editor(),"draft"));
  puts("傳統桌面的圖片與純色桌布可套用，切回助理模式保留草稿。");
  return 0;
}
