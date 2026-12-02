#define _GNU_SOURCE
#undef NDEBUG
#include <assert.h>
#include <fcntl.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <unistd.h>

/* Linux 上以小映像檢查零區塊、尾段、時間、延伸屬性及重複執行。 */
static void run(const char *binary)
{
    pid_t pid = fork();
    assert(pid >= 0);
    if (!pid) { execl(binary, binary, "image", (char *)NULL); _exit(127); }
    int status;
    assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    char *binary = realpath(argv[1], NULL);
    char dir[] = "/tmp/agenticos-sparse-XXXXXX";
    assert(binary && mkdtemp(dir) && chdir(dir) == 0);
    enum { SIZE = 256 * 1024 + 19 };
    static char original[SIZE], result[SIZE];
    original[0] = 'A';
    original[72375] = 'B';
    original[SIZE-2] = 'C';
    int fd = open("image", O_CREAT | O_RDWR | O_EXCL, 0640);
    assert(fd >= 0 && write(fd, original, SIZE) == SIZE);
    const struct timespec times[] = {{1000000000, 120}, {1100000000, 340}};
    assert(fsetxattr(fd, "user.smoke", "metadata", 8, 0) == 0 && futimens(fd, times) == 0);
    struct stat before, after, repeat;
    assert(fsync(fd) == 0 && fstat(fd, &before) == 0 && close(fd) == 0);
    assert(link("image", "other") == 0);
    run(binary);
    assert(stat("image", &after) == 0 && after.st_ino == before.st_ino && unlink("other") == 0);
    run(binary);
    assert(stat("image", &after) == 0 && after.st_ino != before.st_ino);
    assert(after.st_blocks < before.st_blocks && after.st_size == SIZE);
    assert(after.st_mode == before.st_mode && after.st_uid == before.st_uid && after.st_gid == before.st_gid);
    assert(after.st_mtim.tv_sec == before.st_mtim.tv_sec && after.st_mtim.tv_nsec == before.st_mtim.tv_nsec);
    assert(after.st_atim.tv_sec == before.st_atim.tv_sec && after.st_atim.tv_nsec == before.st_atim.tv_nsec);
    char value[8];
    assert(getxattr("image", "user.smoke", value, sizeof(value)) == 8 && !memcmp(value, "metadata", 8));
    run(binary);
    assert(stat("image", &repeat) == 0 && repeat.st_ino == after.st_ino && repeat.st_blocks == after.st_blocks);
    fd = open("image", O_RDONLY);
    assert(fd >= 0 && read(fd, result, SIZE) == SIZE && !memcmp(original, result, SIZE));
    assert(close(fd) == 0 && unlink("image") == 0 && chdir("/") == 0 && rmdir(dir) == 0);
    printf("稀疏映像完整性與重複執行檢查通過，占用從 %lld 降至 %lld 個磁區。\n",
           (long long)before.st_blocks, (long long)after.st_blocks);
    free(binary);
    return 0;
}
