#define _POSIX_C_SOURCE 200809L
#include "tool-log.h"
#include "../input/clipboard.h"
#include "../ui/collection.h"
#include "../files/files-view.h"
#include "../ui/font.h"
#include "../ui/input-text.h"
#include "../shell/power.h"
#include "reply-question.h"
#include "strings.h"
#include "../ui/surface.h"
#include "tool-catalog.h"
#include "../shell/windows.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { ROWS = 48, ROW_HEIGHT = 34, LIST_TOP = 72, FILTER_HEIGHT = 77, FILTER_MS = 160, WAIT_MS = 30000,
       RESULT_TOP = 86, RESULT_FOOT = 38, RESULT_BYTES = 4096*3,
       SEARCH_HEIGHT = 40, SEARCH_BYTES = 256, ACTIVE_TOOLS = 4,
       FIELD_TOP = 104, FIELD_BYTES = 1536*3, COMPARISON_BYTES = 8192,
       JSON_FILTER_HEIGHT = 34, JSON_VALUE_BYTES = 1536 };

struct ActiveTool { char scope[8], name[65]; };
static struct {
  struct ActiveTool rows[ACTIVE_TOOLS];
  uint64_t started, next_redraw;
  unsigned count, completed, queued, total;
  bool open;
} active_tools;

static bool activity_token(char *out,size_t capacity,const char *first,const char *end) {
  size_t length = (size_t)(end-first);
  if (!length || length >= capacity) return false;
  for (const char *p=first; p<end; ++p) {
    char ch = *p;
    if (!(ch>='a' && ch<='z') && !(ch>='0' && ch<='9') && ch!='_' && ch!='-' && ch!='.')
      return false;
  }
  memcpy(out,first,length);
  out[length] = 0;
  return true;
}
static unsigned activity_rows(const char *text,struct ActiveTool rows[ACTIVE_TOOLS]) {
  unsigned count = 0;
  while (*text) {
    const char *end = strchr(text,'\n');
    const char *tab = end ? memchr(text,'\t',(size_t)(end-text)) : NULL;
    if (count == ACTIVE_TOOLS || !tab ||
        !activity_token(rows[count].scope,sizeof rows[count].scope,text,tab) ||
        !activity_token(rows[count].name,sizeof rows[count].name,tab+1,end)) return 0;
    ++count;
    text = end+1;
  }
  return count;
}
bool tool_log_activity_frame(const char *message,char *summary,size_t capacity) {
  unsigned previous = active_tools.count + active_tools.queued;
  active_tools.count = active_tools.completed = active_tools.queued = active_tools.total = 0;
  active_tools.next_redraw = 0;
  bool batch = !strncmp(message,"v2\t",3);
  if (!batch && strncmp(message,"v1\t",3)) return false;
  if (capacity) summary[0] = 0;
  const char *text = message+3;
  bool start = !strncmp(text,"start",5);
  if (!start && strncmp(text,"update",6)) return true;
  text += start ? 5 : 6;
  unsigned completed = 0, queued = 0;
  if (batch) {
    // 每輪最多八次要求。只接受單位數及完整分隔符，避免把損毀的封包當成工具名稱。
    if (text[0]!='\t' || text[1]<'0' || text[1]>'8' || text[2]!='\t' ||
        text[3]<'0' || text[3]>'8') return true;
    completed = (unsigned)(text[1]-'0');
    queued = (unsigned)(text[3]-'0');
    text += 4;
  }
  if (*text++!='\n') return true;
  unsigned count = activity_rows(text,active_tools.rows);
  if ((!count && (*text || !queued)) || completed+queued+count>8) return true;
  active_tools.count = count;
  active_tools.completed = completed;
  active_tools.queued = queued;
  active_tools.total = batch ? completed+queued+count : 0;
  if (start || !previous) active_tools.started = hal.millis();
  size_t used = 0;
  if (active_tools.total > 1 && capacity) {
    int n = queued ? snprintf(summary,capacity,tr(T_tool_activity_queue),completed,active_tools.total,queued)
                   : snprintf(summary,capacity,"%u/%u",completed,active_tools.total);
    if (n<0 || (size_t)n>=capacity) return true;
    used = (size_t)n;
  }
  for (unsigned i=0; i<active_tools.count && used<capacity; ++i) {
    size_t length = strlen(active_tools.rows[i].name);
    const char separator[] = " · ";
    size_t separator_length = used ? sizeof separator-1 : 0;
    if (length+separator_length >= capacity-used) break;
    memcpy(summary+used,separator,separator_length);
    used += separator_length;
    memcpy(summary+used,active_tools.rows[i].name,length+1);
    used += length;
  }
  return true;
}

size_t tool_log_active_lines(char *out,size_t capacity) {
  size_t used = 0;
  for (unsigned i=0; i<active_tools.count; ++i) {
    int length = snprintf(out+used,capacity-used,"%s\t%s\n",active_tools.rows[i].scope,active_tools.rows[i].name);
    if (length < 0 || (size_t)length >= capacity-used) return SIZE_MAX;
    used += (size_t)length;
  }
  return used;
}

static const struct {
  char code;
  unsigned caption, color;
} states[] = {
  {'r',T_tool_log_returned,INK}, {'f',T_tool_log_failed,DANGER_INK},
  {'n',T_tool_log_skipped,DIM}, {'u',T_tool_log_unknown,0x865b1a},
  {'v',T_tool_log_verified,0x286447},
};
static const struct { char code; unsigned caption; const char *name; } filters[] = {
  {'a',T_hardware_all,""}, {'f',T_tool_log_failed,"failed"},
  {'n',T_tool_log_skipped,"not_dispatched"}, {'u',T_tool_log_unknown,"outcome_unknown"},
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
  bool summary, summary_unsupported, compact_summary;
  unsigned summary_row;
  bool editing, question_scope, latest, result_search, result_export, outputs, watch_copied;
  bool can_search_outputs, by_output, audit_probed, audit_supported, result_field, field_pages, can_filter_json, result_compare;
} filter = {.focused=-1};
enum JsonInput { JSON_STOPPED, JSON_POINTER, JSON_VALUE };
static struct {
  char path[DESKTOP_EDIT_BYTES], value[DESKTOP_EDIT_BYTES];
  char applied_path[SEARCH_BYTES+1], applied_value[JSON_VALUE_BYTES+1];
  enum JsonInput editing;
  bool open, active, invalid, stdout_source, applied_stdout;
} json_filter;

struct ToolRow {
  uint64_t recorded_at_ms;
  uint32_t duration_ms;
  bool has_duration, has_recorded_at;
  char state, scope[8], name[65], reference[55], path[96];
};
static struct ToolRow comparison_base;
enum { SUMMARY_HEIGHT = 66, SUMMARY_ROW = 33 };
struct HistoryStats {
  size_t states[5], tools, timed, sum, maximum;
  bool valid;
};
static struct {
  struct HistoryStats stats;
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
  unsigned nonce, measured_font;
  int measured_w;
  uint64_t sent;
  char status;
  bool open, waiting, copied, command_copied, file_available, export_file, save_on_load;
  unsigned export_nonce;
  uint64_t export_sent;
  char export_state, export_path[4096];
  char body[RESULT_BYTES+1];
} detail;
static struct {
  unsigned nonce;
  uint64_t sent;
  char state, path[4096];
} output_folder;
static struct {
  char draft[DESKTOP_EDIT_BYTES], query[SEARCH_BYTES+1];
  size_t start, end, mark_start, mark_end;
  uint64_t due, sent;
  unsigned nonce;
  char status;
  bool open, editing, waiting, reveal;
} search;
static struct {
  char draft[DESKTOP_EDIT_BYTES], query[SEARCH_BYTES+1];
  char *body;
  uint64_t sent;
  size_t raw_top, offset, previous, next, pages;
  unsigned nonce;
  char status;
  bool open, editing, source_focus, stdout_source, copied, comparing;
} field;
static unsigned last_nonce;

static int summary_height(void) {
  return !filter.summary ? 0 : filter.compact_summary ? SUMMARY_ROW : SUMMARY_HEIGHT;
}
static int header_shift(void) {
  return filter.protocol == FILTERABLE ? FILTER_HEIGHT+(json_filter.open ? JSON_FILTER_HEIGHT : 0)
         +summary_height() : 0;
}
static int table_top(void) { return header_shift()+((filter.message || filter.summary) ? 0 : 36); }
static int list_top(void) { return table_top()+LIST_TOP-36; }
static struct ControlRect catalog_button(int w) { return (struct ControlRect){w-48,table_top()+1,32,32}; }
static struct ControlRect watch_button(int w) { return (struct ControlRect){w-90,table_top()+1,32,32}; }
static struct ControlRect audit_button(int w) { return (struct ControlRect){w-132,table_top()+1,32,32}; }
static struct ControlRect activity_button(int w) { return (struct ControlRect){w-52,header_shift()-(filter.summary ? 33 : -1),40,33}; }
static bool activity_available(void) {
  return !filter.message && (active_tools.count || active_tools.queued || reply_question_can_reveal());
}
static struct ControlRect list_retry(void) { return (struct ControlRect){22,list_top()+39,40,36}; }
static struct ListView layout(int w, int h) {
  return list_view((struct ControlRect){12,list_top(),w-42,h-list_top()-12},ROW_HEIGHT);
}
static struct ScrollBar bar(int w, int h) {
  struct ListView list = layout(w,h);
  return scroll_bar((struct ControlRect){w-27,list.area.y,20,list.area.h},
                    log_view.total,(size_t)list.rows,log_view.top);
}
static unsigned next_nonce(void) {
  last_nonce = (last_nonce+1) & (TOOL_LOG_FIELD_PAGES-1);
  if (!last_nonce) last_nonce = 1;
  return last_nonce;
}
static const char *json_source(void) { return json_filter.applied_stdout ? "stdout" : "result"; }
static void json_query_prefix(char *prefix,size_t capacity) {
  *prefix = 0;
  if (json_filter.active)
    snprintf(prefix,capacity,"i\t%s\t%zu\t%zu\t%s%s",json_source(),strlen(json_filter.applied_path),
             strlen(json_filter.applied_value),json_filter.applied_path,json_filter.applied_value);
}
enum { JSON_QUERY_BYTES = SEARCH_BYTES+JSON_VALUE_BYTES+64 };
static void request(size_t first) {
  const char *thread = desktop_thread_id();
  if (!*thread || (filter.by_output && strlen(filter.query) > SEARCH_BYTES)) return;
  if (!filter.outputs && !filter.audit_probed) {
    filter.audit_probed = true;
    send_frame(TOOL_LOG_FRAME,"z\tprobe");
  }
  filter.watch_copied = false;
  log_view.nonce = next_nonce() | TOOL_LOG_TIMING | TOOL_LOG_REFERENCES | TOOL_LOG_RECORDED_AT;
  if (filter.protocol != LEGACY)
    log_view.nonce |= TOOL_LOG_QUESTION_SCOPE | TOOL_LOG_RESULT_SEARCH | TOOL_LOG_RESULT_EXPORT |
                      TOOL_LOG_OUTPUT_FILTER | TOOL_LOG_RESULT_FIELD | TOOL_LOG_HISTORY_FIELD |
                      TOOL_LOG_RESULT_COMPARE | TOOL_LOG_FIELD_PAGES;
  if (filter.summary) log_view.nonce |= TOOL_LOG_HISTORY_SUMMARY;
  if (filter.latest) log_view.nonce |= TOOL_LOG_LATEST_QUESTION;
  log_view.sent = hal.millis();
  log_view.requested = first;
  log_view.waiting = true;
  log_view.failed = false;
  char message[DESKTOP_EDIT_BYTES+JSON_QUERY_BYTES+96], json[JSON_QUERY_BYTES];
  json_query_prefix(json,sizeof json);
  const char *output = filter.by_output && *filter.query ? "r\t" : "";
  if (filter.outputs)
    snprintf(message,sizeof message,"o\t%u\t%zu\t%s\t%zu",log_view.nonce,first,thread,filter.message);
  else if (filter.protocol == LEGACY)
    snprintf(message,sizeof message,"%u\t%zu\t%s",log_view.nonce,first,thread);
  else if (filter.message)
    snprintf(message,sizeof message,"m\t%u\t%zu\t%s\t%zu\t%c\t%s%s%s",log_view.nonce,first,thread,
             filter.message,filters[filter.mode].code,json,output,filter.query);
  else
    snprintf(message,sizeof message,"%u\t%zu\t%s\t%c\t%s%s%s",log_view.nonce,first,thread,
             filters[filter.mode].code,json,output,filter.query);
  send_frame(TOOL_LOG_FRAME,message);
}

