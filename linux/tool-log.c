#include "tool-log.h"
#include "clipboard.h"
#include "collection.h"
#include "input-text.h"
#include "power.h"
#include "strings.h"
#include "surface.h"
#include "windows.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

enum { ROWS = 48, ROW_HEIGHT = 34, LIST_TOP = 72, FILTER_HEIGHT = 77, FILTER_MS = 160, WAIT_MS = 30000,
       RESULT_TOP = 86, RESULT_FOOT = 54, RESULT_BYTES = 4096*3 };
enum { LOG_BUTTON_X = SIDE + 372, LOG_BUTTON_Y = 12, LOG_BUTTON_W = 156, LOG_BUTTON_H = 32 };

static const struct {
  char code;
  unsigned caption, color;
} states[] = {
  {'r',T_tool_log_returned,INK}, {'f',T_tool_log_failed,0x9b302c},
  {'n',T_tool_log_skipped,DIM}, {'u',T_tool_log_unknown,0x865b1a},
  {'v',T_tool_log_verified,0x286447},
};
static const struct { char code; unsigned caption; } filters[] = {
  {'a',T_hardware_all}, {'f',T_tool_log_failed}, {'n',T_tool_log_skipped}, {'u',T_tool_log_unknown},
};
enum { FILTER_COUNT = sizeof filters/sizeof *filters };
static struct {
  char draft[DESKTOP_EDIT_BYTES], query[DESKTOP_EDIT_BYTES];
  char thread[24];
  uint64_t due;
  size_t message;
  enum { PROBE, FILTERABLE, LEGACY } protocol;
  unsigned mode;
  int focused;
  bool editing, question_scope, latest;
} filter = {.focused=-1};

struct ToolRow {
  uint32_t duration_ms;
  bool has_duration;
  char state, scope[8], name[65], reference[55];
};
static struct {
  struct ToolRow rows[ROWS];
  struct ScrollBarInput scroll;
  size_t first, count, total, top, requested, cursor;
  unsigned nonce;
  uint64_t sent;
  bool loaded, waiting, failed;
} log_view = {.cursor=SIZE_MAX};
static struct {
  struct ToolRow row;
  struct ScrollBarInput scroll;
  size_t page, pages, requested, top, extent;
  unsigned nonce;
  int measured_w;
  uint64_t sent;
  char status;
  bool open, waiting, copied, command_copied;
  char body[RESULT_BYTES+1];
} detail;
static unsigned last_nonce;

static int header_shift(void) { return filter.protocol == FILTERABLE ? FILTER_HEIGHT : 0; }
static int table_top(void) { return header_shift()+(filter.message ? 0 : 36); }
static int list_top(void) { return table_top()+LIST_TOP-36; }
static struct ListView layout(int w, int h) {
  return list_view((struct ControlRect){12,list_top(),w-42,h-list_top()-12},ROW_HEIGHT);
}
static struct ScrollBar bar(int w, int h) {
  struct ListView list = layout(w,h);
  return scroll_bar((struct ControlRect){w-27,list.area.y,20,list.area.h},
                    log_view.total,(size_t)list.rows,log_view.top);
}
static unsigned next_nonce(void) {
  last_nonce = (last_nonce+1) & (TOOL_LOG_LATEST_QUESTION-1);
  if (!last_nonce) last_nonce = 1;
  return last_nonce;
}
static void request(size_t first) {
  const char *thread = desktop_thread_id();
  if (!*thread) return;
  log_view.nonce = next_nonce() | TOOL_LOG_TIMING | TOOL_LOG_REFERENCES;
  if (filter.protocol != LEGACY) log_view.nonce |= TOOL_LOG_QUESTION_SCOPE;
  if (filter.latest) log_view.nonce |= TOOL_LOG_LATEST_QUESTION;
  log_view.sent = hal.millis();
  log_view.requested = first;
  log_view.waiting = true;
  log_view.failed = false;
  char message[DESKTOP_EDIT_BYTES+96];
  if (filter.protocol == LEGACY)
    snprintf(message,sizeof message,"%u\t%zu\t%s",log_view.nonce,first,thread);
  else if (filter.message)
    snprintf(message,sizeof message,"m\t%u\t%zu\t%s\t%zu\t%c\t%s",log_view.nonce,first,thread,
             filter.message,filters[filter.mode].code,filter.query);
  else
    snprintf(message,sizeof message,"%u\t%zu\t%s\t%c\t%s",log_view.nonce,first,thread,
             filters[filter.mode].code,filter.query);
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
  if (filter.message) {
    tool_log_clear();
    already_open = false;
  }
  if (!already_open) tool_log_sync();
  return true;
}
void tool_log_open_message(size_t index) {
  const char *thread = desktop_thread_id();
  if (!index || !*thread) return;
  tool_log_clear();
  snprintf(filter.thread,sizeof filter.thread,"%s",thread);
  filter.message = index;
  window_open(WIN_TOOL_LOG);
  request(0);
  desktop_invalidate();
}
void tool_log_hide_result(void) {
  filter.editing = false;
  filter.focused = -1;
  if (!detail.open) return;
  memset(&detail,0,sizeof detail);
  desktop_invalidate();
}
static void reset_list(void) {
  memset(&log_view,0,sizeof log_view);
  log_view.cursor = SIZE_MAX;
}
void tool_log_clear(void) {
  if (filter.editing && window_focus() == WIN_TOOL_LOG) desktop_discard_input();
  tool_log_hide_result();
  reset_list();
  memset(&filter,0,sizeof filter);
  filter.focused = -1;
}
void tool_log_sync(void) {
  if (!window_get(WIN_TOOL_LOG)->open) return;
  const char *thread = desktop_thread_id();
  if (strcmp(filter.thread,thread)) {
    tool_log_clear();
    snprintf(filter.thread,sizeof filter.thread,"%s",thread);
  } else {
    reset_list();
    filter.due = 0;
  }
  request(0);
}

