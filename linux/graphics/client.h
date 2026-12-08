#pragma once
#include "protocol.h"
#include <stdbool.h>
#include <stddef.h>
/* 啟動選定順序中的工作程序，回覆由桌面事件迴圈接收。所有時間使用單調時鐘。 */
bool graphics_start(unsigned source_w, unsigned source_h, unsigned panel_w,
                    unsigned panel_h, uint64_t now_ms);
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
bool graphics_supports_color_filters(void);
bool graphics_supports_warmth(void);
bool graphics_supports_voice_ribbon(void);
struct LayerRow;
/* rows 可傳入本幀變更比對所得的圖層資訊，未建立時傳入 NULL。 */
const uint32_t *graphics_frame(const struct FrameSpec *frame,
                               const uint32_t *src, const uint32_t *layer,
                               const struct LayerRow *rows, bool compact_orb);
/* 回呼直接填寫共享輸入。容量不足時傳回零，由桌面沿用面板補畫。 */
typedef unsigned (*GraphicsEdgeWriter)(const struct FrameSpec *, struct GraphicsEdgePatch *, unsigned);
const uint32_t *graphics_frame_edges(const struct FrameSpec *, const uint32_t *src,
                                     const uint32_t *layer, const struct LayerRow *,
                                     GraphicsEdgeWriter, bool *applied);
struct Region;
/* 傳回本批完成的區域數，將這些區域移到陣列開頭。回傳零時保留原順序。
   呼叫端必須在下次繪圖提交前使用 pixels 中的像素。 */
unsigned graphics_frame_batch(const struct FrameSpec *, struct Region *areas, unsigned count,
                              const uint32_t *src, const uint32_t *layer,
                              const struct LayerRow *rows, const uint32_t *pixels[]);
const uint32_t *graphics_scene(unsigned w, unsigned h,
                               const struct Vertex *verts, unsigned count);
/* 在主執行緒消費完 graphics_frame / graphics_scene 回傳的畫素後呼叫。 */
void graphics_idle(uint64_t now_ms);
void graphics_release_transfer(void);
void graphics_stop(void);
