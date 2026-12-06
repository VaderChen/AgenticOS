/* 從原生桌面事件驗證視窗焦點、最小化還原及觸控切換。 */
#define _GNU_SOURCE
#undef NDEBUG
#include "../linux/windows.c"
#include "../linux/shell-menu.c"
#include "../linux/desktop-open.h"
#include "../linux/file-picker.h"
#include "../linux/font.h"
#include "../linux/quick-launch.h"
#include <assert.h>
#include <poll.h>
#include <unistd.h>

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

static void pointer(int x,int y,bool down,bool mouse) {
  linux_pointer(x,y+LINUX_STATUS_HEIGHT,down,mouse);
}

static void grab_title(const struct Window *p,bool mouse) {
  pointer(p->x+35,p->y+16,false,mouse);
  pointer(p->x+35,p->y+16,true,mouse);
}

static void arrange_key(unsigned scan) {
  on_key(KEY_RIGHT_CTRL,true);
  on_key(KEY_RIGHT_SUPER,true);
  key(scan);
  on_key(KEY_RIGHT_SUPER,false);
  on_key(KEY_RIGHT_CTRL,false);
}

static void adjust_shortcut(unsigned scan) {
  on_key(KEY_RIGHT_ALT,true);
  key(scan);
  on_key(KEY_RIGHT_ALT,false);
  assert(windows_adjusting());
}

static void verify_keyboard_adjustment(void) {
  window_open(WIN_TERMINAL);
  struct DockWorkspace area = shell_dock_workspace(WIDTH,BODY);
  set_window_bounds(&windows[WIN_TERMINAL],(struct RectBounds){
    area.x+46,area.y+50,area.x+566,area.y+395
  });
  const struct Window *terminal = window_get(WIN_TERMINAL);
  struct Window original = *terminal;
  adjust_shortcut(KEY_F7);
  assert(adjust.window == WIN_TERMINAL && !adjust.resize);
  key(KEY_RIGHT);
  on_key(KEY_LEFT_SHIFT,true);
  key(KEY_DOWN);
  on_key(KEY_LEFT_SHIFT,false);
  assert(adjust.preview.left == original.x+16 && adjust.preview.top == original.y+1);
  assert(terminal->x == original.x && terminal->y == original.y && terminal->w == original.w);
  key(KEY_F4);
  assert(window_focus() == WIN_TERMINAL && !window_get(WIN_ACCOUNT)->open);
  draw(HEIGHT,getenv("AOS_WINDOW_MOVE_SCREENSHOT"));
  assert(pixels[(adjust.preview.top+LINUX_STATUS_HEIGHT)*WIDTH+adjust.preview.left] == ACCENT);
  key(KEY_ENTER);
  assert(!windows_adjusting() && terminal->x == original.x+16 && terminal->y == original.y+1);

  original = *terminal;
  arrange_key(KEY_LEFT);
  assert(terminal->placement == WINDOW_LEFT);
  struct Window tiled = *terminal;
  adjust_shortcut(KEY_F8);
  assert(adjust.resize && adjust.preview.left == original.x);
  key(KEY_LEFT);
  key(KEY_UP);
  assert(adjust.edges == (EDGE_LEFT|EDGE_TOP) && adjust.preview.left == original.x-16);
  key(KEY_ESCAPE);
  assert(!windows_adjusting() && terminal->placement == tiled.placement && terminal->x == tiled.x &&
         terminal->w == tiled.w && terminal->old_x == original.x && terminal->old_w == original.w);
  arrange_key(KEY_DOWN);

  pointer(terminal->x+36,terminal->y+17,false,true);
  linux_pointer_context();
  draw(HEIGHT,getenv("AOS_WINDOW_TITLE_MENU_SCREENSHOT"));
  key(KEY_DOWN);
  key(KEY_DOWN);
  on_key(KEY_ENTER,true);
  on_key(KEY_ENTER,true);
  on_key(KEY_ENTER,false);
  assert(windows_adjusting() && adjust.resize);
  key(KEY_RIGHT);
  key(KEY_UP);
  assert(adjust.edges == (EDGE_RIGHT|EDGE_TOP) && adjust.preview.right == original.x+original.w+16 &&
         adjust.preview.top == original.y-16 && adjust.preview.bottom == original.y+original.h);
  draw(HEIGHT,getenv("AOS_WINDOW_RESIZE_SCREENSHOT"));
  key(KEY_KP_ENTER);
  assert(!windows_adjusting() && terminal->x == original.x && terminal->y == original.y-16 &&
         terminal->w == original.w+16 && terminal->h == original.h+16);

  adjust_shortcut(KEY_F8);
  key(KEY_RIGHT);
  for (int i = 0; i < 100; ++i) key(KEY_LEFT);
  assert(adjust.preview.right-adjust.preview.left == terminal->min_w);
  key(KEY_ESCAPE);
  adjust_shortcut(KEY_F7);
  tap(terminal->x+terminal->w-54,terminal->y+16);
  assert(!windows_adjusting() && !terminal->minimized);

  adjust_shortcut(KEY_F7);
  key(KEY_LEFT);
  windows_size(1280,BODY);
  assert(!windows_adjusting() && terminal->x == original.x);
  windows_size(WIDTH,BODY);
  adjust_shortcut(KEY_F8);
  window_open(WIN_TIME);
  assert(!windows_adjusting() && window_focus() == WIN_TIME);
  const struct Window *clock = window_get(WIN_TIME);
  pointer(clock->x+34,clock->y+16,false,true);
  linux_pointer_context();
  for (int i = 0; i < 4; ++i) key(KEY_DOWN);
  key(KEY_ENTER);
  assert(clock->minimized && window_focus() == WIN_TERMINAL);
  window_close(WIN_TIME);
  window_close(WIN_TERMINAL);
}

