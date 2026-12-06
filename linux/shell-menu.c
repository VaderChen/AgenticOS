#define _POSIX_C_SOURCE 200809L
#include "controls.h"
#include "collection.h"
#include "clock-timer.h"
#include "strings.h"
#include "shell-menu.h"
#include "video-view.h"
#include "media-view.h"
#include "../kernel/system.h"
#include "font.h"
#include "plan-view.h"
#include "notification-view.h"
#include "bluetooth-view.h"
#include "graphics/client.h"
#include "icons.h"
#include "keyboard.h"
#include "surface.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/utsname.h>

struct Panel {
  enum WinId id;
  enum Icon icon;
};
static const struct {
  struct Panel panel;
  unsigned hint;
} indicators[] = {
    {{WIN_MONITOR, IC_MONITOR}, T_monitor}, {{WIN_PLANS, IC_PLAN}, T_plans},
    {{WIN_LANGUAGE, IC_LANG_EN}, T_sys_language}, {{WIN_INPUT, IC_KEYBOARD}, T_show_keyboard},
    {{WIN_VOICE, IC_VOICE}, T_voice_settings}, {{WIN_ACCOUNT, IC_ACCOUNT}, T_account_title},
    {{WIN_USAGE, IC_USAGE}, T_usage_title}, {{WIN_BLUETOOTH, IC_BLUETOOTH}, T_bt_title},
    {{WIN_WIFI, IC_WIFI}, T_net_title}, {{WIN_VOLUME, IC_VOLUME}, T_volume},
    {{WIN_DISPLAY, IC_DISPLAY}, T_display_panel}, {{WIN_POWER, IC_BATTERY}, T_battery},
    {{WIN_NOTIFICATIONS, IC_BELL}, T_notifications}};
enum { KEYBOARD_INDICATOR = 3, MENU_CONVERSATION=2, MENU_DESKTOP, MENU_SWITCHER, MENU_SHOW_DESKTOP };
static const struct Panel system_items[] = {{WIN_ABOUT, IC_INFO},
                                            {WIN_SETTINGS, IC_SETTINGS},
                                            [MENU_CONVERSATION] = {WIN_NONE, IC_CHAT},
                                            [MENU_DESKTOP] = {WIN_NONE, IC_DISPLAY},
                                            [MENU_SWITCHER] = {WIN_NONE, IC_RESTORE},
                                            [MENU_SHOW_DESKTOP] = {WIN_NONE, IC_VISIBILITY},
                                            {WIN_QUICK_LAUNCH, IC_SEARCH}, {WIN_NOTIFICATIONS, IC_BELL},
                                            {WIN_CLIPBOARD_HISTORY, IC_PASTE},
                                            {WIN_FILES, IC_FOLDER}, {WIN_TEXT_EDITOR, IC_FILE}, {WIN_APPS, IC_APPS},
                                            {WIN_PLANS, IC_PLAN}, {WIN_BROWSER, IC_BROWSER},
                                            {WIN_TERMINAL, IC_CONSOLE}, {WIN_MONITOR, IC_MONITOR}, {WIN_HARDWARE, IC_INFO}, {WIN_CONSOLE, IC_CONSOLE}, {WIN_OTA, IC_RELOAD},
                                            {WIN_CHARACTERS, IC_CHARACTERS}, {WIN_CALCULATOR, IC_CALCULATOR},
                                            {WIN_COLOR_METER, IC_COLOR_METER}, {WIN_SCREENSHOT, IC_DISPLAY},
                                            {WIN_POWER_ACTIONS, IC_POWER}};
static const struct {
  unsigned title;
  struct Panel rows[5];
  int count;
} settings[] = {
  {T_settings_connectivity, {{WIN_WIFI, IC_WIFI}, {WIN_BLUETOOTH, IC_BLUETOOTH},
    {WIN_PROVIDER, IC_CHAT}}, 3},
  {T_settings_interaction, {{WIN_LANGUAGE, IC_LANG_EN}, {WIN_INPUT, IC_KEYBOARD}, {WIN_VOICE, IC_VOICE}}, 3},
  {T_settings_device, {{WIN_DISPLAY, IC_DISPLAY}, {WIN_VOLUME, IC_VOLUME},
    {WIN_POWER, IC_BATTERY}, {WIN_POWER_ACTIONS, IC_POWER}, {WIN_DOCK, IC_SETTINGS}}, 5},
  {T_settings_system, {{WIN_ACCOUNT, IC_ACCOUNT}, {WIN_VAULT, IC_LOCK},
    {WIN_USAGE, IC_USAGE}, {WIN_TIME, IC_TIME}, {WIN_DEVELOPMENT, IC_CONSOLE}}, 5}
};
#define LENGTH(list) ((int)(sizeof(list) / sizeof((list)[0])))
enum {
  SYSTEM_BUTTON = 48,
  MAX_INDICATOR_PITCH = 40,
  CLOCK_WIDTH = 64,
  MENU_X = 7,
  MENU_Y = 4,
  MENU_WIDTH = 216,
  MENU_MIN_ROW = 32,
  MENU_MAX_ROW = 38,
  MENU_PAD = 6,
  MENU_SCROLL_GUTTER = 20,
  MENU_DRAG_THRESHOLD = 7
};
static struct {
  size_t first;
  int selection;
  bool open;
  struct ScrollBarInput scroll;
  struct {
    size_t first;
    int row, x, y;
    bool active, moved;
  } press;
} menu = {.selection=-1};

struct MenuLayout {
  struct ControlRect box;
  struct ListView list;
  struct ScrollBar bar;
};

