#define _POSIX_C_SOURCE 200809L
#include "display-color.h"
#include "../ui/collection.h"
#include "display-size.h"
#include "../ui/date-time-picker.h"
#include "../ui/font.h"
#include "../input/keyboard.h"
#include "strings.h"
#include "../ui/surface.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef DISPLAY_COLOR_DIR
#define DISPLAY_COLOR_DIR "/etc/agenticos"
#endif
#define COLOR_CONFIG DISPLAY_COLOR_DIR "/display-color.conf"
#define WARMTH_CONFIG DISPLAY_COLOR_DIR "/night-light.conf"
#define BRIGHTNESS_CONFIG DISPLAY_COLOR_DIR "/brightness.conf"
#define TEXT_CONFIG DISPLAY_COLOR_DIR "/text-size.conf"

static const struct { const char *name; unsigned caption; } filters[COLOR_FILTER_COUNT] = {
  [COLOR_FILTER_OFF] = {"off",T_display_color_off},
  [COLOR_FILTER_GRAYSCALE] = {"grayscale",T_display_color_grayscale},
  [COLOR_FILTER_INVERT] = {"invert",T_display_color_invert},
  [COLOR_FILTER_GRAYSCALE_INVERT] = {"grayscale-invert",T_display_color_grayscale_invert},
};
static enum DisplayColorFilter mode, preferred = COLOR_FILTER_GRAYSCALE;
static unsigned focus;
static bool save_failed;
enum { DAY_MINUTES = 24*60, NIGHT_DEFAULT_START = 22*60, NIGHT_DEFAULT_END = 7*60 };
struct NightLightSettings {
  bool manual, scheduled;
  unsigned strength, start, end;
};
static struct {
  struct NightLightSettings settings;
  bool active, save_failed;
  unsigned preview, focus, draft[2];
  struct DateTimePicker picker;
  bool picking;
} night_light = {.settings={false,false,50,NIGHT_DEFAULT_START,NIGHT_DEFAULT_END}};
enum { TEXT_MIN = 50, TEXT_MAX = 400, TEXT_STEP = 5 };
enum { TEXT_AUTO, TEXT_SLIDER, TEXT_BACK, TEXT_CONTROLS };
static struct {
  unsigned selected, focus, automatic, preview;
  bool save_failed;
} text_size;

static enum DisplayColorFilter lookup(const char *name) {
  for (int i = 0; i < COLOR_FILTER_COUNT; ++i)
    if (!strcmp(name,filters[i].name)) return (enum DisplayColorFilter)i;
  return COLOR_FILTER_COUNT;
}

