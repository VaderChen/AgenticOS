#pragma once
#include "../ui/controls.h"
#include "strings.h"

/* 同一組邊距、圓角與文字量測供五個時鐘分頁使用。 */
static inline uint32_t clock_tone(uint32_t a,uint32_t b,unsigned weight) {
  a=theme_resolve(a);
  b=theme_resolve(b);
  unsigned other=256-weight;
  return ((((a&0xff00ff)*other+(b&0xff00ff)*weight)>>8)&0xff00ff) |
         ((((a&0x00ff00)*other+(b&0x00ff00)*weight)>>8)&0x00ff00);
}
static inline void clock_card_selected(int x,int y,int w,int h,bool selected) {
  if (w<4 || h<4) return;
  if (theme_effect(THEME_SHADOW))
    rounded(x-1,y+3,w+2,h,12,clock_tone(NAV,CONTROL_EDGE,96));
  if (selected) rounded(x-2,y-2,w+4,h+4,13,ACCENT);
  else rounded(x,y,w,h,11,clock_tone(PANEL_RIM,LINE,80));
  int inset=selected ? 0 : 1;
  rounded(x+inset,y+inset,w-2*inset,h-2*inset,11-inset,clock_tone(PAPER,NAV,78));
}
static inline void clock_card(int x,int y,int w,int h) {
  clock_card_selected(x,y,w,h,false);
}
static inline void clock_caption(struct ControlRect b,const char *title,bool enabled,bool focused) {
  if (focused) control_focus_outline(b);
  control_face(b.x,b.y,b.w,b.h,false);
  int width=b.w-6;
  if (text_width(title)>width) {
    int pixels=15;
    while (pixels>10 && text_width_pixels(title,pixels)>width) --pixels;
    row_label_pixels(b.x+3,b.y,width,b.h,title,enabled ? INK : DIM,pixels,true);
  } else row_label(b.x+3,b.y,width,b.h,title,enabled ? INK : DIM,1,true);
}
static inline void clock_round_action(struct ControlRect b,enum Icon icon,unsigned hint,bool focused) {
  if (focused) rounded(b.x-2,b.y-2,b.w+4,b.h+4,b.h/2+2,CONTROL_BOUNDARY);
  rounded(b.x,b.y,b.w,b.h,b.h/2,clock_tone(ACCENT,PAPER,54));
  rounded(b.x+2,b.y+2,b.w-4,b.h-4,b.h/2-2,ACCENT);
  linux_icon(icon,b.x+(b.w-22)/2,b.y+(b.h-22)/2,22,ON_ACCENT,0);
  control_hint(b,hint);
}
static inline struct ControlRect clock_add_box(int w,unsigned title) {
  int width=text_width(tr(title))+48;
  if (width>w/2) width=w/2;
  return (struct ControlRect){w-14-width,54,width,36};
}
static inline void clock_add_action(struct ControlRect b,unsigned title,bool focused) {
  if (focused) control_focus_outline(b);
  control_action(b.x,b.y,b.w,IC_ADD,tr(title),true);
  control_hint(b,title);
}
