#define _GNU_SOURCE
#include "clock-zone.h"
#include "clock-alarm.h"
#include "../ui/collection.h"
#include "clock-ui.h"
#include "../shell/notification-view.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../../kernel/input.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef CLOCK_TIMER_DIR
#define CLOCK_TIMER_DIR "/etc/agenticos"
#endif
#define ZONE_FILE CLOCK_TIMER_DIR "/clock-zone"
#ifndef CLOCK_NETWORK_FILE
#define CLOCK_NETWORK_FILE "/run/agenticos-network-zone"
#endif
static const struct City { const char *id,*rule,*names[UI_LANGUAGE_COUNT]; } cities[] = {
#include "clock-zones.inc"
};
enum { CITY_COUNT = sizeof cities/sizeof *cities };
enum { AUTO, CITY, CANCEL, APPLY, END };
struct Preference { int city; bool automatic; };
static struct Preference saved = {.automatic=true},draft;
static const char *device_rule,*device_id;
static int device_city=-1;
static bool device_default,device_network;
static unsigned zone_generation;
static bool initialized,choosing,failed,keyboard_focus;
static int focus=AUTO,first,highlight;

static int city_id(const char *name) {
  for (int i=0; name && i<CITY_COUNT; ++i)
    if (!strcmp(cities[i].id,name)) return i;
  return -1;
}
static int device_city_id(const char *id) {
  if (!id) return -1;
  if (*id==':') ++id;
  const char *path=strstr(id,"/zoneinfo/");
  if (path) id=path+10;
  if (!strcmp(id,"ROC")) id="Asia/Taipei";
  if (!strcmp(id,"UTC") || !strcmp(id,"GMT")) id="Etc/UTC";
  return city_id(id);
}
static int display_city(struct Preference p) { return p.automatic ? device_city : p.city; }
static const char *name(int city) { return cities[city].names[desktop_locale()]; }
static bool set_zone(const char *rule) {
  if ((rule ? setenv("TZ",rule,1) : unsetenv("TZ")) < 0) return false;
  tzset();
  return true;
}
static const char *rule(struct Preference p) { return p.automatic ? device_rule : cities[p.city].rule; }
void clock_zone_reset(void) {
  draft=saved;
  focus=AUTO;
  choosing=failed=keyboard_focus=false;
}
void clock_zone_init(void) {
  if (!initialized) {
    const char *id=getenv("AGENTICOS_DEVICE_ZONE");
    const char *tz=getenv("AGENTICOS_DEVICE_RULE");
    if (!tz) tz=getenv("TZ");
    const char *source=getenv("AGENTICOS_ZONE_SOURCE");
    device_default=source && !strcmp(source,"default");
    device_network=source && !strcmp(source,"network");
    device_city=device_city_id(id);
    if (device_city<0) device_city=device_city_id(tz);
    // 精簡映像可能沒有 zoneinfo。將城市名稱轉成與世界時鐘同版的規則。
    device_rule=device_city>=0 ? cities[device_city].rule : tz ? strdup(tz) : NULL;
    device_id=device_city>=0 ? cities[device_city].id : id && *id ? strdup(id) : device_rule;
    initialized=true;
  }
  saved=(struct Preference){.automatic=true,.city=device_city < 0 ? 0 : device_city};
  int fd=open(ZONE_FILE,O_RDONLY|O_CLOEXEC|O_NONBLOCK|O_NOFOLLOW);
  FILE *file=fd < 0 ? NULL : fdopen(fd,"r");
  if (file) {
    unsigned automatic;
    char id[80];
    if (fscanf(file,"v1 %u %79s",&automatic,id)==2 && automatic<=1) {
      int city=city_id(id);
      if (city>=0) saved=(struct Preference){.city=city,.automatic=automatic!=0};
    }
    fclose(file);
  } else if (fd>=0) close(fd);
  set_zone(rule(saved));
  time_t now=time(NULL);
  struct tm local;
  int city=display_city(saved);
  if (localtime_r(&now,&local))
    fprintf(stderr,"desktop_clock_zone mode=%s city=%s offset_seconds=%ld\n",
            !saved.automatic ? "manual" : device_default ? "default" : device_network ? "network" : "auto",
            city>=0 ? cities[city].id : "-", (long)local.tm_gmtoff);
  clock_zone_reset();
}
const char *clock_zone_local_id(void) {
  if (!saved.automatic) return cities[saved.city].id;
  return device_id ? device_id : "";
}
const char *clock_zone_source(void) {
  return !saved.automatic ? "manual" : device_default ? "default" : device_network ? "network" : "device";
}
// 只有尚未取得裝置時區的桌面需要等待背景服務。取得本次開機的結果後停止讀檔。
void clock_zone_poll(uint64_t now_ms) {
  static uint64_t next;
  static char id[80],rule_text[128];
  if (!device_default || !saved.automatic || now_ms<next) return;
  next=now_ms+5000;
  if (!access(CLOCK_TIMER_DIR "/no-network-zone",F_OK)) return;
  int fd=open(CLOCK_NETWORK_FILE,O_RDONLY|O_NONBLOCK|O_CLOEXEC|O_NOFOLLOW);
  if (fd<0) return;
  FILE *file=fdopen(fd,"r");
  if (!file) { close(fd); return; }
  char extra;
  bool valid=fscanf(file,"%79s %127s %c",id,rule_text,&extra)==2;
  fclose(file);
  if (!valid || !strchr(id,'/') || strstr(id,"..") || id[0]=='/' ||
      !strchr("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz<",rule_text[0])) return;
  int city=city_id(id);
  const char *tz=city>=0 ? cities[city].rule : rule_text;
  if (!set_zone(tz)) return;
  device_id=id;
  device_rule=tz;
  device_city=city;
  device_default=false;
  device_network=true;
  ++zone_generation;
  if (draft.automatic && city>=0) draft.city=city;
  clock_alarm_zone_changed();
  notification_clock_zone_changed();
  desktop_invalidate();
}
static bool store(void) {
  char temp[]=CLOCK_TIMER_DIR "/.clock-zone.XXXXXX";
  int fd=mkstemp(temp);
  if (fd<0) return false;
  bool ok=dprintf(fd,"v1 %u %s\n",(unsigned)draft.automatic,cities[draft.city].id)>0 &&
          !fsync(fd);
  ok=close(fd)==0 && ok;
  if (ok) ok=set_zone(rule(draft));
  if (!ok || rename(temp,ZONE_FILE)) {
    unlink(temp);
    set_zone(rule(saved));
    return false;
  }
  bool changed=draft.automatic!=saved.automatic || (!draft.automatic && draft.city!=saved.city);
  saved=draft;
  if (changed) {
    clock_alarm_zone_changed();
    notification_clock_zone_changed();
  }
  return true;
}
// 只有預覽其他城市時才暫借桌面執行緒的時區，並在回到事件迴圈前還原。
struct Reading { char time[8],date[32],offset[16],abbr[32]; int weekday; };
static struct Reading reading(struct Preference p,time_t now) {
  static struct { struct Reading r; time_t minute; bool valid; unsigned generation; } cache[CITY_COUNT+1];
  int index=p.automatic ? CITY_COUNT : p.city;
  time_t minute=now/60;
  if (cache[index].valid && cache[index].minute==minute && cache[index].generation==zone_generation) return cache[index].r;
  struct Reading r={0};
  const char *a=rule(p), *b=rule(saved);
  bool change=(a || b) && (!a || !b || strcmp(a,b));
  if (change && !set_zone(a)) return r;
  struct tm t;
  if (localtime_r(&now,&t)) {
    r.weekday=t.tm_wday;
    strftime(r.time,sizeof r.time,"%H:%M",&t);
    strftime(r.date,sizeof r.date,"%Y-%m-%d",&t);
    strftime(r.abbr,sizeof r.abbr,"%Z",&t);
    long mins=t.tm_gmtoff/60;
    snprintf(r.offset,sizeof r.offset,"UTC%c%02ld:%02ld",mins<0 ? '-' : '+',labs(mins)/60,labs(mins)%60);
  }
  if (change) set_zone(b);
  cache[index].r=r;
  cache[index].valid=r.time[0]!=0;
  cache[index].minute=minute;
  cache[index].generation=zone_generation;
  return r;
}
struct ZoneLayout { struct ControlRect hero,settings,controls[END]; int heading,clock_h; };
static struct ZoneLayout layout(int w,int h) {
  int gap=h>=390 ? 10 : 7, y=48, footer=h-35;
  int settings_h=h>=390 ? 96 : 74;
  int settings_y=footer-gap-settings_h, height=settings_y-gap-y;
  int auto_h=h>=345 ? 42 : 30;
  struct ZoneLayout l={.hero={12,y,w-24,height},.settings={12,settings_y,w-24,settings_h},
                       .heading=settings_y+5,.clock_h=height-auto_h};
  l.controls[AUTO]=(struct ControlRect){28,y+l.clock_h,w-56,auto_h};
  int field_h=h>=390 ? 34 : 27;
  l.controls[CITY]=(struct ControlRect){28,settings_y+settings_h-field_h-8,w-56,field_h};
  l.controls[CANCEL]=(struct ControlRect){w-180,footer,78,30};
  l.controls[APPLY]=(struct ControlRect){w-94,footer,82,30};
  return l;
}
static int visible_rows(int h) {
  int rows=(h-103)/31;
  return rows<1 ? 1 : rows>CITY_COUNT ? CITY_COUNT : rows;
}
static void reveal(int h) {
  int rows=visible_rows(h);
  if (highlight<first) first=highlight;
  if (highlight>=first+rows) first=highlight-rows+1;
  if (first>CITY_COUNT-rows) first=CITY_COUNT-rows;
}
static void picker(int w,int h) {
  int rows=visible_rows(h);
  clock_card(12,50,w-24,h-60);
  row_label(26,54,w-110,30,tr(T_clock_zone_choose),INK,1,false);
  control_icon_face((struct ControlRect){w-89,54,30,28},IC_UP,false);
  control_icon_face((struct ControlRect){w-52,54,30,28},IC_DOWN,false);
  reveal(h);
  for (int n=0;n<rows;++n) {
    int city=first+n,y=88+31*n;
    control_row(20,y,w-40,30,city==highlight);
    row_label(32,y,w/2-32,30,name(city),INK,1,false);
    row_label(w/2,y,w/2-52,30,cities[city].id,DIM,1,false);
    if (city==draft.city) linux_icon(IC_CHECK,w-49,y+6,18,ACCENT,0);
  }
}
void clock_zone_draw(int w,int h) {
  if (choosing) { picker(w,h); return; }
  struct ZoneLayout l=layout(w,h);
  time_t now=time(NULL);
  struct Reading r=reading(draft,now);
  clock_card(l.hero.x,l.hero.y,l.hero.w,l.hero.h);
  int local_city=display_city(draft);
  static const unsigned weekdays[]={T_alarm_sun,T_alarm_mon,T_alarm_tue,T_alarm_wed,T_alarm_thu,T_alarm_fri,T_alarm_sat};
  char date[180],seconds[6];
  snprintf(date,sizeof date,"%s %s%s · %s · %s",r.date,desktop_locale()==1 ? "週" : "",
           tr(weekdays[r.weekday]),local_city<0 && device_network ? device_id : local_city<0 ? r.abbr : name(local_city),r.offset);
  snprintf(seconds,sizeof seconds,":%02d",(int)((now%60+60)%60));
  int head_h=l.clock_h<106 ? 22 : 34;
  row_label_pixels(28,l.hero.y+4,w-56,head_h,tr(T_clock_zone),INK,head_h<30 ? 16 : 21,false);
  int digit_h=l.clock_h-head_h-26, px=digit_h<58 ? digit_h-3 : 62;
  if (px<15) px=15;
  int digits_width=text_width_pixels(r.time,px);
  int digit_y=l.hero.y+head_h+4;
  if (digit_h>px+14) { digit_y+=(digit_h-px-14)/2; digit_h=px+14; }
  row_label_pixels(28,digit_y,digits_width+1,digit_h,r.time,INK,px,false);
  row_label_pixels(28+digits_width,digit_y+px/4,84,digit_h-px/4,seconds,INK,px*2/3,false);
  row_label(28,digit_y+digit_h,w-56,22,date,DIM,1,false);
  struct ControlRect a=l.controls[AUTO];
  rect(a.x,a.y,a.w,1,LINE);
  row_label(a.x,a.y,a.w-42,a.h>=42 ? 22 : a.h,tr(T_clock_zone_auto),INK,1,false);
  if (a.h>=42) row_label(a.x,a.y+21,a.w-42,19,
      tr(device_default ? T_clock_zone_default_hint : device_network ? T_clock_zone_network_hint : T_clock_zone_auto_hint),DIM,1,false);
  control_switch(a,draft.automatic,keyboard_focus && focus==AUTO);
  clock_card(l.settings.x,l.settings.y,l.settings.w,l.settings.h);
  struct ControlRect f=l.controls[CITY];
  row_label_pixels(f.x,l.heading,f.w,24,tr(T_clock_zone_manual),INK,18,false);
  if (l.settings.h>=90) row_label(f.x,l.heading+25,f.w,22,tr(T_clock_zone_choose),DIM,1,false);
  char value[128];
  snprintf(value,sizeof value,"%s   %s",r.offset,local_city<0 ? r.abbr : name(local_city));
  control_field(f.x,f.y,f.w,f.h,keyboard_focus && focus==CITY);
  row_label(f.x+9,f.y,f.w-40,f.h,value,draft.automatic ? DIM : INK,1,false);
  linux_icon(IC_DOWN,f.x+f.w-24,f.y+(f.h-16)/2,16,DIM,0);
  for (int id=CANCEL;id<END;++id) {
    struct ControlRect box=l.controls[id];
    if (keyboard_focus && focus==id) control_focus_outline(box);
    control_face(box.x,box.y,box.w,box.h,id==APPLY);
    row_label(box.x,box.y,box.w,box.h,tr(id==APPLY ? T_vault_confirm : T_cancel_action),
                     id==APPLY ? ON_ACCENT : INK,1,true);
  }
  if (failed) row_label(14,h-40,w-200,30,tr(T_clock_zone_error),INK,1,false);
}
static void activate(int id,int h) {
  if (id==AUTO) draft.automatic=!draft.automatic;
  else if (id==CITY && !draft.automatic) { choosing=true; highlight=draft.city; reveal(h); }
  else if (id==CANCEL || (id==APPLY && store())) window_close(WIN_TIME);
  else if (id==APPLY) failed=true;
  desktop_invalidate();
}
void clock_zone_scroll(int lines,int h) {
  if (!choosing) return;
  highlight+=lines;
  if (highlight<0) highlight=0;
  if (highlight>=CITY_COUNT) highlight=CITY_COUNT-1;
  reveal(h);
  desktop_invalidate();
}
void clock_zone_tap(int x,int y,int w,int h) {
  keyboard_focus=false;
  if (choosing) {
    if (control_contains((struct ControlRect){w-89,54,30,28},x,y)) clock_zone_scroll(-visible_rows(h),h);
    else if (control_contains((struct ControlRect){w-52,54,30,28},x,y)) clock_zone_scroll(visible_rows(h),h);
    else if (x>=20 && x<w-20 && y>=88 && y<88+31*visible_rows(h)) {
      draft.city=first+(y-88)/31;
      choosing=false;
    } else choosing=false;
    desktop_invalidate();
    return;
  }
  struct ZoneLayout l=layout(w,h);
  for (int id=AUTO;id<END;++id)
    if (control_contains(l.controls[id],x,y)) { focus=id; activate(id,h); return; }
}
bool clock_zone_key(unsigned key,bool down,bool reverse,int h) {
  if (choosing) {
    if (down) {
      if (key==KEY_ESCAPE) choosing=false;
      else if (key==KEY_ENTER || key==KEY_SPACE) { draft.city=highlight; choosing=false; }
      else if (key==KEY_UP || key==KEY_DOWN) clock_zone_scroll(key==KEY_UP ? -1 : 1,h);
      else if (key==KEY_PAGEUP || key==KEY_PAGEDOWN) clock_zone_scroll(key==KEY_PAGEUP ? -visible_rows(h) : visible_rows(h),h);
      desktop_invalidate();
    }
    return true;
  }
  if (key!=KEY_TAB && key!=KEY_SPACE && key!=KEY_ENTER) return false;
  if (down) {
    keyboard_focus=true;
    if (key==KEY_TAB) {
      int step=reverse ? -1 : 1;
      do { focus=(focus+END+step)%END; } while (focus==CITY && draft.automatic);
    } else activate(focus,h);
    desktop_invalidate();
  }
  return true;
}
