#pragma once
#include "collection.h"
#include "../input/keyboard.h"
#include "strings.h"
#include <stdio.h>

enum PickerMode { PICK_DATE=1, PICK_TIME=2, PICK_DATE_TIME=3 };
struct PickerValue { int year, month, day, hour, minute; };
enum PickerResult { PICK_EDITING, PICK_CANCELLED, PICK_CONFIRMED };
enum PickerItem { PICK_PREV, PICK_NEXT, PICK_DAY, PICK_HOUR=PICK_DAY+31,
                  PICK_MINUTE=PICK_HOUR+3, PICK_PRESET=PICK_MINUTE+3, PICK_CANCEL=PICK_PRESET+4, PICK_OK, PICK_ITEMS };
struct DateTimePicker {
  enum PickerMode mode;
  struct PickerValue value;
  int focus;
};

static inline int picker_days(int year,int month) {
  static const int days[]={31,28,31,30,31,30,31,31,30,31,30,31};
  return days[month-1]+(month==2 && year%4==0 && (year%100!=0 || year%400==0));
}
static inline int picker_first_weekday(struct PickerValue v) {
  static const int offset[]={0,3,2,5,0,3,5,1,4,6,2,4};
  int year=v.year-(v.month<3);
  return (year+year/4-year/100+year/400+offset[v.month-1]+1)%7;
}
static inline void picker_open(struct DateTimePicker *p,enum PickerMode mode,struct PickerValue value) {
  *p=(struct DateTimePicker){mode,value,mode&PICK_DATE ? PICK_DAY+value.day-1 : PICK_HOUR+1};
}
static inline bool picker_visible(const struct DateTimePicker *p,int item) {
  if (item>=PICK_CANCEL) return true;
  if (item>=PICK_HOUR) return (p->mode&PICK_TIME)!=0;
  return (p->mode&PICK_DATE) && (item<PICK_DAY || item-PICK_DAY<picker_days(p->value.year,p->value.month));
}
static inline struct ControlRect picker_box(enum PickerMode mode,int width,int bottom) {
  int w=mode==PICK_DATE_TIME ? 476 : mode==PICK_DATE ? 280 : 220;
  if (w>width-20) w=width-20;
  int h=(mode&PICK_DATE ? 232 : 0)+(mode==PICK_TIME || (mode==PICK_DATE_TIME && w<416) ? 186 : 0)+56;
  return (struct ControlRect){width-10-w,bottom>h+8 ? bottom-h : 8,w,h};
}
static inline struct ControlRect picker_item(const struct DateTimePicker *p,struct ControlRect b,int i) {
  int date_w=p->mode==PICK_DATE_TIME && b.w>=416 ? b.w*55/100 : b.w;
  if (i==PICK_PREV || i==PICK_NEXT)
    return (struct ControlRect){i==PICK_PREV ? b.x+8 : b.x+date_w-42,b.y+8,34,32};
  if (i<PICK_HOUR) {
    int n=picker_first_weekday(p->value)+i-PICK_DAY, cell=(date_w-16)/7;
    return (struct ControlRect){b.x+8+n%7*cell,b.y+65+n/7*27,cell-2,26};
  }
  if (i<PICK_CANCEL) {
    int x=b.x,y=b.y;
    if (p->mode==PICK_DATE_TIME) {
      if (b.w>=416) x+=date_w;
      else y+=232;
    }
    int cell=(b.x+b.w-x-24)/2;
    if (i>=PICK_PRESET) {
      int size=(b.x+b.w-x-16)/4;
      return (struct ControlRect){x+8+(i-PICK_PRESET)*size,y+147,size-2,32};
    }
    return (struct ControlRect){x+8+(i>=PICK_MINUTE)*(cell+8),y+34+(i-PICK_HOUR)%3*36,cell,32};
  }
  return (struct ControlRect){b.x+b.w-(i==PICK_CANCEL ? 174 : 86),b.y+b.h-44,76,36};
}
static const int picker_preset_hours[]={7,9,18,22};
static inline enum PickerResult picker_choose(struct DateTimePicker *p,int i) {
  struct PickerValue *v=&p->value;
  if (i==PICK_CANCEL) return PICK_CANCELLED;
  if (i==PICK_OK) return PICK_CONFIRMED;
  p->focus=i;
  if (i<PICK_DAY) {
    int n=(v->year-1)*12+v->month-1+(i==PICK_PREV ? -1 : 1);
    if (n>=0 && n<9999*12) {
      v->year=n/12+1; v->month=n%12+1;
      int max=picker_days(v->year,v->month);
      if (v->day>max) v->day=max;
    }
  } else if (i<PICK_HOUR) v->day=i-PICK_DAY+1;
  else if (i>=PICK_PRESET) { v->hour=picker_preset_hours[i-PICK_PRESET]; v->minute=0; }
  else {
    int delta=(i-PICK_HOUR)%3-1;
    if (i<PICK_MINUTE) v->hour=(v->hour+delta+24)%24;
    else v->minute=(v->minute+delta+60)%60;
  }
  return PICK_EDITING;
}
static inline enum PickerResult picker_tap(struct DateTimePicker *p,struct ControlRect b,int x,int y) {
  if (!control_contains(b,x,y)) return PICK_CANCELLED;
  for (int i=0;i<PICK_ITEMS;++i)
    if (picker_visible(p,i) && control_contains(picker_item(p,b,i),x,y)) return picker_choose(p,i);
  return PICK_EDITING;
}
static inline enum PickerResult picker_key(struct DateTimePicker *p,unsigned key,bool reverse) {
  if (key==KEY_ESCAPE) return PICK_CANCELLED;
  if (key==KEY_ENTER || key==KEY_KP_ENTER || key==KEY_SPACE) return picker_choose(p,p->focus);
  if ((key==KEY_UP || key==KEY_DOWN) && p->focus>=PICK_HOUR && p->focus<PICK_PRESET) {
    int base=p->focus<PICK_MINUTE ? PICK_HOUR : PICK_MINUTE;
    picker_choose(p,base+(key==KEY_DOWN ? 2 : 0));
    p->focus=base+1;
  } else if (key==KEY_TAB || key==KEY_LEFT || key==KEY_RIGHT) {
    int delta=key==KEY_LEFT || (key==KEY_TAB && reverse) ? -1 : 1;
    do { p->focus=(p->focus+delta+PICK_ITEMS)%PICK_ITEMS; } while (!picker_visible(p,p->focus));
  }
  return PICK_EDITING;
}
static inline void picker_draw(const struct DateTimePicker *p,struct ControlRect b) {
  control_card(b.x,b.y,b.w,b.h);
  if (p->mode&PICK_DATE) {
    char month[24];
    snprintf(month,sizeof month,"%04d-%02d",p->value.year,p->value.month);
    struct ControlRect prev=picker_item(p,b,PICK_PREV), next=picker_item(p,b,PICK_NEXT);
    row_label(prev.x+prev.w,prev.y,next.x-prev.x-prev.w,prev.h,month,INK,1,true);
    static const unsigned days[]={T_alarm_sun,T_alarm_mon,T_alarm_tue,T_alarm_wed,T_alarm_thu,T_alarm_fri,T_alarm_sat};
    int cell=picker_item(p,b,PICK_DAY).w+2;
    for (int d=0;d<7;++d) row_label(prev.x+d*cell,b.y+40,cell,24,tr(days[d]),DIM,1,true);
  }
  for (int i=0;i<PICK_ITEMS;++i) {
    if (!picker_visible(p,i)) continue;
    struct ControlRect r=picker_item(p,b,i);
    if (p->focus==i) control_focus_outline(r);
    if (i<PICK_DAY) {
      linux_icon(i==PICK_PREV ? IC_BACK : IC_FORWARD,r.x+8,r.y+7,18,INK,0);
      continue;
    }
    if (i>=PICK_CANCEL) {
      button(r.x,r.y,r.w,tr(i==PICK_OK ? T_vault_confirm : T_cancel_action),i==PICK_OK);
      continue;
    }
    if (i>=PICK_PRESET) {
      char preset[12];
      snprintf(preset,sizeof preset,"%02d:00",picker_preset_hours[i-PICK_PRESET]);
      control_field(r.x,r.y,r.w,r.h,false);
      row_label(r.x,r.y,r.w,r.h,preset,INK,1,true);
      continue;
    }
    bool hour=i>=PICK_HOUR && i<PICK_MINUTE;
    int offset=(i-PICK_HOUR)%3-1;
    bool selected=i<PICK_HOUR ? i-PICK_DAY+1==p->value.day : offset==0;
    if (selected) rounded(r.x,r.y,r.w,r.h,8,TINT);
    if (i==PICK_HOUR || i==PICK_MINUTE)
      row_label(r.x,r.y-28,r.w,24,tr(hour ? T_timer_hours : T_timer_minutes),DIM,1,true);
    char number[8];
    if (i<PICK_HOUR) snprintf(number,sizeof number,"%d",i-PICK_DAY+1);
    else snprintf(number,sizeof number,"%02d",hour ? (p->value.hour+offset+24)%24 : (p->value.minute+offset+60)%60);
    row_label(r.x,r.y,r.w,r.h,number,selected ? ACCENT : INK,1,true);
  }
}
static inline void picker_time_field(struct ControlRect r,unsigned minute,bool focus,bool open) {
  char text[8];
  snprintf(text,sizeof text,"%02u:%02u",minute/60%24,minute%60);
  if (focus) control_focus_outline(r);
  control_field(r.x,r.y,r.w,r.h,open);
  linux_icon(IC_TIME,r.x+10,r.y+9,18,DIM,0);
  row_label(r.x+32,r.y,r.w-60,r.h,text,INK,1,true);
  linux_icon(IC_DOWN,r.x+r.w-24,r.y+10,16,DIM,0);
}