static struct MenuLayout menu_layout(int height) {
  const int count = LENGTH(system_items);
  int available = height-MENU_Y-2*MENU_PAD-4;
  int row = available/count;
  if (row < MENU_MIN_ROW) row = MENU_MIN_ROW;
  if (row > MENU_MAX_ROW) row = MENU_MAX_ROW;
  int visible = available > 0 ? available/row : 0;
  if (visible > count) visible = count;
  struct ControlRect box = {MENU_X,MENU_Y,MENU_WIDTH,2*MENU_PAD+visible*row};
  int gutter = visible < count ? MENU_SCROLL_GUTTER : 0;
  struct ListView list = list_view((struct ControlRect){box.x+5,box.y+MENU_PAD,
                                   box.w-10-gutter,visible*row},row);
  size_t last = scroll_last((size_t)count,(size_t)visible);
  menu.first = scroll_step(menu.first,last,0);
  if (visible && menu.selection >= 0) {
    size_t selected = (size_t)menu.selection;
    if (selected < menu.first) menu.first = selected;
    else if (selected >= menu.first+(size_t)visible) menu.first = selected-(size_t)visible+1;
  }
  struct ControlRect track = {list.area.x+list.area.w,list.area.y,gutter,list.area.h};
  return (struct MenuLayout){box,list,scroll_bar(track,(size_t)count,(size_t)visible,menu.first)};
}

static int indicator_pitch(int w) {
  int pitch = (w-SYSTEM_BUTTON-CLOCK_WIDTH)/LENGTH(indicators);
  return pitch < 22 ? 22 : pitch > MAX_INDICATOR_PITCH ? MAX_INDICATOR_PITCH : pitch;
}
static int first_indicator(int w) { return w-CLOCK_WIDTH-LENGTH(indicators)*indicator_pitch(w); }
static int indicator_at(int x,int w) {
  int first = first_indicator(w), pitch = indicator_pitch(w);
  if (x < SYSTEM_BUTTON || x < first || x >= w-CLOCK_WIDTH) return -1;
  int index = (x-first)/pitch;
  return first+index*pitch >= SYSTEM_BUTTON ? index : -1;
}
unsigned shell_bar_hint(int x,int w,struct ControlRect *hit) {
  int top = -LINUX_STATUS_HEIGHT;
  if (x < SYSTEM_BUTTON) {
    *hit = (struct ControlRect){0,top,SYSTEM_BUTTON,LINUX_STATUS_HEIGHT};
    return T_hint_system_menu;
  }
  if (x >= w-CLOCK_WIDTH) {
    *hit = (struct ControlRect){w-CLOCK_WIDTH,top,CLOCK_WIDTH,LINUX_STATUS_HEIGHT};
    return T_date_time;
  }
  int index = indicator_at(x,w);
  if (index < 0) return 0;
  int pitch = indicator_pitch(w);
  *hit = (struct ControlRect){first_indicator(w)+index*pitch,top,pitch,LINUX_STATUS_HEIGHT};
  return index == KEYBOARD_INDICATOR && keyboard_visible() ? T_hint_hide_keyboard : indicators[index].hint;
}
static int keyboard_left(int w) { return first_indicator(w)+KEYBOARD_INDICATOR*indicator_pitch(w); }
bool shell_keyboard_hit(int x, int w) {
  int left = keyboard_left(w);
  return x >= left && x < left + indicator_pitch(w);
}
void shell_draw_locked_bar(int w) {
  int left = keyboard_left(w), pitch = indicator_pitch(w);
  linux_status_background(NAV,255);
  if (keyboard_visible()) rounded(left+3,2,pitch-6,LINUX_STATUS_HEIGHT-4,8,0x55616c);
  linux_icon(IC_KEYBOARD,left+(pitch-22)/2,3,22,INK,0);
}
bool shell_menu_active(void) { return menu.open; }

static void toggle_menu(void) {
  if (menu.open) { shell_menu_close(); return; }
  menu.open = true;
  if (menu_layout(windows_height()).bar.last) scroll_bar_show(&menu.scroll,hal.millis());
  desktop_invalidate();
}
void shell_draw_bar(int w, const char *clock, bool wireless, int network, int charge, int volume) {
  linux_status_background(0x17202b, 168);
  if (menu.open)
    rounded(6, 2, 36, LINUX_STATUS_HEIGHT - 4, 8, 0x586571);
  linux_icon(IC_MARK, 13, 2, 24, PAPER, 0);
  int pitch = indicator_pitch(w);
  for (int i = 0; i < LENGTH(indicators); ++i) {
    struct Panel p = indicators[i].panel;
    if (p.id == WIN_LANGUAGE) p.icon = linux_locale_icon(desktop_locale());
    int left = first_indicator(w)+i*pitch;
    if (left < SYSTEM_BUTTON) continue;
    if (p.id == WIN_INPUT ? keyboard_visible() : window_focus() == p.id)
      rounded(left + 3, 2, pitch - 6, LINUX_STATUS_HEIGHT - 4, 8,
              0x55616c);
    int value = p.id == WIN_WIFI ? network : p.id == WIN_POWER ? charge : p.id == WIN_VOLUME ? volume : 0;
    unsigned color = 0xf6f7fa;
    if (p.id == WIN_BLUETOOTH) {
      enum BluetoothIndicator bt = bluetooth_indicator();
      value = bt == BT_OFF ? -1 : 0;
      color = bt == BT_CONNECTED ? 0xb5f2cf : bt == BT_SEARCHING ? 0xffda89
            : bt == BT_OFF || bt == BT_UNKNOWN ? 0xc0c8d0 : color;
    }
    if (p.id == WIN_WIFI)
      color = network >= 0 ? 0xb5f2cf : 0xd9dee4;
    if (p.id == WIN_VOLUME && volume<=0)color=0xb6bec9;
    if (p.id == WIN_VOICE && desktop_recording())color=0x74efe1;
    if (p.id == WIN_POWER && charge >= 0 && charge < 16)
      color = 0xffc489;
    if (p.id == WIN_NOTIFICATIONS && notification_quiet()) value = -1;
    linux_icon(p.id == WIN_WIFI && !wireless ? IC_CABLE : p.icon, left + (pitch - 22) / 2, 3, 22, color, value);
    if ((p.id == WIN_PLANS && plan_active()) || (p.id == WIN_INPUT && desktop_input_option()) ||
        (p.id == WIN_VOICE && desktop_voice_locale() != 0))
      rounded(left+pitch-8,19,4,4,2,0xb5f2cf);
    if (p.id == WIN_NOTIFICATIONS && notification_unread())
      rounded(left+pitch-9,4,6,6,3,0x8bd8ff);
  }
  label(w - CLOCK_WIDTH + 9, 5, clock, PAPER, 1, w - 4);
  if (clock_timer_finished()) rounded(w-10,4,6,6,3,0xffd187);
}
void shell_bar_tap(int x, int w) {
  if (x < SYSTEM_BUTTON) {
    toggle_menu();
    return;
  }
  shell_menu_close();
  if (x >= w - CLOCK_WIDTH)
    linux_open_panel(WIN_TIME);
  else {
    int index = indicator_at(x,w);
    if (index < 0) return;
    enum WinId id = indicators[index].panel.id;
    if (id == WIN_INPUT)
      keyboard_toggle();
    else
      linux_open_panel(id);
  }
  desktop_invalidate();
}
void shell_menu_close(void) {
  if (!menu.open) return;
  memset(&menu,0,sizeof menu);
  menu.selection = -1;
  desktop_invalidate();
}

