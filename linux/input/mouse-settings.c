#define _POSIX_C_SOURCE 200809L
#include "mouse-settings.h"
#include "mouse-keys.h"
#include "../ui/collection.h"
#include "../ui/controls.h"
#include "keyboard.h"
#include "../shell/shell-menu.h"
#include "strings.h"
#include "../ui/surface.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef MOUSE_SETTINGS_DIR
#define MOUSE_SETTINGS_DIR "/etc/agenticos"
#endif
#define MOUSE_SETTINGS_FILE MOUSE_SETTINGS_DIR "/mouse.conf"

enum { SPEED_STEP = 25, SPEED_MIN = 25, SPEED_DEFAULT = 100, SPEED_MAX = 300 };
enum MouseControl { SPEED_DOWN, SPEED_UP, SCROLL_DIRECTION, RESET_MOUSE, OPEN_MOUSE_KEYS, MOUSE_CONTROLS };

static struct {
  unsigned revision;
  int speed;
  bool natural, save_failed;
  enum MouseControl focus;
} mouse = {.speed=SPEED_DEFAULT};

static int parse_speed(const char *value,size_t length) {
  int speed = 0;
  if (!length || length > 3 || value[0] == '0') return 0;
  for (size_t i = 0; i < length; ++i) {
    if (value[i] < '0' || value[i] > '9') return 0;
    speed = speed*10+value[i]-'0';
  }
  return speed >= SPEED_MIN && speed <= SPEED_MAX && speed%SPEED_STEP == 0 ? speed : 0;
}

static bool parse_direction(const char *value,bool *natural) {
  if (!strcmp(value,"normal")) *natural = false;
  else if (!strcmp(value,"natural")) *natural = true;
  else return false;
  return true;
}

static void apply_settings(int speed,bool natural) {
  if (speed != mouse.speed) ++mouse.revision;
  mouse.speed = speed;
  mouse.natural = natural;
}

