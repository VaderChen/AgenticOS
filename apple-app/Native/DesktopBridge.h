#ifndef AGENTICOS_APPLE_DESKTOP_BRIDGE_H
#define AGENTICOS_APPLE_DESKTOP_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "../../kernel/boot-splash.h"
#include "../../linux/display-size.h"

enum { AOS_DESKTOP_WIDTH = 1024, AOS_DESKTOP_HEIGHT = 768, AOS_FRAME_LIMIT = 16384 };
enum { AOS_PANEL_MAX_EDGE = 4096, AOS_PANEL_MAX_PIXELS = 4096 * 2160 };

int aos_desktop_start(const char *volume);
bool aos_desktop_pointer(int x, int y, bool down);
bool aos_desktop_key(unsigned key);
bool aos_desktop_text(const char *text);
bool aos_desktop_scroll(int lines);
bool aos_desktop_message(char type, const char *text);
int aos_desktop_receive(char *payload, size_t capacity);
uint64_t aos_desktop_pixels(uint32_t *destination, uint64_t after);

int aos_ipad_unpack(const char *home, const char *modules, const char *engine, const char *archive, const char *destination);
typedef struct AOSiPadFrames AOSiPadFrames;
AOSiPadFrames *aos_ipad_frames_create(void *first, void *second, void *third,
                                     unsigned width, unsigned height, size_t pitch);
void aos_ipad_frames_destroy(AOSiPadFrames *frames);
int aos_ipad_frame_acquire(AOSiPadFrames *frames, uint64_t after, uint64_t *sequence);
void aos_ipad_frame_release(AOSiPadFrames *frames, int slot);
void aos_ipad_frame_presented(AOSiPadFrames *frames, uint64_t sequence, double time);
int aos_ipad_run(const char *home, const char *modules, const char *engine, const char *root,
                 const char *profile, int control, int wire, int log, AOSiPadFrames *frames);

#endif
