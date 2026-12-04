#include "tool-log.h"
#include "collection.h"
#include "strings.h"
#include "surface.h"
#include "windows.h"
#include <stdio.h>
#include <string.h>

enum { ROWS = 48, ROW_HEIGHT = 34, LIST_TOP = 72, WAIT_MS = 30000 };
enum { LOG_BUTTON_X = SIDE + 372, LOG_BUTTON_Y = 12, LOG_BUTTON_W = 156, LOG_BUTTON_H = 32 };

static const struct {
  char code;
  unsigned caption, color;
} states[] = {
  {'r',T_tool_log_returned,INK}, {'f',T_tool_log_failed,0x9b302c},
  {'n',T_tool_log_skipped,DIM}, {'u',T_tool_log_unknown,0x865b1a},
  {'v',T_tool_log_verified,0x286447},
};

struct ToolRow {
  char state, scope[8], name[65];
};
static struct {
  struct ToolRow rows[ROWS];
  struct ScrollBarInput scroll;
  size_t first, count, total, top, requested;
  unsigned nonce;
  uint64_t sent;
  bool loaded, waiting, failed;
} log_view;
static unsigned last_nonce;

static struct ListView layout(int w, int h) {
  return list_view((struct ControlRect){12,LIST_TOP,w-42,h-LIST_TOP-12},ROW_HEIGHT);
}
static struct ScrollBar bar(int w, int h) {
  struct ListView list = layout(w,h);
  return scroll_bar((struct ControlRect){w-27,LIST_TOP,20,list.area.h},
                    log_view.total,(size_t)list.rows,log_view.top);
}
static void request(size_t first) {
  const char *thread = desktop_thread_id();
  if (!*thread) return;
  if (!++last_nonce) ++last_nonce;
  log_view.nonce = last_nonce;
  log_view.sent = hal.millis();
  log_view.requested = first;
  log_view.waiting = true;
  log_view.failed = false;
  char message[84];
  snprintf(message,sizeof message,"%u\t%zu\t%s",log_view.nonce,first,thread);
  send_frame(TOOL_LOG_FRAME,message);
}

void tool_log_button(void) {
  button(LOG_BUTTON_X,LOG_BUTTON_Y,LOG_BUTTON_W,tr(T_tool_log_title),window_focus()==WIN_TOOL_LOG);
}
bool tool_log_button_hit(int x, int y) {
  struct ControlRect bounds = {LOG_BUTTON_X,LOG_BUTTON_Y,LOG_BUTTON_W,LOG_BUTTON_H};
  if (!control_contains(bounds,x,y)) return false;
  bool already_open = window_get(WIN_TOOL_LOG)->open;
  window_open(WIN_TOOL_LOG);
  if (!already_open) tool_log_sync();
  return true;
}
void tool_log_clear(void) { memset(&log_view,0,sizeof log_view); }
void tool_log_sync(void) {
  if (!window_get(WIN_TOOL_LOG)->open) return;
  tool_log_clear();
  request(0);
}

static bool number(const char **text, char delimiter, size_t *value) {
  const char *p = *text;
  if (*p < '0' || *p > '9') return false;
  size_t n = 0;
  do {
    unsigned digit = (unsigned)(*p++-'0');
    if (n > (SIZE_MAX-digit)/10) return false;
    n = n*10+digit;
  } while (*p >= '0' && *p <= '9');
  if (*p != delimiter) return false;
  *value = n;
  *text = p+1;
  return true;
}
void tool_log_frame(const char *text) {
  if (!log_view.waiting) return;
  size_t nonce, first, total;
  if (!number(&text,'\t',&nonce) || nonce != log_view.nonce ||
      !number(&text,'\t',&first) || first != log_view.requested || !number(&text,'\n',&total)) return;
  struct ToolRow rows[ROWS] = {0};
  size_t count = total > first ? total-first : 0;
  if (count > ROWS) count = ROWS;
  for (size_t i = 0; i < count; ++i) {
    if (!*text || text[1] != '\t') return;
    const char *scope = text+2, *end = strchr(scope,'\n');
    const char *tab = strchr(scope,'\t');
    if (!end || !tab || tab > end || (size_t)(tab-scope) >= sizeof rows[i].scope ||
        (size_t)(end-tab) > sizeof rows[i].name) return;
    rows[i].state = *text;
    memcpy(rows[i].scope,scope,(size_t)(tab-scope));
    memcpy(rows[i].name,tab+1,(size_t)(end-tab-1));
    text = end+1;
  }
  if (*text) return;
  memcpy(log_view.rows,rows,count*sizeof rows[0]);
  log_view.first = first;
  log_view.total = total;
  log_view.count = count;
  log_view.loaded = true;
  log_view.waiting = log_view.failed = false;
  desktop_invalidate();
}

