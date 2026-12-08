#include "wifi-nearby.h"
#include "collection.h"
#include "surface.h"
#include <stdio.h>
#include <string.h>

enum { LIMIT=64, TOP=71, ROW=34, FOOT=17 };
struct Networks { char names[LIMIT][WIFI_NAME_BYTES]; size_t count; };
static struct Networks live, incoming, drawn;
static struct ListView drawn_list;
static struct ScrollBarInput scroll;
static size_t first, cursor, visible_rows=1;
static bool collecting;

static size_t find_name(const struct Networks *list,const char *name) {
  for (size_t i=0; i<list->count; ++i) if (!strcmp(list->names[i],name)) return i;
  return list->count;
}
static bool append_name(struct Networks *list,const char *entry) {
  char name[WIFI_NAME_BYTES]={0};
  if (list->count==LIMIT || !wifi_decode_ssid(entry,name) || find_name(list,name)<list->count) return false;
  memcpy(list->names[list->count++],name,sizeof name);
  return true;
}
static bool cursor_visible(void) { return cursor>=first && cursor-first<visible_rows; }
static void reveal(void) {
  if (cursor<first) first=cursor;
  else if (!cursor_visible()) first=cursor-visible_rows+1;
}
static void replace(const struct Networks *new) {
  if (live.count==new->count && !memcmp(live.names,new->names,new->count*sizeof new->names[0])) return;
  bool was_visible=cursor_visible();
  size_t selected=cursor<live.count ? find_name(new,live.names[cursor]) : new->count;
  size_t top=first && first<live.count ? find_name(new,live.names[first]) : new->count;
  live=*new;
  if (selected<live.count) cursor=selected;
  else cursor=scroll_step(cursor,live.count ? live.count-1 : 0,0);
  if (top<live.count && !scroll.dragging) first=top;
  first=scroll_step(first,scroll_last(live.count,visible_rows),0);
  if (was_visible && !scroll.dragging) reveal();
  desktop_invalidate();
}
void wifi_nearby_reset(void) {
  collecting=false;
  drawn.count=0;
  first=cursor=0;
  scroll=(struct ScrollBarInput){0};
}
void wifi_nearby_event(enum WifiQueryEvent event,const char *entry) {
  switch(event) {
  case WIFI_LIST: incoming.count=0; collecting=true; break;
  case WIFI_LIST_END:
    if (collecting) replace(&incoming);
    collecting=false;
    break;
  case WIFI_NETWORK:
    if (append_name(collecting ? &incoming : &live,entry) && !collecting) desktop_invalidate();
    break;
  case WIFI_QUERY_ERROR: case WIFI_QUERY_CANCELED: collecting=false; break;
  default: break;
  }
}
void wifi_nearby_read_cache(void) {
  struct Networks names={0};
  FILE *file=fopen("/run/agenticos-wifi/networks","r");
  if (file) {
    char entry[160];
    while (names.count<LIMIT && fgets(entry,sizeof entry,file)) {
      entry[strcspn(entry,"\r\n")]=0;
      append_name(&names,entry);
    }
    fclose(file);
  }
  replace(&names);
}
bool wifi_nearby_has_entries(void) { return live.count!=0; }
static struct ListView list(int w,int h) {
  return list_view((struct ControlRect){w/2+12,TOP,w-w/2-42,h-TOP-FOOT},ROW);
}
static struct ScrollBar bar(int w,int h) {
  struct ListView rows=list(w,h);
  return scroll_bar((struct ControlRect){w-27,TOP,17,rows.area.h},live.count,(size_t)rows.rows,first);
}
void wifi_nearby_draw(int w,int h,bool focused,const char *ssid) {
  drawn_list=list(w,h);
  size_t rows=drawn_list.rows>0 ? (size_t)drawn_list.rows : 1;
  bool keep_visible=rows!=visible_rows && cursor_visible() && !scroll.dragging;
  visible_rows=rows;
  first=scroll_step(first,scroll_last(live.count,rows),0);
  if (keep_visible) reveal();
  drawn.count=0;
  for (int row=0; row<drawn_list.rows && first+(size_t)row<live.count; ++row) {
    size_t index=first+(size_t)row;
    struct ControlRect box=list_view_row(drawn_list,row);
    box.h-=4;
    const char *name=live.names[index];
    bool chosen=!strcmp(name,ssid);
    if (focused && index==cursor) control_focus_outline(box);
    control_row(box.x,box.y,box.w,box.h,chosen || (focused && index==cursor));
    linux_icon(IC_WIFI,box.x+8,box.y+6,18,chosen ? ACCENT : DIM,3);
    row_label(box.x+34,box.y,box.w-56,box.h,name,INK,1,false);
    if (chosen) linux_icon(IC_CHECK,box.x+box.w-24,box.y+7,16,ACCENT,0);
    strcpy(drawn.names[drawn.count++],name);
  }
  scroll_bar_draw(bar(w,h),&scroll);
}
bool wifi_nearby_tap(int x,int y,int w,int h,const char **ssid) {
  *ssid=NULL;
  if (scroll_bar_press(bar(w,h),&scroll,x,y,hal.millis(),&first)) return true;
  int row=list_view_hit(drawn_list,x,y);
  if (row<0 || (size_t)row>=drawn.count || (y-TOP)%ROW>=ROW-4) return false;
  *ssid=drawn.names[row];
  size_t index=find_name(&live,*ssid);
  if (index<live.count) { cursor=index; reveal(); }
  return true;
}
bool wifi_nearby_key(unsigned key) {
  if (!live.count) return false;
  if (key==KEY_HOME || key==KEY_END) cursor=key==KEY_HOME ? 0 : live.count-1;
  else if (key==KEY_UP || key==KEY_DOWN || key==KEY_PAGEUP || key==KEY_PAGEDOWN) {
    int step=key==KEY_UP || key==KEY_DOWN ? 1 : (int)visible_rows;
    cursor=scroll_step(cursor,live.count-1,key==KEY_UP || key==KEY_PAGEUP ? -step : step);
  } else return false;
  reveal();
  scroll_bar_show(&scroll,hal.millis());
  desktop_invalidate();
  return true;
}
const char *wifi_nearby_choose(void) {
  if (cursor>=live.count) return NULL;
  bool visible=cursor_visible();
  reveal();
  if (!visible) { desktop_invalidate(); return NULL; }
  return live.names[cursor];
}
void wifi_nearby_scroll(int x,int y,int w,int h,int lines) {
  struct ScrollBar grip=bar(w,h);
  if (!grip.last || !lines || !control_contains((struct ControlRect){w/2+12,TOP,w-w/2-22,grip.track.h},x,y)) return;
  first=scroll_step(first,grip.last,lines);
  scroll_bar_show(&scroll,hal.millis());
  desktop_invalidate();
}
void wifi_nearby_hover(int x,int y,int w,int h) {
  if (scroll_bar_hover(bar(w,h),&scroll,x,y,hal.millis())) desktop_invalidate();
}
bool wifi_nearby_motion(int y,bool down,int w,int h) {
  if (!scroll.dragging) return false;
  struct ScrollBar grip=bar(w,h);
  bool dragging=down && grip.last;
  if (scroll_bar_motion(grip,&scroll,y,dragging,hal.millis(),&first) || !dragging) desktop_invalidate();
  return true;
}
void wifi_nearby_tick(uint64_t now) {
  if (scroll_bar_tick(&scroll,now)) desktop_invalidate();
}
