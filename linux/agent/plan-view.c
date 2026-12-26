#define _GNU_SOURCE
#include "../ui/controls.h"
#include "../input/clipboard.h"
#include "../ui/collection.h"
#include "../files/files-view.h"
#include "../ui/font.h"
#include "../ui/input-text.h"
#include "plan-view.h"
#include "../../kernel/messages.h"
#include "../ui/control-text.h"
#include "../ui/icons.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../shell/shell-menu.h"
#include "../shell/windows.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
enum { LIST, DETAIL, EDIT, BUDGET, RESULT, READINGS, READING, COMPARE, QUESTION, MODEL_USAGE };
static struct PromptUsage plan_usage;
enum { PLAN_LIST_ROWS = 48, PLAN_LIST_TOP = 61, PLAN_LIST_ROW = 48, PLAN_LIST_FOOT = 38 };
enum { PLAN_QUERY_BYTES = 256, PLAN_FILTER_Y = 58, PLAN_FILTER_HEIGHT = 44 };
enum { PLAN_TOOL_Y = 49, PLAN_STEP_TOP = 146, PLAN_STEP_ROW = 36, PLAN_STEP_FOOT = 58 };
enum { PLAN_RESULT_TOP = 54, PLAN_RESULT_FOOT = 12 };
enum { READINGS_MAX = 8, EVIDENCE_ROW = 36, EVIDENCE_TOP = 54, EVIDENCE_WAIT_MS = 15000 };
enum { EVIDENCE_REFERENCE = 66 };
enum { QUESTION_OPTIONS = 4, QUESTION_TOP = 49, QUESTION_FOOT = 101 };
enum { COMPARE_STEPS = 12, COMPARE_ROWS_PER_STEP = 5, COMPARE_TOP = 88, COMPARE_ROW = 72 };
static struct Row {
  char id[37], state[16], goal[512];
  char retry_at[9], source[37], copied_at[17];
  int done, total;
  bool copy_supported, comparison_available;
} rows[6], current;
static struct {
  struct Row *rows;
  struct ScrollBarInput scroll;
  size_t first, count, total, top, cursor;
  unsigned nonce;
  uint64_t sent;
  bool supported, search_supported, loaded, waiting, dirty, failed;
} plan_list = {.cursor=SIZE_MAX};
static const struct {
  const char *wire;
  unsigned label;
} plan_filters[] = {
  {"all",T_planner_all}, {"running",T_plan_running}, {"done",T_plan_done}, {"paused",T_plan_paused},
  {"active",T_plan_filter_active},
  {"attention",T_plan_filter_attention}, {"finished",T_plan_filter_finished},
  {"failures",T_plan_filter_failures}, {"unresolved",T_plan_filter_unresolved},
  {"repeated",T_plan_filter_repeated}, {"regressed",T_plan_filter_regressed},
  {"recovered",T_plan_filter_recovered}, {"retrying",T_plan_retry_wait},
  {"resumable",T_plan_filter_resumable}, {"limited",T_plan_filter_limited},
  {"question",T_plan_question_waiting}
};
enum { FILTER_COUNT=sizeof plan_filters/sizeof *plan_filters, FILTER_ROWS=(FILTER_COUNT+1)/2 };
static size_t state_counts[4];
static bool counts_known;
static bool list_tabs(void) { return plan_list.search_supported; }

static struct {
  char query[PLAN_QUERY_BYTES+1], draft[DESKTOP_EDIT_BYTES];
  unsigned state, highlighted;
  bool open, editing, too_long, menu;
} plan_filter;
static char titles[12][304], markers[12], goal[2049], result[16385], note[2401];
static int view, page, pages, count, steps, round_num;
static size_t step_top, text_scroll, result_extent;
static int result_width;
static unsigned result_locale;
static struct ScrollBarInput body_scroll;
static int batch_done, batch_total;
static bool activity, activity_reported, editing_feedback;
static int result_step;
static struct {
  char id[37], prompt[385], options[QUESTION_OPTIONS][161], text[DESKTOP_EDIT_BYTES];
  size_t top;
  int count, selected;
  uint64_t sent;
  bool pending, failed;
  struct ScrollBarInput scroll;
} question;
static struct {
  int limit, minimum, maximum;
  unsigned nonce, pending;
  uint64_t sent;
  bool can_run, invalid, failed;
} budget;
static struct {
  char pending[37];
  uint64_t sent;
  bool failed;
} plan_copy;
static struct {
  char id[37], path[PATH_MAX];
  uint64_t sent;
  unsigned nonce;
  bool waiting, failed, preview, handoff;
} report;
struct EvidenceRow {
  char state, command[97], reference[EVIDENCE_REFERENCE];
};
static struct {
  struct EvidenceRow rows[READINGS_MAX];
  char reference[EVIDENCE_REFERENCE];
  char command[97], body[13316];
  size_t output_at, count, top, selected, line, extent, reading, page, pages, requested;
  uint64_t sent;
  unsigned nonce, measured_font;
  int measured_w;
  bool waiting, failed, listed, dirty;
  struct ScrollBarInput scroll;
} evidence;
struct CompareRow {
  bool section;
  const char *label, *source, *current;
};
static struct {
  char *pages[COMPARE_STEPS];
  struct CompareRow rows[COMPARE_STEPS*COMPARE_ROWS_PER_STEP];
  size_t count, sections, top;
  uint64_t sent;
  unsigned nonce;
  bool waiting, failed;
  struct ScrollBarInput scroll;
} comparison;
static void request(const char *cmd, const char *arg) {
  char out[4150];
  snprintf(out, sizeof out, "%s\t%s", cmd, arg);
  send_frame('{', out);
  explicit_bzero(out,sizeof out);
}

static void clear_plan_list(void) {
  unsigned nonce = plan_list.nonce;
  free(plan_list.rows);
  memset(&plan_list,0,sizeof plan_list);
  plan_list.cursor = SIZE_MAX;
  plan_list.nonce = nonce;
}

static struct ListView plan_list_rows(int w,int h) {
  int top = PLAN_LIST_TOP+(list_tabs() ? 43 : 0)+(plan_filter.open ? PLAN_FILTER_HEIGHT : 0);
  int available = h-top-PLAN_LIST_FOOT;
  int height=available>=6*58 ? 58 : PLAN_LIST_ROW;
  if (available > PLAN_LIST_ROWS*height) available = PLAN_LIST_ROWS*height;
  return list_view((struct ControlRect){14,top,w-42,available},height);
}

static bool plan_is_filtered(void) { return *plan_filter.query || plan_filter.state; }

static void reset_plan_results(void) {
  bool supported = plan_list.supported, search = plan_list.search_supported;
  clear_plan_list();
  plan_list.supported = supported;
  plan_list.search_supported = search;
  plan_list.dirty = true;
  desktop_invalidate();
}

static struct ControlRect add_plan_button(int w) {
  int width=w>=700 ? 112 : 40;
  return (struct ControlRect){w-14-width,12,width,36};
}
static struct ControlRect plan_search_button(int w) {
  return (struct ControlRect){add_plan_button(w).x-48,12,40,36};
}
static struct ControlRect plan_search_field(int w) {
  return (struct ControlRect){14,PLAN_FILTER_Y+43,w-224,36};
}
static struct ControlRect plan_state_button(int w) {
  return (struct ControlRect){w-202,PLAN_FILTER_Y+43,136,36};
}
static struct ControlRect plan_apply_button(int w) {
  return (struct ControlRect){w-58,PLAN_FILTER_Y+43,40,36};
}

static bool plan_search_input_hit(int x,int y,int w) {
  return view == LIST && plan_filter.open && control_contains(plan_search_field(w),x,y);
}

bool plan_input_hit(int x,int y,int w,int h) {
  if (view == LIST) return plan_search_input_hit(x,y,w);
  if (view == QUESTION) return plan_question_input_hit(x,y,w,h);
  return plan_editor() && control_contains((struct ControlRect){15,62,w-30,75},x,y);
}

bool plan_find(void) {
  if (view != LIST || !plan_list.search_supported) return false;
  plan_filter.menu = false;
  plan_filter.open = plan_filter.editing = true;
  input_caret_reset();
  desktop_invalidate();
  return true;
}

static void plan_search_close(void) {
  bool filtered = plan_is_filtered();
  if (plan_filter.editing) desktop_discard_input();
  explicit_bzero(&plan_filter,sizeof plan_filter);
  if (filtered) reset_plan_results();
  else desktop_invalidate();
}

static void plan_search_submit(void) {
  size_t length = strlen(plan_filter.draft);
  if (length > PLAN_QUERY_BYTES) {
    plan_filter.too_long = true;
    desktop_invalidate();
    return;
  }
  for (char *p = plan_filter.draft; *p; ++p)
    if ((unsigned char)*p < 32 || (unsigned char)*p == 127) *p = ' ';
  bool changed = strcmp(plan_filter.query,plan_filter.draft) != 0;
  memcpy(plan_filter.query,plan_filter.draft,length+1);
  plan_filter.editing = plan_filter.too_long = false;
  if (changed || plan_list.failed) reset_plan_results();
  else desktop_invalidate();
}

static void plan_choose_state(unsigned index) {
  plan_filter.menu=false;
  if (plan_filter.state!=index) {
    plan_filter.state=index;
    reset_plan_results();
  } else desktop_invalidate();
}

static struct ControlRect state_menu(int w,int h) {
  struct ControlRect button=plan_state_button(w);
  int width=w-28<402 ? w-28 : 402;
  int height=FILTER_ROWS*34+8;
  if (height>h-12) height=h-12;
  int x=button.x+button.w-width, y=button.y+button.h+3;
  if (x<14) x=14;
  if (y+height>h-6) y=h-height-6;
  return (struct ControlRect){x,y,width,height};
}
static struct ControlRect state_item(struct ControlRect menu,int i) {
  int width=(menu.w-8)/2, height=(menu.h-8)/FILTER_ROWS;
  return (struct ControlRect){menu.x+4+(i/FILTER_ROWS)*width,menu.y+4+(i%FILTER_ROWS)*height,width,height};
}

static void plan_select_filter(bool cycle) {
  if (plan_filter.editing) {
    if (desktop_commit_input()) return;
    plan_search_submit();
    if (plan_filter.too_long) return;
  }
  plan_filter.open = true;
  if (cycle) plan_choose_state((plan_filter.state+1)%FILTER_COUNT);
  else {
    plan_filter.menu=true;
    plan_filter.highlighted=plan_filter.state;
    desktop_invalidate();
  }
}

static struct ScrollBar plan_list_bar(int w,int h) {
  struct ListView list = plan_list_rows(w,h);
  return scroll_bar((struct ControlRect){w-25,list.area.y,20,list.area.h},plan_list.total,
                    (size_t)list.rows,plan_list.top);
}

static const struct Row *plan_list_row(size_t index) {
  return index >= plan_list.first && index-plan_list.first < plan_list.count && index < plan_list.total ?
         &plan_list.rows[index-plan_list.first] : NULL;
}

static void plan_list_fetch(int visible) {
  if (!plan_list.supported || plan_list.waiting || plan_list.failed || !visible) return;
  size_t after = plan_list.top+(size_t)visible;
  if (after > plan_list.total) after = plan_list.total;
  bool missing = plan_list.top < after && (!plan_list_row(plan_list.top) || !plan_list_row(after-1));
  if (!plan_list.dirty && plan_list.loaded && !missing) return;
  if (!++plan_list.nonce) ++plan_list.nonce;
  size_t margin = (PLAN_LIST_ROWS-(size_t)visible)/2;
  size_t first = plan_list.top > margin ? plan_list.top-margin : 0;
  char fields[PLAN_QUERY_BYTES+64];
  bool filtered = plan_list.search_supported && plan_is_filtered();
  if (filtered) {
    snprintf(fields,sizeof fields,"%u\t%zu\t%s\t%s",plan_list.nonce,first,
             plan_filters[plan_filter.state].wire,plan_filter.query);
  } else snprintf(fields,sizeof fields,"%u\t%zu",plan_list.nonce,first);
  plan_list.sent = hal.millis();
  plan_list.waiting = true;
  plan_list.dirty = false;
  request(filtered ? "search-range" : "range",fields);
}

static bool plan_list_decode_row(struct Row *row,char *line) {
  const char *id = strsep(&line,"\t");
  const char *state = strsep(&line,"\t");
  const char *done = strsep(&line,"\t");
  const char *total = strsep(&line,"\t");
  const char *retry_at = strsep(&line,"\t");
  const char *copied_at = strsep(&line,"\t");
  char extra;
  if (!line || strlen(id) != 36 || !*state || strlen(state) >= sizeof row->state ||
      sscanf(done,"%2d%c",&row->done,&extra) != 1 || sscanf(total,"%2d%c",&row->total,&extra) != 1 ||
      row->done < 0 || row->done > row->total || row->total > 12 ||
      (*retry_at && strlen(retry_at) != 8) || (*copied_at && strlen(copied_at) != 16) ||
      strlen(line) >= sizeof row->goal || strchr(line,'\t')) return false;
  strcpy(row->id,id);
  strcpy(row->state,state);
  strcpy(row->retry_at,retry_at);
  strcpy(row->copied_at,copied_at);
  strcpy(row->goal,line);
  return true;
}

