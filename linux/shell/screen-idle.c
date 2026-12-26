#define _POSIX_C_SOURCE 200809L
#include "screen-idle.h"
#include "../ui/collection.h"
#include "desktop-open.h"
#include "power.h"
#include "strings.h"
#include "../ui/surface.h"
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
enum { DELAY_COUNT = sizeof delays/sizeof *delays, LOCK_CHOICE = DELAY_COUNT, AWAKE_CHOICE, SAVER_CHOICE, BACK_CHOICE, CHOICES };
enum IdleError { IDLE_OK, IDLE_ACCOUNT, IDLE_LOCK_FAILED, IDLE_SCREEN_FAILED };
enum AwakeMode { AWAKE_OFF, AWAKE_SESSION, AWAKE_TIMED };
enum { AWAKE_MAX_SECONDS = 24*60*60 };

static struct {
  uint64_t last_activity, awake_until;
  unsigned delay, focus, holds, awake_duration, awake_minutes;
  enum IdleError error;
  enum AwakeMode awake;
  bool armed, lock, inhibited, automatic_off, save_failed, awake_panel;
} idle;

#include "screen-saver.inc"

static uint64_t awake_remaining(void) {
  if (idle.awake != AWAKE_TIMED) return 0;
  uint64_t now = linux_retention_ms();
  return idle.awake_until > now ? idle.awake_until-now : 0;
}
static enum AwakeMode awake_mode(uint64_t left) {
  return idle.awake == AWAKE_TIMED && !left ? AWAKE_OFF : idle.awake;
}
static void awake_changed(void) {
  screen_idle_activity(hal.millis());
  if (window_content_visible(WIN_DISPLAY)) desktop_invalidate();
}
void screen_awake_holds(unsigned count) {
  if (count == idle.holds) return;
  idle.holds = count;
  awake_changed();
}
static void set_awake(enum AwakeMode mode,unsigned seconds) {
  idle.awake = mode;
  idle.awake_until = mode == AWAKE_TIMED ? linux_retention_ms()+(uint64_t)seconds*1000 : 0;
  idle.awake_duration = seconds;
  idle.awake_minutes = (seconds+59)/60;
  if (mode == AWAKE_OFF) desktop_open_awake_clear();
  awake_changed();
}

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
  if(saver.playing)saver_play(0);
  idle.last_activity = now;
  idle.armed = true;
}
bool screen_idle_quiet(uint64_t now) {
  return idle.armed && !idle.inhibited && now >= idle.last_activity && now-idle.last_activity >= 2000;
}
void screen_idle_start(uint64_t now) {
  desktop_open_awake_clear();
  memset(&idle,0,sizeof idle);
  saver.playing=0;
  saver_load();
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
  uint64_t left = awake_remaining();
  if ((idle.awake != AWAKE_OFF || idle.holds) && (screen_guard_active() || !linux_screen_awake())) {
    set_awake(AWAKE_OFF,0);
    left = 0;
  } else if (idle.awake == AWAKE_TIMED && !left) {
    idle.awake = AWAKE_OFF;
    idle.awake_until = 0;
    idle.awake_duration = 0;
    screen_idle_activity(now);
  }
  unsigned minutes = (unsigned)((left+59999)/60000);
  if (idle.awake_minutes != minutes) {
    idle.awake_minutes = minutes;
    if (idle.awake_panel && window_content_visible(WIN_DISPLAY)) desktop_invalidate();
  }
  inhibit = (idle.delay || installed_scene(saver.scene) || saver.playing) && (inhibit || idle.awake != AWAKE_OFF || idle.holds);
  if (inhibit || idle.inhibited) screen_idle_activity(now);
  if (idle.inhibited != inhibit) {
    idle.inhibited = inhibit;
    if (window_content_visible(WIN_DISPLAY)) desktop_invalidate();
  }
  if (!idle.delay || !idle.armed || inhibit || remaining(now)) {
    saver_poll(now);
    return;
  }
  if(saver.playing)saver_play(0);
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
  if (idle.awake == AWAKE_TIMED && !power_waiting()) {
    uint64_t left = awake_remaining();
    uint64_t refresh = left && idle.awake_panel && window_content_visible(WIN_DISPLAY) ?
                       (left-1)%60000+1 : left;
    if (refresh < idle_ms) idle_ms = (unsigned)refresh;
  }
  if (!idle.armed || idle.inhibited || power_waiting()) return idle_ms;
  if (!saver.playing && installed_scene(saver.scene) && !screen_guard_active()) {
    uint64_t wait=saver_remaining(now);
    if(wait<idle_ms)idle_ms=(unsigned)wait;
  }
  if (!idle.delay) return idle_ms;
  uint64_t left = remaining(now);
  return left < idle_ms ? (unsigned)left : idle_ms;
}
size_t screen_idle_line(char *out,size_t cap) {
  static const char *const errors[] = {"none","no_account","lock_failed","blank_failed"};
  int n = snprintf(out,cap,"v1\t%u\t%u\t%u\t%s\n",delays[idle.delay].minutes,idle.lock ? 1u : 0u,
                   idle.inhibited ? 1u : 0u,errors[idle.error]);
  return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

size_t screen_awake_request(const char *request,char *out,size_t cap) {
  if (!strcmp(request,"off")) set_awake(AWAKE_OFF,0);
  else if (!strcmp(request,"session")) set_awake(AWAKE_SESSION,0);
  else if (strncmp(request,"for\t",4) == 0) {
    unsigned seconds = 0;
    for (const char *p = request+4; *p; ++p) {
      if (*p < '0' || *p > '9' || seconds > AWAKE_MAX_SECONDS/10) return 0;
      seconds = seconds*10+(unsigned)(*p-'0');
    }
    if (!seconds || seconds > AWAKE_MAX_SECONDS) return 0;
    set_awake(AWAKE_TIMED,seconds);
  } else if (strcmp(request,"status")) return 0;
  uint64_t left = awake_remaining();
  enum AwakeMode mode = awake_mode(left);
  static const char *const names[] = {"off","session","timed"};
  int used = snprintf(out,cap,"v1\t%s\t%llu\t%u\t%u\n",names[mode],
                      (unsigned long long)((left+999)/1000),idle.holds,
                      idle.delay && (mode != AWAKE_OFF || idle.holds) ? 1u : 0u);
  return used > 0 && (size_t)used < cap ? (size_t)used : 0;
}

static struct ControlRect box(unsigned choice,int w) {
  if (choice == BACK_CHOICE) return (struct ControlRect){14,8,40,36};
  if (choice == LOCK_CHOICE) return (struct ControlRect){22,207,w-44,36};
  if (choice == AWAKE_CHOICE) return (struct ControlRect){14,247,(w-36)/2,39};
  if (choice == SAVER_CHOICE) return (struct ControlRect){22+(w-36)/2,247,(w-36)/2,39};
  int step = (w-44+8)/3;
  return (struct ControlRect){22+(int)(choice%3)*step,111+(int)(choice/3)*43,step-8,35};
}
static void choose(unsigned choice) {
  if (choice < DELAY_COUNT) change_setting(choice,idle.lock);
  else if (choice == LOCK_CHOICE) change_setting(idle.delay,!idle.lock);
  else if (choice == AWAKE_CHOICE) screen_awake_panel_open();
  else if (choice == SAVER_CHOICE) screen_saver_panel(0);
}
void screen_idle_panel_open(void) {
  saver.panel=false;
  idle.awake_panel = false;
  idle.focus = idle.delay;
  idle.save_failed = false;
}

enum { AWAKE_NORMAL, AWAKE_HALF_HOUR, AWAKE_HOUR, AWAKE_UNTIL_OFF, AWAKE_BACK, AWAKE_CHOICES };
static const unsigned awake_labels[] = {T_keep_awake_off,T_screen_idle_30,T_keep_awake_hour,T_keep_awake_session};
static const unsigned awake_seconds[] = {0,1800,3600,0};
void screen_awake_panel_open(void) {
  idle.awake_panel = true;
  idle.focus = AWAKE_BACK;
  desktop_invalidate();
}
static struct ControlRect awake_box(unsigned choice,int w) {
  if (choice == AWAKE_BACK) return box(BACK_CHOICE,w);
  int half = (w-50)/2;
  return (struct ControlRect){20+(int)(choice%2)*(half+10),101+(int)(choice/2)*43,half,36};
}
static void awake_panel_draw(int w) {
  struct ControlRect back = awake_box(AWAKE_BACK,w);
  if (idle.focus == AWAKE_BACK) control_focus_outline(back);
  control_icon_action(back,IC_BACK,T_back,false);
  row_label(66,back.y,w-80,back.h,tr(T_keep_awake),INK,1,false);
  control_card(14,54,w-28,135);
  row_label(24,60,w-48,33,tr(T_keep_awake_duration),INK,1,false);
  uint64_t left = awake_remaining();
  enum AwakeMode mode = awake_mode(left);
  for (unsigned choice = 0; choice < AWAKE_BACK; ++choice) {
    struct ControlRect r = awake_box(choice,w);
    bool active = (mode == AWAKE_OFF && !idle.holds && choice == AWAKE_NORMAL) ||
                  (mode == AWAKE_SESSION && choice == AWAKE_UNTIL_OFF) ||
                  (mode == AWAKE_TIMED && awake_seconds[choice] == idle.awake_duration);
    if (idle.focus == choice) control_focus_outline(r);
    control_face(r.x,r.y,r.w,r.h,active);
    row_label(r.x+4,r.y,r.w-8,r.h,tr(awake_labels[choice]),active ? ON_ACCENT : INK,1,true);
  }
  char message[120] = "";
  if (!idle.delay) snprintf(message,sizeof message,"%s",tr(T_keep_awake_no_timeout));
  else if (mode == AWAKE_TIMED)
    snprintf(message,sizeof message,tr(T_keep_awake_left),(unsigned)((left+59999)/60000));
  else if (mode == AWAKE_SESSION) snprintf(message,sizeof message,"%s",tr(T_keep_awake_on));
  if (*message) row_label_pixels(22,200,w-44,25,message,INK,14,false);
  if (idle.holds) {
    snprintf(message,sizeof message,tr(T_keep_awake_commands),idle.holds);
    row_label_pixels(22,229,w-44,25,message,INK,14,false);
  }
  row_label_pixels(22,263,w-44,25,tr(T_keep_awake_lock),DIM,13,false);
}
static void awake_panel_choose(unsigned choice) {
  if (choice == AWAKE_BACK) {
    idle.awake_panel = false;
    idle.focus = AWAKE_CHOICE;
  } else if (choice == AWAKE_NORMAL) set_awake(AWAKE_OFF,0);
  else if (choice == AWAKE_UNTIL_OFF) set_awake(AWAKE_SESSION,0);
  else set_awake(AWAKE_TIMED,awake_seconds[choice]);
  desktop_invalidate();
}

void screen_idle_panel_draw(int w) {
  if(saver.panel){saver_panel_draw(w);return;}
  if (idle.awake_panel) { awake_panel_draw(w); return; }
  struct ControlRect back = box(BACK_CHOICE,w);
  if (idle.focus == BACK_CHOICE) rounded(back.x-2,back.y-2,back.w+4,back.h+4,CONTROL_RADIUS,ACCENT);
  control_icon_action(back,IC_BACK,T_back,false);
  row_label(66,back.y,w-80,back.h,tr(T_screen_idle_settings),INK,1,false);
  control_card(14,54,w-28,141);
  label(24,70,tr(T_screen_idle_title),INK,1,w-24);
  for (unsigned choice = 0; choice < DELAY_COUNT; ++choice) {
    struct ControlRect option = box(choice,w);
    if (choice == idle.focus) rounded(option.x-2,option.y-2,option.w+4,option.h+3,CONTROL_RADIUS,ACCENT);
    button(option.x,option.y,option.w,tr(delays[choice].label),choice == idle.delay);
  }
  struct ControlRect lock = box(LOCK_CHOICE,w);
  control_switch_row(lock,tr(T_screen_idle_lock),idle.lock,LOCK_CHOICE == idle.focus);
  struct ControlRect awake = box(AWAKE_CHOICE,w);
  if (idle.focus == AWAKE_CHOICE) control_focus_outline(awake);
  control_face(awake.x,awake.y,awake.w,awake.h,false);
  linux_icon(IC_DISPLAY,awake.x+10,awake.y+10,18,ACCENT,0);
  row_label_pixels(awake.x+32,awake.y,awake.w-54,awake.h,tr(T_keep_awake),INK,13,false);
  linux_icon(IC_FORWARD,awake.x+awake.w-26,awake.y+10,18,DIM,0);
  control_hint(awake,T_keep_awake);
  struct ControlRect aqua=box(SAVER_CHOICE,w);
  if(idle.focus==SAVER_CHOICE)control_focus_outline(aqua);
  control_face(aqua.x,aqua.y,aqua.w,aqua.h,false);
  row_label_pixels(aqua.x+4,aqua.y,aqua.w-26,aqua.h,tr(T_aquarium_title),INK,13,true);
  linux_icon(IC_FORWARD,aqua.x+aqua.w-23,aqua.y+10,18,DIM,0);
  control_hint(aqua,T_aquarium_title);
  static const unsigned errors[] = {0,T_lock_need_account,T_screen_idle_lock_failed,T_screen_idle_blank_failed};
  unsigned status = idle.save_failed ? T_screen_idle_save_failed : idle.error ? errors[idle.error] :
                    idle.inhibited ? T_screen_idle_wait : 0;
  if (status) row_label_pixels(22,292,w-44,24,tr(status),DIM,13,false);
}
bool screen_idle_panel_tap(int x,int y,int w) {
  if(saver.panel){
    if(saver.menu){
      for(unsigned i=1;i<=LAST_SCENE;i++)if(control_contains(saver_item(i,w),x,y))saver.choice=i;
      saver.menu=false;
      desktop_invalidate();
      return true;
    }
    for(unsigned i=0;i<AQ_COUNT;i++)if(control_contains(saver_box(i,w),x,y)){saver_choose(i);break;}
    return true;
  }
  if (idle.awake_panel) {
    for (unsigned choice = 0; choice < AWAKE_CHOICES; ++choice) {
      if (!control_contains(awake_box(choice,w),x,y)) continue;
      idle.focus = choice;
      awake_panel_choose(choice);
      break;
    }
    return true;
  }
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
  bool activate = key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE;
  if(saver.panel){
    if(saver.menu){
      if(activate)saver.choice=saver.cursor;
      if(activate || key==KEY_ESCAPE || key==KEY_TAB)saver.menu=false;
      else if(key==KEY_UP || key==KEY_DOWN)saver.cursor=1+(saver.cursor-1+(key==KEY_UP?LAST_SCENE-1:1))%LAST_SCENE;
      desktop_invalidate();
      return true;
    }
    if(key==KEY_ESCAPE || activate)saver_choose(key==KEY_ESCAPE?AQ_BACK:saver.focus);
    else if(key==KEY_LEFT || key==KEY_UP || key==KEY_RIGHT || key==KEY_DOWN || key==KEY_TAB){
      bool back=key==KEY_LEFT || key==KEY_UP || (key==KEY_TAB && reverse);
      saver.focus=(saver.focus+(back?AQ_COUNT-1:1))%AQ_COUNT;
      desktop_invalidate();
    }
    return true;
  }
  if (idle.awake_panel && (activate || key == KEY_ESCAPE)) {
    awake_panel_choose(key == KEY_ESCAPE ? AWAKE_BACK : idle.focus);
    return true;
  }
  if (key == KEY_ESCAPE || (activate && idle.focus == BACK_CHOICE))
    return false;
  if (activate) choose(idle.focus);
  else if (key == KEY_LEFT || key == KEY_UP || key == KEY_RIGHT || key == KEY_DOWN || key == KEY_TAB) {
    bool back = key == KEY_LEFT || key == KEY_UP || (key == KEY_TAB && reverse);
    unsigned count = idle.awake_panel ? AWAKE_CHOICES : CHOICES;
    idle.focus = (idle.focus+(back ? count-1 : 1))%count;
  }
  desktop_invalidate();
  return true;
}
