#pragma once
#include <stdbool.h>
#include <stddef.h>

#define CLOCK_TIMER_REPLY 1200
#define STOPWATCH_REPLY 4096

void clock_timer_init(void);
void clock_timer_poll(bool can_draw);
unsigned clock_timer_wait(unsigned wait_ms, bool can_draw);
bool clock_timer_finished(void);
void clock_timer_select_countdown(void);
void clock_timer_select_alarm(void);
void clock_timer_select_world(void);
char *clock_timer_editor(void);
void clock_timer_close(void);
size_t clock_timer_request(const char *request, char *out, size_t capacity);
size_t stopwatch_request(const char *request, char *out, size_t capacity);

void clock_timer_draw(int w, int h);
void clock_timer_tap(int x, int y, int w, int h);
bool clock_timer_undo_lap(bool down);
bool clock_timer_copy_laps(bool down);
bool clock_timer_key(unsigned key, bool down, bool reverse, int h);
void clock_timer_scroll(int lines, int h);
void clock_timer_hover(int x, int y, int w, int h);
bool clock_timer_motion(int y, bool down, int w, int h);