static void plan_list_receive(const char *text) {
  unsigned nonce;
  size_t first,total;
  int offset = 0;
  if (view != LIST || !plan_list.waiting || sscanf(text,"r\t%10u\t%20zu\t%20zu%n",&nonce,&first,&total,&offset) != 3 ||
      nonce != plan_list.nonce || text[offset] != '\n' || first > total || total > INT_MAX) return;
  size_t size = total-first;
  if (size > PLAN_LIST_ROWS) size = PLAN_LIST_ROWS;
  struct Row *received = size ? calloc(size,sizeof *received) : NULL;
  if (size && !received) return;
  const char *line = text+offset+1;
  for (size_t i=0; i<size; ++i) {
    const char *end = strchr(line,'\n');
    char copy[sizeof(struct Row)+20];
    if (!end || end-line >= (ptrdiff_t)sizeof copy) { free(received); return; }
    size_t bytes = (size_t)(end-line);
    memcpy(copy,line,bytes);
    copy[bytes] = 0;
    if (!plan_list_decode_row(&received[i],copy)) { free(received); return; }
    line = end+1;
  }
  if (*line) { free(received); return; }
  const struct Row *old = plan_list_row(plan_list.cursor);
  if (old) {
    plan_list.cursor = SIZE_MAX;
    for (size_t i=0; i<size; ++i) {
      if (strcmp(old->id,received[i].id)) continue;
      plan_list.cursor = first+i;
      break;
    }
  }
  free(plan_list.rows);
  plan_list.rows = received;
  plan_list.first = first;
  plan_list.count = size;
  plan_list.total = total;
  plan_list.loaded = true;
  plan_list.waiting = false;
  desktop_invalidate();
}

static bool report_selected(void) { return *current.id && !strcmp(report.id,current.id); }
static bool report_saved(void) { return report_selected() && *report.path; }
static bool report_visible(void) { return *current.id && (!report.waiting || report_selected()); }
static bool outline_available(void) { return current.copy_supported && steps > 0; }

static bool plan_editable(void) { return !strcmp(current.state,"ready") || !strcmp(current.state,"paused"); }
static bool budget_editable(void) {
  return budget.limit && budget.minimum <= budget.maximum &&
         (plan_editable() || !strcmp(current.state,"question"));
}
static bool planner_wide(int w,int h) { return w>=700 && h>=350; }
static int planner_split(int w) { return w/3; }

static struct ControlRect budget_button(int w) {
  return control_quick_button(w-58,93);
}

static struct ControlRect plan_copy_button(int w) {
  return control_quick_button(w-58,PLAN_TOOL_Y);
}

static struct ControlRect plan_source_button(int w) {
  int right = outline_available() ? plan_copy_button(w).x-CONTROL_QUICK_GAP : w-18;
  return control_quick_button(right-CONTROL_QUICK_WIDTH,PLAN_TOOL_Y);
}

static struct ControlRect plan_compare_button(int w) {
  int right = *current.source ? plan_source_button(w).x-CONTROL_QUICK_GAP :
              outline_available() ? plan_copy_button(w).x-CONTROL_QUICK_GAP : w-18;
  return control_quick_button(right-CONTROL_QUICK_WIDTH,PLAN_TOOL_Y);
}

static void clear_comparison(void) {
  for (size_t i = 0; i < comparison.sections; ++i) free(comparison.pages[i]);
  comparison.count = comparison.sections = comparison.top = 0;
  comparison.waiting = comparison.failed = false;
  comparison.scroll = (struct ScrollBarInput){0};
}

void plan_view_close(void) {
  clear_plan_list();
  report.preview=false;
  explicit_bzero(&plan_filter,sizeof plan_filter);
  clear_comparison();
  explicit_bzero(&question,sizeof question);
  budget.pending = 0;
  body_scroll = (struct ScrollBarInput){0};
  evidence.waiting = evidence.dirty = evidence.scroll.dragging = false;
  if (view == READINGS || view == READING) view = RESULT;
  if (view == COMPARE || view == BUDGET || view == QUESTION || view == MODEL_USAGE) view = DETAIL;
}

static void request_comparison(void) {
  clear_comparison();
  if (!++comparison.nonce) ++comparison.nonce;
  comparison.sent = hal.millis();
  comparison.waiting = true;
  char data[64];
  snprintf(data,sizeof data,"%s\t%u",current.id,comparison.nonce);
  request("compare",data);
  view = COMPARE;
  desktop_invalidate();
}

static bool receive_comparison(const char *text) {
  if (comparison.sections >= COMPARE_STEPS) return false;
  char *page = strdup(text);
  if (!page) return false;
  char *cursor = page;
  struct CompareRow loaded[COMPARE_ROWS_PER_STEP];
  size_t count = 0;
  while (*cursor && count < COMPARE_ROWS_PER_STEP) {
    char *row = strsep(&cursor,"\n");
    char *type = strsep(&row,"\t"), *label = strsep(&row,"\t"), *source = strsep(&row,"\t");
    if (!cursor || !row || !label || !source || strchr(row,'\t') ||
        strcmp(type,count ? "r" : "h")) {
      free(page);
      return false;
    }
    loaded[count] = (struct CompareRow){count == 0,label,source,row};
    ++count;
  }
  if (!count || *cursor) { free(page); return false; }
  memcpy(comparison.rows+comparison.count,loaded,count*sizeof *loaded);
  comparison.count += count;
  comparison.pages[comparison.sections++] = page;
  return true;
}

static void comparison_frame(const char *text) {
  if (*current.source && !strncmp(text,"a\t",2) && !strcmp(current.id,text+2)) {
    current.comparison_available = true;
    return;
  }
  if (view != COMPARE || !comparison.waiting) return;
  unsigned nonce;
  int used = 0;
  if (sscanf(text,"%u%n",&nonce,&used) != 1 || nonce != comparison.nonce ||
      text[used] != '\t' || !text[used+1] || text[used+2] != '\n') return;
  char status = text[used+1];
  const char *body = text+used+3;
  if (status == 's' && receive_comparison(body)) return;
  comparison.waiting = false;
  comparison.failed = status != 'd' || *body || !comparison.count;
}

static void start_plan_copy(void) {
  if (!outline_available() || *plan_copy.pending) return;
  snprintf(plan_copy.pending,sizeof plan_copy.pending,"%s",current.id);
  plan_copy.sent = hal.millis();
  plan_copy.failed = false;
  request("copy",current.id);
  desktop_invalidate();
}

static void read_origin(struct Row *row,const char *source,size_t len,const char *date) {
  memcpy(row->source,source,len);
  row->source[len] = 0;
  snprintf(row->copied_at,sizeof row->copied_at,"%s",date);
  row->copy_supported = true;
}

static void origin_frame(const char *text) {
  if (!strncmp(text,"e\t",2)) {
    if (*plan_copy.pending && !strcmp(plan_copy.pending,text+2)) {
      plan_copy.pending[0] = 0;
      plan_copy.failed = true;
    }
    return;
  }
  const char *source = strchr(text,'\t');
  if (!source || source-text != 36) return;
  ++source;
  const char *date = strchr(source,'\t');
  if (!date || (date-source != 0 && date-source != 36)) return;
  size_t length = strlen(date+1);
  if (length != 0 && length != 16) return;
  if (!strncmp(current.id,text,36)) read_origin(&current,source,(size_t)(date-source),date+1);
  for (int i = 0; i < count; i++)
    if (!strncmp(rows[i].id,text,36)) read_origin(&rows[i],source,(size_t)(date-source),date+1);
}

static struct ControlRect report_folder_button(int w) {
  return (struct ControlRect){w-88,7,40,36};
}

static struct ControlRect report_button(int w) {
  int right = report_saved() ? report_folder_button(w).x-7 : w-48;
  return (struct ControlRect){right-40,7,40,36};
}

static struct ControlRect handoff_button(int w) {
  int right = report_visible() ? report_button(w).x-7 : w-48;
  return (struct ControlRect){right-40,7,40,36};
}

static struct ControlRect plan_usage_button(int w) {
  int right = report_visible() ? handoff_button(w).x-7 : w-48;
  return (struct ControlRect){right-40,7,40,36};
}

static void start_report_for(const char *id,bool preview,bool handoff) {
  if (!*id || report.waiting) return;
  if (!++report.nonce) ++report.nonce;
  snprintf(report.id,sizeof report.id,"%s",id);
  report.preview=preview;
  report.handoff=handoff;
  report.path[0] = 0;
  report.sent = hal.millis();
  report.waiting = true;
  report.failed = false;
  char data[64];
  snprintf(data,sizeof data,"%u\t%s%s",report.nonce,handoff ? "handoff\t" : "",report.id);
  request("export",data);
  desktop_invalidate();
}

static void open_report_folder(void) {
  char path[PATH_MAX];
  snprintf(path,sizeof path,"%s",report.path);
  char *name = strrchr(path,'/');
  if (name && name > path) {
    *name = 0;
    files_open_directory(path);
  }
}

static void report_frame(const char *text) {
  unsigned nonce;
  int used = 0;
  if (!report.waiting || sscanf(text,"%u%n",&nonce,&used) != 1 || text[used] != '\t' || nonce != report.nonce)
    return;
  text += used+1;
  report.waiting = false;
  report.failed = true;
  if (strncmp(text,"s\t/",3)) return;
  const char *path = text+2;
  size_t length = strlen(path);
  if (length < 5 || length >= sizeof report.path || strpbrk(path,"\r\n\t") || strcmp(path+length-3,".md")) return;
  memcpy(report.path,path,length+1);
  report.failed = false;
  if (report.preview && view==DETAIL && report_selected() && window_focus()==WIN_PLANS)
    files_open_preview(path);
  report.preview=false;
}
static unsigned status(const char *key) {
  if (!strcmp(key, "drafting"))
    return T_plan_drafting;
  if (!strcmp(key, "ready"))
    return T_plan_ready;
  if (!strcmp(key, "running"))
    return T_plan_running;
  if (!strcmp(key, "limited")) return T_plan_filter_limited;
  if (!strcmp(key, "paused"))
    return T_plan_paused;
  if (!strcmp(key, "question"))
    return T_plan_question_waiting;
  if (!strcmp(key, "done"))
    return T_plan_done;
  return T_plan_cancelled;
}
static bool running(const char *key) {
  return !strcmp(key, "running") || !strcmp(key, "drafting");
}
bool plan_active(void) { return activity; }
static void set_activity(bool active) {
  if (activity == active) return;
  activity = active;
  desktop_message_publish(DESKTOP_STATUS_CHANGED,STATUS_PLAN);
}
static void show_plan_list(void) {
  clear_comparison();
  explicit_bzero(&question,sizeof question);
  view = LIST;
  plan_list.waiting = plan_list.failed = plan_list.scroll.dragging = false;
  plan_list.dirty = true;
  budget.pending = 0;
  evidence.waiting = evidence.scroll.dragging = false;
  request("list", "0");
}
void plan_view_open(void) {
  clear_plan_list();
  explicit_bzero(&plan_filter,sizeof plan_filter);
  show_plan_list();
}
static void select_plan(const char *id) {
  if (plan_filter.editing) desktop_discard_input();
  plan_filter.editing = false;
  request("select",id);
  view = DETAIL;
  plan_list.waiting = plan_list.scroll.dragging = false;
  clear_comparison();
  step_top = 0;
  steps = round_num = batch_done = batch_total = 0;
  body_scroll = (struct ScrollBarInput){0};
  current = (struct Row){0};
  plan_usage = (struct PromptUsage){0};
  explicit_bzero(&question,sizeof question);
  budget.limit = budget.pending = 0;
  note[0] = 0;
  plan_copy.pending[0] = 0;
  plan_copy.failed = false;
}
bool plan_question_open(void) { return view == QUESTION; }
char *plan_editor(void) {
  if (view == LIST && plan_filter.editing) return plan_filter.draft;
  if (view == QUESTION) return question.pending ? NULL : question.text;
  return view == EDIT || (view == BUDGET && !budget.pending) ? goal : NULL;
}
static bool question_has_answer(void) {
  return question.text[strspn(question.text," \r\n\t")] ||
         (question.selected >= 0 && question.selected < question.count);
}
static void send_answer(void) {
  if (question.pending || !*question.id || !question_has_answer()) return;
  char fields[sizeof question.text+96];
  if (question.text[strspn(question.text," \r\n\t")]) {
    for (char *p = question.text; *p; ++p)
      if (*p == '\r' || *p == '\n' || *p == '\t') *p = ' ';
    snprintf(fields,sizeof fields,"%s\t%s\ttext\t%s",current.id,question.id,question.text);
  } else
    snprintf(fields,sizeof fields,"%s\t%s\tchoice\t%d",current.id,question.id,question.selected);
  question.pending = true;
  question.failed = false;
  question.sent = hal.millis();
  request("answer",fields);
  explicit_bzero(fields,sizeof fields);
  desktop_invalidate();
}
void plan_submit(void) {
  if (view == LIST && plan_filter.editing) { plan_search_submit(); return; }
  if (view == QUESTION) { send_answer(); return; }
  if (view == BUDGET && !budget.pending) {
    unsigned long limit = strtoul(goal,NULL,10);
    budget.invalid = !*goal || strspn(goal,"0123456789") != strlen(goal) ||
                     limit < (unsigned)budget.minimum || limit > (unsigned)budget.maximum;
    budget.failed = !budget.invalid && !budget_editable();
    if (!budget.invalid && budget_editable()) {
      if (!++budget.nonce) ++budget.nonce;
      char fields[72];
      snprintf(fields,sizeof fields,"%s\t%u\t%lu",current.id,budget.nonce,limit);
      budget.pending = budget.nonce;
      budget.sent = hal.millis();
      request("budget",fields);
    }
    desktop_invalidate();
    return;
  }
  if (view == EDIT && goal[0]) {
    if (editing_feedback) {
      char a[2100];
      snprintf(a, sizeof a, "%s\t%s", current.id, goal);
      request("feedback", a);
      view = DETAIL;
    } else
      request("create", goal);
    goal[0] = 0;
  }
}

