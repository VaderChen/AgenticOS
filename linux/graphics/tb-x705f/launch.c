#define _GNU_SOURCE
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <unistd.h>
int main(int argc, char **argv) {
  if (argc != 2 && argc != 4)
    return 2;
  if (unshare(CLONE_NEWNS) ||
      mount(NULL, "/vendor", NULL, MS_REC | MS_PRIVATE, NULL) ||
      mount("/vendor/lib64/hw/gralloc.msm8953.so",
            "/vendor/lib64/hw/gralloc.default.so", NULL, MS_BIND, NULL) ||
      prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)) {
    perror("圖形驅動轉接");
    return 1;
  }
  char *env[] = {
      "LD_LIBRARY_PATH=/system/lib64:/vendor/lib64:/vendor/lib64/egl:/vendor/"
      "lib64/hw:/system/lib64/vndk-28:/system/lib64/vndk-sp-28",
      NULL};
  execve("/opt/agenticos/graphics/tb-x705f-vulkan", argv, env);
  perror("圖形服務");
  return 1;
}
