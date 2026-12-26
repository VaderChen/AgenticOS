#define _POSIX_C_SOURCE 200809L
#include "development.h"
#include "package-task.h"
#include "../ui/collection.h"
#include "../ui/controls.h"
#include "../files/files-view.h"
#include "../ui/surface.h"
#include "strings.h"
#include <stdio.h>
#include <unistd.h>

enum State { CHECKING, MISSING, INSTALLING, READY, FAILED };
static enum State state;
static struct PackageTask task;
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
static struct ControlRect page_button(bool show_samples) {
  return (struct ControlRect){12+48*show_samples,8,40,36};
}

static void start(bool install) {
  if (task.worker > 0) return;
  char *install_args[] = {"agenticos-dev","--install","--progress-fd","3",NULL};
  char *status_args[] = {"agenticos-dev","--status",NULL};
  state = package_task_start(&task,"/usr/local/bin/agenticos-dev",install ? install_args : status_args)
         ? (install ? INSTALLING : CHECKING) : FAILED;
  desktop_invalidate();
}
void development_open(void) { select_page(false); start(false); }
void development_poll(void) {
  int before = task.percent, exit_code;
  if (package_task_poll(&task,&exit_code))
    state = exit_code == 0 ? READY : state == CHECKING && exit_code == 1 ? MISSING : FAILED;
  else if (task.percent == before) return;
  if (window_get(WIN_DEVELOPMENT)->open) desktop_invalidate();
}
void development_draw(int w,int h) {
  control_icon_action(page_button(false),IC_CONSOLE,T_dev_toolchain,!samples);
  control_icon_action(page_button(true),IC_FILE,T_dev_samples,samples);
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
  if (task.worker>0) linux_activity(w-56,66,ACCENT);
  if (state==INSTALLING && task.percent>=0) {
    char text[12]; snprintf(text,sizeof text,"%d%%",task.percent);
    label(24,141,text,INK,1,w-20);
    int full=w-50, fill=full*task.percent/100;
    rounded(24,172,full,8,4,LINE);
    if (fill) rounded(24,172,fill,8,fill<8?fill/2:4,ACCENT);
  }
  if (state==MISSING || state==FAILED)
    control_action(w-180,h-48,168,IC_INSTALL,tr(T_install),true);
}
void development_tap(int x,int y,int w,int h) {
  if (control_contains(page_button(false),x,y)) { select_page(false); return; }
  if (control_contains(page_button(true),x,y)) { select_page(true); return; }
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
