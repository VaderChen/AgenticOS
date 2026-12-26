#pragma once
#include "../ui/controls.h"
#include "../ui/font.h"
#include "../ui/surface.h"
#include "strings.h"

enum { SETUP_HEADER_END = 116, SETUP_FOOTER_HEIGHT = 54 };

static inline struct ControlRect setup_language_button(int w) {
  return (struct ControlRect){w-146,23,114,36};
}
static inline int setup_line_pixels(struct ControlRect box,const char *text) {
  int pixels=linux_font_pixels(16);
  if (pixels>box.h-3) pixels=box.h-3;
  while (pixels>10 && text_width_pixels(text,pixels)>box.w) --pixels;
  return pixels;
}
static inline void setup_fit_line(struct ControlRect box,const char *text,unsigned ink) {
  row_label_pixels(box.x,box.y,box.w,box.h,text,ink,setup_line_pixels(box,text),false);
}
static inline void setup_action(struct ControlRect box,enum Icon icon,const char *text,bool enabled) {
  struct ControlRect caption={box.x+31,box.y,box.w-39,box.h};
  int pixels=setup_line_pixels(caption,text);
  int inset=box.w-29-text_width_pixels(text,pixels);
  inset=inset>10 ? inset/2 : 5;
  unsigned ink=enabled?ON_ACCENT:DIM;
  control_face(box.x,box.y,box.w,box.h,enabled);
  linux_icon(icon,box.x+inset,box.y+(box.h-20)/2,20,ink,0);
  row_label_pixels(caption.x,caption.y,caption.w,caption.h,text,ink,pixels,true);
}
static inline void setup_header(int w,enum Icon icon,unsigned title,unsigned subtitle) {
  control_card(14,12,w-28,104);
  rounded(29,28,41,41,10,TINT);
  linux_icon(icon,36,35,27,ACCENT,0);
  const char *heading=tr(title);
  int right=setup_language_button(w).x-9;
  control_fit_caption((struct ControlRect){83,19,right-83,36},heading,INK,26,false);
  control_action(right+9,23,114,IC_GLOBE,desktop_locale_name(desktop_locale()),false);
  control_hint(setup_language_button(w),T_sys_language);
  setup_fit_line((struct ControlRect){83,57,w-115,24},tr(subtitle),DIM);
}
static inline void setup_steps(int w,bool disk_step) {
  const char *account=tr(T_setup_step_account), *disk=tr(T_setup_step_disk);
  int x=83, y=84, right_edge=w-108;
  struct ControlRect account_step={x+25,y,(right_edge-x-88)/2,22};
  int account_width=text_width_pixels(account,setup_line_pixels(account_step,account));
  rounded(x,y+2,18,18,9,disk_step?0x338756u:ACCENT);
  linux_icon(IC_CHECK,x+3,y+5,12,ON_ACCENT,0);
  setup_fit_line(account_step,account,disk_step?DIM:INK);
  x+=account_width+34;
  rect(x,y+11,28,1,LINE);
  x+=38;
  rounded(x,y+2,18,18,9,disk_step?ACCENT:CONTROL_BOUNDARY);
  if (disk_step) linux_icon(IC_CHECK,x+3,y+5,12,ON_ACCENT,0);
  else rounded(x+1,y+3,16,16,8,PAPER);
  setup_fit_line((struct ControlRect){x+25,y,right_edge-x-25,22},disk,disk_step?INK:DIM);
}
static inline void setup_footer(int w,int h) {
  rect(14,h-SETUP_FOOTER_HEIGHT-8,w-28,1,LINE);
}
