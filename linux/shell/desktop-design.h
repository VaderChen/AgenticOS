#pragma once
#include "../display/display-cursor.h"
enum CursorShape desktop_design_cursor(int x,int y);
enum CursorShape desktop_design_drag_cursor(void);
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void desktop_design_receive_message(uint32_t topic,uint64_t changed);
void desktop_design_tick(uint64_t now);
void desktop_design_draw(int width,int height);
/* 走訪上一幀桌面物件的外框，座標不含狀態列。 */
void desktop_design_regions(void (*include)(int x,int y,int w,int h));
bool desktop_design_pointer(int x,int y,bool pressed,int width,int height);
void desktop_design_cancel_press(void);
void desktop_design_tap(int x,int y,int width,int height,bool mouse);
bool desktop_design_key(unsigned key,bool down,bool reverse,int width,int height);
bool desktop_design_editing(void);
bool desktop_design_focus_prompt(int x,int y,int width,int height);
void desktop_design_blur(void);

void ds_aa_circle(float cx,float cy,float r,unsigned rgb,uint8_t alpha);
void ds_hud_corners(int x,int y,int w,int h,int len,unsigned color);
void ds_hud_slashes(int x,int y,int count,int h,unsigned color,uint8_t alpha);

enum { WIDGET_REPLY_LIMIT=8192 };
size_t desktop_widgets_request(const char *action,char *out,size_t size);
void desktop_widget_gallery_open(int x,int y);
void desktop_widget_gallery_draw(int w,int h);
void desktop_widget_gallery_tap(int x,int y,int w,int h);
void desktop_widget_gallery_scroll(int lines,int h);
bool desktop_widget_gallery_key(unsigned key,bool down,bool reverse,int h);
