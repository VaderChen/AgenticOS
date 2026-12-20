/* 在 ARM64 客體內驗證描述符交付、跨程序共用頁面與截斷處理。 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)

static int transfer(int channel, int *fds, int count, int flags, int sending) {
    char byte = 'X';
    struct iovec io = {&byte, 1};
    unsigned char area[CMSG_SPACE(3 * sizeof(int))] __attribute__((aligned(8))) = {0};
    struct msghdr msg = {.msg_iov = &io, .msg_iovlen = 1, .msg_control = area,
                         .msg_controllen = CMSG_SPACE(count * sizeof(int))};
    struct cmsghdr *header = CMSG_FIRSTHDR(&msg);
    if (sending) {
        header->cmsg_len = CMSG_LEN(count * sizeof(int));
        header->cmsg_level = SOL_SOCKET;
        header->cmsg_type = SCM_RIGHTS;
        memcpy(CMSG_DATA(header), fds, count * sizeof(int));
        return sendmsg(channel, &msg, flags);
    }
    if (recvmsg(channel, &msg, flags) != 1 || byte != 'X') return -1;
    if (!count) return (msg.msg_flags & MSG_CTRUNC) ? 0 : -1;
    if (header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS ||
        header->cmsg_len != CMSG_LEN(count * sizeof(int))) return -1;
    memcpy(fds, CMSG_DATA(header), count * sizeof(int));
    return count;
}

/* 同一檔案的不同偏移共用頁面，關閉描述符後仍可存取。 */
static int check_offset(void) {
    const char *path = "/dev/shm/offset";
    int fd = open(path, O_CREAT | O_EXCL | O_RDWR, 0600);
    int ro = open(path, O_RDONLY);
    CHECK(fd >= 0 && ro >= 0 && !unlink(path) && !ftruncate(fd, 8192));
    volatile uint8_t *all = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(all != MAP_FAILED);
    CHECK(mmap(NULL, 4096, PROT_WRITE, MAP_SHARED, ro, 4096) == MAP_FAILED && errno == EACCES);
    volatile uint8_t *tail = mmap(NULL, 4096, PROT_READ, MAP_SHARED, ro, 4096);
    CHECK(tail != MAP_FAILED && !close(ro));
    all[4096] = 71;
    all[8191] = 93;
    CHECK(tail[0] == 71 && tail[4095] == 93);
    CHECK(!munmap((void *)all, 8192));
    CHECK(ftruncate(fd, 4096) < 0 && errno == EBUSY);
    CHECK(!close(fd) && tail[0] == 71 && tail[4095] == 93);
    CHECK(!munmap((void *)tail, 4096));
    return 0;
}

static int check_pair(int type) {
    int pair[2], back[2];
    CHECK(!socketpair(AF_UNIX, type, 0, pair));
    CHECK(!socketpair(AF_UNIX, SOCK_SEQPACKET, 0, back));
    const char *path = "/dev/shm/rights";
    int rw = open(path, O_CREAT | O_EXCL | O_RDWR, 0600);
    int ro = open(path, O_RDONLY);
    CHECK(rw >= 0 && ro >= 0 && !unlink(path) && !ftruncate(rw, 4));
    int *value = mmap(NULL, 4, PROT_READ | PROT_WRITE, MAP_SHARED, rw, 0);
    CHECK(value != MAP_FAILED);
    *value = 42;
    int fds[] = {ro, back[1], rw};
    CHECK(transfer(pair[0], fds, 3, 0, 1) == 1);
    CHECK(!close(ro) && !close(back[1]));
    int pid = fork();
    CHECK(pid >= 0);
    if (!pid) {
        CHECK(!close(pair[0]) && !munmap(value, 4) && !close(rw));
        CHECK(transfer(pair[1], fds, 3, MSG_PEEK, 0) == 3);
        for (int i = 0; i < 3; ++i) CHECK(!close(fds[i]));
        CHECK(transfer(pair[1], fds, 3, MSG_CMSG_CLOEXEC, 0) == 3);
        for (int i = 0; i < 3; ++i) CHECK(fcntl(fds[i], F_GETFD) == FD_CLOEXEC);
        int *readable = mmap(NULL, 4, PROT_READ, MAP_SHARED, fds[0], 0);
        CHECK(readable != MAP_FAILED && *readable == 42);
        CHECK(mprotect(readable, 4, PROT_WRITE) < 0 && errno == EACCES);
        int *writable = mmap(NULL, 4, PROT_READ | PROT_WRITE, MAP_SHARED, fds[2], 0);
        CHECK(writable != MAP_FAILED);
        *writable = 77;
        CHECK(*(volatile int *)readable == 77);
        CHECK(write(fds[1], "Y", 1) == 1);
        _exit(0);
    }
    int status;
    CHECK(waitpid(pid, &status, 0) == pid && !status);
    char byte;
    CHECK(read(back[0], &byte, 1) == 1 && byte == 'Y' && *(volatile int *)value == 77);
    CHECK(transfer(pair[0], &rw, 1, 0, 1) == 1 && !transfer(pair[1], &rw, 0, 0, 0));
    CHECK(transfer(pair[0], &pair[1], 1, 0, 1) < 0 && errno == ELOOP);
    CHECK(ftruncate(rw, 0) < 0 && errno == EBUSY);
    CHECK(!munmap(value, 4) && !ftruncate(rw, 0));
    CHECK(!close(pair[0]) && !close(pair[1]) && !close(rw) && !close(back[0]));
    return 0;
}

int main(void) {
    CHECK(!mkdir("/dev/shm", 0700) || errno == EEXIST);
    int code = check_offset();
    if (!code) code = check_pair(SOCK_SEQPACKET);
    if (!code) code = check_pair(SOCK_STREAM);
    if (code) return code;
    int pid = fork();
    CHECK(pid >= 0);
    if (!pid) {
        struct rlimit limit = {1, 1}, old;
        CHECK(!prlimit(0, RLIMIT_DATA, &limit, &old));
        CHECK(old.rlim_max > 1 && prlimit(0, RLIMIT_DATA, &old, NULL) < 0 && errno == EPERM);
        CHECK(mmap(NULL, 4096, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) == MAP_FAILED && errno == ENOMEM);
        void *shared = mmap(NULL, 4096, 3, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        CHECK(shared != MAP_FAILED);
        void *reserved = mmap(NULL, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        CHECK(reserved != MAP_FAILED && mprotect(reserved, 4096, 3) < 0 && errno == ENOMEM);
        _exit(0);
    }
    int status;
    CHECK(waitpid(pid, &status, 0) == pid && !status);
    const char proof[] = "AOS_ARM64_RIGHTS_PASS\n";
    CHECK(write(2, proof, sizeof proof - 1) == sizeof proof - 1);
    return 0;
}