static bool menu_item_enabled(int index) {
  if (index == MENU_SWITCHER) return windows_switcher_available();
  if (index == MENU_SHOW_DESKTOP) return windows_desktop_available();
  return true;
}
void shell_draw_menu(int height) {
  if (!menu.open) return;
  struct MenuLayout layout = menu_layout(height);
  if (!layout.list.rows) return;
  linux_protect_retained_regions();
  struct ControlRect box = layout.box;
  rounded(box.x-1,box.y+3,box.w+2,box.h+1,12,0xb1b8c0);
  rounded(box.x-1,box.y-1,box.w+2,box.h+2,12,0xbcc1c8);
  rounded(box.x,box.y,box.w,box.h,11,0xf7f8fb);
  for (int offset = 0; offset < layout.list.rows; ++offset) {
    int i = (int)menu.first+offset;
    struct ControlRect row = list_view_row(layout.list,offset);
    bool selected = i == menu.selection;
    bool enabled = menu_item_enabled(i);
    if (selected)
      rounded(row.x,row.y+2,row.w,row.h-4,7,enabled ? ACCENT : TINT);
    unsigned color = enabled ? (selected ? PAPER : INK) : DIM;
    int icon = 20;
    bool restoring = i == MENU_SHOW_DESKTOP && windows_desktop_showing();
    linux_icon(system_items[i].icon,row.x+20-icon/2,row.y+(row.h-icon)/2,icon,color,restoring);
    int label_width = row.w-49;
    const char *title;
    if (i == MENU_CONVERSATION || i == MENU_DESKTOP) {
      title=tr(i==MENU_DESKTOP ? T_home_advanced : T_home_simple);
      label_width -= 24;
      if ((i==MENU_CONVERSATION) == desktop_simple())
        linux_icon(IC_CHECK,row.x+row.w-25,row.y+(row.h-16)/2,16,color,0);
    } else if (i == MENU_SWITCHER) title = tr(T_window_switcher);
    else if (i == MENU_SHOW_DESKTOP) title = tr(restoring ? T_windows_restore : T_show_desktop);
    else title = window_title(system_items[i].id);
    row_label(row.x+41,row.y,label_width,row.h,title,color,1,false);
    if (i == 1 || i == MENU_DESKTOP)
      rect(row.x+8,row.y+row.h-1,row.w-16,1,LINE);
  }
  scroll_bar_draw(layout.bar,&menu.scroll);
}
static void select_menu(int index) {
  if (index >= 0 && index < LENGTH(system_items) && !menu_item_enabled(index)) return;
  shell_menu_close();
  if (index >= 0 && index < LENGTH(system_items)) {
    if (index==MENU_CONVERSATION || index==MENU_DESKTOP) desktop_set_mode(index==MENU_DESKTOP);
    else if (index == MENU_SWITCHER) windows_switcher_open(false,false);
    else if (index == MENU_SHOW_DESKTOP) windows_desktop_toggle();
    else linux_open_panel(system_items[index].id);
  }
}

static int menu_hit(struct MenuLayout layout,int x,int y) {
  int row = list_view_hit(layout.list,x,y);
  return row < 0 ? -1 : (int)menu.first+row;
}

bool shell_menu_tap(int x, int y, int height) {
  if (!menu.open) return false;
  struct MenuLayout layout = menu_layout(height);
  int index = menu_hit(layout,x,y);
  if (index >= 0 || !control_contains(layout.box,x,y)) select_menu(index);
  return true;
}

bool shell_menu_motion(int x,int y,bool down,int height) {
  if (!menu.open) return false;
  if (!down && !menu.press.active && !menu.scroll.dragging) return false;
  struct MenuLayout layout = menu_layout(height);
  uint64_t now = hal.millis();
  if (menu.scroll.dragging) {
    if (scroll_bar_motion(layout.bar,&menu.scroll,y,down,now,&menu.first) || !down)
      desktop_invalidate();
    return true;
  }
  if (!menu.press.active) {
    if (!control_contains(layout.box,x,y)) select_menu(-1);
    else if (scroll_bar_press(layout.bar,&menu.scroll,x,y,now,&menu.first)) {
      menu.selection = -1;
      desktop_invalidate();
    } else {
      menu.selection = menu.press.row = menu_hit(layout,x,y);
      menu.press.x = x;
      menu.press.y = y;
      menu.press.first = menu.first;
      menu.press.active = true;
      menu.press.moved = false;
      desktop_invalidate();
    }
    return true;
  }
  int travel = menu.press.y-y;
  if (abs(travel) >= MENU_DRAG_THRESHOLD || abs(menu.press.x-x) >= MENU_DRAG_THRESHOLD)
    menu.press.moved = true;
  if (menu.press.moved) {
    bool redraw = menu.selection >= 0;
    menu.selection = -1;
    if (layout.bar.last) {
      size_t first = scroll_step(menu.press.first,layout.bar.last,travel/layout.list.row_height);
      if (first != menu.first || abs(travel) >= MENU_DRAG_THRESHOLD) {
        if (scroll_bar_show(&menu.scroll,now) || first != menu.first) redraw = true;
        menu.first = first;
      }
    }
    if (redraw) desktop_invalidate();
  }
  if (!down) {
    menu.press.active = false;
    int row = menu_hit(layout,x,y);
    if (!menu.press.moved && row >= 0 && row == menu.press.row) select_menu(row);
  }
  return true;
}

