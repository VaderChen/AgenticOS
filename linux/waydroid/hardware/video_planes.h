#pragma once
#include "wire.h"
#include <sys/uio.h>

namespace aos_video {
struct Plane {
    uint8_t *base;
    size_t stride, rows;
};

// writev 可能在一列中途返回。只前移已送出的位元組，避免重送或漏送。
inline bool sendRows(int fd, iovec *rows, int count) {
    while (count) {
        pollfd wait = {fd, POLLOUT, 0};
        int ready = poll(&wait, 1, 4000);
        if (ready < 0 && errno == EINTR)
            continue;
        if (ready <= 0 || !(wait.revents & POLLOUT))
            return false;
        ssize_t n = writev(fd, rows, count);
        if (n < 0 && (errno == EINTR || errno == EAGAIN))
            continue;
        if (n <= 0)
            return false;
        size_t sent = size_t(n);
        while (count && sent >= rows->iov_len) {
            sent -= rows->iov_len;
            ++rows;
            --count;
        }
        if (sent) {
            rows->iov_base = static_cast<uint8_t *>(rows->iov_base) + sent;
            rows->iov_len -= sent;
        }
    }
    return true;
}

// 保留 VIDEO_V1 的連續 NV12 格式，只傳送每列有效像素。呼叫端持有唯讀鎖。
inline bool sendFrame(int fd, VideoReply reply, const Plane (&planes)[2]) {
    const size_t w = reply.width, h = reply.height;
    if (!w || !h || ((w | h) & 1) || w > 4096 || h > 4096 || w * h > MAX_PIXELS)
        return false;
    for (unsigned p = 0; p < 2; ++p) {
        const auto &plane = planes[p];
        if (!plane.base || plane.stride < w || plane.rows < (h >> p) ||
            plane.stride > SIZE_MAX / (h >> p))
            return false;
    }
    constexpr int batch = 256;
    iovec rows[batch];
    rows[0] = {&reply, sizeof reply};
    int count = 1;
    for (unsigned p = 0; p < 2; ++p) {
        const auto &plane = planes[p];
        const size_t height = h >> p;
        const size_t step = plane.stride == w ? height : 1;
        for (size_t y = 0; y < height; y += step) {
            rows[count++] = {plane.base + plane.stride * y, w * step};
            if (count == batch) {
                if (!sendRows(fd, rows, count))
                    return false;
                count = 0;
            }
        }
    }
    return sendRows(fd, rows, count);
}
} // namespace aos_video
