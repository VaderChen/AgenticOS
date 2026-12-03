#define _GNU_SOURCE
#include <errno.h>
#include <grp.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unistd.h>

/* 裝置號來自既有核心節點。所有掛載和權限變更只存在於當次 renderer 的命名空間。
 */
#define REQUIRE(call)                                                          \
  do {                                                                         \
    if ((call) == -1) {                                                        \
      perror(#call);                                                           \
      exit(3);                                                                 \
    }                                                                          \
  } while (0)
static void gpu_node(const char *source, const char *local) {
  struct stat st;
  if (stat(source, &st)) {
    if (errno == ENOENT)
      return;
    perror(source);
    exit(3);
  }
  if (!S_ISCHR(st.st_mode))
    exit(3);
  REQUIRE(mknod(local, S_IFCHR | 0600, st.st_rdev));
  REQUIRE(chown(local, 65532, 65532));
  REQUIRE(mount(local, source, NULL, MS_BIND, NULL));
}
int main(int argc, char **argv) {
  if (argc < 2)
    return 2;
  REQUIRE(unshare(CLONE_NEWNS));
  REQUIRE(mount(NULL, "/vendor", NULL, MS_REC | MS_PRIVATE, NULL));
  REQUIRE(mount(NULL, "/dev", NULL, MS_REC | MS_PRIVATE, NULL));
  REQUIRE(
      mount(NULL, "/var/lib/agenticos-dev", NULL, MS_REC | MS_PRIVATE, NULL));
  REQUIRE(mount("tmpfs", "nodes", "tmpfs", MS_NOSUID | MS_NOEXEC,
                "size=16k,mode=0700"));
  REQUIRE(mount("/vendor/lib64/hw/gralloc.msm8953.so",
                "/vendor/lib64/hw/gralloc.default.so", NULL, MS_BIND, NULL));
  gpu_node("/dev/kgsl-3d0", "nodes/gpu");
  gpu_node("/dev/ion", "nodes/ion");
  REQUIRE(setgroups(0, NULL));
  REQUIRE(setgid(65532));
  REQUIRE(setuid(65532));
  REQUIRE(prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0));
  REQUIRE(prctl(PR_SET_PDEATHSIG, SIGTERM));
  if (getppid() == 1)
    return 3;
  printf("GPU_UID=%ld GID=%ld NO_NEW_PRIVS=%d\n", (long)getuid(),
         (long)getgid(), prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0));
  fflush(stdout);
  setenv("LD_LIBRARY_PATH",
         "./vendor:.:/system/lib64:/vendor/lib64:/vendor/lib64/egl:/vendor/"
         "lib64/hw:/system/lib64/vndk-28:/system/lib64/vndk-sp-28",
         1);
  execv(argv[1], argv + 1);
  perror("執行圖形服務");
  return 4;
}
