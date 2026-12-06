#pragma once
#include "windows.h"

void shell_draw_bar(int width, const char *clock, bool wireless, int network, int charge, int volume);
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
void shell_settings_draw(enum WinId id, int width);
void shell_settings_tap(enum WinId id, int x, int y, int width);
void linux_open_panel(enum WinId id);
void shell_launch_app(const char *id);
enum { APP_DOCK_FRAME = 0x18 };
void shell_dock_frame(const char *message);
bool shell_dock_available(void);
bool shell_dock_full(void);
bool shell_dock_pinned(const char *id);
void shell_dock_pin_request(const char *id);
void shell_draw_dock(int width,int height);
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
