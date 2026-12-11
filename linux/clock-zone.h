#pragma once
#include <stdbool.h>

void clock_zone_init(void);
const char *clock_zone_local_id(void);
void clock_zone_reset(void);
void clock_zone_draw(int w,int h);
void clock_zone_tap(int x,int y,int w,int h);
bool clock_zone_key(unsigned key,bool down,bool reverse,int h);
void clock_zone_scroll(int lines,int h);
