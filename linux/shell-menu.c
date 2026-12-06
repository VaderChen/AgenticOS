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
#include <sys/utsname.h>

struct Panel {
  enum WinId id;
  enum Icon icon;
};
static const struct Panel indicators[] = {
    {WIN_MONITOR, IC_MONITOR}, {WIN_PLANS, IC_PLAN}, {WIN_LANGUAGE, IC_LANG_EN}, {WIN_INPUT, IC_KEYBOARD},
    {WIN_VOICE, IC_VOICE},       {WIN_ACCOUNT, IC_ACCOUNT},
    {WIN_USAGE, IC_USAGE},       {WIN_BLUETOOTH, IC_BLUETOOTH}, {WIN_WIFI, IC_WIFI},
    {WIN_VOLUME, IC_VOLUME}, {WIN_DISPLAY, IC_DISPLAY}, {WIN_POWER, IC_BATTERY},
    {WIN_NOTIFICATIONS, IC_BELL}};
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
                                            {WIN_SCREENSHOT, IC_DISPLAY}, {WIN_POWER_ACTIONS, IC_POWER}};
static const struct {
  unsigned title;
  struct Panel rows[5];
  int count;
} settings[] = {
  {T_settings_connectivity, {{WIN_WIFI, IC_WIFI}, {WIN_BLUETOOTH, IC_BLUETOOTH},
    {WIN_PROVIDER, IC_CHAT}}, 3},
  {T_settings_interaction, {{WIN_LANGUAGE, IC_LANG_EN}, {WIN_INPUT, IC_KEYBOARD}, {WIN_VOICE, IC_VOICE}}, 3},
  {T_settings_device, {{WIN_DISPLAY, IC_DISPLAY}, {WIN_VOLUME, IC_VOLUME}, {WIN_POWER, IC_BATTERY}, {WIN_POWER_ACTIONS, IC_POWER}}, 4},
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
    struct Panel p = indicators[i];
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
  else if (x >= first_indicator(w)) {
    int pitch = indicator_pitch(w), index = (x-first_indicator(w))/pitch;
    if (first_indicator(w)+index*pitch < SYSTEM_BUTTON) return;
    enum WinId id = indicators[index].id;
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
enum { DOCK_APP_LIMIT = 6, DOCK_APP_ID = 49, DOCK_PITCH = 47 };
static struct DockApp { char id[DOCK_APP_ID], title[161]; } dock_apps[DOCK_APP_LIMIT];
static char dock_content[DOCK_APP_ID], dock_library[DOCK_APP_ID], dock_launch[DOCK_APP_ID];
static bool dock_available, dock_library_content;
static int dock_count, dock_hover = -1, dock_w, dock_h;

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

static int dock_pitch(int width) {
  int pitch = (width-36)/(LENGTH(dock)+dock_count);
  return pitch < DOCK_PITCH ? pitch : DOCK_PITCH;
}
int shell_dock_right(int w) {
  int pitch = dock_pitch(w);
  return pitch >= 18 ? 24+pitch*(LENGTH(dock)+dock_count) : 0;
}
static int dock_hit(int x,int y,int w,int h) {
  int pitch = dock_pitch(w);
  if (pitch <= 0 || x < 18 || y < h-64 || y > h-8) return -1;
  int slot = (x-18)/pitch;
  return slot < LENGTH(dock)+dock_count ? slot : -1;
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
  if (id == WIN_VIDEO) return shell_dock_pinned(H3_VIDEO_APP_ID);
  if (id == WIN_MEDIA) return shell_dock_pinned(MEDIA_APP_ID);
  if (id == WIN_CONTENT) return shell_dock_pinned(dock_content);
  return id == WIN_APPS && !dock_library_content && app_opened() && shell_dock_pinned(dock_library);
}
void shell_dock_hover(int x,int y) {
  int slot = dock_hit(x,y,dock_w,dock_h);
  int hover = slot >= LENGTH(dock) ? slot-LENGTH(dock) : -1;
  if (hover != dock_hover) { dock_hover = hover; desktop_invalidate(); }
}
void shell_draw_dock(int w,int h) {
  const unsigned colors[]={0x43709f,0x2763a8,0x176f79,0x354149,0x695895};
  const unsigned app_colors[]={0x285e69,0x635285,0x785386,0x4d6689,0x386956,0x854f55};
  dock_w = w;
  dock_h = h;
  int pitch = dock_pitch(w);
  if (pitch < 18) return;
  int size = pitch-10, width = 12+pitch*(LENGTH(dock)+dock_count);
  rounded(12,h-61,width,51,14,0xcad0d8);
  rounded(12,h-63,width,51,14,0xf6f8fb);
  if (dock_count) rect(17+LENGTH(dock)*pitch,h-54,1,30,LINE);
  for (int i = 0; i < LENGTH(dock)+dock_count; ++i) {
    int x = 23+i*pitch, y = h-39-size/2;
    bool builtin = i < LENGTH(dock);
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
      if (!strcmp(dock_launch,app->id) && desktop_waiting("L"))
        linux_activity(x+(size-22)/2,y+(size-22)/2,PAPER);
    }
    if (id != WIN_NONE && window_get(id)->open)
      rounded(x+(size-7)/2,h-19,7,3,1,color);
  }
  if (dock_hover >= 0 && dock_hover < dock_count) {
    const char *title = dock_apps[dock_hover].title;
    int bubble = text_width(title)+22;
    if (bubble > w-24) bubble = w-24;
    int left = 23+(LENGTH(dock)+dock_hover)*pitch+size/2-bubble/2;
    if (left < 12) left = 12;
    if (left+bubble > w-12) left = w-12-bubble;
    control_card(left,h-102,bubble,32);
    row_label(left+6,h-102,bubble-12,32,title,INK,1,true);
  }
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
  int slot = dock_hit(x,y,w,h);
  if (slot < 0 || dock_pitch(w) < 18) return false;
  if (slot < LENGTH(dock)) linux_open_panel(dock[slot].id);
  else shell_launch_app(dock_apps[slot-LENGTH(dock)].id);
  return true;
}
