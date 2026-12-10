#pragma once
#include <stdbool.h>

int wallpaper_fd(void);
bool wallpaper_reap_pending(void);
void wallpaper_poll(void);
void wallpaper_reload(void);
void wallpaper_prepare(int width,int height,bool desktop,bool preview);
void wallpaper_draw(int width,int height);
bool linux_open_wallpaper(void);
bool linux_wallpaper_settings_visible(void);
void wallpaper_panel_open(void);
void wallpaper_panel_draw(int w,bool focused);
bool wallpaper_panel_tap(int x,int y);
bool wallpaper_panel_key(unsigned key,bool reverse);
