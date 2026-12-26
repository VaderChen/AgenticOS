#pragma once
#include "../theme.h"
#include "icons.h"
#include <poll.h>

void theme_reload(void);
enum ThemeWidget theme_widget_at(unsigned slot);
void theme_move_widget(enum ThemeWidget widget,enum ThemeWidget target);
bool theme_widget_pending(enum ThemeWidget widget);
void theme_show_widget(enum ThemeWidget widget);
void theme_hide_widget(enum ThemeWidget widget);
struct pollfd theme_waiter(uint64_t now);
unsigned theme_wait(uint64_t now,unsigned base);
void theme_poll(short events,uint64_t now);
void theme_background(int width,int height);
void theme_wallpaper_preview(int x,int y,int width,int height);
bool theme_share_wallpaper(int width,int height,uint64_t now,unsigned *w,unsigned *h);
void theme_wallpaper_active(bool active,uint64_t now);
unsigned theme_wallpaper_wait(uint64_t now,unsigned wait);
void theme_wallpaper_poll(uint64_t now,bool input_ready);
void theme_symbol_icon(int x,int y,int size,enum Icon glyph,unsigned color);
void theme_app_icon(int x,int y,int size,const char *id,const char *title);
const uint32_t *theme_panel_backdrop(const uint32_t *samples,unsigned cols,unsigned rows,
                                   unsigned tint,uint8_t opacity);
void theme_panel_surface(int x,int y,int w,int h,int radius,unsigned border,unsigned tint);
void theme_shadow(int x,int y,int w,int h,int radius);
void theme_window_shadow(int x,int y,int w,int h,int radius,bool moving);
void theme_panel_open(void);
void theme_panel_draw(int width,int height,bool focused);
bool theme_panel_tap(int x,int y,int width,int height);
bool theme_panel_key(unsigned key,bool reverse,int height);
void theme_panel_scroll(int lines,int height);
bool theme_panel_motion(int y,int width,int height,bool down,bool visible);
void theme_panel_tick(uint64_t now);
bool linux_open_theme(void);
