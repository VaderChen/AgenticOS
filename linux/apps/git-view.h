#pragma once
#include <stdbool.h>
#include <stdint.h>

void git_view_open(const char *path);
void git_view_close(void);
char *git_view_editor(void);
void git_view_find(void);
void git_view_submit(void);
int git_view_fd(void);
bool git_view_reaping(void);
void git_view_poll(void);
void git_view_draw(int w,int h);
void git_view_tap(int x,int y,int w,int h,bool extend);
bool git_view_key(unsigned key,bool down,bool extend);
bool git_view_copy(void);
bool git_view_select_page(void);
void git_view_scroll(int x,int y,int w,int h,int lines);
void git_view_hover(int x,int y,int w,int h);
bool git_view_motion(int y,bool down,int w,int h);
void git_view_tick(uint64_t now);
