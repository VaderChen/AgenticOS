#pragma once
#include "protocol.h"
#include <stdbool.h>
#include <stddef.h>
/* 啟動選定順序中的工作程序，回覆由桌面事件迴圈接收。所有時間使用單調時鐘。 */
bool graphics_start(unsigned source_w, unsigned source_h, unsigned panel_w,
                    unsigned panel_h, uint64_t now_ms);
/* 使用 sysfs 格式的 PCI 位址。空值略過該候選。 */
void graphics_gpu_preference(const char *selected, const char *display);
void graphics_restart(uint64_t now_ms);
bool graphics_gpu_fallback(void);
enum GraphicsRetry { GFX_RETRY_UNAVAILABLE, GFX_RETRY_STARTED, GFX_RETRY_STARTING, GFX_RETRY_ACTIVE };
enum GraphicsRetry graphics_retry(uint64_t now_ms);
bool graphics_can_retry(void);
bool graphics_retry_failed(void);
bool graphics_starting(void);
int graphics_event_fd(void);
/* 熄屏或正在關機時仍處理既有連線，只暫緩啟動新的工作程序。 */
unsigned graphics_event_wait(uint64_t now_ms, unsigned idle_ms, bool active);
/* 若繪圖狀態已改變，通知桌面重畫。 */
bool graphics_event_poll(uint64_t now_ms, short events, bool active);
const char *graphics_device(void);
enum GraphicsState { GFX_STATE_SOFTWARE, GFX_STATE_STARTING, GFX_STATE_RETRY, GFX_STATE_VULKAN };
enum GraphicsState graphics_state(void);
enum GraphicsDeviceKind graphics_device_kind(void);
bool graphics_supports_tiles(void);
struct DmaFrame;
struct VideoFrame;
struct VideoMemory;
bool graphics_supports_dma(void);
bool graphics_supports_dma_panel(void);
bool graphics_supports_ui_panel(void);
bool graphics_supports_ui_panel_batch(void);
bool graphics_supports_video(void);
bool graphics_supports_video_effects(void);
bool graphics_supports_wallpaper_upload(void);
bool graphics_supports_theme_share(void);
bool graphics_supports_wallpaper_share(void);
bool graphics_share_theme(unsigned w,unsigned h,unsigned style,unsigned phase,unsigned ground,unsigned horizon,unsigned light);
bool graphics_share_wallpaper(unsigned w,unsigned h,unsigned ticket);
bool graphics_upload_wallpaper(const uint32_t *pixels,unsigned w,unsigned h,unsigned first,unsigned length);
bool graphics_set_video_effects(const struct GraphicsVideoEffect *,unsigned,const uint32_t *,unsigned,unsigned);
bool graphics_import_video(const struct VideoFrame *,int fd);
int graphics_allocate_video(struct VideoMemory *);
bool graphics_supports_scanout(void);
int graphics_scanout_allocate(unsigned slot,unsigned width,unsigned height,struct GraphicsScanout *);
void graphics_scanout_release(void);
uint64_t graphics_dma_generation(void);
bool graphics_import_dma(const struct DmaFrame *,int fd);
bool graphics_dma_active(void);
void graphics_release_dma(void);
bool graphics_supports_packed_output(void);
bool graphics_supports_color_filters(void);
bool graphics_supports_warmth(void);
bool graphics_supports_voice_ribbon(void);
bool graphics_supports_theme_effects(void);
struct Region;
const uint32_t *graphics_theme_wallpaper(unsigned w,unsigned h,unsigned style,unsigned phase,unsigned ground,
                                         unsigned horizon,unsigned light);
const uint32_t *graphics_theme_backdrop(const uint32_t *samples,unsigned cols,unsigned rows,
                                        unsigned tint,uint8_t opacity);
/* 呼叫端在下次提交或釋放轉移記憶體前讀取傳回的像素。 */
const uint32_t *graphics_theme_glass(const uint32_t *samples,unsigned cols,unsigned rows,
                                    struct Region area,unsigned tint,uint8_t opacity,bool refract);