static void verify_snap(void) {
  window_open(WIN_TERMINAL);
  struct DockWorkspace area = shell_dock_workspace(WIDTH,BODY);
  int half_width = area.w/2-6;
  const struct Window *left = window_get(WIN_TERMINAL);
  struct Window original = *left;
  grab_title(left,true);
  pointer(1,220,true,true);
  assert(left->placement == WINDOW_FLOATING && snap_preview == WINDOW_LEFT);
  draw(HEIGHT,getenv("AOS_WINDOW_SNAP_PREVIEW"));
  assert(pixels[(220+LINUX_STATUS_HEIGHT)*WIDTH+area.x+3] == ACCENT);
  pointer(1,220,false,true);
  assert(left->placement == WINDOW_LEFT && left->x == area.x+3 && left->w == half_width);
  assert(left->y+left->h == area.y+area.h-SNAP_BOTTOM_INSET && drag == WIN_NONE);

  window_open(WIN_TIME);
  const struct Window *right = window_get(WIN_TIME);
  grab_title(right,false);
  pointer(WIDTH-1,210,true,false);
  assert(snap_preview == WINDOW_RIGHT);
  pointer(WIDTH-1,210,false,false);
  assert(right->placement == WINDOW_RIGHT && right->x == area.x+area.w/2+3);
  assert(left->x+left->w < right->x && left->h == right->h);
  draw(HEIGHT,getenv("AOS_WINDOW_SNAP_SCREENSHOT"));

  /* 鍵盤與按鈕共用原始尺寸，換邊及最大化時保留還原目的地。 */
  tap(left->x+35,left->y+16);
  assert(left->placement == WINDOW_LEFT);
  arrange_key(KEY_RIGHT);
  assert(left->placement == WINDOW_RIGHT);
  arrange_key(KEY_UP);
  assert(left->placement == WINDOW_MAXIMIZED && left->w == area.w-6);
  arrange_key(KEY_DOWN);
  assert(left->placement == WINDOW_FLOATING && left->x == original.x && left->y == original.y &&
         left->w == original.w && left->h == original.h);

  grab_title(left,true);
  pointer(200,-1,true,true);
  assert(snap_preview == WINDOW_MAXIMIZED);
  pointer(200,-1,false,true);
  assert(left->placement == WINDOW_MAXIMIZED);
  grab_title(left,true);
  pointer(1,230,true,true);
  assert(left->w == original.w && snap_preview == WINDOW_LEFT);
  desktop_release_pointer();
  assert(drag == WIN_NONE && snap_preview == WINDOW_FLOATING && left->placement == WINDOW_FLOATING);
  pointer(1,230,false,true);
  original = *left;
  arrange_key(KEY_LEFT);
  tap(left->x+left->w-100,left->y+16);
  assert(left->placement == WINDOW_FLOATING && left->x == original.x && left->y == original.y &&
         left->w == original.w && left->h == original.h);

  arrange_key(KEY_LEFT);
  int edge_x = left->x+left->w-2, edge_y = left->y+160;
  pointer(edge_x,edge_y,true,true);
  pointer(edge_x+26,edge_y,true,true);
  pointer(edge_x+26,edge_y,false,true);
  assert(left->placement == WINDOW_FLOATING && left->w == half_width+26);
  window_close(WIN_TIME);
  window_close(WIN_TERMINAL);

  window_open(WIN_FILES);
  const struct Window *file_window = window_get(WIN_FILES);
  int original_width = file_window->w;
  arrange_key(KEY_LEFT);
  assert(file_window->placement == WINDOW_FLOATING && file_window->w == original_width);
  windows_size(1280,BODY);
  struct DockWorkspace wide = shell_dock_workspace(1280,BODY);
  arrange_key(KEY_LEFT);
  assert(file_window->placement == WINDOW_LEFT && file_window->w == wide.w/2-6);
  windows_size(WIDTH,BODY);
  assert(file_window->placement == WINDOW_FLOATING && file_window->w == original_width);
  window_close(WIN_FILES);
}

static void verify_workspace_fit(void) {
  enum DockPosition saved = dock_position;
  dock_position = DOCK_BOTTOM;
  windows_size(1280,772);
  window_open(WIN_TERMINAL);
  const struct Window *p = window_get(WIN_TERMINAL);
  assert(window_place(WIN_TERMINAL,WINDOW_MAXIMIZED));
  windows_size(WIDTH,BODY);
  assert(window_place(WIN_TERMINAL,WINDOW_FLOATING));
  for (int side=0; side<DOCK_POSITIONS; ++side) {
    dock_position = (enum DockPosition)side;
    windows_size(WIDTH,BODY);
    struct DockWorkspace area = shell_dock_workspace(WIDTH,BODY);
    assert(p->x >= area.x && p->x+p->w <= area.x+area.w);
    assert(p->y >= area.y && p->y+p->h <= area.y+area.h);
    int x = p->x+p->w-2, y = p->y+p->h-2;
    assert(windows_press(x,y,NULL));
    assert(windows_move(WIDTH-1,BODY-1,false));
    assert(p->x+p->w <= area.x+area.w && p->y+p->h <= area.y+area.h);
  }
  window_close(WIN_TERMINAL);
  dock_position = saved;
  windows_size(WIDTH,BODY);
}

