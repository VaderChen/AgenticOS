/* 以 ARM64 Linux 工具鏈編譯。測試檔由宿主寫入 64 MiB 的 q 和 173 個 z。 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>

enum { page = 4096, sample = 64 * 1024 * 1024 };

static void check(int condition, const char *description)
{
    if (!condition) {
        fprintf(stderr, "FILE_MMAP_FAIL %s errno=%d\n", description, errno);
        exit(1);
    }
}

static double clock_ms(void)
{
    struct timespec now;
    check(clock_gettime(CLOCK_MONOTONIC, &now) == 0, "clock_gettime");
    return now.tv_sec * 1000.0 + now.tv_nsec / 1000000.0;
}

int main(void)
{
    int fd = open("/tmp/mapping-fixture", O_RDONLY);
    check(fd >= 0 && lseek(fd, 17, SEEK_SET) == 17, "open/lseek");

    unsigned char *first = mmap(NULL, page * 8, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, page);
    check(first != MAP_FAILED && first[0] == 'q' && first[8 * page - 1] == 'q', "offset");
    first[0] = 'a';
    errno = 0;
    check(mmap(first, page, PROT_READ, MAP_PRIVATE | MAP_FIXED_NOREPLACE, fd, 0) == MAP_FAILED
          && errno == EEXIST && first[0] == 'a', "MAP_FIXED_NOREPLACE");
    check(mmap(first, page, PROT_READ, MAP_PRIVATE | MAP_FIXED, fd, 1) == MAP_FAILED
          && first[0] == 'a', "invalid MAP_FIXED offset");
    check(mmap(first + 2 * page, page, PROT_READ, MAP_PRIVATE | MAP_FIXED, fd, sample) == first + 2 * page,
          "MAP_FIXED");
    check(first[2 * page] == 'z' && first[2 * page + 172] == 'z' && !first[2 * page + 173]
          && !first[3 * page - 1] && first[3 * page] == 'q', "mapped file tail or adjacent region");
    check(mprotect(first + 5 * page, page, PROT_READ) == 0 && first[5 * page] == 'q', "mprotect");

    int pid = fork(), status;
    check(pid >= 0, "fork");
    if (pid == 0) {
        check(first[0] == 'a' && first[3 * page] == 'q' && first[2 * page] == 'z', "child initial data");
        first[0] = 'b';
        first[3 * page] = 'c';
        check(munmap(first + 7 * page, page) == 0, "child munmap");
        _exit(0);
    }
    check(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0, "waitpid");
    check(first[0] == 'a' && first[3 * page] == 'q' && first[7 * page] == 'q', "fork isolation");

    for (int trial = 0; trial < 5; trial++) {
        double start = clock_ms();
        const volatile unsigned char *mapping = mmap(NULL, sample, PROT_READ, MAP_PRIVATE, fd, 0);
        check(mapping != MAP_FAILED, "large private mmap");
        for (size_t i = 0; i < sample; i += 4 * 1024 * 1024)
            check(mapping[i] == 'q', "large mapping content");
        check(mapping[sample - 1] == 'q' && munmap((void *)mapping, sample) == 0, "large mapping tail");
        printf("FILE_MMAP_TRIAL %d %.3f\n", trial, clock_ms() - start);
    }
    check(lseek(fd, 0, SEEK_CUR) == 17, "file offset unchanged");
    char old;
    check(pread(fd, &old, 1, page) == 1 && old == 'q' && close(fd) == 0, "file content unchanged");
    check(first[0] == 'a' && first[2 * page] == 'z' && munmap(first, 8 * page) == 0, "lifetime across close");
    puts("FILE_MMAP_PASS");
    return 0;
}
