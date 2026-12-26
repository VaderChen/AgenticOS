#define _POSIX_C_SOURCE 200809L
#include "wifi-saved.h"
#include "../ui/collection.h"
#include "strings.h"
#include "../ui/surface.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef WIFI_STATE_DIR
#define WIFI_STATE_DIR "/run/agenticos-wifi"
#endif
enum { LIMIT = 64, TOP = 49, ROW_H = 42, FOOT_H = 77 };
struct SavedNetwork { char id[65], name[97]; };
static struct SavedNetwork rows[LIMIT], confirm;
static size_t count, selected, top, visible_rows=1;
static bool valid, forget_focused;
enum SavedFocus { SAVED_BACK, SAVED_LIST, SAVED_CONNECT, SAVED_FORGET, SAVED_CONTROLS };
static enum SavedFocus focus;
static int result;
static struct ScrollBarInput scroll;
static char pending[7];
static uint64_t deadline, next_read;

static struct ListView list(int w,int h) {
  return list_view((struct ControlRect){12,TOP,w-42,h-TOP-FOOT_H},ROW_H);
}
static struct ScrollBar bar(int w,int h) {
  struct ListView view = list(w,h);
  return scroll_bar((struct ControlRect){w-28,TOP,20,view.area.h},count,(size_t)view.rows,top);
}
static bool selection_visible(void) { return selected>=top && selected-top<visible_rows; }
static void reveal_selection(void) {
  if (selected<top) top=selected;
  else if (!selection_visible()) top=selected-visible_rows+1;
}
static void read_saved(void) {
  FILE *file = fopen(WIFI_STATE_DIR "/saved","r");
  bool available = file != NULL;
  struct SavedNetwork incoming[LIMIT] = {0};
  size_t n = 0;
  if (file) {
    char line[180];
    while (n < LIMIT && fgets(line,sizeof line,file)) {
      char *tab = strchr(line,'\t'), *end = strchr(line,'\n');
      if (!end) { available = false; break; }
      if (!tab) continue;
      *tab = *end = 0;
      size_t id = strlen(line), name = strlen(tab+1);
      if (id < 2 || id >= sizeof incoming[0].id || id % 2 ||
          strspn(line,"0123456789abcdef") != id || !name || name >= sizeof incoming[0].name) continue;
      strcpy(incoming[n].id,line);
      strcpy(incoming[n].name,tab+1);
      ++n;
    }
    fclose(file);
  }
  if (n == count && valid == available && !memcmp(rows,incoming,sizeof rows)) return;
  const char *id = selected < count ? rows[selected].id : "";
  bool reveal=selection_visible() && !scroll.dragging;
  size_t keep=scroll_step(selected,n ? n-1 : 0,0);
  for (size_t i = 0; i < n; ++i) if (!strcmp(id,incoming[i].id)) { keep = i; break; }
  memcpy(rows,incoming,sizeof rows);
  count = n;
  valid = available;
  selected = keep;
  top=scroll_step(top,scroll_last(count,visible_rows),0);
  if (reveal) reveal_selection();
  if (!count) focus=SAVED_BACK;
  desktop_invalidate();
}
bool wifi_saved_has(const char *ssid) {
  for (size_t i=0;i<count;++i) if (!strcmp(rows[i].name,ssid)) return true;
  return false;
}
void wifi_saved_open(void) {
  wifi_saved_close();
  scroll = (struct ScrollBarInput){0};
  next_read = 0;
  read_saved();
  focus=count ? SAVED_LIST : SAVED_BACK;
}
void wifi_saved_close(void) {
  confirm.id[0] = 0;
  scroll.dragging = false;
}

