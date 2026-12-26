#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { NOTIFICATIONS_FRAME = 0x24 };
void notification_view_open(void);
void notification_view_close(void);
void notification_view_frame(const char *text,const char *visible_thread);
bool notification_unread(void);
bool notification_quiet(void);
size_t notification_focus_line(char *output,size_t capacity);
size_t notification_schedule_line(char *output,size_t capacity);
unsigned notification_request_schedule(unsigned start,unsigned end,unsigned days);
bool notification_schedule_busy(void);
void notification_clock_zone_changed(void);
void notification_banner_clear(void);
void notification_timer_banner(const char *title);
void notification_alarm_banner(const char *title);
void notification_banner_draw(int width);
bool notification_banner_contains(int x,int y,int width);
struct ControlRect;
bool notification_banner_dismiss_hit(int x,int y,int width,struct ControlRect *target);
bool notification_banner_tap(int x,int y,int width);
void notification_view_draw(int w, int h);
void notification_view_tap(int x, int y, int w, int h);
bool notification_view_key(unsigned key, bool down, bool read_all, int h);
void notification_view_scroll(int lines, int h);
bool notification_view_motion(int y, bool down, int w, int h);
void notification_view_hover(int x, int y, int w, int h);
void notification_view_tick(uint64_t now);

void notification_toggle_quiet(void);
