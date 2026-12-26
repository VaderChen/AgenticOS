#pragma once
#include "font.h"
#include "icons.h"
#include "../shell/windows.h"
#include "../../kernel/ui.h"

#include "../../kernel/richtext.h"
#include <string.h>

static inline void control_face(int x, int y, int w, int h, bool primary) {
  int radius = (int)theme_drawing_spec(theme_drawing()).radius;
  rounded(x,y,w,h,radius,primary ? ACCENT : CONTROL_BOUNDARY);
  rounded(x+1,y+1,w-2,h-2,radius-1,primary ? ACCENT : PAPER);
}
static inline void control_action(int x, int y, int w, enum Icon icon, const char *text, bool primary) {
  control_face(x, y, w, 36, primary);
  unsigned ink = primary ? ON_ACCENT : INK;
  int measured = text_width(text), pixels = 0;
  int available = w-36;
  if (available > 0 && measured > available) {
    pixels = linux_font_pixels(15);
    if (pixels > 32) pixels = 32;
    while (pixels > 10 && text_width_pixels(text,pixels) > available) --pixels;
    measured = text_width_pixels(text,pixels);
  }
  int inset = (w - 26 - measured) / 2;
  if (inset < 5) inset = 5;
  linux_icon(icon, x + inset, y + 8, 20, ink, 0);
  if (pixels) row_label_pixels(x+inset+26,y,w-inset-31,36,text,ink,pixels,false);
  else row_label(x+inset+26,y,w-inset-31,36,text,ink,1,false);
}
static inline void control_field(int x, int y, int w, int h, bool focus) {
  int edge = focus ? 2 : 1;
  int radius = (int)theme_drawing_spec(theme_drawing()).radius;
  rounded(x,y,w,h,radius,focus ? ACCENT : CONTROL_BOUNDARY);
  rounded(x+edge,y+edge,w-edge*2,h-edge*2,radius-edge,PAPER);
}
static inline void control_row(int x, int y, int w, int h, bool selected) {
  rounded(x,y,w,h,(int)theme_drawing_spec(theme_drawing()).radius,selected ? TINT : ROW_SURFACE);
}

