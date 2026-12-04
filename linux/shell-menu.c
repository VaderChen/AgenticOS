#include "controls.h"
#include "strings.h"
#include "shell-menu.h"
#include "../kernel/system.h"
#include "font.h"
#include "plan-view.h"
#include "bluetooth-view.h"
#include "graphics/client.h"
#include "icons.h"
#include "keyboard.h"
#include "surface.h"
#include <stdio.h>
#include <sys/utsname.h>

struct Panel {
  enum WinId id;
  enum Icon icon;
};
static const struct Panel indicators[] = {
    {WIN_MONITOR, IC_MONITOR}, {WIN_PLANS, IC_PLAN}, {WIN_LANGUAGE, IC_LANG_EN}, {WIN_INPUT, IC_KEYBOARD},
    {WIN_VOICE, IC_VOICE},       {WIN_ACCOUNT, IC_ACCOUNT},
    {WIN_USAGE, IC_USAGE},       {WIN_BLUETOOTH, IC_BLUETOOTH}, {WIN_WIFI, IC_WIFI},
    {WIN_VOLUME, IC_VOLUME}, {WIN_DISPLAY, IC_DISPLAY}, {WIN_POWER, IC_BATTERY}};
enum { KEYBOARD_INDICATOR = 3, MENU_CONVERSATION=2, MENU_DESKTOP };
static const struct Panel system_items[] = {{WIN_ABOUT, IC_INFO},
                                            {WIN_SETTINGS, IC_SETTINGS},
                                            [MENU_CONVERSATION] = {WIN_NONE, IC_CHAT},
                                            [MENU_DESKTOP] = {WIN_NONE, IC_DISPLAY},
                                            {WIN_FILES, IC_FOLDER}, {WIN_APPS, IC_APPS},
                                            {WIN_PLANS, IC_PLAN}, {WIN_BROWSER, IC_BROWSER},
                                            {WIN_TERMINAL, IC_CONSOLE}, {WIN_MONITOR, IC_MONITOR}, {WIN_HARDWARE, IC_INFO}, {WIN_CONSOLE, IC_CONSOLE}, {WIN_OTA, IC_RELOAD},
                                            {WIN_POWER_ACTIONS, IC_POWER}};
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
  ITEM_PITCH = 40,
  CLOCK_WIDTH = 64,
  MENU_X = 7,
  MENU_Y = 4,
  MENU_WIDTH = 216,
  MENU_ROW = 38,
  MENU_PAD = 6
};
static bool menu_open;
static int keyboard_item = -1;