static void budget_frame(const char *text) {
  bool output=!strncmp(text,"output-v1\t",10);
  if (output || !strncmp(text,"usage-v1\t",9)) {
    const char *id = text+(output ? 10 : 9), *end = strchr(id,'\t');
    if (!*current.id || !end || (size_t)(end-id) != strlen(current.id) ||
        strncmp(id,current.id,(size_t)(end-id))) return;
    if (output) linux_prompt_output_read(end+1,&plan_usage);
    else if (!strcmp(end+1,"-")) plan_usage = (struct PromptUsage){0};
    else linux_prompt_usage_read(end+1,&plan_usage);
    return;
  }
  char id[sizeof current.id];
  int used = 0;
  if ((text[0] == 's' || text[0] == 'e') && text[1] == '\t') {
    unsigned nonce;
    if (sscanf(text+2,"%36[^\t]\t%u%n",id,&nonce,&used) == 2 && !text[2+used] &&
        nonce && nonce == budget.pending && !strcmp(id,current.id) && view == BUDGET) {
      budget.pending = 0;
      budget.failed = text[0] == 'e';
      if (!budget.failed) view = DETAIL;
    }
    return;
  }
  int limit, minimum, maximum, run;
  if (sscanf(text,"%36[^\t]\t%d\t%d\t%d\t%d%n",id,&limit,&minimum,&maximum,&run,&used) == 5 &&
      !text[used] && !strcmp(id,current.id) && limit > 0 && limit <= maximum && minimum > 0 &&
      maximum <= UCHAR_MAX && (run == 0 || run == 1)) {
    budget.limit = limit;
    budget.minimum = minimum;
    budget.maximum = maximum;
    budget.can_run = run != 0;
  }
}
static void question_frame(const char *text) {
  char id[37], key[37];
  int offset = 0;
  if (sscanf(text+2,"%36[^\t]\t%36[^\n]%n",id,key,&offset) != 2 ||
      strlen(id) != 36 || strlen(key) != 36 || strcmp(id,current.id) || strcmp(current.state,"question")) return;
  const char *body = text+2+offset;
  if (!strncmp(text,"e\t",2) && !*body && !strcmp(key,question.id) && question.pending) {
    question.pending = false;
    question.failed = true;
    return;
  }
  if (strncmp(text,"q\t",2) || *body != '\n' || !strcmp(key,question.id)) return;
  ++body;
  char fields[sizeof question.prompt+QUESTION_OPTIONS*sizeof question.options[0]];
  size_t length = strlen(body);
  if (length >= sizeof fields) return;
  memcpy(fields,body,length+1);
  char *cursor = fields, *prompt = strsep(&cursor,"\n"), *opts[QUESTION_OPTIONS];
  if (!*prompt || strlen(prompt) >= sizeof question.prompt || strpbrk(prompt,"\r\t")) return;
  int count = 0;
  while (cursor && count < QUESTION_OPTIONS) {
    char *option = strsep(&cursor,"\n");
    if (!*option || strlen(option) >= sizeof question.options[0] || strpbrk(option,"\r\t")) return;
    opts[count++] = option;
  }
  if (cursor) return;
  explicit_bzero(&question,sizeof question);
  strcpy(question.id,key);
  strcpy(question.prompt,prompt);
  for (int i = 0; i < count; ++i) strcpy(question.options[i],opts[i]);
  question.count = count;
  question.selected = -1;
}

void plan_view_frame(char type, const char *s) {
  if (type == '{') {
    clear_comparison();
    view = DETAIL;
    budget.pending = 0;
    evidence.waiting = evidence.dirty = evidence.scroll.dragging = false;
    step_top = 0;
    body_scroll = (struct ScrollBarInput){0};
    plan_list.waiting = plan_list.scroll.dragging = false;
    plan_filter.editing = false;
    window_open(WIN_PLANS);
  } else if (type == '[') {
    if (!strncmp(s,"r\t",2)) { plan_list_receive(s); return; }
    if (!strncmp(s,"f\t",2)) {
      unsigned nonce;
      char extra;
      if (view == LIST && plan_list.waiting && sscanf(s+2,"%10u%c",&nonce,&extra) == 1 &&
          nonce == plan_list.nonce) {
        plan_list.waiting = false;
        plan_list.failed = true;
        desktop_invalidate();
      }
      return;
    }
    int active = 0, search = 0;
    size_t total = 0;
    int fields = sscanf(s,"%d\t%d\t%d\t%zu\t%d\t%zu\t%zu\t%zu",&page,&pages,&active,&total,&search,
                        &state_counts[1],&state_counts[2],&state_counts[3]);
    state_counts[0]=total;
    counts_known=fields==8;
    activity_reported = fields >= 3;
    if (fields >= 4 && total <= INT_MAX) {
      plan_list.supported = true;
      plan_list.search_supported = fields >= 5 && search == 1;
      if (!plan_list.search_supported && plan_filter.open) plan_search_close();
      if (!plan_is_filtered()) plan_list.total = total;
      plan_list.dirty = true;
    } else if (fields >= 2 && plan_list.supported) {
      if (plan_filter.open) plan_search_close();
      clear_plan_list();
    }
    count = 0;
    set_activity(active != 0);
  } else if (type == ']' && count < 6) {
    struct Row *r = &rows[count];
    *r = (struct Row){0};
    int used = 0;
    if (sscanf(s, "%36[^\t]\t%15[^\t]\t%d\t%d\t%n", r->id, r->state, &r->done,
               &r->total, &used) == 4 &&
        used) {
      snprintf(r->goal, sizeof r->goal, "%s", s + used);
      r->retry_at[0] = 0;
      if (!activity_reported && running(r->state)) set_activity(true);
      count++;
    }
  } else if (type == '=') {
    char id[sizeof current.id];
    int used = 0;
    if (sscanf(s, "%36[^\t]\t%15[^\t]\t%d\t%d\t%n", id, current.state,
               &current.done, &round_num, &used) == 4 &&
        used) {
      bool changing = strcmp(current.id,id) != 0;
      strcpy(current.id,id);
      if (changing) {
        plan_usage = (struct PromptUsage){0};
        budget.pending = 0;
        step_top = 0;
        body_scroll = (struct ScrollBarInput){0};
        if (view == COMPARE) clear_comparison();
        if (view == READINGS || view == READING)
          evidence.waiting = evidence.dirty = evidence.scroll.dragging = false;
        if (view == COMPARE || view == BUDGET || view == READINGS || view == READING || view == RESULT || view == MODEL_USAGE)
          view = DETAIL;
      } else if (view == READINGS || view == READING) {
        evidence.dirty = true;
      }
      if (changing || strcmp(current.state,"question")) {
        explicit_bzero(&question,sizeof question);
        if (view == QUESTION) view = DETAIL;
      }
      if (*plan_copy.pending && strcmp(current.id,plan_copy.pending)) {
        plan_copy.pending[0] = 0;
        plan_copy.failed = false;
      }
      snprintf(current.goal, sizeof current.goal, "%s", s + used);
      current.retry_at[0] = 0;
      current.copy_supported = false;
      current.comparison_available = false;
      current.source[0] = current.copied_at[0] = 0;
      steps = 0;
      note[0] = 0;
      batch_done = batch_total = 0;
      budget.limit = 0;
    }
  } else if (type == PLAN_COMPARE_FRAME) {
    comparison_frame(s);
  } else if (type == PLAN_ORIGIN_FRAME) {
    origin_frame(s);
  } else if (type == PLAN_REPORT_FRAME) {
    report_frame(s);
  } else if (type == PLAN_BUDGET_FRAME) {
    budget_frame(s);
  } else if (type == PLAN_QUESTION_FRAME) {
    if (s[0] && s[1] == '\t') question_frame(s);
  } else if (type == PLAN_BATCH_PROGRESS_FRAME) {
    char id[sizeof current.id];
    int done, total, used = 0;
    if (sscanf(s,"%36[^\t]\t%d\t%d%n",id,&done,&total,&used) == 3 && !s[used] &&
        !strcmp(id,current.id) && (!strcmp(current.state,"running") || !strcmp(current.state,"paused")) &&
        total >= 2 && total <= 4 && done >= 0 && done <= total) {
      batch_done = done;
      batch_total = total;
      if ((view == READINGS || view == READING) && result_step == current.done)
        evidence.dirty = true;
    }
  } else if (type == PLAN_RETRY_FRAME) {
    const char *when = strchr(s,'\t');
    if (!when || when-s != 36 || strlen(when+1) != 8) return;
    for (int i = 0; i < count; ++i)
      if (!strncmp(rows[i].id,s,36)) memcpy(rows[i].retry_at,when+1,9);
    if (!strncmp(current.id,s,36)) memcpy(current.retry_at,when+1,9);
  } else if (type == '+' && steps < 12 && s[0] && s[1] == '\t') {
    markers[steps] = s[0];
    snprintf(titles[steps++], sizeof titles[0], "%s", s + 2);
  } else if (type == '~')
    snprintf(note, sizeof note, "%s", s);
  else if (type == '%') {
    view = RESULT;
    evidence.waiting = evidence.dirty = evidence.scroll.dragging = false;
    text_scroll = 0;
    result_width = 0;
    body_scroll = (struct ScrollBarInput){0};
    snprintf(result, sizeof result, "%s", s);
  }
}

static void request_evidence(size_t reading, size_t page) {
  if (!++evidence.nonce) ++evidence.nonce;
  evidence.reading = reading;
  evidence.requested = page;
  evidence.sent = hal.millis();
  evidence.waiting = true;
  evidence.failed = false;
  evidence.scroll.dragging = false;
  if (!reading) evidence.dirty = false;
  char request[160];
  snprintf(request,sizeof request,"%u\t%s\t%d\t%s\t%zu",evidence.nonce,current.id,result_step,
           reading ? evidence.reference : "list",page);
  send_frame(PLAN_EVIDENCE_FRAME,request);
  desktop_invalidate();
}

static bool receive_evidence_list(const char *text,bool live) {
  struct EvidenceRow rows[READINGS_MAX] = {0};
  size_t count = 0;
  while (*text) {
    struct EvidenceRow *row = &rows[count];
    const char *end = strchr(text,'\n');
    if (!end || end-text < 3 || text[1] != '\t' || !strchr("rvfup",*text)) return false;
    row->state = *text;
    const char *command = text+2;
    if (live) {
      const char *tab = memchr(command,'\t',(size_t)(end-command));
      if (!tab) return false;
      size_t size = (size_t)(tab-command);
      bool valid = row->state == 'p' ? size == 1 && *command == '-' :
        (size == 1 && *command >= '1' && *command <= '8') ||
        (size == EVIDENCE_REFERENCE-1 && *command == 'r' &&
         strspn(command+1,"0123456789abcdef") == EVIDENCE_REFERENCE-2);
      if (!valid) return false;
      memcpy(row->reference,command,size);
      command = tab+1;
    } else {
      if (row->state == 'p') return false;
      snprintf(row->reference,sizeof row->reference,"%zu",count+1);
    }
    size_t size = (size_t)(end-command);
    if (!size || size >= sizeof row->command || memchr(command,'\t',size)) return false;
    memcpy(row->command,command,size);
    text = end+1;
    if (++count == READINGS_MAX && *text) return false;
  }
  if (evidence.selected < evidence.count && evidence.rows[evidence.selected].state != 'p') {
    for (size_t index = 0; index < count; ++index)
      if (!strcmp(rows[index].reference,evidence.rows[evidence.selected].reference)) {
        evidence.selected = index;
        break;
      }
  }
  if (evidence.selected >= count) evidence.selected = count ? count-1 : 0;
  memcpy(evidence.rows,rows,sizeof rows);
  evidence.count = count;
  evidence.listed = true;
  return true;
}

void plan_evidence_frame(const char *text) {
  if (!evidence.waiting || (view != READINGS && view != READING)) return;
  char kind;
  unsigned nonce;
  int used = 0;
  if (sscanf(text,"%u\t%c%n",&nonce,&kind,&used) != 2 || nonce != evidence.nonce) return;
  text += used;
  if ((kind == 'L' || kind == 'l') && view == READINGS && *text == '\n') {
    if (!receive_evidence_list(text+1,kind == 'L')) return;
  } else if (kind == 'p' && view == READING) {
    size_t page, pages;
    used = 0;
    if (sscanf(text,"\t%zu\t%zu%n",&page,&pages,&used) != 2 || text[used] != '\n' ||
        page != evidence.requested || page >= pages) return;
    text += used+1;
    const char *command_end = strchr(text,'\n');
    const char *args_end = command_end ? strchr(command_end+1,'\n') : NULL;
    if (!args_end || command_end-text >= (int)sizeof evidence.command) return;
    int args_bytes = (int)(args_end-command_end-1);
    int bytes = snprintf(evidence.body,sizeof evidence.body,"%.*s%s%s",args_bytes,command_end+1,
                         args_bytes ? "\n\n" : "",args_end+1);
    if (bytes < 0 || (size_t)bytes >= sizeof evidence.body) return;
    snprintf(evidence.command,sizeof evidence.command,"%.*s",(int)(command_end-text),text);
    evidence.output_at = args_bytes ? (size_t)args_bytes+2 : 0;
    evidence.page = page;
    evidence.pages = pages;
    evidence.line = 0;
    evidence.measured_w = 0;
  } else if (kind == 'e' && *text == '\n') {
    evidence.failed = true;
  } else return;
  evidence.waiting = false;
  desktop_invalidate();
}

