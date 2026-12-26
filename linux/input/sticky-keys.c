#define _POSIX_C_SOURCE 200809L
#include "sticky-keys.h"
#include "../ui/collection.h"
#include "../ui/controls.h"
#include "keyboard.h"
#include "strings.h"
#include "../ui/surface.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef STICKY_KEYS_DIR
#define STICKY_KEYS_DIR "/etc/agenticos"
#endif
#define STICKY_KEYS_FILE STICKY_KEYS_DIR "/sticky-keys.conf"

static bool enabled, include_shift, save_error, shift_focus;

bool sticky_keys_enabled(void) { return enabled; }
bool sticky_keys_shift(void) { return include_shift; }

void sticky_keys_load(void) {
  enabled = include_shift = save_error = false;
  linux_reset_sticky_keys();
  int fd = open(STICKY_KEYS_FILE,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
  if (fd < 0) return;
  struct stat info;
  char entry[8];
  if (!fstat(fd,&info) && S_ISREG(info.st_mode) && info.st_size == 7 && read(fd,entry,sizeof entry) == 7 &&
      !memcmp(entry,"v1\t",3) && entry[4] == '\t' && entry[6] == '\n' &&
      (entry[3] == '0' || entry[3] == '1') && (entry[5] == '0' || entry[5] == '1')) {
    enabled = entry[3] == '1';
    include_shift = entry[5] == '1';
  }
  close(fd);
}

static bool save(bool next_enabled,bool next_shift) {
  if (enabled == next_enabled && include_shift == next_shift && !save_error) return true;
  int dir = open(STICKY_KEYS_DIR,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  bool renamed = false, durable = false;
  if (dir >= 0) {
    char temp[] = STICKY_KEYS_DIR "/.sticky-keys.XXXXXX";
    int fd = mkstemp(temp);
    if (fd >= 0) {
      bool written = dprintf(fd,"v1\t%u\t%u\n",(unsigned)next_enabled,(unsigned)next_shift) == 7 && !fsync(fd);
      if (!close(fd) && written) renamed = !rename(temp,STICKY_KEYS_FILE);
      if (!renamed) unlink(temp);
    }
    durable = renamed && !fsync(dir);
    close(dir);
  }
  if (renamed) {
    enabled = next_enabled;
    include_shift = next_shift;
    linux_reset_sticky_keys();
  }
  save_error = !durable;
  desktop_invalidate();
  return durable;
}

size_t sticky_keys_request(const char *request,char *reply,size_t capacity) {
  bool valid = true, persisted = true;
  if (!strcmp(request,"on") || !strcmp(request,"off")) persisted = save(!strcmp(request,"on"),include_shift);
  else if (!strcmp(request,"shift\ton") || !strcmp(request,"shift\toff")) persisted = save(enabled,!strcmp(request+6,"on"));
  else valid = !strcmp(request,"status");
  int n;
  if (!valid) n = snprintf(reply,capacity,"E\tinvalid\n");
  else if (!persisted) n = snprintf(reply,capacity,"E\tsave\n");
  else n = snprintf(reply,capacity,"v1\t%u\t%u\n",(unsigned)enabled,(unsigned)include_shift);
  return n > 0 && (size_t)n < capacity ? (size_t)n : 0;
}

static struct ControlRect control(bool shift,int width) {
  return (struct ControlRect){12,shift ? 66 : 12,width-24,44};
}

void sticky_keys_panel_open(void) { shift_focus = false; }

void sticky_keys_panel_draw(int width,bool focused) {
  control_switch_row(control(false,width),tr(T_sticky_keys_title),enabled,focused && !shift_focus);
  control_switch_row(control(true,width),tr(T_sticky_keys_include_shift),include_shift,focused && shift_focus);
  row_label(17,114,width-34,29,tr(T_sticky_keys_hint),DIM,1,false);
  row_label(17,143,width-34,27,tr(T_sticky_keys_lock_hint),DIM,1,false);
  if (save_error) row_label(17,175,width-34,25,tr(T_sticky_keys_save_failed),DIM,1,false);
}

void sticky_keys_panel_tap(int x,int y,int width) {
  if (control_contains(control(false,width),x,y)) shift_focus = false;
  else if (control_contains(control(true,width),x,y)) shift_focus = true;
  else return;
  if (shift_focus) save(enabled,!include_shift);
  else save(!enabled,include_shift);
  desktop_invalidate();
}

void sticky_keys_panel_key(unsigned key) {
  if (key == KEY_TAB || key == KEY_UP || key == KEY_DOWN) shift_focus = !shift_focus;
  else if (key == KEY_SPACE || key == KEY_ENTER || key == KEY_KP_ENTER) {
    if (shift_focus) save(enabled,!include_shift);
    else save(!enabled,include_shift);
  } else return;
  desktop_invalidate();
}
