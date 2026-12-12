/* 用相同的事件與記憶體配置，比較 ARM64 客體的 pselect6 就緒查詢成本。 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

int main(void) {
    enum { regions = 192, iterations = 4000 };
    for (int i = 0; i < regions; ++i) {
        int prot = PROT_READ | ((i & 1) ? PROT_WRITE : 0);
        if (mmap(NULL, 4096, prot, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) == MAP_FAILED)
            return 1;
    }
    int fd = eventfd(1, EFD_NONBLOCK);
    if (fd < 0 || fd >= FD_SETSIZE)
        return 2;
    struct timespec start, finish, zero = {0};
    fd_set reads;
    FD_ZERO(&reads);
    FD_SET(fd, &reads);
    if (clock_gettime(CLOCK_MONOTONIC, &start))
        return 3;
    for (int i = 0; i < iterations; ++i) {
        if (syscall(SYS_pselect6, fd + 1, &reads, NULL, NULL, &zero, NULL) != 1 ||
            !FD_ISSET(fd, &reads))
            return 4;
    }
    if (clock_gettime(CLOCK_MONOTONIC, &finish))
        return 5;
    long ns = (finish.tv_sec - start.tv_sec) * 1000000000L + finish.tv_nsec - start.tv_nsec;
    printf("PSELECT_BENCH regions=%d iterations=%d ns_per_call=%ld\n", regions, iterations, ns / iterations);
    return close(fd);
}
