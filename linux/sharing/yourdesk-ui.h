#pragma once
#include "../ui/controls.h"
#include "../theme.h"

// 與 YourDesk 桌面版共用配色，暗色模式沿用系統主題。
static inline unsigned yd_color(unsigned light,unsigned dark) {
  return theme_is_dark(theme_drawing()) ? dark:light;
}
#define YD_BG yd_color(0xf3f6f4,0x17221e)
#define YD_PAPER yd_color(0xffffff,0x202f29)
#define YD_SIDE yd_color(0xf9fbfa,0x1d2924)
#define YD_LINE yd_color(0xdbe4de,0x40584d)
#define YD_TEXT yd_color(0x293a32,0xe5f0eb)
#define YD_SUB yd_color(0x63796d,0xb3c6bd)
#define YD_GREEN yd_color(0x176d52,0x82d6b7)
#define YD_PALE yd_color(0xe8f1eb,0x2a493c)
#define YD_RED yd_color(0xb33734,0xff9890)

static inline void yd_box(struct ControlRect b,unsigned bg,unsigned edge) {
  rounded(b.x,b.y,b.w,b.h,6,edge);
  rounded(b.x+1,b.y+1,b.w-2,b.h-2,5,bg);
}
static inline void yd_text(int x,int y,int w,int h,const char *s,unsigned color,int px,bool bold) {
  if (w>0) row_label_pixels_weight(x,y,w,h,s,color,px,false,bold);
}
static inline void yd_icon(struct ControlRect b,enum Icon icon,unsigned hint,unsigned color) {
  linux_icon(icon,b.x+(b.w-16)/2,b.y+(b.h-16)/2,16,color,0);
  control_hint(b,hint);
}
static inline void yd_button(struct ControlRect b,unsigned key,bool primary) {
  yd_box(b,primary?0x176d52:YD_PAPER,primary?0x176d52:YD_LINE);
  int px=14;
  while (px>10 && text_width_pixels(tr(key),px)>b.w-8) --px;
  row_label_pixels_weight(b.x+3,b.y,b.w-6,b.h,tr(key),primary?0xffffff:YD_TEXT,px,true,true);
}