void tool_log_open(void) {
  bool already_open = window_get(WIN_TOOL_LOG)->open;
  if (tool_catalog_active()) tool_catalog_close();
  window_open(WIN_TOOL_LOG);
  if (filter.message) {
    tool_log_clear();
    already_open = false;
  }
  if (!already_open) tool_log_sync();
}
static void open_message(size_t index,bool outputs) {
  const char *thread = desktop_thread_id();
  if (!index || !*thread) return;
  tool_log_clear();
  snprintf(filter.thread,sizeof filter.thread,"%s",thread);
  filter.message = index;
  filter.outputs = outputs;
  window_open(WIN_TOOL_LOG);
  request(0);
  desktop_invalidate();
}
void tool_log_open_message(size_t index) { open_message(index,false); }
void tool_log_open_outputs(size_t index) { open_message(index,true); }
unsigned tool_log_title(void) { return filter.outputs ? T_chat_outputs : T_tool_log_title; }
static void close_result_field(void) {
  if (!field.open) return;
  if (field.editing && window_focus() == WIN_TOOL_LOG) desktop_discard_input();
  free(field.body);
  detail.top = field.raw_top;
  detail.measured_w = 0;
  detail.scroll = (struct ScrollBarInput){0};
  memset(&field,0,sizeof field);
  desktop_invalidate();
}
void tool_log_hide_result(void) {
  filter.editing = false;
  filter.focused = -1;
  if (!detail.open) return;
  close_result_field();
  if (search.editing && window_focus() == WIN_TOOL_LOG) desktop_discard_input();
  memset(&search,0,sizeof search);
  memset(&detail,0,sizeof detail);
  desktop_invalidate();
}
static void reset_list(void) {
  memset(&log_view,0,sizeof log_view);
  log_view.cursor = SIZE_MAX;
  if (!filter.outputs) memset(&output_folder,0,sizeof output_folder);
}
static void clear_log(void) {
  if ((filter.editing || json_filter.editing) && window_focus() == WIN_TOOL_LOG) desktop_discard_input();
  tool_log_hide_result();
  reset_list();
  memset(&output_folder,0,sizeof output_folder);
  memset(&filter,0,sizeof filter);
  memset(&json_filter,0,sizeof json_filter);
  memset(&comparison_base,0,sizeof comparison_base);
  filter.focused = -1;
  active_tools.open = false;
}
void tool_log_clear(void) {
  if (tool_catalog_active()) tool_catalog_close();
  clear_log();
}
void tool_log_sync(void) {
  if (!window_get(WIN_TOOL_LOG)->open) return;
  const char *thread = desktop_thread_id();
  if (strcmp(filter.thread,thread)) {
    clear_log();
    snprintf(filter.thread,sizeof filter.thread,"%s",thread);
  } else {
    reset_list();
    filter.due = 0;
  }
  request(0);
}

