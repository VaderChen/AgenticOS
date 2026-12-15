#pragma once
#include <stdbool.h>
#include <stdint.h>

int wallpaper_fd(void);
bool wallpaper_reap_pending(void);
void wallpaper_poll(void);
void wallpaper_reload(void);
void wallpaper_prepare(int width,int height,bool desktop,bool preview);
void wallpaper_draw(int width,int height);
bool wallpaper_has_video(void);
bool wallpaper_motion_requested(void);
void wallpaper_set_active(bool active,int width,int height);
void wallpaper_video_set_gpu(const char *render,const char *pci);
void wallpaper_video_yield_dma(bool webview);
bool wallpaper_video_owns_dma(void);
uint64_t wallpaper_video_frame(void);
void wallpaper_video_fallback(void);
int wallpaper_video_fd(void);
unsigned wallpaper_video_wait(uint64_t now,unsigned wait);
void wallpaper_video_poll(short events,uint64_t now,bool input_ready);
bool linux_open_wallpaper(void);
bool linux_wallpaper_settings_visible(void);
void wallpaper_panel_open(void);
void wallpaper_panel_draw(int w,bool focused);
bool wallpaper_panel_tap(int x,int y,int w);
bool wallpaper_panel_key(unsigned key,bool reverse);
bool wallpaper_animation_enabled(void);
