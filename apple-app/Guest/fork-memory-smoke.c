#define _GNU_SOURCE
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CHECK(value, code) do { if (!(value)) { perror(#value); return code; } } while (0)
#define MIB (1024u * 1024u)
#define HOST_STRIDE (16u * 1024u)
/* 最後一頁只有 4 KiB，覆蓋 Apple 16 KiB 頁尾的逐段複製路徑。 */
#define PRIVATE_BYTES (64u * MIB + 4096u)
#define READONLY_BYTES (2u * MIB)

static uint64_t now(void) {
    struct timespec point;
    clock_gettime(CLOCK_MONOTONIC, &point);
    return (uint64_t)point.tv_sec * 1000000000 + (uint64_t)point.tv_nsec;
}

static int verify(int dense) {
    volatile unsigned char *data = mmap(NULL, PRIVATE_BYTES, PROT_READ | PROT_WRITE,
                                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    unsigned char *immutable = mmap(NULL, READONLY_BYTES, PROT_READ | PROT_WRITE,
                                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    volatile unsigned char *shared = mmap(NULL, HOST_STRIDE * 4, PROT_READ | PROT_WRITE,
                                         MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    unsigned char *guard = mmap(NULL, HOST_STRIDE * 4, PROT_READ | PROT_WRITE,
                                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(data != MAP_FAILED && immutable != MAP_FAILED && shared != MAP_FAILED && guard != MAP_FAILED, 5);
    for (size_t offset = 0; offset < 64u * MIB; offset += dense ? HOST_STRIDE : 8u * MIB)
        data[offset] = 42;
    data[PRIVATE_BYTES - 1] = 77;
    immutable[READONLY_BYTES - HOST_STRIDE] = 63;
    guard[0] = 11;
    CHECK(mprotect(immutable, READONLY_BYTES, PROT_READ) == 0, 6);
    CHECK(mprotect(guard, HOST_STRIDE * 4, PROT_NONE) == 0, 7);
    for (int sample = 0; sample < 8; sample++) {
        data[0] = 42;
        shared[0] = 0;
        int channel[2];
        CHECK(pipe(channel) == 0, 8);
        uint64_t start = now();
        pid_t child = fork();
        if (child == 0) {
            /* 先等父程序改寫同一位置，核對子程序保留 fork 當下的內容。 */
            close(channel[1]);
            char input;
            if (read(channel[0], &input, 1) != 1 || input != 'x') _exit(9);
            close(channel[0]);
            if (mprotect(guard, HOST_STRIDE * 4, PROT_READ | PROT_WRITE)) _exit(10);
            if (guard[0] != 11 || data[0] != 42 || data[PRIVATE_BYTES - 1] != 77 ||
                immutable[READONLY_BYTES - HOST_STRIDE] != 63 || data[4096] != 0) _exit(11);
            data[HOST_STRIDE * 3] = 58;
            data[PRIVATE_BYTES - 1] = 99;
            guard[0] = 12;
            shared[0] = 5;
            if (sample == 0) {
                pid_t grandchild = fork();
                if (grandchild == 0) {
                    if (data[HOST_STRIDE * 3] != 58 || data[PRIVATE_BYTES - 1] != 99 ||
                        guard[0] != 12 || shared[0] != 5) _exit(12);
                    data[HOST_STRIDE * 3] = 99;
                    shared[0] = 6;
                    _exit(0);
                }
                int status;
                if (grandchild < 0 || waitpid(grandchild, &status, 0) != grandchild ||
                    status || data[HOST_STRIDE * 3] != 58 || shared[0] != 6) _exit(13);
            }
            _exit(0);
        }
        uint64_t elapsed = now() - start;
        CHECK(child > 0, 14);
        close(channel[0]);
        data[0] = 17;
        CHECK(write(channel[1], "x", 1) == 1, 15);
        close(channel[1]);
        int status;
        CHECK(waitpid(child, &status, 0) == child, 16);
        if (status) {
            fprintf(stderr, "FORK_CHILD_FAIL status=%d\n", status);
            return 17;
        }
        CHECK(data[0] == 17 && data[HOST_STRIDE * 3] == (dense ? 42 : 0) &&
              data[PRIVATE_BYTES - 1] == 77 && shared[0] == (sample == 0 ? 6 : 5), 18);
        printf("FORK_BENCH dense=%d sample=%d ns=%llu\n", dense, sample, (unsigned long long)elapsed);
    }
    CHECK(mprotect(guard, HOST_STRIDE * 4, PROT_READ) == 0 && guard[0] == 11, 19);
    munmap((void *)data, PRIVATE_BYTES);
    munmap(immutable, READONLY_BYTES);
    munmap((void *)shared, HOST_STRIDE * 4);
    munmap(guard, HOST_STRIDE * 4);
    return 0;
}

int main(void) {
    int status = verify(0);
    if (!status) status = verify(1);
    if (!status) puts("FORK_MEMORY_PASS private shared nested protection unaligned");
    return status;
}
