/* 在隔離 Linux 環境用簽章 APK 驗證媒體播放視窗的安裝、重試與續播。 */
#undef NDEBUG
#include "../linux/apps/media-view.c"
#include "../linux/shell/desktop-open.h"
#include <assert.h>

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t panel[WIDTH*HEIGHT], before[WIDTH*HEIGHT];
void occlusion_begin(uint32_t *,int,int);
void occlusion_draw_scene(void);

static void install_through_window(void) {
  const struct Window *window = window_get(WIN_MEDIA);
  struct ControlRect button = install_button(window->w-4,window->h-40);
  int x = window->x+2+button.x+button.w/2;
  int y = window->y+36+LINUX_STATUS_HEIGHT+button.y+button.h/2;
  linux_pointer(x,y,false,true);
  linux_pointer(x,y,true,true);
  linux_pointer(x,y,false,true);
}

static void pump(void) {
  struct pollfd inputs[] = {
    {installation.worker > 0 ? installation.fd : -1,POLLIN,0},
    {media_view_fd(),media_view_events(),0},
  };
  poll(inputs,sizeof inputs/sizeof inputs[0],15);
  media_view_poll();
}

static void wait_install(void) {
  const uint64_t until = hal.millis()+180000;
  while (installation.worker > 0 && hal.millis() < until) pump();
  assert(installation.worker == 0);
}

int main(int argc,char **argv) {
  assert(argc == 3 && linux_font_load(argv[1]) >= 2);
  assert(media_view_can_install() && !media_view_available());
  occlusion_begin(panel,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  window_close(WIN_WIFI);
  on_frame('@',"advanced");
  desktop_set_language(1);
  assert(desktop_open_file('m',argv[2]) == 0);
  assert(window_focus() == WIN_MEDIA && show_installation());
  assert(queue.count == 1 && !strcmp(queue.paths[0],argv[2]));
  assert(!installation.worker && !media_view_available());
  occlusion_draw_scene();
  memcpy(before,panel,sizeof panel);

  install_through_window();
  pid_t first = installation.worker;
  assert(first > 0);
  install_through_window();
  assert(installation.worker == first);
  occlusion_draw_scene();
  assert(memcmp(panel,before,sizeof panel));
  wait_install();
  assert(installation_failed && !media_view_available() && queue.count == 1);

  /* 測試的已簽章套件媒體現在才可供搜尋。 */
  assert(!symlink("/signed/repository","/media/agenticos-packages/repository"));
  on_key(KEY_ENTER,true);
  on_key(KEY_ENTER,false);
  assert(installation.worker > 0);
  wait_install();
  assert(!installation_failed && installation.percent >= 0 && media_view_available());
  assert(!show_installation() && !strcmp(queue.paths[queue.current],argv[2]));
  const uint64_t until = hal.millis()+8000;
  while ((!player.have_signal || player.position < 250) && hal.millis() < until) pump();
  assert((player.status & MEDIA_AUDIO_ONLY) && player.have_signal && player.position >= 250);
  window_close(WIN_MEDIA);
  puts("缺少元件提示、滑鼠安裝、避免重複安裝、失敗重試、簽章 APK 及原檔續播通過。");
  return 0;
}
