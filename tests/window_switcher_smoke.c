/* 從原生桌面事件驗證視窗焦點、最小化還原及觸控切換。 */
#undef NDEBUG
#include "../linux/windows.c"
#include "../linux/font.h"
#include <assert.h>
#include <poll.h>

enum { WIDTH = 960, HEIGHT = 600, BODY = HEIGHT-LINUX_STATUS_HEIGHT };
static uint32_t canvas[WIDTH*HEIGHT], pixels[WIDTH*HEIGHT];
void occlusion_begin(uint32_t *,int,int);
void occlusion_finish(uint32_t *);

static void draw(int height,const char *path) {
  occlusion_begin(canvas,WIDTH,height);
  linux_surface_draw(WIDTH,height-LINUX_STATUS_HEIGHT);
  occlusion_finish(pixels);
  if (!path) return;
  FILE *output = fopen(path,"wb");
  assert(output);
  fprintf(output,"P6\n%d %d\n255\n",WIDTH,height);
  for (size_t i = 0; i < (size_t)WIDTH*height; ++i) {
    fputc(pixels[i]>>16&255,output);
    fputc(pixels[i]>>8&255,output);
    fputc(pixels[i]&255,output);
  }
  assert(!fclose(output));
}

static void key(unsigned scan) {
  on_key(scan,true);
  on_key(scan,false);
}

static void tap(int x,int y) {
  y += LINUX_STATUS_HEIGHT;
  linux_pointer(x,y,false,true);
  linux_pointer(x,y,true,true);
  linux_pointer(x,y,false,true);
}

static enum WinId selection(void) {
  assert(windows_switcher_active());
  return switcher.ids[switcher.selected];
}

static void show_from_menu(void) {
  linux_status_tap(16,WIDTH);
  for (int i = 0; i < 5; ++i) key(KEY_DOWN);
  key(KEY_ENTER);
  assert(windows_switcher_active() && !switcher.hold_alt);
}

static void verify_keyboard(void) {
  linux_open_panel(WIN_FILES);
  uint64_t deadline = hal.millis()+4000;
  while (files_fd() >= 0 && hal.millis() < deadline) {
    struct pollfd event = {files_fd(),POLLIN,0};
    poll(&event,1,20);
    files_poll();
  }
  assert(files_fd() < 0);
  window_open(WIN_PLANS);
  window_open(WIN_SETTINGS);
  on_key(KEY_LEFT_ALT,true);
  key(KEY_TAB);
  assert(selection() == WIN_PLANS && window_focus() == WIN_SETTINGS);
  key(KEY_TAB);
  assert(selection() == WIN_FILES);
  key(KEY_TAB);
  assert(selection() == WIN_SETTINGS);
  key(KEY_TAB);
  on_key(KEY_LEFT_ALT,false);
  assert(!windows_switcher_active() && window_focus() == WIN_PLANS);

  keyboard_toggle();
  on_key(KEY_RIGHT_ALT,true);
  on_key(KEY_LEFT_SHIFT,true);
  key(KEY_TAB);
  assert(selection() == WIN_FILES && window_focus() == WIN_PLANS);
  key(KEY_ESCAPE);
  on_key(KEY_LEFT_SHIFT,false);
  on_key(KEY_RIGHT_ALT,false);
  assert(!windows_switcher_active() && window_focus() == WIN_PLANS);
  assert(keyboard_visible());
  keyboard_toggle();

  const struct Window *plan = window_get(WIN_PLANS);
  tap(plan->x+plan->w-56,plan->y+16);
  assert(plan->minimized && window_focus() == WIN_SETTINGS);
  on_key(KEY_LEFT_ALT,true);
  key(KEY_TAB);
  assert(selection() == WIN_PLANS);
  on_key(KEY_LEFT_ALT,false);
  assert(!plan->minimized && window_focus() == WIN_PLANS);

  on_key(KEY_LEFT_CTRL,true);
  on_key(KEY_LEFT_ALT,true);
  key(KEY_TAB);
  on_key(KEY_LEFT_ALT,false);
  on_key(KEY_LEFT_CTRL,false);
  assert(selection() == WIN_PLANS);
  key(KEY_DOWN);
  assert(selection() == WIN_SETTINGS);
  key(KEY_ENTER);
  assert(window_focus() == WIN_SETTINGS && !windows_switcher_active());

  on_key(KEY_LEFT_ALT,true);
  key(KEY_TAB);
  assert(selection() == WIN_PLANS);
  window_close(WIN_PLANS);
  assert(selection() == WIN_FILES);
  on_key(KEY_LEFT_ALT,false);
  assert(!plan->open && window_focus() == WIN_FILES);

  on_key(KEY_LEFT_ALT,true);
  key(KEY_TAB);
  assert(selection() == WIN_SETTINGS);
  linux_reset_input_modifiers();
  key(KEY_TAB);
  assert(!windows_switcher_active() && window_focus() == WIN_FILES);
  on_key(KEY_LEFT_ALT,false);
}

