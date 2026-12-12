/* Linux ARM64 實際連線，測試排隊、通知、憑證、複製與重新綁定。 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stddef.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define CHECK(test) do { if (!(test)) return __LINE__; } while (0)

static int ready(int fd) {
    struct pollfd p = {fd, POLLIN | POLLOUT, 0};
    return poll(&p, 1, 0) < 0 ? -1 : p.revents;
}

static int transfer(int abstract) {
    struct sockaddr_un addr = {.sun_family = AF_UNIX, .sun_path = "/tmp/test.sock"};
    socklen_t length = offsetof(struct sockaddr_un, sun_path) + strlen(addr.sun_path) + 1;
    if (abstract) addr.sun_path[0] = addr.sun_path[4] = 0;
    int server = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0);
    CHECK(server >= 0 && !bind(server, (void *)&addr, length));
    int copy = dup(server);
    CHECK(copy >= 0 && !close(server) && !listen(copy, 1));
    CHECK(!ready(copy));
    CHECK(accept(copy, NULL, NULL) == -1 && errno == EAGAIN);
    struct stat st;
    if (!abstract) CHECK(!lstat(addr.sun_path, &st) && S_ISSOCK(st.st_mode));
    int clients[3];
    for (int i = 0; i < 3; i++) {
        clients[i] = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0);
        CHECK(clients[i] >= 0);
        int rc = connect(clients[i], (void *)&addr, length);
        CHECK(i == 2 ? rc == -1 && errno == EAGAIN : rc == 0);
    }
    for (int i = 0; i < 3; i++) {
        CHECK(ready(copy) == POLLIN);
        int peer = accept4(copy, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
        CHECK(peer >= 0 && (fcntl(peer, F_GETFD) & FD_CLOEXEC));
        if (!i) CHECK(!connect(clients[2], (void *)&addr, length));
        struct ucred cred;
        socklen_t size = sizeof cred;
        CHECK(!getsockopt(peer, SOL_SOCKET, SO_PEERCRED, &cred, &size));
        CHECK(cred.pid == getpid() && cred.uid == getuid() && cred.gid == getgid());
        int result = -1;
        CHECK(write(clients[i], &i, sizeof i) == sizeof i);
        CHECK(read(peer, &result, sizeof result) == sizeof result && result == i);
        CHECK(write(peer, "ok", 2) == 2);
        char buf[2];
        CHECK(read(clients[i], buf, 2) == 2 && !memcmp(buf, "ok", 2));
        CHECK(!close(clients[i]) && read(peer, buf, 2) == 0 && !close(peer));
    }
    CHECK(!ready(copy) && !close(copy));
    if (!abstract) CHECK(!unlink(addr.sun_path));
    server = socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(server >= 0 && !bind(server, (void *)&addr, length) && !close(server));
    if (!abstract) CHECK(!unlink(addr.sun_path));
    return 0;
}

int main(void) {
    int rc = transfer(0);
    if (!rc) rc = transfer(1);
    if (rc) return rc;
    unsigned char bytes[32];
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    CHECK(fd >= 0 && read(fd, bytes, sizeof bytes) == sizeof bytes && !close(fd));
    const char proof[] = "AOS_ARM64_STREAM_PASS\n";
    CHECK(write(2, proof, sizeof proof - 1) == sizeof proof - 1);
    return 0;
}
