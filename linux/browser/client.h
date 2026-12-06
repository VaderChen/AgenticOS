#pragma once
#include <stdbool.h>
void browser_open(void),browser_close(void),browser_poll(void),browser_draw(int w,int h);
bool browser_tap(int x,int y,int w,int h),browser_key(unsigned key,bool down);
void browser_clipboard_shortcut(bool paste,bool ctrl);
void browser_enter(void);
void browser_screen_changed(bool awake);
int browser_update_fd(void);
/* 傳回 xdg-open 狀態。成功代表桌面已收下開啟要求。 */
unsigned char browser_open_url(const char *url);