static struct ControlRect latest_button(int w) { return (struct ControlRect){w-151,8,139,33}; }
static struct ControlRect output_filter_button(int w) {
  int right = filter.question_scope ? latest_button(w).x-8 : w-12;
  return (struct ControlRect){right-36,8,36,33};
}
static struct ControlRect json_filter_button(int w) {
  struct ControlRect button = output_filter_button(w);
  if (filter.can_search_outputs) button.x -= button.w+6;
  return button;
}
static bool summary_available(void) {
  return filter.protocol == FILTERABLE && !filter.outputs && !filter.summary_unsupported;
}
static struct ControlRect summary_button(int w) {
  struct ControlRect button = json_filter_button(w);
  if (filter.can_filter_json) button.x -= button.w+6;
  return button;
}
static void toggle_summary(void) {
  filter.summary = !filter.summary;
  filter.summary_row = 0;
  filter.due = 0;
  filter.focused = -1;
  log_view.stats.valid = false;
  request(log_view.waiting ? log_view.requested : log_view.first);
  desktop_invalidate();
}
static struct ControlRect query_field(int w) {
  int right = filter.question_scope ? latest_button(w).x-8 : w-12;
  if (filter.can_search_outputs) right = output_filter_button(w).x-6;
  if (filter.can_filter_json) right = json_filter_button(w).x-6;
  if (summary_available()) right = summary_button(w).x-6;
  return (struct ControlRect){12,8,right-12,33};
}
static struct ControlRect json_source_button(int w) { return (struct ControlRect){w-90,78,36,29}; }
static struct ControlRect json_apply_button(int w) { return (struct ControlRect){w-48,78,36,29}; }
static struct ControlRect json_input_box(int w,enum JsonInput field) {
  int width = (w-114)/2;
  return (struct ControlRect){field == JSON_POINTER ? 12 : 18+width,78,width,29};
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
static struct ControlRect result_find_button(int w) { return control_quick_button(w-100,7); }
static struct ControlRect result_find_field(int w) { return (struct ControlRect){12,78,w-154,34}; }
static struct ControlRect result_field_input(int w) { return (struct ControlRect){12,52,w-75,34}; }
static struct ControlRect result_field_query(int w) { return control_quick_button(w-52,51); }
static struct ControlRect result_field_source(int w) { return (struct ControlRect){w-192,7,180,36}; }
static void focus_result_field(void) {
  field.editing = true;
  field.source_focus = false;
  input_caret_reset();
  desktop_invalidate();
}
static void clear_field_value(void) {
  free(field.body);
  field.body = NULL;
  field.status = 0;
  field.nonce = 0;
  field.offset = field.previous = field.next = field.pages = 0;
  field.copied = false;
  detail.top = 0;
  detail.measured_w = 0;
  detail.scroll = (struct ScrollBarInput){0};
}
static void request_field_page(size_t offset) {
  const char *thread = desktop_thread_id();
  if (!field.open || !*thread || screen_guard_active()) return;
  if (field.editing) desktop_commit_input();
  bool already_waiting = field.status == 'w' && offset == field.offset && !strcmp(field.draft,field.query);
  field.editing = field.source_focus = false;
  if (!already_waiting) {
    clear_field_value();
    size_t length = strlen(field.draft);
    if (length > SEARCH_BYTES) field.status = 'i';
    else {
      memcpy(field.query,field.draft,length+1);
      field.nonce = next_nonce();
      field.sent = hal.millis();
      field.status = 'w';
      char frame[SEARCH_BYTES+196];
      const char *source = field.stdout_source ? "stdout" : "result";
      field.offset = offset;
      if (field.comparing)
        snprintf(frame,sizeof frame,"G\t%u\t%s\t%s\t%s\t%s\t%zu\t%s",field.nonce,thread,
                 comparison_base.reference,detail.row.reference,source,offset,field.query);
      else if (filter.field_pages)
        snprintf(frame,sizeof frame,"J\t%zu\t%u\t%s\t%s\t%s\t%s",offset,field.nonce,thread,
                 detail.row.reference,source,field.query);
      else
        snprintf(frame,sizeof frame,"j\t%u\t%s\t%s\t%s\t%s",field.nonce,thread,detail.row.reference,
                 source,field.query);
      send_frame(TOOL_LOG_FRAME,frame);
    }
  }
  desktop_invalidate();
}
static void request_field(void) { request_field_page(0); }
static void toggle_field_source(void) {
  field.stdout_source = !field.stdout_source;
  clear_field_value();
  request_field();
  field.source_focus = true;
}
enum SearchAction { MATCH_PREVIOUS, MATCH_NEXT, SEARCH_CLOSE, SEARCH_ACTIONS };
static struct ControlRect result_find_action(int w,enum SearchAction action) {
  return (struct ControlRect){w-134+41*action,78,36,34};
}
static bool result_find_available(void) {
  return filter.result_search && detail.open && !screen_guard_active() &&
         (search.open || (!detail.waiting && detail.status == 'r' && *detail.body));
}
static void close_result_find(void) {
  if (search.editing) desktop_discard_input();
  memset(&search,0,sizeof search);
  desktop_invalidate();
}
static void result_find_changed(uint64_t now) {
  size_t length = strlen(search.draft);
  if (length > SEARCH_BYTES && search.status == 'i') return;
  if (length <= SEARCH_BYTES && search.status != 'i' && !strcmp(search.draft,search.query)) return;
  search.waiting = search.reveal = false;
  search.start = search.end = search.mark_start = search.mark_end = 0;
  if (length > SEARCH_BYTES) {
    search.query[0] = 0;
    search.status = 'i';
    search.due = 0;
  } else {
    memcpy(search.query,search.draft,length+1);
    search.status = 0;
    search.due = length ? now+FILTER_MS : 0;
  }
  desktop_invalidate();
}
static void request_match(bool previous) {
  const char *thread = desktop_thread_id();
  if (!*thread || !result_find_available() || !*search.query || detail.waiting ||
      (previous && !search.start)) return;
  search.nonce = next_nonce();
  search.due = 0;
  search.sent = hal.millis();
  search.waiting = true;
  search.status = 0;
  char frame[SEARCH_BYTES+128];
  snprintf(frame,sizeof frame,"s\t%u\t%s\t%s\t%zu\t%c\t%s",search.nonce,thread,
           detail.row.reference,previous ? search.start : search.end,previous ? 'p' : 'n',search.query);
  send_frame(TOOL_LOG_FRAME,frame);
  desktop_invalidate();
}
static void end_result_find_input(void) {
  if (search.editing) desktop_commit_input();
  search.editing = false;
  result_find_changed(hal.millis());
  if (search.due) request_match(false);
  desktop_invalidate();
}
char *tool_log_editor(void) {
  if (tool_catalog_active()) return tool_catalog_editor();
  if (active_tools.open) return NULL;
  if (field.open) return field.editing ? field.draft : NULL;
  if (detail.open) return search.editing ? search.draft : NULL;
  if (json_filter.editing) return json_filter.editing == JSON_POINTER ? json_filter.path : json_filter.value;
  return filter.editing ? filter.draft : NULL;
}
static void end_filter_input(void);
static void end_json_input(void) {
  if (!json_filter.editing) return;
  desktop_commit_input();
  json_filter.editing = JSON_STOPPED;
  desktop_invalidate();
}
static void focus_json_input(enum JsonInput input) {
  end_filter_input();
  end_json_input();
  filter.focused = -1;
  json_filter.editing = input;
  input_caret_reset();
  desktop_invalidate();
}
bool tool_log_find(void) {
  if (tool_catalog_active()) return tool_catalog_find();
  if (active_tools.open) return false;
  if (field.open) { focus_result_field(); return true; }
  if (detail.open) {
    if (!result_find_available()) return false;
    search.open = search.editing = true;
  } else {
    if (filter.outputs || filter.protocol != FILTERABLE) return false;
    end_json_input();
    filter.editing = true;
    filter.focused = -1;
  }
  input_caret_reset();
  desktop_invalidate();
  return true;
}
bool tool_log_input_hit(int x,int y,int w) {
  if (tool_catalog_active()) return tool_catalog_input_hit(x,y,w);
  if (field.open) return control_contains(result_field_input(w),x,y) && tool_log_find();
  if (detail.open) return search.open && control_contains(result_find_field(w),x,y) && tool_log_find();
  if (json_filter.open) {
    for (enum JsonInput input=JSON_POINTER; input<=JSON_VALUE; ++input) {
      if (!control_contains(json_input_box(w,input),x,y)) continue;
      focus_json_input(input);
      return true;
    }
  }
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

static void toggle_output_filter(void) {
  end_filter_input();
  filter.by_output = !filter.by_output;
  filter.due = hal.millis()+FILTER_MS;
  reset_list();
  send_filter();
}
static void apply_json_filter(void) {
  end_json_input();
  end_filter_input();
  size_t path = strlen(json_filter.path), value = strlen(json_filter.value);
  json_filter.invalid = path > SEARCH_BYTES || value > JSON_VALUE_BYTES;
  if (!json_filter.invalid) {
    memcpy(json_filter.applied_path,json_filter.path,path+1);
    memcpy(json_filter.applied_value,json_filter.value,value+1);
    json_filter.applied_stdout = json_filter.stdout_source;
    json_filter.active = true;
    filter.due = 0;
    reset_list();
    request(0);
  }
  desktop_invalidate();
}
static void toggle_json_filter(void) {
  end_json_input();
  end_filter_input();
  filter.focused = -1;
  if (json_filter.open) {
    bool refresh = json_filter.active;
    memset(&json_filter,0,sizeof json_filter);
    if (refresh) {
      filter.due = 0;
      reset_list();
      request(0);
    }
  } else {
    json_filter.open = true;
    focus_json_input(JSON_POINTER);
  }
  desktop_invalidate();
}
static void toggle_json_source(void) {
  end_json_input();
  json_filter.stdout_source = !json_filter.stdout_source;
  desktop_invalidate();
}
void tool_log_end_search(void) {
  if (tool_catalog_active()) { tool_catalog_end_search(); return; }
  if (field.open) { request_field(); return; }
  if (detail.open && search.open) { end_result_find_input(); return; }
  end_json_input();
  end_filter_input();
  send_filter();
}
static void show_catalog(void) {
  if (tool_catalog_active()) { tool_catalog_close(); return; }
  tool_log_end_search();
  tool_log_hide_result();
  active_tools.open = false;
  log_view.scroll.dragging = false;
  tool_catalog_open();
}
static void toggle_activity(void) {
  if (active_tools.open) active_tools.open = false;
  else if (activity_available()) {
    tool_log_end_search();
    filter.focused = -1;
    log_view.scroll.dragging = false;
    active_tools.open = true;
  } else return;
  desktop_invalidate();
}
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
  detail.nonce = next_nonce() | TOOL_LOG_FILE_EXPORT;
  detail.requested = page;
  detail.sent = hal.millis();
  detail.status = 0;
  detail.waiting = true;
  search.waiting = search.reveal = false;
  search.mark_start = search.mark_end = 0;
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

static const char *matched_reference(const char *text) {
  const char *tab = strchr(text,'\t');
  return tab && (size_t)(tab-text) == strlen(detail.row.reference) &&
      !memcmp(text,detail.row.reference,(size_t)(tab-text)) ? tab+1 : NULL;
}

static bool field_frame(const char *text,bool comparing) {
  if (!field.open || comparing != field.comparing || field.status != 'w' || screen_guard_active() ||
      strcmp(field.draft,field.query)) return false;
  size_t nonce;
  if (!number(&text,'\t',&nonce) || nonce != field.nonce) return false;
  text = matched_reference(text);
  if (!text || !*text || text[1] != '\n') return false;
  char status = *text;
  const char *body = text+2;
  if (status == 'r') {
    size_t bytes = strlen(body);
    if (!bytes || bytes > (comparing ? COMPARISON_BYTES : FIELD_BYTES)) return false;
    field.body = strdup(body);
    if (!field.body) status = 'e';
  } else if (!strchr(comparing ? "eniqjpk" : "eniljp",status) || *body) return false;
  field.status = status;
  desktop_invalidate();
  return true;
}

static void field_page_frame(const char *text) {
  size_t index,pages;
  if (!filter.field_pages || !number(&text,'\t',&index) || index!=field.offset ||
      !number(&text,'\t',&pages) || pages>8192 || (pages && index>=pages)) return;
  if (field_frame(text,false) && field.status=='r' && pages) {
    field.pages=pages;
    field.previous=index ? index-1 : 0;
    field.next=index+1<pages ? index+1 : 0;
  }
}

static void comparison_frame(const char *text) {
  if (!field.comparing || !*comparison_base.reference) return;
  const char *tab = strchr(text,'\t');
  if (!tab || (size_t)(tab-text) != strlen(comparison_base.reference) ||
      memcmp(text,comparison_base.reference,(size_t)(tab-text))) return;
  text = tab+1;
  size_t offset,previous,next;
  if (!number(&text,'\t',&offset) || offset != field.offset ||
      !number(&text,'\t',&previous) || (previous && previous >= offset) ||
      !number(&text,'\t',&next) || (next && next <= offset)) return;
  if (field_frame(text,true)) {
    field.previous = previous;
    field.next = next;
  }
}

static void result_frame(const char *text) {
  if (!detail.open || !detail.waiting || screen_guard_active()) return;
  size_t nonce, page, pages;
  if (!number(&text,'\t',&nonce) || nonce != detail.nonce ||
      !number(&text,'\t',&page) || page != detail.requested || !number(&text,'\t',&pages)) return;
  text = matched_reference(text);
  if (!text || !*text || text[1] != '\n') return;
  bool file = *text == 'a';
  char status = file ? 'r' : *text;
  const char *body = text+2;
  size_t length = strlen(body);
  if (length > RESULT_BYTES || (status == 'r' ? page >= pages :
      (status != 'p' && status != 'e') || pages || length)) return;
  memcpy(detail.body,body,length+1);
  detail.status = status;
  detail.file_available = file;
  detail.page = page;
  detail.pages = pages;
  detail.measured_w = 0;
  detail.waiting = false;
  if (status != 'r' && search.open) close_result_find();
  if (status == 'r' && search.due) request_match(false);
  if (detail.save_on_load) {
    detail.save_on_load = false;
    if (file) tool_log_export_file(true);
  }
  desktop_invalidate();
}
static void search_frame(const char *text) {
  if (!detail.open || !search.open || !search.waiting || screen_guard_active() ||
      strcmp(search.draft,search.query)) return;
  size_t nonce;
  if (!number(&text,'\t',&nonce) || nonce != search.nonce) return;
  text = matched_reference(text);
  if (!text || !*text) return;
  char status = *text;
  if (status == 'r') {
    if (text[1] != '\t') return;
    text += 2;
    size_t page,pages,start,end,from,to;
    if (!number(&text,'\t',&page) || !number(&text,'\t',&pages) || page >= pages ||
        !number(&text,'\t',&start) || !number(&text,'\t',&end) || end <= start || end-start > SEARCH_BYTES ||
        !number(&text,'\t',&from) || !number(&text,'\n',&to)) return;
    size_t length = strlen(text);
    if (length > RESULT_BYTES || from >= to || to > length ||
        (text[from]&0xc0) == 0x80 || (text[to]&0xc0) == 0x80) return;
    memcpy(detail.body,text,length+1);
    detail.status = 'r';
    detail.page = page;
    detail.pages = pages;
    detail.measured_w = 0;
    detail.scroll = (struct ScrollBarInput){0};
    detail.copied = detail.command_copied = false;
    search.start = start;
    search.end = end;
    search.mark_start = from;
    search.mark_end = to;
    search.reveal = true;
  } else {
    if ((status != 'n' && status != 'e' && status != 'p') || text[1] != '\n' || text[2]) return;
    if (status == 'p') {
      memset(detail.body,0,sizeof detail.body);
      detail.status = status;
      close_result_find();
      return;
    }
  }
  search.status = status;
  search.waiting = false;
  desktop_invalidate();
}
static char export_response(const char *text,char *destination,size_t capacity,bool json) {
  if (!strcmp(text,"e")) return 'e';
  if (strncmp(text,"s\t/",3)) return 0;
  const char *path = text+2;
  size_t length = strlen(path);
  if (length>=capacity || length<6 || (json && strcmp(path+length-5,".json"))) return 0;
  for (size_t i=0; i<length; ++i)
    if ((unsigned char)path[i]<32 || path[i]==127) return 0;
  memcpy(destination,path,length+1);
  return 's';
}
static void export_frame(const char *text,bool file) {
  size_t nonce;
  if (!detail.open || detail.export_state!='w' || !number(&text,'\t',&nonce) ||
      nonce!=detail.export_nonce || file!=detail.export_file) return;
  char state = export_response(text,detail.export_path,sizeof detail.export_path,!file);
  if (!state) return;
  detail.export_state = state;
  desktop_invalidate();
}
static void folder_frame(const char *text,bool audit) {
  size_t nonce;
  if (filter.outputs == audit || output_folder.state!='w' ||
      !number(&text,'\t',&nonce) || nonce!=output_folder.nonce) return;
  char state = export_response(text,output_folder.path,sizeof output_folder.path,audit);
  if (!state) return;
  output_folder.state = state;
  desktop_invalidate();
}
static void receive_rows(const struct ToolRow rows[],size_t first,size_t total,size_t count) {
  memcpy(log_view.rows,rows,count*sizeof rows[0]);
  log_view.first = first;
  log_view.total = total;
  if (log_view.cursor >= total) log_view.cursor = SIZE_MAX;
  log_view.count = count;
  log_view.loaded = true;
  log_view.waiting = log_view.failed = false;
  desktop_invalidate();
}

static void output_page(const char *text) {
  size_t nonce, first, total;
  if (!number(&text,'\t',&nonce) || nonce != log_view.nonce ||
      !number(&text,'\t',&first) || first != log_view.requested || !number(&text,'\n',&total)) return;
  struct ToolRow rows[ROWS] = {0};
  size_t count = total > first ? total-first : 0;
  if (count > ROWS) count = ROWS;
  for (size_t i=0; i<count; ++i) {
    const char *end = strchr(text,'\n');
    const char *tab = end ? memchr(text,'\t',(size_t)(end-text)) : NULL;
    if (!tab || tab[1] != '/' || tab+2 >= end || (size_t)(tab-text) >= sizeof rows[i].reference ||
        (size_t)(end-tab-1) >= sizeof rows[i].path || !valid_reference(text,tab)) return;
    for (const char *p=tab+1; p<end; ++p)
      if ((unsigned char)*p<32 || (unsigned char)*p==127) return;
    memcpy(rows[i].reference,text,(size_t)(tab-text));
    memcpy(rows[i].path,tab+1,(size_t)(end-tab-1));
    text = end+1;
  }
  if (!*text) receive_rows(rows,first,total,count);
}

void tool_log_frame(const char *text) {
  if (tool_catalog_frame(text)) return;
  if (text[0] == 'd' && text[1] == '\t') { result_frame(text+2); return; }
  if (text[0] == 's' && text[1] == '\t') { search_frame(text+2); return; }
  if (text[0] == 'J' && text[1] == '\t') { field_page_frame(text+2); return; }
  if (text[0] == 'j' && text[1] == '\t') { if (!filter.field_pages) field_frame(text+2,false); return; }
  if (text[0] == 'G' && text[1] == '\t') { comparison_frame(text+2); return; }
  if (text[0] == 'b' && text[1] == '\t') { folder_frame(text+2,false); return; }
  if (text[0] == 'z' && text[1] == '\t') {
    if (!strcmp(text+2,"capability") && filter.audit_probed && window_get(WIN_TOOL_LOG)->open) {
      filter.audit_supported = true;
      desktop_invalidate();
    } else folder_frame(text+2,true);
    return;
  }
  if ((text[0] == 'x' || text[0] == 'a') && text[1] == '\t') {
    export_frame(text+2,text[0] == 'a');
    return;
  }
  if (!log_view.waiting) return;
  if (filter.outputs) {
    if (text[0]=='o' && text[1]=='\t') output_page(text+2);
    return;
  }
  bool result_export = text[0] == 'e' && text[1] == '\t';
  if (result_export) text += 2;
  bool result_search = text[0] == 'v' && text[1] == '\t';
  if (result_search) text += 2;
  bool can_search_outputs = text[0] == 'y' && text[1] == '\t';
  if (can_search_outputs) text += 2;
  bool result_field = text[0] == 'h' && text[1] == '\t';
  if (result_field) text += 2;
  bool field_pages = result_field && text[0]=='J' && text[1]=='\t';
  if (field_pages) text+=2;
  bool result_compare = text[0] == 'g' && text[1] == '\t';
  if (result_compare) text += 2;
  bool can_filter_json = text[0] == 'i' && text[1] == '\t';
  if (can_filter_json) {
    text += 2;
    const char *tail = text;
    size_t nonce, first;
    if (json_filter.active && number(&tail,'\t',&nonce) && nonce == log_view.nonce &&
        number(&tail,'\t',&first) && first == log_view.requested && !strcmp(tail,"e")) {
      log_view.waiting = false;
      json_filter.invalid = true;
      desktop_invalidate();
      return;
    }
  }
  bool message_scope = text[0] == 'm' && text[1] == '\t';
  if (message_scope != (filter.message != 0)) return;
  bool question_scope = message_scope || (text[0] == 'q' && text[1] == '\t');
  bool filtered = question_scope || (text[0] == 'f' && text[1] == '\t');
  if (filtered) text += 2;
  if ((filter.protocol == FILTERABLE && !filtered) || (filter.protocol == LEGACY && filtered)) return;
  size_t nonce, first, total;
  if (!number(&text,'\t',&nonce) || nonce != log_view.nonce ||
      !number(&text,'\t',&first) || first != log_view.requested || !number(&text,'\n',&total)) return;
  struct HistoryStats stats = {0};
  if (text[0] == 'k' && text[1] == '\t') {
    if (!filter.summary || !filtered) return;
    text += 2;
    size_t remaining = total;
    for (int i=0; i<5; ++i) {
      if (!number(&text,'\t',&stats.states[i]) || stats.states[i] > remaining) return;
      remaining -= stats.states[i];
    }
    if (remaining || !number(&text,'\t',&stats.tools) || stats.tools > total ||
        (!stats.tools && total) || !number(&text,'\t',&stats.timed) || stats.timed > total ||
        !number(&text,'\t',&stats.sum) || !number(&text,'\n',&stats.maximum) ||
        stats.maximum > UINT32_MAX || stats.maximum > stats.sum ||
        (!stats.maximum ? stats.sum != 0 : (stats.sum-1)/stats.maximum >= stats.timed)) return;
    stats.valid = true;
  }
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
      const char *time = memchr(reference+1,'\t',(size_t)(end-reference-1));
      const char *reference_end = time ? time : end;
      if ((size_t)(reference_end-reference-1) >= sizeof rows[i].reference ||
          !valid_reference(reference+1,reference_end)) return;
      memcpy(rows[i].reference,reference+1,(size_t)(reference_end-reference-1));
      if (time && time+1 != end) {
        const char *digits = time+1;
        size_t ms;
        if (!number(&digits,'\n',&ms) || digits != end+1) return;
        rows[i].recorded_at_ms = ms;
        rows[i].has_recorded_at = true;
      }
    }
    rows[i].state = *text;
    memcpy(rows[i].scope,scope,(size_t)(tab-scope));
    memcpy(rows[i].name,tab+1,(size_t)(name_end-tab-1));
    text = end+1;
  }
  if (*text) return;
  log_view.stats = stats;
  if (filter.summary && !stats.valid) {
    filter.summary = false;
    filter.summary_unsupported = true;
  }
  filter.result_search = result_search;
  filter.result_export = result_export;
  filter.result_field = result_field;
  filter.field_pages = field_pages;
  filter.result_compare = result_compare;
  filter.can_search_outputs = can_search_outputs;
  filter.can_filter_json = can_filter_json;
  if (!can_filter_json) memset(&json_filter,0,sizeof json_filter);
  if (!can_search_outputs) filter.by_output = false;
  if (filtered) {
    filter.protocol = FILTERABLE;
    filter.question_scope = question_scope;
    if (!question_scope) filter.latest = false;
    if (filter.focused >= FILTER_COUNT + filter.question_scope + filter.can_search_outputs +
                          (can_filter_json ? json_filter.open ? 3 : 1 : 0)) filter.focused = -1;
  }
  receive_rows(rows,first,total,count);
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
  if (*row->path) {
    const char *name = strrchr(row->path,'/');
    row_label(area.x,area.y,area.w,area.h,name+1,INK,1,false);
    return;
  }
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
static bool format_recorded_at(const struct ToolRow *row,char text[32],bool full) {
  if (!row->has_recorded_at) return false;
  time_t seconds = (time_t)(row->recorded_at_ms/1000);
  struct tm local;
  return localtime_r(&seconds,&local) &&
      strftime(text,32,full ? "%Y-%m-%d %H:%M:%S" : "%m-%d %H:%M:%S",&local);
}

static int result_top(void) {
  return field.open ? FIELD_TOP+(field.comparing ? 25 : 0) : RESULT_TOP+(search.open ? SEARCH_HEIGHT : 0);
}
static bool result_has_footer_actions(void) {
  return field.open ? (field.comparing || field.pages>1) : filter.result_compare && !detail.waiting && detail.status == 'r';
}
static int result_bottom(int h) { return h-RESULT_FOOT-(result_has_footer_actions() ? 10 : 0); }
static const char *result_body(void) { return field.open ? (field.body ? field.body : "") : detail.body; }
static struct ScrollBar detail_bar(int w,int h) {
  int top = result_top(), visible = result_bottom(h)-top;
  if (visible < 0) visible = 0;
  unsigned font = linux_font_percent();
  bool remeasure = detail.measured_w != w || detail.measured_font != font;
  if (remeasure && search.mark_end) search.reveal = true;
  if (remeasure || (search.reveal && visible > 24)) {
    int row = 0;
    int height = search.mark_end
        ? wrap_highlight(22,0,w-40,detail.body,1,0,INK,search.mark_start,search.mark_end,&row)
        : wrap(22,0,w-40,result_body(),1,0,INK);
    detail.measured_w = w;
    detail.measured_font = font;
    detail.extent = height > 0 ? (size_t)height : 0;
    if (search.reveal && visible > 24) {
      detail.top = row > 23 ? (size_t)(row-23) : 0;
      search.reveal = false;
    }
  }
  return scroll_bar((struct ControlRect){w-28,top,20,visible},
                    detail.extent,(size_t)visible,detail.top);
}
static struct ControlRect detail_arrow(int w,bool next) {
  return control_quick_button(w-(next ? 166 : 270),44);
}
static struct ControlRect copy_button(int w) {
  if (field.open) return control_quick_button(result_field_source(w).x-48,7);
  return control_quick_button(w-286,7);
}
static struct ControlRect command_button(int w) { return (struct ControlRect){w-52,7,40,34}; }
static struct ControlRect export_button(int w) { return control_quick_button(w-148,7); }
static struct ControlRect file_button(int w) { return control_quick_button(w-194,7); }
static const char *command_thread(void) {
  const char *thread = desktop_thread_id();
  const char *id_chars = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_-";
  return !screen_guard_active() && *thread && thread[strspn(thread,id_chars)] == 0 ? thread : NULL;
}
static bool command_available(void) {
  return detail.open && !detail.waiting && detail.status == 'r' && command_thread() && *detail.row.reference;
}
static bool base_available(void) { return filter.result_compare && command_available(); }
static bool current_is_base(void) { return !strcmp(comparison_base.reference,detail.row.reference); }
static bool comparison_available(void) {
  return base_available() && *comparison_base.reference && !current_is_base();
}
static void toggle_comparison_base(void) {
  if (!base_available()) return;
  comparison_base = current_is_base() ? (struct ToolRow){0} : detail.row;
  desktop_invalidate();
}
static bool watch_available(void) {
  return !filter.outputs && !json_filter.invalid && command_thread() &&
         (!filter.by_output || strlen(filter.query) <= SEARCH_BYTES);
}
static bool audit_available(void) {
  return filter.audit_supported && watch_available() && log_view.loaded && !log_view.failed &&
         !filter.due && log_view.total > 0;
}
static void request_audit(void) {
  const char *thread = command_thread();
  if (!thread || !audit_available() || output_folder.state=='w') return;
  if (output_folder.state=='s') { files_reveal(output_folder.path); return; }
  char scope[24];
  if (filter.message) snprintf(scope,sizeof scope,"%zu",filter.message);
  else snprintf(scope,sizeof scope,"%s",filter.latest ? "latest" : "conversation");
  const bool raw = filter.by_output && *filter.query;
  output_folder.nonce = next_nonce();
  output_folder.sent = hal.millis();
  output_folder.state = 'w';
  output_folder.path[0] = 0;
  char frame[DESKTOP_EDIT_BYTES+JSON_QUERY_BYTES+128], json[JSON_QUERY_BYTES];
  json_query_prefix(json,sizeof json);
  snprintf(frame,sizeof frame,"z\t%u\t%s\t%s\t%s\t%c\t%s%s",output_folder.nonce,thread,scope,
           filters[filter.mode].name,raw ? 'r' : 'n',json,filter.query);
  send_frame(TOOL_LOG_FRAME,frame);
  desktop_invalidate();
}
static char *append_watch_argument(char *at,const char *option,const char *value) {
  *at++ = ' ';
  size_t length = strlen(option);
  memcpy(at,option,length);
  at += length;
  *at++ = ' ';
  *at++ = '\'';
  for (const char *p=value; *p; ++p) {
    if (*p=='\'') {
      memcpy(at,"'\\''",4);
      at += 4;
    } else *at++ = *p;
  }
  *at++ = '\'';
  *at = 0;
  return at;
}
static void copy_watch_command(void) {
  const char *thread = command_thread();
  if (!thread || !watch_available()) return;
  char scope[48] = "";
  if (filter.message) snprintf(scope,sizeof scope," --question %zu",filter.message);
  else if (filter.latest) strcpy(scope," --latest-question");
  char command[384+4*(DESKTOP_EDIT_BYTES+SEARCH_BYTES+JSON_VALUE_BYTES)];
  int length = snprintf(command,sizeof command,
      "sudo /opt/agenticos/agenticos --tool-log --watch --data-dir /var/lib/agenticos-dev/home/.local/share/agenticos"
      " --thread %s%s%s%s",thread,scope,filter.mode ? " --state " : "",filters[filter.mode].name);
  if (length < 0 || (size_t)length >= sizeof command) return;
  char *at = command+length;
  if (*filter.query)
    at = append_watch_argument(at,filter.by_output ? "--contains" : "--name",filter.query);
  if (json_filter.active) {
    at = append_watch_argument(at,"--pointer",json_filter.applied_path);
    if (json_filter.applied_stdout) at = append_watch_argument(at,"--source",json_source());
    if (*json_filter.applied_value) append_watch_argument(at,"--equals",json_filter.applied_value);
  }
  clipboard_copy(command);
  filter.watch_copied = true;
  desktop_invalidate();
}
static bool export_available(bool file) {
  return (file ? detail.file_available : filter.result_export) && command_available() && !tool_catalog_active();
}

static bool request_export(bool file,bool down) {
  if (!export_available(file) || search.editing) return false;
  if (down && detail.export_state!='w') {
    detail.export_nonce = next_nonce();
    detail.export_sent = hal.millis();
    detail.export_state = 'w';
    detail.export_file = file;
    detail.export_path[0] = 0;
    char request[128];
    snprintf(request,sizeof request,"%c\t%u\t%s\t%s",file ? 'a' : 'x',detail.export_nonce,desktop_thread_id(),detail.row.reference);
    send_frame(TOOL_LOG_FRAME,request);
    desktop_invalidate();
  }
  return true;
}

static bool folder_available(void) {
  return filter.outputs && !detail.open && log_view.loaded && log_view.total &&
         !tool_catalog_active() && !screen_guard_active();
}
static bool request_folder(bool down) {
  if (!folder_available()) return false;
  if (!down || output_folder.state=='w') return true;
  if (output_folder.state=='s') {
    files_open_directory(output_folder.path);
    return true;
  }
  output_folder.nonce = next_nonce();
  output_folder.sent = hal.millis();
  output_folder.state = 'w';
  output_folder.path[0] = 0;
  char request[128];
  snprintf(request,sizeof request,"b\t%u\t%s\t%zu",output_folder.nonce,filter.thread,filter.message);
  send_frame(TOOL_LOG_FRAME,request);
  desktop_invalidate();
  return true;
}
bool tool_log_export_result(bool down) {
  if (field.open) return false;
  if (filter.outputs && !detail.open) return request_folder(down);
  return request_export(false,down);
}

static bool export_saved(bool file) { return file == detail.export_file && detail.export_state == 's'; }

bool tool_log_export_file(bool down) {
  if (field.open) return false;
  if (!export_available(true) || search.editing) return false;
  if (!export_saved(true)) return request_export(true,down);
  if (down) files_reveal(detail.export_path);
  return true;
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
  if (field.open) return field.status == 'r' && !strcmp(field.draft,field.query) && !screen_guard_active();
  return detail.open && !detail.waiting && detail.status == 'r' && *detail.body && !screen_guard_active();
}
bool tool_log_copy_result(bool down) {
  if (tool_catalog_active()) return tool_catalog_copy(down);
  if (field.open && field.editing) return false;
  if (!copy_available()) return false;
  if (down) {
    clipboard_copy(result_body());
    if (field.open) field.copied = true;
    else {
      detail.copied = true;
      detail.command_copied = false;
    }
    desktop_invalidate();
  }
  return true;
}
static void detail_icon(struct ControlRect r,enum Icon icon,unsigned hint) {
  rounded(r.x,r.y,r.w,r.h,8,ROW_SURFACE);
  linux_icon(icon,r.x+(r.w-18)/2,r.y+(r.h-18)/2,18,ACCENT,0);
  control_hint(r,hint);
}
static bool detail_can_page(bool next) {
  return !field.open && !detail.waiting && detail.status == 'r' &&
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
  detail.save_on_load = filter.outputs;
  log_view.scroll.dragging = false;
  if (filter.by_output && filter.result_search && *filter.query && strlen(filter.query) <= SEARCH_BYTES) {
    search.open = true;
    memcpy(search.draft,filter.query,strlen(filter.query)+1);
    result_find_changed(hal.millis());
  }
  request_detail(0);
}
static bool can_find_next(bool previous) {
  return !search.waiting && !detail.waiting && *search.query && (!previous || search.start);
}
static void advance_match(bool previous) {
  if (search.editing) desktop_commit_input();
  search.editing = false;
  result_find_changed(hal.millis());
  if (search.due) request_match(false);
  else if (can_find_next(previous)) request_match(previous);
  desktop_invalidate();
}
static void draw_result_find(int w) {
  struct ControlRect field = result_find_field(w);
  bool focused = search.editing && window_focus() == WIN_TOOL_LOG;
  control_field(field.x,field.y,field.w,field.h,focused);
  if (search.waiting || search.due) linux_activity(field.x+7,field.y+6,ACCENT);
  else linux_icon(IC_SEARCH,field.x+10,field.y+8,18,DIM,0);
  input_draw_line(field.x+35,field.y+9,field.x+field.w-7,search.draft,tr(T_terminal_find),focused);
  static const enum Icon icons[] = {IC_UP,IC_DOWN,IC_CLOSE};
  static const unsigned hints[] = {T_hint_previous_match,T_hint_next_match,T_hint_close_search};
  for (enum SearchAction i=MATCH_PREVIOUS; i<SEARCH_ACTIONS; ++i) {
    struct ControlRect button = result_find_action(w,i);
    if (i==SEARCH_CLOSE || can_find_next(i==MATCH_PREVIOUS))
      control_icon_action(button,icons[i],hints[i],false);
    else {
      control_face(button.x,button.y,button.w,button.h,false);
      linux_icon(icons[i],button.x+8,button.y+7,20,DIM,0);
    }
  }
}
static void draw_export(struct ControlRect button,bool file) {
  char state = file == detail.export_file ? detail.export_state : 0;
  if (state == 'w') {
    control_face(button.x,button.y,button.w,button.h,false);
    linux_activity(button.x+12,button.y+9,ACCENT);
    control_hint(button,file ? T_tool_log_file_exporting : T_tool_log_exporting);
  } else if (state == 's') {
    control_icon_action(button,IC_FOLDER,T_plan_report_folder,false);
  } else {
    unsigned hint = state == 'e' ? T_tool_log_export_failed : file ? T_tool_log_file_export : T_tool_log_export;
    control_icon_action(button,file ? IC_FILE : IC_DISK,hint,false);
  }
}

static struct ControlRect field_button(int w) {
  return control_quick_button(w-(export_available(true) ? 240 : export_available(false) ? 194 : 148),7);
}
static bool field_available(void) {
  return filter.result_field && command_available();
}
static void open_result_field(bool comparing) {
  if (comparing ? !comparison_available() : !field_available()) return;
  close_result_find();
  field.open = true;
  field.comparing = comparing;
  field.raw_top = detail.top;
  clear_field_value();
  if (comparing) request_field();
  else focus_result_field();
}
static struct ControlRect compare_base_button(int w,int h) { return control_quick_button(w-62,h-RESULT_FOOT+1); }
static struct ControlRect compare_open_button(int w,int h) { return control_quick_button(w-110,h-RESULT_FOOT+1); }
static struct ControlRect compare_page_button(int w,int h,bool next) {
  return control_quick_button(w-(next ? 62 : 110),h-RESULT_FOOT+1);
}
static bool field_can_page(bool next) {
  return (field.comparing || field.pages>1) && field.status == 'r' && !strcmp(field.draft,field.query) &&
         (next ? field.next != 0 : field.offset != 0);
}
static void turn_field_page(bool next) {
  if (field_can_page(next)) request_field_page(next ? field.next : field.previous);
}
static void draw_comparison_label(const struct ToolRow *row,int x,int w,bool base) {
  char caption[200], timestamp[32] = {0};
  format_recorded_at(row,timestamp,false);
  snprintf(caption,sizeof caption,"%s  %s%s%s  %s",
           tr(base ? T_tool_log_compare_base : T_tool_log_compare_after),row->scope,*row->scope ? "." : "",
           row->name,timestamp);
  row_label(x,91,w,28,caption,DIM,1,false);
}
static void draw_result_field(int w,int h) {
  detail_icon((struct ControlRect){12,8,36,32},IC_BACK,T_back);
  bool copy_ready = copy_available();
  struct ControlRect copy = copy_button(w);
  struct ControlRect source = result_field_source(w);
  int title_end = copy_ready ? copy.x : source.x;
  row_label(58,8,title_end-66,32,tr(field.comparing ? T_tool_log_compare : T_tool_log_field),INK,1,false);
  if (copy_ready)
    control_icon_action(copy,field.copied ? IC_CHECK : IC_COPY,
                        (field.comparing || field.pages>1) ? (field.copied ? T_tool_log_result_copied : T_tool_log_result_copy) :
                        (field.copied ? T_tool_log_field_copied : T_tool_log_field_copy),false);
  bool focused = window_focus() == WIN_TOOL_LOG;
  control_action(source.x,source.y,source.w,field.stdout_source ? IC_CONSOLE : IC_FILE,
                 tr(field.stdout_source ? T_tool_log_field_stdout : T_tool_log_field_result),
                 focused && field.source_focus);
  control_hint(source,T_tool_log_field_source);
  struct ControlRect input = result_field_input(w);
  control_field(input.x,input.y,input.w,input.h,focused && field.editing);
  input_draw_line(input.x+9,input.y+9,input.x+input.w-8,field.draft,tr(field.comparing ? T_tool_log_compare_pointer : T_tool_log_field_pointer),focused && field.editing);
  control_icon_action(result_field_query(w),field.comparing ? IC_SPLIT_COLUMNS : IC_SEARCH,
                      field.comparing ? T_tool_log_compare : T_tool_log_field_query,false);
  int top = result_top(), bottom = result_bottom(h);
  if (bottom < top+20) return;
  if (field.comparing) {
    draw_comparison_label(&comparison_base,12,w/2-18,true);
    draw_comparison_label(&detail.row,w/2,w/2-12,false);
  }
  control_card(10,top-8,w-20,result_has_footer_actions() ? bottom-top+10 : h-top);
  if (result_has_footer_actions()) {
    if (field.pages>1) {
      char page[40];
      snprintf(page,sizeof page,"%zu / %zu",field.offset+1,field.pages);
      row_label(18,h-RESULT_FOOT+2,w-142,32,page,DIM,1,false);
    }
    if (field_can_page(false)) control_icon_action(compare_page_button(w,h,false),IC_BACK,T_previous,false);
    if (field_can_page(true)) control_icon_action(compare_page_button(w,h,true),IC_FORWARD,T_next,false);
  }
  if (copy_available()) {
    struct ScrollBar scroll = detail_bar(w,h);
    if (detail.top > scroll.last) detail.top = scroll.last;
    wrap(22,top-(int)detail.top,w-40,field.body,top,bottom,INK);
    scroll_bar_draw(scroll,&detail.scroll);
    return;
  }
  unsigned notice = 0;
  switch (field.status) {
  case 'w': notice = T_tool_log_result_loading; break;
  case 'n': notice = field.comparing ? T_tool_log_compare_missing : T_tool_log_field_missing; break;
  case 'k': notice = T_tool_log_compare_key_error; break;
  case 'q': notice = T_tool_log_compare_equal; break;
  case 'i': notice = T_tool_log_field_invalid; break;
  case 'l': notice = T_tool_log_field_large; break;
  case 'j': notice = T_tool_log_field_unreadable; break;
  case 'p': notice = T_tool_log_result_private; break;
  case 'e': notice = T_tool_log_result_error; break;
  }
  if (field.status == 'w') linux_activity(22,top+9,ACCENT);
  if (notice) wrap(field.status == 'w' ? 46 : 22,top+9,w-40,tr(notice),top,bottom,DIM);
}

static void draw_detail(int w,int h) {
  detail_icon((struct ControlRect){12,8,36,32},IC_BACK,T_back);
  bool command = command_available();
  struct ControlRect action = command_button(w);
  bool can_find = result_find_available();
  bool can_export = export_available(false), can_save_file = export_available(true);
  struct ControlRect save = export_button(w);
  struct ControlRect file = file_button(w);
  int title_end = can_save_file ? file.x : can_export ? save.x : can_find ? result_find_button(w).x : command ? action.x : w-10;
  if (field_available()) {
    struct ControlRect lookup = field_button(w);
    title_end = lookup.x;
    control_icon_action(lookup,IC_TREE,T_tool_log_field,false);
  }
  if (copy_available() || detail.status == 't') {
    struct ControlRect copy = copy_button(w);
    title_end = copy.x;
    control_icon_action(copy,detail.status == 't' ? IC_RELOAD : detail.copied ? IC_CHECK : IC_COPY,
        detail.status == 't' ? T_hardware_refresh : detail.copied ? T_tool_log_result_copied : T_tool_log_result_copy,false);
  }
  draw_name(&detail.row,(struct ControlRect){58,8,title_end-66,32});
  if (can_find) control_icon_action(result_find_button(w),IC_SEARCH,T_terminal_find,search.open);
  if (command) control_icon_action(action,detail.command_copied ? IC_CHECK : IC_CONSOLE,
      detail.command_copied ? T_tool_log_command_copied : T_tool_log_command_copy,false);
  if (can_export) draw_export(save,false);
  if (can_save_file) draw_export(file,true);
  char timestamp[32];
  bool recorded = format_recorded_at(&detail.row,timestamp,true);
  int status_right = detail.pages > 1 ? detail_arrow(w,false).x-8 : w-128;
  draw_state(&detail.row,(struct ControlRect){22,43,status_right-22,recorded ? 17 : 34});
  char duration[24];
  format_duration(&detail.row,duration);
  row_label(w-120,46,98,31,duration,DIM,1,true);
  if (recorded) {
    char caption[112];
    snprintf(caption,sizeof caption,"%s  %s",tr(T_tool_log_recorded_at),timestamp);
    row_label(22,60,status_right-22,18,caption,DIM,1,false);
  }
  if (detail.pages > 1) {
    char page[48];
    snprintf(page,sizeof page,"%zu / %zu",detail.page+1,detail.pages);
    row_label(w-228,44,60,36,page,DIM,1,true);
    if (detail_can_page(false)) detail_icon(detail_arrow(w,false),IC_BACK,T_previous);
    if (detail_can_page(true)) detail_icon(detail_arrow(w,true),IC_FORWARD,T_next);
  }
  if (search.open) draw_result_find(w);
  int top = result_top(), bottom = result_bottom(h);
  if (bottom < top+20) return;
  control_card(10,top-8,w-20,result_has_footer_actions() ? bottom-top+10 : h-top);
  if (base_available()) {
    bool pinned = current_is_base();
    control_icon_action(compare_base_button(w,h),IC_PIN,
                        pinned ? T_tool_log_compare_clear : T_tool_log_compare_pin,pinned);
    if (comparison_available())
      control_icon_action(compare_open_button(w,h),IC_SPLIT_COLUMNS,T_tool_log_compare,false);
  }
  if (detail.waiting) {
    linux_activity(22,top+9,ACCENT);
    row_label(46,top,w-66,36,tr(T_tool_log_result_loading),DIM,1,false);
    return;
  }
  if (detail.status != 'r' || !*detail.body) {
    unsigned message = detail.status == 'p' ? T_tool_log_result_private :
                       detail.status == 'r' ? T_tool_log_result_empty : T_tool_log_result_error;
    wrap(22,top+8,w-22,tr(message),top,bottom,DIM);
    return;
  }
  struct ScrollBar scroll = detail_bar(w,h);
  if (detail.top > scroll.last) detail.top = scroll.last;
  if (search.mark_end)
    wrap_highlight(22,top-(int)detail.top,w-40,detail.body,top,bottom,INK,
                   search.mark_start,search.mark_end,NULL);
  else wrap(22,top-(int)detail.top,w-40,detail.body,top,bottom,INK);
  scroll_bar_draw(scroll,&detail.scroll);
  unsigned search_notice = search.status == 'i' ? T_tool_log_result_query_limit :
      search.status == 'e' ? T_tool_log_result_find_error : search.status == 'n' ?
      (search.end ? T_tool_log_result_more : T_terminal_find_empty) : 0;
  if (!search_notice && detail.export_state=='e') search_notice = T_tool_log_export_failed;
  if (search_notice) {
    rect(20,h-RESULT_FOOT,w-40,1,LINE);
    int right = comparison_available() ? compare_open_button(w,h).x :
                base_available() ? compare_base_button(w,h).x : w-22;
    row_label(22,h-RESULT_FOOT+2,right-28,32,tr(search_notice),DIM,1,false);
  }
}

static int json_focus_start(void) { return FILTER_COUNT+filter.question_scope+filter.can_search_outputs; }
enum JsonFocus { JSON_TOGGLE_FOCUS, JSON_SOURCE_FOCUS, JSON_APPLY_FOCUS };
static bool json_focused(enum JsonFocus focus) {
  return filter.focused == json_focus_start()+(int)focus && window_focus() == WIN_TOOL_LOG;
}
static void draw_json_filter(int w) {
  struct ControlRect button = json_filter_button(w);
  if (json_focused(JSON_TOGGLE_FOCUS)) {
    rounded(button.x,button.y,button.w,button.h,CONTROL_RADIUS,ACCENT);
    button = (struct ControlRect){button.x+2,button.y+2,button.w-4,button.h-4};
  }
  control_icon_action(button,IC_TREE,T_tool_log_filter_json,json_filter.open);
  if (!json_filter.open) return;
  for (enum JsonInput input=JSON_POINTER; input<=JSON_VALUE; ++input) {
    struct ControlRect box = json_input_box(w,input);
    bool editing = json_filter.editing == input && window_focus() == WIN_TOOL_LOG;
    const char *value = input == JSON_POINTER ? json_filter.path : json_filter.value;
    unsigned placeholder = input == JSON_POINTER ? T_tool_log_field_pointer : T_tool_log_filter_json_value;
    control_field(box.x,box.y,box.w,box.h,editing);
    input_draw_line(box.x+9,box.y+6,box.x+box.w-8,value,tr(placeholder),editing);
    control_hint(box,placeholder);
  }
  struct ControlRect source = json_source_button(w);
  control_icon_action(source,json_filter.stdout_source ? IC_CONSOLE : IC_FILE,
                      json_filter.stdout_source ? T_tool_log_field_stdout : T_tool_log_field_result,
                      json_focused(JSON_SOURCE_FOCUS));
  bool applied = json_filter.active && !json_filter.invalid &&
                 json_filter.stdout_source == json_filter.applied_stdout &&
                 !strcmp(json_filter.path,json_filter.applied_path) && !strcmp(json_filter.value,json_filter.applied_value);
  control_icon_action(json_apply_button(w),applied ? IC_CHECK : IC_SEARCH,T_tool_log_field_query,
                      json_focused(JSON_APPLY_FOCUS));
}

static struct ControlRect summary_area(int w) {
  return (struct ControlRect){10,header_shift()-summary_height(),w-(activity_available() ? 66 : 20),summary_height()-2};
}
static void draw_summary(int w) {
  struct ControlRect box = summary_area(w);
  int y = box.y;
  control_card(box.x,y,box.w,box.h);
  if (filter.compact_summary) {
    control_hint(box,T_tool_log_summary_next);
    linux_icon(IC_DOWN,box.x+box.w-22,y+7,16,ACCENT,0);
  }
  const struct HistoryStats *s = &log_view.stats;
  if (!s->valid) {
    if (log_view.waiting) linux_activity(w/2-8,y+box.h/2-8,ACCENT);
    return;
  }
  const unsigned captions[] = {T_tool_log_returned,T_tool_log_verified,T_tool_log_failed,
    T_tool_log_skipped,T_tool_log_unknown,T_tool_log_tool_count,T_tool_log_timed,
    T_tool_log_sum,T_tool_log_max};
  int span = (box.w-12-(filter.compact_summary ? 20 : 0))/3;
  int first = filter.compact_summary ? (int)filter.summary_row*3 : 0;
  for (int i=first; i<first+(filter.compact_summary ? 3 : 9); ++i) {
    char value[32], label[128];
    if (i < 7) snprintf(value,sizeof value,"%zu",i<5 ? s->states[i] : i==5 ? s->tools : s->timed);
    else if (!s->timed) snprintf(value,sizeof value,"—");
    else {
      size_t ms = i==7 ? s->sum : s->maximum;
      if (ms<1000) snprintf(value,sizeof value,"%zu ms",ms);
      else snprintf(value,sizeof value,"%zu.%03zu s",ms/1000,ms%1000);
    }
    snprintf(label,sizeof label,"%s  %s",value,tr(captions[i]));
    row_label(18+(i%3)*span,y+(filter.compact_summary ? 5 : 2)+20*((i-first)/3),span-5,20,label,i>=5 ? ACCENT : INK,1,false);
  }
}

static void draw_filters(int w) {
  if (summary_available()) {
    control_icon_action(summary_button(w),IC_USAGE,T_tool_log_summary,filter.summary);
    if (filter.summary) draw_summary(w);
  }
  struct ControlRect field = query_field(w);
  bool focused = filter.editing && window_focus() == WIN_TOOL_LOG;
  control_field(field.x,field.y,field.w,field.h,focused);
  linux_icon(IC_SEARCH,field.x+10,field.y+7,18,focused ? ACCENT : DIM,0);
  int right = field.x+field.w-8;
  if (*filter.draft) {
    struct ControlRect clear = query_clear(w);
    linux_icon(IC_CLOSE,clear.x+8,clear.y+7,16,DIM,0);
    control_hint(clear,T_hint_clear_search);
    right = clear.x-2;
  }
  input_draw_line(field.x+35,field.y+8,right,filter.draft,
                  tr(filter.by_output ? T_tool_log_filter_output : T_tool_log_filter_name),focused);
  if (filter.can_search_outputs) {
    struct ControlRect scope = output_filter_button(w);
    bool scope_focus = filter.focused == FILTER_COUNT+filter.question_scope && window_focus() == WIN_TOOL_LOG;
    if (scope_focus) rounded(scope.x,scope.y,scope.w,scope.h,CONTROL_RADIUS,ACCENT);
    struct ControlRect inner = scope_focus ? (struct ControlRect){scope.x+2,scope.y+2,scope.w-4,scope.h-4} : scope;
    control_icon_action(inner,IC_TOOL_LOG,filter.by_output ? T_tool_log_filter_name : T_tool_log_filter_output,filter.by_output);
  }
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
      control_hint(scope,T_hint_clear_message_scope);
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
  if (filter.can_filter_json) draw_json_filter(w);
}

static struct ControlRect activity_stop_button(int w) { return (struct ControlRect){w-52,9,36,32}; }
static struct ControlRect activity_question_button(int w,bool can_stop) {
  return (struct ControlRect){w-(can_stop ? 96 : 52),9,36,32};
}

static void draw_activity(int w) {
  bool can_stop = desktop_reply_can_stop();
  bool stopping = desktop_reply_is_stopping();
  enum ReplyQuestionPhase phase = stopping ? REPLY_QUESTION_NONE : reply_question_phase();
  bool question = phase != REPLY_QUESTION_NONE;
  control_detail_title(16,w-16-44*(can_stop+question),tr(T_tool_activity_title),T_back);
  if (can_stop) control_icon_action(activity_stop_button(w),IC_STOP,T_stop_reply,false);
  if (question) control_icon_action(activity_question_button(w,can_stop),IC_CHAT,T_reply_question_title,false);
  if (!active_tools.count && !active_tools.queued && !question) {
    row_label(16,52,w-32,36,tr(stopping ? T_tool_activity_stopping : T_tool_activity_idle),DIM,1,false);
    return;
  }
  uint64_t now = hal.millis();
  uint64_t wait = question ? reply_question_wait_ms(now) :
                  now >= active_tools.started ? now-active_tools.started : 0;
  uint64_t seconds = wait/1000;
  char elapsed[40], caption[144];
  snprintf(elapsed,sizeof elapsed,"%" PRIu64 ":%02" PRIu64,seconds/60,seconds%60);
  if (!question && active_tools.total > 1)
    snprintf(caption,sizeof caption,tr(T_tool_activity_batch),active_tools.completed,
             active_tools.total,active_tools.queued,elapsed);
  else snprintf(caption,sizeof caption,tr(question ? T_reply_question_elapsed : T_tool_activity_elapsed),elapsed);
  if (phase == REPLY_QUESTION_WAITING) linux_icon(IC_CHAT,16,55,20,ACCENT,0);
  else linux_activity(16,55,ACCENT);
  const char *status = stopping ? tr(T_tool_activity_stopping) :
                       phase == REPLY_QUESTION_SUBMITTING ? tr(T_reply_question_saving) : caption;
  row_label(43,46,w-59,40,status,INK,1,false);
  if (!active_tools.count) return;
  control_card(12,84,w-24,(int)active_tools.count*ROW_HEIGHT+4);
  for (unsigned i=0; i<active_tools.count; ++i) {
    int y = 86+(int)i*ROW_HEIGHT;
    list_view_row_draw((struct ControlRect){14,y,w-28,ROW_HEIGHT},false,i%2!=0);
    row_label(23,y,w-128,ROW_HEIGHT,active_tools.rows[i].name,INK,1,false);
    row_label(w-96,y,76,ROW_HEIGHT,active_tools.rows[i].scope,DIM,1,true);
  }
}

void tool_log_draw(int w, int h) {
  if (tool_catalog_active()) { tool_catalog_draw(w,h); return; }
  if (active_tools.open) { draw_activity(w); return; }
  if (field.open) { draw_result_field(w,h); return; }
  if (detail.open) { draw_detail(w,h); return; }
  // 矮視窗仍保留至少一列工具，摘要可逐列切換。
  filter.compact_summary = h < FILTER_HEIGHT+(json_filter.open ? JSON_FILTER_HEIGHT : 0)
                             +SUMMARY_HEIGHT+36+ROW_HEIGHT+12;
  struct ListView list = layout(w,h);
  size_t last = scroll_last(log_view.total,(size_t)list.rows);
  if (log_view.top > last) log_view.top = last;
  int offset = header_shift();
  if (offset) draw_filters(w);
  const char *running = desktop_running_tools();
  if (*running && !filter.message && !filter.summary) {
    linux_activity(16,9+offset,ACCENT);
    char status[232];
    snprintf(status,sizeof status,"%s · %s",tr(T_tools_running),running);
    int right = activity_available() ? activity_button(w).x-5 : w-19;
    row_label(40,3+offset,right-40,34,status,ACCENT,1,false);
  }
  if (activity_available())
    control_icon_action(activity_button(w),IC_MONITOR,T_tool_activity_title,false);
  bool watch = watch_available();
  bool audit = audit_available();
  int duration_x = w-(audit ? 218 : watch ? 193 : 151);
  int duration_width = audit ? 78 : 96;
  int state_x = duration_x-(audit && w < 560 ? 114 : 154);
  int table_y = table_top();
  control_card(10,table_y,w-20,h-8-table_y);
  if (filter.outputs) {
    struct ControlRect save = catalog_button(w);
    unsigned caption = T_files_name;
    if (folder_available()) {
      if (output_folder.state=='w') {
        caption = T_tool_log_folder_exporting;
        control_face(save.x,save.y,save.w,save.h,false);
        linux_activity(save.x+8,save.y+8,ACCENT);
        control_hint(save,caption);
      } else if (output_folder.state=='s') {
        control_icon_action(save,IC_FOLDER,T_plan_report_folder,false);
      } else {
        unsigned hint = output_folder.state=='e' ? T_tool_log_export_failed : T_tool_log_folder_export;
        if (output_folder.state=='e') caption = hint;
        control_icon_action(save,IC_DISK,hint,false);
      }
    }
    row_label(22,table_y+4,save.x-30,28,tr(caption),DIM,1,false);
  } else {
    row_label(22,table_y+4,state_x-28,28,tr(T_tool_log_name),DIM,1,false);
    row_label(state_x,table_y+4,duration_x-state_x-8,28,tr(T_tool_log_state),DIM,1,false);
    row_label(duration_x,table_y+4,duration_width,28,tr(T_tool_log_duration),DIM,1,true);
    if (audit) {
      struct ControlRect save = audit_button(w);
      if (output_folder.state=='w') {
        control_face(save.x,save.y,save.w,save.h,false);
        linux_activity(save.x+6,save.y+6,ACCENT);
        control_hint(save,T_tool_log_audit_exporting);
      } else if (output_folder.state=='s') {
        control_icon_action(save,IC_FOLDER,T_plan_report_folder,false);
      } else {
        control_icon_action(save,IC_DISK,output_folder.state=='e' ? T_tool_log_export_failed : T_tool_log_audit_export,false);
      }
    }
    if (watch) control_icon_action(watch_button(w),filter.watch_copied ? IC_CHECK : IC_CONSOLE,
      filter.watch_copied ? T_tool_log_command_copied : T_tool_log_watch_command,false);
    control_icon_action(catalog_button(w),IC_SEARCH,T_tool_catalog_title,false);
  }
  rect(18,table_y+33,w-36,1,LINE);

  size_t end = log_view.top + (size_t)list.rows;
  if (end > log_view.total) end = log_view.total;
  bool missing = log_view.top < end && (!in_cache(log_view.top) || !in_cache(end-1));
  int top = list_top();
  if (missing && !log_view.waiting && !log_view.failed && !filter.due) request(retry_start());
  if (json_filter.invalid) {
    wrap(22,top+8,w-44,tr(T_tool_log_filter_json_invalid),top,h-12,DIM);
  } else if (filter.by_output && strlen(filter.query) > SEARCH_BYTES) {
    row_label(22,top,w-44,40,tr(T_tool_log_result_query_limit),DIM,1,false);
  } else if (filter.due || (log_view.waiting && (!log_view.loaded || missing))) {
    linux_activity(22,top+10,ACCENT);
    row_label(45,top,w-67,40,tr(T_tool_log_loading),DIM,1,false);
  } else if (log_view.failed) {
    row_label(22,top,w-44,36,tr(T_tool_log_timeout),DIM,1,false);
    control_icon_action(list_retry(),IC_RELOAD,T_hardware_refresh,false);
  } else if (!log_view.total) {
    unsigned caption = filter.outputs ? T_chat_outputs_empty :
        filter.mode || filter.latest || filter.message || *filter.query || json_filter.active ?
        T_tool_log_no_matches : T_tool_log_empty;
    row_label(22,top,w-44,40,tr(caption),DIM,1,false);
  } else if (!missing) {
    for (size_t index = log_view.top; index < end; ++index) {
      const struct ToolRow *row = &log_view.rows[index-log_view.first];
      struct ControlRect r = list_view_row(list,(int)(index-log_view.top));
      list_view_row_draw(r,index == log_view.cursor,index%2 != 0);
      if (filter.outputs) {
        linux_icon(IC_FILE,22,r.y+8,18,ACCENT,0);
        row_label(48,r.y,w-127,r.h,row->path,INK,1,false);
        control_icon_action((struct ControlRect){w-72,r.y+2,38,r.h-4},IC_DISK,T_tool_log_file_export,false);
      } else {
        char timestamp[32];
        if (format_recorded_at(row,timestamp,false)) {
          draw_name(row,(struct ControlRect){22,r.y,state_x-30,r.h/2});
          row_label(22,r.y+r.h/2,state_x-30,r.h-r.h/2,timestamp,DIM,1,false);
        } else draw_name(row,(struct ControlRect){22,r.y,state_x-30,r.h});
        draw_state(row,(struct ControlRect){state_x,r.y,duration_x-state_x-8,r.h});
        char duration[24];
        format_duration(row,duration);
        row_label(duration_x,r.y,duration_width,r.h,duration,DIM,1,true);
        if (*row->reference) {
          bool pinned = !strcmp(row->reference,comparison_base.reference);
          linux_icon(pinned ? IC_PIN : IC_FORWARD,w-49,r.y+9,16,ACCENT,0);
        }
      }
    }
  }
  scroll_bar_draw(bar(w,h),&log_view.scroll);
}

void tool_log_tap(int x, int y, int w, int h) {
  if (tool_catalog_active()) { tool_catalog_tap(x,y,w,h); return; }
  if (active_tools.open) {
    bool can_stop = desktop_reply_can_stop();
    if (control_contains(control_detail_back(16),x,y)) toggle_activity();
    else if (can_stop && control_contains(activity_stop_button(w),x,y))
      desktop_request_reply_stop();
    else if (reply_question_can_reveal() && control_contains(activity_question_button(w,can_stop),x,y))
      reply_question_reveal();
    return;
  }
  uint64_t now = hal.millis();
  if (field.open) {
    if (control_contains((struct ControlRect){12,8,36,32},x,y)) close_result_field();
    else if (tool_log_input_hit(x,y,w)) return;
    else if (control_contains(result_field_source(w),x,y)) toggle_field_source();
    else if (control_contains(result_field_query(w),x,y)) request_field();
    else if (field_can_page(false) && control_contains(compare_page_button(w,h,false),x,y))
      turn_field_page(false);
    else if (field_can_page(true) && control_contains(compare_page_button(w,h,true),x,y))
      turn_field_page(true);
    else if (control_contains(copy_button(w),x,y) && copy_available()) {
      if (field.editing) desktop_discard_input();
      field.editing = false;
      tool_log_copy_result(true);
    } else if (scroll_bar_press(detail_bar(w,h),&detail.scroll,x,y,now,&detail.top)) desktop_invalidate();
    return;
  }
  if (detail.open) {
    if (control_contains((struct ControlRect){12,8,36,32},x,y)) { tool_log_hide_result(); return; }
    if (field_available() && control_contains(field_button(w),x,y)) { open_result_field(false); return; }
    if (result_bottom(h) >= result_top()+20) {
      if (base_available() && control_contains(compare_base_button(w,h),x,y)) { toggle_comparison_base(); return; }
      if (comparison_available() && control_contains(compare_open_button(w,h),x,y)) { open_result_field(true); return; }
    }
    if (export_available(true) && control_contains(file_button(w),x,y)) {
      if (search.editing) end_result_find_input();
      tool_log_export_file(true);
      return;
    }
    if (export_available(false) && control_contains(export_button(w),x,y)) {
      if (search.editing) end_result_find_input();
      if (export_saved(false)) files_reveal(detail.export_path);
      else tool_log_export_result(true);
      return;
    }
    if (result_find_available() && control_contains(result_find_button(w),x,y)) {
      if (search.open) close_result_find();
      else tool_log_find();
      return;
    }
    if (search.open) {
      if (tool_log_input_hit(x,y,w)) return;
      if (control_contains(result_find_action(w,SEARCH_CLOSE),x,y)) { close_result_find(); return; }
      for (enum SearchAction action=MATCH_PREVIOUS; action<=MATCH_NEXT; ++action) {
        if (control_contains(result_find_action(w,action),x,y)) {
          advance_match(action==MATCH_PREVIOUS);
          return;
        }
      }
      if (search.editing) end_result_find_input();
    }
    if (control_contains(command_button(w),x,y)) copy_command();
    else if (detail.status == 't' && control_contains(copy_button(w),x,y))
      request_detail(detail.requested);
    else if (copy_available() && control_contains(copy_button(w),x,y)) tool_log_copy_result(true);
    else if (detail_can_page(false) && control_contains(detail_arrow(w,false),x,y)) turn_detail_page(false);
    else if (detail_can_page(true) && control_contains(detail_arrow(w,true),x,y)) turn_detail_page(true);
    else if (h >= result_top()+RESULT_FOOT+20 &&
             scroll_bar_press(detail_bar(w,h),&detail.scroll,x,y,now,&detail.top))
      desktop_invalidate();
    return;
  }
  if (activity_available() && control_contains(activity_button(w),x,y)) { toggle_activity(); return; }
  if (audit_available() && control_contains(audit_button(w),x,y)) {
    tool_log_end_search();
    request_audit();
    return;
  }
  if (watch_available() && control_contains(watch_button(w),x,y)) { copy_watch_command(); return; }
  if (folder_available() && control_contains(catalog_button(w),x,y)) { request_folder(true); return; }
  if (!filter.outputs && control_contains(catalog_button(w),x,y)) { show_catalog(); return; }
  if (filter.protocol == FILTERABLE) {
    if (filter.summary && filter.compact_summary && control_contains(summary_area(w),x,y)) {
      filter.summary_row = (filter.summary_row+1)%3;
      desktop_invalidate();
      return;
    }
    if (summary_available() && control_contains(summary_button(w),x,y)) {
      toggle_summary();
      return;
    }
    if (filter.can_filter_json && control_contains(json_filter_button(w),x,y)) {
      filter.focused = -1;
      toggle_json_filter();
      return;
    }
    if (json_filter.open && control_contains(json_source_button(w),x,y)) {
      toggle_json_source();
      return;
    }
    if (json_filter.open && control_contains(json_apply_button(w),x,y)) {
      apply_json_filter();
      return;
    }
    if (*filter.draft && control_contains(query_clear(w),x,y)) {
      desktop_discard_input();
      filter.draft[0] = 0;
      query_changed(now);
      send_filter();
      return;
    }
    if (tool_log_input_hit(x,y,w)) return;
    end_json_input();
    if (filter.can_search_outputs && control_contains(output_filter_button(w),x,y)) {
      filter.focused = -1;
      toggle_output_filter();
      return;
    }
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
  if (json_filter.invalid) return;
  if (log_view.failed && control_contains(list_retry(),x,y)) {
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
  if (tool_catalog_active()) { tool_catalog_scroll(lines,w,h); return; }
  if (active_tools.open) return;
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
  if (key == KEY_F6) {
    if (down) show_catalog();
    return true;
  }
  if (tool_catalog_active()) return tool_catalog_key(key,down,w,h);
  if (active_tools.open || (!detail.open && key == KEY_F7 && activity_available())) {
    if (down && (key == KEY_ESCAPE || key == KEY_F7)) toggle_activity();
    else if (down && (key == KEY_ENTER || key == KEY_KP_ENTER) && reply_question_can_reveal())
      reply_question_reveal();
    return true;
  }
  if (!down) return true;
  if (detail.open) {
    if (field.open) {
      if (key == KEY_ESCAPE || key == KEY_F8) { close_result_field(); return true; }
      if (key == KEY_TAB) {
        if (field.editing) {
          desktop_commit_input();
          field.editing = false;
          field.source_focus = true;
          desktop_invalidate();
        } else focus_result_field();
        return true;
      }
      if (key == KEY_F5 || key == KEY_ENTER || key == KEY_KP_ENTER) {
        if (field.source_focus && key != KEY_F5) toggle_field_source();
        else request_field();
        return true;
      }
      if (field.editing) return false;
      if (result_has_footer_actions() && (key == KEY_LEFT || key == KEY_RIGHT)) {
        turn_field_page(key == KEY_RIGHT);
        return true;
      }
    } else {
      if (key == KEY_F8 && field_available()) { open_result_field(false); return true; }
      if (key == KEY_F11 && base_available()) { toggle_comparison_base(); return true; }
      if (key == KEY_F12 && comparison_available()) { open_result_field(true); return true; }
    }
    if (search.open && key == KEY_ESCAPE) { close_result_find(); return true; }
    if (search.open && key == KEY_F3) { advance_match(reverse); return true; }
    if (search.editing) {
      if (key != KEY_ENTER && key != KEY_KP_ENTER && key != KEY_TAB) return false;
      end_result_find_input();
      return true;
    }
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
    if (json_filter.open) { apply_json_filter(); return true; }
    end_filter_input();
    filter.due = 0;
    reset_list();
    request(0);
    desktop_invalidate();
    return true;
  }
  if (key == KEY_F11 && summary_available()) {
    toggle_summary();
    return true;
  }
  if (key == KEY_F8 && watch_available()) {
    copy_watch_command();
    return true;
  }
  if (key == KEY_F9 && audit_available() && !filter.editing) {
    request_audit();
    return true;
  }
  if (filter.can_filter_json && (key == KEY_F3 || (json_filter.open && key == KEY_ESCAPE))) {
    toggle_json_filter();
    return true;
  }
  if (json_filter.editing) {
    if (key == KEY_TAB) {
      if ((json_filter.editing == JSON_POINTER) != reverse)
        focus_json_input(reverse ? JSON_POINTER : JSON_VALUE);
      else {
        end_json_input();
        filter.focused = json_focus_start()+(reverse ? JSON_TOGGLE_FOCUS : JSON_SOURCE_FOCUS);
      }
    } else if (key == KEY_ENTER || key == KEY_KP_ENTER) apply_json_filter();
    else return false;
    return true;
  }
  int buttons = json_focus_start() + (filter.can_filter_json ? json_filter.open ? 3 : 1 : 0);
  if (filter.protocol == FILTERABLE && key == KEY_TAB) {
    if (filter.editing) {
      tool_log_end_search();
      filter.focused = reverse ? -1 : 0;
    } else if (filter.focused < 0) {
      if (reverse) filter.focused = buttons-1;
      else tool_log_find();
    } else if (json_filter.open && (reverse ? json_focused(JSON_SOURCE_FOCUS) : json_focused(JSON_TOGGLE_FOCUS))) {
      focus_json_input(reverse ? JSON_VALUE : JSON_POINTER);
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
      if (filter.focused < FILTER_COUNT) select_filter((unsigned)filter.focused);
      else if (filter.question_scope && filter.focused == FILTER_COUNT) toggle_latest();
      else if (json_focused(JSON_TOGGLE_FOCUS)) toggle_json_filter();
      else if (json_focused(JSON_SOURCE_FOCUS)) toggle_json_source();
      else if (json_focused(JSON_APPLY_FOCUS)) apply_json_filter();
      else toggle_output_filter();
      return true;
    }
    filter.focused = -1;
    desktop_invalidate();
    if (key == KEY_ESCAPE) return true;
  }
  if (json_filter.invalid) return true;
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
  if (tool_catalog_active()) return tool_catalog_motion(y,down,w,h);
  if (active_tools.open) return false;
  struct ScrollBarInput *input = detail.open ? &detail.scroll : &log_view.scroll;
  if (!input->dragging) return false;
  struct ScrollBar scroll = detail.open ? detail_bar(w,h) : bar(w,h);
  size_t *top = detail.open ? &detail.top : &log_view.top;
  if (scroll_bar_motion(scroll,input,y,down,hal.millis(),top)) desktop_invalidate();
  return true;
}
void tool_log_hover(int x, int y, int w, int h) {
  if (tool_catalog_active()) { tool_catalog_hover(x,y,w,h); return; }
  if (active_tools.open) return;
  struct ScrollBar scroll = detail.open ? detail_bar(w,h) : bar(w,h);
  struct ScrollBarInput *input = detail.open ? &detail.scroll : &log_view.scroll;
  if (scroll_bar_hover(scroll,input,x,y,hal.millis())) desktop_invalidate();
}
void tool_log_tick(uint64_t now) {
  tool_catalog_tick(now);
  bool question = reply_question_can_reveal();
  if (active_tools.open && (active_tools.count || active_tools.queued || question) && now >= active_tools.next_redraw &&
      window_content_visible(WIN_TOOL_LOG) && !screen_guard_active()) {
    uint64_t elapsed = question ? reply_question_wait_ms(now) :
                       now >= active_tools.started ? now-active_tools.started : 0;
    active_tools.next_redraw = now+1000-elapsed%1000;
    desktop_invalidate();
  }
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
  if (output_folder.state=='w' && now >= output_folder.sent && now-output_folder.sent >= WAIT_MS) {
    output_folder.state = 'e';
    desktop_invalidate();
  }
  if (detail.export_state=='w' && now >= detail.export_sent && now-detail.export_sent >= WAIT_MS) {
    detail.export_state = 'e';
    desktop_invalidate();
  }
  if (field.open && !screen_guard_active()) {
    if (field.status && field.status != 'i' && strcmp(field.draft,field.query)) {
      clear_field_value();
      desktop_invalidate();
    } else if (field.status == 'w' && now >= field.sent && now-field.sent >= WAIT_MS) {
      field.status = 'e';
      desktop_invalidate();
    }
  }
  if (search.open && !screen_guard_active()) {
    result_find_changed(now);
    if (search.due && now >= search.due && !detail.waiting) request_match(false);
    if (search.waiting && now >= search.sent && now-search.sent >= WAIT_MS) {
      search.waiting = false;
      search.status = 'e';
      desktop_invalidate();
    }
  }
  bool list_expired = scroll_bar_tick(&log_view.scroll,now);
  bool detail_expired = scroll_bar_tick(&detail.scroll,now);
  if (list_expired || detail_expired) desktop_invalidate();
}
