#define _POSIX_C_SOURCE 200809L
#include "keyboard-filters.h"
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

#ifndef KEYBOARD_FILTER_DIR
#define KEYBOARD_FILTER_DIR "/etc/agenticos"
#endif

enum { DELAY_MIN = 100, DELAY_MAX = 1000, DELAY_STEP = 100, DELAY_DEFAULT = 300 };
enum Control { ENABLED, LESS, MORE, CONTROL_COUNT };
static const struct FilterLabels { const char *name; unsigned title,hint,delay,error; }
  labels[KEY_FILTER_COUNT] = {
    [KEY_FILTER_SLOW] = {"slow-keys", T_slow_keys_title,T_slow_keys_hint,T_slow_keys_delay,T_slow_keys_save_failed},
    [KEY_FILTER_BOUNCE] = {"bounce-keys", T_bounce_keys_title,T_bounce_keys_hint,T_bounce_keys_delay,T_bounce_keys_save_failed},
  };
static struct FilterSettings {
  unsigned delay;
  bool enabled, save_error;
  enum Control focus;
} settings[KEY_FILTER_COUNT] = {{.delay = DELAY_DEFAULT}, {.delay = DELAY_DEFAULT}};

static unsigned parse_delay(const char *value) {
  size_t digits = strspn(value,"0123456789");
  if (digits < 3 || digits > 4 || value[digits]) return 0;
  unsigned ms = (unsigned)atoi(value);
  return ms >= DELAY_MIN && ms <= DELAY_MAX && ms%DELAY_STEP == 0 ? ms : 0;
}

unsigned keyboard_filter_delay(enum KeyboardFilter filter) {
  return settings[filter].enabled ? settings[filter].delay : 0;
}

static void clear_pending(enum KeyboardFilter filter) {
  if (filter == KEY_FILTER_SLOW) linux_cancel_slow_keys();
  else linux_clear_key_releases();
}

static void load(enum KeyboardFilter filter) {
  struct FilterSettings *state = &settings[filter];
  *state = (struct FilterSettings){.delay=DELAY_DEFAULT};
  clear_pending(filter);
  char path[sizeof KEYBOARD_FILTER_DIR "/bounce-keys.conf"];
  snprintf(path,sizeof path,"%s/%s.conf",KEYBOARD_FILTER_DIR,labels[filter].name);
  int fd = open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
  if (fd < 0) return;
  struct stat info;
  char record[24];
  if (fstat(fd,&info) == 0 && S_ISREG(info.st_mode) && info.st_size >= 9 &&
      info.st_size < (off_t)sizeof record) {
    ssize_t count = read(fd,record,sizeof record);
    if (count == info.st_size && record[count-1] == '\n' && !memchr(record,0,(size_t)count) &&
        !memcmp(record,"v1\t",3) && (record[3] == '0' || record[3] == '1') && record[4] == '\t') {
      record[count-1] = 0;
      unsigned saved = parse_delay(record+5);
      if (saved) {
        state->delay = saved;
        state->enabled = record[3] == '1';
      }
    }
  }
  close(fd);
}

void keyboard_filters_load(void) {
  for (enum KeyboardFilter filter = KEY_FILTER_SLOW; filter < KEY_FILTER_COUNT; ++filter) load(filter);
}

