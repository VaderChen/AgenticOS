#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static void check(int ok, const char *name) {
    if (!ok) {
        fprintf(stderr, "EVENTFD_FAIL %s errno=%d\n", name, errno);
        _exit(1);
    }
}

static int64_t now_ms(void) {
    struct timespec ts;
    check(clock_gettime(CLOCK_MONOTONIC, &ts) == 0, "clock");
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void pause_ms(int ms) {
    struct timespec ts = {.tv_nsec = ms * 1000000L};
    check(nanosleep(&ts, NULL) == 0, "sleep");
}

static void joined(pid_t pid) {
    int status;
    check(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status), "waitpid");
}

static void counter(void) {
    check(eventfd(0, 8) == -1 && errno == EINVAL, "invalid flags");
    int fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    check(fd >= 0, "create");
    int alias = dup(fd);
    check(alias >= 0 && fcntl(fd, F_GETFD) == FD_CLOEXEC && fcntl(alias, F_GETFD) == 0, "dup");
    check(fcntl(alias, F_GETFL) == (O_RDWR | O_NONBLOCK), "status flags");
    check(fcntl(alias, F_SETFL, O_RDWR) == 0 && fcntl(fd, F_GETFL) == O_RDWR, "shared flags");
    check(fcntl(fd, F_SETFL, O_NONBLOCK) == 0, "nonblock");
    uint64_t n = 0;
    check(eventfd_read(fd, &n) == -1 && errno == EAGAIN, "empty");
    check(read(fd, &n, 7) == -1 && errno == EINVAL, "short read");
    check(write(fd, &n, 7) == -1 && errno == EINVAL, "short write");
    check(eventfd_write(fd, UINT64_MAX) == -1 && errno == EINVAL, "reserved value");
    check(eventfd_write(fd, 0) == 0, "zero");
    struct pollfd p = {.fd = alias, .events = POLLIN | POLLOUT};
    check(poll(&p, 1, 0) == 1 && p.revents == POLLOUT, "empty poll");
    for (unsigned i = 0; i < 4096; ++i) check(eventfd_write(alias, 1) == 0, "coalesce");
    check(poll(&p, 1, 0) == 1 && p.revents == (POLLIN | POLLOUT), "both ready");
    p.events = POLLRDNORM | POLLWRNORM;
    check(poll(&p, 1, 0) == 1 && p.revents == p.events, "normal flags");
    p.events = POLLIN | POLLOUT;
    struct iovec split[] = {{&n, 3}, {(char *)&n + 3, 5}};
    check(readv(fd, split, 2) == 8 && n == 4096, "split read");
    check(eventfd_write(fd, UINT64_MAX - 1) == 0, "maximum");
    check(eventfd_write(alias, 1) == -1 && errno == EAGAIN, "full");
    check(poll(&p, 1, 0) == 1 && p.revents == POLLIN, "full poll");
    check(close(fd) == 0 && eventfd_read(alias, &n) == 0 && n == UINT64_MAX - 1, "surviving alias");
    close(alias);
}

static void waits(void) {
    int fd = eventfd(0, 0), s[2];
    check(fd >= 0 && socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0, "mixed descriptors");
    pid_t child = fork();
    check(child >= 0, "fork notifier");
    if (!child) {
        pause_ms(120);
        check(eventfd_write(fd, 7) == 0, "notify");
        pause_ms(90);
        check(write(s[1], "x", 1) == 1, "socket");
        pause_ms(100);
        check(eventfd_write(fd, 9) == 0, "wake reader");
        pause_ms(65);
        check(eventfd_write(fd, 3) == 0, "wake poll");
        _exit(0);
    }
    struct pollfd fds[] = {{.fd = fd, .events = POLLIN}, {.fd = s[0], .events = POLLIN}};
    int64_t start = now_ms();
    check(poll(fds, 2, 2000) == 1 && fds[0].revents == POLLIN && !fds[1].revents, "mixed poll");
    int64_t woke = now_ms() - start;
    uint64_t n;
    check(eventfd_read(fd, &n) == 0 && n == 7, "consume");
    check(poll(fds, 2, 2000) == 1 && !fds[0].revents && fds[1].revents == POLLIN, "mixed socket");
    check(eventfd_read(fd, &n) == 0 && n == 9, "blocking reader");
    start = now_ms();
    check(poll(fds, 1, 1000) == 1 && fds[0].revents == POLLIN && now_ms() - start < 850, "counter-only poll");
    check(eventfd_read(fd, &n) == 0 && n == 3, "consume counter-only wake");
    check(poll(fds, 1, 35) == 0, "empty timeout");
    joined(child);
    close(s[0]); close(s[1]); close(fd);
    fd = eventfd(0, EFD_SEMAPHORE);
    check(fd >= 0 && eventfd_write(fd, UINT64_MAX - 2) == 0, "semaphore");
    child = fork();
    check(child >= 0, "fork consumer");
    if (!child) {
        for (int i = 0; i < 3; ++i) {
            pause_ms(55);
            check(eventfd_read(fd, &n) == 0 && n == 1, "semaphore decrement");
        }
        _exit(0);
    }
    start = now_ms();
    check(eventfd_write(fd, 4) == 0, "wait for three decrements");
    int64_t blocked = now_ms() - start;
    check(woke >= 90 && woke < 1500 && blocked >= 140 && blocked < 1500, "wake timing");
    joined(child);
    close(fd);
    printf("EVENTFD_PASS coalesced=4096 wake_ms=%lld writer_ms=%lld\n", (long long)woke, (long long)blocked);
}

