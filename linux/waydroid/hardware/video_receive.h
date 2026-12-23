#pragma once
#include "wire.h"
#include <algorithm>
#include <cstring>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace aos_video {
struct OutputPlane {
    uint8_t *data;
    int32_t stride, step;
    bool valid(size_t columns) const {
        return data && stride > 0 && step > 0 && (columns - 1) * size_t(step) < size_t(stride);
    }
};

// 僅用於 O_NONBLOCK 影音通道。已有資料時直接讀取，避免每個 virtio 區塊先做一次 poll。
inline bool readAvailable(int fd, uint8_t *dst, size_t remaining) {
    while (remaining) {
        ssize_t n = read(fd, dst, remaining);
        if (n > 0) {
            remaining -= size_t(n);
            dst += n;
        } else if (n == 0) {
            return false;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            pollfd wait{fd, POLLIN, 0};
            int ready;
            do { ready = poll(&wait, 1, 4000); } while (ready < 0 && errno == EINTR);
            if (ready <= 0 || !(wait.revents & POLLIN)) return false;
        } else if (errno != EINTR) {
            return false;
        }
    }
    return true;
}

// 連續的亮度平面直接放進 Codec2。其餘列以固定容量分批解交錯，保留列尾填充。
struct FrameReader {
    uint8_t scratch[64 * 1024];

    bool receive(int fd, size_t w, size_t h, OutputPlane y, OutputPlane u, OutputPlane v) {
        if (!w || !h || ((w | h) & 1) || w > 4096 || h > 4096 || w * h > MAX_PIXELS ||
            y.step != 1 || !y.valid(w) || !u.valid(w / 2) || !v.valid(w / 2))
            return false;
        const size_t batch = sizeof scratch / w;
        if (size_t(y.stride) == w) {
            if (!readAvailable(fd, y.data, w * h)) return false;
        } else {
            for (size_t row = 0; row < h; row += batch) {
                size_t rows = std::min(batch, h - row);
                if (!readAvailable(fd, scratch, w * rows)) return false;
                for (size_t i = 0; i < rows; ++i)
                    memcpy(y.data + (row + i) * y.stride, scratch + i * w, w);
            }
        }
        for (size_t row = 0; row < h / 2; row += batch) {
            size_t rows = std::min(batch, h / 2 - row);
            if (!readAvailable(fd, scratch, w * rows)) return false;
            for (size_t i = 0; i < rows; ++i) {
                auto a = u.data + (row + i) * u.stride, b = v.data + (row + i) * v.stride;
                const uint8_t *src = scratch + i * w;
                size_t x = 0;
#if defined(__ARM_NEON)
                if (u.step == 1 && v.step == 1) {
                    for (; x + 16 <= w / 2; x += 16) {
                        auto uv = vld2q_u8(src + 2 * x);
                        vst1q_u8(a + x, uv.val[0]);
                        vst1q_u8(b + x, uv.val[1]);
                    }
                }
#endif
                for (; x < w / 2; ++x) {
                    a[x * u.step] = src[2 * x];
                    b[x * v.step] = src[2 * x + 1];
                }
            }
        }
        return true;
    }
};
} // namespace aos_video
