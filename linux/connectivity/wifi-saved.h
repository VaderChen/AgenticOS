#pragma once
#include <stdbool.h>
#include <stdint.h>

bool wifi_saved_has(const char *ssid);
void wifi_saved_open(void);
void wifi_saved_close(void);
void wifi_saved_poll(bool visible,uint64_t now);
void wifi_saved_draw(int width,int height);
bool wifi_saved_tap(int x,int y,int width,int height);
bool wifi_saved_key(unsigned key,bool reverse,int height);
void wifi_saved_scroll(int lines,int height);
void wifi_saved_hover(int x,int y,int width,int height);
bool wifi_saved_motion(int y,bool down,int width,int height);
