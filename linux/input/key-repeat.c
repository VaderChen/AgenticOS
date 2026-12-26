#define _POSIX_C_SOURCE 200809L
#include "key-repeat.h"
#include "../../kernel/input.h"
#include "../ui/collection.h"
#include "../ui/controls.h"
#include "strings.h"
#include "../ui/surface.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef KEY_REPEAT_DIR
#define KEY_REPEAT_DIR "/etc/agenticos"
#endif
#define KEY_REPEAT_FILE KEY_REPEAT_DIR "/key-repeat.conf"

enum Mode { DEVICE, CUSTOM, OFF, MODE_COUNT };
enum { DELAY_STEP = 250, DELAY_MIN = 250, DELAY_MAX = 2000,
       RATE_STEP = 5, RATE_MIN = 5, RATE_MAX = 30 };
enum { DELAY_DOWN = MODE_COUNT, DELAY_UP, RATE_DOWN, RATE_UP, CONTROL_COUNT };
struct Preference { enum Mode mode; unsigned delay, rate; };
static const struct Preference initial = {DEVICE,500,25};
static struct Preference preference = {DEVICE,500,25};
static struct { int device; unsigned key, focus; uint64_t at; } repeat;
static unsigned focus;
static bool save_error;
static const char *const modes[] = {"device","custom","off"};
static const unsigned captions[] = {T_key_repeat_device,T_key_repeat_custom,T_settings_switch_off};

bool key_repeat_uses_device(void) { return preference.mode == DEVICE; }

void key_repeat_cancel(void) { repeat.at = 0; }
bool key_repeat_pending(void) { return repeat.at != 0; }
int key_repeat_owner(void) { return repeat.device; }

void key_repeat_arm(int device,unsigned key,unsigned active,uint64_t now) {
  key_repeat_cancel();
  if (preference.mode != CUSTOM || !key) return;
  repeat.device = device;
  repeat.key = key;
  repeat.focus = active;
  repeat.at = now + preference.delay;
}

void key_repeat_release(int device,unsigned key) {
  if (device == repeat.device && key == repeat.key) key_repeat_cancel();
}

void key_repeat_detach(int device) {
  if (device == repeat.device) key_repeat_cancel();
}

unsigned key_repeat_wait(uint64_t now,unsigned wait) {
  if (!repeat.at) return wait;
  if (repeat.at <= now) return 0;
  return repeat.at-now < wait ? (unsigned)(repeat.at-now) : wait;
}

unsigned key_repeat_due(uint64_t now,unsigned active) {
  if (repeat.focus != active) key_repeat_cancel();
  if (!repeat.at || repeat.at > now) return 0;
  /* 事件迴圈延遲時跳過逾期的字元，避免恢復後一次送出整批輸入。 */
  unsigned interval = (1000+preference.rate/2)/preference.rate;
  uint64_t next = repeat.at+interval;
  repeat.at = next > now ? next : now+interval;
  return repeat.key;
}

static bool parse_values(const char *value,struct Preference *parsed) {
  size_t digits = strspn(value,"0123456789");
  if (!digits || digits > 4 || value[digits] != '\t') return false;
  const char *rate = value+digits+1;
  size_t rate_digits = strspn(rate,"0123456789");
  if (!rate_digits || rate_digits > 2 || rate[rate_digits]) return false;
  unsigned delay_ms = (unsigned)atoi(value), hertz = (unsigned)atoi(rate);
  if (delay_ms < DELAY_MIN || delay_ms > DELAY_MAX || delay_ms%DELAY_STEP ||
      hertz < RATE_MIN || hertz > RATE_MAX || hertz%RATE_STEP) return false;
  parsed->delay = delay_ms;
  parsed->rate = hertz;
  return true;
}