static bool save(enum KeyboardFilter filter,bool next_enabled,unsigned next_delay) {
  struct FilterSettings *state = &settings[filter];
  if (next_enabled == state->enabled && next_delay == state->delay && !state->save_error) return true;
  int dir = open(KEYBOARD_FILTER_DIR,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  bool renamed = false, durable = false;
  if (dir >= 0) {
    char path[sizeof KEYBOARD_FILTER_DIR "/bounce-keys.conf"];
    char temp[sizeof KEYBOARD_FILTER_DIR "/.bounce-keys.XXXXXX"];
    snprintf(path,sizeof path,"%s/%s.conf",KEYBOARD_FILTER_DIR,labels[filter].name);
    snprintf(temp,sizeof temp,"%s/.%s.XXXXXX",KEYBOARD_FILTER_DIR,labels[filter].name);
    int fd = mkstemp(temp);
    if (fd >= 0) {
      bool written = dprintf(fd,"v1\t%u\t%u\n",(unsigned)next_enabled,next_delay) > 0 && !fsync(fd);
      if (!close(fd) && written) renamed = !rename(temp,path);
      if (!renamed) unlink(temp);
    }
    durable = renamed && !fsync(dir);
    close(dir);
  }
  if (renamed) {
    state->enabled = next_enabled;
    state->delay = next_delay;
    clear_pending(filter);
  }
  state->save_error = !durable;
  desktop_invalidate();
  return durable;
}

size_t keyboard_filter_request(const char *request,char *reply,size_t capacity) {
  enum KeyboardFilter filter = KEY_FILTER_SLOW;
  if (!strncmp(request,"bounce\t",7)) {
    filter = KEY_FILTER_BOUNCE;
    request += 7;
  }
  const struct FilterSettings *state = &settings[filter];
  unsigned next = state->delay;
  bool active = state->enabled, change = true;
  if (!strcmp(request,"status")) change = false;
  else if (!strcmp(request,"on")) active = true;
  else if (!strcmp(request,"off")) active = false;
  else if (!strncmp(request,"set\t",4)) next = parse_delay(request+4);
  else next = 0;
  int length;
  if (!next) length = snprintf(reply,capacity,"E\tinvalid\n");
  else if (change && !save(filter,active,next)) length = snprintf(reply,capacity,"E\tsave\n");
  else length = snprintf(reply,capacity,"v1\t%u\t%u\n",(unsigned)state->enabled,state->delay);
  return length > 0 && (size_t)length < capacity ? (size_t)length : 0;
}

static struct ControlRect control(enum Control item,int width) {
  if (item == ENABLED) return (struct ControlRect){12,12,width-24,44};
  return control_quick_button(width-(item == LESS ? 168 : 56),103);
}

static bool available(enum Control item,unsigned delay) {
  return item == ENABLED || (item == LESS ? delay > DELAY_MIN : delay < DELAY_MAX);
}

static void activate(enum KeyboardFilter filter,enum Control item) {
  const struct FilterSettings *state = &settings[filter];
  if (!available(item,state->delay)) return;
  if (item == ENABLED) save(filter,!state->enabled,state->delay);
  else save(filter,state->enabled,item == LESS ? state->delay-DELAY_STEP : state->delay+DELAY_STEP);
}

void keyboard_filter_panel_open(enum KeyboardFilter filter) { settings[filter].focus = ENABLED; }

void keyboard_filter_panel_draw(enum KeyboardFilter filter,int width,bool focused) {
  const struct FilterSettings *state = &settings[filter];
  const struct FilterLabels *label = &labels[filter];
  control_switch_row(control(ENABLED,width),tr(label->title),state->enabled,focused && state->focus == ENABLED);
  row_label(17,57,width-34,34,tr(label->hint),DIM,1,false);
  control_card(12,93,width-24,56);
  row_label(24,104,width-200,34,tr(label->delay),INK,1,false);
  char value[20];
  snprintf(value,sizeof value,"%u ms",state->delay);
  row_label(width-122,103,62,36,value,INK,1,true);
  for (enum Control item = LESS; item <= MORE; ++item) {
    struct ControlRect box = control(item,width);
    if (focused && state->focus == item) control_focus_outline(box);
    control_draw_icon(box,item == LESS ? IC_MINIMIZE : IC_ADD,false,available(item,state->delay));
    control_hint(box,item == LESS ? T_key_repeat_less_delay : T_key_repeat_more_delay);
  }
  if (state->save_error) row_label(12,153,width-24,28,tr(label->error),DIM,1,false);
}

void keyboard_filter_panel_tap(enum KeyboardFilter filter,int x,int y,int width) {
  for (enum Control item = ENABLED; item < CONTROL_COUNT; ++item) {
    if (!control_contains(control(item,width),x,y)) continue;
    settings[filter].focus = item;
    activate(filter,item);
    desktop_invalidate();
    return;
  }
}

void keyboard_filter_panel_key(enum KeyboardFilter filter,unsigned key,bool reverse) {
  struct FilterSettings *state = &settings[filter];
  if (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE) activate(filter,state->focus);
  else if (state->focus != ENABLED && (key == KEY_LEFT || key == KEY_RIGHT)) activate(filter,key == KEY_LEFT ? LESS : MORE);
  else if (key == KEY_TAB || key == KEY_UP || key == KEY_DOWN)
    state->focus = (state->focus + ((key == KEY_UP || (key == KEY_TAB && reverse)) ? CONTROL_COUNT-1 : 1)) % CONTROL_COUNT;
  else return;
  desktop_invalidate();
}
