/* 以真正的 ARM64 Linux 系統呼叫驗證單帳號對應與父子程序隔離。 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static int set(const char *path, const char *value) {
    int fd = open(path, O_WRONLY);
    if (fd == -1) return -1;
    ssize_t rc = write(fd, value, strlen(value));
    close(fd);
    return rc;
}

int main(void) {
    const char *ns = "/proc/self/ns/user";
    struct stat before, after;
    CHECK(!stat(ns, &before));
    CHECK(getuid() == 1000 && getgid() == 1000);
    CHECK(set("/proc/self/uid_map", "0 1000 1") < 0);
    pid_t child = syscall(SYS_clone, CLONE_NEWUSER | SIGCHLD, 0L, 0L, 0L, 0L);
    CHECK(child >= 0);
    if (!child) {
        CHECK(!stat(ns, &after) && before.st_ino != after.st_ino);
        CHECK(getuid() == 65534 && getgid() == 65534);
        CHECK(unshare(CLONE_NEWUSER) == -1);
        CHECK(set("/proc/self/gid_map", "81 1000 1") < 0);
        CHECK(set("/proc/self/setgroups", "deny") == 4);
        CHECK(set("/proc/self/setgroups", "allow") < 0);
        CHECK(set("/proc/self/uid_map", "0 0 1") < 0);
        CHECK(set("/proc/self/uid_map", "0 1000 2") < 0);
        CHECK(set("/proc/self/uid_map", "79 1000 1") == 9);
        CHECK(set("/proc/self/gid_map", "81 1000 1") == 9);
        CHECK(set("/proc/self/uid_map", "80 1000 1") < 0);
        CHECK(getuid() == 79 && getgid() == 81);
        CHECK(!stat("/tmp", &after) && after.st_uid == 79 && after.st_gid == 81);
        uint32_t header[] = {0x20080522, 0}, caps[6] = {1};
        CHECK(syscall(SYS_capset, header, caps) == -1 && errno == EPERM);
        CHECK(!syscall(SYS_capget, header, caps) && !caps[0]);
        CHECK(!syscall(SYS_capset, header, caps));
        CHECK(!unshare(CLONE_NEWUSER));
        CHECK(set("/proc/self/uid_map", "82 1000 1") < 0);
        CHECK(set("/proc/self/uid_map", "82 79 1") == 7);
        CHECK(set("/proc/self/gid_map", "84 81 1") == 7);
        CHECK(getuid() == 82 && getgid() == 84);
        _exit(0);
    }
    int status;
    CHECK(waitpid(child, &status, 0) == child);
    if (WIFEXITED(status) && WEXITSTATUS(status)) return WEXITSTATUS(status);
    CHECK(WIFEXITED(status) && !stat(ns, &after) && before.st_ino == after.st_ino);
    CHECK(getuid() == 1000 && getgid() == 1000);
    CHECK(unshare(CLONE_NEWUSER | CLONE_NEWNET) == -1);
    const char *link = "/tmp/check-link";
    const char *file = "/tmp/check-file";
    char buffer[64] = {0};
    CHECK(!symlink(file, link));
    CHECK(symlink("different", link) == -1 && errno == EEXIST);
    CHECK(!lstat(link, &after) && S_ISLNK(after.st_mode));
    CHECK(readlink(link, buffer, sizeof buffer) == (ssize_t)strlen(file) && !strcmp(file, buffer));
    CHECK(open(link, O_CREAT | O_EXCL | O_WRONLY, 0600) == -1 && errno == EEXIST);
    int fd = open(file, O_CREAT | O_EXCL | O_WRONLY, 0600);
    CHECK(fd >= 0 && !close(fd));
    CHECK(!stat(link, &before) && !stat(file, &after) && before.st_ino == after.st_ino);
    CHECK(!unlink(link) && !stat(file, &after) && !unlink(file));
    CHECK(symlink("../forbidden", link) == -1);
    const char proof[] = "AOS_ARM64_USERNS_PASS\n";
    CHECK(write(2, proof, sizeof proof - 1) == sizeof proof - 1);
    return 0;
}