static bool in_cache(size_t index) {
  return index >= log_view.first && index-log_view.first < log_view.count;
}
static void change_top(size_t top) {
  log_view.top = top;
  scroll_bar_show(&log_view.scroll,hal.millis());
  desktop_invalidate();
}
static size_t retry_start(void) { return log_view.top > 7 ? log_view.top-7 : 0; }

void tool_log_draw(int w, int h) {
  struct ListView list = layout(w,h);
  size_t last = scroll_last(log_view.total,(size_t)list.rows);
  if (log_view.top > last) log_view.top = last;
  const char *running = desktop_running_tools();
  if (*running) {
    linux_activity(16,9,ACCENT);
    char status[232];
    snprintf(status,sizeof status,"%s · %s",tr(T_tools_running),running);
    row_label(40,3,w-59,34,status,ACCENT,1,false);
  }
  int state_x = w-216;
  control_card(10,36,w-20,h-44);
  row_label(22,40,state_x-28,28,tr(T_tool_log_name),DIM,1,false);
  row_label(state_x,40,w-state_x-32,28,tr(T_tool_log_state),DIM,1,false);
  rect(18,69,w-36,1,LINE);

  size_t end = log_view.top + (size_t)list.rows;
  if (end > log_view.total) end = log_view.total;
  bool missing = log_view.top < end && (!in_cache(log_view.top) || !in_cache(end-1));
  if (missing && !log_view.waiting && !log_view.failed) request(retry_start());
  if (log_view.waiting && (!log_view.loaded || missing)) {
    linux_activity(22,LIST_TOP+10,ACCENT);
    row_label(45,LIST_TOP,w-67,40,tr(T_tool_log_loading),DIM,1,false);
  } else if (log_view.failed) {
    row_label(22,LIST_TOP,w-44,36,tr(T_tool_log_timeout),DIM,1,false);
    button(22,LIST_TOP+44,142,tr(T_hardware_refresh),false);
  } else if (!log_view.total) {
    row_label(22,LIST_TOP,w-44,40,tr(T_tool_log_empty),DIM,1,false);
  } else if (!missing) {
    for (size_t index = log_view.top; index < end; ++index) {
      const struct ToolRow *row = &log_view.rows[index-log_view.first];
      struct ControlRect r = list_view_row(list,(int)(index-log_view.top));
      list_view_row_draw(r,false,index%2 != 0);
      char name[74];
      snprintf(name,sizeof name,"%s%s%s",row->scope,*row->scope ? "." : "",row->name);
      row_label(22,r.y,state_x-30,r.h,*row->name ? name : tr(T_tool_log_unknown_name),INK,1,false);
      unsigned caption = T_tool_log_unknown, color = DIM;
      for (size_t i = 0; i < sizeof states/sizeof *states; ++i) {
        if (states[i].code != row->state) continue;
        caption = states[i].caption;
        color = states[i].color;
        break;
      }
      row_label(state_x,r.y,w-state_x-32,r.h,tr(caption),color,1,false);
    }
  }
  scroll_bar_draw(bar(w,h),&log_view.scroll);
}

void tool_log_tap(int x, int y, int w, int h) {
  if (log_view.failed && control_contains((struct ControlRect){22,LIST_TOP+44,142,32},x,y)) {
    request(retry_start());
    desktop_invalidate();
  } else if (scroll_bar_press(bar(w,h),&log_view.scroll,x,y,hal.millis(),&log_view.top)) {
    desktop_invalidate();
  }
}
void tool_log_scroll(int lines, int h) {
  size_t last = scroll_last(log_view.total,(size_t)layout(0,h).rows);
  change_top(scroll_step(log_view.top,last,lines));
}
bool tool_log_key(unsigned key, bool down, int h) {
  if (!down) return true;
  int page = layout(0,h).rows;
  switch (key) {
  case KEY_ESCAPE: window_close(WIN_TOOL_LOG); break;
  case KEY_UP: tool_log_scroll(-1,h); break;
  case KEY_DOWN: tool_log_scroll(1,h); break;
  case KEY_PAGEUP: tool_log_scroll(-page,h); break;
  case KEY_PAGEDOWN: tool_log_scroll(page,h); break;
  case KEY_HOME: change_top(0); break;
  case KEY_END: change_top(scroll_last(log_view.total,(size_t)page)); break;
  default: break;
  }
  return true;
}
bool tool_log_motion(int y, bool down, int w, int h) {
  if (!log_view.scroll.dragging) return false;
  if (scroll_bar_motion(bar(w,h),&log_view.scroll,y,down,hal.millis(),&log_view.top)) desktop_invalidate();
  return true;
}
void tool_log_hover(int x, int y, int w, int h) {
  if (scroll_bar_hover(bar(w,h),&log_view.scroll,x,y,hal.millis())) desktop_invalidate();
}
void tool_log_tick(uint64_t now) {
  if (log_view.waiting && now-log_view.sent >= WAIT_MS) {
    log_view.waiting = false;
    log_view.failed = true;
    desktop_invalidate();
  }
  if (scroll_bar_tick(&log_view.scroll,now)) desktop_invalidate();
}