const uint32_t *graphics_theme_shadow(unsigned radius);
struct GraphicsTransfer { uint64_t requests, input_bytes, output_bytes; };
struct GraphicsTransfer graphics_transfer_totals(void);
struct LayerRow;
/* rows 可傳入本幀變更比對所得的圖層資訊，未建立時傳入 NULL。
   已公告支援且 FrameSpec 指定 2 或 3 位元組時，2D 合成結果須以位元組讀取。
   此規則也適用於含輪廓與批次合成。壓縮光球一律傳回 32 位元樣本。 */
const uint32_t *graphics_frame(const struct FrameSpec *frame,
                               const uint32_t *src, const uint32_t *layer,
                               const struct LayerRow *rows, bool compact_orb);
/* 輸入與輸出使用同一面板格式，支援低 24 位元為 RGB888 或 BGR888 的 32 位元像素。
   輸入的高 8 位元不參與取色。列距以位元組計，輸出指標有效至下次提交。 */
const uint32_t *graphics_scale_panel(const void *source, size_t stride, unsigned pixel_bytes, unsigned sw, unsigned sh,
                                     unsigned dw, unsigned dh, struct PixelFormat format);
/* 回呼直接填寫共享輸入。容量不足時傳回零，由桌面沿用面板補畫。 */
typedef unsigned (*GraphicsEdgeWriter)(const struct FrameSpec *, struct GraphicsEdgePatch *, unsigned);
bool graphics_scanout_tile(unsigned slot,const struct FrameSpec *frame,const uint32_t *source,
                           const uint32_t *layer,const struct LayerRow *rows,GraphicsEdgeWriter edges);
struct Region;
bool graphics_scanout_batch(unsigned slot,const struct FrameSpec *,const struct Region *areas,unsigned count,
                            const uint32_t *source,const uint32_t *layer,const struct LayerRow *,GraphicsEdgeWriter);
bool graphics_scanout_patches(unsigned slot,const struct FrameSpec *,const struct Region *areas,unsigned count,
                              const uint32_t *source,const uint32_t *layer,const struct LayerRow *,GraphicsEdgeWriter,
                              bool reuse_previous);
const uint32_t *graphics_frame_dma(const struct FrameSpec *,const uint32_t *,GraphicsEdgeWriter,bool *);
bool graphics_frame_dma_panel(const struct FrameSpec *,const uint32_t *,bool unchanged);
bool graphics_frame_ui_panel_batch(const struct FrameSpec *, const struct Region *, unsigned,
                                   const uint32_t *, const uint32_t *, const struct LayerRow *);
bool graphics_frame_ui_panel(const struct FrameSpec *,const uint32_t *,const uint32_t *,const struct LayerRow *);
const uint32_t *graphics_frame_edges(const struct FrameSpec *, const uint32_t *src,
                                     const uint32_t *layer, const struct LayerRow *,
                                     GraphicsEdgeWriter, bool *applied);
/* 傳回本批完成的區域數，將這些區域移到陣列開頭。回傳零時保留原順序。
   呼叫端必須在下次繪圖提交前使用 pixels 中的像素。
   edges 可為 NULL。applied 記錄完成區域是否已合成反鋸齒輪廓。 */
unsigned graphics_frame_batch(const struct FrameSpec *, struct Region *areas, unsigned count,
                              const uint32_t *src, const uint32_t *layer,
                              const struct LayerRow *rows, const uint32_t *pixels[],
                              GraphicsEdgeWriter edges, bool applied[]);
const uint32_t *graphics_scene(unsigned w, unsigned h,
                               const struct Vertex *verts, unsigned count);
/* 在主執行緒消費完 graphics_frame / graphics_scene 回傳的畫素後呼叫。 */
void graphics_idle(uint64_t now_ms);
void graphics_release_transfer(void);
void graphics_stop(void);
