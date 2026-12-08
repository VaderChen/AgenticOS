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
#define WARMTH_CONFIG DISPLAY_COLOR_DIR "/night-light.conf"

static const struct { const char *name; unsigned caption; } filters[COLOR_FILTER_COUNT] = {
  [COLOR_FILTER_OFF] = {"off",T_display_color_off},
  [COLOR_FILTER_GRAYSCALE] = {"grayscale",T_display_color_grayscale},
  [COLOR_FILTER_INVERT] = {"invert",T_display_color_invert},
  [COLOR_FILTER_GRAYSCALE_INVERT] = {"grayscale-invert",T_display_color_grayscale_invert},
};
static enum DisplayColorFilter mode, preferred = COLOR_FILTER_GRAYSCALE;
static unsigned focus;
static bool save_failed;
static struct {
  bool enabled, save_failed;
  unsigned strength, preview, focus;
} night_light = {.strength=50};

static enum DisplayColorFilter lookup(const char *name) {
  for (int i = 0; i < COLOR_FILTER_COUNT; ++i)
    if (!strcmp(name,filters[i].name)) return (enum DisplayColorFilter)i;
  return COLOR_FILTER_COUNT;
}

static bool read_preference(const char *path,char *data,size_t capacity) {
  int fd = open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
  if (fd < 0) return false;
  bool valid = false;
  struct stat info;
  if (!fstat(fd,&info) && S_ISREG(info.st_mode) && info.st_size > 4 && info.st_size < (off_t)capacity) {
    ssize_t count = read(fd,data,capacity);
    if (count == info.st_size && data[count-1] == '\n' &&
        !memchr(data,0,(size_t)count) && !memcmp(data,"v1\t",3)) {
      data[count-1] = 0;
      valid = true;
    }
  }
  close(fd);
  return valid;
}

