#pragma once
#include "controls.h"

static inline void control_wrapped_hint(struct ControlRect r,const char *text) {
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
    row_label_pixels(r.x,r.y,r.w,20,line,DIM,14,false);
    text=p;
    while (*text==' ') ++text;
    r.y+=20;
    r.h-=20;
  }
}