static bool evidence_loading(void) {
  return evidence.waiting && (view != READINGS || !evidence.listed);
}

static struct ListView plan_step_rows(int w,int h) {
  if (planner_wide(w,h)) {
    int x=planner_split(w)+22;
    return list_view((struct ControlRect){x,153,w-x-29,h-153-63},54);
  }
  return list_view((struct ControlRect){14,PLAN_STEP_TOP,w-45,h-PLAN_STEP_TOP-PLAN_STEP_FOOT},PLAN_STEP_ROW);
}

static struct ScrollBar plan_body_bar(int w,int h) {
  if (view == DETAIL) {
    struct ListView list = plan_step_rows(w,h);
    return scroll_bar((struct ControlRect){w-25,list.area.y,20,list.area.h},(size_t)steps,
                      (size_t)list.rows,step_top);
  }
  unsigned locale = desktop_locale();
  if (result_width != w || result_locale != locale) {
    result_width = w;
    result_locale = locale;
    result_extent = (size_t)wrap(18,0,w-32,result,1,0,INK);
  }
  int visible = h-PLAN_RESULT_TOP-PLAN_RESULT_FOOT;
  if (visible < 1) visible = 1;
  return scroll_bar((struct ControlRect){w-25,PLAN_RESULT_TOP,20,visible},result_extent,
                    (size_t)visible,text_scroll);
}

static size_t *plan_body_top(void) {
  return view == DETAIL ? &step_top : &text_scroll;
}

static void scroll_plan_body(struct ScrollBar bar,size_t first) {
  if (!bar.last) return;
  *plan_body_top() = first;
  scroll_bar_show(&body_scroll,hal.millis());
  desktop_invalidate();
}

static struct ListView evidence_rows(int w,int h) {
  return list_view((struct ControlRect){12,EVIDENCE_TOP,w-43,h-EVIDENCE_TOP-12},EVIDENCE_ROW);
}
static int reading_height(int h) { return h > EVIDENCE_TOP+51 ? h-EVIDENCE_TOP-51 : 1; }
static struct ScrollBar evidence_bar(int w,int h) {
  if (view == READINGS) {
    struct ListView list = evidence_rows(w,h);
    return scroll_bar((struct ControlRect){w-30,EVIDENCE_TOP,20,list.area.h},
                      evidence.count,(size_t)list.rows,evidence.top);
  }
  unsigned font = linux_font_percent();
  if (evidence.measured_w != w || evidence.measured_font != font) {
    evidence.measured_w = w;
    evidence.measured_font = font;
    int height = wrap(22,0,w-39,evidence.body,1,0,INK);
    evidence.extent = height > 0 ? (size_t)height : 0;
  }
  return scroll_bar((struct ControlRect){w-30,EVIDENCE_TOP,20,reading_height(h)},
                    evidence.extent,(size_t)reading_height(h),evidence.line);
}
static struct ControlRect reading_arrow(int w,int h,bool forward) {
  return (struct ControlRect){w-(forward ? 54 : 154),h-44,40,34};
}
static struct ControlRect reading_copy(int h) {
  return (struct ControlRect){17,h-44,40,34};
}
static struct ControlRect reading_copy_reference(int h) {
  return (struct ControlRect){65,h-44,40,34};
}
static const struct ControlRect reading_retry = {19,105,40,36};

static struct ListView comparison_rows(int w,int h) {
  return list_view((struct ControlRect){12,COMPARE_TOP,w-42,h-COMPARE_TOP-10},COMPARE_ROW);
}

static struct ScrollBar comparison_bar(int w,int h) {
  struct ListView list = comparison_rows(w,h);
  return scroll_bar((struct ControlRect){w-30,COMPARE_TOP,18,list.area.h},
                   comparison.count,(size_t)list.rows,comparison.top);
}

static struct ControlRect compare_refresh(int w) {
  return (struct ControlRect){w-88,7,40,36};
}

static void draw_comparison(int w,int h) {
  struct ControlRect refresh = compare_refresh(w);
  if (comparison.waiting) linux_activity(refresh.x+11,refresh.y+10,ACCENT);
  else control_icon_action(refresh,IC_RELOAD,T_hardware_refresh,false);
  row_label(51,7,refresh.x-57,36,tr(T_plan_compare),INK,1,false);
  struct ListView list = comparison_rows(w,h);
  int split = list.area.x+list.area.w/2;
  row_label(list.area.x+10,50,list.area.w/2-16,30,tr(T_plan_source),DIM,1,false);
  row_label(split+12,50,list.area.w/2-20,30,tr(T_plan_compare_current),ACCENT,1,false);
  struct ScrollBar bar = comparison_bar(w,h);
  if (comparison.top > bar.last) comparison.top = bar.last;
  if (comparison.failed || (comparison.waiting && !comparison.count)) {
    label(22,COMPARE_TOP+8,tr(comparison.failed ? T_plan_compare_failed : T_plan_compare_loading),
          DIM,1,w-20);
    if (comparison.failed) return;
  }
  for (int visible = 0; visible < list.rows && comparison.top+(size_t)visible < comparison.count; ++visible) {
    size_t index = comparison.top+(size_t)visible;
    struct ControlRect r = list_view_row(list,visible);
    const struct CompareRow *row = &comparison.rows[index];
    list_view_row_draw(r,row->section,index%2!=0);
    row_label(r.x+10,r.y+3,r.w-20,24,row->label,row->section ? INK : DIM,1,false);
    rect(split,r.y+30,1,r.h-37,LINE);
    wrap(r.x+10,r.y+30,split-8,row->source,r.y+30,r.y+r.h-4,INK);
    wrap(split+12,r.y+30,r.x+r.w-10,row->current,r.y+30,r.y+r.h-4,INK);
  }
  scroll_bar_draw(bar,&comparison.scroll);
}

static void compare_back(void) {
  clear_comparison();
  view = DETAIL;
  desktop_invalidate();
}

static void comparison_scroll(int lines,int w,int h) {
  struct ScrollBar bar = comparison_bar(w,h);
  comparison.top = scroll_step(comparison.top,bar.last,lines);
  if (bar.last) scroll_bar_show(&comparison.scroll,hal.millis());
  desktop_invalidate();
}

static void draw_evidence(int w,int h) {
  const char *title = view == READING && *evidence.command ? evidence.command : tr(T_plan_evidence);
  bool collecting = view == READINGS && evidence.waiting && evidence.listed;
  if (view == READINGS && running(current.state))
    for (size_t i = 0; i < evidence.count; ++i) collecting |= evidence.rows[i].state == 'p';
  row_label(51,5,w-(collecting ? 94 : 67),42,title,INK,1,false);
  if (collecting) linux_activity(w-36,16,ACCENT);
  control_card(9,48,w-18,h-53);
  if (evidence_loading() || evidence.failed) {
    if (evidence_loading()) linux_activity(20,64,ACCENT);
    else control_icon_action(reading_retry,IC_RELOAD,T_hardware_refresh,false);
    label(evidence_loading() ? 45 : 20,65,tr(evidence_loading() ? T_plan_evidence_loading : T_plan_evidence_error),DIM,1,w-22);
    return;
  }
  struct ScrollBar bar = evidence_bar(w,h);
  if (view == READINGS) {
    if (evidence.top > bar.last) evidence.top = bar.last;
    struct ListView list = evidence_rows(w,h);
    if (!evidence.count) label(20,66,tr(T_plan_evidence_empty),DIM,1,w-22);
    for (int row = 0; row < list.rows && evidence.top+(size_t)row < evidence.count; ++row) {
      size_t index = evidence.top+(size_t)row;
      struct ControlRect r = list_view_row(list,row);
      list_view_row_draw(r,index == evidence.selected,index%2 != 0);
      char state = evidence.rows[index].state;
      bool pending = state == 'p';
      linux_icon(pending ? IC_TIME : state == 'f' || state == 'u' ? IC_INFO : IC_CHECK,
                 20,r.y+8,19,pending ? DIM : state == 'f' ? DANGER_INK : ACCENT,0);
      row_label(48,r.y,r.w-231,r.h,evidence.rows[index].command,pending ? DIM : INK,1,false);
      unsigned status = pending ? T_plan_reading_pending : state == 'v' ? T_plan_evidence_used :
                        state == 'f' ? T_tool_log_failed : state == 'u' ? T_tool_log_unknown : T_tool_log_returned;
      row_label(w-197,r.y,135,r.h,tr(status),state == 'v' ? ACCENT : DIM,1,false);
      if (!pending) linux_icon(IC_FORWARD,w-59,r.y+9,17,ACCENT,0);
    }
  } else {
    if (evidence.line > bar.last) evidence.line = bar.last;
    wrap(22,EVIDENCE_TOP-(int)evidence.line,w-39,evidence.body,EVIDENCE_TOP,h-49,INK);
    rect(20,h-49,w-40,1,LINE);
    control_icon_action(reading_copy(h),IC_COPY,T_plan_copy_evidence_page,false);
    control_icon_action(reading_copy_reference(h),IC_LINK,T_plan_copy_evidence_reference,false);
    if (evidence.pages > 1) {
      char page[48];
      snprintf(page,sizeof page,"%zu / %zu",evidence.page+1,evidence.pages);
      row_label(w-113,h-44,57,34,page,DIM,1,true);
      if (evidence.page > 0) control_icon_action(reading_arrow(w,h,false),IC_BACK,T_previous,false);
      if (evidence.page+1 < evidence.pages) control_icon_action(reading_arrow(w,h,true),IC_FORWARD,T_next,false);
    }
  }
  scroll_bar_draw(bar,&evidence.scroll);
}

static void evidence_back(void) {
  evidence.waiting = evidence.failed = evidence.scroll.dragging = false;
  view = view == READING ? READINGS : RESULT;
  if (view == RESULT) evidence.dirty = false;
  desktop_invalidate();
}

static void reading_page(bool forward) {
  if (view != READING || evidence.waiting || evidence.failed) return;
  if (forward && evidence.page+1 < evidence.pages) request_evidence(evidence.reading,evidence.page+1);
  if (!forward && evidence.page) request_evidence(evidence.reading,evidence.page-1);
}

static void select_reading(size_t index) {
  evidence.selected = index;
  if (evidence.rows[index].state == 'p') { desktop_invalidate(); return; }
  if (evidence.waiting) evidence.dirty = true;
  view = READING;
  evidence.command[0] = 0;
  strcpy(evidence.reference,evidence.rows[index].reference);
  request_evidence(index+1,0);
}

static void evidence_tap(int x,int y,int w,int h) {
  if (evidence_loading()) return;
  if (evidence.failed) {
    if (control_contains(reading_retry,x,y)) request_evidence(evidence.reading,evidence.requested);
    return;
  }
  size_t *top = view == READINGS ? &evidence.top : &evidence.line;
  if (scroll_bar_press(evidence_bar(w,h),&evidence.scroll,x,y,hal.millis(),top)) {
    desktop_invalidate();
  } else if (view == READINGS) {
    int hit = list_view_hit(evidence_rows(w,h),x,y);
    if (hit < 0 || evidence.top+(size_t)hit >= evidence.count) return;
    select_reading(evidence.top+(size_t)hit);
  } else if (control_contains(reading_copy(h),x,y)) {
    clipboard_copy(evidence.body+evidence.output_at);
  } else if (control_contains(reading_copy_reference(h),x,y)) {
    char reference[128];
    snprintf(reference,sizeof reference,"%s:%d:%s",current.id,result_step+1,evidence.reference);
    clipboard_copy(reference);
  } else if (control_contains(reading_arrow(w,h,false),x,y)) reading_page(false);
  else if (control_contains(reading_arrow(w,h,true),x,y)) reading_page(true);
}

