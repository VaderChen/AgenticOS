#ifndef AGENTICOS_APPLE_DESKTOP_BRIDGE_H
#define AGENTICOS_APPLE_DESKTOP_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <TargetConditionals.h>
#include "../../kernel/boot-splash.h"
#include "../../linux/display/display-size.h"
#include "../../linux/display/host-display.h"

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
uint8_t aos_desktop_key_character(unsigned key, bool shift);
bool aos_desktop_text(const char *text);
bool aos_desktop_scroll(int lines);
bool aos_desktop_message(char type, const char *text);
// 單一原型桌面由主執行緒接收通知。回呼在桌面執行緒執行，不得直接操作 UI。
void aos_desktop_observe(void (*wake)(void));
bool aos_desktop_has_messages(void);
uint64_t aos_desktop_revision(void);
void aos_desktop_acknowledge(uint64_t displayed);
int aos_desktop_receive(char *payload, size_t capacity);
// destination 必須保有 after 版內容，新緩衝區傳 0。更新列範圍為 [top, bottom)。
uint64_t aos_desktop_sync_pixels(uint32_t *destination, uint64_t after, size_t *top, size_t *bottom);
// 輪替緩衝區以 stored 版本補齊像素，重繪範圍則以 displayed 版本計算。
uint64_t aos_desktop_sync_frame(uint32_t *destination, uint64_t stored, uint64_t displayed,
                                size_t *top, size_t *bottom);
uint64_t aos_desktop_pixels(uint32_t *destination, uint64_t after);
bool aos_desktop_copy_rgb(void *destination, size_t capacity);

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
bool aos_wallpaper_accepted(void *mailbox, uint32_t stream, uint32_t ticket);
void aos_wallpaper_end(void *mailbox, uint32_t stream);
enum { AOS_METAL_FRAME_SLOTS = 2 };
AOSMetalFrames *aos_metal_frames_create(void *first, void *second,
                                     unsigned width, unsigned height, size_t pitch);
// 先持有一份共享畫格，只有讀寫重疊或排隊時才建立第二份。
AOSMetalFrames *aos_metal_frames_create_display(void *pixels, void *buffer, void *texture,
                                               unsigned width, unsigned height, size_t pitch);
// 只在成功取得畫格後取用，貼圖保留至該畫格釋放。
void *aos_metal_frame_texture(AOSMetalFrames *frames, int slot);
bool aos_metal_frames_trim(AOSMetalFrames *frames);
bool aos_metal_frames_trim_idle(AOSMetalFrames *frames);
void aos_metal_frames_set_update(AOSMetalFrames *frames, AOSMetalFrameUpdate update,
                                 AOSMetalFrameUpdate expanded, void *context);
void aos_metal_frames_destroy(AOSMetalFrames *frames);
typedef struct {
    uint64_t published, presented, published_1s, presented_1s;
    uint64_t metal_snapshots, cpu_snapshots, fifo_presented, fifo_waits;
    uint64_t direct_panel_regions, direct_panel_bytes;
    uint64_t direct_panel_batches, direct_panel_batch_bytes;
    uint64_t framebuffer_active_bytes, framebuffer_trims, framebuffer_expansions;
    unsigned fifo_depth, fifo_peak;
    double p95_ms, longest_ms;
    uint64_t gpu_failures;
    unsigned gpu_samples_1s, gpu_p95_us, gpu_max_us;
} AOSFrameStats;
AOSFrameStats aos_metal_frame_stats(AOSMetalFrames *frames);
bool aos_metal_frame_available(AOSMetalFrames *frames, uint64_t after);
bool aos_metal_copy_pixels(AOSMetalFrames *frames, void *destination, size_t capacity);
bool aos_metal_copy_rgb(AOSMetalFrames *frames, void *destination, size_t capacity);
int aos_metal_frame_acquire(AOSMetalFrames *frames, uint64_t after, uint64_t *sequence);
// 送出前以同一把鎖確認最新畫格與呈現方式。回傳目前持有的槽，負值表示未持有。
int aos_metal_frame_prepare(AOSMetalFrames *frames, int held, uint64_t *sequence, bool *fifo);
void aos_metal_frame_release(AOSMetalFrames *frames, int slot);
// 指令完成後取代一般釋放。失敗及沒有硬體時間的指令不列入耗時分位數。
void aos_metal_frame_completed(AOSMetalFrames *frames, int slot, bool success, double start, double end);
void aos_metal_frame_submit_fifo(AOSMetalFrames *frames, int slot, uint64_t attempt);
void aos_metal_frame_presented(AOSMetalFrames *frames, int slot, uint64_t sequence,
                              uint64_t attempt, bool fifo, double time);
int aos_metal_run(const char *home, const char *modules, const char *engine, const char *root,
                 const char *profile, int control, int wire, int log, AOSMetalFrames *frames,
                 void *context, AOSMetalFrameCreate create, AOSMetalFrameRelease release,
                 void *surface_context, AOSGuestSurfaceOpen surface_open, void *wallpaper_mailbox);

#endif
