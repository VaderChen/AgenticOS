#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void print_view_open(void);
bool print_view_path_supported(const char *);
bool print_view_open_path(const char *);
bool print_view_open_text(const char *title,const char *text,size_t length);
void print_view_close(void);
int print_view_fd(void);
bool print_view_reaping(void);
void print_view_poll(void);
void print_view_draw(int w,int h);
void print_view_tap(int x,int y,int w,int h);
bool print_view_key(unsigned key,bool down,bool reverse);
void print_view_scroll(int x,int y,int w,int h,int lines);
void print_view_hover(int x,int y,int w,int h);
bool print_view_motion(int y,bool down,int w,int h);
void print_view_tick(uint64_t now);
