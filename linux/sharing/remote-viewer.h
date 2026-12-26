#pragma once
#include "../shell/windows.h"
#include <stddef.h>

size_t yourdesk_view_request(const char *action,char *out,size_t capacity);

size_t android_session_status(char *out,size_t capacity);
void android_rotate(void);
bool android_window_icon(int x,int y,int size);
const char *android_window_title(void);
bool android_open(const char *path);
bool android_account_available(void);
void android_account_open(void);
unsigned android_account_label(void);
struct RemoteViewer;
struct RemoteViewer *remote_viewer(enum WinId id);

void remote_viewer_close(struct RemoteViewer *viewer);
void remote_viewer_cancel_input(struct RemoteViewer *viewer);
int remote_viewer_fd(struct RemoteViewer *viewer);
bool remote_viewer_reaping(struct RemoteViewer *viewer);
void remote_viewer_poll(struct RemoteViewer *viewer, short events,bool active);
void remote_viewer_draw(struct RemoteViewer *viewer, int w,int h);
void remote_viewer_tap(struct RemoteViewer *viewer, int x,int y,int w,int h);
bool remote_viewer_focus_input(struct RemoteViewer *viewer, int x,int y,int w);
bool remote_viewer_editing(struct RemoteViewer *viewer);
const char *remote_viewer_copy_text(struct RemoteViewer *viewer);
unsigned remote_viewer_caption(struct RemoteViewer *viewer);
bool remote_viewer_paste_name(struct RemoteViewer *viewer,const char *text);
void remote_viewer_character(struct RemoteViewer *viewer, char c);
bool remote_viewer_accept(struct RemoteViewer *viewer);
bool yourdesk_keyboard_active(void);
bool remote_viewer_key(struct RemoteViewer *viewer, unsigned key,bool down,bool shift,bool modified);
bool remote_viewer_drag(struct RemoteViewer *viewer, int x,int y,int w,int h,bool down);
void remote_viewer_hover(struct RemoteViewer *viewer, int x,int y,int w,int h);
bool remote_viewer_context(struct RemoteViewer *viewer, int x,int y,int w,int h);
void remote_viewer_wheel(struct RemoteViewer *viewer, int x,int y,int w,int h,int lines);