bool shell_menu_scroll(int x,int y,int lines,int height) {
  if (!menu.open) return false;
  struct MenuLayout layout = menu_layout(height);
  if (!menu.press.active && !menu.scroll.dragging && layout.bar.last && lines &&
      control_contains(layout.box,x,y)) {
    menu.first = scroll_step(menu.first,layout.bar.last,lines);
    menu.selection = menu_hit(layout,x,y);
    scroll_bar_show(&menu.scroll,hal.millis());
    desktop_invalidate();
  }
  return true;
}

bool shell_menu_hover(int x,int y,int height) {
  if (!menu.open) return false;
  struct MenuLayout layout = menu_layout(height);
  int row = menu_hit(layout,x,y);
  bool redraw = scroll_bar_hover(layout.bar,&menu.scroll,x,y,hal.millis());
  if (redraw || row != menu.selection) desktop_invalidate();
  menu.selection = row;
  return true;
}

void shell_menu_tick(uint64_t now) {
  if (menu.open && scroll_bar_tick(&menu.scroll,now)) desktop_invalidate();
}

bool shell_menu_key(unsigned key, bool down) {
  if (key == KEY_F10) {
    if (down)
      toggle_menu();
    return true;
  }
  if (!menu.open)
    return false;
  if (!down)
    return true;
  struct MenuLayout layout = menu_layout(windows_height());
  if (key == KEY_ESCAPE) { shell_menu_close(); return true; }
  if (key == KEY_ENTER || key == KEY_KP_ENTER) {
    if (!menu.press.active && !menu.scroll.dragging && layout.list.rows)
      select_menu(menu.selection < 0 ? (int)menu.first : menu.selection);
    return true;
  }
  if (!layout.list.rows || menu.press.active || menu.scroll.dragging) return true;
  int selected = menu.selection;
  const int count = LENGTH(system_items);
  switch (key) {
  case KEY_HOME: selected = 0; break;
  case KEY_END: selected = count-1; break;
  case KEY_DOWN: case KEY_TAB:
    selected = selected < 0 ? (int)menu.first : (selected+1)%count;
    break;
  case KEY_UP:
    if (selected < 0 && menu.first) selected = (int)menu.first-1;
    else selected = selected > 0 ? selected-1 : count-1;
    break;
  case KEY_PAGEUP:
    selected = selected < 0 ? (int)menu.first : selected-layout.list.rows;
    break;
  case KEY_PAGEDOWN:
    selected = selected < 0 ? (int)menu.first+layout.list.rows-1 : selected+layout.list.rows;
    break;
  default: return true;
  }
  menu.selection = selected < 0 ? 0 : selected >= count ? count-1 : selected;
  size_t previous = menu.first;
  menu_layout(windows_height());
  if (menu.first != previous) scroll_bar_show(&menu.scroll,hal.millis());
  desktop_invalidate();
  return true;
}
enum { GRID_GAP = 8, GRID_LEFT = 8, GRID_TOP = 6,
       GROUP_HEADER = 30, GROUP_ROW = 37, GROUP_BOTTOM = 6 };
static int settings_card_height(int group) {
  return GROUP_HEADER + settings[group].count * GROUP_ROW + GROUP_BOTTOM;
}
static struct ControlRect settings_group(int w, int i) {
  int cell = (w - 2 * GRID_LEFT - GRID_GAP) / 2;
  int y = GRID_TOP;
  for (int first = 0; first < i - i % 2; first += 2) {
    int left = settings_card_height(first), right = settings_card_height(first + 1);
    y += (left > right ? left : right) + GRID_GAP;
  }
  return (struct ControlRect){GRID_LEFT + i % 2 * (cell + GRID_GAP), y, cell, settings_card_height(i)};
}
void shell_settings_draw(enum WinId id, int w) {
  if (id == WIN_ABOUT) {
    struct utsname info;
    linux_icon(IC_MARK, 16, 13, 36, ACCENT, 0);
    label(64, 15, "AgenticOS", INK, 2, w - 12);
    label(64,44,AGENTICOS_RELEASE,DIM,1,w-12);
    char line[120];
    if (!uname(&info)) {
      snprintf(line, sizeof line, "%.28s %.40s", info.sysname, info.release);
      label(18, 67, line, INK, 1, w - 12);
    }
    snprintf(line, sizeof line, "%s  ·  %llu MiB RAM", hal.arch,
             (unsigned long long)(memory_pages(false) / 256));
    label(18, 100, line, DIM, 1, w - 12);
    const char *device = graphics_device();
    snprintf(line, sizeof line, "%s", device ? device : tr(T_software_renderer));
    label(18, 128, line, DIM, 1, w - 12);
    return;
  }
  for (int i = 0; i < LENGTH(settings); ++i) {
    struct ControlRect r = settings_group(w, i);
    control_card(r.x, r.y, r.w, r.h);
    label(r.x + 12, r.y + 8, tr(settings[i].title), DIM, 1, r.x + r.w - 8);
    for (int j = 0; j < settings[i].count; ++j) {
      struct Panel p = settings[i].rows[j];
      if (p.id == WIN_LANGUAGE) p.icon = linux_locale_icon(desktop_locale());
      int y = r.y + GROUP_HEADER + j * GROUP_ROW;
      if (j) rect(r.x + 42, y, r.w - 54, 1, LINE);
      linux_icon(p.icon, r.x + 12, y + 9, 21, ACCENT, p.id == WIN_WIFI ? 3 : 0);
      int end = r.x + r.w - 10;
      if (p.id == WIN_ACCOUNT) {
        const char *state = tr(T_not_supported_yet);
        int left = end - text_width(state);
        if (left > r.x + 50 + text_width(window_title(p.id))) {
          label(left,y+11,state,DIM,1,end);
          end=left-8;
        }
      }
      label(r.x + 42, y + 11, window_title(p.id), INK, 1, end);
    }
  }
}
void shell_settings_tap(enum WinId id, int x, int y, int w) {
  if (id != WIN_SETTINGS) return;
  for (int i = 0; i < LENGTH(settings); ++i) {
    struct ControlRect r = settings_group(w, i);
    int offset = y - r.y - GROUP_HEADER;
    if (x >= r.x && x < r.x + r.w && offset >= 0 && offset < settings[i].count * GROUP_ROW) {
      linux_open_panel(settings[i].rows[offset / GROUP_ROW].id);
      return;
    }
  }
}

