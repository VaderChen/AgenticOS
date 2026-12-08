#pragma once
#include <stdbool.h>
#include "wifi-query.h"

void wifi_nearby_reset(void);
void wifi_nearby_event(enum WifiQueryEvent event,const char *entry);
void wifi_nearby_read_cache(void);
bool wifi_nearby_has_entries(void);
void wifi_nearby_draw(int width,int height,bool focused,const char *ssid);
bool wifi_nearby_tap(int x,int y,int width,int height,const char **ssid);
bool wifi_nearby_key(unsigned key);
const char *wifi_nearby_choose(void);
void wifi_nearby_scroll(int x,int y,int width,int height,int lines);
void wifi_nearby_hover(int x,int y,int width,int height);
bool wifi_nearby_motion(int y,bool down,int width,int height);
void wifi_nearby_tick(uint64_t now);