static int question_prompt_height(int w) { return wrap(18,0,w-44,question.prompt,1,0,INK)+13; }
static int question_option_height(int w,int row) {
  int height = wrap(54,0,w-51,question.options[row],1,0,INK)+19;
  return height > 39 ? height : 39;
}
static struct ScrollBar question_bar(int w,int h) {
  int extent = question_prompt_height(w);
  for (int row = 0; row < question.count; ++row) extent += question_option_height(w,row);
  int height = h-QUESTION_TOP-QUESTION_FOOT;
  return scroll_bar((struct ControlRect){w-31,QUESTION_TOP,20,height},(size_t)extent,
                    height > 0 ? (size_t)height : 0,question.top);
}
static struct ControlRect answer_field(int w,int h) {
  return (struct ControlRect){17,h-91,w-34,36};
}
bool plan_question_input_hit(int x,int y,int w,int h) {
  return !question.pending && control_contains(answer_field(w,h),x,y);
}
static struct ControlRect answer_button(int w,int h) {
  int width = text_width(tr(T_plan_question_submit))+48;
  return (struct ControlRect){w-17-width,h-46,width,36};
}
static void question_back(void) {
  desktop_discard_input();
  question.scroll.dragging = false;
  view = DETAIL;
  desktop_invalidate();
}
static void question_select(int option) {
  if (question.pending || option < 0 || option >= question.count) return;
  desktop_discard_input();
  explicit_bzero(question.text,sizeof question.text);
  question.selected = option;
  desktop_invalidate();
}
static void question_scroll(int lines,int w,int h) {
  struct ScrollBar bar = question_bar(w,h);
  question.top = scroll_step(question.top,bar.last,lines);
  scroll_bar_show(&question.scroll,hal.millis());
  desktop_invalidate();
}
static void question_view_draw(int w,int h) {
  control_detail_title(13,w-44,tr(T_plan_question_answer), T_back);
  if (question.pending) linux_activity(w-33,17,ACCENT);
  int end = h-QUESTION_FOOT;
  if (end <= QUESTION_TOP) return;
  struct ScrollBar bar = question_bar(w,h);
  if (question.top > bar.last) question.top = bar.last;
  int y = QUESTION_TOP-(int)question.top;
  wrap(18,y,w-44,question.prompt,QUESTION_TOP,end,INK);
  y += question_prompt_height(w);
  bool using_text = question.text[strspn(question.text," \r\n\t")] != 0;
  for (int row = 0; row < question.count && y < end; ++row) {
    int height = question_option_height(w,row);
    int top = y > QUESTION_TOP ? y : QUESTION_TOP;
    int bottom = y+height < end ? y+height : end;
    bool selected = !using_text && row == question.selected;
    if (bottom-top > 2) {
      rounded(17,top+1,w-57,bottom-top-3,7,selected ? TINT : ROW_SURFACE);
      int cy = y+(height-18)/2;
      if (cy >= QUESTION_TOP && cy+18 <= end)
        linux_icon(selected ? IC_CHECK : IC_FORWARD,27,cy,18,selected ? ACCENT : DIM,0);
      wrap(54,y+9,w-51,question.options[row],QUESTION_TOP,end,INK);
    }
    y += height;
  }
  scroll_bar_draw(bar,&question.scroll);
  struct ControlRect field = answer_field(w,h);
  bool focus = !question.pending && window_focus() == WIN_PLANS;
  control_field(field.x,field.y,field.w,field.h,focus);
  input_draw_line(field.x+8,field.y+10,field.x+field.w-9,question.text,tr(T_plan_question_custom),focus);
  struct ControlRect button = answer_button(w,h);
  if (!question.pending && question_has_answer())
    control_action(button.x,button.y,button.w,IC_CHECK,tr(T_plan_question_submit),true);
  if (question.failed)
    row_label(17,button.y,button.x-25,button.h,tr(T_plan_question_save_failed),DIM,1,false);
}
static void question_tap(int x,int y,int w,int h) {
  if (question.pending) return;
  if (control_contains(answer_button(w,h),x,y)) {
    if (!desktop_commit_input()) send_answer();
    return;
  }
  if (scroll_bar_press(question_bar(w,h),&question.scroll,x,y,hal.millis(),&question.top)) {
    desktop_invalidate();
    return;
  }
  if (x < 17 || x >= w-40 || y < QUESTION_TOP || y >= h-QUESTION_FOOT) return;
  int first = QUESTION_TOP-(int)question.top+question_prompt_height(w);
  for (int row = 0; row < question.count; ++row) {
    int next = first+question_option_height(w,row);
    if (y >= first && y < next) { question_select(row); return; }
    first = next;
  }
}

void plan_evidence_scroll(int lines,int w,int h) {
  if (view == LIST && plan_list.supported) {
    if (plan_filter.menu) return;
    struct ScrollBar bar = plan_list_bar(w,h);
    plan_list.top = scroll_step(plan_list.top,bar.last,lines);
    if (bar.last) scroll_bar_show(&plan_list.scroll,hal.millis());
    desktop_invalidate();
    return;
  }
  if (view == DETAIL || view == RESULT) {
    struct ScrollBar bar = plan_body_bar(w,h);
    scroll_plan_body(bar,scroll_step(*plan_body_top(),bar.last,view == RESULT ? lines*23 : lines));
    return;
  }
  if (view == QUESTION) { question_scroll(lines*23,w,h); return; }
  if (view == COMPARE) { comparison_scroll(lines,w,h); return; }
  if ((view != READINGS && view != READING) || evidence_loading() || evidence.failed) return;
  size_t *top = view == READINGS ? &evidence.top : &evidence.line;
  *top = scroll_step(*top,evidence_bar(w,h).last,view == READINGS ? lines : lines*19);
  scroll_bar_show(&evidence.scroll,hal.millis());
  desktop_invalidate();
}
void plan_evidence_hover(int x,int y,int w,int h) {
  if (view == DETAIL || view == RESULT) {
    if (scroll_bar_hover(plan_body_bar(w,h),&body_scroll,x,y,hal.millis())) desktop_invalidate();
    return;
  }
  if (view == LIST && plan_list.supported) {
    if (scroll_bar_hover(plan_list_bar(w,h),&plan_list.scroll,x,y,hal.millis())) desktop_invalidate();
    return;
  }
  if (view == QUESTION) {
    if (scroll_bar_hover(question_bar(w,h),&question.scroll,x,y,hal.millis())) desktop_invalidate();
    return;
  }
  if (view == COMPARE) {
    if (scroll_bar_hover(comparison_bar(w,h),&comparison.scroll,x,y,hal.millis())) desktop_invalidate();
    return;
  }
  if ((view == READINGS || view == READING) && !evidence_loading() && !evidence.failed && x >= w-30 &&
      scroll_bar_hover(evidence_bar(w,h),&evidence.scroll,x,y,hal.millis())) desktop_invalidate();
}
bool plan_evidence_motion(int y,bool down,int w,int h) {
  if ((view == DETAIL || view == RESULT) && body_scroll.dragging) {
    if (scroll_bar_motion(plan_body_bar(w,h),&body_scroll,y,down,hal.millis(),plan_body_top()))
      desktop_invalidate();
    return true;
  }
  if (view == LIST && plan_list.scroll.dragging) {
    if (scroll_bar_motion(plan_list_bar(w,h),&plan_list.scroll,y,down,hal.millis(),&plan_list.top))
      desktop_invalidate();
    return true;
  }
  if (view == QUESTION && question.scroll.dragging) {
    if (scroll_bar_motion(question_bar(w,h),&question.scroll,y,down,hal.millis(),&question.top))
      desktop_invalidate();
    return true;
  }
  if (view == COMPARE && comparison.scroll.dragging) {
    if (scroll_bar_motion(comparison_bar(w,h),&comparison.scroll,y,down,hal.millis(),&comparison.top))
      desktop_invalidate();
    return true;
  }
  if (!evidence.scroll.dragging) return false;
  size_t *top = view == READINGS ? &evidence.top : &evidence.line;
  if (scroll_bar_motion(evidence_bar(w,h),&evidence.scroll,y,down,hal.millis(),top)) desktop_invalidate();
  return true;
}
static bool plan_list_key(unsigned key,bool down,int w,int h) {
  if (plan_filter.menu) {
    if (!down) return true;
    unsigned i=plan_filter.highlighted;
    switch (key) {
      case KEY_ESCAPE: plan_filter.menu=false; break;
      case KEY_HOME: i=0; break;
      case KEY_END: i=FILTER_COUNT-1; break;
      case KEY_UP: i=(i+FILTER_COUNT-1)%FILTER_COUNT; break;
      case KEY_DOWN: i=(i+1)%FILTER_COUNT; break;
      case KEY_LEFT: if (i>=FILTER_ROWS) i-=FILTER_ROWS; break;
      case KEY_RIGHT: if (i+FILTER_ROWS<FILTER_COUNT) i+=FILTER_ROWS; break;
      case KEY_SPACE: case KEY_ENTER: case KEY_KP_ENTER: plan_choose_state(i); return true;
      default: return true;
    }
    plan_filter.highlighted=i;
    desktop_invalidate();
    return true;
  }
  if (key == KEY_F6 && plan_list.search_supported) {
    if (down) plan_select_filter(true);
    return true;
  }
  if (plan_filter.open && key == KEY_ESCAPE) {
    if (down) {
      if (plan_filter.editing) {
        desktop_discard_input();
        strcpy(plan_filter.draft,plan_filter.query);
        plan_filter.editing = plan_filter.too_long = false;
        desktop_invalidate();
      } else plan_search_close();
    }
    return true;
  }
  if (plan_filter.editing) {
    if (key != KEY_ENTER && key != KEY_KP_ENTER) return false;
    if (down && !desktop_commit_input()) plan_search_submit();
    return true;
  }
  struct ListView list = plan_list_rows(w,h);
  size_t cursor = plan_list.cursor;
  bool selected = cursor >= plan_list.top && cursor-plan_list.top < (size_t)list.rows;
  if (key == KEY_F5) {
    if (down) {
      plan_list.failed = false;
      plan_list.dirty = true;
      desktop_invalidate();
    }
    return true;
  }
  if (key == KEY_ENTER || key == KEY_KP_ENTER) {
    const struct Row *row = plan_list_row(plan_list.cursor);
    if (down && selected && row) select_plan(row->id);
    return true;
  }
  if (key != KEY_UP && key != KEY_DOWN && key != KEY_HOME && key != KEY_END &&
      key != KEY_PAGEUP && key != KEY_PAGEDOWN) return false;
  if (!down || !plan_list.total || !list.rows) return true;
  size_t last = plan_list.total-1;
  if (key == KEY_HOME) cursor = 0;
  else if (key == KEY_END) cursor = last;
  else if (key == KEY_PAGEUP || key == KEY_PAGEDOWN) {
    int delta = key == KEY_PAGEUP ? -list.rows : list.rows;
    if (!selected) cursor = plan_list.top;
    plan_list.top = scroll_step(plan_list.top,scroll_last(plan_list.total,(size_t)list.rows),delta);
    cursor = scroll_step(cursor,last,delta);
  }
  else {
    if (!selected) cursor = plan_list.top;
    else cursor = scroll_step(cursor,last,key == KEY_UP ? -1 : 1);
  }
  plan_list.cursor = cursor;
  if (cursor < plan_list.top) plan_list.top = cursor;
  else if (cursor-plan_list.top >= (size_t)list.rows) plan_list.top = cursor-(size_t)list.rows+1;
  scroll_bar_show(&plan_list.scroll,hal.millis());
  desktop_invalidate();
  return true;
}

