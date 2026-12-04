#pragma once
#include "windows.h"

void shell_draw_bar(int width, const char *clock, bool wireless, int network, int charge, int volume);
void shell_bar_tap(int x, int width);
bool shell_keyboard_hit(int x, int width);
void shell_draw_menu(void);
bool shell_menu_tap(int x, int y);
bool shell_menu_key(unsigned key, bool down);
void shell_settings_draw(enum WinId id, int width);
void shell_settings_tap(enum WinId id, int x, int y, int width);
void linux_open_panel(enum WinId id);
void shell_draw_dock(int height);
bool shell_dock_tap(int x,int y,int height);
