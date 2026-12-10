#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static void check(int ok, const char *operation) {
    if (!ok) {
        fprintf(stderr, "PIPE_POLL_FAIL %s errno=%d\n", operation, errno);
        _exit(1);
    }
}

static int poll_events(int fd, short interests, int milliseconds) {
    struct pollfd descriptor = {.fd = fd, .events = interests};
    int count = poll(&descriptor, 1, milliseconds);
    check(count >= 0 && count == !!descriptor.revents, "poll count");
    return descriptor.revents;
}

static int64_t monotonic_ms(void) {
    struct timespec time;
    check(clock_gettime(CLOCK_MONOTONIC, &time) == 0, "monotonic clock");
    return (int64_t)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

static void child_ok(pid_t child) {
    int status;
    check(waitpid(child, &status, 0) == child, "waitpid");
    check(WIFEXITED(status) && WEXITSTATUS(status) == 0, "child status");
}

static void read_hangup(void) {
    int pipe_fds[2];
    check(pipe(pipe_fds) == 0, "pipe for reading");
    int reader = pipe_fds[0], writer = pipe_fds[1], alias = dup(writer);
    check(alias >= 0, "duplicate writer");
    check(write(writer, "AOS", 3) == 3, "buffer data");
    check(close(writer) == 0, "close original writer");

    int64_t before = monotonic_ms();
    check(poll_events(reader, 0, 95) == 0, "ignore buffered data while duplicate writer is open");
    check(monotonic_ms() - before >= 90, "masked poll deadline");

    pid_t child = fork();
    check(child >= 0, "fork with duplicate writer");
    if (child == 0) {
        struct timespec delay = {.tv_nsec = 125000000};
        check(nanosleep(&delay, NULL) == 0, "child delay");
        _exit(0);
    }
    check(close(alias) == 0, "close parent duplicate writer");
    before = monotonic_ms();
    check(poll_events(reader, 0, 1500) == POLLHUP, "reader hangup with empty event mask");
    int64_t elapsed = monotonic_ms() - before;
    check(elapsed >= 85 && elapsed < 1400, "reader waits for last writer");
    child_ok(child);
    check(poll_events(reader, POLLIN, 0) == (POLLIN | POLLHUP), "buffered data and hangup");
    char bytes[3];
    check(read(reader, bytes, sizeof bytes) == sizeof bytes && memcmp(bytes, "AOS", sizeof bytes) == 0,
          "read remaining bytes");
    check(poll_events(reader, POLLIN, 0) == POLLHUP, "drained pipe");
    check(read(reader, bytes, sizeof bytes) == 0, "EOF");
    check(close(reader) == 0, "close reader");
    printf("PIPE_READ_HANGUP_PASS wake_ms=%lld\n", (long long)elapsed);
}

static void write_error(void) {
    int tested[2], replacement[2];
    check(pipe(tested) == 0 && pipe(replacement) == 0, "pipes for writing");
    int reader = tested[0], writer = tested[1], alias = dup(reader);
    check(alias >= 0 && close(reader) == 0, "duplicate reader survives close");
    check(poll_events(writer, 0, 75) == 0, "ignore writable pipe while reader is open");
    check(dup2(replacement[0], alias) == alias, "replace final reader with unrelated pipe");
    check(poll_events(writer, 0, 0) == POLLERR, "writer error with empty event mask");
    check((poll_events(writer, POLLOUT, 0) & (POLLHUP | POLLERR)) == POLLERR, "write side error flag");
    check(signal(SIGPIPE, SIG_IGN) != SIG_ERR, "ignore SIGPIPE for EPIPE check");
    check(write(writer, "A", 1) == -1 && errno == EPIPE, "write after last reader closes");
    check(close(alias) == 0 && close(writer) == 0, "close checked descriptors");
    check(close(replacement[0]) == 0 && close(replacement[1]) == 0, "close replacement pipe");
    puts("PIPE_WRITE_ERROR_PASS");
}

int main(void) {
    read_hangup();
    write_error();
    puts("PIPE_POLL_PASS");
    return 0;
}
