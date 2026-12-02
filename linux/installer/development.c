#define _POSIX_C_SOURCE 200809L
#include "development.h"
#include "../controls.h"
#include "../surface.h"
#include "strings.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

enum State { CHECKING, MISSING, INSTALLING, READY, FAILED };
static enum State state;
static pid_t worker;
static int progress_fd=-1, percent=-1;
static char partial[96];
static size_t used;

static void start(bool install) {
  if (worker>0) return;
  state=FAILED;
  int pipefd[2];
  if (pipe(pipefd)<0) return;
  if (fcntl(pipefd[0],F_SETFL,O_NONBLOCK)<0) {
    close(pipefd[0]); close(pipefd[1]); return;
  }
  pid_t pid=fork();
  if (!pid) {
    close(pipefd[0]);
    if (dup2(pipefd[1],3)<0) _exit(126);
    if (pipefd[1]!=3) close(pipefd[1]);
    const char *cmd="/usr/local/bin/agenticos-dev";
    if (install) execl(cmd,"agenticos-dev","--install","--progress-fd","3",(char*)NULL);
    else execl(cmd,"agenticos-dev","--status",(char*)NULL);
    _exit(127);
  }
  close(pipefd[1]);
  if (pid<0) { close(pipefd[0]); return; }
  progress_fd=pipefd[0]; worker=pid; used=0; percent=-1;
  state=install?INSTALLING:CHECKING;
  desktop_invalidate();
}
void development_open(void) { start(false); }
static void read_progress(void) {
  char bytes[4096];
  ssize_t size;
  while ((size=read(progress_fd,bytes,sizeof bytes))>0) {
    for (ssize_t i=0;i<size;++i) {
      if (bytes[i]!='\n') {
        if (used+1<sizeof partial) partial[used++]=bytes[i];
        continue;
      }
      partial[used]=0; used=0;
      unsigned long long done,total;
      if (sscanf(partial,"%llu/%llu",&done,&total)==2 && total && done<=total)
        percent=(int)(100.0*(double)done/(double)total);
    }
  }
}
void development_poll(void) {
  if (worker<=0) return;
  int before=percent;
  read_progress();
  int status;
  pid_t result=waitpid(worker,&status,WNOHANG);
  if (result==worker || (result<0 && errno==ECHILD)) {
    close(progress_fd); progress_fd=-1; worker=0;
    if (result>0 && WIFEXITED(status) && !WEXITSTATUS(status)) state=READY;
    else if (result>0 && state==CHECKING && WIFEXITED(status) && WEXITSTATUS(status)==1) state=MISSING;
    else state=FAILED;
  } else if (percent==before) return;
  if (window_get(WIN_DEVELOPMENT)->open) desktop_invalidate();
}
void development_draw(int w,int h) {
  control_card(8,8,w-16,h-68);
  label(24,22,tr(T_dev_compilers),INK,1,w-20);
  unsigned msg=state==READY?T_dev_installed:state==FAILED?T_dev_failed:state==MISSING?T_dev_missing:T_dev_busy;
  if (state!=CHECKING) wrap(24,57,w-24,tr(msg),52,h-74,DIM);
  if (state==READY) wrap(24,96,w-24,tr(T_dev_ready),88,h-74,INK);
  if (worker>0) linux_activity(w-56,22,ACCENT);
  if (state==INSTALLING && percent>=0) {
    char text[12]; snprintf(text,sizeof text,"%d%%",percent);
    label(24,97,text,INK,1,w-20);
    int full=w-50, fill=full*percent/100;
    rounded(24,128,full,8,4,LINE);
    if (fill) rounded(24,128,fill,8,fill<8?fill/2:4,ACCENT);
  }
  if (state==MISSING || state==FAILED)
    control_action(w-180,h-48,168,IC_INSTALL,tr(T_install),true);
}
void development_tap(int x,int y,int w,int h) {
  if ((state==MISSING || state==FAILED) && x>=w-180 && x<w-12 && y>=h-48 && y<h-12) start(true);
}
bool development_key(unsigned key,bool down) {
  if (down && key==KEY_ESCAPE) window_close(WIN_DEVELOPMENT);
  if (down && key==KEY_F5) development_open();
  if (down && (key==KEY_ENTER || key==KEY_KP_ENTER) && (state==MISSING || state==FAILED)) start(true);
  return true;
}