static const struct Panel dock[]={{WIN_FILES,IC_FOLDER},{WIN_APPS,IC_APPS},{WIN_BROWSER,IC_BROWSER},{WIN_TERMINAL,IC_CONSOLE},{WIN_PLANS,IC_PLAN}};
enum { DOCK_APP_LIMIT = 6, DOCK_APP_ID = 49, DOCK_DEFAULT_SIZE = 44,
       DOCK_MIN_SIZE = 28, DOCK_MAX_SIZE = 64, DOCK_MIN_PITCH = 34, DOCK_MARGIN = 8, DOCK_PAD = 5 };
enum DockPosition { DOCK_LEFT, DOCK_TOP, DOCK_RIGHT, DOCK_BOTTOM, DOCK_POSITIONS };
enum { DOCK_NO_HIT = -1, DOCK_PREVIOUS = -2, DOCK_NEXT = -3, DOCK_SETTINGS_ITEM = -4 };
#ifndef DOCK_CONFIG_DIR
#define DOCK_CONFIG_DIR "/etc/agenticos"
#endif
#define DOCK_CONFIG DOCK_CONFIG_DIR "/dock.conf"
static const struct { const char *name; unsigned caption; enum Icon icon; } dock_sides[] = {
  [DOCK_LEFT] = {"left",T_dock_left,IC_BACK}, [DOCK_TOP] = {"top",T_dock_top,IC_UP},
  [DOCK_RIGHT] = {"right",T_dock_right,IC_FORWARD}, [DOCK_BOTTOM] = {"bottom",T_dock_bottom,IC_DOWN},
};
static enum DockPosition dock_position;
static int dock_size = DOCK_DEFAULT_SIZE;
static bool dock_loaded, dock_save_error, dock_resizing;
static int dock_size_before, dock_input = DOCK_POSITIONS;
static struct DockApp { char id[DOCK_APP_ID], title[161]; } dock_apps[DOCK_APP_LIMIT];
static char dock_content[DOCK_APP_ID], dock_library[DOCK_APP_ID], dock_launch[DOCK_APP_ID];
static bool dock_available, dock_library_content;
static int dock_count, dock_hover = DOCK_NO_HIT, dock_w, dock_h, dock_first;

