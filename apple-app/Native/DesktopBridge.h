#ifndef AGENTICOS_APPLE_DESKTOP_BRIDGE_H
#define AGENTICOS_APPLE_DESKTOP_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <TargetConditionals.h>
#include "../../kernel/boot-splash.h"
#include "../../linux/display-size.h"
#include "../../linux/host-display.h"

enum { AOS_DESKTOP_WIDTH = 1024, AOS_DESKTOP_HEIGHT = 768, AOS_FRAME_LIMIT = 16384 };
enum { AOS_PANEL_MAX_EDGE = 4096, AOS_PANEL_MAX_PIXELS = 4096 * 2160 };

#if TARGET_OS_OSX
#define AOS_DISPLAY_LOG "mac"
#else
#define AOS_DISPLAY_LOG "ipad"
#endif

int aos_desktop_start(const char *volume);
bool aos_desktop_pointer(int x, int y, bool down);
bool aos_desktop_key(unsigned key);
bool aos_desktop_text(const char *text);
bool aos_desktop_scroll(int lines);
bool aos_desktop_message(char type, const char *text);
int aos_desktop_receive(char *payload, size_t capacity);
// destination 必須保有 after 版內容，新緩衝區傳 0。更新列範圍為 [top, bottom)。
uint64_t aos_desktop_sync_pixels(uint32_t *destination, uint64_t after, size_t *top, size_t *bottom);
// 輪替緩衝區以 stored 版本補齊像素，重繪範圍則以 displayed 版本計算。
uint64_t aos_desktop_sync_frame(uint32_t *destination, uint64_t stored, uint64_t displayed,
                                size_t *top, size_t *bottom);
uint64_t aos_desktop_pixels(uint32_t *destination, uint64_t after);

int aos_ipad_unpack(const char *home, const char *modules, const char *engine, const char *archive, const char *destination);
typedef struct AOSMetalFrames AOSMetalFrames;
typedef void (*AOSMetalFrameUpdate)(void *context);
typedef AOSMetalFrames *(*AOSMetalFrameCreate)(void *context, unsigned width, unsigned height, void **owner);
typedef void (*AOSMetalFrameRelease)(void *owner);
typedef void (*AOSGuestSurfaceOpen)(void *context, int descriptor, const char *video,
                                    unsigned width, unsigned height, bool fill, bool delta, bool share);
void *aos_wallpaper_mailbox_create(void);
void aos_wallpaper_mailbox_destroy(void *mailbox);
uint32_t aos_wallpaper_begin(void *mailbox);
uint32_t aos_wallpaper_offer(void *mailbox, uint32_t stream, void *buffer);
void aos_wallpaper_end(void *mailbox, uint32_t stream);
AOSMetalFrames *aos_metal_frames_create(void *first, void *second, void *third,
                                     unsigned width, unsigned height, size_t pitch);
void aos_metal_frames_bind_buffers(AOSMetalFrames *frames, void *first, void *second, void *third);
void aos_metal_frames_set_update(AOSMetalFrames *frames, AOSMetalFrameUpdate update, void *context);
void aos_metal_frames_destroy(AOSMetalFrames *frames);
typedef struct {
    uint64_t published, presented, published_1s, presented_1s;
    double p95_ms, longest_ms;
} AOSFrameStats;
AOSFrameStats aos_metal_frame_stats(AOSMetalFrames *frames);
bool aos_metal_frame_available(AOSMetalFrames *frames, uint64_t after);
bool aos_metal_copy_pixels(AOSMetalFrames *frames, void *destination, size_t capacity);
int aos_metal_frame_acquire(AOSMetalFrames *frames, uint64_t after, uint64_t *sequence);
void aos_metal_frame_release(AOSMetalFrames *frames, int slot);
bool aos_metal_frame_is_fifo(AOSMetalFrames *frames, int slot, uint64_t sequence);
void aos_metal_frame_submit_fifo(AOSMetalFrames *frames, int slot, uint64_t attempt);
void aos_metal_frame_presented(AOSMetalFrames *frames, int slot, uint64_t sequence,
                              uint64_t attempt, bool fifo, double time);
int aos_metal_run(const char *home, const char *modules, const char *engine, const char *root,
                 const char *profile, int control, int wire, int log, AOSMetalFrames *frames,
                 void *context, AOSMetalFrameCreate create, AOSMetalFrameRelease release,
                 void *surface_context, AOSGuestSurfaceOpen surface_open, void *wallpaper_mailbox);

#endif
