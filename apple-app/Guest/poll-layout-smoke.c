#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { WORKERS = 8, STREAMS = 6, SLOTS = 72 };
struct worker {
    int stream[STREAMS][2];
    pthread_t thread;
};
static struct worker workers[WORKERS];
static atomic_int started;

static void check(int ok, const char *name) {
    if (!ok) {
        fprintf(stderr, "POLL_LAYOUT_FAIL %s errno=%d\n", name, errno);
        _exit(1);
    }
}

static void sleep_ms(long ms) {
    struct timespec delay = {.tv_sec = ms / 1000, .tv_nsec = ms % 1000 * 1000000};
    check(nanosleep(&delay, NULL) == 0, "nanosleep");
}

static void *wait_for_stream(void *opaque) {
    struct worker *worker = opaque;
    struct pollfd fds[SLOTS];
    for (int i = 0; i < SLOTS; ++i)
        fds[i] = (struct pollfd){.fd = -1, .events = POLLIN, .revents = -1};
    for (int i = 0; i < STREAMS; ++i)
        fds[10*i].fd = worker->stream[i][0];
    fds[1] = fds[0];
    fds[2] = (struct pollfd){.fd = fds[0].fd, .events = 0, .revents = -1};
    atomic_fetch_add(&started, 1);
    check(poll(fds, SLOTS, 5000) == 2, "two readable slots");
    for (int i = 0; i < SLOTS; ++i)
        check(fds[i].revents == (i < 2 ? POLLIN : 0), "per-slot readiness");
    char byte;
    check(read(fds[0].fd, &byte, 1) == 1 && byte == 'a', "consume byte");
    return NULL;
}

static void load(void) {
    for (int w = 0; w < WORKERS; ++w) {
        for (int s = 0; s < STREAMS; ++s)
            check(socketpair(AF_UNIX, SOCK_STREAM, 0, workers[w].stream[s]) == 0, "socketpair");
        check(pthread_create(&workers[w].thread, NULL, wait_for_stream, &workers[w]) == 0, "pthread_create");
    }
    while (atomic_load(&started) != WORKERS) sleep_ms(1);
    uint32_t value = 1;
    for (int i = 0; i < 8000000; ++i) {
        value ^= value << 13;
        value ^= value >> 17;
        value ^= value << 5;
    }
    for (int w = 0; w < WORKERS; ++w)
        check(write(workers[w].stream[0][1], "a", 1) == 1, "notify");
    for (int w = 0; w < WORKERS; ++w) {
        check(pthread_join(workers[w].thread, NULL) == 0, "pthread_join");
        for (int s = 0; s < STREAMS; ++s) {
            close(workers[w].stream[s][0]);
            close(workers[w].stream[s][1]);
        }
    }
    check(value == UINT32_C(2585550608), "checksum");
    puts("POLL_LAYOUT_LOAD_PASS workers=8 sockets=48 slots_per_waiter=72");
}

/* 等待途中更改呼叫者的表格，驗證進入系統呼叫時的興趣清單與傳回欄位。 */
struct snapshot {
    struct pollfd fds[3];
    int source[2], other[2];
};

static void *notify_original(void *opaque) {
    struct snapshot *test = opaque;
    sleep_ms(50);
    test->fds[0].fd = test->other[0];
    test->fds[0].events = 0;
    test->fds[1].revents = -1;
    check(write(test->source[1], "x", 1) == 1, "original socket");
    return NULL;
}

static void snapshot(void) {
    struct snapshot test;
    check(socketpair(AF_UNIX, SOCK_STREAM, 0, test.source) == 0, "original pair");
    check(socketpair(AF_UNIX, SOCK_STREAM, 0, test.other) == 0, "other pair");
    test.fds[0] = (struct pollfd){.fd=test.source[0], .events=POLLIN};
    test.fds[1] = (struct pollfd){.fd=-1, .events=POLLIN};
    test.fds[2] = (struct pollfd){.fd=test.source[0], .events=0, .revents=-1};
    pthread_t thread;
    check(pthread_create(&thread, NULL, notify_original, &test) == 0, "snapshot thread");
    int n = poll(test.fds, 3, 350);
    check(pthread_join(thread, NULL) == 0, "snapshot join");
    check(n == 1 && test.fds[0].revents == POLLIN, "original interest");
    check(test.fds[0].fd == test.other[0] && test.fds[0].events == 0, "preserve caller fields");
    check(!test.fds[1].revents && !test.fds[2].revents, "clear other flags");
    test.fds[0].revents = -1;
    check(poll(test.fds, 3, 25) == 0 && !test.fds[0].revents, "clear on timeout");
    close(test.source[0]); close(test.source[1]);
    close(test.other[0]); close(test.other[1]);
    puts("POLL_LAYOUT_SNAPSHOT_PASS");
}

static volatile sig_atomic_t interrupted;

static void notice(int signo) {
    interrupted = signo;
}

static void signal_wait(void) {
    struct sigaction action = {.sa_handler = notice};
    sigemptyset(&action.sa_mask);
    check(sigaction(SIGUSR1, &action, NULL) == 0, "signal handler");
    pid_t parent = getpid();
    pid_t child = fork();
    check(child >= 0, "signal sender");
    if (child == 0) {
        sleep_ms(40);
        _exit(kill(parent, SIGUSR1) != 0);
    }
    struct pollfd ignored = {.fd = -1, .revents = -1};
    check(poll(&ignored, 1, 3000) < 0 && errno == EINTR, "interrupted wait");
    check(interrupted == SIGUSR1 && ignored.revents == 0, "interrupted flags");
    int status;
    check(waitpid(child, &status, 0) == child && status == 0, "wait for sender");
    puts("POLL_LAYOUT_SIGNAL_PASS");
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "load") == 0) load();
    else {
        snapshot();
        signal_wait();
    }
    return 0;
}
