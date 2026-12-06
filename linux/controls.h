#pragma once
#include "icons.h"
#include "windows.h"
#include "../kernel/ui.h"

static inline void control_face(int x, int y, int w, int h, bool primary) {
  rounded(x, y + 1, w, h, CONTROL_RADIUS, CONTROL_EDGE);
  rounded(x, y, w, h - 1, CONTROL_RADIUS, primary ? ACCENT : PAPER);
}
static inline void control_action(int x, int y, int w, enum Icon icon, const char *text, bool primary) {
  control_face(x, y, w, 36, primary);
  unsigned ink = primary ? PAPER : INK;
  int inset = (w - 26 - text_width(text)) / 2;
  if (inset < 5) inset = 5;
  linux_icon(icon, x + inset, y + 8, 20, ink, 0);
  row_label(x + inset + 26, y, w - inset - 31, 36, text, ink, 1, false);
}
static inline void control_field(int x, int y, int w, int h, bool focus) {
  int edge = focus ? 2 : 1;
  rounded(x, y, w, h, CONTROL_RADIUS, focus ? ACCENT : LINE);
  rounded(x + edge, y + edge, w - edge*2, h - edge*2, CONTROL_RADIUS - edge, PAPER);
}
static inline void control_row(int x, int y, int w, int h, bool selected) {
  rounded(x, y, w, h, CONTROL_RADIUS, selected ? TINT : ROW_SURFACE);
}

/* 分類卡片採同一外框。可深入的卡片共用右下角按鈕的繪製與點擊範圍。 */
struct ControlRect { int x, y, w, h; };
void control_hint(struct ControlRect target, unsigned title);
void control_hint_owner(enum WinId owner);
static inline void control_icon_action(struct ControlRect box, enum Icon icon, unsigned title, bool selected) {
  control_face(box.x,box.y,box.w,box.h,selected);
  linux_icon(icon,box.x+(box.w-20)/2,box.y+(box.h-20)/2,20,selected ? PAPER : INK,0);
  control_hint(box,title);
}
static inline void control_card(int x, int y, int w, int h) {
  rounded(x, y, w, h, CONTROL_RADIUS, LINE);
  rounded(x + 1, y + 1, w - 2, h - 2, CONTROL_RADIUS - 1, PAPER);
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
static inline void control_detail_title(int x, int right, const char *text, unsigned back_hint) {
  if (back_hint) {
    linux_icon(IC_BACK, x, 14, 24, ACCENT, 0);
    control_hint((struct ControlRect){x-4,4,36,42},back_hint);
  }
  int start = x + (back_hint ? 36 : 0);
  row_label(start, 4, right - start, 44, text, INK, 2, false);
}