bool plan_evidence_key(unsigned key,bool down,int w,int h) {
  if (view == MODEL_USAGE && key == KEY_ESCAPE) {
    if (down) view = DETAIL;
    return true;
  }
  if (view == LIST && plan_list.supported) return plan_list_key(key,down,w,h);
  if ((view == DETAIL || view == RESULT) &&
      (key == KEY_UP || key == KEY_DOWN || key == KEY_PAGEUP || key == KEY_PAGEDOWN ||
       key == KEY_HOME || key == KEY_END)) {
    if (down) {
      struct ScrollBar bar = plan_body_bar(w,h);
      int line = view == RESULT ? 23 : 1;
      int delta = key == KEY_UP ? -line : key == KEY_DOWN ? line :
                  key == KEY_PAGEUP ? -(int)bar.visible : (int)bar.visible;
      size_t first = key == KEY_HOME ? 0 : key == KEY_END ? bar.last :
                     scroll_step(*plan_body_top(),bar.last,delta);
      scroll_plan_body(bar,first);
    }
    return true;
  }
  if (view == QUESTION) {
    if (key == KEY_ESCAPE) { if (down) question_back(); return true; }
    if (key == KEY_ENTER || key == KEY_KP_ENTER) {
      if (down && !desktop_commit_input()) send_answer();
      return true;
    }
    if (key == KEY_PAGEUP || key == KEY_PAGEDOWN) {
      if (down) question_scroll(key == KEY_PAGEUP ? QUESTION_TOP+QUESTION_FOOT-h : h-QUESTION_TOP-QUESTION_FOOT,w,h);
      return true;
    }
    if (key == KEY_UP || key == KEY_DOWN) {
      if (down && question.count) {
        int row = question.selected < 0 ? (key == KEY_UP ? question.count-1 : 0) :
                  question.selected + (key == KEY_UP ? -1 : 1);
        question_select(row);
        if (question.selected >= 0) {
          int top = question_prompt_height(w);
          for (int i = 0; i < question.selected; ++i) top += question_option_height(w,i);
          int visible = h-QUESTION_TOP-QUESTION_FOOT;
          if (visible > 0 && (size_t)top < question.top) question.top = (size_t)top;
          else if (visible > 0 && top+question_option_height(w,question.selected) > (int)question.top+visible)
            question.top = (size_t)(top+question_option_height(w,question.selected)-visible);
          scroll_bar_show(&question.scroll,hal.millis());
        }
      }
      return true;
    }
    return question.pending;
  }
  if (view == BUDGET && key == KEY_ESCAPE) {
    if (down) {
      budget.pending = 0;
      desktop_discard_input();
      view = DETAIL;
      desktop_invalidate();
    }
    return true;
  }
  if (view == COMPARE) {
    int lines = comparison_rows(w,h).rows;
    switch (key) {
    case KEY_ESCAPE: if (down) compare_back(); return true;
    case KEY_UP: case KEY_DOWN:
      if (down) comparison_scroll(key == KEY_UP ? -1 : 1,w,h);
      return true;
    case KEY_PAGEUP: case KEY_PAGEDOWN:
      if (down) comparison_scroll(key == KEY_PAGEUP ? -lines : lines,w,h);
      return true;
    default: return false;
    }
  }
  if (view != READINGS && view != READING) return false;
  if (view == READINGS && key != KEY_ESCAPE) {
    if (key != KEY_DOWN && key != KEY_UP && key != KEY_ENTER && key != KEY_KP_ENTER) return false;
    if (!down || evidence_loading() || evidence.failed || !evidence.count) return true;
    if (key == KEY_ENTER || key == KEY_KP_ENTER) {
      select_reading(evidence.selected);
    } else {
      size_t visible = (size_t)evidence_rows(w,h).rows;
      evidence.selected = scroll_step(evidence.selected,evidence.count-1,key == KEY_DOWN ? 1 : -1);
      if (evidence.selected < evidence.top) evidence.top = evidence.selected;
      if (visible && evidence.selected-evidence.top >= visible) evidence.top = evidence.selected-visible+1;
      scroll_bar_show(&evidence.scroll,hal.millis());
      desktop_invalidate();
    }
    return true;
  }
  switch (key) {
  case KEY_ESCAPE: if (down) evidence_back(); return true;
  case KEY_DOWN: case KEY_UP: if (down) plan_evidence_scroll(key == KEY_DOWN ? 1 : -1,w,h); return true;
  case KEY_RIGHT: case KEY_LEFT: if (down) reading_page(key == KEY_RIGHT); return true;
  default: return false;
  }
}
void plan_evidence_tick(uint64_t now) {
  if ((view == DETAIL || view == RESULT) && scroll_bar_tick(&body_scroll,now)) desktop_invalidate();
  if (plan_list.waiting && now-plan_list.sent >= EVIDENCE_WAIT_MS) {
    plan_list.waiting = false;
    plan_list.failed = true;
    desktop_invalidate();
  }
  if (view == LIST && scroll_bar_tick(&plan_list.scroll,now)) desktop_invalidate();
  if (question.pending && now-question.sent >= EVIDENCE_WAIT_MS) {
    question.pending = false;
    question.failed = true;
    desktop_invalidate();
  }
  if (view == QUESTION && scroll_bar_tick(&question.scroll,now)) desktop_invalidate();
  if (budget.pending && now-budget.sent >= EVIDENCE_WAIT_MS) {
    budget.pending = 0;
    budget.failed = true;
    desktop_invalidate();
  }
  if (comparison.waiting && now-comparison.sent >= EVIDENCE_WAIT_MS) {
    comparison.waiting = false;
    comparison.failed = true;
    desktop_invalidate();
  }
  if (scroll_bar_tick(&comparison.scroll,now)) desktop_invalidate();
  if (*plan_copy.pending && now-plan_copy.sent >= EVIDENCE_WAIT_MS) {
    plan_copy.pending[0] = 0;
    plan_copy.failed = true;
    desktop_invalidate();
  }
  if (report.waiting && now-report.sent >= EVIDENCE_WAIT_MS) {
    report.waiting = false;
    report.failed = true;
    desktop_invalidate();
  }
  if (evidence.waiting && now-evidence.sent >= EVIDENCE_WAIT_MS) {
    evidence.waiting = false;
    evidence.failed = true;
    desktop_invalidate();
  }
  if (view == READINGS && evidence.dirty && !evidence.waiting) request_evidence(0,0);
  if (scroll_bar_tick(&evidence.scroll,now)) desktop_invalidate();
}
static struct ControlRect legacy_page_button(int w,bool next) {
  return (struct ControlRect){add_plan_button(w).x-(next ? 48 : 96),12,40,36};
}

static struct ControlRect plan_card_action(struct ControlRect card) {
  if (card.w<600) return (struct ControlRect){0};
  return (struct ControlRect){card.x+card.w-104,card.y+card.h/2-15,92,30};
}

static void plan_progress(int x,int y,int width,int done,int total) {
  if (width<=0 || total<=0) return;
  rounded(x,y,width,5,2,LINE);
  int filled=(int)((long long)width*(done<total ? done : total)/total);
  if (filled>0) rounded(x,y,filled,5,2,ACCENT);
}

static void draw_plan_card(struct ControlRect card,const struct Row *row,bool selected) {
  control_card(card.x,card.y,card.w,card.h);
  if (selected) control_row(card.x+1,card.y+1,card.w-2,card.h-2,true);
  bool done=!strcmp(row->state,"done"), paused=!strcmp(row->state,"paused");
  const char *caption=tr(*row->retry_at ? T_plan_retry_wait : status(row->state));
  struct ControlRect action=plan_card_action(card);
  bool wide=action.w>0;
  int mid=card.y+card.h/2, badge_y=wide ? mid : mid+10;
  int badge=text_width_pixels(caption,12)+27;
  int column=text_width_pixels(tr(T_plan_question_waiting),12)+28;
  if (wide) {
    if (column<88) column=88;
    if (badge<column) badge=column;
  }
  if (badge>card.w-102) badge=card.w-102;
  if (badge<60) badge=60;
  int x=card.x+10,end=card.x+card.w-10;
  unsigned dot=paused ? 0xb5772d : done ? 0x288561 : ACCENT;
  rounded(x,badge_y-10,badge,20,10,selected ? PAPER : ROW_SURFACE);
  rounded(x+7,badge_y-3,6,6,3,dot);
  control_fit_caption((struct ControlRect){x+18,badge_y-10,badge-23,20},caption,INK,13,false);
  int left=x+badge+9;
  int progress=action.x-130;
  int text_end=wide ? progress-9 : end;
  int title_x=wide ? left : x;
  control_ellipsis((struct ControlRect){title_x,mid-21,text_end-title_x,21},row->goal,INK,15);
  char line[96];
  snprintf(line,sizeof line,"ID  %.8s",row->id);
  const char *origin=*row->copied_at ? row->copied_at : line;
  int origin_width=text_width_pixels(origin,12);
  bool has_progress=row->total>0 && row->done>=0 && row->done<=row->total;
  int label_width=text_width_pixels("12 / 12  (100%)",12);
  int bar_x=end-label_width-8-(end-x)/5;
  if (bar_x<x+column+9) bar_x=x+column+9;
  if (wide || !has_progress || left+origin_width+8<=bar_x) {
    row_label_pixels(left,mid+1,text_end-left,18,origin,DIM,12,false);
  }
  if (has_progress) {
    snprintf(line,sizeof line,"%d / %d  (%d%%)",row->done,row->total,(int)(row->done*100LL/row->total));
    if (wide) {
      control_fit_caption((struct ControlRect){progress,mid-17,118,20},line,INK,14,false);
      plan_progress(progress,mid+8,116,row->done,row->total);
    } else {
      if (bar_x<left) bar_x=left;
      plan_progress(bar_x,badge_y-2,end-label_width-8-bar_x,row->done,row->total);
      control_fit_caption((struct ControlRect){end-label_width,badge_y-10,label_width,20},line,DIM,12,true);
    }
  }
  if (wide) {
    control_face(action.x,action.y,action.w,action.h,false);
    action.x+=4; action.w-=8;
    unsigned title=done && plan_list.supported ? T_planner_report :
                   paused && plan_list.supported ? T_planner_resume : T_planner_details;
    control_fit_caption(action,tr(title),INK,14,true);
  }
}

static struct ControlRect plan_tab(int w,int i) {
  int width=(w-46)/4;
  if (width>126) width=126;
  return (struct ControlRect){14+i*(width+6),60,width,32};
}
static void draw_tabs(int w) {
  for (int i=0;i<4;++i) {
    struct ControlRect r=plan_tab(w,i);
    bool selected=plan_filter.state==(unsigned)i;
    rounded(r.x,r.y,r.w,r.h,16,selected ? ACCENT : LINE);
    if (!selected) rounded(r.x+1,r.y+1,r.w-2,r.h-2,15,PAPER);
    char text[96];
    if (counts_known || i==0) snprintf(text,sizeof text,"%s (%zu)",tr(plan_filters[i].label),state_counts[i]);
    else snprintf(text,sizeof text,"%s",tr(plan_filters[i].label));
    const char *caption=text_width_pixels(text,12)<=r.w-8 ? text : tr(plan_filters[i].label);
    control_fit_caption((struct ControlRect){r.x+4,r.y,r.w-8,r.h},caption,selected ? ON_ACCENT : INK,15,true);
  }
}

static struct ControlRect plan_list_retry(int w) {
  int right=plan_list.search_supported ? plan_search_button(w).x : add_plan_button(w).x;
  return control_quick_button(right-48,12);
}

static void draw_plan_filter(int w) {
  struct ControlRect field = plan_search_field(w), state = plan_state_button(w);
  bool focus = plan_filter.editing && window_focus() == WIN_PLANS;
  control_field(field.x,field.y,field.w,field.h,focus);
  input_draw_line(field.x+8,field.y+9,field.x+field.w-8,
                  plan_filter.editing ? plan_filter.draft : plan_filter.query,
                  tr(T_plan_search_placeholder),focus);
  control_face(state.x,state.y,state.w,state.h,plan_filter.state != 0);
  unsigned color=plan_filter.state ? PAPER : INK;
  control_fit_caption((struct ControlRect){state.x+4,state.y,state.w-26,state.h},
                      tr(plan_filters[plan_filter.state].label),color,13,true);
  linux_icon(plan_filter.menu ? IC_UP : IC_DOWN,state.x+state.w-20,state.y+11,14,color,0);
  control_hint(state,T_plan_filter_state);
  control_icon_action(plan_apply_button(w),IC_SEARCH,T_plan_find,plan_filter.editing);
}

static void draw_plan_list(int w,int h,bool waiting) {
  struct ListView list = plan_list_rows(w,h);
  size_t last = scroll_last(plan_list.total,(size_t)list.rows);
  if (plan_list.top > last) plan_list.top = last;
  size_t end = plan_list.top+(size_t)list.rows;
  if (end > plan_list.total) end = plan_list.total;
  plan_list_fetch(list.rows);
  if (!plan_list.failed && (waiting || activity || plan_list.waiting)) linux_activity(plan_list_retry(w).x+8,18,ACCENT);
  if (plan_list.failed) {
    control_icon_action(plan_list_retry(w),IC_RELOAD,T_hardware_refresh,false);
  }
  if (list_tabs()) draw_tabs(w);
  if (plan_filter.open) draw_plan_filter(w);
  int status_y = list.area.y+14;
  if (!plan_list.loaded || (plan_list.total && !plan_list_row(plan_list.top))) {
    if (list.rows) label(18,status_y,tr(plan_list.failed ? T_plan_list_failed : T_monitor_loading),DIM,1,w-20);
  } else if (!plan_list.total) {
    if (list.rows) label(18,status_y,tr(plan_is_filtered() ? T_plan_no_matches : T_plan_empty),DIM,1,w-20);
  } else {
    for (size_t i=plan_list.top; i<end; ++i) {
      const struct Row *row = plan_list_row(i);
      if (!row) continue;
      struct ControlRect card = list_view_row(list,(int)(i-plan_list.top));
      card.h -= 3;
      draw_plan_card(card,row,i == plan_list.cursor);
    }
  }
  if (!plan_filter.too_long && plan_list.loaded) {
    char text[96];
    snprintf(text,sizeof text,tr(T_planner_total),plan_list.total);
    int total_width=text_width_pixels(text,13)+12;
    int split=w-14-total_width;
    row_label_pixels(split,h-36,total_width,30,text,DIM,13,true);
    if (counts_known) {
      snprintf(text,sizeof text,tr(T_planner_active_count),state_counts[1]);
      control_fit_caption((struct ControlRect){16,h-36,split-24,30},text,DIM,13,false);
    }
  }
  if (plan_filter.too_long)
    label(16,h-PLAN_LIST_FOOT+11,tr(T_plan_query_limit),INK,1,w-28);
  scroll_bar_draw(plan_list_bar(w,h),&plan_list.scroll);
  if (plan_filter.menu) {
    struct ControlRect menu=state_menu(w,h);
    control_card(menu.x,menu.y,menu.w,menu.h);
    for (unsigned i=0;i<FILTER_COUNT;++i) {
      struct ControlRect r=state_item(menu,i);
      if (i==plan_filter.highlighted) control_row(r.x,r.y,r.w,r.h,true);
      if (i==plan_filter.state) linux_icon(IC_CHECK,r.x+5,r.y+r.h/2-7,14,ACCENT,0);
      r.x+=24; r.w-=29;
      control_fit_caption(r,tr(plan_filters[i].label),INK,13,false);
    }
  }
}

static void plan_list_header(int w) {
  struct ControlRect r=add_plan_button(w);
  if (w>=700) {
    control_action(r.x,r.y,r.w,IC_ADD,tr(T_plan_add),true);
    control_fit_caption((struct ControlRect){18,3,w-294,28},tr(T_planner_title),INK,20,false);
    row_label_pixels(18,30,w-294,20,tr(T_planner_caption),DIM,13,false);
    rect(14,55,w-28,1,LINE);
  } else control_icon_action(r,IC_NEW,T_plan_add,true);
}
static const struct ControlRect plan_back_button = {8,7,38,36};
static struct ControlRect result_evidence_button(int w) {
  return (struct ControlRect){w-54,7,40,36};
}

