#pragma once
#include "icons.h"
#include "windows.h"

struct ControlRect;
struct DamageRegions;
struct DamageRegions shell_bar_regions(int width,unsigned parts);
void shell_draw_bar(int width,const char *clock,bool wireless,int network,int charge,int volume,unsigned parts);
unsigned shell_bar_hint(int x,int width,struct ControlRect *hit);
void shell_bar_tap(int x, int width);
bool shell_keyboard_hit(int x, int width);
void shell_draw_locked_bar(int width);
void shell_draw_menu(int height);
bool shell_menu_active(void);
void shell_menu_close(void);
bool shell_menu_tap(int x, int y, int height);
bool shell_menu_motion(int x,int y,bool down,int height);
bool shell_menu_hover(int x,int y,int height);
bool shell_menu_scroll(int x,int y,int lines,int height);
bool shell_menu_key(unsigned key, bool down);
void shell_menu_tick(uint64_t now);
void shell_settings_draw(enum WinId id, int width, int height);
void shell_settings_tap(int x, int y, int width, int height);
bool shell_settings_motion(int x,int y,int width,int height,bool down);
void shell_settings_scroll(int x,int y,int width,int height,int lines);
void shell_settings_hover(int x,int y,int width,int height);
void shell_settings_cancel_scroll(void);
bool shell_settings_key(unsigned key, bool down, bool reverse);
const char *shell_settings_port_editor(void);
void shell_settings_port_character(char c);
void shell_settings_port_paste(const char *text);
enum { SETTINGS_MATCH_LIMIT = 24, SETTINGS_REQUEST_LIMIT = 7+2048, SETTINGS_REPLY_LIMIT = 2048 };
struct SettingsMatch {
  const char *id, *title, *group, *category;
  enum Icon icon;
};
size_t shell_settings_find(const char *query,struct SettingsMatch *matches,size_t capacity);
bool shell_settings_open_page(const char *id);
int shell_search_rank(const char *query,const char *title,const char *const *aliases,size_t count);
size_t shell_settings_request(const char *request, char *reply, size_t capacity);
void linux_open_panel(enum WinId id);
void shell_launch_app(const char *id);
enum { APP_DOCK_FRAME = 0x18, DOCK_APP_ID = 49,
       DOCK_ORDER_REQUEST = 2*DOCK_APP_ID+1, DOCK_ORDER_REPLY = 1400 };
void shell_dock_frame(const char *message);
bool shell_dock_available(void);
bool shell_dock_full(void);
bool shell_dock_pinned(const char *id);
void shell_dock_pin_request(const char *id);
void shell_dock_shift(const char *id,int direction);
size_t shell_dock_order_request(const char *request,char *reply,size_t capacity);
bool shell_dock_drag_press(int x,int y,int width,int height);
bool shell_dock_drag_motion(int x,int y,bool down,int width,int height);
bool shell_dock_drag_cancel(void);
void shell_draw_dock(int width,int height,bool show_hint);
bool shell_dock_contains(int x,int y,int w,int h);
bool shell_dock_tap(int x,int y,int width,int height);
struct DockWorkspace { int x, y, w, h; };
struct DockWorkspace shell_dock_workspace(int width,int height);
bool shell_dock_restores(enum WinId id);
void shell_dock_hover(int x,int y);
bool shell_dock_scroll(int x,int y,int lines,int width,int height);
void shell_dock_settings_draw(int width,int height);
void shell_dock_settings_tap(int x,int y,int width);
bool shell_dock_settings_motion(int x,bool down,int width);
bool shell_dock_settings_key(unsigned key,bool down,bool reverse);