static bool save_preference(const char *path,const char *data,bool *renamed) {
  int dir = open(DISPLAY_COLOR_DIR,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  *renamed = false;
  if (dir < 0) return false;
  char staging[] = DISPLAY_COLOR_DIR "/.display-color.XXXXXX";
  int fd = mkstemp(staging);
  if (fd >= 0) {
    size_t bytes = strlen(data);
    bool written = write(fd,data,bytes) == (ssize_t)bytes && !fsync(fd);
    if (!close(fd) && written) *renamed = !rename(staging,path);
    if (!*renamed) unlink(staging);
  }
  bool durable = *renamed && !fsync(dir);
  close(dir);
  return durable;
}

void display_color_load(void) {
  mode = COLOR_FILTER_OFF;
  preferred = COLOR_FILTER_GRAYSCALE;
  save_failed = false;
  char data[64], *tab;
  if (!read_preference(COLOR_CONFIG,data,sizeof data) || !(tab = strchr(data+3,'\t'))) return;
  *tab++ = 0;
  enum DisplayColorFilter active = lookup(data+3), last = lookup(tab);
  if (last > COLOR_FILTER_OFF && last < COLOR_FILTER_COUNT &&
      (active == COLOR_FILTER_OFF || active == last)) {
    mode = active;
    preferred = last;
  }
}

enum DisplayColorFilter display_color_mode(void) { return mode; }

static bool change(enum DisplayColorFilter next) {
  if (next == mode && !save_failed) return true;
  enum DisplayColorFilter last = next == COLOR_FILTER_OFF ? preferred : next;
  char data[64];
  snprintf(data,sizeof data,"v1\t%s\t%s\n",filters[next].name,filters[last].name);
  bool renamed;
  bool durable = save_preference(COLOR_CONFIG,data,&renamed);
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

static unsigned parse_strength(const char *value) {
  size_t digits = strlen(value);
  if (!digits || digits > 3 || strspn(value,"0123456789") != digits) return 0;
  unsigned strength = (unsigned)atoi(value);
  return strength <= 100 ? strength : 0;
}

void night_light_load(void) {
  night_light.strength = 50;
  night_light.enabled = night_light.save_failed = false;
  night_light.preview = 0;
  char data[16];
  if (!read_preference(WARMTH_CONFIG,data,sizeof data) ||
      (data[3]!='0' && data[3]!='1') || data[4]!='\t') return;
  unsigned strength = parse_strength(data+5);
  if (!strength) return;
  night_light.enabled = data[3]=='1';
  night_light.strength = strength;
}

bool night_light_enabled(void) { return night_light.enabled; }

static unsigned shown_strength(void) {
  return night_light.preview ? night_light.preview : night_light.strength;
}

uint32_t display_output_colors(void) {
  return graphics_color_flags(mode,night_light.enabled ? shown_strength() : 0);
}

static bool save_night_light(bool enabled,unsigned strength) {
  bool preview = night_light.preview != 0;
  night_light.preview = 0;
  if (enabled == night_light.enabled && strength == night_light.strength && !night_light.save_failed) {
    if (preview) desktop_invalidate();
    return true;
  }
  char data[16];
  snprintf(data,sizeof data,"v1\t%u\t%u\n",(unsigned)enabled,strength);
  bool renamed;
  bool durable = save_preference(WARMTH_CONFIG,data,&renamed);
  if (renamed) {
    night_light.enabled = enabled;
    night_light.strength = strength;
  }
  night_light.save_failed = !durable;
  desktop_invalidate();
  return durable;
}

static size_t night_light_request(const char *request,char *reply,size_t capacity) {
  const char *error = NULL;
  if (!strcmp(request,"on") || !strcmp(request,"off")) {
    if (!save_night_light(request[1]=='n',night_light.strength)) error = "save";
  } else if (!strncmp(request,"set\t",4)) {
    unsigned strength = parse_strength(request+4);
    if (!strength) error = "invalid";
    else if (!save_night_light(night_light.enabled,strength)) error = "save";
  } else if (strcmp(request,"status")) error = "invalid";
  int n = error ? snprintf(reply,capacity,"E\t%s\n",error) :
                  snprintf(reply,capacity,"v1\t%u\t%u\n",(unsigned)night_light.enabled,night_light.strength);
  return n > 0 && (size_t)n < capacity ? (size_t)n : 0;
}

size_t display_color_request(const char *request,char *reply,size_t capacity) {
  if (!strncmp(request,"night\t",6)) return night_light_request(request+6,reply,capacity);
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
  if (i == BACK) return (struct ControlRect){14,8,40,36};
  return (struct ControlRect){24,85+(int)i*42,width-48,36};
}

void display_color_panel_open(void) { focus = mode; }

void display_color_panel_draw(int width) {
  row_label(66,8,width-80,36,tr(T_display_color_filters),INK,1,false);
  control_card(14,56,width-28,201);
  for (unsigned i = 0; i < CHOICES; ++i) {
    struct ControlRect r = choice_rect(i,width);
    if (focus == i) rounded(r.x-2,r.y-2,r.w+4,r.h+4,CONTROL_RADIUS,ACCENT);
    if (i == BACK) control_icon_action(r,IC_BACK,T_back,false);
    else {
      button(r.x,r.y,r.w,tr(filters[i].caption),i == mode);
      if (i == mode) linux_icon(IC_CHECK,r.x+r.w-26,r.y+10,16,PAPER,0);
    }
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

enum { NIGHT_SWITCH, NIGHT_STRENGTH, NIGHT_BACK, NIGHT_CONTROLS };
static struct ControlRect night_switch(int width) {
  return (struct ControlRect){14,56,width-28,42};
}
static struct ControlRect night_slider(int width) {
  return (struct ControlRect){14,110,width-28,77};
}
static struct ControlRect night_track(int width) {
  struct ControlRect card = night_slider(width);
  return (struct ControlRect){card.x+18,card.y+33,card.w-36,36};
}

void night_light_panel_open(void) {
  night_light.preview = 0;
  night_light.focus = NIGHT_SWITCH;
}

void night_light_panel_draw(int width,bool focused) {
  struct ControlRect back = choice_rect(BACK,width);
  if (focused && night_light.focus == NIGHT_BACK) control_focus_outline(back);
  control_icon_action(back,IC_BACK,T_back,false);
  row_label(66,8,width-80,36,tr(T_night_light),INK,1,false);
  control_switch_row(night_switch(width),tr(T_night_light),night_light.enabled,
                     focused && night_light.focus == NIGHT_SWITCH);
  struct ControlRect card = night_slider(width), track = night_track(width);
  if (focused && night_light.focus == NIGHT_STRENGTH) control_focus_outline(card);
  control_card(card.x,card.y,card.w,card.h);
  char percent[8];
  unsigned strength = shown_strength();
  snprintf(percent,sizeof percent,"%u%%",strength);
  row_label(card.x+12,card.y+4,card.w-70,29,tr(T_night_light_strength),INK,1,false);
  row_label(card.x+card.w-58,card.y+4,48,29,percent,DIM,1,true);
  int fill = (track.w*(int)(strength-1)+49)/99;
  int y = track.y+15;
  rounded(track.x,y,track.w,6,3,LINE);
  if (fill) rounded(track.x,y,fill,6,3,ACCENT);
  rounded(track.x+fill-8,y-5,16,16,8,ACCENT);
  if (night_light.save_failed)
    row_label(18,197,width-36,30,tr(T_night_light_save_failed),DIM,1,false);
}

static void preview_strength(int x,int width) {
  struct ControlRect track = night_track(width);
  if (track.w <= 0) return;
  int offset = x-track.x;
  if (offset < 0) offset = 0;
  if (offset > track.w) offset = track.w;
  unsigned strength = (unsigned)(1+(offset*99+track.w/2)/track.w);
  if (strength != night_light.preview) {
    night_light.preview = strength;
    desktop_invalidate();
  }
}

bool night_light_panel_motion(int x,int width,bool down,bool focused) {
  if (!night_light.preview) return false;
  if (!focused) {
    night_light.preview = 0;
    desktop_invalidate();
  } else {
    preview_strength(x,width);
    if (!down) save_night_light(night_light.enabled,night_light.preview);
  }
  return true;
}

bool night_light_panel_tap(int x,int y,int width) {
  if (control_contains(choice_rect(BACK,width),x,y)) return false;
  if (control_contains(night_switch(width),x,y)) {
    night_light.focus = NIGHT_SWITCH;
    save_night_light(!night_light.enabled,night_light.strength);
  } else if (control_contains(night_slider(width),x,y)) {
    night_light.focus = NIGHT_STRENGTH;
    preview_strength(x,width);
  }
  return true;
}

bool night_light_panel_key(unsigned key,bool reverse) {
  bool enter = key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE;
  if (key == KEY_ESCAPE || (enter && night_light.focus == NIGHT_BACK)) {
    night_light_panel_motion(0,0,false,false);
    return false;
  }
  if (key == KEY_TAB) {
    night_light.focus = (night_light.focus+(reverse ? NIGHT_CONTROLS-1 : 1))%NIGHT_CONTROLS;
    desktop_invalidate();
  } else if (enter && night_light.focus == NIGHT_SWITCH) {
    save_night_light(!night_light.enabled,night_light.strength);
  } else if (night_light.focus == NIGHT_STRENGTH) {
    int level = (int)shown_strength();
    switch (key) {
    case KEY_HOME: level = 1; break;
    case KEY_END: level = 100; break;
    case KEY_DOWN: case KEY_LEFT: level -= 5; break;
    case KEY_UP: case KEY_RIGHT: level += 5; break;
    default: return true;
    }
    save_night_light(night_light.enabled,(unsigned)(level < 1 ? 1 : level > 100 ? 100 : level));
  }
  return true;
}
