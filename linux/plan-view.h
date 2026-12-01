#pragma once
#include <stdbool.h>
void plan_view_frame(char type,const char *s);
void plan_view_open(void), plan_view_draw(int w,int h);
bool plan_view_tap(int x,int y,int w,int h);
char *plan_editor(void);
void plan_submit(void);
bool plan_active(void);