/* 分類卡片採同一外框。可深入的卡片共用右下角按鈕的繪製與點擊範圍。 */
struct ControlRect { int x, y, w, h; };
enum { CONTROL_QUICK_WIDTH = 40, CONTROL_QUICK_HEIGHT = 36, CONTROL_QUICK_GAP = 8 };
enum { CONTROL_SWITCH_WIDTH = 30, CONTROL_SWITCH_HEIGHT = 16, CONTROL_SWITCH_INSET = 2 };
static inline struct ControlRect control_quick_button(int x,int y) {
  return (struct ControlRect){x,y,CONTROL_QUICK_WIDTH,CONTROL_QUICK_HEIGHT};
}
void control_hint(struct ControlRect target, unsigned title);
void control_hint_owner(enum WinId owner);
static inline void control_focus_outline(struct ControlRect box) {
  rounded(box.x-2,box.y-2,box.w+4,box.h+4,(int)theme_drawing_spec(theme_drawing()).radius+2,ACCENT);
}
static inline void control_switch(struct ControlRect box,bool on,bool focused) {
  int h = box.h < CONTROL_SWITCH_HEIGHT ? box.h : CONTROL_SWITCH_HEIGHT;
  int w = box.w < CONTROL_SWITCH_WIDTH ? box.w : CONTROL_SWITCH_WIDTH;
  int x = box.x+box.w-w, y = box.y+(box.h-h)/2;
  int inset = CONTROL_SWITCH_INSET, thumb = h-2*inset;
  if (thumb <= 0 || w < h) return;
  if (focused) rounded(x-2,y-2,w+4,h+4,h/2+2,ACCENT);
  rounded(x,y,w,h,h/2,on ? ACCENT : DIM);
  rounded(x+(on ? w-thumb-inset : inset),y+inset,thumb,thumb,thumb/2,on ? ON_ACCENT : PAPER);
}
/* 視窗內的對話框可以攔住後方內容區的提示。 */
static inline void control_hint_block(struct ControlRect area) {
  control_hint(area,0);
}
static inline void control_draw_icon(struct ControlRect box,enum Icon icon,bool selected,bool enabled) {
  control_face(box.x,box.y,box.w,box.h,selected);
  linux_icon(icon,box.x+(box.w-20)/2,box.y+(box.h-20)/2,20,selected ? ON_ACCENT : enabled ? INK : DIM,0);
}
static inline void control_icon_face(struct ControlRect box, enum Icon icon, bool selected) {
  control_draw_icon(box,icon,selected,true);
}
static inline void control_icon_action(struct ControlRect box, enum Icon icon, unsigned title, bool selected) {
  control_icon_face(box,icon,selected);
  control_hint(box,title);
}
/* 視窗、卡片與桌面小工具使用同一條內緣高光及主題識別色。 */
static inline void control_panel_rim(int x,int y,int w,int radius) {
  int span = w-2*radius-2;
  if (span <= 0) return;
  int left = x+radius+1;
  rect(left,y+1,span,1,PANEL_RIM);
  unsigned accent = theme_drawing_spec(theme_drawing()).accent_length;
  if (accent) rect(left,y+1,span < (int)accent ? span : (int)accent,1,ACCENT);
}
static inline void control_card(int x, int y, int w, int h) {
  int radius = (int)theme_drawing_spec(theme_drawing()).radius;
  rounded(x,y,w,h,radius,LINE);
  rounded(x+1,y+1,w-2,h-2,radius-1,PAPER);
  if (h > 3) control_panel_rim(x,y,w,radius);
}
/* 同一排的分段按鈕共用軌道，繪圖與點擊使用相同的區段邊界。 */
static inline struct ControlRect control_segment(struct ControlRect bar,int index,int count) {
  if (count<=0 || index<0 || index>=count || bar.w<count) return (struct ControlRect){0};
  int start=bar.w*index/count;
  return (struct ControlRect){bar.x+start,bar.y,bar.w*(index+1)/count-start,bar.h};
}
static inline void control_fit_caption(struct ControlRect r,const char *text,unsigned ink,int pixels,bool center) {
  if (r.w<=0 || r.h<=0) return;
  while (pixels>12 && text_width_pixels(text,pixels)>r.w) --pixels;
  row_label_pixels(r.x,r.y,r.w,r.h,text,ink,pixels,center);
}
static inline void control_segment_focus(struct ControlRect bar) {
  rounded(bar.x-2,bar.y-2,bar.w+4,bar.h+4,bar.h/2+2,ACCENT);
}
static inline void control_segments(struct ControlRect bar,const unsigned *titles,int count,int selected) {
  if (count<=0 || bar.w<count*10 || bar.h<12) return;
  rounded(bar.x,bar.y,bar.w,bar.h,bar.h/2,LINE);
  rounded(bar.x+1,bar.y+1,bar.w-2,bar.h-2,bar.h/2-1,ROW_SURFACE);
  for (int i=0;i<count;++i) {
    struct ControlRect r=control_segment(bar,i,count);
    if (i==selected) rounded(r.x+2,r.y+2,r.w-4,r.h-4,r.h/2-2,ACCENT);
    r.x+=5;
    r.w-=10;
    control_fit_caption(r,tr(titles[i]),i==selected ? ON_ACCENT : INK,linux_font_pixels(15),true);
  }
}
static inline void control_switch_row(struct ControlRect box,const char *title,bool on,bool focused) {
  int switch_x = box.w-10-CONTROL_SWITCH_WIDTH;
  control_card(box.x,box.y,box.w,box.h);
  row_label(box.x+10,box.y,switch_x-18,box.h,title,INK,1,false);
  control_switch((struct ControlRect){box.x+switch_x,box.y,CONTROL_SWITCH_WIDTH,box.h},on,focused);
}
static inline void control_hint_label(int x,int y,int w,const char *title) {
  control_card(x,y,w,30);
  row_label(x+6,y,w-12,30,title,INK,1,true);
}
static inline struct ControlRect card_details_rect(struct ControlRect card) {
  int w = card.w < 138 ? card.w - 16 : 122;
  return (struct ControlRect){card.x + card.w - w - 8, card.y + card.h - 40, w, 34};
}
static inline void control_details(struct ControlRect card, const char *text) {
  struct ControlRect r = card_details_rect(card);
  control_row(r.x, r.y, r.w, r.h, false);
  row_label(r.x + 4, r.y, r.w - 8, r.h, text, ACCENT, 1, true);
}
static inline struct ControlRect control_detail_back(int x) {
  return (struct ControlRect){x-4,4,36,42};
}
/* 保留完整標題供詳情與報告使用，只在畫面上省略過長的尾端。 */
static inline void control_ellipsis(struct ControlRect r,const char *text,unsigned ink,int pixels) {
  if (r.w<=0) return;
  char shortened[576];
  const char *p=text, *end=text;
  int used=0, dots=text_width_pixels("…",pixels);
  while (*p) {
    used+=rich_advance(next_unicode(&p),pixels);
    if (used>r.w) {
      size_t length=(size_t)(end-text);
      memcpy(shortened,text,length);
      memcpy(shortened+length,"…",sizeof "…");
      text=shortened;
      break;
    }
    if (used+dots<=r.w && (size_t)(p-text)<=sizeof shortened-sizeof "…") end=p;
  }
  row_label_pixels(r.x,r.y,r.w,r.h,text,ink,pixels,false);
}

static inline void control_detail_title(int x, int right, const char *text, unsigned back_hint) {
  if (back_hint) {
    linux_icon(IC_BACK, x, 14, 24, ACCENT, 0);
    control_hint(control_detail_back(x),back_hint);
  }
  int start = x + (back_hint ? 36 : 0);
  int width = right-start;
  int measured = text_width(text);
  if (measured>width) {
    control_ellipsis((struct ControlRect){start,4,width,44},text,INK,linux_font_pixels(15));
    return;
  }
  int scale = measured <= width/2 ? 2 : 1;
  row_label(start, 4, width, 44, text, INK, scale, false);
}
