#define _GNU_SOURCE
#include "package-task.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

bool package_task_start(struct PackageTask *task,const char *command,char *const args[]) {
  if (task->worker > 0) return false;
  int channel[2];
  if (pipe2(channel,O_CLOEXEC)) return false;
  pid_t pid = -1;
  if (!fcntl(channel[0],F_SETFL,O_NONBLOCK)) pid = fork();
  if (!pid) {
    close(channel[0]);
    if (dup2(channel[1],3) < 0 || fcntl(3,F_SETFD,0) < 0) _exit(126);
    if (channel[1] != 3) close(channel[1]);
    if (dup2(STDERR_FILENO,STDOUT_FILENO) < 0) _exit(126);
    int input = open("/dev/null",O_RDONLY);
    if (input < 0 || dup2(input,STDIN_FILENO) < 0) _exit(126);
    if (input != STDIN_FILENO) close(input);
    /* 標準輸出沿用桌面服務的日誌，APK 進度使用獨立通道。 */
    execv(command,args);
    _exit(127);
  }
  close(channel[1]);
  if (pid < 0) { close(channel[0]); return false; }
  *task = (struct PackageTask){.worker=pid,.fd=channel[0],.percent=-1};
  return true;
}

static void read_progress(struct PackageTask *task) {
  char bytes[512];
  for (unsigned read_count = 0; read_count < 8; ++read_count) {
    ssize_t size = read(task->fd,bytes,sizeof bytes);
    if (size < 0 && errno == EINTR) continue;
    if (size <= 0) break;
    for (ssize_t i = 0; i < size; ++i) {
      if (bytes[i] != '\n') {
        if (task->used < sizeof task->line-1) task->line[task->used++] = bytes[i];
        continue;
      }
      task->line[task->used] = 0;
      task->used = 0;
      unsigned long long done, total;
      if (sscanf(task->line,"%llu/%llu",&done,&total) == 2 && total && done <= total)
        task->percent = (int)(100.0*(double)done/(double)total);
    }
  }
}

bool package_task_poll(struct PackageTask *task,int *exit_code) {
  if (task->worker <= 0) return false;
  read_progress(task);
  int status;
  pid_t result = waitpid(task->worker,&status,WNOHANG);
  if (!result || (result < 0 && errno == EINTR)) return false;
  read_progress(task);
  close(task->fd);
  task->worker = 0;
  *exit_code = result > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : 125;
  return true;
}