static void verify_touch(void) {
  window_open(WIN_PLANS);
  const struct Window *plan = window_get(WIN_PLANS);
  assert(linux_surface_tap(plan->x+plan->w-56,plan->y+16,WIDTH,BODY) && plan->minimized);
  window_open(WIN_TIME);
  show_from_menu();
  assert(selection() == WIN_TIME);
  draw(HEIGHT,getenv("AOS_WINDOW_SWITCHER_SCREENSHOT"));
  struct SwitcherLayout layout = switcher_layout();
  int index = 0;
  while (switcher.ids[index] != WIN_PLANS && index+1 < switcher.count) ++index;
  assert(index < layout.list.rows && switcher.ids[index] == WIN_PLANS);
  struct ControlRect row = list_view_row(layout.list,index);
  tap(row.x+50,row.y+15);
  assert(!windows_switcher_active() && window_focus() == WIN_PLANS && !plan->minimized);

  show_from_menu();
  int close_x = plan->x+plan->w-22, close_y = plan->y+15;
  assert(!control_contains(switcher_layout().panel,close_x,close_y));
  tap(close_x,close_y);
  assert(!windows_switcher_active() && plan->open && window_focus() == WIN_PLANS);

  const enum WinId extra[] = {WIN_VOLUME,WIN_DISPLAY,WIN_POWER,WIN_ABOUT,WIN_INPUT,
                              WIN_VOICE,WIN_USAGE,WIN_CONSOLE,WIN_TOOL_LOG,WIN_LANGUAGE};
  for (size_t i = 0; i < sizeof extra/sizeof *extra; ++i) window_open(extra[i]);
  show_from_menu();
  on_key(KEY_END,true);
  on_key(KEY_END,false);
  assert(switcher.selected == switcher.count-1 && switcher.first > 0);
  key(KEY_HOME);
  layout = switcher_layout();
  assert(layout.bar.last > 0);
  linux_window_scroll(layout.list.area.x+12,layout.list.area.y+12,3);
  assert(switcher.first == 3 && switcher.selected == 3 && switcher.scroll.expires);
  layout = switcher_layout();
  int x = layout.bar.track.x+7, y = layout.bar.thumb.y+4;
  linux_pointer(x,y+LINUX_STATUS_HEIGHT,false,true);
  linux_pointer(x,y+LINUX_STATUS_HEIGHT,true,true);
  assert(switcher.scroll.dragging);
  y = layout.bar.track.y+layout.bar.track.h+2;
  linux_pointer(x,y+LINUX_STATUS_HEIGHT,true,true);
  linux_pointer(x,y+LINUX_STATUS_HEIGHT,false,true);
  assert(switcher.first == (int)layout.bar.last && !switcher.scroll.dragging);
  key(KEY_ESCAPE);
  assert(!windows_switcher_active());
}

int main(int argc,char **argv) {
  assert(argc == 2 && linux_font_load(argv[1]) >= 2);
  desktop_set_language(1);
  on_frame('@',"advanced");
  draw(HEIGHT,NULL);
  window_close(WIN_WIFI);
  assert(!windows_switcher_available());
  on_key(KEY_LEFT_ALT,true);
  key(KEY_TAB);
  on_key(KEY_LEFT_ALT,false);
  assert(!windows_switcher_active() && window_focus() == WIN_NONE);
  verify_keyboard();
  verify_touch();

  enum { SHORT_HEIGHT = 420, SHORT_BODY = SHORT_HEIGHT-LINUX_STATUS_HEIGHT };
  draw(SHORT_HEIGHT,NULL);
  linux_status_tap(16,WIDTH);
  draw(SHORT_HEIGHT,getenv("AOS_WINDOW_SWITCHER_MENU_SCREENSHOT"));
  assert(linux_surface_tap(96,358,WIDTH,SHORT_BODY));
  assert(window_focus() == WIN_POWER_ACTIONS);
  puts("視窗切換、反向循環、取消、最小化還原、觸控、捲軸與短視窗選單均通過。");
}