static struct ControlRect latest_button(int w) { return (struct ControlRect){w-151,8,139,33}; }
static struct ControlRect query_field(int w) {
  int right = filter.question_scope ? latest_button(w).x-8 : w-12;
  return (struct ControlRect){12,8,right-12,33};
}
static struct ControlRect query_clear(int w) {
  struct ControlRect field = query_field(w);
  return (struct ControlRect){field.x+field.w-33,9,32,31};
}
static struct ControlRect filter_button(int w,unsigned index) {
  const int space = w-24-(FILTER_COUNT-1)*6;
  int left = (int)index*space/FILTER_COUNT, right = ((int)index+1)*space/FILTER_COUNT;
  return (struct ControlRect){12+left+(int)index*6,46,right-left,29};
}
char *tool_log_editor(void) { return filter.editing ? filter.draft : NULL; }
bool tool_log_find(void) {
  if (filter.protocol != FILTERABLE || detail.open) return false;
  filter.editing = true;
  filter.focused = -1;
  input_caret_reset();
  desktop_invalidate();
  return true;
}
bool tool_log_input_hit(int x,int y,int w) {
  return control_contains(query_field(w),x,y) && tool_log_find();
}
static void query_changed(uint64_t now) {
  if (!strcmp(filter.draft,filter.query)) return;
  memcpy(filter.query,filter.draft,strlen(filter.draft)+1);
  reset_list();
  filter.due = now+FILTER_MS;
  desktop_invalidate();
}
static void send_filter(void) {
  if (!filter.due) return;
  filter.due = 0;
  request(0);
  desktop_invalidate();
}
static void end_filter_input(void) {
  if (!filter.editing) return;
  desktop_commit_input();
  filter.editing = false;
  query_changed(hal.millis());
  desktop_invalidate();
}
void tool_log_end_search(void) { end_filter_input(); send_filter(); }
static void select_filter(unsigned mode) {
  end_filter_input();
  if (filter.mode != mode) {
    filter.mode = mode;
    reset_list();
    filter.due = hal.millis()+FILTER_MS;
  }
  send_filter();
  desktop_invalidate();
}

