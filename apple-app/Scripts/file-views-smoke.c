/* 客體寫入後的映射一致性、唯讀權限與生命週期測試。 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>
#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)
#define SIZE 131072

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "child")) return 37;
    int launched = fork(), exit_status;
    CHECK(launched >= 0);
    if (!launched) {
        char *args[] = {"/proc/self/exe", "child", NULL};
        execv(args[0], args);
        _exit(99);
    }
    CHECK(waitpid(launched, &exit_status, 0) == launched && WEXITSTATUS(exit_status) == 37);
    /* 分割保留區後再跨區啟用，已寫入的頁面必須保留，空洞不得意外映射。 */
    const size_t page = 4096;
    const int rw = PROT_READ | PROT_WRITE;
    char *span = mmap(NULL, 7 * page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(span != MAP_FAILED);
    CHECK(!mprotect(span + 3 * page, page, rw));
    span[3 * page] = 'Q';
    CHECK(!mprotect(span + page, 5 * page, rw));
    CHECK(span[3 * page] == 'Q' && !span[page] && !span[5 * page]);
    CHECK(!mprotect(span, page, rw) && !mprotect(span + 6 * page, page, rw));
    span[0] = 'L';
    span[7 * page - 1] = 'R';
    CHECK(!munmap(span + 2 * page, page));
    CHECK(mprotect(span, 7 * page, rw) < 0 && errno == ENOMEM);
    CHECK(span[0] == 'L' && span[7 * page - 1] == 'R' && span[3 * page] == 'Q');
    CHECK(!munmap(span, 7 * page));
    const char *path = "/tmp/views";
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    CHECK(fd >= 0 && !ftruncate(fd, SIZE));
    int second = open(path, O_RDONLY);
    CHECK(second >= 0);
    volatile char *view = mmap(NULL, SIZE, PROT_READ, MAP_SHARED, fd, 0);
    volatile char *sub = mmap(NULL, 8192, PROT_READ, MAP_SHARED, second, 4096);
    volatile char *snapshot = mmap(NULL, 4096, PROT_READ, MAP_PRIVATE, second, 4096);
    CHECK(view != MAP_FAILED && sub != MAP_FAILED && snapshot != MAP_FAILED);
    CHECK(!close(second));
    CHECK(pwrite(fd, "abc", 3, 4095) == 3);
    CHECK(view[4095] == 'a' && sub[0] == 'b' && sub[1] == 'c' && !snapshot[0]);
    CHECK(mprotect((void *)sub, 4096, PROT_WRITE) < 0 && errno == EACCES);
    CHECK(getrlimit(RLIMIT_NPROC, (struct rlimit *)view) < 0 && errno == EFAULT);
    CHECK(view[4095] == 'a' && !view[0]);
    int child = fork();
    CHECK(child >= 0);
    if (!child) {
        int writer = open(path, O_WRONLY);
        CHECK(writer >= 0 && lseek(writer, 4096, SEEK_SET) == 4096);
        CHECK(write(writer, "y", 1) == 1 && sub[0] == 'y');
        CHECK(!close(writer));
        _exit(0);
    }
    int status;
    CHECK(waitpid(child, &status, 0) == child && !status && view[4096] == 'y');
    static char data[SIZE];
    memset(data, 'Q', SIZE);
    CHECK(pwrite(fd, data, SIZE, 0) == SIZE && sub[0] == 'Q' && view[SIZE-1] == 'Q');
    memset(data, 'F', SIZE / 2);
    struct iovec vec[] = {{data, SIZE / 2}, {data + SIZE / 2, SIZE / 2}};
    CHECK(writev(fd, vec, 2) == SIZE && view[0] == 'F' && view[SIZE-1] == 'Q');
    CHECK(!munmap((void *)view, 4096));
    CHECK(!ftruncate(fd, 4097) && sub[0] == 'F' && !sub[1]);
    int trunc = open(path, O_WRONLY | O_TRUNC);
    CHECK(trunc >= 0 && !close(trunc) && !ftruncate(fd, SIZE) && !sub[0]);
    CHECK(!munmap((void *)(view + 4096), SIZE - 4096));
    CHECK(!munmap((void *)sub, 8192) && !munmap((void *)snapshot, 4096));
    CHECK(!close(fd) && !unlink(path));
    const char marker[] = "AOS_ARM64_VIEWS_PASS\n";
    CHECK(write(2, marker, sizeof marker - 1) == sizeof marker - 1);
    return 0;
}
