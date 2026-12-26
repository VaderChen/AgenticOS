#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sched.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

static volatile sig_atomic_t stopping;

static void stop(int signal) {
  (void)signal;
  stopping = 1;
}

static void fail(const char *s) {
  perror(s);
  _exit(125);
}
static void limit(int what, rlim_t value) {
  struct rlimit r = {value, value};
  if (setrlimit(what, &r))
    fail("setrlimit");
}
#define DENY_CALL(n)                                                           \
  BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (n), 0, 1),                              \
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM)
static void filter(int run) {
  struct sock_filter code[] = {
      BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
#if defined(__aarch64__)
      BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_AARCH64, 1, 0),
#elif defined(__x86_64__)
      BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 1, 0),
#else
#error unsupported
#endif
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL),
      BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
      BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000, 0, 1),
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL),
      DENY_CALL(__NR_socket),
      DENY_CALL(__NR_ptrace),
      DENY_CALL(__NR_mount),
      DENY_CALL(__NR_unshare),
      DENY_CALL(__NR_setns),
      DENY_CALL(__NR_setpgid),
      DENY_CALL(__NR_setsid),
      DENY_CALL(__NR_process_vm_readv),
      DENY_CALL(__NR_process_vm_writev),
      DENY_CALL(__NR_kill),
      DENY_CALL(__NR_perf_event_open),
      DENY_CALL(__NR_bpf),
      DENY_CALL(__NR_keyctl),
      DENY_CALL(__NR_open_by_handle_at),
#ifdef __NR_clone3
      DENY_CALL(__NR_clone3),
#endif
      BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_clone, 0, 3),
      BPF_STMT(BPF_LD | BPF_W | BPF_ABS,
               offsetof(struct seccomp_data, args[0])),
      BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K,
               CLONE_NEWUSER | CLONE_NEWNS | CLONE_NEWNET | CLONE_NEWPID |
                   CLONE_NEWIPC | CLONE_NEWUTS,
               0, 1),
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)};
  struct sock_fprog program = {sizeof(code) / sizeof(*code), code};
  if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) ||
      prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program))
    fail("seccomp");
  if (run)
    limit(RLIMIT_NPROC, 1);
}
static void child(const char *root, const char *work, const char *op) {
  int run = !strcmp(op, "run");
  char dst[4096];
  if (setpgid(0, 0) || unshare(CLONE_NEWNS | CLONE_NEWNET))
    fail("namespace");
  if (mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL) &&
      (errno != EINVAL ||
       mount(NULL, "/var/lib/agenticos-dev", NULL, MS_REC | MS_PRIVATE, NULL)))
    fail("private mounts");
  if (mount(root, root, NULL, MS_BIND, NULL) ||
      mount(NULL, root, NULL,
            MS_BIND | MS_REMOUNT | MS_RDONLY | MS_NOSUID | MS_NODEV, NULL))
    fail("readonly sysroot");
  snprintf(dst, sizeof dst, "%s/work", root);
  if (mount(work, dst, NULL, MS_BIND, NULL) ||
      mount(NULL, dst, NULL, MS_BIND | MS_REMOUNT | MS_NOSUID | MS_NODEV, NULL))
    fail("app workspace");
  snprintf(dst, sizeof dst, "%s/tmp", root);
  if (mount("tmpfs", dst, "tmpfs", MS_NOSUID | MS_NODEV, "size=96m,mode=1777"))
    fail("tmpfs");
  const char *devs[] = {"null", "zero", "urandom"};
  for (size_t i = 0; i < 3; i++) {
    char src[64];
    snprintf(src, sizeof src, "/dev/%s", devs[i]);
    snprintf(dst, sizeof dst, "%s%s", root, src);
    if (mount(src, dst, NULL, MS_BIND, NULL))
      fail("private devices");
  }
  if (chroot(root) || chdir("/work"))
    fail("chroot");
  if (setgroups(0, NULL) || setgid(62001) || setuid(62001))
    fail("drop credentials");
  limit(RLIMIT_CORE, 0);
  limit(RLIMIT_CPU, run ? 8 : 85);
  limit(RLIMIT_FSIZE, run ? 65536 : 33554432);
  limit(RLIMIT_NOFILE, 128);
  limit(RLIMIT_NPROC, 64);
  if (run)
    limit(RLIMIT_AS, 256 * 1024 * 1024);
  filter(run);
  char *env[] = {"PATH=/usr/bin:/bin", "HOME=/tmp",        "TMPDIR=/tmp",
                 "LC_ALL=C",           "RUST_BACKTRACE=0", NULL};
  char *cc[] = {"gcc", "-std=c17",      "-O1", "/work/main.c",
                "-o",  "/work/program", NULL};
  char *rs[] = {"rustc",         "--sysroot", "/usr",          "--edition=2024",
                "/work/main.rs", "-o",        "/work/program", NULL};
  char *app[] = {"program", NULL};
  char *cpp[] = {"g++", "-std=c++20",    "-O1", "/work/main.cpp",
                 "-o",  "/work/program", NULL};
  if (run)
    execve("/work/program", app, env);
  else if (!strcmp(op, "cpp"))
    execve("/usr/bin/g++", cpp, env);
  else if (!strcmp(op, "c"))
    execve("/usr/bin/gcc", cc, env);
  else
    execve("/usr/bin/rustc", rs, env);
  fail("exec");
}
int main(int n, char **v) {
  if (n != 4 || (strcmp(v[3], "run") && strcmp(v[3], "c") &&
                 strcmp(v[3], "cpp") && strcmp(v[3], "rust")))
    return 2;
  if (geteuid() != 0) {
    fputs("隔離啟動器需要系統服務權限\n", stderr);
    return 125;
  }
  struct sigaction action = {.sa_handler = stop};
  sigemptyset(&action.sa_mask);
  if (sigaction(SIGTERM, &action, NULL))
    fail("sigaction");
  struct stat st;
  if (lstat(v[1], &st) || !S_ISDIR(st.st_mode) || st.st_uid != 0 ||
      (st.st_mode & 022))
    fail("sysroot");
  if (lstat(v[2], &st) || !S_ISDIR(st.st_mode) || st.st_uid != 0)
    fail("workspace");
  if (chown(v[2], 62001, 62001) || chmod(v[2], 0700))
    fail("workspace owner");
  if (stopping)
    return 130;
  pid_t pid = fork();
  if (pid < 0)
    fail("fork");
  if (!pid) {
    action.sa_handler = SIG_DFL;
    if (sigaction(SIGTERM, &action, NULL))
      fail("child sigaction");
    if (stopping)
      _exit(130);
    child(v[1], v[2], v[3]);
  }
  setpgid(pid, pid);
  unsigned timeout = !strcmp(v[3], "run") ? 120 : 1000;
  int code = 124;
  for (unsigned i = 0; !stopping && i < timeout; i++) {
    siginfo_t status = {0};
    // 先保留子程序的 PID，終止同一程序群組後才回收。
    if (!waitid(P_PID, pid, &status, WEXITED | WNOHANG | WNOWAIT)) {
      if (status.si_pid == pid) {
        if (status.si_code == CLD_EXITED)
          code = status.si_status;
        break;
      }
    } else if (errno != EINTR) {
      perror("waitid");
      code = 125;
      break;
    }
    usleep(100000);
  }
  kill(-pid, SIGKILL);
  kill(pid, SIGKILL);
  while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
  return stopping ? 130 : code;
}