static void toggle_latest(void) {
  end_filter_input();
  if (filter.message) filter.message = 0;
  else filter.latest = !filter.latest;
  filter.due = 0;
  reset_list();
  request(0);
  desktop_invalidate();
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
static bool valid_reference(const char *start,const char *end) {
  const char *colon = memchr(start,':',(size_t)(end-start));
  if (!colon || colon == start || end-colon != 33) return false;
  for (const char *p = start; p < colon; ++p)
    if (*p < '0' || *p > '9') return false;
  for (const char *p = colon+1; p < end; ++p)
    if ((*p < '0' || *p > '9') && (*p < 'a' || *p > 'f')) return false;
  return true;
}
static void request_detail(size_t page) {
  const char *thread = desktop_thread_id();
  if (!*thread || !detail.open || screen_guard_active()) return;
  detail.nonce = next_nonce();
  detail.requested = page;
  detail.sent = hal.millis();
  detail.status = 0;
  detail.waiting = true;
  detail.copied = false;
  detail.command_copied = false;
  detail.scroll = (struct ScrollBarInput){0};
  detail.top = 0;
  memset(detail.body,0,sizeof detail.body);
  detail.measured_w = 0;
  char request[122];
  snprintf(request,sizeof request,"d\t%u\t%zu\t%s\t%s",detail.nonce,page,thread,detail.row.reference);
  send_frame(TOOL_LOG_FRAME,request);
  desktop_invalidate();
}

static void result_frame(const char *text) {
  if (!detail.open || !detail.waiting || screen_guard_active()) return;
  size_t nonce, page, pages;
  if (!number(&text,'\t',&nonce) || nonce != detail.nonce ||
      !number(&text,'\t',&page) || page != detail.requested || !number(&text,'\t',&pages)) return;
  const char *tab = strchr(text,'\t');
  if (!tab || (size_t)(tab-text) != strlen(detail.row.reference) ||
      memcmp(text,detail.row.reference,(size_t)(tab-text))) return;
  char status = tab[1];
  if (!status || tab[2] != '\n') return;
  const char *body = tab+3;
  size_t length = strlen(body);
  if (length > RESULT_BYTES || (status == 'r' ? page >= pages :
      (status != 'p' && status != 'e') || pages || length)) return;
  memcpy(detail.body,body,length+1);
  detail.status = status;
  detail.page = page;
  detail.pages = pages;
  detail.measured_w = 0;
  detail.waiting = false;
  desktop_invalidate();
}
void tool_log_frame(const char *text) {
  if (text[0] == 'd' && text[1] == '\t') { result_frame(text+2); return; }
  if (!log_view.waiting) return;
  bool message_scope = text[0] == 'm' && text[1] == '\t';
  if (message_scope != (filter.message != 0)) return;
  bool question_scope = message_scope || (text[0] == 'q' && text[1] == '\t');
  bool filtered = question_scope || (text[0] == 'f' && text[1] == '\t');
  if (filtered) text += 2;
  if ((filter.protocol == FILTERABLE && !filtered) || (filter.protocol == LEGACY && filtered)) return;
  size_t nonce, first, total;
  if (!number(&text,'\t',&nonce) || nonce != log_view.nonce ||
      !number(&text,'\t',&first) || first != log_view.requested || !number(&text,'\n',&total)) return;
  if (filter.protocol == PROBE && !filtered) {
    filter.protocol = LEGACY;
    request(0);
    return;
  }
  struct ToolRow rows[ROWS] = {0};
  size_t count = total > first ? total-first : 0;
  if (count > ROWS) count = ROWS;
  for (size_t i = 0; i < count; ++i) {
    if (!*text || text[1] != '\t') return;
    const char *scope = text+2, *end = strchr(scope,'\n');
    const char *tab = strchr(scope,'\t');
    if (!end || !tab || tab > end || (size_t)(tab-scope) >= sizeof rows[i].scope) return;
    const char *timing = memchr(tab+1,'\t',(size_t)(end-tab-1));
    const char *name_end = timing ? timing : end;
    if ((size_t)(name_end-tab-1) >= sizeof rows[i].name) return;
    const char *reference = timing ? memchr(timing+1,'\t',(size_t)(end-timing-1)) : NULL;
    const char *timing_end = reference ? reference : end;
    if (timing && timing+1 != timing_end) {
      const char *digits = timing+1;
      size_t ms;
      if (!number(&digits,*timing_end,&ms) || digits != timing_end+1 || ms > UINT32_MAX) return;
      rows[i].has_duration = true;
      rows[i].duration_ms = (uint32_t)ms;
    }
    if (reference) {
      if ((size_t)(end-reference-1) >= sizeof rows[i].reference || !valid_reference(reference+1,end)) return;
      memcpy(rows[i].reference,reference+1,(size_t)(end-reference-1));
    }
    rows[i].state = *text;
    memcpy(rows[i].scope,scope,(size_t)(tab-scope));
    memcpy(rows[i].name,tab+1,(size_t)(name_end-tab-1));
    text = end+1;
  }
  if (*text) return;
  if (filtered) {
    filter.protocol = FILTERABLE;
    filter.question_scope = question_scope;
    if (!question_scope) {
      filter.latest = false;
      if (filter.focused == FILTER_COUNT) filter.focused = -1;
    }
  }
  memcpy(log_view.rows,rows,count*sizeof rows[0]);
  log_view.first = first;
  log_view.total = total;
  if (log_view.cursor >= total) log_view.cursor = SIZE_MAX;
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

static void format_duration(const struct ToolRow *row,char text[24]) {
  uint32_t ms = row->duration_ms;
  if (!row->has_duration) snprintf(text,24,"—");
  else if (ms < 1000) snprintf(text,24,"%" PRIu32 " ms",ms);
  else if (ms < 60000) snprintf(text,24,"%" PRIu32 ".%" PRIu32 " s",ms/1000,ms/100%10);
  else snprintf(text,24,"%" PRIu32 ":%02" PRIu32,ms/60000,ms/1000%60);
}

static void draw_name(const struct ToolRow *row,struct ControlRect area) {
  char name[74];
  snprintf(name,sizeof name,"%s%s%s",row->scope,*row->scope ? "." : "",row->name);
  row_label(area.x,area.y,area.w,area.h,*row->name ? name : tr(T_tool_log_unknown_name),INK,1,false);
}
static void draw_state(const struct ToolRow *row,struct ControlRect area) {
  for (size_t i = 0; i < sizeof states/sizeof *states; ++i) {
    if (states[i].code != row->state) continue;
    row_label(area.x,area.y,area.w,area.h,tr(states[i].caption),states[i].color,1,false);
    return;
  }
  row_label(area.x,area.y,area.w,area.h,tr(T_tool_log_unknown),DIM,1,false);
}
static struct ScrollBar detail_bar(int w,int h) {
  if (detail.measured_w != w) {
    detail.measured_w = w;
    int height = wrap(22,0,w-40,detail.body,1,0,INK);
    detail.extent = height > 0 ? (size_t)height : 0;
  }
  int visible = h-RESULT_TOP-RESULT_FOOT;
  if (visible < 0) visible = 0;
  return scroll_bar((struct ControlRect){w-28,RESULT_TOP,20,visible},
                    detail.extent,(size_t)visible,detail.top);
}
static struct ControlRect detail_arrow(int w,int h,bool next) {
  return (struct ControlRect){w-(next ? 54 : 167),h-46,40,32};
}
static struct ControlRect copy_button(int h) { return (struct ControlRect){17,h-46,148,36}; }
static struct ControlRect command_button(int w) { return (struct ControlRect){w-202,7,190,34}; }
static bool command_available(void) {
  const char *thread = desktop_thread_id();
  const char *id_chars = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_-";
  return detail.open && !detail.waiting && detail.status == 'r' && !screen_guard_active() &&
         *thread && thread[strspn(thread,id_chars)] == 0 && *detail.row.reference;
}
static void copy_command(void) {
  if (!command_available()) return;
  char command[256];
  int length = snprintf(command,sizeof command,
      "sudo /opt/agenticos/agenticos --tool-log --data-dir /var/lib/agenticos-dev/home/.local/share/agenticos"
      " --thread %s --result %s",desktop_thread_id(),detail.row.reference);
  if (length < 0 || (size_t)length >= sizeof command) return;
  clipboard_copy(command);
  detail.command_copied = true;
  detail.copied = false;
  desktop_invalidate();
}
static bool copy_available(void) {
  return detail.open && !detail.waiting && detail.status == 'r' && *detail.body && !screen_guard_active();
}
bool tool_log_copy_result(bool down) {
  if (!copy_available()) return false;
  if (down) {
    clipboard_copy(detail.body);
    detail.copied = true;
    detail.command_copied = false;
    desktop_invalidate();
  }
  return true;
}
static void detail_icon(struct ControlRect r,enum Icon icon) {
  rounded(r.x,r.y,r.w,r.h,8,ROW_SURFACE);
  linux_icon(icon,r.x+(r.w-18)/2,r.y+(r.h-18)/2,18,ACCENT,0);
}
static bool detail_can_page(bool next) {
  return !detail.waiting && detail.status == 'r' &&
         (next ? detail.page+1 < detail.pages : detail.page != 0);
}
static void turn_detail_page(bool next) {
  if (detail_can_page(next)) request_detail(next ? detail.page+1 : detail.page-1);
}
static void open_detail(size_t index) {
  if (!in_cache(index) || screen_guard_active()) return;
  const struct ToolRow *row = &log_view.rows[index-log_view.first];
  if (!*row->reference) return;
  log_view.cursor = index;
  detail.row = *row;
  detail.open = true;
  log_view.scroll.dragging = false;
  request_detail(0);
}
static void draw_detail(int w,int h) {
  detail_icon((struct ControlRect){12,8,36,32},IC_BACK);
  bool command = command_available();
  struct ControlRect action = command_button(w);
  draw_name(&detail.row,(struct ControlRect){58,8,command ? action.x-66 : w-76,32});
  if (command) control_action(action.x,action.y,action.w,detail.command_copied ? IC_CHECK : IC_CONSOLE,
      tr(detail.command_copied ? T_tool_log_command_copied : T_tool_log_command_copy),false);
  draw_state(&detail.row,(struct ControlRect){22,46,w-150,31});
  char duration[24];
  format_duration(&detail.row,duration);
  row_label(w-120,46,98,31,duration,DIM,1,true);
  control_card(10,78,w-20,h-86);
  if (detail.waiting) {
    linux_activity(22,RESULT_TOP+9,ACCENT);
    row_label(46,RESULT_TOP,w-66,36,tr(T_tool_log_result_loading),DIM,1,false);
    return;
  }
  if (detail.status != 'r' || !*detail.body) {
    unsigned message = detail.status == 'p' ? T_tool_log_result_private :
                       detail.status == 'r' ? T_tool_log_result_empty : T_tool_log_result_error;
    wrap(22,RESULT_TOP+8,w-22,tr(message),RESULT_TOP,h-RESULT_FOOT,DIM);
    if (detail.status == 't') control_action(17,h-46,148,IC_RELOAD,tr(T_hardware_refresh),false);
    return;
  }
  struct ScrollBar scroll = detail_bar(w,h);
  if (detail.top > scroll.last) detail.top = scroll.last;
  wrap(22,RESULT_TOP-(int)detail.top,w-40,detail.body,RESULT_TOP,h-RESULT_FOOT,INK);
  scroll_bar_draw(scroll,&detail.scroll);
  rect(20,h-RESULT_FOOT,w-40,1,LINE);
  struct ControlRect copy = copy_button(h);
  control_action(copy.x,copy.y,copy.w,detail.copied ? IC_CHECK : IC_COPY,
                 tr(detail.copied ? T_tool_log_result_copied : T_tool_log_result_copy),false);
  if (detail.pages > 1) {
    char page[48];
    snprintf(page,sizeof page,"%zu / %zu",detail.page+1,detail.pages);
    row_label(w-124,h-46,67,32,page,DIM,1,true);
    if (detail_can_page(false)) detail_icon(detail_arrow(w,h,false),IC_BACK);
    if (detail_can_page(true)) detail_icon(detail_arrow(w,h,true),IC_FORWARD);
  }
}

static void draw_filters(int w) {
  struct ControlRect field = query_field(w);
  bool focused = filter.editing && window_focus() == WIN_TOOL_LOG;
  control_field(field.x,field.y,field.w,field.h,focused);
  linux_icon(IC_SEARCH,field.x+10,field.y+7,18,focused ? ACCENT : DIM,0);
  int right = field.x+field.w-8;
  if (*filter.draft) {
    struct ControlRect clear = query_clear(w);
    linux_icon(IC_CLOSE,clear.x+8,clear.y+7,16,DIM,0);
    right = clear.x-2;
  }
  input_draw_line(field.x+35,field.y+8,right,filter.draft,tr(T_tool_log_filter_name),focused);
  if (filter.question_scope) {
    struct ControlRect scope = latest_button(w);
    bool scoped = filter.latest || filter.message;
    if (filter.focused == FILTER_COUNT && window_focus() == WIN_TOOL_LOG) {
      rounded(scope.x,scope.y,scope.w,scope.h,CONTROL_RADIUS,ACCENT);
      control_row(scope.x+2,scope.y+2,scope.w-4,scope.h-4,scoped);
    } else control_row(scope.x,scope.y,scope.w,scope.h,scoped);
    if (filter.message) {
      char title[64];
      snprintf(title,sizeof title,tr(T_tool_log_message_scope),filter.message);
      row_label(scope.x+5,scope.y,scope.w-34,scope.h,title,ACCENT,1,true);
      linux_icon(IC_CLOSE,scope.x+scope.w-25,scope.y+9,16,ACCENT,0);
    } else {
      row_label(scope.x+4,scope.y,scope.w-8,scope.h,tr(T_tool_log_latest_question),
                scoped ? ACCENT : INK,1,true);
    }
  }
  for (unsigned index = 0; index < FILTER_COUNT; ++index) {
    struct ControlRect r = filter_button(w,index);
    bool selected = filter.mode == index;
    if (filter.focused == (int)index && window_focus() == WIN_TOOL_LOG) {
      rounded(r.x,r.y,r.w,r.h,CONTROL_RADIUS,ACCENT);
      control_row(r.x+2,r.y+2,r.w-4,r.h-4,selected);
    } else control_row(r.x,r.y,r.w,r.h,selected);
    row_label(r.x+4,r.y,r.w-8,r.h,tr(filters[index].caption),selected ? ACCENT : INK,1,true);
  }
}

void tool_log_draw(int w, int h) {
  if (detail.open) { draw_detail(w,h); return; }
  struct ListView list = layout(w,h);
  size_t last = scroll_last(log_view.total,(size_t)list.rows);
  if (log_view.top > last) log_view.top = last;
  int offset = header_shift();
  if (offset) draw_filters(w);
  const char *running = desktop_running_tools();
  if (*running && !filter.message) {
    linux_activity(16,9+offset,ACCENT);
    char status[232];
    snprintf(status,sizeof status,"%s · %s",tr(T_tools_running),running);
    row_label(40,3+offset,w-59,34,status,ACCENT,1,false);
  }
  int duration_x = w-151;
  int state_x = duration_x-154;
  int table_y = table_top();
  control_card(10,table_y,w-20,h-8-table_y);
  row_label(22,table_y+4,state_x-28,28,tr(T_tool_log_name),DIM,1,false);
  row_label(state_x,table_y+4,duration_x-state_x-8,28,tr(T_tool_log_state),DIM,1,false);
  row_label(duration_x,table_y+4,w-duration_x-55,28,tr(T_tool_log_duration),DIM,1,true);
  rect(18,table_y+33,w-36,1,LINE);

  size_t end = log_view.top + (size_t)list.rows;
  if (end > log_view.total) end = log_view.total;
  bool missing = log_view.top < end && (!in_cache(log_view.top) || !in_cache(end-1));
  int top = list_top();
  if (missing && !log_view.waiting && !log_view.failed && !filter.due) request(retry_start());
  if (filter.due || (log_view.waiting && (!log_view.loaded || missing))) {
    linux_activity(22,top+10,ACCENT);
    row_label(45,top,w-67,40,tr(T_tool_log_loading),DIM,1,false);
  } else if (log_view.failed) {
    row_label(22,top,w-44,36,tr(T_tool_log_timeout),DIM,1,false);
    button(22,top+39,142,tr(T_hardware_refresh),false);
  } else if (!log_view.total) {
    unsigned caption = filter.mode || filter.latest || filter.message || *filter.query ?
        T_tool_log_no_matches : T_tool_log_empty;
    row_label(22,top,w-44,40,tr(caption),DIM,1,false);
  } else if (!missing) {
    for (size_t index = log_view.top; index < end; ++index) {
      const struct ToolRow *row = &log_view.rows[index-log_view.first];
      struct ControlRect r = list_view_row(list,(int)(index-log_view.top));
      list_view_row_draw(r,index == log_view.cursor,index%2 != 0);
      draw_name(row,(struct ControlRect){22,r.y,state_x-30,r.h});
      draw_state(row,(struct ControlRect){state_x,r.y,duration_x-state_x-8,r.h});
      char duration[24];
      format_duration(row,duration);
      row_label(duration_x,r.y,w-duration_x-55,r.h,duration,DIM,1,true);
      if (*row->reference) linux_icon(IC_FORWARD,w-49,r.y+9,16,ACCENT,0);
    }
  }
  scroll_bar_draw(bar(w,h),&log_view.scroll);
}

void tool_log_tap(int x, int y, int w, int h) {
  uint64_t now = hal.millis();
  if (detail.open) {
    if (control_contains((struct ControlRect){12,8,36,32},x,y)) tool_log_hide_result();
    else if (control_contains(command_button(w),x,y)) copy_command();
    else if (detail.status == 't' && control_contains(copy_button(h),x,y))
      request_detail(detail.requested);
    else if (control_contains(copy_button(h),x,y)) tool_log_copy_result(true);
    else if (control_contains(detail_arrow(w,h,false),x,y)) turn_detail_page(false);
    else if (control_contains(detail_arrow(w,h,true),x,y)) turn_detail_page(true);
    else if (scroll_bar_press(detail_bar(w,h),&detail.scroll,x,y,now,&detail.top))
      desktop_invalidate();
    return;
  }
  if (filter.protocol == FILTERABLE) {
    if (*filter.draft && control_contains(query_clear(w),x,y)) {
      desktop_discard_input();
      filter.draft[0] = 0;
      query_changed(now);
      send_filter();
      return;
    }
    if (tool_log_input_hit(x,y,w)) return;
    if (filter.question_scope && control_contains(latest_button(w),x,y)) {
      filter.focused = -1;
      toggle_latest();
      return;
    }
    for (unsigned index = 0; index < FILTER_COUNT; ++index) {
      if (!control_contains(filter_button(w,index),x,y)) continue;
      filter.focused = -1;
      select_filter(index);
      return;
    }
    filter.focused = -1;
    tool_log_end_search();
  }
  if (log_view.failed && control_contains((struct ControlRect){22,list_top()+39,142,32},x,y)) {
    request(retry_start());
    desktop_invalidate();
  } else if (scroll_bar_press(bar(w,h),&log_view.scroll,x,y,now,&log_view.top)) {
    desktop_invalidate();
  } else {
    int row = list_view_hit(layout(w,h),x,y);
    if (row >= 0 && !log_view.failed) open_detail(log_view.top+(size_t)row);
  }
}
static void detail_scroll(int w,int h,int delta) {
  struct ScrollBar scroll = detail_bar(w,h);
  if (!scroll.last) return;
  detail.top = scroll_step(detail.top,scroll.last,delta);
  scroll_bar_show(&detail.scroll,hal.millis());
  desktop_invalidate();
}
void tool_log_scroll(int lines, int w, int h) {
  if (detail.open) { detail_scroll(w,h,lines*25); return; }
  size_t last = scroll_last(log_view.total,(size_t)layout(0,h).rows);
  change_top(scroll_step(log_view.top,last,lines));
}
static void select_row(size_t row,int visible) {
  if (!log_view.total || visible < 1) return;
  log_view.cursor = row;
  if (row < log_view.top) change_top(row);
  else if (row-log_view.top >= (size_t)visible) change_top(row-(size_t)visible+1);
  else desktop_invalidate();
}
bool tool_log_key(unsigned key, bool down, bool reverse, int w, int h) {
  if (!down) return true;
  if (detail.open) {
    int height = detail_bar(w,h).track.h;
    switch (key) {
    case KEY_ESCAPE: tool_log_hide_result(); break;
    case KEY_LEFT: turn_detail_page(false); break;
    case KEY_RIGHT: turn_detail_page(true); break;
    case KEY_UP: detail_scroll(w,h,-25); break;
    case KEY_DOWN: detail_scroll(w,h,25); break;
    case KEY_PAGEUP: detail_scroll(w,h,-height); break;
    case KEY_PAGEDOWN: detail_scroll(w,h,height); break;
    case KEY_HOME: detail_scroll(w,h,-(int)detail.top); break;
    case KEY_END: detail_scroll(w,h,(int)detail.extent); break;
    case KEY_ENTER: case KEY_KP_ENTER:
      if (detail.status == 't') request_detail(detail.requested);
      break;
    default: break;
    }
    return true;
  }
  if (key == KEY_F5) {
    end_filter_input();
    filter.due = 0;
    reset_list();
    request(0);
    desktop_invalidate();
    return true;
  }
  int buttons = FILTER_COUNT + filter.question_scope;
  if (filter.protocol == FILTERABLE && key == KEY_TAB) {
    if (filter.editing) {
      tool_log_end_search();
      filter.focused = reverse ? -1 : 0;
    } else if (filter.focused < 0) {
      if (reverse) filter.focused = buttons-1;
      else tool_log_find();
    } else {
      filter.focused += reverse ? -1 : 1;
      if (filter.focused == buttons) filter.focused = -1;
      else if (filter.focused < 0) tool_log_find();
    }
    desktop_invalidate();
    return true;
  }
  if (filter.editing) {
    if (key == KEY_ENTER || key == KEY_KP_ENTER) tool_log_end_search();
    else if (key == KEY_ESCAPE) {
      desktop_discard_input();
      filter.editing = false;
      query_changed(hal.millis());
      send_filter();
    } else return false;
    return true;
  }
  if (filter.focused >= 0) {
    if (key == KEY_LEFT || key == KEY_RIGHT) {
      int step = key == KEY_RIGHT ? 1 : buttons-1;
      filter.focused = (filter.focused+step)%buttons;
      desktop_invalidate();
      return true;
    }
    if (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE) {
      if (filter.focused == FILTER_COUNT) toggle_latest();
      else select_filter((unsigned)filter.focused);
      return true;
    }
    filter.focused = -1;
    desktop_invalidate();
    if (key == KEY_ESCAPE) return true;
  }
  int page = layout(0,h).rows;
  size_t selected = log_view.cursor == SIZE_MAX ? log_view.top : log_view.cursor;
  size_t last = log_view.total ? log_view.total-1 : 0;
  switch (key) {
  case KEY_ESCAPE: window_close(WIN_TOOL_LOG); break;
  case KEY_UP: select_row(scroll_step(selected,last,-1),page); break;
  case KEY_DOWN: select_row(scroll_step(selected,last,1),page); break;
  case KEY_PAGEUP: select_row(scroll_step(selected,last,-page),page); break;
  case KEY_PAGEDOWN: select_row(scroll_step(selected,last,page),page); break;
  case KEY_HOME: select_row(0,page); break;
  case KEY_END: select_row(last,page); break;
  case KEY_ENTER: case KEY_KP_ENTER:
    if (log_view.failed) request(retry_start());
    else open_detail(selected);
    break;
  default: break;
  }
  return true;
}
bool tool_log_motion(int y, bool down, int w, int h) {
  struct ScrollBarInput *input = detail.open ? &detail.scroll : &log_view.scroll;
  if (!input->dragging) return false;
  struct ScrollBar scroll = detail.open ? detail_bar(w,h) : bar(w,h);
  size_t *top = detail.open ? &detail.top : &log_view.top;
  if (scroll_bar_motion(scroll,input,y,down,hal.millis(),top)) desktop_invalidate();
  return true;
}
void tool_log_hover(int x, int y, int w, int h) {
  struct ScrollBar scroll = detail.open ? detail_bar(w,h) : bar(w,h);
  struct ScrollBarInput *input = detail.open ? &detail.scroll : &log_view.scroll;
  if (scroll_bar_hover(scroll,input,x,y,hal.millis())) desktop_invalidate();
}
void tool_log_tick(uint64_t now) {
  if (filter.protocol == FILTERABLE && !detail.open && !screen_guard_active()) {
    query_changed(now);
    if (filter.due && now >= filter.due) send_filter();
  }
  if (log_view.waiting && now >= log_view.sent && now-log_view.sent >= WAIT_MS) {
    log_view.waiting = false;
    log_view.failed = true;
    desktop_invalidate();
  }
  if (detail.waiting && now >= detail.sent && now-detail.sent >= WAIT_MS) {
    detail.waiting = false;
    detail.status = 't';
    desktop_invalidate();
  }
  bool list_expired = scroll_bar_tick(&log_view.scroll,now);
  bool detail_expired = scroll_bar_tick(&detail.scroll,now);
  if (list_expired || detail_expired) desktop_invalidate();
}
