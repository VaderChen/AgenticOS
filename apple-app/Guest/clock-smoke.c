#define _GNU_SOURCE
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define CHECK(expression) do { if (!(expression)) { perror(#expression); return 1; } } while (0)
enum { guest_page = 4096, repetitions = 20000 };

static int read_clock(clockid_t clock, struct timespec *value) {
    return (int)syscall(SYS_clock_gettime, clock, value);
}

static uint64_t nanoseconds(struct timespec value) {
    return (uint64_t)value.tv_sec * 1000000000 + (uint64_t)value.tv_nsec;
}

int main(void) {
    struct timespec first, last, wall, boot, raw, tick;
    struct timeval realtime;
    int timezone_info[2] = {1, 1};
    CHECK(read_clock(CLOCK_REALTIME, &wall) == 0);
    CHECK(wall.tv_sec > 0 && wall.tv_nsec >= 0 && wall.tv_nsec < 1000000000);
    CHECK(syscall(SYS_gettimeofday, &realtime, timezone_info) == 0);
    CHECK(realtime.tv_sec >= wall.tv_sec - 1 && realtime.tv_sec <= wall.tv_sec + 1);
    CHECK(realtime.tv_usec >= 0 && realtime.tv_usec < 1000000);
    CHECK(timezone_info[0] == 0 && timezone_info[1] == 0);
    CHECK(syscall(SYS_gettimeofday, NULL, NULL) == 0);
    CHECK(syscall(SYS_clock_getres, CLOCK_MONOTONIC, &tick) == 0);
    CHECK(tick.tv_sec == 0 && tick.tv_nsec > 0);
    CHECK(read_clock(CLOCK_BOOTTIME, &boot) == 0);
    uint64_t deadline = nanoseconds(boot) + 5000000;
    struct timespec end = {(time_t)(deadline / 1000000000), (long)(deadline % 1000000000)};
    CHECK(syscall(SYS_clock_nanosleep, CLOCK_BOOTTIME, TIMER_ABSTIME, &end, NULL) == 0);
    CHECK(read_clock(CLOCK_BOOTTIME, &boot) == 0 && nanoseconds(boot) >= deadline);
    CHECK(read_clock(CLOCK_MONOTONIC_RAW, &raw) == 0);
    CHECK(raw.tv_nsec >= 0 && raw.tv_nsec < 1000000000);
    CHECK(read_clock(760, &last) == -1 && errno == EINVAL);
    CHECK(read_clock(CLOCK_MONOTONIC, NULL) == -1 && errno == EFAULT);

    /* 先測試兩個可寫映射，再把跨頁的後半段改成唯讀。 */
    char *pages = mmap(NULL, 2 * guest_page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(pages != MAP_FAILED);
    struct timespec *cross = (void *)(pages + guest_page - sizeof(long));
    CHECK(mprotect(pages + guest_page, guest_page, PROT_WRITE) == 0);
    CHECK(read_clock(CLOCK_MONOTONIC, cross) == 0);
    time_t saved = cross->tv_sec;
    CHECK(mprotect(pages + guest_page, guest_page, PROT_READ) == 0);
    CHECK(read_clock(CLOCK_MONOTONIC, cross) == -1 && errno == EFAULT && cross->tv_sec == saved);
    CHECK(syscall(SYS_gettimeofday, NULL, pages + guest_page) == -1 && errno == EFAULT);
    CHECK(munmap(pages, 2 * guest_page) == 0);

    for (int trial = 0; trial < 5; trial++) {
        CHECK(read_clock(CLOCK_MONOTONIC, &first) == 0);
        for (int call = 0; call < repetitions; call++) {
            CHECK(read_clock(CLOCK_MONOTONIC, &last) == 0);
        }
        CHECK(nanoseconds(last) >= nanoseconds(first));
        printf("CLOCK_BENCH trial=%d count=%d elapsed_ns=%llu\n",
               trial, repetitions, (unsigned long long)(nanoseconds(last) - nanoseconds(first)));
    }
    puts("CLOCK_SMOKE_PASS monotonic realtime boottime protections split-page");
    return 0;
}
