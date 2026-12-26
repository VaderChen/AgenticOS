#define _POSIX_C_SOURCE 200809L
#include "display-motion.h"
#include "../ui/collection.h"
#include "../input/keyboard.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../webview/client.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef DISPLAY_MOTION_DIR
#define DISPLAY_MOTION_DIR "/etc/agenticos"
#endif
#define MOTION_CONFIG DISPLAY_MOTION_DIR "/display-motion.conf"

enum { STANDARD, REDUCED };
enum { MOTION_TOGGLE, BACK, CHOICES };
static const char records[2][6] = {"v1\t0\n", "v1\t1\n"};
static bool reduced, save_failed;
static unsigned focus;

void display_motion_load(void) {
  reduced = save_failed = false;
  int fd = open(MOTION_CONFIG,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
  if (fd >= 0) {
    struct stat info;
    char data[sizeof records[0]];
    if (!fstat(fd,&info) && S_ISREG(info.st_mode) && info.st_size == (off_t)(sizeof data-1) &&
        read(fd,data,sizeof data) == (ssize_t)(sizeof data-1))
      reduced = !memcmp(data,records[REDUCED],sizeof data-1);
    close(fd);
  }
  webview_set_reduced_motion(reduced);
}

bool display_motion_reduced(void) { return reduced; }

static bool change(bool next) {
  if (next == reduced && !save_failed) return true;
  int dir = open(DISPLAY_MOTION_DIR,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  bool renamed = false, durable = false;
  if (dir >= 0) {
    char staging[] = DISPLAY_MOTION_DIR "/.display-motion.XXXXXX";
    int fd = mkstemp(staging);
    if (fd >= 0) {
      size_t bytes = sizeof records[0]-1;
      bool written = write(fd,records[next],bytes) == (ssize_t)bytes && !fsync(fd);
      if (!close(fd) && written) renamed = !rename(staging,MOTION_CONFIG);
      if (!renamed) unlink(staging);
    }
    durable = renamed && !fsync(dir);
    close(dir);
  }
  if (renamed) {
    reduced = next;
    webview_set_reduced_motion(reduced);
  }
  save_failed = !durable;
  desktop_invalidate();
  return durable;
}

size_t display_motion_request(const char *request,char *reply,size_t capacity) {
  const char *result;
  if (!strcmp(request,"on") || !strcmp(request,"off"))
    result = change(!strcmp(request,"on")) ? records[reduced] : "E\tsave\n";
  else if (!strcmp(request,"status"))
    result = records[reduced];
  else
    result = "E\tinvalid\n";
  int n = snprintf(reply,capacity,"%s",result);
  return n > 0 && (size_t)n < capacity ? (size_t)n : 0;
}

static struct ControlRect option(unsigned choice,int width) {
  if (choice == BACK) return (struct ControlRect){14,8,40,36};
  return (struct ControlRect){24,103,width-48,36};
}

void display_motion_panel_open(void) { focus = MOTION_TOGGLE; }

void display_motion_panel_draw(int width) {
  row_label(66,8,width-80,36,tr(T_display_motion),INK,1,false);
  control_card(14,55,width-28,98);
  row_label(24,65,width-48,30,tr(T_display_motion_hint),DIM,1,false);
  for (unsigned i = 0; i < CHOICES; ++i) {
    struct ControlRect r = option(i,width);
    if (i == BACK) {
      if (focus == i) control_focus_outline(r);
      control_icon_action(r,IC_BACK,T_back,false);
    } else control_switch_row(r,tr(T_display_motion_reduced),reduced,focus == i);
  }
  if (save_failed) label(22,169,tr(T_display_motion_save_failed),DIM,1,width-22);
}

bool display_motion_panel_tap(int x,int y,int width) {
  for (unsigned i = 0; i < CHOICES; ++i) {
    if (!control_contains(option(i,width),x,y)) continue;
    if (i == BACK) return false;
    focus = i;
    change(!reduced);
    break;
  }
  return true;
}

bool display_motion_panel_key(unsigned key,bool reverse) {
  bool activate = key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE;
  if (key == KEY_ESCAPE || (activate && focus == BACK)) return false;
  if (activate) change(!reduced);
  else if (key == KEY_LEFT || key == KEY_UP || key == KEY_RIGHT || key == KEY_DOWN || key == KEY_TAB) {
    bool back = key == KEY_LEFT || key == KEY_UP || (key == KEY_TAB && reverse);
    focus = (focus+(back ? CHOICES-1 : 1))%CHOICES;
    desktop_invalidate();
  }
  return true;
}
