#define _POSIX_C_SOURCE 200809L
#include "touchpad-settings.h"
#include "../ui/collection.h"
#include "../ui/controls.h"
#include "keyboard.h"
#include "strings.h"
#include "../ui/surface.h"
#include "touchpad.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef TOUCHPAD_SETTINGS_DIR
#define TOUCHPAD_SETTINGS_DIR "/etc/agenticos"
#endif
#define TOUCHPAD_SETTINGS_FILE TOUCHPAD_SETTINGS_DIR "/touchpad.conf"

enum { RESET_TOUCHPAD = 4, TOUCHPAD_CONTROLS };
static const struct {
  const char *command;
  unsigned title, flag;
} controls[RESET_TOUCHPAD] = {
  {"tap",T_touchpad_tap,TOUCHPAD_TAP},
  {"secondary",T_touchpad_secondary,TOUCHPAD_SECONDARY},
  {"typing-guard",T_touchpad_typing_guard,TOUCHPAD_TYPING_GUARD},
  {"workspace-swipe",T_touchpad_workspace_swipe,TOUCHPAD_WORKSPACE_SWIPE},
};
static unsigned preferences = TOUCHPAD_DEFAULT_PREFERENCES, devices, swipe_devices, focus;
static bool save_failed;

unsigned touchpad_preferences(void) { return preferences; }

void touchpad_settings_devices(unsigned count,unsigned swipe_count) {
  if (devices == count && swipe_devices == swipe_count) return;
  devices = count;
  swipe_devices = swipe_count;
  desktop_invalidate();
}

