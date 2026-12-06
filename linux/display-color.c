#define _POSIX_C_SOURCE 200809L
#include "display-color.h"
#include "collection.h"
#include "keyboard.h"
#include "strings.h"
#include "surface.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef DISPLAY_COLOR_DIR
#define DISPLAY_COLOR_DIR "/etc/agenticos"
#endif
#define COLOR_CONFIG DISPLAY_COLOR_DIR "/display-color.conf"

static const struct { const char *name; unsigned caption; } filters[COLOR_FILTER_COUNT] = {
  [COLOR_FILTER_OFF] = {"off",T_display_color_off},
  [COLOR_FILTER_GRAYSCALE] = {"grayscale",T_display_color_grayscale},
  [COLOR_FILTER_INVERT] = {"invert",T_display_color_invert},
  [COLOR_FILTER_GRAYSCALE_INVERT] = {"grayscale-invert",T_display_color_grayscale_invert},
};
static enum DisplayColorFilter mode, preferred = COLOR_FILTER_GRAYSCALE;
static unsigned focus;
static bool save_failed;

static enum DisplayColorFilter lookup(const char *name) {
  for (int i = 0; i < COLOR_FILTER_COUNT; ++i)
    if (!strcmp(name,filters[i].name)) return (enum DisplayColorFilter)i;
  return COLOR_FILTER_COUNT;
}

void display_color_load(void) {
  mode = COLOR_FILTER_OFF;
  preferred = COLOR_FILTER_GRAYSCALE;
  save_failed = false;
  int fd = open(COLOR_CONFIG,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
  if (fd < 0) return;
  struct stat info;
  char data[64];
  if (!fstat(fd,&info) && S_ISREG(info.st_mode) && info.st_size > 0 && info.st_size < (off_t)sizeof data) {
    ssize_t count = read(fd,data,sizeof data);
    if (count == info.st_size && data[count-1] == '\n' && !memchr(data,0,(size_t)count) &&
        count > 4 && !memcmp(data,"v1\t",3)) {
      data[count-1] = 0;
      char *tab = strchr(data+3,'\t');
      if (tab) {
        *tab++ = 0;
        enum DisplayColorFilter active = lookup(data+3), last = lookup(tab);
        if (last > COLOR_FILTER_OFF && last < COLOR_FILTER_COUNT &&
            (active == COLOR_FILTER_OFF || active == last)) {
          mode = active;
          preferred = last;
        }
      }
    }
  }
  close(fd);
}

enum DisplayColorFilter display_color_mode(void) { return mode; }

static bool change(enum DisplayColorFilter next) {
  if (next == mode && !save_failed) return true;
  enum DisplayColorFilter last = next == COLOR_FILTER_OFF ? preferred : next;
  int dir = open(DISPLAY_COLOR_DIR,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  bool renamed = false, durable = false;
  if (dir >= 0) {
    char staging[] = DISPLAY_COLOR_DIR "/.display-color.XXXXXX";
    int fd = mkstemp(staging);
    if (fd >= 0) {
      bool written = dprintf(fd,"v1\t%s\t%s\n",filters[next].name,filters[last].name) > 0 && !fsync(fd);
      if (!close(fd) && written) renamed = !rename(staging,COLOR_CONFIG);
      if (!renamed) unlink(staging);
    }
    durable = renamed && !fsync(dir);
    close(dir);
  }
  if (renamed) {
    mode = next;
    preferred = last;
  }
  save_failed = !durable;
  desktop_invalidate();
  return durable;
}

bool display_color_toggle(void) {
  return change(mode == COLOR_FILTER_OFF ? preferred : COLOR_FILTER_OFF);
}

size_t display_color_request(const char *request,char *reply,size_t capacity) {
  const char *error = NULL;
  if (!strcmp(request,"toggle")) {
    if (!display_color_toggle()) error = "save";
  } else if (strncmp(request,"set\t",4) == 0) {
    enum DisplayColorFilter next = lookup(request+4);
    if (next == COLOR_FILTER_COUNT) error = "invalid";
    else if (!change(next)) error = "save";
  } else if (strcmp(request,"status")) error = "invalid";
  int n = error ? snprintf(reply,capacity,"E\t%s\n",error) :
                  snprintf(reply,capacity,"v1\t%s\t%s\n",filters[mode].name,filters[preferred].name);
  return n > 0 && (size_t)n < capacity ? (size_t)n : 0;
}

enum { BACK = COLOR_FILTER_COUNT, CHOICES };
static struct ControlRect choice_rect(unsigned i,int width) {
  if (i == BACK) return (struct ControlRect){14,8,104,36};
  return (struct ControlRect){24,85+(int)i*42,width-48,36};
}

void display_color_panel_open(void) { focus = mode; }

void display_color_panel_draw(int width) {
  label(134,17,tr(T_display_color_filters),INK,1,width-14);
  control_card(14,56,width-28,201);
  for (unsigned i = 0; i < CHOICES; ++i) {
    struct ControlRect r = choice_rect(i,width);
    if (focus == i) rounded(r.x-2,r.y-2,r.w+4,r.h+4,CONTROL_RADIUS,ACCENT);
    button(r.x,r.y,r.w,tr(i == BACK ? T_back : filters[i].caption),i == mode);
    if (i == mode) linux_icon(IC_CHECK,r.x+r.w-26,r.y+10,16,PAPER,0);
  }
  if (save_failed) label(22,275,tr(T_display_color_save_failed),DIM,1,width-22);
}

bool display_color_panel_tap(int x,int y,int width) {
  for (unsigned i = 0; i < CHOICES; ++i) {
    if (!control_contains(choice_rect(i,width),x,y)) continue;
    if (i == BACK) return false;
    focus = i;
    change((enum DisplayColorFilter)i);
    break;
  }
  return true;
}

bool display_color_panel_key(unsigned key,bool reverse) {
  bool enter = key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE;
  if (key == KEY_ESCAPE || (enter && focus == BACK)) return false;
  if (enter) change((enum DisplayColorFilter)focus);
  else if (key == KEY_LEFT || key == KEY_UP || key == KEY_RIGHT || key == KEY_DOWN || key == KEY_TAB) {
    bool back = key == KEY_LEFT || key == KEY_UP || (key == KEY_TAB && reverse);
    focus = (focus+(back ? CHOICES-1 : 1))%CHOICES;
    desktop_invalidate();
  }
  return true;
}