void mouse_settings_load(void) {
  apply_settings(SPEED_DEFAULT,false);
  mouse.save_failed = false;
  int fd = open(MOUSE_SETTINGS_FILE,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
  if (fd < 0) return;
  struct stat info;
  char data[32];
  if (!fstat(fd,&info) && S_ISREG(info.st_mode) && info.st_size > 4 && info.st_size < (off_t)sizeof data) {
    ssize_t count = read(fd,data,sizeof data);
    if (count == info.st_size && data[count-1] == '\n' && !memchr(data,0,(size_t)count) &&
        !memcmp(data,"v1\t",3)) {
      data[count-1] = 0;
      const char *separator = strchr(data+3,'\t');
      if (separator) {
        int speed = parse_speed(data+3,(size_t)(separator-(data+3)));
        bool natural;
        if (speed && parse_direction(separator+1,&natural)) apply_settings(speed,natural);
      }
    }
  }
  close(fd);
}

static const char *direction_name(bool natural) { return natural ? "natural" : "normal"; }

static bool save_settings(int speed,bool natural) {
  if (speed == mouse.speed && natural == mouse.natural && !mouse.save_failed) return true;
  int dir = open(MOUSE_SETTINGS_DIR,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  bool renamed = false, durable = false;
  if (dir >= 0) {
    char staging[] = MOUSE_SETTINGS_DIR "/.mouse.XXXXXX";
    int fd = mkstemp(staging);
    if (fd >= 0) {
      bool written = dprintf(fd,"v1\t%d\t%s\n",speed,direction_name(natural)) > 0 && !fsync(fd);
      if (!close(fd) && written) renamed = !rename(staging,MOUSE_SETTINGS_FILE);
      if (!renamed) unlink(staging);
    }
    durable = renamed && !fsync(dir);
    close(dir);
  }
  if (renamed) apply_settings(speed,natural);
  mouse.save_failed = !durable;
  desktop_invalidate();
  return durable;
}

static int scale_axis(int64_t raw,int *remainder,int limit) {
  /* 低速時保留不足一個像素的位移，也避免異常輸入使座標溢位。 */
  if (raw < INT32_MIN) raw = INT32_MIN;
  if (raw > INT32_MAX) raw = INT32_MAX;
  int64_t scaled = raw;
  if (mouse.speed != SPEED_DEFAULT) {
    int64_t hundredths = raw*mouse.speed+*remainder;
    scaled = hundredths/100;
    *remainder = (int)(hundredths%100);
  }
  return scaled < -limit ? -limit : scaled > limit ? limit : (int)scaled;
}

void mouse_scale_motion(struct MouseMotion *motion,int64_t raw_x,int64_t raw_y,
                        int width,int height,int *dx,int *dy) {
  if (motion->revision != mouse.revision) *motion = (struct MouseMotion){.revision=mouse.revision};
  *dx = scale_axis(raw_x,&motion->x_remainder,width);
  *dy = scale_axis(raw_y,&motion->y_remainder,height);
}

int mouse_wheel_direction(int steps) { return mouse.natural ? -steps : steps; }

size_t mouse_settings_request(const char *request,char *reply,size_t capacity) {
  if (!strncmp(request,"keys\t",5)) return mouse_keys_request(request+5,reply,capacity);
  int speed = mouse.speed;
  bool natural = mouse.natural, change = true, valid = true;
  if (!strcmp(request,"status")) change = false;
  else if (!strcmp(request,"reset")) { speed = SPEED_DEFAULT; natural = false; }
  else if (!strncmp(request,"speed\t",6)) {
    speed = parse_speed(request+6,strlen(request+6));
    valid = speed != 0;
  } else if (!strncmp(request,"scroll\t",7)) valid = parse_direction(request+7,&natural);
  else valid = false;
  int n;
  if (!valid) n = snprintf(reply,capacity,"E\tinvalid\n");
  else if (change && !save_settings(speed,natural)) n = snprintf(reply,capacity,"E\tsave\n");
  else n = snprintf(reply,capacity,"v1\t%d\t%s\n",mouse.speed,direction_name(mouse.natural));
  return n > 0 && (size_t)n < capacity ? (size_t)n : 0;
}

static struct ControlRect control_box(enum MouseControl control,int width) {
  if (control == SPEED_DOWN) return control_quick_button(width-176,49);
  if (control == SPEED_UP) return control_quick_button(width-64,49);
  if (control == SCROLL_DIRECTION) return (struct ControlRect){20,113,width-40,36};
  if (control == OPEN_MOUSE_KEYS) return control_quick_button(width-64,14);
  return (struct ControlRect){20,168,width-40,36};
}

static void step_speed(int step) {
  int speed = mouse.speed+step;
  if (speed >= SPEED_MIN && speed <= SPEED_MAX) save_settings(speed,mouse.natural);
}

static void activate(enum MouseControl control) {
  switch (control) {
  case SPEED_DOWN: step_speed(-SPEED_STEP); break;
  case SPEED_UP: step_speed(SPEED_STEP); break;
  case SCROLL_DIRECTION: save_settings(mouse.speed,!mouse.natural); break;
  case RESET_MOUSE: save_settings(SPEED_DEFAULT,false); break;
  case OPEN_MOUSE_KEYS: linux_open_panel(WIN_MOUSE_KEYS); break;
  case MOUSE_CONTROLS: break;
  }
}

void mouse_settings_panel_open(void) { mouse.focus = SPEED_DOWN; }

void mouse_settings_panel_draw(int width,bool focused) {
  control_card(12,12,width-24,88);
  row_label(24,16,width-96,32,tr(T_mouse_tracking_speed),INK,1,false);
  char value[12];
  snprintf(value,sizeof value,"%d%%",mouse.speed);
  row_label(width-129,49,58,36,value,INK,1,true);
  if (focused && mouse.focus != SCROLL_DIRECTION) control_focus_outline(control_box(mouse.focus,width));
  control_icon_action(control_box(OPEN_MOUSE_KEYS,width),IC_KEYBOARD,T_mouse_keys_title,false);
  struct ControlRect down = control_box(SPEED_DOWN,width), up = control_box(SPEED_UP,width);
  control_draw_icon(down,IC_MINIMIZE,false,mouse.speed > SPEED_MIN);
  control_draw_icon(up,IC_ADD,false,mouse.speed < SPEED_MAX);
  control_hint(down,T_mouse_slower);
  control_hint(up,T_mouse_faster);
  struct ControlRect scroll = control_box(SCROLL_DIRECTION,width);
  control_switch_row(scroll,tr(T_mouse_natural_scroll),mouse.natural,focused && mouse.focus == SCROLL_DIRECTION);
  struct ControlRect reset = control_box(RESET_MOUSE,width);
  control_action(reset.x,reset.y,reset.w,IC_RELOAD,tr(T_mouse_reset),false);
  if (mouse.save_failed) row_label(20,208,width-40,25,tr(T_mouse_save_failed),DIM,1,false);
}

void mouse_settings_panel_tap(int x,int y,int width) {
  for (enum MouseControl control = SPEED_DOWN; control < MOUSE_CONTROLS; ++control) {
    if (!control_contains(control_box(control,width),x,y)) continue;
    mouse.focus = control;
    activate(control);
    desktop_invalidate();
    break;
  }
}

void mouse_settings_panel_key(unsigned key,bool reverse) {
  if (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE) activate(mouse.focus);
  else if (mouse.focus <= SPEED_UP && key == KEY_LEFT) step_speed(-SPEED_STEP);
  else if (mouse.focus <= SPEED_UP && key == KEY_RIGHT) step_speed(SPEED_STEP);
  else if (key == KEY_TAB || key == KEY_UP || key == KEY_DOWN) {
    const bool back = key == KEY_UP || (key == KEY_TAB && reverse);
    mouse.focus = (mouse.focus+(back ? MOUSE_CONTROLS-1 : 1))%MOUSE_CONTROLS;
  } else return;
  desktop_invalidate();
}
