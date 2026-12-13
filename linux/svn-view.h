#pragma once
#include <stdbool.h>
#include <stdint.h>
void svn_open(const char *path);
void svn_close(void);
int svn_fd(void);
bool svn_reaping(void);
void svn_poll(void);
void svn_draw(int w,int h);
void svn_tap(int x,int y,int w,int h);
bool svn_key(unsigned key,bool down,bool shortcut);
void svn_scroll(int w,int h,int lines);
bool svn_motion(int y,bool down,int w,int h);
void svn_hover(int x,int y,int w,int h);
void svn_tick(uint64_t now);
