#pragma once
#include <stdbool.h>
#include <sys/types.h>

struct PackageTask {
  pid_t worker;
  int fd, percent;
  unsigned used;
  char line[96];
};

bool package_task_start(struct PackageTask *task,const char *command,char *const args[]);
bool package_task_poll(struct PackageTask *task,int *exit_code);