static void verify_corner_tiles(void) {
  window_open(WIN_TERMINAL);
  const struct Window *p = window_get(WIN_TERMINAL);
  struct Window original = *p;
  struct DockWorkspace area = shell_dock_workspace(WIDTH,BODY);
  int middle_x = area.x+area.w/2, top = area.y+2, bottom = area.y+area.h-SNAP_BOTTOM_INSET;
  int middle_y = top+(bottom-top)/2;
  static const enum WindowPlacement corners[] = {
    WINDOW_TOP_LEFT,WINDOW_TOP_RIGHT,WINDOW_BOTTOM_LEFT,WINDOW_BOTTOM_RIGHT,
  };
  for (int i=0;i<4;i++) {
    bool right = i%2, lower = i>=2;
    bool mouse = i%2;
    int x = right ? WIDTH-1 : 1, y = lower ? BODY-1 : 1;
    grab_title(p,mouse);
    pointer(x,y,true,mouse);
    assert(p->placement == WINDOW_FLOATING && snap_preview == corners[i]);
    if (!i) draw(HEIGHT,getenv("AOS_WINDOW_CORNER_PREVIEW"));
    pointer(x,y,false,mouse);
    assert(p->placement == corners[i] && drag == WIN_NONE);
    assert(p->x == (right ? middle_x+3 : area.x+3));
    assert(p->x+p->w == (right ? area.x+area.w-3 : middle_x-3));
    assert(p->y == (lower ? middle_y+3 : top) && p->y+p->h == (lower ? bottom : middle_y-3));
    assert(p->old_x == original.x && p->old_y == original.y && p->old_w == original.w && p->old_h == original.h);
  }
  arrange_key(KEY_2);
  assert(p->placement == WINDOW_TOP_RIGHT);
  arrange_key(KEY_3);
  assert(p->placement == WINDOW_BOTTOM_LEFT);
  arrange_key(KEY_DOWN);
  assert(p->placement == WINDOW_FLOATING && p->x == original.x && p->y == original.y &&
         p->w == original.w && p->h == original.h);

  pointer(p->x+35,p->y+16,false,true);
  linux_pointer_context();
  for (int row=0;row<=WINDOW_ACTION_TILE;row++) key(KEY_DOWN);
  key(KEY_RIGHT);
  draw(HEIGHT,getenv("AOS_WINDOW_TILE_MENU"));
  for (int row=0;row<6;row++) key(KEY_DOWN);
  key(KEY_ENTER);
  assert(p->placement == WINDOW_BOTTOM_RIGHT);

  enum DockPosition saved = dock_position;
  for (int dock=0;dock<DOCK_POSITIONS;dock++) {
    dock_position = (enum DockPosition)dock;
    windows_size(1280,772);
    area = shell_dock_workspace(1280,772);
    assert(p->placement == WINDOW_BOTTOM_RIGHT);
    assert(p->x == area.x+area.w/2+3 && p->x+p->w == area.x+area.w-3);
    assert(p->y > area.y+area.h/2-40 && p->y+p->h == area.y+area.h-SNAP_BOTTOM_INSET);
  }
  dock_position = saved;
  windows_size(WIDTH,BODY);
  arrange_key(KEY_DOWN);
  assert(p->placement == WINDOW_FLOATING && p->w == original.w && p->h == original.h);
  window_close(WIN_TERMINAL);

  window_open(WIN_FILES);
  const struct Window *files = window_get(WIN_FILES);
  assert(!window_can_place(WIN_FILES,WINDOW_TOP_LEFT));
  arrange_key(KEY_1);
  assert(files->placement == WINDOW_FLOATING);
  char reply[WINDOWS_REPLY_LIMIT];
  assert(windows_request("tile\tfiles\ttop-left",reply,sizeof reply) && !strcmp(reply,"E\tsize\n"));
  window_close(WIN_FILES);
  assert(windows_request("geometry\tfiles",reply,sizeof reply) && !strcmp(reply,"E\tclosed\n"));
}

static void split_shortcut(unsigned scan,bool fine) {
  on_key(KEY_RIGHT_CTRL,true);
  on_key(KEY_RIGHT_SUPER,true);
  on_key(KEY_LEFT_ALT,true);
  if (fine) on_key(KEY_LEFT_SHIFT,true);
  key(scan);
  if (fine) on_key(KEY_LEFT_SHIFT,false);
  on_key(KEY_LEFT_ALT,false);
  on_key(KEY_RIGHT_SUPER,false);
  on_key(KEY_RIGHT_CTRL,false);
}

