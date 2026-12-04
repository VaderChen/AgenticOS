#pragma once
#include "controls.h"
#include <stddef.h>

struct ListView {
  struct ControlRect area;
  int row_height, rows;
};

static inline struct ListView list_view(struct ControlRect area, int row_height) {
  int rows = area.h > 0 ? area.h / row_height : 0;
  area.h = rows * row_height;
  return (struct ListView){area, row_height, rows};
}
static inline bool control_contains(struct ControlRect r, int x, int y) {
  return x >= r.x && x < r.x+r.w && y >= r.y && y < r.y+r.h;
}
static inline int list_view_hit(struct ListView list, int x, int y) {
  return control_contains(list.area,x,y) ? (y-list.area.y)/list.row_height : -1;
}
static inline struct ControlRect list_view_row(struct ListView list, int row) {
  return (struct ControlRect){list.area.x, list.area.y+row*list.row_height,
                              list.area.w, list.row_height};
}
static inline void list_view_row_draw(struct ControlRect r, bool selected, bool alternate) {
  if (selected || alternate)
    rounded(r.x,r.y+2,r.w,r.h-4,8,selected ? TINT : ROW_SURFACE);
}

struct ScrollBar {
  struct ControlRect track, thumb;
  size_t last;
};

/* 保留寬鬆的觸控範圍，僅在中央繪製細滑塊。 */
static inline struct ScrollBar scroll_bar(struct ControlRect track, size_t entries,
                                         size_t visible, size_t first) {
  struct ScrollBar bar = {.track = track};
  if (!visible || entries <= visible || track.h <= 26) return bar;
  int height = (int)((double)track.h * ((double)visible / (double)entries));
  if (height < 24) height = 24;
  if (height >= track.h) height = track.h-1;
  bar.last = entries-visible;
  if (first > bar.last) first = bar.last;
  int distance = (int)((track.h-height)*((double)first/(double)bar.last)+0.5);
  bar.thumb = (struct ControlRect){track.x, track.y+distance, track.w, height};
  return bar;
}
static inline size_t scroll_bar_offset(struct ScrollBar bar, int y, int grab) {
  if (!bar.last) return 0;
  int room = bar.track.h-bar.thumb.h, distance = y-grab-bar.track.y;
  if (distance <= 0) return 0;
  if (distance >= room) return bar.last;
  return (size_t)(bar.last*((double)distance/room)+0.5);
}
static inline void scroll_bar_draw(struct ScrollBar bar, bool dragging) {
  if (!bar.last) return;
  int x = bar.track.x + (bar.track.w-6)/2;
  if (dragging) rounded(x-2,bar.track.y,10,bar.track.h,5,ROW_SURFACE);
  rounded(x,bar.thumb.y,6,bar.thumb.h,3,dragging ? ACCENT : 0x828e9e);
}

static inline int tree_view_indent(struct ControlRect row, int depth) {
  int indent = depth*12, limit = row.w > 76 ? row.w-76 : 0;
  return indent < limit ? indent : limit;
}
static inline bool tree_view_disclosure_hit(struct ControlRect row, int depth, int x) {
  int start = row.x + tree_view_indent(row,depth);
  return x >= start && x < start+28;
}
static inline void tree_view_draw_row(struct ControlRect row, int depth, bool expanded,
                                      bool branch, bool selected, enum Icon icon, const char *text) {
  list_view_row_draw(row,selected,false);
  int x = row.x + tree_view_indent(row,depth);
  if (branch) linux_icon(expanded ? IC_DOWN : IC_FORWARD,x+5,row.y+(row.h-16)/2,16,DIM,0);
  linux_icon(icon,x+28,row.y+(row.h-18)/2,18,ACCENT,0);
  int start = x+52;
  row_label(start,row.y,row.x+row.w-start-4,row.h,text,INK,1,false);
}
