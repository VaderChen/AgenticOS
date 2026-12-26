#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void screen_idle_start(uint64_t now);
void screen_idle_activity(uint64_t now);
bool screen_idle_quiet(uint64_t now);
void screen_idle_woke(uint64_t now);
bool screen_idle_was_automatic(void);
void screen_idle_poll(uint64_t now, bool inhibit);
unsigned screen_idle_wait(uint64_t now, unsigned idle_ms);
size_t screen_idle_line(char *out, size_t cap);
bool screen_idle_set_request(const char *request);
size_t screen_awake_request(const char *request,char *out,size_t cap);
void screen_awake_holds(unsigned count);
void screen_idle_panel_open(void);
void screen_awake_panel_open(void);
void screen_idle_panel_draw(int width);
bool screen_idle_panel_tap(int x, int y, int width);
bool screen_idle_panel_key(unsigned key, bool reverse);
void screen_saver_install(unsigned mask);
void screen_saver_panel(unsigned scene);
bool screen_saver_active(void);
bool screen_saver_wallpaper(void);
void screen_saver_clear_wallpaper(void);
void screen_saver_thumbnail(int x,int y,int w,int h);
void screen_saver_draw(int w,int h,bool fullscreen,bool animate);
bool screen_saver_refresh(uint64_t now);
void screen_saver_begin_frame(void);
void screen_saver_end_frame(void);
size_t screen_saver_request(const char *request,char *out,size_t cap);
void screen_saver_input(uint64_t now);
unsigned screen_saver_wait(uint64_t now,unsigned wait);
