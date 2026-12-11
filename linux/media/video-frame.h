#pragma once
#include <stdint.h>

/* NV12 的兩個平面共用一個 DMA-BUF。色度是交錯的 Cb、Cr。 */
struct VideoFrame {
  uint64_t modifier;
  uint32_t width, height, y_stride, uv_stride, y_offset, uv_offset;
  uint32_t render_minor, color;
};
_Static_assert(sizeof(struct VideoFrame) == 40, "NV12 frame ABI");

enum { VIDEO_FULL_RANGE = 1, VIDEO_BT709 = 2, VIDEO_BT2020 = 4 };
enum { VIDEO_FRAME_ACK = 0xa1, VIDEO_MAX_WIDTH = 1920, VIDEO_MAX_HEIGHT = 1080 };
#define VIDEO_SHARED_CUDA UINT64_MAX
struct VideoMemory { uint64_t bytes; uint32_t status, reserved; };
#define VIDEO_CUDA_CAPACITY ((uint32_t)((VIDEO_MAX_WIDTH+255)&~255u)*VIDEO_MAX_HEIGHT*3u/2u)

static inline int video_frame_valid(const struct VideoFrame *frame) {
  return frame->width && frame->height && !(frame->width & 1) && !(frame->height & 1) &&
         frame->width <= VIDEO_MAX_WIDTH && frame->height <= VIDEO_MAX_HEIGHT &&
         frame->y_stride >= frame->width && frame->uv_stride >= frame->width &&
         frame->y_stride <= 32768 && frame->uv_stride <= 32768 &&
         frame->y_offset < 64u*1024*1024 && frame->uv_offset < 64u*1024*1024 &&
         frame->modifier != 0x00ffffffffffffffULL && frame->render_minor >= 128 &&
         frame->render_minor < 256 && frame->color < 8 &&
         (frame->color & (VIDEO_BT709 | VIDEO_BT2020)) != (VIDEO_BT709 | VIDEO_BT2020);
}
