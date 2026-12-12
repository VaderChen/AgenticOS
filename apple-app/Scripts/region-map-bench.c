/* 模擬程式先保留位址空間，再陸續啟用離散頁面。每輪核對實際讀寫與零初始化。 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

enum { PAGES = 1024 };
static uint64_t now_ns(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t))
        _exit(10);
    return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

int main(void) {
    long size = sysconf(_SC_PAGESIZE);
    if (size <= 0)
        return 1;
    size_t stride = (size_t)size * 2;
    for (unsigned round = 0; round < 3; round++) {
        uint8_t *base = mmap(NULL, PAGES * stride, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (base == MAP_FAILED)
            return 2;
        uint64_t start = now_ns();
        for (unsigned i = 0; i < PAGES; i++) {
            /* 奇數乘法置換 2 的冪次個頁面，避免只測連續新增。 */
            unsigned index = (i * 641u) % PAGES;
            uint8_t *page = base + index * stride;
            if (mprotect(page, size, PROT_READ | PROT_WRITE))
                return 3;
            if (*page || page[size - 1])
                return 4;
            *page = (uint8_t)(index + round);
            page[size - 1] = (uint8_t)(index >> 8);
        }
        uint64_t duration = now_ns() - start;
        for (unsigned i = 0; i < PAGES; i++) {
            uint8_t *page = base + i * stride;
            if (*page != (uint8_t)(i + round) || page[size - 1] != (uint8_t)(i >> 8))
                return 5;
        }
        if (munmap(base, PAGES * stride))
            return 6;
        printf("AOS_MAP pages=%u round=%u ns=%llu\n", PAGES, round, (unsigned long long)duration);
    }
    puts("AOS_MAP_PASS");
    return 0;
}