static void verify_tile_dividers(void) {
  struct SplitGrip grips[4];
  char response[WINDOWS_REPLY_LIMIT];
  window_open(WIN_TERMINAL);
  arrange_key(KEY_LEFT);
  assert(windows_request("split\tcolumns\t60",response,sizeof response) &&
         !strcmp(response,"E\tadjacent\n"));
  window_open(WIN_TIME);
  arrange_key(KEY_RIGHT);
  assert(split_grips(grips) == 1 && grips[0].axis == SPLIT_COLUMNS);
  const struct Window *left = window_get(WIN_TERMINAL), *right = window_get(WIN_TIME);
  struct RectBounds restore = restore_bounds(left);
  struct ControlRect hit = grips[0].hit;
  int x = split_position(SPLIT_COLUMNS), y = hit.y+hit.h/2;
  int initial_width = left->w, initial_right = right->x;
  pointer(x,y,true,false);
  pointer(x+30,y,true,false);
  assert(windows_splitting() && split_drag.preview == x+30);
  assert(left->w == initial_width && right->x == initial_right);
  draw(HEIGHT,getenv("AOS_WINDOW_SPLIT_PREVIEW"));
  pointer(x+30,y,false,false);
  assert(!windows_splitting() && left->w == initial_width+30 && right->x == initial_right+30);
  assert(left->placement == WINDOW_LEFT && right->placement == WINDOW_RIGHT && window_focus() == WIN_TIME);

  split_shortcut(KEY_LEFT,false);
  split_shortcut(KEY_RIGHT,true);
  assert(split_position(SPLIT_COLUMNS) == x+15);
  int current = split_position(SPLIT_COLUMNS);
  pointer(current,y,true,true);
  pointer(0,y,true,true);
  assert(windows_splitting() && split_drag.preview == split_limits(SPLIT_COLUMNS).first);
  key(KEY_ESCAPE);
  pointer(0,y,false,true);
  assert(!windows_splitting() && split_position(SPLIT_COLUMNS) == current);
  struct SplitRange old = split_area(SPLIT_COLUMNS);
  enum DockPosition dock = dock_position;
  pointer(current,y,true,true);
  pointer(current+10,y,true,true);
  assert(windows_splitting());
  dock_position = DOCK_TOP;
  windows_size(1280,772);
  assert(!windows_splitting());
  struct SplitRange wide = split_area(SPLIT_COLUMNS);
  int scaled = split_position(SPLIT_COLUMNS);
  assert(abs((scaled-wide.first)*(old.last-old.first)-(current-old.first)*(wide.last-wide.first))
         <= old.last-old.first);
  assert(left->x+left->w+SPLIT_GAP == scaled && right->x-SPLIT_GAP == scaled);
  dock_position = dock;
  windows_size(WIDTH,BODY);
  pointer(current,y,false,true);
  assert(split_position(SPLIT_COLUMNS) == current);
  assert(windows_request("split\tcolumns\t100",response,sizeof response));
  assert(!strncmp(response,"s\tcolumns\t",10) && right->w == right->min_w);
  assert(windows_request("split\tcolumns\t50",response,sizeof response) && split_position(SPLIT_COLUMNS) == x);
  arrange_key(KEY_DOWN);
  window_open(WIN_TERMINAL);
  arrange_key(KEY_DOWN);
  struct RectBounds returned = window_bounds(left);
  assert(!memcmp(&returned,&restore,sizeof restore));
  window_close(WIN_TERMINAL);
  window_close(WIN_TIME);

  static const enum WinId ids[] = {WIN_TERMINAL,WIN_BROWSER,WIN_NOTIFICATIONS,WIN_CONTENT};
  for (int i=0;i<4;i++) {
    window_open(ids[i]);
    assert(window_place(ids[i],(enum WindowPlacement)(WINDOW_TOP_LEFT+i)));
  }
  assert(split_grips(grips) == 4);
  const struct Window *upper = window_get(WIN_BROWSER), *lower = window_get(WIN_CONTENT);
  int before = split_position(SPLIT_ROWS);
  /* 600 像素的高度只略高於瀏覽器與兩個下方視窗的最小高度。 */
  split_shortcut(KEY_DOWN,false);
  int after = split_position(SPLIT_ROWS);
  assert(after > before && upper->y+upper->h == after-SPLIT_GAP && lower->y == after+SPLIT_GAP);
  assert(window_get(WIN_NOTIFICATIONS)->y == lower->y && left->h == upper->h);
  assert(windows_request("split\trows\t50",response,sizeof response) &&
         !strncmp(response,"s\trows\t",7) && split_position(SPLIT_ROWS) == before);

  window_open(WIN_SETTINGS);
  set_window_bounds(&windows[WIN_SETTINGS],(struct RectBounds){x-40,0,x+40,BODY-50});
  assert(!split_available(SPLIT_COLUMNS,WIN_NONE));
  window_close(WIN_SETTINGS);
  for (int i=3;i>=0;i--) window_close(ids[i]);
  assert(split_grips(grips) == 0);
}

static enum WinId selection(void) {
  assert(windows_switcher_active());
  return switcher.ids[switcher.selected];
}

static void show_from_menu(void) {
  linux_status_tap(16,WIDTH);
  for (int i = 0; i <= MENU_SWITCHER; ++i) key(KEY_DOWN);
  key(KEY_ENTER);
  assert(windows_switcher_active() && !switcher.hold_alt);
}

static void desktop_menu_item(void) {
  linux_status_tap(16,WIDTH);
  if (windows_desktop_showing()) draw(HEIGHT,getenv("AOS_RESTORE_WINDOWS_SCREENSHOT"));
  for (int i = 0; i <= MENU_SHOW_DESKTOP; ++i) key(KEY_DOWN);
  key(KEY_ENTER);
}