enum PlanControl { PLAN_PRIMARY, PLAN_CANCEL, PLAN_FEEDBACK };
static struct ControlRect plan_control(enum PlanControl action) {
  return control_quick_button(15+(CONTROL_QUICK_WIDTH+CONTROL_QUICK_GAP)*(int)action,PLAN_TOOL_Y);
}

static struct ControlRect planner_action(int w,int h,enum PlanControl action) {
  if (!planner_wide(w,h)) return plan_control(action);
  int slot=action==PLAN_PRIMARY ? 1 : action==PLAN_FEEDBACK ? (plan_editable() ? 2 : 3) : (plan_editable() ? 3 : 2);
  return (struct ControlRect){w-slot*126,h-47,118,36};
}

static struct ControlRect planner_new(void) { return (struct ControlRect){202,7,112,36}; }
static struct ControlRect planner_history(void) { return (struct ControlRect){322,7,112,36}; }

static void planner_dashboard(int w,int h,const char *state) {
  int split=planner_split(w), left=14, right=split-12, x=split+8;
  char line[240];
  row_label(52,7,146,36,tr(T_planner_title),INK,1,false);
  control_action(planner_new().x,7,112,IC_ADD,tr(T_plan_add),true);
  control_action(planner_history().x,7,112,IC_TIME,tr(T_planner_history),false);
  rect(left,49,w-2*left,1,LINE);
  row_label(left,52,right-left,32,tr(T_planner_overview),INK,1,false);
  row_label(x,52,w-x-165,32,tr(T_planner_flow),INK,1,false);

  control_card(left,89,right-left,143);
  row_label(left+12,95,right-left-24,23,state,ACCENT,1,false);
  wrap(left+12,122,right-12,current.goal,120,163,INK);
  if (steps) {
    snprintf(line,sizeof line,"%s   %d / %d",tr(T_planner_progress),current.done,steps);
    control_fit_caption((struct ControlRect){left+12,164,right-left-24,24},line,INK,15,false);
    plan_progress(left+12,194,right-left-24,current.done,steps);
  }
  snprintf(line,sizeof line,"ID  %.8s",current.id);
  row_label(left+12,202,right-left-24,25,line,DIM,1,false);

  int card_h=h-64-242;
  if (card_h>140) card_h=140;
  if (card_h>=40) {
    control_card(left,242,right-left,card_h);
    row_label(left+12,246,right-left-24,24,tr(T_plan_model_usage),INK,1,false);
    snprintf(line,sizeof line,"%s   %d",tr(T_plan_round),round_num);
    if (budget.limit) snprintf(line,sizeof line,"%s   %d / %d",tr(T_plan_round),round_num,budget.limit);
    if (card_h>=55) row_label(left+12,271,right-left-24,23,line,DIM,1,false);
    if (card_h>=131) {
      if (plan_usage.valid) linux_prompt_usage_rows(&plan_usage,297,right-10,T_plan_no_usage);
      else control_wrapped_hint((struct ControlRect){left+12,297,right-left-24,card_h-61},tr(T_plan_no_usage));
    }
  }
  int banner_end=budget_editable() ? budget_button(w).x-8 : w-16;
  control_card(x,89,w-x-12,54);
  int active=current.done>=0 && current.done<steps ? current.done : -1;
  if (active>=0) {
    snprintf(line,sizeof line,tr(T_planner_step),active+1);
    row_label(x+12,92,banner_end-x-18,23,line,ACCENT,1,false);
    control_ellipsis((struct ControlRect){x+12,117,banner_end-x-18,22},titles[active],INK,15);
  } else row_label(x+12,92,banner_end-x-18,45,state,INK,1,false);
  if (budget_editable()) control_icon_action(budget_button(w),IC_TIME,T_plan_round_budget,false);

  struct ListView list=plan_step_rows(w,h);
  struct ScrollBar scroll=plan_body_bar(w,h);
  step_top=scroll_step(step_top,scroll.last,0);
  for (int j=0;j<list.rows && step_top+(size_t)j<(size_t)steps;++j) {
    int i=(int)step_top+j;
    struct ControlRect r=list_view_row(list,j);
    bool done=i<current.done, live=i==active && running(current.state);
    unsigned ink=done ? 0x288561 : live ? ACCENT : DIM;
    int cy=r.y+23;
    rect(r.x+4,r.y,2,r.h,LINE);
    rounded(r.x,cy-4,10,10,5,ink);
    r.x+=20; r.w-=20; r.h-=5;
    if (live) control_focus_outline(r);
    control_card(r.x,r.y,r.w,r.h);
    linux_icon(done ? IC_CHECK : live ? IC_PLAY : IC_TIME,r.x+8,r.y+7,16,ink,0);
    char step[64];
    snprintf(step,sizeof step,tr(T_planner_step),i+1);
    snprintf(line,sizeof line,"%s · %s",step,titles[i]);
    control_ellipsis((struct ControlRect){r.x+30,r.y+2,r.w-40,23},line,INK,15);
    const char *detail=tr(done ? T_plan_done : i==active ? status(current.state) : T_planner_pending);
    if (markers[i]=='v' || markers[i]=='e') detail=tr(markers[i]=='v' ? T_plan_verifying : T_plan_evidence_used);
    if (batch_total && i==active) {
      snprintf(line,sizeof line,"%s   %d / %d",tr(T_plan_batch_progress),batch_done,batch_total);
      detail=line;
    }
    row_label(r.x+30,r.y+24,r.w-40,21,detail,ink,1,false);
  }
  scroll_bar_draw(scroll,&body_scroll);
  rect(12,h-56,w-24,1,LINE);
  if (w>=820) control_action(w-512,h-47,126,IC_TOOL_LOG,tr(T_tool_log_title),false);
}

static void draw_plan_action(int w,int h,enum PlanControl action,enum Icon icon,unsigned title,bool primary) {
  struct ControlRect r=planner_action(w,h,action);
  if (planner_wide(w,h)) control_action(r.x,r.y,r.w,icon,tr(title),primary);
  else control_icon_action(r,icon,title,primary);
}