static void benchmark(void) {
    int reader = eventfd(0, EFD_NONBLOCK), writer = reader;
    const int use_counter = reader >= 0;
    if (!use_counter) {
        int p[2];
        check(errno == ENOSYS && pipe(p) == 0, "fallback pipe");
        reader = p[0];
        writer = p[1];
    }
    uint64_t total = 0, value = 1;
    for (int burst = 0; burst < 64; ++burst) {
        for (int i = 0; i < 256; ++i)
            check(write(writer, &value, use_counter ? 8 : 1) == (use_counter ? 8 : 1), "burst write");
        struct pollfd p = {.fd = reader, .events = POLLIN};
        check(poll(&p, 1, 0) == 1 && p.revents == POLLIN, "burst ready");
        if (use_counter) {
            uint64_t count;
            check(eventfd_read(reader, &count) == 0 && count == 256, "drain count");
            total += count;
        } else {
            unsigned char bytes[256];
            check(read(reader, bytes, sizeof bytes) == sizeof bytes, "drain pipe");
            for (unsigned i = 0; i < sizeof bytes; ++i) total += bytes[i];
        }
    }
    check(total == 16384, "total");
    close(reader);
    if (!use_counter) close(writer);
    printf("EVENTFD_BURST_PASS counter=%d notifications=%llu\n", use_counter, (unsigned long long)total);
}

static void capacity(void) {
    int read_fd[1024], write_fd[1024];
    int count = 0, use_counter = 1;
    for (; count < 1024; ++count) {
        if (use_counter) {
            int fd = eventfd(0, EFD_NONBLOCK);
            if (fd >= 0) {
                read_fd[count] = write_fd[count] = fd;
                continue;
            }
            if (errno != ENOSYS) break;
            use_counter = 0;
        }
        int p[2];
        if (pipe(p) < 0) break;
        read_fd[count] = p[0];
        write_fd[count] = p[1];
    }
    check(errno == EMFILE && count > 0 && count < 1024, "descriptor limit");
    for (int i = 0; i < count; ++i) {
        uint64_t value = (uint64_t)i + 1;
        check(write(write_fd[i], &value, 8) == 8, "independent notification");
    }
    for (int i = count - 1; i >= 0; --i) {
        uint64_t value;
        check(read(read_fd[i], &value, 8) == 8 && value == (uint64_t)i + 1, "independent value");
        check(close(read_fd[i]) == 0, "close reader");
        if (!use_counter) check(close(write_fd[i]) == 0, "close writer");
    }
    int after = use_counter ? eventfd(0, 0) : dup(STDOUT_FILENO);
    check(after == 3 && close(after) == 0, "descriptor reuse");
    printf("EVENTFD_CAPACITY_PASS counter=%d channels=%d\n", use_counter, count);
}

int main(int argc, char **argv) {
    if (argc > 1 && argv[1][0] == 'c') { capacity(); return 0; }
    if (argc > 1) { benchmark(); return 0; }
    int fd = eventfd(2, EFD_SEMAPHORE);
    if (fd < 0 && errno == ENOSYS) { puts("EVENTFD_UNAVAILABLE errno=38"); return 38; }
    uint64_t n;
    check(fd >= 0 && eventfd_read(fd, &n) == 0 && n == 1, "initial count");
    close(fd);
    counter();
    waits();
    return 0;
}