void touchpad_settings_load(void) {
  preferences = TOUCHPAD_DEFAULT_PREFERENCES;
  save_failed = false;
  int fd = open(TOUCHPAD_SETTINGS_FILE,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
  if (fd < 0) return;
  struct stat info;
  char data[11];
  if (!fstat(fd,&info) && S_ISREG(info.st_mode) && (info.st_size == 9 || info.st_size == sizeof data) &&
      read(fd,data,sizeof data) == info.st_size && data[info.st_size-1] == '\n') {
    bool legacy = info.st_size == 9;
    bool valid = !memcmp(data,legacy ? "v1\t" : "v2\t",3);
    unsigned loaded = legacy ? TOUCHPAD_DEFAULT_PREFERENCES & TOUCHPAD_WORKSPACE_SWIPE : 0;
    unsigned count = legacy ? RESET_TOUCHPAD-1 : RESET_TOUCHPAD;
    for (unsigned i=0;i<count && valid;++i) {
      char value = data[3+2*i];
      valid = (value == '0' || value == '1') && (i+1 == count || data[4+2*i] == '\t');
      if (value == '1') loaded |= controls[i].flag;
    }
    if (valid) preferences = loaded;
  }
  close(fd);
}

static bool save_settings(unsigned next) {
  if (next == preferences && !save_failed) return true;
  int dir = open(TOUCHPAD_SETTINGS_DIR,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  bool renamed = false, durable = false;
  if (dir >= 0) {
    char staging[] = TOUCHPAD_SETTINGS_DIR "/.touchpad.XXXXXX";
    int fd = mkstemp(staging);
    if (fd >= 0) {
      bool written = dprintf(fd,"v2\t%d\t%d\t%d\t%d\n",!!(next&TOUCHPAD_TAP),!!(next&TOUCHPAD_SECONDARY),
                             !!(next&TOUCHPAD_TYPING_GUARD),!!(next&TOUCHPAD_WORKSPACE_SWIPE)) == 11 && !fsync(fd);
      if (!close(fd) && written) renamed = rename(staging,TOUCHPAD_SETTINGS_FILE) == 0;
      if (!renamed) unlink(staging);
    }
    durable = renamed && !fsync(dir);
    close(dir);
  }
  if (renamed) preferences = next;
  save_failed = !durable;
  desktop_invalidate();
  return durable;
}

static const char *change_settings(const char *request) {
  if (!strcmp(request,"status")) return NULL;
  if (!strcmp(request,"reset")) return save_settings(TOUCHPAD_DEFAULT_PREFERENCES) ? NULL : "save";
  const char *value = strchr(request,'\t');
  if (!value || (strcmp(value+1,"on") && strcmp(value+1,"off"))) return "invalid";
  for (unsigned i=0; i<RESET_TOUCHPAD; ++i) {
    size_t length = (size_t)(value-request);
    if (strlen(controls[i].command) != length || memcmp(request,controls[i].command,length))
      continue;
    unsigned flag = controls[i].flag;
    unsigned next = !strcmp(value+1,"on") ? preferences|flag : preferences&~flag;
    return save_settings(next) ? NULL : "save";
  }
  return "invalid";
}

size_t touchpad_settings_request(const char *request,char *reply,size_t capacity) {
  bool extended = !strncmp(request,"v2\t",3);
  const char *error = change_settings(request+(extended ? 3 : 0));
  int n;
  if (error) n = snprintf(reply,capacity,"E\t%s\n",error);
  else if (extended)
    n = snprintf(reply,capacity,"v2\t%d\t%d\t%d\t%d\t%u\t%u\n",!!(preferences&TOUCHPAD_TAP),
                 !!(preferences&TOUCHPAD_SECONDARY),!!(preferences&TOUCHPAD_TYPING_GUARD),
                 !!(preferences&TOUCHPAD_WORKSPACE_SWIPE),devices,swipe_devices);
  else n = snprintf(reply,capacity,"v1\t%d\t%d\t%d\t%u\n",!!(preferences&TOUCHPAD_TAP),
                    !!(preferences&TOUCHPAD_SECONDARY),!!(preferences&TOUCHPAD_TYPING_GUARD),devices);
  return n > 0 && (size_t)n < capacity ? (size_t)n : 0;
}

static struct ControlRect control_box(unsigned control,int width) {
  return (struct ControlRect){20,control == RESET_TOUCHPAD ? 208 : 14+(int)control*46,width-40,36};
}

static void activate(unsigned control) {
  save_settings(control == RESET_TOUCHPAD ? TOUCHPAD_DEFAULT_PREFERENCES : preferences^controls[control].flag);
}

void touchpad_settings_panel_open(void) { focus = 0; }

void touchpad_settings_panel_draw(int width,bool focused) {
  for (unsigned i=0; i<RESET_TOUCHPAD; ++i) {
    struct ControlRect box = control_box(i,width);
    control_switch_row(box,tr(controls[i].title),(preferences&controls[i].flag) != 0,focused && focus == i);
    control_hint(box,controls[i].title);
  }
  struct ControlRect reset = control_box(RESET_TOUCHPAD,width);
  if (focused && focus == RESET_TOUCHPAD) control_focus_outline(reset);
  control_action(reset.x,reset.y,reset.w,IC_RELOAD,tr(T_mouse_reset),false);
  unsigned description = save_failed ? T_touchpad_save_failed : !devices ? T_touchpad_not_detected :
                         !swipe_devices ? T_touchpad_swipe_requires_contacts : T_touchpad_swipe_horizontal;
  row_label(20,250,width-40,22,tr(description),DIM,1,false);
  if (description == T_touchpad_swipe_horizontal)
    row_label(20,272,width-40,22,tr(T_touchpad_swipe_vertical),DIM,1,false);
}

void touchpad_settings_panel_tap(int x,int y,int width) {
  for (unsigned i=0; i<TOUCHPAD_CONTROLS; ++i)
    if (control_contains(control_box(i,width),x,y)) {
      focus = i;
      activate(i);
      desktop_invalidate();
      return;
    }
}

void touchpad_settings_panel_key(unsigned key,bool reverse) {
  if (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE) activate(focus);
  else if (key == KEY_TAB || key == KEY_UP || key == KEY_DOWN) {
    bool back = key == KEY_UP || (key == KEY_TAB && reverse);
    focus = (focus+(back ? TOUCHPAD_CONTROLS-1 : 1))%TOUCHPAD_CONTROLS;
  } else return;
  desktop_invalidate();
}