void plan_view_draw(int w, int h) {
  if (view == QUESTION) { question_view_draw(w,h); return; }
  bool waiting = desktop_waiting("{");
  if (view == LIST && plan_list.supported) {
    plan_list_header(w);
    if (plan_list.search_supported)
      control_icon_action(plan_search_button(w),plan_filter.open ? IC_CLOSE : IC_SEARCH,
                          plan_filter.open ? T_plan_clear_search : T_plan_find,plan_filter.open);
    if (w<700) control_fit_caption((struct ControlRect){16,12,plan_list_retry(w).x-24,36},tr(T_planner_title),INK,18,false);
    draw_plan_list(w,h,waiting);
    return;
  }
  if (waiting || (view == LIST && activity) || (view == BUDGET && budget.pending) ||
      (view == DETAIL && (*plan_copy.pending || report.waiting || (running(current.state) && !*current.retry_at))))
    linux_activity(view==LIST ? legacy_page_button(w,false).x-104 : w-40, 16, ACCENT);
  if (view == LIST) {
    plan_list_header(w);
    if (w>=530 && w<700) row_label(18,12,legacy_page_button(w,false).x-130,36,tr(T_planner_history),INK,1,false);
    if (!count)
      label(18, 80, tr(T_plan_empty), DIM, 1, w - 20);
    for (int i = 0; i < count; i++) {
      int y = 61 + i * 48;
      draw_plan_card((struct ControlRect){8,y,w-16,45},&rows[i],false);
    }
    if (pages > 1) {
      char buf[32];
      snprintf(buf, sizeof buf, "%d / %d", page, pages);
      row_label(legacy_page_button(w,false).x-80,12,72,36,buf,DIM,1,true);
      if (page > 1) control_icon_action(legacy_page_button(w,false),IC_BACK,T_previous,false);
      if (page < pages) control_icon_action(legacy_page_button(w,true),IC_FORWARD,T_next,false);
    }
    return;
  }
  control_icon_action(plan_back_button,IC_BACK,T_back,false);
  if (view == MODEL_USAGE) {
    label(52,16,tr(T_plan_model_usage),INK,1,w-18);
    row_label(18,48,w-36,32,current.goal,INK,1,false);
    control_card(10,86,w-20,plan_usage.valid ? 128 : 45);
    linux_prompt_usage_rows(&plan_usage,98,w-24,T_plan_no_usage);
    if (plan_usage.valid) {
      char coverage[36];
      snprintf(coverage,sizeof coverage,"%u / %u",plan_usage.cache_reported,plan_usage.rounds);
      int x=w-24-text_width(coverage);
      label(22,178,tr(T_plan_cache_rounds),DIM,1,x-8);
      label(x,178,coverage,INK,1,w-24);
    }
    return;
  }
  if (view == COMPARE) { draw_comparison(w,h); return; }
  if (view == READINGS || view == READING) {
    draw_evidence(w,h);
    return;
  }
  if (view == BUDGET) {
    label(51,16,tr(T_plan_round_budget),INK,1,w-48);
    bool focused = window_focus() == WIN_PLANS && !budget.pending;
    control_field(15,62,w-30,75,focused);
    desktop_wrap_input(24,76,w-32,goal,65,135,focused);
    char range[128];
    snprintf(range,sizeof range,tr(T_plan_round_range),budget.minimum,budget.maximum);
    const char *hint = budget.invalid ? tr(T_plan_round_invalid) :
                       budget.failed ? tr(T_plan_round_save_failed) : range;
    label(24,145,hint,DIM,1,w-24);
    if (!budget.pending) control_action(16,173,174,IC_CHECK,tr(T_files_confirm),true);
    return;
  }
  if (view == EDIT) {
    label(51, 16, tr(editing_feedback ? T_plan_feedback : T_plan_goal), INK, 1,
          w - 12);
    bool focused = window_focus() == WIN_PLANS;
    control_field(15, 62, w - 30, 75, focused);
    desktop_wrap_input(24, 76, w - 32, goal, 65, 135, focused);
    char reading[160] = "";
    if (focused) desktop_input_preview(reading, sizeof reading);
    if (*reading) label(24, 145, reading, ACCENT, 1, w - 24);
    control_action(16, 173, 174, IC_PLAN,
                  tr(editing_feedback ? T_plan_feedback : T_plan_add), true);
    return;
  }
  if (view == RESULT) {
    control_icon_action(result_evidence_button(w),IC_INFO,T_plan_evidence,false);
    struct ScrollBar bar = plan_body_bar(w,h);
    text_scroll = scroll_step(text_scroll,bar.last,0);
    wrap(18,PLAN_RESULT_TOP-(int)text_scroll,w-32,result,PLAN_RESULT_TOP,h-PLAN_RESULT_FOOT,INK);
    scroll_bar_draw(bar,&body_scroll);
    return;
  }
  bool wide=planner_wide(w,h);
  if (*current.id) {
    struct ControlRect usage = plan_usage_button(w);
    int title_end = usage.x-8;
    control_icon_action(usage,IC_USAGE,T_plan_model_usage,false);
    if (report_visible()) {
      struct ControlRect export = report_button(w);
      struct ControlRect brief = handoff_button(w);
      if (report.waiting) {
        struct ControlRect busy=report.handoff ? brief : export;
        linux_activity(busy.x+11,busy.y+10,ACCENT);
        control_hint(busy,T_plan_report_saving);
      } else {
        control_icon_action(brief,IC_LIST_VIEW,T_plan_report_handoff,false);
        control_icon_action(export,IC_INSTALL,T_plan_report_export,false);
      }
      if (report_saved()) {
        struct ControlRect folder = report_folder_button(w);
        control_icon_action(folder,IC_FOLDER,T_plan_report_folder,false);
      }
    }
    if (!wide) control_ellipsis((struct ControlRect){52,7,title_end-52,36},current.goal,INK,15);
  }
  char caption[160];
  const char *state = tr(*current.retry_at ? T_plan_retry_wait : status(current.state));
  if (wide) planner_dashboard(w,h,state);
  else {
  if (!steps) snprintf(caption,sizeof caption,"%s",state);
  else if (budget.limit)
    snprintf(caption,sizeof caption,"%s   %d / %d     %s %d / %d",state,current.done,steps,tr(T_plan_round),round_num,budget.limit);
  else
    snprintf(caption,sizeof caption,"%s   %d / %d     %s %d",state,current.done,steps,tr(T_plan_round),round_num);
  int progress_end = w-20;
  if (budget_editable()) {
    struct ControlRect edit = budget_button(w);
    control_icon_action(edit,IC_TIME,T_plan_round_budget,false);
    progress_end = edit.x-10;
  }
  int progress_x = progress_end/2;
  struct ControlRect summary={18,94,(batch_total ? progress_x-10 : progress_end)-18,23};
  if (text_width_pixels(caption,12)>summary.w) {
    if (steps) snprintf(caption,sizeof caption,"%s  %d / %d",state,current.done,steps);
    if (text_width_pixels(caption,12)>summary.w) snprintf(caption,sizeof caption,"%s",state);
  }
  control_fit_caption(summary,caption,DIM,15,false);
  if (batch_total) {
    char sampled[112];
    snprintf(sampled,sizeof sampled,"%s  %d / %d",tr(T_plan_batch_progress),batch_done,batch_total);
    control_fit_caption((struct ControlRect){progress_x,94,progress_end-progress_x,23},sampled,DIM,15,false);
    int width = progress_end-progress_x;
    rounded(progress_x,117,width,4,2,LINE);
    if (batch_done) rounded(progress_x,117,width*batch_done/batch_total,4,2,ACCENT);
  }
  plan_progress(19,126,w-40,current.done,steps);
  struct ListView list = plan_step_rows(w,h);
  struct ScrollBar step_bar = plan_body_bar(w,h);
  step_top = scroll_step(step_top,step_bar.last,0);
  for (int j = 0; j < list.rows && step_top+(size_t)j < (size_t)steps; ++j) {
    size_t i = step_top+(size_t)j;
    struct ControlRect row = list_view_row(list,j);
    bool checking = markers[i] == 'v', cited = markers[i] == 'e';
    bool done = (int)i < current.done;
    list_view_row_draw(row,false,(i&1) != 0);
    linux_icon(done ? IC_CHECK : checking ? IC_SEARCH : IC_PLAN,19,row.y+8,20,
               done ? 0x288561 : checking ? ACCENT : DIM,0);
    int right=row.x+row.w-7;
    const char *detail=checking || cited ? tr(checking ? T_plan_verifying : T_plan_evidence_used) : NULL;
    int label_width=detail ? text_width_pixels(detail,13) : 0;
    bool stack=detail && right-50-label_width<175;
    if (detail && !stack) right-=label_width+10;
    control_ellipsis((struct ControlRect){50,row.y,right-50,stack ? 18 : row.h},titles[i],INK,stack ? 14 : 15);
    if (detail) {
      struct ControlRect meta=stack ? (struct ControlRect){50,row.y+18,right-50,row.h-18}
                                    : (struct ControlRect){right+10,row.y,label_width,row.h};
      control_fit_caption(meta,detail,ACCENT,13,false);
    }
  }
  scroll_bar_draw(step_bar,&body_scroll);
  }
  int status_end = wide ? w-(w>=820 ? 520 : 390) : w-18;
  if (outline_available()) {
    struct ControlRect button = plan_copy_button(w);
    if (*plan_copy.pending) {
      linux_activity(button.x+11,button.y+10,ACCENT);
      control_hint(button,T_plan_copying);
    } else control_icon_action(button,IC_COPY,T_plan_copy,false);
  }
  if (*current.source) {
    struct ControlRect button = plan_source_button(w);
    control_icon_action(button,IC_BACK,T_plan_source,false);
  }
  if (current.comparison_available) {
    struct ControlRect button = plan_compare_button(w);
    control_icon_action(button,IC_USAGE,T_plan_compare,false);
  }
  if (plan_copy.failed) {
    label(18,h-49,tr(T_plan_copy_failed),DIM,1,status_end);
  } else if (report_saved()) {
    label(18,h-49,strrchr(report.path,'/')+1,DIM,1,status_end);
  } else if (report_selected() && report.failed) {
    label(18,h-49,tr(T_plan_report_failed),DIM,1,status_end);
  } else if (*current.copied_at) {
    label(18,h-49,current.copied_at,DIM,1,status_end);
  }
  if (*current.retry_at) {
    char next[192];
    snprintf(next,sizeof next,"%s  %s",tr(T_plan_retry_at),current.retry_at);
    label(18,h-28,next,DIM,1,status_end);
  } else if (note[0]) {
    const char *s = !strcmp(note, "round_failed")  ? tr(T_plan_retry)
                    : !strcmp(note, "no_progress") ? tr(T_plan_stalled)
                    : !strcmp(note, "round_limit") ? tr(T_plan_limit)
                    : !strcmp(note, "context_full") ? tr(T_context_full)
                    : !strcmp(note, "host_diagnostic_invalid") ? tr(T_plan_host_diagnostic_invalid)
                    : !strcmp(note, "provider_limit") ? tr(T_limit)
                    : !strcmp(note, "provider_retry_ended") ? tr(T_plan_retry_ended)
                    : !strcmp(note, "verification_required") ? tr(T_plan_verification_required)
                    : !strcmp(note, "invalid_verification_evidence") ? tr(T_plan_verification_invalid)
                    : !strcmp(note, "verification_check_failed") ? tr(T_plan_verification_check_failed)
                                                   : note;
    label(18,h-28,s,DIM,1,status_end);
  }
  if (*question.id)
    draw_plan_action(w,h,PLAN_PRIMARY,IC_CHAT,T_plan_question_answer,true);
  else if (running(current.state))
    draw_plan_action(w,h,PLAN_PRIMARY,IC_PAUSE,T_plan_pause,false);
  else if (plan_editable() && (!budget.limit || budget.can_run))
    draw_plan_action(w,h,PLAN_PRIMARY,IC_PLAY,T_plan_run,true);
  if (strcmp(current.state, "done") && strcmp(current.state, "cancelled"))
    draw_plan_action(w,h,PLAN_CANCEL,IC_CLOSE,T_plan_cancel,false);
  if (plan_editable())
    draw_plan_action(w,h,PLAN_FEEDBACK,IC_NEW,T_plan_feedback,false);
}
bool plan_view_tap(int x, int y, int w, int h) {
  if (view == LIST) {
    if (plan_filter.menu) {
      struct ControlRect menu=state_menu(w,h);
      for (unsigned i=0;i<FILTER_COUNT;++i) if (control_contains(state_item(menu,i),x,y)) {
        plan_choose_state(i);
        return false;
      }
      plan_filter.menu=false;
      desktop_invalidate();
      return false;
    }
    if (control_contains(add_plan_button(w),x,y)) {
      if (plan_filter.editing) desktop_discard_input();
      plan_filter.editing = false;
      editing_feedback = false;
      goal[0] = 0;
      view = EDIT;
      return true;
    }
    if (plan_list.supported) {
      for (int i=0;list_tabs() && i<4;++i) if (control_contains(plan_tab(w,i),x,y)) {
        if (plan_filter.editing) {
          if (desktop_commit_input()) return false;
          plan_search_submit();
          if (plan_filter.too_long) return false;
        }
        if (plan_filter.state!=(unsigned)i) {
          plan_filter.state=(unsigned)i;
          reset_plan_results();
        }
        return false;
      }
      if (plan_list.search_supported && control_contains(plan_search_button(w),x,y)) {
        if (plan_filter.open) plan_search_close();
        else plan_find();
        return true;
      }
      if (plan_filter.open) {
        if (plan_search_input_hit(x,y,w)) {
          plan_find();
          return true;
        }
        if (control_contains(plan_state_button(w),x,y)) {
          plan_select_filter(false);
          return true;
        }
        if (control_contains(plan_apply_button(w),x,y)) {
          if (!desktop_commit_input()) plan_search_submit();
          return true;
        }
      }
      if (plan_list.failed && control_contains(plan_list_retry(w),x,y)) {
        plan_list.failed = false;
        plan_list.dirty = true;
        desktop_invalidate();
      } else if (scroll_bar_press(plan_list_bar(w,h),&plan_list.scroll,x,y,hal.millis(),&plan_list.top)) {
        desktop_invalidate();
      } else {
        int i = list_view_hit(plan_list_rows(w,h),x,y);
        const struct Row *row = i < 0 ? NULL : plan_list_row(plan_list.top+(size_t)i);
        if (row) {
          plan_list.cursor = plan_list.top+(size_t)i;
          struct ControlRect card=list_view_row(plan_list_rows(w,h),i);
          card.h-=3;
          bool action=control_contains(plan_card_action(card),x,y);
          select_plan(row->id);
          if (action && !strcmp(row->state,"paused")) request("run",row->id);
          if (action && !strcmp(row->state,"done")) start_report_for(row->id,true,false);
        }
      }
      return false;
    }
    int i = (y - 61) / 48;
    if (y >= 61 && i < count) {
      select_plan(rows[i].id);
      return false;
    }
    bool previous = page > 1 && control_contains(legacy_page_button(w,false),x,y);
    bool next = page < pages && control_contains(legacy_page_button(w,true),x,y);
    if (previous || next) {
      char a[16];
      snprintf(a,sizeof a,"%d",previous ? page-2 : page);
      request("list",a);
    }
    return false;
  }
  if (view==DETAIL && planner_wide(w,h)) {
    if (w>=820 && control_contains((struct ControlRect){w-512,h-47,126,36},x,y)) {
      linux_open_panel(WIN_TOOL_LOG); return false;
    }
    if (control_contains(planner_new(),x,y)) {
      editing_feedback=false; goal[0]=0; view=EDIT; return true;
    }
    if (control_contains(planner_history(),x,y)) { show_plan_list(); return false; }
  }
  if (control_contains(plan_back_button,x,y)) {
    if (view == QUESTION) {
      question_back();
    } else if (view == COMPARE) {
      compare_back();
    } else if (view == READINGS || view == READING) {
      evidence_back();
    } else if (view == BUDGET) {
      budget.pending = 0;
      desktop_discard_input();
      view = DETAIL;
    } else if (view == RESULT || view == MODEL_USAGE) {
      view = DETAIL;
      body_scroll = (struct ScrollBarInput){0};
    } else
      show_plan_list();
    return false;
  }
  if (view == QUESTION) {
    question_tap(x,y,w,h);
    return false;
  }
  if (view == MODEL_USAGE) return false;
  if (view == COMPARE) {
    if (!comparison.waiting && control_contains(compare_refresh(w),x,y)) request_comparison();
    else if (scroll_bar_press(comparison_bar(w,h),&comparison.scroll,x,y,hal.millis(),&comparison.top))
      desktop_invalidate();
    return false;
  }
  if (view == READINGS || view == READING) {
    evidence_tap(x,y,w,h);
    return false;
  }
  if (view == BUDGET) {
    if (!budget.pending && control_contains((struct ControlRect){16,173,174,36},x,y) && !desktop_commit_input())
      plan_submit();
    return false;
  }
  if (view == EDIT) {
    if (y >= 173 && y < 209 && !desktop_commit_input())
      plan_submit();
    else
      return true;
    return false;
  }
  if ((view == DETAIL || view == RESULT) &&
      scroll_bar_press(plan_body_bar(w,h),&body_scroll,x,y,hal.millis(),plan_body_top())) {
    desktop_invalidate();
    return false;
  }
  if (view == RESULT) {
    if (control_contains(result_evidence_button(w),x,y)) {
      view = READINGS;
      body_scroll.dragging = false;
      evidence.count = evidence.top = evidence.selected = 0;
      evidence.listed = false;
      request_evidence(0,0);
      return false;
    }
    return false;
  }
  if (*current.id && control_contains(plan_usage_button(w),x,y)) {
    view = MODEL_USAGE;
    return false;
  }
  if (report_visible() && control_contains(handoff_button(w),x,y)) {
    start_report_for(current.id,false,true);
    return false;
  }
  if (report_visible() && control_contains(report_button(w),x,y)) {
    start_report_for(current.id,false,false);
    return false;
  }
  if (budget_editable() && control_contains(budget_button(w),x,y)) {
    budget.invalid = budget.failed = false;
    snprintf(goal,sizeof goal,"%d",budget.limit < budget.minimum ? budget.minimum : budget.limit);
    view = BUDGET;
    return false;
  }
  if (report_saved() && control_contains(report_folder_button(w),x,y)) {
    open_report_folder();
    return false;
  }
  if (outline_available() && control_contains(plan_copy_button(w),x,y)) {
    start_plan_copy();
    return false;
  }
  if (*current.source && control_contains(plan_source_button(w),x,y)) {
    select_plan(current.source);
    return false;
  }
  if (current.comparison_available && control_contains(plan_compare_button(w),x,y)) {
    request_comparison();
    return false;
  }
  int action_y=planner_action(w,h,PLAN_PRIMARY).y;
  if (y >= action_y && y < action_y+CONTROL_QUICK_HEIGHT) {
    bool active = running(current.state);
    bool primary = control_contains(planner_action(w,h,PLAN_PRIMARY),x,y);
    if (primary && *question.id) {
      view = QUESTION;
      input_caret_reset();
    } else if (control_contains(planner_action(w,h,PLAN_FEEDBACK),x,y) && plan_editable()) {
      editing_feedback = true;
      goal[0] = 0;
      view = EDIT;
      return true;
    } else if (primary && (active || (plan_editable() && (!budget.limit || budget.can_run))))
      request(active ? "pause" : "run", current.id);
    else if (control_contains(planner_action(w,h,PLAN_CANCEL),x,y) && strcmp(current.state, "done") &&
             strcmp(current.state, "cancelled"))
      request("cancel", current.id);
  } else {
    int row = list_view_hit(plan_step_rows(w,h),x,y);
    if (row >= 0 && step_top+(size_t)row < (size_t)steps) {
      result_step = (int)(step_top+(size_t)row);
      char a[64];
      snprintf(a, sizeof a, "%s\t%d", current.id, result_step);
      request("result", a);
    }
  }
  return false;
}

const char *plan_widget_progress(int *done,int *total) {
  const struct Row *row=&current;
  if (row && running(row->state)) {
    *done=row->done; *total=row->total;
    return row->goal;
  }
  for (size_t i=0;i<plan_list.count;++i) {
    row=&plan_list.rows[i];
    if (running(row->state)) {
      *done=row->done; *total=row->total;
      return row->goal;
    }
  }
  for (int i=0;i<count;++i) {
    row=&rows[i];
    if (running(row->state)) {
      *done=row->done; *total=row->total;
      return row->goal;
    }
  }
  *done=0; *total=0;
  return "";
}
