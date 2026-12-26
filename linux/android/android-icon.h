#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { ANDROID_ICON_EDGE=96, ANDROID_ICON_BYTES=ANDROID_ICON_EDGE*ANDROID_ICON_EDGE*4 };
bool android_icon_draw(const char *path,int x,int y,int size);
bool android_icon_pending(void);
void android_icon_poll(void);
void android_icon_update(const char *path,const uint8_t *rgba);
int android_shortcut(const char *path,char id[256]);
