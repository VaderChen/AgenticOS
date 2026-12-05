#define _POSIX_C_SOURCE 200809L
#include "development.h"
#include "../collection.h"
#include "../controls.h"
#include "../files-view.h"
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
enum { SAMPLE_COUNT = 4 };
static bool samples, sample_missing;
static int sample_focus;
static const char *const sample_dirs[SAMPLE_COUNT] = {"hello-world","webview","system-ai","cli-skill"};
static const unsigned sample_names[SAMPLE_COUNT] = {0,T_dev_sample_webview,T_dev_sample_ai,T_dev_sample_cli};

static void sample_open(int index) {
  char path[96];
  snprintf(path,sizeof path,"/opt/agenticos/sdk/samples/%s",sample_dirs[index]);
  sample_missing = access(path,R_OK|X_OK) != 0;
  if (!sample_missing) files_open_directory(path);
  desktop_invalidate();
}
static void select_page(bool show_samples) {
  samples = show_samples;
  sample_missing = false;
  desktop_invalidate();
}
static int sample_height(int h) {
  int row = (h-92)/SAMPLE_COUNT;
  return row < 46 ? row : 46;
}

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
void development_open(void) { select_page(false); start(false); }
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
  control_action(12,8,132,IC_CONSOLE,tr(T_dev_toolchain),!samples);
  control_action(152,8,122,IC_FILE,tr(T_dev_samples),samples);
  control_card(8,52,w-16,h-(samples ? 84 : 112));
  if (samples) {
    int row = sample_height(h);
    for (int i = 0; i < SAMPLE_COUNT; ++i) {
      int y = 58+i*row;
      control_row(18,y,w-36,row-3,i == sample_focus);
      linux_icon(IC_FOLDER,27,y+(row-18)/2,18,ACCENT,0);
      row_label(54,y,w-110,row-3,i ? tr(sample_names[i]) : "Hello World",INK,1,false);
      linux_icon(IC_FORWARD,w-44,y+(row-16)/2,16,DIM,0);
    }
    if (sample_missing) label(24,h-31,tr(T_dev_sample_missing),DIM,1,w-20);
    return;
  }
  label(24,66,tr(T_dev_compilers),INK,1,w-20);
  unsigned msg=state==READY?T_dev_installed:state==FAILED?T_dev_failed:state==MISSING?T_dev_missing:T_dev_busy;
  if (state!=CHECKING) wrap(24,101,w-24,tr(msg),96,h-66,DIM);
  if (state==READY) wrap(24,140,w-24,tr(T_dev_ready),132,h-66,INK);
  if (worker>0) linux_activity(w-56,66,ACCENT);
  if (state==INSTALLING && percent>=0) {
    char text[12]; snprintf(text,sizeof text,"%d%%",percent);
    label(24,141,text,INK,1,w-20);
    int full=w-50, fill=full*percent/100;
    rounded(24,172,full,8,4,LINE);
    if (fill) rounded(24,172,fill,8,fill<8?fill/2:4,ACCENT);
  }
  if (state==MISSING || state==FAILED)
    control_action(w-180,h-48,168,IC_INSTALL,tr(T_install),true);
}
void development_tap(int x,int y,int w,int h) {
  if (y >= 8 && y < 44 && x >= 12 && x < 274) {
    if (x < 144 || x >= 152) select_page(x >= 152);
    return;
  }
  if (samples) {
    int row = sample_height(h);
    if (row > 0 && x >= 18 && x < w-18 && y >= 58 && y < 58+row*SAMPLE_COUNT) {
      sample_focus = (y-58)/row;
      sample_open(sample_focus);
    }
  } else if ((state==MISSING || state==FAILED) && x>=w-180 && x<w-12 && y>=h-48 && y<h-12) start(true);
}
bool development_key(unsigned key,bool down) {
  if (!down) return true;
  if (key==KEY_ESCAPE) window_close(WIN_DEVELOPMENT);
  else if (key==KEY_TAB || key==KEY_LEFT || key==KEY_RIGHT)
    select_page(key==KEY_TAB ? !samples : key==KEY_RIGHT);
  else if (samples && (key==KEY_UP || key==KEY_DOWN)) {
    sample_focus = (sample_focus + (key==KEY_UP ? SAMPLE_COUNT-1 : 1)) % SAMPLE_COUNT;
    desktop_invalidate();
  } else if (key==KEY_F5 && !samples) start(false);
  else if (key==KEY_ENTER || key==KEY_KP_ENTER) {
    if (samples) sample_open(sample_focus);
    else if (state==MISSING || state==FAILED) start(true);
  }
  return true;
}
