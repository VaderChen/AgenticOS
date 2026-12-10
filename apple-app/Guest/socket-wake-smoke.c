#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

enum { PAIRS = 4, READERS = 3 };
struct reader {
    pthread_t thread;
    int fd, wait_in_poll;
    unsigned char byte;
};
static atomic_int started;

static void check(int ok, const char *name) {
    if (!ok) {
        fprintf(stderr, "SOCKET_WAKE_FAIL %s errno=%d\n", name, errno);
        _exit(1);
    }
}

static void pause_ms(int ms) {
    struct timespec t = {.tv_nsec = ms * 1000000L};
    check(nanosleep(&t, NULL) == 0, "sleep");
}

static void *read_one(void *arg) {
    struct reader *r = arg;
    atomic_fetch_add(&started, 1);
    if (!r->wait_in_poll) {
        check(read(r->fd, &r->byte, 1) == 1, "blocking read");
        return NULL;
    }
    struct pollfd p = {.fd=r->fd, .events=POLLIN};
    for (;;) {
        check(poll(&p, 1, 1500) == 1 && p.revents == POLLIN, "readable");
        if (recv(r->fd, &r->byte, 1, MSG_DONTWAIT) == 1) return NULL;
        check(errno == EAGAIN, "concurrent reader");
    }
}

static void control_input(void) {
    int sockets[2];
    check(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0, "control socketpair");
    struct pollfd fds[] = {{.fd=STDIN_FILENO,.events=POLLIN}, {.fd=sockets[0],.events=POLLIN}};
    for (unsigned i = 0; i < 2; ++i) {
        const char *marker = i ? "/tmp/mixed" : "/tmp/solo";
        int fd = open(marker, O_CREAT | O_EXCL | O_WRONLY, 0600);
        check(fd >= 0 && close(fd) == 0, "control handshake");
        check(poll(fds, i + 1, 1800) == 1 && fds[0].revents == POLLIN && !fds[1].revents,
              "desktop input readiness");
        unsigned char packet[6];
        unsigned char expected[] = {0xa5,0x5a,'V',1,0,(unsigned char)('A'+i)};
        check(read(STDIN_FILENO, packet, sizeof packet) == sizeof packet &&
              memcmp(packet, expected, sizeof packet) == 0, "desktop input frame");
    }
    close(sockets[0]);
    close(sockets[1]);
    puts("SOCKET_CONTROL_PASS solo=1 mixed=1");
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "control") == 0) {
        control_input();
        return 0;
    }
    int sockets[PAIRS][2];
    struct reader readers[PAIRS][READERS];
    for (int i = 0; i < PAIRS; ++i) {
        check(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets[i]) == 0, "create socketpair");
        for (int j = 0; j < READERS; ++j) {
            struct reader *r = &readers[i][j];
            r->fd = sockets[i][0];
            r->wait_in_poll = j != 1;
            check(pthread_create(&r->thread, NULL, read_one, r) == 0, "create reader");
        }
    }
    while (atomic_load(&started) < PAIRS * READERS) pause_ms(1);
    for (int j = 0; j < READERS; ++j) {
        pause_ms(70);
        for (int i = 0; i < PAIRS; ++i) {
            unsigned char byte = i * READERS + j + 1;
            check(write(sockets[i][1], &byte, 1) == 1, "send byte");
        }
    }
    for (int i = 0; i < PAIRS; ++i) {
        unsigned seen = 0;
        for (int j = 0; j < READERS; ++j) {
            struct reader *r = &readers[i][j];
            check(pthread_join(r->thread, NULL) == 0, "join reader");
            int index = r->byte - (i * READERS + 1);
            check(index >= 0 && index < READERS, "correct socket");
            seen |= 1U << index;
        }
        check(seen == (1U << READERS) - 1, "each byte delivered once");
        close(sockets[i][0]);
        close(sockets[i][1]);
    }
    puts("SOCKET_WAKE_PASS readers=12 pairs=4 deliveries=12");
    return 0;
}