static void verify_show_desktop(void) {
  assert(!windows_desktop_available());
  window_open(WIN_TERMINAL);
  arrange_key(KEY_LEFT);
  const struct Window *terminal = window_get(WIN_TERMINAL);
  struct Window arrangement = *terminal;
  window_open(WIN_TIME);
  const struct Window *clock = window_get(WIN_TIME);
  tap(clock->x+clock->w-56,clock->y+16);
  assert(clock->open && clock->minimized);
  window_open(WIN_SETTINGS);
  const struct Window *settings = window_get(WIN_SETTINGS);
  draw(HEIGHT,NULL);
  size_t sample = (settings->y+LINUX_STATUS_HEIGHT+34)*WIDTH+settings->x+12;
  uint32_t frame_color = pixels[sample];

  on_key(KEY_LEFT_CTRL,true);
  on_key(KEY_RIGHT_SUPER,true);
  on_key(KEY_D,true);
  on_key(KEY_D,true);
  on_key(KEY_RIGHT_SUPER,false);
  on_key(KEY_LEFT_CTRL,false);
  on_key(KEY_D,false);
  assert(windows_desktop_showing() && window_focus() == WIN_NONE);
  assert(settings->open && !settings->minimized && !window_content_visible(WIN_SETTINGS));
  assert(terminal->placement == WINDOW_LEFT && !window_content_visible(WIN_TERMINAL));
  assert(!windows_press(settings->x+settings->w-23,settings->y+16,NULL));
  draw(HEIGHT,getenv("AOS_SHOW_DESKTOP_SCREENSHOT"));
  assert(pixels[sample] != frame_color);

  arrange_key(KEY_D);
  assert(!windows_desktop_showing() && window_focus() == WIN_SETTINGS && window_content_visible(WIN_SETTINGS));
  assert(terminal->x == arrangement.x && terminal->y == arrangement.y &&
         terminal->w == arrangement.w && terminal->h == arrangement.h &&
         terminal->placement == arrangement.placement && clock->minimized);
  draw(HEIGHT,NULL);
  assert(pixels[sample] == frame_color);

  desktop_menu_item();
  assert(windows_desktop_showing() && window_focus() == WIN_NONE);
  desktop_menu_item();
  assert(!windows_desktop_showing() && window_focus() == WIN_SETTINGS);

  arrange_key(KEY_D);
  show_from_menu();
  assert(selection() == WIN_SETTINGS);
  key(KEY_DOWN);
  assert(selection() == WIN_TIME);
  key(KEY_ENTER);
  assert(!windows_desktop_showing() && window_focus() == WIN_TIME);
  assert(!clock->minimized && settings->open);

  arrange_key(KEY_D);
  assert(windows_desktop_showing());
  draw(HEIGHT,NULL);
  struct DockLayout layout = dock_layout(WIDTH,BODY);
  int terminal_slot = 0;
  while (terminal_slot < layout.visible && dock[dock_item(layout,terminal_slot)].id != WIN_TERMINAL)
    ++terminal_slot;
  assert(!layout.paged && terminal_slot < layout.visible);
  struct ControlRect cell = dock_cell(layout,terminal_slot);
  tap(cell.x+cell.w/2,cell.y+cell.h/2);
  assert(!windows_desktop_showing() && window_focus() == WIN_TERMINAL && settings->open);

  window_open(WIN_INSTALL);
  arrange_key(KEY_D);
  assert(!windows_desktop_available() && !windows_desktop_showing() && window_focus() == WIN_INSTALL);
  window_close(WIN_INSTALL);
  window_close(WIN_SETTINGS);
  window_close(WIN_TIME);
  window_close(WIN_TERMINAL);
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

static void open_system_menu(void) {
  linux_pointer(16,8,false,true);
  linux_pointer(16,8,true,true);
  linux_pointer(16,8,false,true);
  assert(shell_menu_active() && menu.first == 0 && !menu.press.active);
}

static void verify_system_menu_scroll(void) {
  enum { SHORT_HEIGHT = 420, SHORT_BODY = SHORT_HEIGHT-LINUX_STATUS_HEIGHT };
  draw(SHORT_HEIGHT,NULL);
  window_open(WIN_TERMINAL);
  enum WinId original = window_focus();
  struct MenuLayout tall = menu_layout(900);
  assert(tall.list.rows == LENGTH(system_items) && !tall.bar.last);

  open_system_menu();
  struct MenuLayout layout = menu_layout(SHORT_BODY);
  assert(layout.box.y+layout.box.h+4 <= SHORT_BODY && layout.list.rows >= 8 && layout.bar.last);
  assert(layout.list.row_height >= MENU_MIN_ROW && menu.scroll.expires);
  draw(SHORT_HEIGHT,getenv("AOS_WINDOW_SWITCHER_MENU_SCREENSHOT"));
  struct ControlRect row = list_view_row(layout.list,2);
  pointer(row.x+22,row.y+15,false,true);
  linux_pointer_wheel(-3);
  assert(menu.first == 3 && menu.selection == 5);
  pointer(WIDTH-10,row.y+15,false,true);
  linux_pointer_wheel(-4);
  assert(menu.first == 3 && window_focus() == original);
  shell_menu_tick(menu.scroll.expires);
  assert(!scroll_bar_visible(&menu.scroll));
  pointer(layout.bar.track.x+7,layout.bar.track.y+6,false,true);
  assert(scroll_bar_visible(&menu.scroll));
  linux_pointer_wheel(-LENGTH(system_items));
  assert(menu.first == layout.bar.last);
  row = list_view_row(layout.list,layout.list.rows-1);
  tap(row.x+24,row.y+row.h/2);
  assert(!shell_menu_active() && window_focus() == WIN_POWER_ACTIONS);
  window_close(WIN_POWER_ACTIONS);

  open_system_menu();
  row = list_view_row(layout.list,8);
  int x = row.x+22, y = row.y+row.h/2;
  pointer(x,y,false,false);
  pointer(x,y,true,false);
  assert(menu.press.active && menu.first == 0 && window_focus() == original);
  y -= layout.list.row_height*5;
  pointer(x,y,true,false);
  assert(menu.first == 5);
  pointer(x,y+layout.list.row_height*5,true,false);
  assert(menu.first == 0);
  pointer(x,y,true,false);
  pointer(x,y,false,false);
  assert(shell_menu_active() && !menu.press.active && menu.first == 5 && window_focus() == original);

  layout = menu_layout(SHORT_BODY);
  x = layout.bar.track.x+8;
  y = layout.bar.thumb.y+layout.bar.thumb.h/2;
  pointer(x,y,false,true);
  pointer(x,y,true,true);
  assert(menu.scroll.dragging);
  pointer(x,SHORT_BODY-1,true,true);
  pointer(x,SHORT_BODY-1,false,true);
  assert(shell_menu_active() && menu.first == layout.bar.last && !menu.scroll.dragging);
  tap(layout.list.area.x+18,SHORT_BODY-1);
  assert(!shell_menu_active() && window_focus() == original);

  open_system_menu();
  row = list_view_row(layout.list,0);
  pointer(row.x+24,row.y+row.h/2,false,false);
  pointer(row.x+24,row.y+row.h/2,true,false);
  pointer(row.x+70,row.y+row.h/2,true,false);
  pointer(row.x+70,row.y+row.h/2,false,false);
  assert(shell_menu_active() && !menu.press.active && menu.selection == -1 && window_focus() == original);
  pointer(row.x+24,row.y+row.h/2,false,true);
  pointer(row.x+24,row.y+row.h/2,true,true);
  assert(menu.press.active);
  desktop_release_pointer();
  assert(!shell_menu_active() && window_focus() == original);

  on_key(KEY_F10,true);
  on_key(KEY_F10,true);
  on_key(KEY_F10,false);
  assert(shell_menu_active());
  key(KEY_PAGEDOWN);
  assert(menu.selection == layout.list.rows-1 && menu.first == 0);
  key(KEY_PAGEDOWN);
  int next_page = 2*layout.list.rows-1;
  if (next_page >= LENGTH(system_items)) next_page = LENGTH(system_items)-1;
  assert(menu.selection == next_page && menu.first == (size_t)(next_page-layout.list.rows+1));
  key(KEY_PAGEUP);
  assert(menu.selection < layout.list.rows && menu.first == (size_t)menu.selection);
  key(KEY_HOME);
  assert(menu.selection == 0 && menu.first == 0);
  key(KEY_UP);
  assert(menu.selection == LENGTH(system_items)-1 && menu.first == layout.bar.last);
  key(KEY_END);
  assert(menu.selection == LENGTH(system_items)-1 && menu.first == layout.bar.last);
  draw(SHORT_HEIGHT,getenv("AOS_SYSTEM_MENU_LAST_SCREENSHOT"));
  on_key(KEY_ENTER,true);
  on_key(KEY_ENTER,true);
  on_key(KEY_ENTER,false);
  assert(!shell_menu_active() && window_focus() == WIN_POWER_ACTIONS);
  window_close(WIN_POWER_ACTIONS);
  window_close(WIN_TERMINAL);
}

static void verify_pinned_windows(void) {
  window_open(WIN_TERMINAL);
  struct Window *terminal = &windows[WIN_TERMINAL];
  set_window_bounds(terminal,(struct RectBounds){270,76,642,363});
  on_key(KEY_LEFT_CTRL,true);
  on_key(KEY_RIGHT_SUPER,true);
  on_key(KEY_T,true);
  on_key(KEY_T,true);
  on_key(KEY_RIGHT_SUPER,false);
  on_key(KEY_LEFT_CTRL,false);
  on_key(KEY_T,false);
  assert(terminal->pinned);

  window_open(WIN_CONSOLE);
  struct Window *console = &windows[WIN_CONSOLE];
  set_window_bounds(console,(struct RectBounds){100,76,729,450});
  assert(window_focus() == WIN_CONSOLE && window_at(330,100) == WIN_TERMINAL);
  assert(window_at(190,100) == WIN_CONSOLE);
  draw(HEIGHT,getenv("AOS_WINDOW_PIN_SCREENSHOT"));
  assert(pixels[(76+31+LINUX_STATUS_HEIGHT)*WIDTH+330] == ROW_SURFACE);
  assert(pixels[(76+31+LINUX_STATUS_HEIGHT)*WIDTH+190] == NAV);

  arrange_key(KEY_T);
  assert(console->pinned && window_at(330,100) == WIN_CONSOLE);
  arrange_key(KEY_T);
  assert(!console->pinned && window_at(330,100) == WIN_TERMINAL);
  window_open(WIN_FILE_PICKER);
  assert(window_focus() == WIN_FILE_PICKER && window_at(390,160) == WIN_FILE_PICKER);
  window_close(WIN_FILE_PICKER);
  assert(window_focus() == WIN_CONSOLE && window_at(390,160) == WIN_TERMINAL);
  assert(window_fullscreen_set(WIN_CONSOLE,true) && !window_content_visible(WIN_TERMINAL));
  assert(window_fullscreen_set(WIN_CONSOLE,false) && window_content_visible(WIN_TERMINAL));

  tap(terminal->x+terminal->w-56,terminal->y+16);
  assert(terminal->minimized && terminal->pinned && window_at(330,100) == WIN_CONSOLE);
  window_open(WIN_TERMINAL);
  assert(!terminal->minimized && terminal->pinned && window_at(330,100) == WIN_TERMINAL);
  arrange_key(KEY_D);
  assert(window_at(330,100) == WIN_NONE && terminal->pinned);
  arrange_key(KEY_D);
  assert(window_at(330,100) == WIN_TERMINAL && terminal->pinned);

  pointer(330,95,false,true);
  linux_pointer_context();
  for (int row = 0; row <= WINDOW_ACTION_PIN; ++row) key(KEY_DOWN);
  key(KEY_ENTER);
  assert(!terminal->pinned);
  struct ControlRect pin = pin_button(terminal);
  int x = terminal->x+pin.x+pin.w/2, y = terminal->y+pin.y+pin.h/2;
  for (int press = 0; press < 2; ++press) {
    pointer(x,y,false,false);
    pointer(x,y,true,false);
    pointer(x,y,false,false);
    assert(terminal->pinned == (press == 0));
  }
  window_open(WIN_CONSOLE);
  assert(window_at(330,100) == WIN_CONSOLE);

  char reply[WINDOWS_REPLY_LIMIT];
  assert(windows_request("pin\tterminal",reply,sizeof reply));
  assert(strstr(reply,"terminal\t1\t0\t0\n") && window_focus() == WIN_CONSOLE);
  assert(windows_request("pin\tfile-picker",reply,sizeof reply) && !strcmp(reply,"E\tclosed\n"));
  window_close(WIN_TERMINAL);
  assert(windows_request("unpin\tterminal",reply,sizeof reply) && !strcmp(reply,"E\tclosed\n"));
  window_open(WIN_TERMINAL);
  assert(!terminal->pinned);
  window_close(WIN_TERMINAL);
  window_close(WIN_CONSOLE);
}

static void title_menu_shortcut(void) {
  on_key(KEY_LEFT_SHIFT,true);
  key(KEY_F10);
  on_key(KEY_LEFT_SHIFT,false);
}

static void verify_window_inventory_and_title_menu(void) {
  char reply[WINDOWS_REPLY_LIMIT], request[64], row[64];
  for (enum WinId id = 0; id < WIN_COUNT; ++id) {
    window_open(id);
    const struct Window *p = window_get(id);
    const char *name = window_specs[id].key;
    assert(name && window_focus() == id);
    for (enum WinId older = 0; older < id; ++older)
      assert(strcmp(name,window_specs[older].key));
    snprintf(row,sizeof row,"\n%s\t0\t0\t1\n",name);
    assert(windows_request("list-all",reply,sizeof reply) && strstr(reply,row));
    assert(windows_request("list",reply,sizeof reply) && (strstr(reply,row) != NULL) == window_specs[id].pinnable);
    snprintf(request,sizeof request,"geometry\t%s",name);
    snprintf(row,sizeof row,"g\t%s\tfloating\t%d\t%d\t%d\t%d\n",name,p->x,p->y,p->w,p->h);
    assert(windows_request(request,reply,sizeof reply) && !strcmp(reply,row));

    title_menu_shortcut();
    assert(linux_context_menu_active() && !shell_menu_active());
    assert(window_focus() == id);
    on_key(KEY_ESCAPE,true);
    on_key(KEY_ESCAPE,true);
    on_key(KEY_ESCAPE,false);
    assert(p->open && !linux_context_menu_active());
    window_close(id);
  }

  /* 驗證桌面回覆可容納所有視窗，同時保留單一鍵盤焦點。 */
  for (enum WinId id = 0; id < WIN_COUNT; ++id) windows[id].open = true;
  assert(windows_request("list-all",reply,sizeof reply));
  unsigned lines = 0;
  for (const char *p = reply; *p; ++p) lines += *p == '\n';
  assert(lines == WIN_COUNT+1);
  for (enum WinId id = 0; id < WIN_COUNT; ++id) windows[id].open = false;

  window_open(WIN_SETTINGS);
  assert(windows_request("pin\tsettings",reply,sizeof reply) && !strcmp(reply,"E\tunavailable\n"));
  title_menu_shortcut();
  title_menu_shortcut();
  assert(!linux_context_menu_active());
  title_menu_shortcut();
  key(KEY_DOWN);
  key(KEY_DOWN);
  key(KEY_DOWN);
  key(KEY_ENTER);
  assert(window_get(WIN_SETTINGS)->minimized);
  window_close(WIN_SETTINGS);

  quick_launch_open();
  desktop_select_input(2);
  key(KEY_1);
  char reading[128] = "", after[128] = "";
  desktop_input_preview(reading,sizeof reading);
  assert(*reading);
  title_menu_shortcut();
  key(KEY_DOWN);
  key(KEY_ENTER);
  assert(windows_adjusting() && adjust.resize && adjust.window == WIN_QUICK_LAUNCH);
  key(KEY_ESCAPE);
  desktop_input_preview(after,sizeof after);
  assert(!strcmp(reading,after) && window_get(WIN_QUICK_LAUNCH)->open);
  window_close(WIN_QUICK_LAUNCH);
  desktop_select_input(0);
  puts("所有原生視窗的 ID、幾何資訊與鍵盤標題選單均已驗證。");
}

static void verify_windows_ipc(bool divider) {
  window_open(WIN_TERMINAL);
  window_open(WIN_SETTINGS);
  enum WinId other = divider ? WIN_TIME : WIN_CONSOLE;
  if (divider) window_open(WIN_BROWSER);
  window_open(other);
  desktop_open_start();
  FILE *ready = fopen("/tmp/window-pin-ready","w");
  assert(ready && !fclose(ready));
  uint64_t end = hal.millis()+18000;
  while (hal.millis() < end && access("/tmp/window-pin-done",F_OK)) {
    struct pollfd waiters[DESKTOP_OPEN_FDS];
    desktop_open_waiters(waiters);
    poll(waiters,DESKTOP_OPEN_FDS,20);
    desktop_open_poll(waiters,hal.millis(),access("/tmp/window-pin-lock",F_OK) != 0);
  }
  assert(!access("/tmp/window-pin-done",F_OK));
  assert(!window_get(WIN_TERMINAL)->pinned && window_focus() == other);
}

static void ignore_choice(const char *path,void *context) {
  (void)path;
  (void)context;
}

static void verify_window_actions(void) {
  char reply[WINDOWS_REPLY_LIMIT];
  window_open(WIN_TERMINAL);
  assert(window_place(WIN_TERMINAL,WINDOW_LEFT));
  assert(window_set_pinned(WIN_TERMINAL,true));
  struct Window terminal = *window_get(WIN_TERMINAL);
  window_open(WIN_SETTINGS);
  assert(windows_request("minimize\tterminal",reply,sizeof reply));
  assert(strstr(reply,"terminal\t1\t1\t0\n") && strstr(reply,"settings\t0\t0\t1\n"));
  assert(windows_request("focus\tterminal",reply,sizeof reply));
  const struct Window *restored = window_get(WIN_TERMINAL);
  assert(strstr(reply,"terminal\t1\t0\t1\n") && window_focus() == WIN_TERMINAL);
  assert(restored->placement == terminal.placement && restored->pinned);
  assert(restored->x == terminal.x && restored->y == terminal.y &&
         restored->w == terminal.w && restored->h == terminal.h);

  file_picker_open(WIN_TERMINAL,"/tmp","*",ignore_choice,NULL);
  assert(window_focus() == WIN_FILE_PICKER);
  assert(windows_request("minimize\tterminal",reply,sizeof reply) && !strcmp(reply,"E\tunavailable\n"));
  assert(windows_request("focus\tterminal",reply,sizeof reply) && strstr(reply,"file-picker\t0\t0\t1\n"));
  on_key(KEY_LEFT_ALT,true);
  on_key(KEY_F4,true);
  on_key(KEY_F4,true);
  on_key(KEY_LEFT_ALT,false);
  on_key(KEY_F4,false);
  assert(!window_get(WIN_FILE_PICKER)->open && window_focus() == WIN_TERMINAL && restored->open);

  assert(windows_request("minimize\tsettings",reply,sizeof reply) && strstr(reply,"settings\t0\t1\t0\n"));
  assert(windows_request("focus\tsettings",reply,sizeof reply) && strstr(reply,"settings\t0\t0\t1\n"));
  window_open(WIN_INSTALL);
  assert(windows_request("focus\tsettings",reply,sizeof reply) && !strcmp(reply,"E\tunavailable\n"));
  window_close(WIN_INSTALL);

  linux_wifi_open();
  keyboard_toggle();
  assert(window_focus() == WIN_WIFI && keyboard_visible());
  on_key(KEY_LEFT_ALT,true);
  key(KEY_F4);
  on_key(KEY_LEFT_ALT,false);
  assert(!window_get(WIN_WIFI)->open && !keyboard_visible() && window_focus() == WIN_SETTINGS);
  window_close(WIN_SETTINGS);
  window_close(WIN_TERMINAL);
  assert(windows_request("focus\tsettings",reply,sizeof reply) && !strcmp(reply,"E\tclosed\n"));

  on_key(KEY_LEFT_ALT,true);
  key(KEY_F4);
  on_key(KEY_LEFT_ALT,false);
  assert(window_focus() == WIN_NONE);
  key(KEY_F4);
  assert(window_focus() == WIN_ACCOUNT);
  window_close(WIN_ACCOUNT);
  puts("視窗焦點、最小化還原、對話框與 Alt+F4 按鍵重複防護通過。");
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
  verify_pinned_windows();
  bool divider = getenv("AOS_WINDOW_DIVIDER_IPC") != NULL;
  if (divider || getenv("AOS_WINDOW_PIN_IPC")) {
    verify_windows_ipc(divider);
    puts("視窗配置、視窗置頂、焦點與終端機通道驗證通過。");
    return 0;
  }
  verify_window_inventory_and_title_menu();
  verify_window_actions();
  verify_show_desktop();
  verify_snap();
  verify_workspace_fit();
  verify_corner_tiles();
  verify_tile_dividers();
  verify_keyboard_adjustment();
  verify_keyboard();
  verify_touch();
  verify_system_menu_scroll();
  puts("系統選單的滾輪、觸控、滑塊與鍵盤捲動均通過，視窗操作回歸測試通過。");
}