static int first_indicator(int w) {
  return w - CLOCK_WIDTH - LENGTH(indicators) * ITEM_PITCH;
}
bool shell_keyboard_hit(int x, int w) {
  int left = first_indicator(w) + KEYBOARD_INDICATOR * ITEM_PITCH;
  return x >= left && x < left + ITEM_PITCH;
}
static void toggle_menu(void) {
  menu_open = !menu_open;
  keyboard_item = -1;
  desktop_invalidate();
}
void shell_draw_bar(int w, const char *clock, bool wireless, int network, int charge, int volume) {
  linux_status_background(0x17202b, 168);
  if (menu_open)
    rounded(6, 2, 36, LINUX_STATUS_HEIGHT - 4, 8, 0x586571);
  linux_icon(IC_MARK, 13, 2, 24, PAPER, 0);
  for (int i = 0; i < LENGTH(indicators); ++i) {
    struct Panel p = indicators[i];
    if (p.id == WIN_LANGUAGE) p.icon = linux_locale_icon(desktop_locale());
    int left = first_indicator(w) + i * ITEM_PITCH;
    if (p.id == WIN_INPUT ? keyboard_visible() : window_focus() == p.id)
      rounded(left + 3, 2, ITEM_PITCH - 6, LINUX_STATUS_HEIGHT - 4, 8,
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
    linux_icon(p.id == WIN_WIFI && !wireless ? IC_CABLE : p.icon, left + (ITEM_PITCH - 22) / 2, 3, 22, color, value);
    if ((p.id == WIN_PLANS && plan_active()) || (p.id == WIN_INPUT && desktop_input_option()) ||
        (p.id == WIN_VOICE && desktop_voice_locale() != 0))
      rounded(left + ITEM_PITCH - 8, 19, 4, 4, 2, 0xb5f2cf);
  }
  label(w - CLOCK_WIDTH + 9, 5, clock, PAPER, 1, w - 4);
}
void shell_bar_tap(int x, int w) {
  if (x < SYSTEM_BUTTON) {
    toggle_menu();
    return;
  }
  menu_open = false;
  if (x >= w - CLOCK_WIDTH)
    linux_open_panel(WIN_TIME);
  else if (x >= first_indicator(w)) {
    enum WinId id = indicators[(x - first_indicator(w)) / ITEM_PITCH].id;
    if (id == WIN_INPUT)
      keyboard_toggle();
    else
      linux_open_panel(id);
  }
  desktop_invalidate();
}
void shell_draw_menu(void) {
  if (!menu_open)
    return;
  linux_protect_browser_frame();
  int h = 2 * MENU_PAD + LENGTH(system_items) * MENU_ROW;
  rounded(MENU_X - 1, MENU_Y + 3, MENU_WIDTH + 2, h + 1, 12, 0xb1b8c0);
  rounded(MENU_X - 1, MENU_Y - 1, MENU_WIDTH + 2, h + 2, 12, 0xbcc1c8);
  rounded(MENU_X, MENU_Y, MENU_WIDTH, h, 11, 0xf7f8fb);
  for (int i = 0; i < LENGTH(system_items); ++i) {
    int y = MENU_Y + MENU_PAD + i * MENU_ROW;
    bool selected = i == keyboard_item;
    if (selected)
      rounded(MENU_X + 5, y + 2, MENU_WIDTH - 10, MENU_ROW - 4, 7, ACCENT);
    unsigned color = selected ? PAPER : INK;
    linux_icon(system_items[i].icon, MENU_X + 15, y + 10, 20, color, 0);
    const char *title;
    if (i == MENU_CONVERSATION || i == MENU_DESKTOP) {
      title=tr(i==MENU_DESKTOP ? T_home_advanced : T_home_simple);
      if ((i==MENU_CONVERSATION) == desktop_simple())
        linux_icon(IC_CHECK,MENU_X+MENU_WIDTH-30,y+12,16,color,0);
    } else title=window_title(system_items[i].id);
    label(MENU_X+46,y+12,title,color,1,MENU_X+MENU_WIDTH-30);
    if (i == 1 || i == MENU_DESKTOP)
      rect(MENU_X + 13, y + MENU_ROW - 1, MENU_WIDTH - 26, 1, LINE);
  }
}
static void select_menu(int index) {
  menu_open = false;
  if (index >= 0 && index < LENGTH(system_items)) {
    if (index==MENU_CONVERSATION || index==MENU_DESKTOP) desktop_set_mode(index==MENU_DESKTOP);
    else linux_open_panel(system_items[index].id);
  }
  desktop_invalidate();
}
bool shell_menu_tap(int x, int y) {
  if (!menu_open)
    return false;
  int top = MENU_Y + MENU_PAD;
  int index = x >= MENU_X && x < MENU_X + MENU_WIDTH && y >= top
                  ? (y - top) / MENU_ROW
                  : -1;
  select_menu(index);
  return true;
}
bool shell_menu_key(unsigned key, bool down) {
  if (key == KEY_F10) {
    if (down)
      toggle_menu();
    return true;
  }
  if (!menu_open)
    return false;
  if (!down)
    return true;
  if (key == KEY_ESCAPE)
    select_menu(-1);
  else if (key == KEY_ENTER || key == KEY_KP_ENTER)
    select_menu(keyboard_item < 0 ? 0 : keyboard_item);
  else if (key == KEY_DOWN || key == KEY_TAB)
    keyboard_item = (keyboard_item + 1) % LENGTH(system_items);
  else if (key == KEY_UP)
    keyboard_item =
        keyboard_item <= 0 ? LENGTH(system_items) - 1 : keyboard_item - 1;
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
void shell_draw_dock(int h){
  const unsigned colors[]={0x43709f,0x2763a8,0x176f79,0x354149,0x695895};
  const int width=12+47*LENGTH(dock);
  rounded(12,h-61,width,51,14,0xcad0d8);
  rounded(12,h-63,width,51,14,0xf6f8fb);
  for(int i=0;i<LENGTH(dock);i++){
    int x=23+i*47;
    rounded(x,h-57,37,35,9,colors[i]);linux_icon(dock[i].icon,x+6,h-52,25,PAPER,0);
    if(window_get(dock[i].id)->open)rounded(x+15,h-19,7,3,1,colors[i]);
  }
}
bool shell_dock_tap(int x,int y,int h){
  if(x<18||x>=18+47*LENGTH(dock)||y<h-64||y>h-8)return false;
  int i=(x-18)/47;if(i>=LENGTH(dock))return false;
  linux_open_panel(dock[i].id);return true;
}
