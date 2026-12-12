/* 驗證 PID 隔離、憑證、程序回收與共用根目錄的單向權限收縮。 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static int seal(void *unused) {
    (void)unused;
    CHECK(!chroot("/proc/self/fdinfo/"));
    CHECK(!chdir("/"));
    return 0;
}

static int run_child(int channel, pid_t parent, ino_t original) {
    struct stat ns;
    CHECK(getpid() == 1 && syscall(SYS_gettid) == 1 && getppid() == 0);
    CHECK(kill(parent, 0) < 0 && errno == ESRCH);
    /* 只能查詢此命名空間可見的執行緒。 */
    struct sched_param param = {.sched_priority = 123};
    CHECK(syscall(SYS_sched_getscheduler, parent) < 0 && errno == ESRCH);
    CHECK(syscall(SYS_sched_getscheduler, -1) < 0 && errno == EINVAL);
    CHECK(syscall(SYS_sched_getscheduler, 1) == SCHED_OTHER);
    CHECK(syscall(SYS_sched_getparam, parent, &param) < 0 && errno == ESRCH);
    CHECK(param.sched_priority == 123);
    CHECK(!syscall(SYS_sched_getparam, 0, &param) && !param.sched_priority);
    void *ro = mmap(NULL, 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(ro != MAP_FAILED);
    CHECK(syscall(SYS_sched_getparam, 1, ro) < 0 && errno == EFAULT);
    CHECK(!munmap(ro, 4096));
    CHECK(kill(1, 0) == 0);
    CHECK(!stat("/proc/self/ns/pid", &ns) && ns.st_ino != original);
    CHECK(!stat("/proc/1/task/1/stat", &ns));
    char hidden[64];
    snprintf(hidden, sizeof hidden, "/proc/%d/status", parent);
    CHECK(stat(hidden, &ns) < 0 && errno == ENOENT);
    struct ucred peer;
    socklen_t size = sizeof peer;
    CHECK(!getsockopt(channel, SOL_SOCKET, SO_PEERCRED, &peer, &size) && peer.pid == 0);
    CHECK(write(channel, "p", 1) == 1);
    CHECK(!close(channel));

    int directory = open("/tmp", O_DIRECTORY | O_RDONLY);
    CHECK(directory >= 0);
    int file = open("/tmp/item", O_RDONLY);
    CHECK(file >= 0 && !close(file));
    static unsigned char stack[65536] __attribute__((aligned(16)));
    int pid = clone(seal, stack + sizeof stack, CLONE_VM | CLONE_FS | CLONE_VFORK | SIGCHLD, NULL);
    int status;
    CHECK(pid > 1 && waitpid(pid, &status, 0) == pid && status == 0);
    char cwd[32];
    CHECK(getcwd(cwd, sizeof cwd) && !strcmp(cwd, "/"));
    CHECK(open("/tmp/item", O_RDONLY) < 0 && openat(directory, "item", O_RDONLY) < 0);
    CHECK(open("/proc/self/status", O_RDONLY) < 0 && fchdir(directory) < 0);
    CHECK(!close(directory));
    pid = syscall(SYS_clone, CLONE_NEWPID | SIGCHLD, 0L, 0L, 0L, 0L);
    CHECK(pid >= 0);
    if (!pid) _exit(getpid() == 1 && getppid() == 0 && open("/tmp/item", O_RDONLY) < 0 ? 37 : 99);
    siginfo_t si = {0};
    CHECK(!waitid(P_PID, pid, &si, WEXITED | WNOWAIT));
    CHECK(si.si_pid == pid && si.si_code == CLD_EXITED && si.si_status == 37);
    CHECK(!waitid(P_ALL, 0, &si, WEXITED) && si.si_pid == pid);
    CHECK(waitid(P_ALL, 0, &si, WEXITED) < 0 && errno == ECHILD);
    uint32_t header[] = {0x20080522, 0}, caps[6] = {0};
    CHECK(!syscall(SYS_capset, header, caps));
    caps[0] = caps[1] = 1u << 21;
    CHECK(syscall(SYS_capset, header, caps) < 0 && errno == EPERM);
    CHECK(syscall(SYS_clone, CLONE_NEWPID | SIGCHLD, 0L, 0L, 0L, 0L) < 0 && errno == EPERM);
    pid = fork();
    CHECK(pid >= 0);
    if (!pid) _exit(getppid() == 1 && getpid() > 1 && open("/tmp/item", O_RDONLY) < 0 ? 42 : 99);
    CHECK(waitpid(pid, &status, 0) == pid && WEXITSTATUS(status) == 42);
    return 0;
}

int main(void) {
    int pair[2], yes = 1;
    CHECK(!socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair));
    CHECK(!setsockopt(pair[0], SOL_SOCKET, SO_PASSCRED, &yes, sizeof yes));
    struct stat ns;
    CHECK(!stat("/proc/self/ns/pid", &ns));
    int fd = open("/tmp/item", O_CREAT | O_RDWR, 0600);
    CHECK(fd >= 0 && !close(fd));
    pid_t parent = getpid();
    pid_t child = syscall(SYS_clone, CLONE_NEWUSER | CLONE_NEWPID | SIGCHLD, 0L, 0L, 0L, 0L);
    CHECK(child >= 0);
    if (!child) _exit(run_child(pair[1], parent, ns.st_ino));
    CHECK(!close(pair[1]));
    int status;
    CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status));
    if (WEXITSTATUS(status)) return WEXITSTATUS(status);
    char byte;
    struct iovec io = {&byte, 1};
    unsigned char control[CMSG_SPACE(sizeof(struct ucred))] __attribute__((aligned(8)));
    struct msghdr msg = {.msg_iov = &io, .msg_iovlen = 1, .msg_control = control, .msg_controllen = sizeof control};
    CHECK(recvmsg(pair[0], &msg, 0) == 1 && byte == 'p');
    struct cmsghdr *header = CMSG_FIRSTHDR(&msg);
    CHECK(header && header->cmsg_type == SCM_CREDENTIALS);
    CHECK(((struct ucred *)CMSG_DATA(header))->pid == child);
    CHECK(!stat("/tmp/item", &ns) && !unlink("/tmp/item"));
    const char proof[] = "AOS_ARM64_PIDNS_PASS\n";
    CHECK(write(2, proof, sizeof proof - 1) == sizeof proof - 1);
    return 0;
}