static bool read_preference(const char *path,char *data,size_t capacity,bool allow_v2) {
  int fd = open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
  if (fd < 0) return false;
  bool valid = false;
  struct stat info;
  if (!fstat(fd,&info) && S_ISREG(info.st_mode) && info.st_size > 4 && info.st_size < (off_t)capacity) {
    ssize_t count = read(fd,data,capacity);
    if (count == info.st_size && data[count-1] == '\n' && !memchr(data,0,(size_t)count) &&
        (!memcmp(data,"v1\t",3) || (allow_v2 && !memcmp(data,"v2\t",3)))) {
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
  if (!read_preference(COLOR_CONFIG,data,sizeof data,false) || !(tab = strchr(data+3,'\t'))) return;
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

unsigned display_brightness_load(void) {
  char data[16];
  return read_preference(BRIGHTNESS_CONFIG,data,sizeof data,false) ? parse_strength(data+3) : 0;
}

bool display_brightness_save(unsigned percent) {
  if (!percent || percent > 100) return false;
  char data[16];
  snprintf(data,sizeof data,"v1\t%u\n",percent);
  bool renamed;
  return save_preference(BRIGHTNESS_CONFIG,data,&renamed);
}

static unsigned automatic_text_size(struct DesktopOutput output) {
  static const struct { unsigned width, height, percent; } sizes[] = {
    {3840,2160,150}, {2560,1440,130}, {2048,1080,125}, {1600,900,120}, {1200,760,110},
  };
  unsigned longer = output.width > output.height ? output.width : output.height;
  unsigned shorter = output.width < output.height ? output.width : output.height;
  longer /= output.density_scale;
  shorter /= output.density_scale;
  for (size_t i=0; i<sizeof sizes/sizeof *sizes; ++i)
    if (longer >= sizes[i].width && shorter >= sizes[i].height) return sizes[i].percent;
  return 100;
}

void display_text_load(struct DesktopOutput output) {
  text_size.automatic = automatic_text_size(output);
  text_size.selected = text_size.focus = text_size.preview = 0;
  text_size.save_failed = false;
  char data[16];
  if (read_preference(TEXT_CONFIG,data,sizeof data,false)) {
    const char *value = data+3;
    size_t length = strlen(value);
    if (length <= 3 && *value != '0' && strspn(value,"0123456789") == length) {
      unsigned percent = (unsigned)atoi(value);
      if (percent >= TEXT_MIN && percent <= TEXT_MAX && percent%TEXT_STEP == 0)
        text_size.selected = percent;
    }
  }
  linux_font_set_percent(text_size.selected ? text_size.selected : text_size.automatic);
}

static void choose_text_size(unsigned chosen) {
  if (chosen == text_size.selected && !text_size.save_failed) return;
  char data[16];
  snprintf(data,sizeof data,"v1\t%u\n",chosen);
  bool renamed;
  text_size.save_failed = !save_preference(TEXT_CONFIG,data,&renamed);
  if (renamed) {
    text_size.selected = chosen;
    linux_font_set_percent(chosen ? chosen : text_size.automatic);
  }
  desktop_invalidate();
}

static struct ControlRect text_auto(int width) {
  return (struct ControlRect){14,55,width-28,42};
}
static struct ControlRect text_card(int width) {
  return (struct ControlRect){14,109,width-28,88};
}
static struct ControlRect text_track(int width) {
  struct ControlRect card = text_card(width);
  return (struct ControlRect){card.x+18,card.y+39,card.w-36,36};
}

void display_text_panel_open(void) {
  text_size.preview = 0;
  text_size.focus = text_size.selected ? TEXT_SLIDER : TEXT_AUTO;
}

void display_text_panel_draw(int width,bool focused) {
  struct ControlRect back = control_quick_button(14,8);
  if (focused && text_size.focus == TEXT_BACK) control_focus_outline(back);
  control_icon_action(back,IC_BACK,T_back,false);
  row_label(66,8,width-80,36,tr(T_display_text_size),INK,1,false);
  control_switch_row(text_auto(width),tr(T_display_text_auto),!text_size.selected && !text_size.preview,
                     focused && text_size.focus == TEXT_AUTO);
  struct ControlRect card = text_card(width), track = text_track(width);
  if (focused && text_size.focus == TEXT_SLIDER) control_focus_outline(card);
  control_card(card.x,card.y,card.w,card.h);
  unsigned percent = text_size.preview ? text_size.preview : linux_font_percent();
  char current[128];
  snprintf(current,sizeof current,tr(T_display_text_current),percent);
  row_label(26,115,width-52,31,current,INK,1,false);
  int fill = (track.w*(int)(percent-TEXT_MIN)+(TEXT_MAX-TEXT_MIN)/2)/(TEXT_MAX-TEXT_MIN);
  int y = track.y+15;
  rounded(track.x,y,track.w,6,3,LINE);
  if (fill) rounded(track.x,y,fill,6,3,ACCENT);
  rounded(track.x+fill-8,y-5,16,16,8,ACCENT);
  control_hint(track,T_display_text_size);
  control_card(14,211,width-28,112);
  row_label(26,215,width-52,31,tr(T_display_text_preview),INK,1,false);
  row_label_pixels(26,250,width-52,66,tr(T_display_text_example),DIM,(15*(int)percent+50)/100,false);
  if (text_size.save_failed)
    row_label(16,330,width-32,30,tr(T_display_text_save_failed),DIM,1,false);
}

static void preview_text_size(int x,int width) {
  struct ControlRect track = text_track(width);
  if (track.w <= 0) return;
  int offset = x-track.x;
  if (offset < 0) offset = 0;
  if (offset > track.w) offset = track.w;
  int steps = (TEXT_MAX-TEXT_MIN)/TEXT_STEP;
  unsigned percent = (unsigned)(TEXT_MIN+TEXT_STEP*((offset*steps+track.w/2)/track.w));
  if (text_size.preview != percent) {
    text_size.preview = percent;
    desktop_invalidate();
  }
}

bool display_text_panel_motion(int x,int width,bool down,bool focused) {
  if (!text_size.preview) return false;
  if (focused) {
    preview_text_size(x,width);
    if (down) return true;
  }
  unsigned chosen = text_size.preview;
  text_size.preview = 0;
  if (focused) choose_text_size(chosen);
  desktop_invalidate();
  return true;
}

bool display_text_panel_tap(int x,int y,int width) {
  if (control_contains(control_quick_button(14,8),x,y)) return false;
  if (control_contains(text_auto(width),x,y)) {
    text_size.focus = TEXT_AUTO;
    choose_text_size(text_size.selected ? 0 : text_size.automatic);
    desktop_invalidate();
  } else {
    struct ControlRect track = text_track(width);
    if (control_contains((struct ControlRect){track.x-10,track.y,track.w+20,track.h},x,y)) {
      text_size.focus = TEXT_SLIDER;
      preview_text_size(x,width);
    }
  }
  return true;
}

bool display_text_panel_key(unsigned key,bool reverse) {
  bool activate = key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE;
  if (key == KEY_ESCAPE || (activate && text_size.focus == TEXT_BACK)) {
    display_text_panel_motion(0,0,false,false);
    return false;
  }
  if (text_size.preview) return true;
  if (key == KEY_TAB) {
    text_size.focus = (text_size.focus+(reverse ? TEXT_CONTROLS-1 : 1))%TEXT_CONTROLS;
    desktop_invalidate();
  } else if (activate && text_size.focus == TEXT_AUTO) {
    choose_text_size(text_size.selected ? 0 : text_size.automatic);
  } else if (text_size.focus == TEXT_SLIDER) {
    int level = (int)linux_font_percent();
    switch (key) {
    case KEY_HOME: level = TEXT_MIN; break;
    case KEY_END: level = TEXT_MAX; break;
    case KEY_DOWN: case KEY_LEFT: level -= TEXT_STEP; break;
    case KEY_UP: case KEY_RIGHT: level += TEXT_STEP; break;
    default: return true;
    }
    choose_text_size((unsigned)(level < TEXT_MIN ? TEXT_MIN : level > TEXT_MAX ? TEXT_MAX : level));
  }
  return true;
}

static unsigned clock_minutes(const char *time) {
  if (strlen(time) != 5 || time[2] != ':' ||
      strspn(time,"0123456789") != 2 || strspn(time+3,"0123456789") != 2)
    return DAY_MINUTES;
  unsigned hours = (unsigned)((time[0]-'0')*10+time[1]-'0');
  unsigned minutes = (unsigned)((time[3]-'0')*10+time[4]-'0');
  return hours < 24 && minutes < 60 ? hours*60+minutes : DAY_MINUTES;
}

static bool night_light_times(const char *range,struct NightLightSettings *settings) {
  if (strlen(range) != 11 || range[5] != '\t') return false;
  char first[6];
  memcpy(first,range,5);
  first[5] = 0;
  unsigned start = clock_minutes(first), end = clock_minutes(range+6);
  if (start >= DAY_MINUTES || end >= DAY_MINUTES || start == end) return false;
  settings->start = start;
  settings->end = end;
  return true;
}

static void night_light_apply_time(unsigned minute) {
  const struct NightLightSettings *p = &night_light.settings;
  bool active = p->manual;
  if (p->scheduled) {
    active = p->start < p->end ? minute >= p->start && minute < p->end :
                                minute >= p->start || minute < p->end;
  }
  if (night_light.active != active) {
    night_light.active = active;
    desktop_invalidate();
  }
}

void night_light_tick(unsigned minute) {
  if (night_light.settings.scheduled && minute < DAY_MINUTES) night_light_apply_time(minute);
}

static void night_light_sync(void) {
  struct tm local;
  time_t now = time(NULL);
  if (night_light.settings.scheduled && localtime_r(&now,&local))
    night_light_apply_time((unsigned)local.tm_hour*60+(unsigned)local.tm_min);
  else if (!night_light.settings.scheduled)
    night_light_apply_time(0);
}

static void night_light_reset_draft(void) {
  night_light.draft[0] = night_light.settings.start;
  night_light.draft[1] = night_light.settings.end;
}

void night_light_load(void) {
  struct NightLightSettings settings = {false,false,50,NIGHT_DEFAULT_START,NIGHT_DEFAULT_END};
  char data[48];
  if (read_preference(WARMTH_CONFIG,data,sizeof data,true) &&
      (data[3]=='0' || data[3]=='1') && data[4]=='\t') {
    char *strength = data+5, *schedule = strchr(strength,'\t');
    bool valid = data[1]=='1' && !schedule;
    if (data[1]=='2' && schedule && (schedule[1]=='0' || schedule[1]=='1') && schedule[2]=='\t') {
      *schedule = 0;
      valid = night_light_times(schedule+3,&settings);
      settings.scheduled = valid && schedule[1]=='1';
    }
    unsigned level = valid ? parse_strength(strength) : 0;
    if (level) {
      settings.manual = data[3]=='1';
      settings.strength = level;
    } else {
      settings = (struct NightLightSettings){false,false,50,NIGHT_DEFAULT_START,NIGHT_DEFAULT_END};
    }
  }
  night_light.settings = settings;
  night_light.save_failed = false;
  night_light.preview = 0;
  night_light_reset_draft();
  night_light_sync();
}

bool night_light_enabled(void) { return night_light.active; }

static unsigned shown_strength(void) {
  return night_light.preview ? night_light.preview : night_light.settings.strength;
}

uint32_t display_output_colors(void) {
  return graphics_color_flags(mode,night_light.active ? shown_strength() : 0);
}

static bool save_night_light(struct NightLightSettings next) {
  const struct NightLightSettings *p = &night_light.settings;
  bool preview = night_light.preview != 0;
  night_light.preview = 0;
  if (next.manual == p->manual && next.scheduled == p->scheduled &&
      next.strength == p->strength && next.start == p->start && next.end == p->end &&
      !night_light.save_failed) {
    if (preview) desktop_invalidate();
    return true;
  }
  char data[48];
  if (next.scheduled || next.start != NIGHT_DEFAULT_START || next.end != NIGHT_DEFAULT_END)
    snprintf(data,sizeof data,"v2\t%u\t%u\t%u\t%02u:%02u\t%02u:%02u\n",
             (unsigned)next.manual,next.strength,(unsigned)next.scheduled,
             next.start/60,next.start%60,next.end/60,next.end%60);
  else
    snprintf(data,sizeof data,"v1\t%u\t%u\n",(unsigned)next.manual,next.strength);
  bool renamed;
  bool durable = save_preference(WARMTH_CONFIG,data,&renamed);
  if (renamed) {
    night_light.settings = next;
    night_light_sync();
  }
  night_light.save_failed = !durable;
  desktop_invalidate();
  return durable;
}

static size_t night_light_request(const char *request,char *reply,size_t capacity) {
  struct NightLightSettings next = night_light.settings;
  const char *error = NULL;
  bool schedule_reply = !strncmp(request,"schedule",8);
  if (!strcmp(request,"on") || !strcmp(request,"off")) {
    next.manual = request[1]=='n';
    next.scheduled = false;
    if (!save_night_light(next)) error = "save";
  } else if (!strncmp(request,"set\t",4)) {
    next.strength = parse_strength(request+4);
    if (!next.strength) error = "invalid";
    else if (!save_night_light(next)) error = "save";
  } else if (!strcmp(request,"schedule-on") || !strcmp(request,"schedule-off")) {
    next.scheduled = !strcmp(request,"schedule-on");
    if (!save_night_light(next)) error = "save";
  } else if (!strncmp(request,"schedule\t",9)) {
    next.scheduled = true;
    if (!night_light_times(request+9,&next)) error = "invalid";
    else {
      if (!save_night_light(next)) error = "save";
      night_light_reset_draft();
    }
  } else if (strcmp(request,"status") && strcmp(request,"schedule-status")) error = "invalid";
  const struct NightLightSettings *p = &night_light.settings;
  int n;
  if (error) n = snprintf(reply,capacity,"E\t%s\n",error);
  else if (schedule_reply)
    n = snprintf(reply,capacity,"v2\t%u\t%u\t%u\t%02u:%02u\t%02u:%02u\n",
                 (unsigned)night_light.active,p->strength,(unsigned)p->scheduled,
                 p->start/60,p->start%60,p->end/60,p->end%60);
  else
    n = snprintf(reply,capacity,"v1\t%u\t%u\n",(unsigned)night_light.active,p->strength);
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

enum { NIGHT_SWITCH, NIGHT_STRENGTH, NIGHT_SCHEDULE, NIGHT_START, NIGHT_END,
       NIGHT_APPLY, NIGHT_BACK, NIGHT_CONTROLS };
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

static struct ControlRect night_schedule_switch(int width) {
  return (struct ControlRect){14,199,width-28,42};
}

static struct ControlRect night_time_field(unsigned row,int width) {
  return (struct ControlRect){width-152,250+(int)row*47,126,36};
}
static struct ControlRect night_picker_box(int width) {
  return picker_box(PICK_TIME,width,night_time_field(night_light.focus==NIGHT_END,width).y-4);
}
static struct ControlRect night_apply(int width) {
  return control_quick_button(width-58,343);
}

static bool night_draft_changed(void) {
  return night_light.draft[0] != night_light.settings.start ||
         night_light.draft[1] != night_light.settings.end;
}

void night_light_panel_open(void) {
  night_light.preview = 0;
  night_light.picking = false;
  night_light.focus = NIGHT_SWITCH;
  night_light_reset_draft();
}

void night_light_panel_draw(int width,bool focused) {
  struct ControlRect back = choice_rect(BACK,width);
  if (focused && night_light.focus == NIGHT_BACK) control_focus_outline(back);
  control_icon_action(back,IC_BACK,T_back,false);
  row_label(66,8,width-80,36,tr(T_night_light),INK,1,false);
  control_switch_row(night_switch(width),tr(T_night_light),night_light.active,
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
  control_switch_row(night_schedule_switch(width),tr(T_night_light_schedule),
                     night_light.settings.scheduled,focused && night_light.focus == NIGHT_SCHEDULE);
  control_card(14,244,width-28,94);
  for (unsigned row=0;row<2;++row) {
    struct ControlRect field=night_time_field(row,width);
    row_label(26,field.y,field.x-34,36,tr(row ? T_night_light_end : T_night_light_start),INK,1,false);
    unsigned minute=night_light.draft[row];
    picker_time_field(field,minute,focused && night_light.focus==NIGHT_START+row,
                      night_light.picking && night_light.focus==NIGHT_START+row);
    control_hint(field,row ? T_night_light_end : T_night_light_start);
  }
  struct ControlRect apply = night_apply(width);
  if (focused && night_light.focus == NIGHT_APPLY) control_focus_outline(apply);
  control_icon_action(apply,IC_CHECK,T_monitor_save,
                      night_draft_changed() && night_light.draft[0] != night_light.draft[1]);
  unsigned notice = 0;
  if (night_light.save_failed)
    notice = T_night_light_save_failed;
  else if (night_light.draft[0] == night_light.draft[1])
    notice = T_night_light_distinct_times;
  if (notice) row_label(18,apply.y,apply.x-30,36,tr(notice),DIM,1,false);
  if (night_light.picking) picker_draw(&night_light.picker,night_picker_box(width));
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
    if (!down) {
      struct NightLightSettings next = night_light.settings;
      next.strength = night_light.preview;
      save_night_light(next);
    }
  }
  return true;
}

static void night_use_control(unsigned choice) {
  struct NightLightSettings next = night_light.settings;
  night_light.focus = choice;
  if (choice == NIGHT_SWITCH) {
    next.manual = !night_light.active;
    next.scheduled = false;
  } else if (choice == NIGHT_SCHEDULE) {
    next.scheduled = !next.scheduled;
  } else if (choice == NIGHT_APPLY) {
    if (night_light.draft[0] == night_light.draft[1]) {
      desktop_invalidate();
      return;
    }
    next.start = night_light.draft[0];
    next.end = night_light.draft[1];
  } else {
    unsigned minute=night_light.draft[choice-NIGHT_START];
    picker_open(&night_light.picker,PICK_TIME,(struct PickerValue){.hour=minute/60,.minute=minute%60});
    night_light.picking=true;
    desktop_invalidate();
    return;
  }
  save_night_light(next);
  desktop_invalidate();
}

static bool night_picker_result(enum PickerResult result) {
  if (result==PICK_CONFIRMED) {
    struct PickerValue v=night_light.picker.value;
    night_light.draft[night_light.focus-NIGHT_START]=(unsigned)(v.hour*60+v.minute);
  }
  night_light.picking=result==PICK_EDITING;
  desktop_invalidate();
  return true;
}

bool night_light_panel_tap(int x,int y,int width) {
  if (night_light.picking)
    return night_picker_result(picker_tap(&night_light.picker,night_picker_box(width),x,y));
  if (control_contains(choice_rect(BACK,width),x,y)) return false;
  if (control_contains(night_switch(width),x,y)) {
    night_use_control(NIGHT_SWITCH);
  } else if (control_contains(night_slider(width),x,y)) {
    night_light.focus = NIGHT_STRENGTH;
    preview_strength(x,width);
  } else if (control_contains(night_schedule_switch(width),x,y)) {
    night_use_control(NIGHT_SCHEDULE);
  } else if (control_contains(night_apply(width),x,y)) {
    night_use_control(NIGHT_APPLY);
  } else {
    for (unsigned index = 0; index < 2; ++index)
      if (control_contains(night_time_field(index,width),x,y)) {
        night_use_control(NIGHT_START+index);
        break;
      }
  }
  return true;
}

bool night_light_panel_key(unsigned key,bool reverse) {
  if (night_light.picking) return night_picker_result(picker_key(&night_light.picker,key,reverse));
  bool enter = key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE;
  if (key == KEY_ESCAPE || (enter && night_light.focus == NIGHT_BACK)) {
    night_light_panel_motion(0,0,false,false);
    return false;
  }
  if (key == KEY_TAB) {
    night_light.focus = (night_light.focus+(reverse ? NIGHT_CONTROLS-1 : 1))%NIGHT_CONTROLS;
    desktop_invalidate();
  } else if (enter && night_light.focus != NIGHT_STRENGTH) {
    night_use_control(night_light.focus);
  } else if (night_light.focus == NIGHT_STRENGTH) {
    int level = (int)shown_strength();
    switch (key) {
    case KEY_HOME: level = 1; break;
    case KEY_END: level = 100; break;
    case KEY_DOWN: case KEY_LEFT: level -= 5; break;
    case KEY_UP: case KEY_RIGHT: level += 5; break;
    default: return true;
    }
    struct NightLightSettings next = night_light.settings;
    next.strength = (unsigned)(level < 1 ? 1 : level > 100 ? 100 : level);
    save_night_light(next);
  }
  return true;
}