static void dock_load(void) {
  if (dock_loaded) return;
  dock_loaded = true;
  int fd = open(DOCK_CONFIG,O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);
  if (fd < 0) return;
  char text[40], side[8];
  ssize_t bytes = read(fd,text,sizeof text-1);
  close(fd);
  if (bytes <= 0 || bytes >= (ssize_t)sizeof text-1) return;
  text[bytes] = 0;
  int size, end = 0;
  if (sscanf(text,"v1\t%7[^\t]\t%d\n%n",side,&size,&end) != 2 || end != bytes ||
      size < DOCK_MIN_SIZE || size > DOCK_MAX_SIZE) return;
  for (int i = 0; i < DOCK_POSITIONS; ++i) {
    if (!strcmp(side,dock_sides[i].name)) {
      dock_position = (enum DockPosition)i;
      dock_size = size;
      return;
    }
  }
}
static bool dock_save(void) {
  int dir = open(DOCK_CONFIG_DIR,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  if (dir < 0) return false;
  char staging[] = DOCK_CONFIG_DIR "/.dock.XXXXXX";
  int fd = mkstemp(staging);
  bool renamed = false;
  if (fd >= 0) {
    bool synced = dprintf(fd,"v1\t%s\t%d\n",dock_sides[dock_position].name,dock_size) > 0 && !fsync(fd);
    renamed = !close(fd) && synced && !rename(staging,DOCK_CONFIG);
    if (!renamed) unlink(staging);
  }
  if (renamed && fsync(dir)) perror("dock config directory");
  close(dir);
  return renamed;
}
static void dock_changed(void) {
  dock_hover = DOCK_NO_HIT;
  desktop_invalidate();
}

bool shell_dock_available(void) { return dock_available; }
bool shell_dock_full(void) { return dock_count >= DOCK_APP_LIMIT; }
bool shell_dock_pinned(const char *id) {
  for (int i = 0; i < dock_count; ++i)
    if (!strcmp(dock_apps[i].id,id)) return true;
  return false;
}
void shell_dock_pin_request(const char *id) {
  bool pinned = shell_dock_pinned(id);
  if (!dock_available || desktop_waiting("\x18") || (!pinned && shell_dock_full())) return;
  char request[DOCK_APP_ID+8];
  snprintf(request,sizeof request,"%s\t%s",pinned ? "unpin" : "pin",id);
  send_frame(APP_DOCK_FRAME,request);
}

void shell_dock_frame(const char *text) {
  if (!strncmp(text,"view\t",5)) {
    char target = text[5];
    if ((target != 'a' && target != 'c' && target != 's') || text[6] != '\t' || !text[7] ||
        strlen(text+7) >= sizeof dock_library) return;
    if (target == 's') {
      if (!strcmp(dock_launch,text+7)) dock_launch[0] = 0;
      return;
    }
    snprintf(dock_library,sizeof dock_library,"%s",text+7);
    dock_library_content = target == 'c';
    if (dock_library_content) snprintf(dock_content,sizeof dock_content,"%s",dock_library);
    if (!strcmp(dock_launch,dock_library)) {
      dock_launch[0] = 0;
      if (!dock_library_content) window_open(WIN_APPS);
    }
    return;
  }
  if (strncmp(text,"list\n",5)) return;
  struct DockApp next[DOCK_APP_LIMIT] = {0};
  int count = 0;
  for (text += 5; *text && count < DOCK_APP_LIMIT; ++count) {
    const char *end = strchr(text,'\n');
    const char *tab = strchr(text,'\t');
    if (!end || !tab || tab <= text || tab >= end || tab-text >= DOCK_APP_ID ||
        end-tab-1 >= (int)sizeof next[0].title) return;
    snprintf(next[count].id,sizeof next[count].id,"%.*s",(int)(tab-text),text);
    snprintf(next[count].title,sizeof next[count].title,"%.*s",(int)(end-tab-1),tab+1);
    text = end+1;
  }
  if (*text) return;
  memcpy(dock_apps,next,sizeof dock_apps);
  dock_available = true;
  dock_count = count;
  dock_hover = -1;
}

struct DockLayout {
  struct ControlRect box;
  int pitch, visible;
  bool vertical, paged;
};
static struct DockLayout dock_layout(int w,int h) {
  dock_load();
  struct DockLayout layout = {.vertical=dock_position == DOCK_LEFT || dock_position == DOCK_RIGHT};
  int along = layout.vertical ? h : w;
  int across = layout.vertical ? w : h;
  int room = along-2*(DOCK_MARGIN+DOCK_PAD);
  int count = LENGTH(dock)+dock_count;
  if (room < 4*18 || across < 2*(DOCK_MARGIN+DOCK_PAD)+18) return layout;
  int pitch = dock_size+10;
  int fit = room/(count+1);
  if (fit < DOCK_MIN_PITCH) {
    int pages = room/4;
    pitch = pages < DOCK_MIN_PITCH ? pages : DOCK_MIN_PITCH;
  } else if (fit < pitch) pitch = fit;
  int limit = across-2*(DOCK_MARGIN+DOCK_PAD);
  if (pitch > limit) pitch = limit;
  int slots = room/pitch;
  layout.paged = slots < count+1;
  layout.visible = layout.paged ? slots-3 : count;
  layout.pitch = pitch;
  int length = (layout.visible+(layout.paged ? 3 : 1))*pitch+2*DOCK_PAD;
  int depth = pitch+2*DOCK_PAD;
  if (layout.vertical)
    layout.box = (struct ControlRect){dock_position == DOCK_LEFT ? DOCK_MARGIN : w-depth-DOCK_MARGIN,
                                      (h-length)/2,depth,length};
  else
    layout.box = (struct ControlRect){(w-length)/2,
                                      dock_position == DOCK_TOP ? DOCK_MARGIN : h-depth-DOCK_MARGIN,length,depth};
  int last = count-layout.visible;
  if (dock_first > last) dock_first = last;
  return layout;
}
struct DockWorkspace shell_dock_workspace(int w,int h) {
  struct DockWorkspace area = {0,0,w,h};
  if (desktop_simple()) return area;
  struct DockLayout layout = dock_layout(w,h);
  if (!layout.pitch) return area;
  int reserved = layout.pitch+2*(DOCK_MARGIN+DOCK_PAD);
  if (layout.vertical) {
    area.w -= reserved;
    if (dock_position == DOCK_LEFT) area.x = reserved;
  } else {
    area.h -= reserved;
    if (dock_position == DOCK_TOP) area.y = reserved;
  }
  return area;
}
static int dock_item(struct DockLayout layout,int slot) {
  if (layout.paged && slot == 0) return DOCK_PREVIOUS;
  slot -= layout.paged;
  if (slot < layout.visible) return dock_first+slot;
  if (layout.paged && slot == layout.visible) return DOCK_NEXT;
  return DOCK_SETTINGS_ITEM;
}
static struct ControlRect dock_cell(struct DockLayout layout,int slot) {
  int pitch = layout.pitch;
  int x = layout.box.x+DOCK_PAD+(layout.vertical ? 0 : slot*pitch);
  int y = layout.box.y+DOCK_PAD+(layout.vertical ? slot*pitch : 0);
  return (struct ControlRect){x,y,pitch,pitch};
}
static int dock_hit(struct DockLayout layout,int x,int y) {
  if (!layout.pitch || !control_contains(layout.box,x,y)) return DOCK_NO_HIT;
  int offset = layout.vertical ? y-layout.box.y : x-layout.box.x;
  int slots = layout.visible+(layout.paged ? 3 : 1);
  if (offset < DOCK_PAD || offset >= DOCK_PAD+slots*layout.pitch) return DOCK_NO_HIT;
  return dock_item(layout,(offset-DOCK_PAD)/layout.pitch);
}
static enum WinId dock_window(const char *id) {
  if (!strcmp(id,H3_VIDEO_APP_ID) && window_get(WIN_VIDEO)->open) return WIN_VIDEO;
  if (!strcmp(id,MEDIA_APP_ID) && window_get(WIN_MEDIA)->open) return WIN_MEDIA;
  if (!strcmp(id,dock_content) && window_get(WIN_CONTENT)->open) return WIN_CONTENT;
  if (!dock_library_content && !strcmp(id,dock_library) && window_get(WIN_APPS)->open &&
      app_opened() && !desktop_waiting("F")) return WIN_APPS;
  return WIN_NONE;
}
bool shell_dock_restores(enum WinId id) {
  for (int i = 0; i < LENGTH(dock); ++i)
    if (id != WIN_APPS && id == dock[i].id) return true;
  if (id == WIN_VIDEO) return shell_dock_pinned(H3_VIDEO_APP_ID);
  if (id == WIN_MEDIA) return shell_dock_pinned(MEDIA_APP_ID);
  if (id == WIN_CONTENT) return shell_dock_pinned(dock_content);
  return id == WIN_APPS && !dock_library_content && app_opened() && shell_dock_pinned(dock_library);
}
void shell_dock_hover(int x,int y) {
  int hover = dock_hit(dock_layout(dock_w,dock_h),x,y);
  if (hover != dock_hover) { dock_hover = hover; desktop_invalidate(); }
}
bool shell_dock_contains(int x,int y,int w,int h) {
  return control_contains(dock_layout(w,h).box,x,y);
}
static const char *dock_title(int item,struct DockLayout layout) {
  if (item == DOCK_SETTINGS_ITEM) return tr(T_dock_settings);
  if (item == DOCK_PREVIOUS && dock_first > 0)
    return tr(layout.vertical ? T_hint_scroll_up : T_previous);
  if (item == DOCK_NEXT && dock_first+layout.visible < LENGTH(dock)+dock_count)
    return tr(layout.vertical ? T_hint_scroll_down : T_next);
  if (item < 0) return NULL;
  return item < LENGTH(dock) ? window_title(dock[item].id) : dock_apps[item-LENGTH(dock)].title;
}
static void dock_draw_title(struct DockLayout layout,struct ControlRect cell,const char *title,int w,int h) {
  int width = text_width(title)+22;
  int room = layout.vertical ? w-layout.box.w-3*DOCK_MARGIN : w-2*DOCK_MARGIN;
  if (width > room) width = room;
  if (width <= 12) return;
  int x = cell.x+(cell.w-width)/2, y = cell.y+(cell.h-30)/2;
  if (layout.vertical)
    x = dock_position == DOCK_LEFT ? layout.box.x+layout.box.w+6 : layout.box.x-width-6;
  else y = dock_position == DOCK_TOP ? layout.box.y+layout.box.h+6 : layout.box.y-36;
  if (x < DOCK_MARGIN) x = DOCK_MARGIN;
  if (x+width > w-DOCK_MARGIN) x = w-width-DOCK_MARGIN;
  if (y < 0) y = 0;
  if (y+30 > h) y = h-30;
  linux_protect_retained_rect(x,y,width,30);
  control_hint_label(x,y,width,title);
}
void shell_draw_dock(int w,int h,bool show_hint) {
  const unsigned colors[]={0x43709f,0x2763a8,0x176f79,0x354149,0x695895};
  const unsigned app_colors[]={0x285e69,0x635285,0x785386,0x4d6689,0x386956,0x854f55};
  dock_w = w;
  dock_h = h;
  struct DockLayout layout = dock_layout(w,h);
  if (!layout.pitch) return;
  struct ControlRect box = layout.box, hovered = {0};
  linux_protect_retained_rect(box.x,box.y,box.w,box.h+2);
  rounded(box.x,box.y+2,box.w,box.h,14,0xbfc9d8);
  rounded(box.x,box.y,box.w,box.h,14,0xd9e1ec);
  rounded(box.x+1,box.y+1,box.w-2,box.h-2,13,0xeff3f9);
  int pitch = layout.pitch, slots = layout.visible+(layout.paged ? 3 : 1);
  int size = pitch-10, inset = (pitch-size)/2;
  for (int slot = 0; slot < slots; ++slot) {
    int i = dock_item(layout,slot);
    struct ControlRect cell = dock_cell(layout,slot);
    if (show_hint && i == dock_hover) {
      hovered = cell;
      rounded(cell.x,cell.y,cell.w,cell.h,10,TINT);
    }
    int x = cell.x+inset, y = cell.y+inset;
    if (i < 0) {
      bool enabled = i == DOCK_SETTINGS_ITEM || (i == DOCK_PREVIOUS ? dock_first > 0 :
                     dock_first+layout.visible < LENGTH(dock)+dock_count);
      enum Icon icon = i == DOCK_SETTINGS_ITEM ? IC_SETTINGS :
          i == DOCK_PREVIOUS ? (layout.vertical ? IC_UP : IC_BACK) : (layout.vertical ? IC_DOWN : IC_FORWARD);
      int span = pitch > 36 ? 20 : pitch-12;
      linux_icon(icon,cell.x+(pitch-span)/2,cell.y+(pitch-span)/2,span,enabled ? ACCENT : DIM,0);
      continue;
    }
    bool builtin = i < LENGTH(dock);
    if (!builtin && i == LENGTH(dock) && i != dock_first) {
      if (layout.vertical) rect(cell.x+6,cell.y,cell.w-12,1,LINE);
      else rect(cell.x,cell.y+6,1,cell.h-12,LINE);
    }
    unsigned color = builtin ? colors[i] : app_colors[i-LENGTH(dock)];
    rounded(x,y,size,size,8,color);
    enum WinId id;
    if (builtin) {
      int icon = size > 26 ? 25 : size-4;
      linux_icon(dock[i].icon,x+(size-icon)/2,y+(size-icon)/2,icon,PAPER,0);
      id = dock[i].id;
    } else {
      const struct DockApp *app = &dock_apps[i-LENGTH(dock)];
      const char *start = app->title;
      while (*start == ' ') start++;
      const char *end = start;
      for (int n = 0; *end && n < (size >= 34 ? 2 : 1); ++n) next_unicode(&end);
      if (*start) {
        char mark[9];
        snprintf(mark,sizeof mark,"%.*s",(int)(end-start),start);
        row_label(x,y,size,size,mark,PAPER,1,true);
      } else linux_icon(IC_APPS,x+4,y+4,size-8,PAPER,0);
      id = dock_window(app->id);
      if (size >= 24 && !strcmp(dock_launch,app->id) && desktop_waiting("L"))
        linux_activity(x+(size-22)/2,y+(size-22)/2,PAPER);
    }
    if (id != WIN_NONE && window_get(id)->open) {
      if (layout.vertical)
        rounded(cell.x+(dock_position == DOCK_LEFT ? 1 : pitch-4),cell.y+(pitch-7)/2,3,7,1,color);
      else
        rounded(cell.x+(pitch-7)/2,cell.y+(dock_position == DOCK_TOP ? 1 : pitch-4),7,3,1,color);
    }
  }
  const char *title = dock_title(dock_hover,layout);
  if (hovered.w && title && *title) dock_draw_title(layout,hovered,title,w,h);
}
void shell_launch_app(const char *id) {
  enum WinId target = dock_window(id);
  if (target != WIN_NONE) {
    dock_launch[0] = 0;
    window_open(target);
  } else if (strcmp(dock_launch,id) || !desktop_waiting("L")) {
    snprintf(dock_launch,sizeof dock_launch,"%s",id);
    app_open_id(id);
  }
}
bool shell_dock_tap(int x,int y,int w,int h) {
  if (desktop_simple()) return false;
  struct DockLayout layout = dock_layout(w,h);
  if (!layout.pitch || !control_contains(layout.box,x,y)) return false;
  int item = dock_hit(layout,x,y);
  if (item == DOCK_PREVIOUS || item == DOCK_NEXT) {
    int last = LENGTH(dock)+dock_count-layout.visible;
    dock_first = (int)scroll_step((size_t)dock_first,(size_t)last,item == DOCK_NEXT ? layout.visible : -layout.visible);
    dock_changed();
  } else if (item == DOCK_SETTINGS_ITEM) linux_open_panel(WIN_DOCK);
  else if (item >= LENGTH(dock)) shell_launch_app(dock_apps[item-LENGTH(dock)].id);
  else if (item >= 0) {
    enum WinId id = dock[item].id;
    if (id != WIN_APPS && window_get(id)->open) window_open(id);
    else linux_open_panel(id);
  }
  return true;
}
bool shell_dock_scroll(int x,int y,int lines,int w,int h) {
  if (desktop_simple()) return false;
  struct DockLayout layout = dock_layout(w,h);
  if (!layout.pitch || !control_contains(layout.box,x,y)) return false;
  if (layout.paged) {
    int last = LENGTH(dock)+dock_count-layout.visible;
    dock_first = (int)scroll_step((size_t)dock_first,(size_t)last,lines);
    dock_changed();
  }
  return true;
}

static struct ControlRect dock_position_button(int i,int w) {
  int width = (w-50)/2;
  return (struct ControlRect){20+(width+10)*(i%2),42+42*(i/2),width,36};
}
static struct ControlRect dock_slider(int w) {
  return (struct ControlRect){25,198,w-50,36};
}
static void select_dock_side(int choice) {
  enum DockPosition before = dock_position;
  dock_position = (enum DockPosition)choice;
  if (dock_position != before) {
    dock_save_error = !dock_save();
    if (dock_save_error) dock_position = before;
    dock_first = 0;
  }
  dock_changed();
}
static void change_dock_size(int size) {
  if (size < DOCK_MIN_SIZE) size = DOCK_MIN_SIZE;
  if (size > DOCK_MAX_SIZE) size = DOCK_MAX_SIZE;
  if (size == dock_size) return;
  dock_size = size;
  dock_changed();
}
static void save_dock_size(int before) {
  if (dock_size == before) return;
  dock_save_error = !dock_save();
  if (dock_save_error) dock_size = before;
  dock_changed();
}
void shell_dock_settings_draw(int w,int h) {
  dock_load();
  control_card(10,10,w-20,124);
  label(20,20,tr(T_dock_position),DIM,1,w-18);
  for (int i = 0; i < DOCK_POSITIONS; ++i) {
    struct ControlRect box = dock_position_button(i,w);
    if (dock_input == i) rounded(box.x-2,box.y-2,box.w+4,box.h+4,8,ACCENT);
    control_action(box.x,box.y,box.w,dock_sides[i].icon,tr(dock_sides[i].caption),dock_position == (enum DockPosition)i);
  }
  control_card(10,148,w-20,103);
  label(20,162,tr(T_dock_size),DIM,1,w-85);
  char pixels[12];
  snprintf(pixels,sizeof pixels,"%d px",dock_size);
  row_label(w-84,154,61,32,pixels,INK,1,true);
  struct ControlRect slider = dock_slider(w);
  int left = slider.x+8, length = slider.w-16;
  int at = left+length*(dock_size-DOCK_MIN_SIZE)/(DOCK_MAX_SIZE-DOCK_MIN_SIZE);
  int y = slider.y+16;
  rounded(left,y,length,5,2,LINE);
  if (at > left) rounded(left,y,at-left,5,2,ACCENT);
  if (dock_input == DOCK_POSITIONS) rounded(at-10,y-8,20,20,10,TINT);
  rounded(at-7,y-5,14,14,7,ACCENT);
  if (dock_save_error) label(20,h-23,tr(T_dock_save_error),INK,1,w-18);
}
static void resize_dock_at(int x,int w) {
  struct ControlRect slider = dock_slider(w);
  int length = slider.w-16;
  if (length <= 0) return;
  int delta = x-slider.x-8;
  if (delta < 0) delta = 0;
  if (delta > length) delta = length;
  change_dock_size(DOCK_MIN_SIZE+(delta*(DOCK_MAX_SIZE-DOCK_MIN_SIZE)+length/2)/length);
}
void shell_dock_settings_tap(int x,int y,int w) {
  dock_load();
  for (int i = 0; i < DOCK_POSITIONS; ++i) {
    if (!control_contains(dock_position_button(i,w),x,y)) continue;
    dock_input = i;
    select_dock_side(i);
    return;
  }
  if (control_contains(dock_slider(w),x,y)) {
    dock_input = DOCK_POSITIONS;
    dock_size_before = dock_size;
    dock_resizing = true;
    resize_dock_at(x,w);
    desktop_invalidate();
  }
}
bool shell_dock_settings_motion(int x,bool down,int w) {
  if (!dock_resizing) return false;
  if (down) resize_dock_at(x,w);
  else {
    dock_resizing = false;
    save_dock_size(dock_size_before);
  }
  return true;
}
bool shell_dock_settings_key(unsigned key,bool down,bool reverse) {
  dock_load();
  switch (key) {
  case KEY_ESCAPE:
    if (down) window_close(WIN_DOCK);
    break;
  case KEY_TAB:
    if (down) dock_input = (dock_input+(reverse ? DOCK_POSITIONS : 1))%(DOCK_POSITIONS+1);
    break;
  case KEY_ENTER: case KEY_KP_ENTER:
    if (down && dock_input < DOCK_POSITIONS) select_dock_side(dock_input);
    break;
  case KEY_LEFT: case KEY_RIGHT: case KEY_UP: case KEY_DOWN:
    if (down && dock_input == DOCK_POSITIONS) {
      int before = dock_size;
      change_dock_size(before+(key == KEY_LEFT || key == KEY_DOWN ? -2 : 2));
      save_dock_size(before);
    } else if (down) {
      int delta = key == KEY_UP || key == KEY_DOWN ? 2 : 1;
      dock_input = (dock_input+delta)%DOCK_POSITIONS;
    }
    break;
  default: return false;
  }
  if (down) desktop_invalidate();
  return true;
}
