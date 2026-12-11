#pragma once
#include "../controls.h"
#include "../font.h"
#include "../surface.h"
#include "strings.h"

enum { SETUP_HEADER_END = 116, SETUP_FOOTER_HEIGHT = 54 };

static inline struct ControlRect setup_language_button(int w) {
  return (struct ControlRect){w-146,23,114,36};
}
static inline void setup_fit_line(struct ControlRect box,const char *text,unsigned ink) {
  int pixels=linux_font_pixels(16);
  int measured=text_width_pixels(text,pixels);
  if (measured>box.w) {
    pixels=pixels*box.w/measured;
    if (pixels<10) pixels=10;
  }
  row_label_pixels(box.x,box.y,box.w,box.h,text,ink,pixels,false);
}
static inline void setup_header(int w,enum Icon icon,unsigned title,unsigned subtitle,bool disk_step) {
  control_card(14,12,w-28,104);
  rounded(29,28,41,41,10,TINT);
  linux_icon(icon,36,35,27,ACCENT,0);
  const char *heading=tr(title);
  int right=setup_language_button(w).x-9;
  row_label(83,19,right-83,36,heading,INK,text_width(heading)*2<=right-83?2:1,false);
  control_action(right+9,23,114,IC_GLOBE,desktop_locale_name(desktop_locale()),false);
  control_hint(setup_language_button(w),T_sys_language);
  setup_fit_line((struct ControlRect){83,57,w-115,24},tr(subtitle),DIM);
  const char *account=tr(T_setup_step_account), *disk=tr(T_setup_step_disk);
  int x=83, y=89;
  rounded(x,y-3,18,18,9,disk_step?0x338756u:ACCENT);
  linux_icon(IC_CHECK,x+3,y,12,ON_ACCENT,0);
  label(x+25,y,account,disk_step?DIM:INK,1,w-32);
  x+=text_width(account)+34;
  rect(x,y+6,28,1,LINE);
  x+=38;
  rounded(x,y-3,18,18,9,disk_step?ACCENT:CONTROL_BOUNDARY);
  if (disk_step) linux_icon(IC_CHECK,x+3,y,12,ON_ACCENT,0);
  else rounded(x+1,y-2,16,16,8,PAPER);
  label(x+25,y,disk,disk_step?INK:DIM,1,w-32);
}
static inline void setup_footer(int w,int h) {
  rect(14,h-SETUP_FOOTER_HEIGHT-8,w-28,1,LINE);
}
