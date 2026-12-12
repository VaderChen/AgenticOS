#pragma once
#include "protocol.h"
#include <stdbool.h>
#include <stddef.h>
struct Gpu;
struct Region;
struct BatchLayout;
struct DmaFrame;
struct VideoFrame;
struct VideoMemory;
struct Gpu *gpu_open(bool allow_software);
struct Gpu *gpu_open_for_pci(bool allow_software, const char *pci);
const char *gpu_name(struct Gpu *);
enum GraphicsDeviceKind gpu_device_kind(const struct Gpu *);
bool gpu_dma_supported(const struct Gpu *);
bool gpu_scanout_supported(const struct Gpu *);
int gpu_scanout_allocate(struct Gpu *, unsigned slot, unsigned width, unsigned height, struct GraphicsScanout *);
void gpu_scanout_release(struct Gpu *);
uint32_t gpu_scanout_tile(struct Gpu *,unsigned slot,const struct FrameSpec *,const struct Region *,
                          const uint32_t *,unsigned edges,bool dma);
uint32_t gpu_scanout_batch(struct Gpu *,unsigned slot,const struct FrameSpec *,const struct Region *,
                           unsigned count,const struct BatchLayout *,const uint8_t *input,bool dma);
uint32_t gpu_scanout_patches(struct Gpu *,unsigned slot,const struct FrameSpec *,const struct Region *,
                             unsigned count,const struct BatchLayout *,const uint8_t *input,bool dma,bool reuse_previous);
uint32_t gpu_import_dma(struct Gpu *, const struct DmaFrame *, int fd);
uint32_t gpu_import_video(struct Gpu *, const struct VideoFrame *, int fd);
int gpu_allocate_video(struct Gpu *,struct VideoMemory *);
bool gpu_video_effects(struct Gpu *,const struct GraphicsVideoEffect *,unsigned,
                       const uint32_t *,unsigned,unsigned);
void gpu_release_dma(struct Gpu *);
uint32_t gpu_compose_dma(struct Gpu *, const struct FrameSpec *, const struct Region *,
                         const uint32_t *, uint32_t *, unsigned edge_count);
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
