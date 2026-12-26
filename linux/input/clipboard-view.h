#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "clipboard.h"

bool clipboard_view_share(int x,int y,int w,int h,char out[CLIPBOARD_CAPACITY]);

char *clipboard_view_editor(void);
bool clipboard_view_input_hit(int x,int y,int w);
void clipboard_view_close(void);
enum ClipboardScope { CLIP_ALL, CLIP_PINNED, CLIP_UNPINNED, CLIP_SCOPE_COUNT };
void clipboard_view_filter(enum ClipboardScope scope);
bool clipboard_view_prepare(const char *scope,const char *separator);
void clipboard_view_draw(int w,int h);
void clipboard_view_tap(int x,int y,int w,int h);
bool clipboard_view_key(unsigned key,bool down,bool shift,int h);
void clipboard_view_scroll(int lines,int h);
bool clipboard_view_motion(int y,bool down,int w,int h);
void clipboard_view_hover(int x,int y,int w,int h);
void clipboard_view_receive_message(uint32_t topic,uint64_t changed);
void clipboard_view_tick(uint64_t now);
