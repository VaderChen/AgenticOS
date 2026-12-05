#define _POSIX_C_SOURCE 200809L
#include "screen-idle.h"
#include "collection.h"
#include "power.h"
#include "strings.h"
#include "surface.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef SCREEN_IDLE_DIR
#define SCREEN_IDLE_DIR "/etc/agenticos"
#endif
#define IDLE_CONFIG SCREEN_IDLE_DIR "/screen-idle.conf"

static const struct {
  unsigned minutes;
  const char *wire;
  unsigned label;
} delays[] = {
  {0,"0",T_screen_idle_never}, {1,"1",T_screen_idle_1},
  {5,"5",T_screen_idle_5}, {10,"10",T_screen_idle_10},
  {15,"15",T_screen_idle_15}, {30,"30",T_screen_idle_30}
};
enum { DELAY_COUNT = sizeof delays/sizeof *delays, LOCK_CHOICE = DELAY_COUNT, BACK_CHOICE, CHOICES };
enum IdleError { IDLE_OK, IDLE_ACCOUNT, IDLE_LOCK_FAILED, IDLE_SCREEN_FAILED };

static struct {
  uint64_t last_activity;
  unsigned delay, focus;
  enum IdleError error;
  bool armed, lock, inhibited, automatic_off, save_failed;
} idle;

