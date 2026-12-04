#pragma once
#include "protocol.h"
#include <stdbool.h>
#include <stddef.h>
/* 啟動選定順序中的工作程序，回覆由桌面事件迴圈接收。所有時間使用單調時鐘。 */
bool graphics_start(unsigned source_w, unsigned source_h, unsigned panel_w,
                    unsigned panel_h, uint64_t now_ms);
int graphics_start_fd(void);
unsigned graphics_start_wait(uint64_t now_ms, unsigned idle_ms);
/* 只有成功就緒或所有候選均失敗時傳回 true。 */
bool graphics_start_poll(uint64_t now_ms, short events);
const char *graphics_device(void);
bool graphics_supports_tiles(void);
const uint32_t *graphics_frame(const struct FrameSpec *frame,
                               const uint32_t *src, const uint32_t *layer, bool compact_orb);
struct Region;
/* 傳回本批完成的區域數，將這些區域移到陣列開頭。回傳零時保留原順序。
   呼叫端必須在下次繪圖提交前使用 pixels 中的像素。 */
unsigned graphics_frame_batch(const struct FrameSpec *, struct Region *areas, unsigned count,
                              const uint32_t *src, const uint32_t *layer,
                              const uint32_t *pixels[]);
const uint32_t *graphics_scene(unsigned w, unsigned h,
                               const struct Vertex *verts, unsigned count);
/* 在主執行緒消費完 graphics_frame / graphics_scene 回傳的畫素後呼叫。 */
void graphics_idle(uint64_t now_ms);
void graphics_release_transfer(void);
void graphics_stop(void);