void key_repeat_load(void) {
  preference = initial;
  save_error = false;
  key_repeat_cancel();
  int fd = open(KEY_REPEAT_FILE,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
  if (fd < 0) return;
  struct stat status;
  char record[40];
  if (!fstat(fd,&status) && S_ISREG(status.st_mode) &&
      status.st_size > 4 && status.st_size < (off_t)sizeof record) {
    ssize_t count = read(fd,record,sizeof record);
    if (count == status.st_size && record[count-1] == '\n' &&
        !memchr(record,0,(size_t)count) && !memcmp(record,"v1\t",3)) {
      record[count-1] = 0;
      char *values = strchr(record+3,'\t');
      if (values) {
        *values++ = 0;
        for (enum Mode mode = DEVICE; mode < MODE_COUNT; ++mode) {
          struct Preference saved = {.mode=mode};
          if (!strcmp(record+3,modes[mode]) && parse_values(values,&saved)) {
            preference = saved;
            break;
          }
        }
      }
    }
  }
  close(fd);
}

static bool save(struct Preference next) {
  if (next.mode == preference.mode && next.delay == preference.delay &&
      next.rate == preference.rate && !save_error) return true;
  int dir = open(KEY_REPEAT_DIR,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  bool renamed = false, durable = false;
  if (dir >= 0) {
    char temp[] = KEY_REPEAT_DIR "/.key-repeat.XXXXXX";
    int fd = mkstemp(temp);
    if (fd >= 0) {
      bool written = dprintf(fd,"v1\t%s\t%u\t%u\n",modes[next.mode],next.delay,next.rate) > 0 && !fsync(fd);
      if (!close(fd) && written) renamed = !rename(temp,KEY_REPEAT_FILE);
      if (!renamed) unlink(temp);
    }
    durable = renamed && !fsync(dir);
    close(dir);
  }
  if (renamed) {
    preference = next;
    key_repeat_cancel();
  }
  save_error = !durable;
  desktop_invalidate();
  return durable;
}

size_t key_repeat_request(const char *request,char *reply,size_t capacity) {
  struct Preference next = preference;
  bool valid = true, change = true;
  if (!strcmp(request,"status")) change = false;
  else if (!strcmp(request,"device")) next.mode = DEVICE;
  else if (!strcmp(request,"off")) next.mode = OFF;
  else if (!strncmp(request,"custom\t",7)) {
    next.mode = CUSTOM;
    valid = parse_values(request+7,&next);
  } else valid = false;
  int n;
  if (!valid) n = snprintf(reply,capacity,"E\tinvalid\n");
  else if (change && !save(next)) n = snprintf(reply,capacity,"E\tsave\n");
  else n = snprintf(reply,capacity,"v1\t%s\t%u\t%u\n",modes[preference.mode],preference.delay,preference.rate);
  return n > 0 && (size_t)n < capacity ? (size_t)n : 0;
}

static struct ControlRect control(unsigned item,int w) {
  if (item < MODE_COUNT) {
    int cell = (w-32)/MODE_COUNT;
    return (struct ControlRect){12+(int)item*cell,44,cell-4,36};
  }
  bool left = item == DELAY_DOWN || item == RATE_DOWN;
  return control_quick_button(w-(left ? 168 : 56),item <= DELAY_UP ? 122 : 190);
}

static bool enabled(unsigned item) {
  if (item < MODE_COUNT) return true;
  if (preference.mode != CUSTOM) return false;
  if (item == DELAY_DOWN) return preference.delay > DELAY_MIN;
  if (item == DELAY_UP) return preference.delay < DELAY_MAX;
  if (item == RATE_DOWN) return preference.rate > RATE_MIN;
  return preference.rate < RATE_MAX;
}

static void activate(unsigned item) {
  if (!enabled(item)) return;
  struct Preference next = preference;
  if (item < MODE_COUNT) next.mode = (enum Mode)item;
  else if (item == DELAY_DOWN) next.delay -= DELAY_STEP;
  else if (item == DELAY_UP) next.delay += DELAY_STEP;
  else if (item == RATE_DOWN) next.rate -= RATE_STEP;
  else next.rate += RATE_STEP;
  save(next);
}

void key_repeat_panel_open(void) { focus = preference.mode; }

void key_repeat_panel_draw(int w,bool focused) {
  row_label(12,8,w-24,30,tr(T_key_repeat_mode),INK,1,false);
  for (unsigned i = 0; i < MODE_COUNT; ++i) {
    struct ControlRect box = control(i,w);
    bool chosen = i == (unsigned)preference.mode;
    control_row(box.x,box.y,box.w,box.h,chosen);
    row_label(box.x+3,box.y,box.w-6,box.h,tr(captions[i]),INK,1,true);
    if (focused && focus == i) control_focus_outline(box);
  }
  control_card(12,96,w-24,66);
  control_card(12,164,w-24,66);
  bool custom = preference.mode == CUSTOM;
  row_label(24,103,w-200,36,tr(T_key_repeat_delay),custom ? INK : DIM,1,false);
  row_label(24,171,w-200,36,tr(T_key_repeat_rate),custom ? INK : DIM,1,false);
  char value[20];
  snprintf(value,sizeof value,"%u ms",preference.delay);
  row_label(w-122,122,62,36,value,custom ? INK : DIM,1,true);
  snprintf(value,sizeof value,"%u Hz",preference.rate);
  row_label(w-122,190,62,36,value,custom ? INK : DIM,1,true);
  for (unsigned i = DELAY_DOWN; i < CONTROL_COUNT; ++i) {
    struct ControlRect box = control(i,w);
    bool increase = i == DELAY_UP || i == RATE_UP;
    control_draw_icon(box,increase ? IC_ADD : IC_MINIMIZE,false,enabled(i));
    const unsigned hints[] = {T_key_repeat_less_delay,T_key_repeat_more_delay,
                              T_key_repeat_less_rate,T_key_repeat_more_rate};
    control_hint(box,hints[i-DELAY_DOWN]);
    if (focused && focus == i && custom) control_focus_outline(box);
  }
  if (save_error) row_label(12,232,w-24,24,tr(T_key_repeat_save_failed),DIM,1,false);
}

void key_repeat_panel_tap(int x,int y,int w) {
  unsigned count = preference.mode == CUSTOM ? CONTROL_COUNT : MODE_COUNT;
  for (unsigned i = 0; i < count; ++i) {
    if (!control_contains(control(i,w),x,y)) continue;
    focus = i;
    activate(i);
    desktop_invalidate();
    return;
  }
}

void key_repeat_panel_key(unsigned key,bool reverse) {
  unsigned count = preference.mode == CUSTOM ? CONTROL_COUNT : MODE_COUNT;
  if (focus >= count) focus = preference.mode;
  if (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE) activate(focus);
  else if (key == KEY_TAB || key == KEY_UP || key == KEY_DOWN ||
           key == KEY_LEFT || key == KEY_RIGHT) {
    bool back = key == KEY_UP || key == KEY_LEFT || (key == KEY_TAB && reverse);
    focus = (focus+(back ? count-1 : 1))%count;
  } else return;
  desktop_invalidate();
}