static bool parse_setting(const char *text,unsigned *delay,bool *lock) {
  const char *tab = strchr(text,'\t');
  if (!tab || !tab[1] || tab[2] || (tab[1] != '0' && tab[1] != '1')) return false;
  size_t length = (size_t)(tab-text);
  for (unsigned i = 0; i < DELAY_COUNT; ++i) {
    if (strlen(delays[i].wire) == length && !memcmp(delays[i].wire,text,length)) {
      *delay = i;
      *lock = tab[1] == '1';
      return true;
    }
  }
  return false;
}
void screen_idle_activity(uint64_t now) {
  idle.last_activity = now;
  idle.armed = true;
}
void screen_idle_start(uint64_t now) {
  memset(&idle,0,sizeof idle);
  screen_idle_activity(now);
  int fd = open(IDLE_CONFIG,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
  if (fd < 0) return;
  struct stat info;
  char data[16];
  if (!fstat(fd,&info) && S_ISREG(info.st_mode) && info.st_size > 0 && info.st_size < (off_t)sizeof data) {
    ssize_t count = read(fd,data,sizeof data);
    if (count == info.st_size && data[count-1] == '\n' && !memchr(data,0,(size_t)count)) {
      data[count-1] = 0;
      parse_setting(data,&idle.delay,&idle.lock);
    }
  }
  close(fd);
}
static bool save_setting(unsigned delay,bool lock) {
  int dir = open(SCREEN_IDLE_DIR,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  if (dir < 0) return false;
  char temporary[] = SCREEN_IDLE_DIR "/.screen-idle.XXXXXX";
  int fd = mkstemp(temporary);
  bool renamed = false;
  if (fd >= 0) {
    bool written = dprintf(fd,"%s\t%u\n",delays[delay].wire,lock ? 1u : 0u) > 0 && !fsync(fd);
    if (!close(fd) && written) renamed = !rename(temporary,IDLE_CONFIG);
    if (!renamed) unlink(temporary);
  }
  bool durable = renamed && !fsync(dir);
  close(dir);
  if (renamed) {
    idle.delay = delay;
    idle.lock = lock;
    idle.error = IDLE_OK;
    if (!delay) idle.inhibited = false;
    screen_idle_activity(hal.millis());
  }
  return durable;
}
static bool change_setting(unsigned delay,bool lock) {
  idle.save_failed = !save_setting(delay,lock);
  desktop_invalidate();
  return !idle.save_failed;
}
bool screen_idle_set_request(const char *request) {
  unsigned delay;
  bool lock;
  return parse_setting(request,&delay,&lock) && change_setting(delay,lock);
}
void screen_idle_woke(uint64_t now) {
  idle.automatic_off = false;
  screen_idle_activity(now);
}
bool screen_idle_was_automatic(void) { return idle.automatic_off; }

static uint64_t remaining(uint64_t now) {
  uint64_t duration = (uint64_t)delays[idle.delay].minutes * 60000;
  uint64_t elapsed = now < idle.last_activity ? 0 : now-idle.last_activity;
  return elapsed >= duration ? 0 : duration-elapsed;
}
void screen_idle_poll(uint64_t now,bool inhibit) {
  inhibit = idle.delay && inhibit;
  if (inhibit || idle.inhibited) screen_idle_activity(now);
  if (idle.inhibited != inhibit) {
    idle.inhibited = inhibit;
    if (window_content_visible(WIN_DISPLAY)) desktop_invalidate();
  }
  if (!idle.delay || !idle.armed || inhibit || remaining(now)) return;
  idle.armed = false;
  if (idle.lock && !screen_guard_active()) {
    enum ScreenLockResult result = screen_lock_session();
    if (result != SCREEN_LOCK_OK) {
      idle.error = result == SCREEN_LOCK_NEEDS_ACCOUNT ? IDLE_ACCOUNT : IDLE_LOCK_FAILED;
      desktop_invalidate();
      return;
    }
  }
  idle.automatic_off = linux_set_screen(false);
  idle.error = idle.automatic_off ? IDLE_OK : IDLE_SCREEN_FAILED;
  if (idle.error) desktop_invalidate();
}
unsigned screen_idle_wait(uint64_t now,unsigned idle_ms) {
  if (!idle.delay || !idle.armed || idle.inhibited || power_waiting()) return idle_ms;
  uint64_t left = remaining(now);
  return left < idle_ms ? (unsigned)left : idle_ms;
}
size_t screen_idle_line(char *out,size_t cap) {
  static const char *const errors[] = {"none","no_account","lock_failed","blank_failed"};
  int n = snprintf(out,cap,"v1\t%u\t%u\t%u\t%s\n",delays[idle.delay].minutes,idle.lock ? 1u : 0u,
                   idle.inhibited ? 1u : 0u,errors[idle.error]);
  return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

static struct ControlRect box(unsigned choice,int w) {
  if (choice == BACK_CHOICE) return (struct ControlRect){14,8,104,34};
  if (choice == LOCK_CHOICE) return (struct ControlRect){22,207,w-44,36};
  int step = (w-44+8)/3;
  return (struct ControlRect){22+(int)(choice%3)*step,111+(int)(choice/3)*43,step-8,35};
}
static void choose(unsigned choice) {
  if (choice < DELAY_COUNT) change_setting(choice,idle.lock);
  else if (choice == LOCK_CHOICE) change_setting(idle.delay,!idle.lock);
}
void screen_idle_panel_open(void) {
  idle.focus = idle.delay;
  idle.save_failed = false;
}
void screen_idle_panel_draw(int w) {
  struct ControlRect back = box(BACK_CHOICE,w);
  if (idle.focus == BACK_CHOICE) rounded(back.x-2,back.y-2,back.w+4,back.h+4,CONTROL_RADIUS,ACCENT);
  button(back.x,back.y,back.w,tr(T_back),false);
  label(134,16,tr(T_screen_idle_settings),INK,1,w-14);
  control_card(14,54,w-28,141);
  label(24,70,tr(T_screen_idle_title),INK,1,w-24);
  for (unsigned choice = 0; choice < DELAY_COUNT; ++choice) {
    struct ControlRect option = box(choice,w);
    if (choice == idle.focus) rounded(option.x-2,option.y-2,option.w+4,option.h+3,CONTROL_RADIUS,ACCENT);
    button(option.x,option.y,option.w,tr(delays[choice].label),choice == idle.delay);
  }
  struct ControlRect lock = box(LOCK_CHOICE,w);
  if (LOCK_CHOICE == idle.focus) rounded(lock.x-2,lock.y-2,lock.w+4,lock.h+4,CONTROL_RADIUS,ACCENT);
  control_action(lock.x,lock.y,lock.w,idle.lock ? IC_CHECK : IC_LOCK,tr(T_screen_idle_lock),idle.lock);
  static const unsigned errors[] = {0,T_lock_need_account,T_screen_idle_lock_failed,T_screen_idle_blank_failed};
  unsigned status = idle.save_failed ? T_screen_idle_save_failed : idle.error ? errors[idle.error] :
                    idle.inhibited ? T_screen_idle_wait : 0;
  if (status) label(22,261,tr(status),DIM,1,w-22);
}
bool screen_idle_panel_tap(int x,int y,int w) {
  for (unsigned choice = 0; choice < CHOICES; ++choice) {
    if (!control_contains(box(choice,w),x,y)) continue;
    if (choice == BACK_CHOICE) return false;
    idle.focus = choice;
    choose(choice);
    break;
  }
  return true;
}
bool screen_idle_panel_key(unsigned key,bool reverse) {
  if (key == KEY_ESCAPE || ((key == KEY_ENTER || key == KEY_KP_ENTER) && idle.focus == BACK_CHOICE))
    return false;
  if (key == KEY_ENTER || key == KEY_KP_ENTER) choose(idle.focus);
  else if (key == KEY_LEFT || key == KEY_UP || key == KEY_RIGHT || key == KEY_DOWN || key == KEY_TAB) {
    bool back = key == KEY_LEFT || key == KEY_UP || (key == KEY_TAB && reverse);
    idle.focus = (idle.focus+(back ? CHOICES-1 : 1))%CHOICES;
  }
  desktop_invalidate();
  return true;
}
