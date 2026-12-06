#pragma once
#include <stdbool.h>
#include <stddef.h>

#define CLOCK_TIMER_REPLY 1200

void clock_timer_init(void);
void clock_timer_poll(void);
unsigned clock_timer_wait(unsigned wait_ms);
bool clock_timer_finished(void);
size_t clock_timer_request(const char *request, char *out, size_t capacity);

void clock_timer_draw(int w, int h);
void clock_timer_tap(int x, int y, int w, int h);
bool clock_timer_key(unsigned key, bool down, bool reverse, int h);
void clock_timer_scroll(int lines, int h);
void clock_timer_hover(int x, int y, int w, int h);
bool clock_timer_motion(int y, bool down, int w, int h);
