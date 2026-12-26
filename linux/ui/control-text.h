#pragma once
#include "controls.h"

static inline void control_hint_lines(struct ControlRect r,const char *text,bool center) {
  while (*text==' ') ++text;
  while (*text && r.h>=20) {
    const char *p=text,*space=NULL;
    int width=0;
    char line[256];
    while (*p) {
      const char *next=p;
      int advance=rich_advance(next_unicode(&next),14);
      if (*p==' ') space=p;
      if (width+advance>r.w || (size_t)(next-text)>=sizeof line) break;
      width+=advance;
      p=next;
    }
    if (*p && space) p=space;
    if (p==text) break;
    memcpy(line,text,p-text);
    line[p-text]=0;
    row_label_pixels(r.x,r.y,r.w,20,line,DIM,14,center);
    text=p;
    while (*text==' ') ++text;
    r.y+=20;
    r.h-=20;
  }
}

static inline void control_wrapped_hint(struct ControlRect r,const char *text) {
  control_hint_lines(r,text,false);
}

/* 空白頁與錯誤頁只使用內容區。矮視窗先收起圖示，再收起次要說明。 */
static inline void control_status_card(struct ControlRect area,enum Icon icon,
                                       unsigned title,unsigned hint,bool error) {
  if (area.w<48 || area.h<24) return;
  int inset=area.w>=260 ? 16 : 6, width=area.w-2*inset;
  const char *detail=hint ? tr(hint) : NULL;
  int detail_h=detail && area.h>=60 ? (area.h>=82 && text_width_pixels(detail,14)>width ? 40 : 20) : 0;
  int badge=area.h>=114+detail_h && width>=52 ? 48 : 0;
  int content=26+(badge ? badge+10 : 0)+(detail_h ? detail_h+4 : 0);
  int y=area.y+(area.h-content)/2, cx=area.x+area.w/2;
  control_card(area.x,area.y,area.w,area.h);
  if (badge) {
    rounded(cx-24,y,48,48,24,error ? ROW_SURFACE : TINT);
    linux_icon(icon,cx-13,y+11,26,error ? DANGER_INK : ACCENT,0);
    y+=58;
  }
  struct ControlRect line={area.x+inset,y,width,26};
  control_fit_caption(line,tr(title),INK,linux_font_pixels(17),true);
  if (detail_h==40) {
    int line_w=width;
    if (!strchr(detail,' ')) {
      int half=text_width_pixels(detail,14)/2+14;
      if (half<line_w) line_w=half;
    }
    control_hint_lines((struct ControlRect){cx-line_w/2,y+30,line_w,40},detail,true);
  } else if (detail_h) {
    control_fit_caption((struct ControlRect){line.x,y+30,width,20},detail,DIM,14,true);
  }
}

static inline struct ControlRect control_search_clear_box(struct ControlRect field) {
  return (struct ControlRect){field.x+field.w-35,field.y+3,32,field.h-6};
}
static inline int control_search_end(struct ControlRect field,bool populated,unsigned hint) {
  if (!populated) return field.x+field.w-8;
  struct ControlRect clear=control_search_clear_box(field);
  linux_icon(IC_CLOSE,clear.x+(clear.w-16)/2,clear.y+(clear.h-16)/2,16,DIM,0);
  control_hint(clear,hint);
  return clear.x;
}
