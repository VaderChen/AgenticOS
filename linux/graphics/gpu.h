#pragma once
#include "protocol.h"
#include <stdbool.h>
#include <stddef.h>
struct Gpu;
struct Region;
struct BatchLayout;
struct Gpu *gpu_open(bool allow_software);
const char *gpu_name(struct Gpu *);
enum GraphicsDeviceKind gpu_device_kind(const struct Gpu *);
bool gpu_compose(struct Gpu *, const struct FrameSpec *, const uint32_t *pixels,
                 uint32_t *out);
bool gpu_compose_tile(struct Gpu *, const struct FrameSpec *, const struct Region *,
                      const uint32_t *pixels, uint32_t *out);
bool gpu_compose_edges(struct Gpu *, const struct FrameSpec *, const struct Region *,
                       const uint32_t *pixels, uint32_t *out, unsigned edge_count);
uint32_t gpu_compose_batch(struct Gpu *, const struct FrameSpec *, const struct Region *,
                           unsigned count, const struct BatchLayout *,
                           const uint8_t *input, uint8_t *output);
bool gpu_orb_raster(struct Gpu *, const struct FrameSpec *, uint32_t *out);
bool gpu_scene(struct Gpu *, uint32_t w, uint32_t h, const struct Vertex *,
               unsigned count, uint32_t *out);
void gpu_close(struct Gpu *);
/* 回傳 true 時，背景編譯仍在進行，稍後再次回收。 */
bool gpu_idle(struct Gpu *);
