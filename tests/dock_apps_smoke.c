/* 模擬主機的 Dock 封包，從正式的桌面輸入與畫布操作捷徑。 */
#undef NDEBUG
#include "../linux/font.h"
#include "../linux/collection.h"
#include "../linux/screenshot.h"
#include "../linux/shell-menu.h"
#include "../linux/surface.h"
#include "../kernel/ui.h"
#include "strings.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { WIDTH = 960, HEIGHT = 600, BODY = HEIGHT-LINUX_STATUS_HEIGHT };
static uint32_t canvas[WIDTH*HEIGHT], pixels[WIDTH*HEIGHT];
static unsigned messages;
static char sent_kind, sent_text[200];
void occlusion_begin(uint32_t *,int,int);
void occlusion_finish(uint32_t *);
void occlusion_draw_scene(void);
struct ControlRect occlusion_hint_box(enum WinId owner,unsigned title);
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
  int pitch = 54, start = (BODY-8*pitch-10)/2+5;
  assert(linux_surface_tap(34,start+(5+(int)index)*pitch+pitch/2,WIDTH,BODY));
}

static void minimize(enum WinId id) {
  const struct Window *w = window_get(id);
  assert(linux_surface_tap(w->x+w->w-60,w->y+16,WIDTH,BODY));
  assert(w->minimized);
}

static void settings_side(unsigned side) {
  static const unsigned titles[] = {T_dock_left,T_dock_top,T_dock_right,T_dock_bottom};
  occlusion_draw_scene();
  struct ControlRect target = occlusion_hint_box(WIN_DOCK,titles[side]);
  assert(target.w == 40 && target.h == 36);
  assert(linux_surface_tap(target.x+target.w/2,target.y+target.h/2,WIDTH,BODY));
}

static void check_capture_over_dock(void) {
  int x = 655, y = 30;
  assert(shell_dock_contains(x,y,WIDTH,BODY));
  window_close(WIN_DOCK);
  window_open(WIN_SCREENSHOT);
  const struct Window *shot = window_get(WIN_SCREENSHOT);
  screenshot_tap(161,183,shot->w-4,shot->h-40);
  screenshot_tap(75,26,shot->w-4,shot->h-40);
  assert(screenshot_overlay_hit(x,y,WIDTH,NULL));
  linux_pointer(x,72+LINUX_STATUS_HEIGHT,false,true);
  occlusion_draw_scene();
  unsigned below_dock = linux_display_pixel(642,88+LINUX_STATUS_HEIGHT);
  linux_pointer(x,y+LINUX_STATUS_HEIGHT,false,true);
  occlusion_draw_scene();
  assert(linux_display_pixel(642,88+LINUX_STATUS_HEIGHT) == below_dock);
  linux_pointer(x,y+LINUX_STATUS_HEIGHT,true,true);
  linux_pointer(x,y+LINUX_STATUS_HEIGHT,false,true);
  assert(!window_get(WIN_DOCK)->open);
  screenshot_cancel();
  linux_open_panel(WIN_DOCK);
}

static void check_dock_placement(void) {
  struct DockWorkspace area = shell_dock_workspace(WIDTH,BODY);
  assert(area.x > 0 && area.y == 0 && area.x+area.w == WIDTH && area.h == BODY);
  linux_open_panel(WIN_DOCK);
  for (unsigned side = 0; side < 4; ++side) {
    settings_side(side);
    draw(NULL);
    area = shell_dock_workspace(WIDTH,BODY);
    assert((area.x > 0) == (side == 0));
    assert((area.y > 0) == (side == 1));
    assert((area.x+area.w < WIDTH) == (side == 2));
    assert((area.y+area.h < BODY) == (side == 3));
    if (side == 1) check_capture_over_dock();
  }
  struct DockWorkspace old = area;
  const struct Window *w = window_get(WIN_DOCK);
  int x = w->x+30, y = w->y+36+185, right = w->x+w->w-32;
  assert(linux_surface_tap(x,y,WIDTH,BODY));
  assert(linux_window_motion(right,y,true,WIDTH,BODY));
  assert(linux_window_motion(right,y,false,WIDTH,BODY));
  area = shell_dock_workspace(WIDTH,BODY);
  assert(area.h < old.h);
  FILE *settings = fopen("/etc/agenticos/dock.conf","r");
  char state[40];
  assert(settings && fgets(state,sizeof state,settings) && !strcmp(state,"v1\tbottom\t64\n"));
  fclose(settings);
  window_close(WIN_DOCK);
  draw(NULL);
  window_open(WIN_CONSOLE);
  assert(windows_place_key(KEY_UP,true));
  w = window_get(WIN_CONSOLE);
  assert(w->y+w->h <= area.h);
  window_close(WIN_CONSOLE);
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
  occlusion_draw_scene();
  struct ControlRect pin = occlusion_hint_box(WIN_APPS,T_app_dock_pin);
  assert(pin.w==40 && pin.h==36);
  int x = pin.x+pin.w/2, y = pin.y+pin.h/2;
  assert(linux_surface_tap(x,y,WIDTH,BODY));
  assert(sent_kind == APP_DOCK_FRAME && !strcmp(sent_text,"pin\tstudio.counter"));
  linux_surface_key(KEY_LEFT_CTRL,true);
  assert(linux_surface_key(KEY_D,true));
  linux_surface_key(KEY_D,false);
  linux_surface_key(KEY_LEFT_CTRL,false);
  assert(sent_kind == APP_DOCK_FRAME && !strcmp(sent_text,"pin\tstudio.counter"));
  on_frame(APP_DOCK_FRAME,"list\nstudio.counter\t計數器\nsystem.solid\t3D 檢視器\n");
  draw(getenv("AOS_DOCK_CATALOG_SCREENSHOT"));
  occlusion_draw_scene();
  struct ControlRect unpin = occlusion_hint_box(WIN_APPS,T_app_dock_unpin);
  assert(control_contains(unpin,x,y));
  assert(linux_surface_tap(x,y,WIDTH,BODY));
  assert(sent_kind == APP_DOCK_FRAME && !strcmp(sent_text,"unpin\tstudio.counter"));
  on_frame(APP_DOCK_FRAME,"list\nstudio.counter\t計數器\nsystem.solid\t3D 檢視器\n");
  window_close(WIN_APPS);
  linux_window_scroll_hover(34,(BODY-8*54-10)/2+5+5*54+27);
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
  assert(linux_surface_tap(shell_dock_workspace(WIDTH,BODY).x+20,BODY-20,WIDTH,BODY));
  assert(window_focus() == WIN_TIME && !window_get(WIN_TIME)->minimized);

  on_frame(APP_DOCK_FRAME,"list\nsystem.solid\t3D 檢視器\n");
  assert(!shell_dock_pinned("studio.counter"));
  assert(shell_dock_pinned("system.solid"));
  check_dock_placement();
  shell_dock_frame("list\na\t測試 A\nb\t測試 B\nc\t測試 C\nd\t測試 D\ne\t測試 E\nf\t測試 F\n");
  int short_w = 320, short_h = 240;
  struct DockWorkspace small = shell_dock_workspace(short_w,short_h);
  assert(small.w == short_w && small.h < short_h);
  assert(shell_dock_scroll(short_w/2,short_h-24,100,short_w,short_h));
  // 六個捷徑加上翻頁，最後一個捷徑仍能從短邊開啟。
  assert(shell_dock_tap(211,short_h-30,short_w,short_h));
  assert(sent_kind == 'L' && !strcmp(sent_text,"f"));
  puts("Dock 釘選、移除、開啟、視窗還原與縮窄排版的 Smoke 測試通過。");
}
