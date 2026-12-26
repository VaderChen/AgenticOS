#pragma once
#include <stdbool.h>
#include "../shell/windows.h"
void app_view_bind(enum WinId id);
enum WinId app_view_owner(void);
const char *app_window_title(enum WinId id);
const char *app_window_id(enum WinId id);
enum { APP_GAME_FRAME = 0x11 };
enum { APP_DOCUMENT_FRAME = 'y' };
void app_view_message(char kind, const char *text);
bool app_view_open_archive(const char *path);
bool app_view_open_document(const char *path);
bool app_view_open_table(const char *path);
bool app_view_open_spreadsheet(const char *path);
bool app_view_open_office(const char *path);
bool app_view_open_image(const char *path);
void app_view_open_mail_settings(void);
bool app_view_open_mail(void);
bool app_view_open_mailto(const char *uri);
void app_view_close(void);
void app_view_release_pointer(void);
bool app_view_can_close(void);
void app_view_poll(void);
const char *app_view_title(void);
bool app_view_prepare_web(int w, int h);
void app_view_draw(int w, int h);
void app_view_tap(int x, int y, int w, int h);
bool app_view_secondary_tap(int x, int y, int w, int h);
void app_view_hover(int x,int y,bool active);
bool app_view_motion(int x,int y,int w,int h,bool down);
void app_view_scroll(int x,int y,int w,int h,int lines);
bool app_view_slide_action(const char *action);
bool app_view_key(unsigned code, bool down, bool control);
void app_view_clear_shift(void);
bool app_view_share_text(enum WinId id,int x,int y,const char *text,bool drop);
bool app_view_share_files(enum WinId id,const char *const *paths,size_t count,bool drop);
