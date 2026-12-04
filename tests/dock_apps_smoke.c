/* 模擬主機的 Dock 封包，從正式的桌面輸入與畫布操作捷徑。 */
#undef NDEBUG
#include "../linux/font.h"
#include "../linux/shell-menu.h"
#include "../linux/surface.h"
#include "../kernel/ui.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WIDTH = 960, HEIGHT = 600, BODY = HEIGHT-LINUX_STATUS_HEIGHT };
static uint32_t canvas[WIDTH*HEIGHT], pixels[WIDTH*HEIGHT];
static unsigned messages;
static char sent_kind, sent_text[200];
void occlusion_begin(uint32_t *,int,int);
void occlusion_finish(uint32_t *);
void serial_poll(void) {}
void send_frame(char kind,const char *text) {
  ++messages;
  sent_kind = kind;
  snprintf(sent_text,sizeof sent_text,"%s",text);
}

static void draw(const char *path) {
  occlusion_begin(canvas,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,BODY);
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

static void tap_app(unsigned index) {
  int x = 18+(5+(int)index)*47+23;
  assert(linux_surface_tap(x,BODY-40,WIDTH,BODY));
}

static void minimize(enum WinId id) {
  const struct Window *w = window_get(id);
  assert(linux_surface_tap(w->x+w->w-60,w->y+16,WIDTH,BODY));
  assert(w->minimized);
}

int main(int argc,char **argv) {
  assert(argc == 2 && linux_font_load(argv[1]) >= 2);
  desktop_set_language(1);
  on_frame('@',"advanced");
  draw(NULL);
  window_close(WIN_WIFI);
  on_frame(APP_DOCK_FRAME,"list\n");
  assert(shell_dock_available() && !shell_dock_full());
  window_open(WIN_APPS);
  on_frame('f',"1/1");
  on_frame('i',"studio.counter\t1\t計數器");
  on_frame('i',"system.solid\t1\t3D 檢視器");
  const struct Window *library = window_get(WIN_APPS);
  int x = library->x+library->w-290, y = library->y+36+124;
  assert(linux_surface_tap(x,y,WIDTH,BODY));
  assert(sent_kind == APP_DOCK_FRAME && !strcmp(sent_text,"pin\tstudio.counter"));
  linux_surface_key(KEY_LEFT_CTRL,true);
  assert(linux_surface_key(KEY_D,true));
  linux_surface_key(KEY_D,false);
  linux_surface_key(KEY_LEFT_CTRL,false);
  assert(sent_kind == APP_DOCK_FRAME && !strcmp(sent_text,"pin\tstudio.counter"));
  on_frame(APP_DOCK_FRAME,"list\nstudio.counter\t計數器\nsystem.solid\t3D 檢視器\n");
  draw(getenv("AOS_DOCK_CATALOG_SCREENSHOT"));
  assert(linux_surface_tap(x,y,WIDTH,BODY));
  assert(sent_kind == APP_DOCK_FRAME && !strcmp(sent_text,"unpin\tstudio.counter"));
  on_frame(APP_DOCK_FRAME,"list\nstudio.counter\t計數器\nsystem.solid\t3D 檢視器\n");
  window_close(WIN_APPS);
  linux_window_scroll_hover(270,BODY-40);
  draw(getenv("AOS_DOCK_SCREENSHOT"));
  tap_app(0);
  assert(sent_kind == 'L' && !strcmp(sent_text,"studio.counter"));
  on_frame('o',"計數器");
  on_frame(APP_DOCK_FRAME,"view\ta\tstudio.counter");
  assert(window_focus() == WIN_APPS && app_opened());
  minimize(WIN_APPS);
  unsigned before = messages;
  tap_app(0);
  assert(window_focus() == WIN_APPS && !library->minimized && messages == before);

  tap_app(1);
  assert(sent_kind == 'L' && !strcmp(sent_text,"system.solid"));
  on_frame('o',"3D 檢視器");
  on_frame('v',"0 0 0 2860a0\n");
  on_frame(APP_DOCK_FRAME,"view\tc\tsystem.solid");
  assert(window_focus() == WIN_CONTENT);
  minimize(WIN_CONTENT);
  before = messages;
  tap_app(1);
  assert(window_focus() == WIN_CONTENT && messages == before);
  window_open(WIN_TIME);
  minimize(WIN_TIME);
  assert(linux_surface_tap(shell_dock_right(WIDTH)+20,BODY-20,WIDTH,BODY));
  assert(window_focus() == WIN_TIME && !window_get(WIN_TIME)->minimized);

  on_frame(APP_DOCK_FRAME,"list\nsystem.solid\t3D 檢視器\n");
  assert(!shell_dock_pinned("studio.counter"));
  assert(shell_dock_pinned("system.solid") && shell_dock_right(360) <= 360);
  puts("Dock 釘選、移除、開啟、視窗還原與縮窄排版的 Smoke 測試通過。");
}
