#pragma once
#include "wire.h"
#include <algorithm>
#include <cstring>

namespace aos_gl {
// 客體以 16 KiB 為一批送出多個短指令，主機一次取回。未讀部分不能放進
// input，因為傳回畫格時編碼器也會借用 input。大紋理則直接讀入目的地。
class CommandStream {
    uint8_t bytes[16384];
    size_t head = 0, tail = 0;
public:
    // 只有兩條指令之間允許閒置，保留原本的 SO_RCVTIMEO 和頁面回收行為。
    ssize_t next(int fd) {
        if (head < tail)
            return ssize_t(tail - head);
        ssize_t n = read(fd, bytes, sizeof bytes);
        head = 0;
        tail = n > 0 ? size_t(n) : 0;
        return n;
    }
    bool take(int fd, void *dst, size_t size) {
        if (!size)
            return true;
        size_t n = std::min(tail - head, size);
        memcpy(dst, bytes + head, n);
        head += n;
        return n == size || recvAll(fd, static_cast<uint8_t *>(dst) + n, size - n);
    }
};

// 客體僅對以 O_NONBLOCK 開啟的 virtio 埠使用。沒有進展時才進入等待，
// 逾時和斷線沿用原通道規則，阻塞式的音訊和其他通道不受影響。
inline bool transferReady(int fd, void *data, size_t count, bool sending) {
    auto p = static_cast<uint8_t *>(data);
    while (count) {
        ssize_t done = sending ? write(fd, p, count) : read(fd, p, count);
        if (done < 0 && errno == EINTR)
            continue;
        if (done < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            pollfd item{fd, short(sending ? POLLOUT : POLLIN), 0};
            int ready;
            do { ready = poll(&item, 1, 4000); } while (ready < 0 && errno == EINTR);
            if (ready <= 0 || !(item.revents & item.events))
                return false;
            continue;
        }
        if (done <= 0)
            return false;
        p += done;
        count -= size_t(done);
    }
    return true;
}
inline bool sendReady(int fd, const void *data, size_t count) {
    return transferReady(fd, const_cast<void *>(data), count, true);
}
inline bool recvReady(int fd, void *data, size_t count) {
    return transferReady(fd, data, count, false);
}
} // namespace aos_gl
