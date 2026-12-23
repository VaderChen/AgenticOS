// 模擬 Metal 與非阻塞 virtio 端點，檢查合併與分段時不會吞掉下一條指令。
#include "../../../../linux/waydroid/hardware/command_stream.h"
#include "../../../../linux/waydroid/hardware/client_indices.h"
#include <cassert>
#include <cstdio>
#include <fcntl.h>
#include <sys/socket.h>
#include <thread>
#include <vector>

int main() {
    aos_gl::ClientIndices indices;
    uint16_t quads[] = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
    indices.set(11, quads, sizeof quads);
    assert(indices.vertices(11, 0, 6, 2) == 4);
    assert(indices.vertices(11, 12, 6, 2) == 8);
    assert(indices.vertices(11, 2, 12, 2) < 0);
    assert(indices.vertices(11, 1, 1, 2) < 0);
    assert(indices.vertices(11, SIZE_MAX, 2, 2) < 0);
    uint16_t next = 22;
    indices.update(11, 0, &next, 2);
    indices.update(11, SIZE_MAX, &next, 2);
    assert(indices.vertices(11, 0, 6, 2) == 23);
    indices.set(12, nullptr, 8);
    indices.update(12, 1, &next, 2);
    assert(indices.vertices(12, 0, 8, 1) == 23);
    indices.forget(11);
    assert(indices.vertices(11, 0, 6, 2) < 0);
    uint32_t index = UINT32_MAX;
    assert(aos_gl::vertexCount(&index, 1, 4) < 0);
    assert(aos_gl::vertexCount(nullptr, 1, 2) < 0);
    assert(aos_gl::vertexCount(quads, 1, 3) < 0);
    puts("混合頂點與索引、偏移、覆寫、刪除及邊界檢查通過");
    int pair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    int host = pair[0], guest = pair[1];
    assert(fcntl(guest, F_SETFL, O_NONBLOCK) == 0);
    aos_gl::CommandStream queue;
    uint32_t req[] = {4, 48, 0, 4, 98};
    assert(aos_gl::sendReady(guest, req, sizeof req));
    for (uint32_t expected : {48u, 0u, 98u}) {
        uint32_t size = 0, payload = 0;
        assert(queue.next(host) > 0 && queue.take(host, &size, sizeof size));
        assert(size == (expected ? 4u : 0u));
        assert(queue.take(host, size ? &payload : nullptr, size) && payload == expected);
    }

    std::vector<uint8_t> texture(1024 * 1024 + 17), pixels(texture.size());
    for (size_t i = 0; i < texture.size(); ++i)
        texture[i] = uint8_t(i * 23);
    uint32_t length = uint32_t(texture.size()), received = 0;
    assert(aos_gl::sendReady(guest, &length, 1) && queue.next(host) == 1);
    std::thread writer([&] {
        assert(aos_gl::sendReady(guest, reinterpret_cast<uint8_t *>(&length)+1, 3));
        assert(aos_gl::sendReady(guest, texture.data(), texture.size()));
        assert(aos_gl::sendReady(guest, &length, 2));
        assert(shutdown(guest, SHUT_WR) == 0);
        std::vector<uint8_t> reply(texture.size());
        assert(aos_gl::recvReady(guest, reply.data(), reply.size()) && reply == texture);
        assert(!aos_gl::recvReady(guest, reply.data(), 1));
    });
    assert(queue.take(host, &received, 4) && received == length);
    assert(queue.take(host, pixels.data(), length) && pixels == texture);
    assert(queue.next(host) > 0 && !queue.take(host, &received, 4));
    assert(sendAll(host, pixels.data(), length));
    shutdown(host, SHUT_WR);
    writer.join();
    close(host);
    close(guest);
    puts("繪圖命令合併、空內容、跨批紋理、短讀寫與斷線檢查通過");
}
