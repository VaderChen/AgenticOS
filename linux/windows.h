#pragma once
#include <stdbool.h>
#include <stdint.h>
enum WinId {
  WIN_WIFI,
  WIN_POWER,
  WIN_TIME,
  WIN_APPS,
  WIN_CONSOLE,
  WIN_INPUT,
  WIN_VOICE,
  WIN_LANGUAGE,
  WIN_ACCOUNT,
  WIN_USAGE,
  WIN_SETTINGS,
  WIN_ABOUT,
  WIN_CONTENT,
  WIN_PLANS, WIN_TERMINAL, WIN_BROWSER, WIN_MONITOR,
  WIN_VOLUME, WIN_DISPLAY, WIN_HARDWARE, WIN_BLUETOOTH,
  WIN_INSTALL, WIN_OTA, WIN_PROVIDER, WIN_DEVELOPMENT, WIN_POWER_ACTIONS, WIN_VAULT, WIN_FILES, WIN_TOOL_LOG, WIN_COUNT,
  WIN_NONE
};
struct Window {
  int x, y, w, h;
  int old_x, old_y, old_w, old_h;
  int min_w, min_h;
  bool open, minimized, maximized;
};
void windows_size(int width, int height);
void window_open(enum WinId id);
void window_close(enum WinId id);
enum WinId window_focus(void);
const struct Window *window_get(enum WinId id);
bool window_content_visible(enum WinId id);
const char *window_title(enum WinId id);
void window_draw_loading(enum WinId id, const char *stage, uint64_t started, int width);
void windows_refresh_loading(uint64_t now);
void windows_draw(void (*content)(enum WinId, int, int));
void windows_draw_power_wait(int width, int height);
bool windows_press(int x, int y,
                   void (*content)(enum WinId, int, int, int, int));
bool windows_context(int x, int y, bool (*content)(enum WinId, int, int, int, int));
bool windows_move(int x, int y, bool down);
void rounded(int x, int y, int w, int h, int radius, unsigned color);
