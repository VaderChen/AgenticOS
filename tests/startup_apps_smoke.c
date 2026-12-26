/* 以實際桌面視窗和 IPC 驗證。應在一次性 Linux 客體中執行。 */
#undef NDEBUG
#include "../linux/shell/startup-apps.h"
#include "../linux/shell/desktop-open.h"
#include "../linux/ui/font.h"
#include "../linux/input/keyboard.h"
#include "../linux/shell/power.h"
#include "../linux/shell/shell-menu.h"
#include "../linux/ui/surface.h"
#include "strings.h"
#include <assert.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t pixels[WIDTH*HEIGHT], resolved[WIDTH*HEIGHT];
void occlusion_begin(uint32_t *,int,int);
void occlusion_draw_scene(void);
void occlusion_finish(uint32_t *);

static void capture(void) {
  occlusion_draw_scene();
  occlusion_finish(resolved);
  const char *path = getenv("AOS_STARTUP_APPS_SCREENSHOT");
  if (!path) return;
  FILE *image = fopen(path,"wb");
  assert(image && fprintf(image,"P6\n%d %d\n255\n",WIDTH,HEIGHT)>0);
  for (size_t i=0; i<WIDTH*HEIGHT; ++i) {
    uint32_t pixel = resolved[i];
    unsigned char rgb[] = {(unsigned char)(pixel>>16),(unsigned char)(pixel>>8),(unsigned char)pixel};
    assert(fwrite(rgb,1,sizeof rgb,image)==sizeof rgb);
  }
  assert(!fclose(image));
}

static void desktop_socket(void) {
  desktop_open_start();
  FILE *ready = fopen("/tmp/startup-apps-ready","w");
  assert(ready && !fclose(ready));
  uint64_t deadline = hal.millis()+40000;
  while (access("/tmp/startup-apps-finished",F_OK) && hal.millis()<deadline) {
    struct pollfd events[DESKTOP_OPEN_FDS];
    desktop_open_waiters(events);
    assert(poll(events,DESKTOP_OPEN_FDS,20)>=0);
    desktop_open_poll(events,hal.millis(),!screen_guard_active());
  }
  assert(!access("/tmp/startup-apps-finished",F_OK));
}

int main(int argc,char **argv) {
  assert(argc == 2);
  const char *mode = argv[1];
  linux_font_load("/usr/share/fonts/agenticos");
  desktop_set_language(1);
  windows_size(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  occlusion_begin(pixels,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  occlusion_draw_scene();

  char reply[SETTINGS_REPLY_LIMIT];
  assert(shell_settings_request("list",reply,sizeof reply));
  assert(strstr(reply,"system\tstartup-apps\t啟動應用程式\n"));
  assert(strstr(reply,"system\tdefault-apps\t"));
  for (unsigned i=0; i<UI_LANGUAGE_COUNT; ++i) {
    desktop_set_language(i);
    assert(shell_settings_request("list",reply,sizeof reply) && strstr(reply,"system\tstartup-apps\t"));
    assert(text_width(tr(T_startup_apps_when)) <= 410);
    assert(text_width(tr(T_startup_apps_invalid)) <= 410);
  }
  desktop_set_language(1);

  screen_guard_restore();
  startup_apps_desktop_ready();
  startup_apps_poll();
  if (!strcmp(mode,"first")) {
    assert(screen_guard_active() && !window_get(WIN_CALCULATOR)->open);
    assert(access("/run/agenticos-startup-apps-applied",F_OK));
    assert(!unlink("/etc/agenticos/screen-locked"));
    screen_guard_restore();
    startup_apps_poll();
    assert(window_get(WIN_CALCULATOR)->open && window_get(WIN_TEXT_EDITOR)->open);
    assert(!window_get(WIN_FILES)->open && !window_get(WIN_BROWSER)->open);
    assert(!access("/run/agenticos-startup-apps-applied",F_OK));
    window_close(WIN_CALCULATOR);
    startup_apps_poll();
    assert(!window_get(WIN_CALCULATOR)->open);

    assert(shell_settings_open_page("startup-apps") && window_focus() == WIN_STARTUP_APPS);
    assert(linux_surface_key(KEY_HOME,true));
    assert(linux_surface_key(KEY_SPACE,true) && linux_surface_key(KEY_SPACE,false));
    const struct Window *window = window_get(WIN_STARTUP_APPS);
    assert(linux_surface_tap(window->x+36,window->y+36+46+42*5+12,WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
    assert(startup_apps_request("",reply,sizeof reply));
    assert(strstr(reply,"files\t1\t") && strstr(reply,"clock\t1\t") && strstr(reply,"calculator\t1\t"));
    startup_apps_poll();
    assert(!window_get(WIN_FILES)->open && !window_get(WIN_TIME)->open);
    capture();
    puts("鎖定等候、啟動視窗、觸控與鍵盤開關通過。");
    fflush(stdout);
    desktop_socket();
    return 0;
  }
  if (!strcmp(mode,"next-boot")) {
    assert(window_get(WIN_FILES)->open && window_get(WIN_TEXT_EDITOR)->open && window_get(WIN_TIME)->open);
    assert(!window_get(WIN_CALCULATOR)->open && !window_get(WIN_BROWSER)->open);
  } else {
    assert(!window_get(WIN_CALCULATOR)->open && !window_get(WIN_TEXT_EDITOR)->open && !window_get(WIN_FILES)->open);
    if (!strcmp(mode,"install")) assert(access("/run/agenticos-startup-apps-applied",F_OK));
    if (!strcmp(mode,"corrupt")) {
      assert(startup_apps_request("",reply,sizeof reply) && !strncmp(reply,"v1\t1\n",5));
      assert(startup_apps_request("set\tcalculator\t1",reply,sizeof reply) && !strncmp(reply,"v1\t0\n",5));
      assert(!window_get(WIN_CALCULATOR)->open);
    }
  }
  puts(mode);
  return 0;
}
