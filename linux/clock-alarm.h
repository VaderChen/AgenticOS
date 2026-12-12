#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { CLOCK_ALARM_REPLY = 2304, CLOCK_ALARM_REQUEST = 144 };

void clock_alarm_zone_changed(void);
void clock_alarm_init(void);
void clock_alarm_poll(bool visible);
unsigned clock_alarm_wait(unsigned wait_ms);
bool clock_alarm_ringing(void);
size_t clock_alarm_request(const char *request,char *out,size_t capacity);

char *clock_alarm_editor(void);
void clock_alarm_leave(void);
int clock_alarm_header_end(int width);
void clock_alarm_draw(int width,int height);
void clock_alarm_tap(int x,int y,int width,int height);
bool clock_alarm_key(unsigned key,bool down,bool reverse,int height);
void clock_alarm_scroll(int lines,int height);
void clock_alarm_hover(int x,int y,int width,int height);
bool clock_alarm_motion(int y,bool down,int width,int height);