static void submit(const char *action,const char *id) {
  if (*pending) return;
  char file[] = WIFI_STATE_DIR "/ui-manage.XXXXXX";
  int fd = mkstemp(file);
  result = -1;
  if (fd >= 0) {
    const char *token = file+sizeof file-sizeof pending;
    bool written = dprintf(fd,"%s %s %s\n",action,id,token) > 0 && !fsync(fd);
    bool closed = !close(fd);
    if (written && closed && !link(file,WIFI_STATE_DIR "/manage")) {
      memcpy(pending,token,sizeof pending);
      deadline = hal.millis()+12000;
      result = 0;
    }
    unlink(file);
  }
  desktop_invalidate();
}
void wifi_saved_poll(bool visible,uint64_t now) {
  if (*pending) {
    char file[sizeof WIFI_STATE_DIR+sizeof pending+8];
    snprintf(file,sizeof file,WIFI_STATE_DIR "/reply-%s",pending);
    FILE *reply = fopen(file,"r");
    if (reply || now >= deadline) {
      bool received = reply != NULL;
      char text[12] = "";
      if (reply) { (void)fgets(text,sizeof text,reply); fclose(reply); unlink(file); }
      result = !received ? -2 : !strcmp(text,"ok\n") ? 1 : -1;
      *pending = 0;
      next_read = 0;
      if (visible) desktop_invalidate();
    }
  }
  if (!visible) return;
  if (now >= next_read) { next_read = now+1000; read_saved(); }
  if (scroll_bar_tick(&scroll,now)) desktop_invalidate();
}
static struct ControlRect action_box(int w,int h,bool forget) {
  return (struct ControlRect){forget ? w-166 : 14,h-43,152,36};
}
static struct ControlRect network_action(int h,bool forget) {
  return (struct ControlRect){14+(forget ? 48 : 0),h-43,40,36};
}
static const struct ControlRect back_box = {10,6,40,36};
static void ask_forget(void) {
  if (*pending || selected >= count) return;
  confirm = rows[selected];
  forget_focused = false;
}
static void connect_selected(void) {
  if (selected>=count || *pending) return;
  if (!selection_visible()) reveal_selection();
  else submit("connect",rows[selected].id);
}
static void finish_forget(bool forget) {
  if (forget) submit("forget",confirm.id);
  confirm.id[0] = 0;
}
void wifi_saved_draw(int w,int h) {
  bool focused=window_focus()==WIN_WIFI;
  if (focused && !*confirm.id && focus==SAVED_BACK) control_focus_outline(back_box);
  control_icon_action(back_box,IC_BACK,T_back,false);
  row_label(62,back_box.y,w-77,back_box.h,tr(T_wifi_saved),INK,1,false);
  if (*confirm.id) {
    control_card(12,TOP,w-24,120);
    label(24,TOP+16,confirm.name,INK,1,w-24);
    wrap(24,TOP+47,w-24,tr(T_wifi_saved_confirm),TOP+47,TOP+108,DIM);
    struct ControlRect cancel = action_box(w,h,false), forget = action_box(w,h,true);
    if (focused) control_focus_outline(forget_focused ? forget : cancel);
    control_action(cancel.x,cancel.y,cancel.w,IC_CLOSE,tr(T_cancel_action),false);
    control_action(forget.x,forget.y,forget.w,IC_DELETE,tr(T_wifi_saved_forget),true);
    return;
  }
  struct ListView view = list(w,h);
  bool reveal=selection_visible() && !scroll.dragging;
  visible_rows=view.rows>0 ? (size_t)view.rows : 1;
  size_t last = scroll_last(count,(size_t)view.rows);
  if (top > last) top = last;
  if (reveal) reveal_selection();
  for (int row=0; row<view.rows && top+(size_t)row<count; ++row) {
    size_t index = top+(size_t)row;
    struct ControlRect box = list_view_row(view,row);
    if (focused && focus==SAVED_LIST && index==selected) {
      struct ControlRect outline={box.x+2,box.y+2,box.w-4,box.h-4};
      control_focus_outline(outline);
      control_row(outline.x,outline.y,outline.w,outline.h,true);
    } else list_view_row_draw(box,index==selected,(row&1)!=0);
    linux_icon(IC_WIFI,box.x+9,box.y+10,20,index == selected ? ACCENT : DIM,3);
    row_label(box.x+42,box.y,box.w-54,box.h,rows[index].name,INK,1,false);
  }
  scroll_bar_draw(bar(w,h),&scroll);
  if (!count) label(17,TOP+15,tr(valid ? T_wifi_saved_empty : T_monitor_unavailable),DIM,1,w-18);
  int y = h-67;
  if (*pending) {
    linux_activity(16,y-3,ACCENT);
    label(43,y,tr(T_wifi_saved_wait),DIM,1,w-16);
  } else {
    if (result) label(16,y,tr(result > 0 ? T_wifi_saved_applied : result == -2 ? T_wifi_saved_timeout : T_wifi_apply_failed),DIM,1,w-16);
    if (count) {
      if (focused && (focus==SAVED_CONNECT || focus==SAVED_FORGET))
        control_focus_outline(network_action(h,focus==SAVED_FORGET));
      control_icon_action(network_action(h,false),IC_WIFI,T_connect,true);
      control_icon_action(network_action(h,true),IC_DELETE,T_wifi_saved_forget,false);
    }
  }
}
bool wifi_saved_tap(int x,int y,int w,int h) {
  if (control_contains(back_box,x,y)) {
    if (*confirm.id) { finish_forget(false); return true; }
    return false;
  }
  if (*confirm.id) {
    if (control_contains(action_box(w,h,true),x,y)) finish_forget(true);
    else if (control_contains(action_box(w,h,false),x,y)) finish_forget(false);
  } else if (scroll_bar_press(bar(w,h),&scroll,x,y,hal.millis(),&top)) {
    desktop_invalidate();
  } else {
    int row = list_view_hit(list(w,h),x,y);
    if (row >= 0 && top+(size_t)row<count) {
      selected=top+(size_t)row;
      focus=SAVED_LIST;
    }
    else if (selected < count && !*pending) {
      if (control_contains(network_action(h,true),x,y)) { focus=SAVED_FORGET; ask_forget(); }
      else if (control_contains(network_action(h,false),x,y)) { focus=SAVED_CONNECT; connect_selected(); }
    }
  }
  desktop_invalidate();
  return true;
}
bool wifi_saved_key(unsigned key,bool reverse,int h) {
  bool activate=key==KEY_ENTER || key==KEY_KP_ENTER || key==KEY_SPACE;
  if (*confirm.id) {
    if (key == KEY_ESCAPE) finish_forget(false);
    else if (key == KEY_TAB || key == KEY_LEFT || key == KEY_RIGHT) forget_focused = !forget_focused;
    else if (activate) finish_forget(forget_focused);
  } else if (key == KEY_ESCAPE) return false;
  else if (key==KEY_TAB) {
    unsigned available=!count ? 1 : *pending ? 2 : SAVED_CONTROLS;
    if (focus>=available) focus=SAVED_LIST;
    focus=(focus+(reverse ? available-1 : 1))%available;
    if (focus==SAVED_LIST) reveal_selection();
  } else if (count && (key==KEY_UP || key==KEY_DOWN || key==KEY_PAGEUP || key==KEY_PAGEDOWN ||
                       key==KEY_HOME || key==KEY_END)) {
    int visible = list(400,h).rows;
    if (visible < 1) visible = 1;
    int step = key == KEY_UP ? -1 : key == KEY_DOWN ? 1 : key == KEY_PAGEUP ? -visible : visible;
    visible_rows=(size_t)visible;
    selected=key==KEY_HOME ? 0 : key==KEY_END ? count-1 : scroll_step(selected,count-1,step);
    focus=SAVED_LIST;
    reveal_selection();
    scroll_bar_show(&scroll,hal.millis());
  } else if (key == KEY_DELETE) ask_forget();
  else if (activate) {
    if (focus==SAVED_BACK) return false;
    if (focus==SAVED_FORGET) ask_forget();
    else connect_selected();
  }
  desktop_invalidate();
  return true;
}
void wifi_saved_hover(int x,int y,int w,int h) {
  if (!*confirm.id && scroll_bar_hover(bar(w,h),&scroll,x,y,hal.millis())) desktop_invalidate();
}
void wifi_saved_scroll(int lines,int h) {
  if (*confirm.id) return;
  top = scroll_step(top,bar(400,h).last,lines);
  scroll_bar_show(&scroll,hal.millis());
  desktop_invalidate();
}
bool wifi_saved_motion(int y,bool down,int w,int h) {
  if (!scroll.dragging) return false;
  if (scroll_bar_motion(bar(w,h),&scroll,y,down,hal.millis(),&top)) desktop_invalidate();
  return true;
}
