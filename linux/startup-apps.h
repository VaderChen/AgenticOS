#pragma once
#include <stdbool.h>
#include <stddef.h>

enum { STARTUP_APPS_REPLY = 1024, STARTUP_APPS_REQUEST = 48 };

int startup_apps_enabled_count(void);
void startup_apps_desktop_ready(void);
void startup_apps_poll(void);
size_t startup_apps_request(const char *request,char *reply,size_t capacity);
void startup_apps_panel_open(void);
void startup_apps_panel_draw(int width);
void startup_apps_panel_tap(int x,int y,int width);
bool startup_apps_panel_key(unsigned key,bool down,bool reverse);
