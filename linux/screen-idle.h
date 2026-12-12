#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void screen_idle_start(uint64_t now);
void screen_idle_activity(uint64_t now);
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
