#pragma once
#include "protocol.h"
#include <stdbool.h>
#include <stddef.h>
bool graphics_start(unsigned source_w, unsigned source_h, unsigned panel_w,
                    unsigned panel_h);
const char *graphics_device(void);
bool graphics_supports_tiles(void);
const uint32_t *graphics_frame(const struct FrameSpec *frame,
                               const uint32_t *src, const uint32_t *layer, bool compact_orb);
struct DamageRegions;
/* 成功時依區塊順序回傳像素。像素保留至下一次繪圖提交。 */
bool graphics_frame_batch(const struct FrameSpec *, const struct DamageRegions *,
                          const uint32_t *src, const uint32_t *layer,
                          const uint32_t *pixels[]);
const uint32_t *graphics_scene(unsigned w, unsigned h,
                               const struct Vertex *verts, unsigned count);
/* 在主執行緒消費完 graphics_frame / graphics_scene 回傳的畫素後呼叫。 */
void graphics_idle(uint64_t now_ms);
void graphics_release_transfer(void);
void graphics_stop(void);
