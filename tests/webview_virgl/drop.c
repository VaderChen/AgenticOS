#define _GNU_SOURCE
#include <grp.h>
#include <signal.h>
#include <stdio.h>
#include <sys/prctl.h>
#include <unistd.h>

int main(int argc, char **argv) {
  if (argc < 2 || setgroups(0, NULL) || setgid(65534) || setuid(65534) ||
      prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) ||
      prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() == 1)
    return 2;
  fprintf(stderr, "QEMU_UID=%ld NO_NEW_PRIVS=%d\n", (long)getuid(),
          prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0));
  execv(argv[1], argv + 1);
  perror("QEMU");
  return 3;
}
