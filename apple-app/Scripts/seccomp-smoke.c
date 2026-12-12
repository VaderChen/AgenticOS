/* 以 Linux ARM64 靜態執行檔核對實際系統呼叫、訊號和跨程序繼承。 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

struct instruction { uint16_t op; uint8_t yes, no; uint32_t k; };
struct program { uint16_t size; struct instruction *code; };
static volatile sig_atomic_t caught;
static void trap(int sig, siginfo_t *info, void *context) {
    (void)context;
    caught = sig == SIGSYS && info->si_code == 1 && info->si_errno == 37 &&
             info->si_syscall == SYS_getppid && info->si_arch == 0xc00000b7 && info->si_call_addr;
}
#define CHECK(ok) do { if (!(ok)) return __LINE__; } while (0)
int main(void) {
    struct sigaction action = {.sa_sigaction = trap, .sa_flags = SA_SIGINFO};
    CHECK(!sigaction(SIGSYS, &action, NULL));
    CHECK(!prctl(PR_SET_NO_NEW_PRIVS, 1L, 0L, 0L, 0L));
    struct instruction rules[] = {
        {0x20,0,0,4}, {0x15,1,0,0xc00000b7}, {6,0,0,0x80000000},
        {0x20,0,0,0}, {0x15,0,1,SYS_getppid}, {6,0,0,0x30000 | 37},
        {0x15,0,1,SYS_getuid}, {6,0,0,0x50000 | EPERM},
        {0x15,0,3,SYS_openat}, {0x20,0,0,32}, {0x45,0,1,O_CREAT},
        {6,0,0,0x50000 | EACCES}, {6,0,0,0x7fff0000}
    };
    struct program filter = {sizeof rules / sizeof *rules, rules};
    CHECK(!syscall(SYS_seccomp, 1, 1, &filter));
    rules[7].k = 0x7fff0000; /* 安裝後，客體修改原始陣列不應影響已啟用的過濾鏈。 */
    CHECK(prctl(PR_GET_SECCOMP, 0L, 0L, 0L, 0L) == 2);
    CHECK(syscall(SYS_getuid) == -1 && errno == EPERM);
    syscall(SYS_getppid);
    CHECK(caught);
    const char *path = "/tmp/denied";
    CHECK(open(path, O_CREAT | O_WRONLY, 0600) == -1 && errno == EACCES);
    CHECK(open(path, O_RDONLY) == -1 && errno == ENOENT);
    struct instruction allow = {6,0,0,0x7fff0000};
    struct program more = {1, &allow};
    CHECK(!prctl(PR_SET_SECCOMP, 2L, &more, 0L, 0L));
    CHECK(syscall(SYS_getuid) == -1 && errno == EPERM);
    pid_t child = fork();
    CHECK(child >= 0);
    if (!child) {
        CHECK(syscall(SYS_getuid) == -1 && errno == EPERM);
        rules[7].k = 0x80000000;
        CHECK(!syscall(SYS_seccomp, 1, 0, &filter));
        syscall(SYS_getuid);
        _exit(99);
    }
    int status;
    CHECK(waitpid(child, &status, 0) == child && WIFSIGNALED(status) && WTERMSIG(status) == SIGSYS);
    CHECK(syscall(SYS_getuid) == -1 && errno == EPERM);
    const char proof[] = "AOS_ARM64_SECCOMP_PASS\n";
    CHECK(write(2, proof, sizeof proof - 1) == sizeof proof - 1);
    return 0;
}
