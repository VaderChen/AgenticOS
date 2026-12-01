#pragma once
#include "protocol.h"
#include <stdbool.h>
#include <stddef.h>
bool graphics_start(unsigned source_w, unsigned source_h, unsigned panel_w,
                    unsigned panel_h);
const char *graphics_device(void);
const uint32_t *graphics_frame(const struct FrameSpec *frame,
                               const uint32_t *src, const uint32_t *layer, bool compact_orb);
const uint32_t *graphics_scene(unsigned w, unsigned h,
                               const struct Vertex *verts, unsigned count);
void graphics_stop(void);
