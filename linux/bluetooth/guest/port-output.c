/* 主機關閉 virtio 埠後，阻塞式 write 會等到下次連線。讓本次會話能收到 EOF。 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

int main(void) {
    unsigned char buffer[8192];
    size_t offset = 0, length = 0;
    int port = STDOUT_FILENO;
    int flags = fcntl(port, F_GETFL);
    if (flags < 0 || fcntl(port, F_SETFL, flags | O_NONBLOCK) < 0) return 1;

    for (;;) {
        struct pollfd fds[] = {
            {.fd = length ? -1 : STDIN_FILENO, .events = POLLIN},
            {.fd = port, .events = length ? POLLOUT : 0},
        };
        if (poll(fds, 2, -1) < 0) {
            if (errno == EINTR) continue;
            return 1;
        }
        if (fds[1].revents & (POLLHUP | POLLERR | POLLNVAL)) {
            port = -1;
            length = 0;
        }
        if (fds[0].revents) {
            ssize_t n = read(STDIN_FILENO, buffer, sizeof buffer);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return n != 0;
            /* 讀完 Rust 服務剩下的輸出，讓它能正常取消待處理的配對。 */
            if (port < 0) continue;
            offset = 0;
            length = (size_t)n;
        }
        if (port >= 0 && length && (fds[1].revents & POLLOUT)) {
            ssize_t n = write(port, buffer + offset, length);
            if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
            if (n <= 0) return 1;
            offset += (size_t)n;
            length -= (size_t)n;
        }
    }
}
