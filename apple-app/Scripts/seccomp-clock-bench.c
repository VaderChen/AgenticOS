/* 在 ARM64 子程序測量固定規則與依參數決定的規則。每組輸出總奈秒。 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

struct instruction { uint16_t op; uint8_t yes, no; uint32_t k; };
struct program { uint16_t size; struct instruction *code; };
enum { ALLOW = 0x7fff0000, DENY = 0x50000 | EPERM, CALLS = 8000 };
#define CHECK(ok) do { if (!(ok)) return __LINE__; } while (0)

static int measure(void) {
    struct instruction fixed[] = {
        {0x20,0,0,4}, {0x15,1,0,0xc00000b7}, {6,0,0,DENY},
        {0x20,0,0,0}, {0x15,0,1,SYS_getuid}, {6,0,0,DENY}, {6,0,0,ALLOW}
    };
    struct instruction dynamic[] = {
        {0x20,0,0,0}, {0x15,0,3,SYS_clock_gettime}, {0x20,0,0,16},
        {0x15,0,1,CLOCK_BOOTTIME}, {6,0,0,DENY}, {6,0,0,ALLOW}
    };
    struct program filters[] = {{sizeof fixed / sizeof *fixed, fixed},
                                {sizeof dynamic / sizeof *dynamic, dynamic}};
    struct timespec stamp, start, end;
    for (int mode = 0; mode < 2; mode++) {
        CHECK(syscall(SYS_seccomp, 1, 0, &filters[mode]) == 0);
        for (int round = 0; round < 3; round++) {
            CHECK(syscall(SYS_getuid) == -1 && errno == EPERM);
            CHECK(syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &start) == 0);
            for (int i = 0; i < CALLS; i++)
                CHECK(syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &stamp) == 0);
            CHECK(syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &end) == 0);
            long long ns = (end.tv_sec - start.tv_sec) * 1000000000LL + end.tv_nsec - start.tv_nsec;
            CHECK(ns > 0);
            long result = syscall(SYS_clock_gettime, CLOCK_BOOTTIME, &stamp);
            CHECK(mode ? (result == -1 && errno == EPERM) : result == 0);
            printf("AOS_RULE %d %d %d %lld\n", mode, round, CALLS, ns);
            fflush(stdout);
        }
    }
    return 0;
}

int main(void) {
    pid_t child = fork();
    CHECK(child >= 0);
    if (!child) _exit(measure());
    int status;
    CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    puts("AOS_RULE_PASS");
    return 0;
}
