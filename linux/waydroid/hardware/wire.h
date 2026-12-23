#pragma once
#include <stdint.h>
#include <unistd.h>
#include <poll.h>
#include <errno.h>
#include <stddef.h>

// 兩端都是小端序。每個通道僅允許一個使用者，沒有跨程序的指標。
static inline int transfer(int fd, void *p, size_t n, int sending) {
    unsigned char *bytes = (unsigned char *)p;
    while (n) {
        struct pollfd wait = {fd, (short)(sending ? POLLOUT : POLLIN), 0};
        int ok = poll(&wait, 1, 4000);
        if (ok < 0 && errno == EINTR)
            continue;
        if (ok <= 0 || !(wait.revents & wait.events))
            return 0;
        ssize_t done = sending ? write(fd, bytes, n) : read(fd, bytes, n);
        if (done < 0 && (errno == EINTR || errno == EAGAIN))
            continue;
        if (done <= 0)
            return 0;
        n -= done;
        bytes += done;
    }
    return 1;
}
static inline int recvAll(int fd, void *p, size_t n) { return transfer(fd, p, n, 0); }
static inline int sendAll(int fd, const void *p, size_t n) { return transfer(fd, (void *)p, n, 1); }
enum {
    VIDEO_V1 = 0x31545641,
    VIDEO_OPEN,
    VIDEO_DATA,
    VIDEO_FLUSH,
    VIDEO_CLOSE,
    MAX_PACKET = 8 * 1024 * 1024,
    MAX_PIXELS = 4096 * 2160
};
typedef struct {
    uint32_t magic, op, hevc, length;
} VideoRequest;
typedef struct {
    uint32_t magic, status, width, height;
} VideoReply;
