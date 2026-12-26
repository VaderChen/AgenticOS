#pragma once
#include <stdbool.h>
enum { APP_VIDEO_FRAME = 0x10 };
#define H3_VIDEO_APP_ID "media.h3-video"
void video_view_open(void);
void video_view_draw(int w,int h);
void video_view_tap(int x,int y,int w,int h);
bool video_view_focus_input(int x,int y,int w);
bool video_view_key(unsigned key,bool down);
char *video_view_editor(void);
void video_view_end_edit(void);
int video_view_fd(void);
bool video_view_reap_pending(void);
void video_view_poll(void);
