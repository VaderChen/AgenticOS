#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { CURSOR_HEIGHT = 16, CURSOR_WIDTH = 16 };
enum CursorShape {
  POINTER_ARROW, POINTER_TEXT, POINTER_HAND, POINTER_MOVE, POINTER_CROSS,
  POINTER_HORIZONTAL, POINTER_VERTICAL, POINTER_NW_SE, POINTER_NE_SW,
  POINTER_COPY, POINTER_NO_DROP, POINTER_SHAPES
};
struct DesktopCursor {
  unsigned x, y;
  uint32_t outline, fill;
  enum CursorShape shape;
};
enum CursorOutput { CURSOR_SOFTWARE, CURSOR_PREPARED, CURSOR_HARDWARE, CURSOR_FAILED };

static inline enum CursorShape cursor_for_edges(bool left,bool right,bool top,bool bottom) {
  if (left || right) {
    if (top || bottom) return left==top ? POINTER_NW_SE : POINTER_NE_SW;
    return POINTER_HORIZONTAL;
  }
  return top || bottom ? POINTER_VERTICAL : POINTER_MOVE;
}

static inline int cursor_hot_x(enum CursorShape s) {
  return s==POINTER_ARROW ? 0 : s==POINTER_HAND ? 5 : 7;
}
static inline int cursor_hot_y(enum CursorShape s) {
  return s==POINTER_ARROW ? 0 : s==POINTER_HAND ? 1 : 7;
}

// 相對於中心的實心圖形。硬體游標與軟體疊圖共用輪廓及點擊熱點。
static inline bool cursor_core(enum CursorShape shape,int x,int y) {
  int a=x<0?-x:x, b=y<0?-y:y;
  switch (shape) {
  case POINTER_COPY:
    return (a<=1 && b<=5) || (b<=1 && a<=5);
  case POINTER_NO_DROP: {
    int r=x*x+y*y;
    return (r>=24 && r<=40) || (r<24 && x-y>=-1 && x-y<=1);
  }
  case POINTER_TEXT: return (x==0 && b<=6) || (b==6 && a<=3);
  case POINTER_HAND:
    return (x>=-2 && x<=-1 && y>=-6 && y<=4) ||
           (x>=0 && x<=5 && y>=-2+x/2 && y<=4) ||
           (x>=-5 && x<-2 && y>=-1 && y<=x+6) ||
           (x>=-1 && x<=4 && y>=4 && y<=6);
  case POINTER_CROSS: return (a==0 && b<=6) || (b==0 && a<=6);
  case POINTER_MOVE:
  case POINTER_HORIZONTAL:
  case POINTER_VERTICAL:
    return (shape!=POINTER_VERTICAL && ((b==0 && a<=6) || (a>=3 && a+b<=6))) ||
           (shape!=POINTER_HORIZONTAL && ((a==0 && b<=6) || (b>=3 && a+b<=6)));
  case POINTER_NE_SW: x=-x; /* fall through */
  case POINTER_NW_SE:
    return (x==y && a<=5) || (x*y>0 && a<=5 && b<=5 && a+b>=6);
  default: return false;
  }
}
// 0 透明、1 外框、2 內色。保留既有箭頭的像素與熱點。
static inline unsigned cursor_pixel(enum CursorShape shape,unsigned x,unsigned y) {
  if (x>=CURSOR_WIDTH || y>=CURSOR_HEIGHT) return 0;
  if (shape==POINTER_ARROW) return x>y/2 ? 0 : (!x || x==y/2) ? 1 : 2;
  int u=(int)x-7,v=(int)y-7;
  if (cursor_core(shape,u,v)) return 2;
  return cursor_core(shape,u-1,v) || cursor_core(shape,u+1,v) ||
         cursor_core(shape,u,v-1) || cursor_core(shape,u,v+1);
}
