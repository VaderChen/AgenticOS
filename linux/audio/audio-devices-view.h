#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { AUDIO_DEVICES_HEADER_HEIGHT = 78 };

void audio_devices_open(void);
void audio_devices_close(void);
int audio_devices_fd(void);
int audio_devices_hotplug_fd(void);
bool audio_devices_reap_pending(void);
void audio_devices_poll(uint64_t now,short events,short hotplug);
void audio_devices_draw(int w,int h);
void audio_devices_tap(int x,int y,int w,int h);
void audio_devices_scroll(int x,int y,int lines,int w,int h);
void audio_devices_hover(int x,int y,int w,int h);
bool audio_devices_motion(int y,bool down,int w,int h);
bool audio_devices_key(unsigned key,bool down,int h);
