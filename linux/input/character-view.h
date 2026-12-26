#pragma once
#include <stdbool.h>
#include <stdint.h>

void character_view_open(void);
void character_view_close(void);
char *character_view_editor(void);
char *character_view_query(void);
const char *character_view_copy_text(void);
bool character_view_input_hit(int x,int y,int w);
void character_view_draw(int w,int h);
void character_view_tap(int x,int y,int w,int h);
bool character_view_key(unsigned key,bool down,bool shift,int w,int h);
void character_view_scroll(int lines,int w,int h);
bool character_view_motion(int y,bool down,int w,int h);
void character_view_hover(int x,int y,int w,int h);
void character_view_tick(uint64_t now);
unsigned character_view_wait(uint64_t now,unsigned idle_ms);
