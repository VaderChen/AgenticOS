#define _POSIX_C_SOURCE 200809L
#include "tool-catalog.h"
#include "../input/clipboard.h"
#include "../ui/collection.h"
#include "../ui/font.h"
#include "../ui/input-text.h"
#include "../shell/power.h"
#include "strings.h"
#include "../ui/surface.h"
#include "tool-log.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { TASKS = 6, ID_BYTES = 96, PAGE_ROWS = 256, MAX_ROWS = 8192, BODY_LIMIT = 15*1024, ROW = 34, TOP = 58,
       DEBOUNCE_MS = 160, WAIT_MS = 6000 };
typedef char ToolName[ID_BYTES];
static unsigned last_nonce;
static struct {
  ToolName *rows, item;
  char ranks[TASKS+1];
  bool requesting_ranks, legacy;
  char draft[DESKTOP_EDIT_BYTES], query[DESKTOP_EDIT_BYTES];
  char *body, *params;
  struct ScrollBarInput list_scroll, detail_scroll;
  size_t count, selected, top, detail_top;
  uint64_t due, sent;
  unsigned nonce;
  int measured_width, extent;
  unsigned measured_locale, measured_font;
  bool open, editing, detail, pending, failed, more, appending, changed, copied;
} catalog;

static struct ControlRect back_box(void) { return (struct ControlRect){12,8,36,36}; }
static struct ControlRect action_box(int w) { return (struct ControlRect){w-50,8,38,36}; }
static struct ControlRect checkable_box(int w) { return (struct ControlRect){w-94,8,38,36}; }
static bool show_checkable(int w) { return !catalog.detail && !*catalog.draft && w >= 320; }
static struct ControlRect field_box(int w) {
  int right = (show_checkable(w) ? checkable_box(w) : action_box(w)).x-6;
  return (struct ControlRect){56,8,right-56,36};
}
static struct ControlRect list_retry_box(int h) {
  return (struct ControlRect){12,h-43,36,36};
}
static struct ListView list(int w,int h) {
  int bottom = h-(catalog.more ? 46 : 10);
  int top = TOP + (*catalog.ranks && bottom >= TOP+2*ROW ? ROW : 0);
  return list_view((struct ControlRect){12,top,w-42,bottom>top ? bottom-top : 0},ROW);
}
static struct ScrollBar list_bar(int w,int h) {
  struct ListView layout = list(w,h);
  return scroll_bar((struct ControlRect){w-27,layout.area.y,20,layout.area.h},
                    catalog.count,(size_t)layout.rows,catalog.top);
}
static int render_detail(int w,int y,int top,int bottom) {
  y = wrap(20,y,w-42,catalog.body,top,bottom,INK)+16;
  y = wrap(20,y,w-42,tr(T_tool_catalog_parameters),top,bottom,DIM)+6;
  return wrap(20,y,w-42,*catalog.params ? catalog.params : tr(T_tool_catalog_no_parameters),
              top,bottom,INK)+4;
}
static struct ScrollBar detail_bar(int w,int h) {
  unsigned locale = desktop_locale();
  unsigned font = linux_font_percent();
  if (catalog.body && (catalog.measured_width != w || catalog.measured_locale != locale ||
                       catalog.measured_font != font)) {
    catalog.extent = render_detail(w,0,1,0);
    catalog.measured_width = w;
    catalog.measured_locale = locale;
    catalog.measured_font = font;
  }
  int visible = h>TOP+10 ? h-TOP-10 : 0;
  return scroll_bar((struct ControlRect){w-27,TOP,20,visible},
                    (size_t)catalog.extent,(size_t)visible,catalog.detail_top);
}
static void clear_rows(void) {
  free(catalog.rows);
  catalog.rows = NULL;
  catalog.ranks[0] = 0;
  catalog.count = catalog.selected = catalog.top = 0;
  catalog.more = false;
  catalog.list_scroll = (struct ScrollBarInput){0};
}
static void clear_detail(void) {
  free(catalog.body);
  catalog.body = catalog.params = NULL;
  catalog.detail_top = 0;
  catalog.measured_width = catalog.extent = 0;
  catalog.copied = false;
  catalog.detail_scroll = (struct ScrollBarInput){0};
}
static void send_query(uint64_t now,bool append) {
  if (!catalog.open || screen_guard_active()) return;
  if (catalog.detail) clear_detail();
  if (++last_nonce == 0) ++last_nonce;
  catalog.nonce = last_nonce;
  catalog.appending = append;
  catalog.pending = true;
  catalog.failed = catalog.changed = false;
  catalog.sent = now;
  catalog.due = 0;
  char request[DESKTOP_EDIT_BYTES+ID_BYTES+48];
  catalog.requesting_ranks = !append && !catalog.detail && !catalog.legacy && strchr(catalog.query,'|');
  if (append)
    snprintf(request,sizeof request,"p\t%u\t%zu\t%s\t%s",catalog.nonce,catalog.count,
             catalog.rows[catalog.count-1],catalog.query);
  else
    snprintf(request,sizeof request,"%c\t%u\t%s",catalog.detail ? 'k' : catalog.requesting_ranks ? 'm' : 'c',catalog.nonce,
             catalog.detail ? catalog.item : catalog.query);
  send_frame(TOOL_LOG_FRAME,request);
  desktop_invalidate();
}
static void load_near_end(int w,int h) {
  if (catalog.detail || !catalog.more || catalog.pending || catalog.due || catalog.failed) return;
  size_t last = list_bar(w,h).last;
  if (catalog.top+2 >= last) send_query(hal.millis(),true);
}
bool tool_catalog_active(void) { return catalog.open; }
void tool_catalog_open(void) {
  catalog.open = catalog.editing = true;
  input_caret_reset();
  send_query(hal.millis(),false);
}
void tool_catalog_close(void) {
  if (catalog.editing) desktop_discard_input();
  clear_rows();
  clear_detail();
  memset(&catalog,0,sizeof catalog);
  desktop_invalidate();
}
char *tool_catalog_editor(void) { return catalog.editing ? catalog.draft : NULL; }
bool tool_catalog_find(void) {
  if (catalog.detail) return false;
  catalog.editing = true;
  input_caret_reset();
  desktop_invalidate();
  return true;
}
bool tool_catalog_input_hit(int x,int y,int w) {
  return !catalog.detail && control_contains(field_box(w),x,y) && tool_catalog_find();
}
static void update_query(uint64_t now) {
  if (!strcmp(catalog.draft,catalog.query)) return;
  strcpy(catalog.query,catalog.draft);
  clear_rows();
  catalog.pending = catalog.failed = catalog.appending = catalog.changed = false;
  catalog.due = now+DEBOUNCE_MS;
  desktop_invalidate();
}
// 只比對選取列，不遍歷或再次載入整份目錄。保留複合查詢及尚未送出的編輯。
static bool id_prefix(const char *query,const char *id) {
  while (*query) {
    if (!*id) return false;
    unsigned c = next_unicode(&query);
    if (c >= 0xff01 && c <= 0xff5e) c -= 0xfee0;
    if (c >= 'A' && c <= 'Z') c += 'a'-'A';
    if (c != (unsigned char)*id++) return false;
  }
  return *id != 0;
}
static bool can_complete(struct ListView layout) {
  if (!catalog.editing || !*catalog.draft || catalog.detail || catalog.failed ||
      (catalog.pending && !catalog.appending) || catalog.selected >= catalog.count ||
      catalog.selected < catalog.top || catalog.selected-catalog.top >= (size_t)layout.rows ||
      strcmp(catalog.draft,catalog.query) || desktop_input_composing()) return false;
  const char *id = catalog.rows[catalog.selected];
  return id_prefix(catalog.draft,id) || id_prefix(catalog.draft,strchr(id,'.')+1);
}
static struct ControlRect completion_box(struct ControlRect row) {
  return (struct ControlRect){row.x+row.w-78,row.y+5,row.w>=172 ? 44 : 0,24};
}
static void complete_selection(void) {
  _Static_assert(ID_BYTES <= DESKTOP_EDIT_BYTES,"tool id capacity");
  strcpy(catalog.draft,catalog.rows[catalog.selected]);
  input_caret_reset();
  uint64_t now = hal.millis();
  update_query(now);
  send_query(now,false);
}
void tool_catalog_end_search(void) {
  if (!catalog.editing) return;
  desktop_commit_input();
  catalog.editing = false;
  uint64_t now = hal.millis();
  update_query(now);
  if (catalog.due) send_query(now,false);
  desktop_invalidate();
}
static void open_detail(size_t index) {
  if (index >= catalog.count) return;
  tool_catalog_end_search();
  if (index >= catalog.count) return;
  catalog.selected = index;
  strcpy(catalog.item,catalog.rows[index]);
  catalog.detail = true;
  catalog.list_scroll.dragging = false;
  send_query(hal.millis(),false);
}
static void back(void) {
  if (catalog.detail) {
    clear_detail();
    catalog.detail = catalog.pending = catalog.failed = false;
  } else tool_catalog_close();
  desktop_invalidate();
}
bool tool_catalog_copy(bool down) {
  if (!catalog.detail || !catalog.body) return false;
  if (down) {
    char command[ID_BYTES+40];
    snprintf(command,sizeof command,"agenticos --find-tools %s --json",catalog.item);
    clipboard_copy(command);
    catalog.copied = true;
    desktop_invalidate();
  }
  return true;
}

static bool number(const char *text,char **end,unsigned long *value) {
  if (*text < '0' || *text > '9') return false;
  errno = 0;
  *value = strtoul(text,end,10);
  return errno != ERANGE;
}
static bool valid_id(const char *name,size_t length) {
  if (!length || length >= ID_BYTES) return false;
  size_t prefix = length>4 && !memcmp(name,"cli.",4) ? 4 :
                  length>8 && !memcmp(name,"desktop.",8) ? 8 :
                  length>7 && !memcmp(name,"system.",7) ? 7 : 0;
  if (!prefix || name[prefix] < 'a' || name[prefix] > 'z') return false;
  for (size_t i = prefix+1;i < length;++i) {
    unsigned char c = name[i];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')) return false;
  }
  return true;
}
static bool read_list(const char *text,bool append) {
  char *end;
  unsigned long count;
  size_t first = append ? catalog.count : 0;
  if (!number(text,&end,&count) || *end++ != '\t' || count > PAGE_ROWS || count > MAX_ROWS-first ||
      (*end != '0' && *end != '1')) return false;
  bool more = *end++ == '1';
  char ranks[TASKS+1] = {0};
  if (*end == '\t' && !append && catalog.requesting_ranks) {
    ++end;
    size_t n = 0;
    while (*end >= '0' && *end <= '0'+TASKS) {
      if (n == TASKS || (unsigned long)(*end-'0') > count) return false;
      ranks[n++] = *end++;
    }
    if (!n) return false;
  }
  if (*end != '\n') return false;
  if (more && (!count || first+count == MAX_ROWS)) return false;
  ToolName *rows = count ? calloc((size_t)count,sizeof *rows) : NULL;
  if (count && !rows) return false;
  text = end+1;
  for (size_t i = 0; i < count; ++i) {
    const char *line = strchr(text,'\n');
    if (!line || !valid_id(text,(size_t)(line-text))) { free(rows); return false; }
    memcpy(rows[i],text,(size_t)(line-text));
    text = line+1;
  }
  if (*text) { free(rows); return false; }
  if (append) {
    if (count) {
      ToolName *joined = realloc(catalog.rows,(first+count)*sizeof *joined);
      if (!joined) { free(rows); return false; }
      memcpy(joined+first,rows,count*sizeof *joined);
      catalog.rows = joined;
    }
    free(rows);
  } else {
    clear_rows();
    catalog.rows = rows;
    strcpy(catalog.ranks,ranks);
  }
  catalog.count = first+count;
  catalog.more = more;
  return true;
}
static bool read_detail(const char *text) {
  const char *header = strchr(text,'\n');
  if (!header || (size_t)(header-text) != strlen(catalog.item) ||
      memcmp(text,catalog.item,(size_t)(header-text))) return false;
  const char *body = header+1, *params = strchr(body,'\n');
  if (!params || params == body || strlen(body) > BODY_LIMIT) return false;
  char *copy = strdup(body);
  if (!copy) return false;
  clear_detail();
  catalog.body = copy;
  catalog.params = copy+(params-body)+1;
  catalog.params[-1] = 0;
  return true;
}
bool tool_catalog_frame(const char *text) {
  bool detail = *text == 'k';
  bool append = *text == 'p';
  if ((!detail && !append && *text != 'c') || text[1] != '\t') return false;
  if (catalog.open && !catalog.detail) update_query(hal.millis());
  char *end;
  unsigned long nonce;
  if (!catalog.open || !catalog.pending || catalog.detail != detail || catalog.appending != append ||
      !number(text+2,&end,&nonce) || *end != '\t' || nonce != catalog.nonce) return true;
  catalog.changed = append && !strcmp(end+1,"!\n");
  catalog.failed = catalog.changed || !(detail ? read_detail(end+1) : read_list(end+1,append));
  catalog.pending = false;
  if (!catalog.failed) catalog.appending = false;
  desktop_invalidate();
  return true;
}

typedef char TaskLabel[TASKS*2];
static int task_label(size_t rank,TaskLabel label) {
  int length = 0, width = 0;
  for (int i = 0; catalog.ranks[i]; ++i) {
    if ((size_t)(catalog.ranks[i]-'0') != rank) continue;
    if (length) {
      label[length++] = ',';
      width += linux_font_advance(',');
    }
    label[length++] = '1'+i;
    width += linux_font_advance('1'+i);
  }
  label[length] = 0;
  return width;
}
static void task_summary(int w) {
  TaskLabel missing;
  char line[256];
  if (task_label(0,missing))
    snprintf(line,sizeof line,"%s  %s",tr(T_tool_catalog_missing),missing);
  else
    snprintf(line,sizeof line,"%s",tr(T_tool_catalog_matched));
  row_label(18,TOP,w-36,ROW,line,DIM,1,false);
}
void tool_catalog_draw(int w,int h) {
  control_icon_action(back_box(),IC_BACK,T_back,false);
  struct ControlRect action = action_box(w);
  if (catalog.detail) {
    row_label(56,8,action.x-62,36,catalog.item,INK,1,false);
    if (catalog.body)
      control_icon_action(action,catalog.copied ? IC_CHECK : IC_CONSOLE,
                         catalog.copied ? T_tool_log_command_copied : T_tool_log_command_copy,false);
  } else {
    struct ControlRect field = field_box(w);
    bool focused = catalog.editing && window_focus() == WIN_TOOL_LOG;
    control_field(field.x,field.y,field.w,field.h,focused);
    linux_icon(IC_SEARCH,field.x+9,field.y+9,18,DIM,0);
    if (show_checkable(w)) control_icon_action(checkable_box(w),IC_CHECK,T_tool_catalog_checkable,false);
    if (*catalog.draft) control_icon_action(action,IC_CLOSE,T_hint_clear_search,false);
    else control_icon_action(action,IC_SHUFFLE,T_tool_catalog_transformable,false);
    input_draw_line(field.x+34,field.y+10,field.x+field.w-8,catalog.draft,tr(T_tool_catalog_search),focused);
  }
  if (h < TOP+36) return;
  if (catalog.due || (catalog.pending && !catalog.appending)) {
    linux_activity(18,TOP+9,ACCENT);
    row_label(43,TOP,w-61,34,tr(T_quick_launch_loading),DIM,1,false);
  } else if (catalog.failed && !catalog.appending) {
    struct ControlRect retry = {12,TOP,36,36};
    control_icon_action(retry,IC_RELOAD,T_hardware_refresh,false);
    row_label(56,TOP,w-72,36,tr(T_tool_catalog_failed),DIM,1,false);
  } else if (catalog.detail && catalog.body) {
    struct ScrollBar bar = detail_bar(w,h);
    if (catalog.detail_top>bar.last) catalog.detail_top = bar.last;
    render_detail(w,TOP-(int)catalog.detail_top,TOP,h-10);
    scroll_bar_draw(bar,&catalog.detail_scroll);
  } else if (!catalog.count) {
    if (*catalog.ranks) task_summary(w);
    else row_label(18,TOP,w-36,36,tr(T_quick_launch_empty),DIM,1,false);
  } else {
    struct ListView layout = list(w,h);
    struct ScrollBar bar = list_bar(w,h);
    if (layout.area.y > TOP) task_summary(w);
    if (catalog.top > bar.last) catalog.top = bar.last;
    for (int i = 0; i < layout.rows && catalog.top+(size_t)i < catalog.count; ++i) {
      size_t index = catalog.top+(size_t)i;
      struct ControlRect row = list_view_row(layout,i);
      list_view_row_draw(row,index == catalog.selected,(index&1) != 0);
      TaskLabel label;
      int width = index < TASKS ? task_label(index+1,label) : 0;
      int inset = 0;
      if (width && row.w >= width+80) {
        inset = width+12;
        row_label(row.x+8,row.y,width+4,row.h,label,ACCENT,1,false);
      }
      int available = row.w-40-inset;
      if (index == catalog.selected && can_complete(layout)) {
        struct ControlRect tab = completion_box(row);
        if (tab.w) {
          control_face(tab.x,tab.y,tab.w,tab.h,false);
          row_label_pixels(tab.x,tab.y,tab.w,tab.h,"Tab",ACCENT,14,true);
          available -= tab.w+8;
        }
      }
      row_label(row.x+8+inset,row.y,available,row.h,catalog.rows[index],INK,1,false);
      linux_icon(IC_FORWARD,row.x+row.w-26,row.y+8,18,ACCENT,0);
    }
    scroll_bar_draw(bar,&catalog.list_scroll);
    if (catalog.more) {
      struct ControlRect footer = list_retry_box(h);
      if (catalog.appending && catalog.pending) {
        linux_activity(18,footer.y+10,ACCENT);
        row_label(43,footer.y,w-61,36,tr(T_quick_launch_loading),DIM,1,false);
      } else if (catalog.appending && catalog.failed) {
        control_icon_action(footer,IC_RELOAD,T_hardware_refresh,false);
        row_label(56,footer.y,w-72,36,tr(catalog.changed ? T_tool_catalog_changed : T_tool_catalog_failed),DIM,1,false);
      } else row_label(18,footer.y,w-36,36,tr(T_tool_catalog_more),DIM,1,false);
    }
  }
}
void tool_catalog_tap(int x,int y,int w,int h) {
  if (control_contains(back_box(),x,y)) { back(); return; }
  bool action_visible = !catalog.detail || catalog.body != NULL;
  bool checkable = show_checkable(w) && control_contains(checkable_box(w),x,y);
  if (checkable || (action_visible && control_contains(action_box(w),x,y))) {
    if (catalog.detail) tool_catalog_copy(true);
    else {
      desktop_discard_input();
      if (*catalog.draft) catalog.draft[0] = 0;
      else {
        strcpy(catalog.draft,checkable ? "is:checkable " : "is:transformable ");
        tool_catalog_find();
      }
      update_query(hal.millis());
      send_query(hal.millis(),false);
    }
    return;
  }
  struct ControlRect retry = catalog.appending ? list_retry_box(h) : (struct ControlRect){12,TOP,36,36};
  if (catalog.failed && control_contains(retry,x,y)) {
    send_query(hal.millis(),catalog.appending && !catalog.changed);
  } else if ((catalog.pending && !catalog.appending) || catalog.due) {
    tool_catalog_input_hit(x,y,w);
  } else if (catalog.detail) {
    if (scroll_bar_press(detail_bar(w,h),&catalog.detail_scroll,x,y,hal.millis(),&catalog.detail_top))
      desktop_invalidate();
  } else if (!tool_catalog_input_hit(x,y,w)) {
    if (scroll_bar_press(list_bar(w,h),&catalog.list_scroll,x,y,hal.millis(),&catalog.top)) {
      load_near_end(w,h);
      desktop_invalidate();
      return;
    }
    struct ListView layout = list(w,h);
    int row = list_view_hit(layout,x,y);
    if (row < 0) return;
    size_t index = catalog.top+(size_t)row;
    if (index == catalog.selected && can_complete(layout) &&
        control_contains(completion_box(list_view_row(layout,row)),x,y)) complete_selection();
    else open_detail(index);
  }
}
void tool_catalog_scroll(int lines,int w,int h) {
  struct ScrollBar bar = catalog.detail ? detail_bar(w,h) : list_bar(w,h);
  size_t *top = catalog.detail ? &catalog.detail_top : &catalog.top;
  *top = scroll_step(*top,bar.last,catalog.detail ? lines*28 : lines);
  if (lines > 0) load_near_end(w,h);
  scroll_bar_show(catalog.detail ? &catalog.detail_scroll : &catalog.list_scroll,hal.millis());
  desktop_invalidate();
}
bool tool_catalog_key(unsigned key,bool down,int w,int h) {
  if (!down) return true;
  if (key == KEY_F5) {
    uint64_t now = hal.millis();
    if (!catalog.detail) update_query(now);
    send_query(now,false);
    return true;
  }
  bool navigate = (key == KEY_UP || key == KEY_DOWN) && catalog.count &&
                  !strcmp(catalog.query,catalog.draft) && !desktop_input_composing();
  if (catalog.editing && !navigate) {
    if (key == KEY_TAB && can_complete(list(w,h))) {
      complete_selection();
      return true;
    }
    if (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_TAB) tool_catalog_end_search();
    else if (key == KEY_ESCAPE) {
      desktop_discard_input();
      tool_catalog_end_search();
    } else return false;
    return true;
  }
  if (key == KEY_ESCAPE) { back(); return true; }
  if ((catalog.pending && !catalog.appending) || catalog.due) return true;
  if (catalog.detail) {
    int lines = h>TOP ? (h-TOP)/28 : 1;
    if (key == KEY_UP || key == KEY_DOWN) tool_catalog_scroll(key == KEY_UP ? -1 : 1,w,h);
    if (key == KEY_PAGEUP || key == KEY_PAGEDOWN) tool_catalog_scroll(key == KEY_PAGEUP ? -lines : lines,w,h);
    if (key == KEY_HOME || key == KEY_END) {
      catalog.detail_top = key == KEY_HOME ? 0 : detail_bar(w,h).last;
      desktop_invalidate();
    }
    if (catalog.failed && (key == KEY_ENTER || key == KEY_KP_ENTER)) send_query(hal.millis(),false);
  } else if (key == KEY_TAB) tool_catalog_find();
  else if (key == KEY_ENTER || key == KEY_KP_ENTER) {
    if (catalog.failed) send_query(hal.millis(),catalog.appending && !catalog.changed);
    else open_detail(catalog.selected);
  } else if (catalog.count) {
    int page = list(w,h).rows;
    size_t last = catalog.count-1;
    switch (key) {
    case KEY_UP: catalog.selected = scroll_step(catalog.selected,last,-1); break;
    case KEY_DOWN: catalog.selected = scroll_step(catalog.selected,last,1); break;
    case KEY_PAGEUP: catalog.selected = scroll_step(catalog.selected,last,-page); break;
    case KEY_PAGEDOWN: catalog.selected = scroll_step(catalog.selected,last,page); break;
    case KEY_HOME: catalog.selected = 0; break;
    case KEY_END: catalog.selected = last; break;
    default: return true;
    }
    if (catalog.selected < catalog.top) catalog.top = catalog.selected;
    else if (page>0 && catalog.selected-catalog.top >= (size_t)page) catalog.top = catalog.selected-(size_t)page+1;
    if (key == KEY_DOWN || key == KEY_PAGEDOWN || key == KEY_END) load_near_end(w,h);
    scroll_bar_show(&catalog.list_scroll,hal.millis());
    desktop_invalidate();
  }
  return true;
}
bool tool_catalog_motion(int y,bool down,int w,int h) {
  struct ScrollBarInput *input = catalog.detail ? &catalog.detail_scroll : &catalog.list_scroll;
  if (!input->dragging) return false;
  struct ScrollBar bar = catalog.detail ? detail_bar(w,h) : list_bar(w,h);
  size_t *top = catalog.detail ? &catalog.detail_top : &catalog.top;
  if (scroll_bar_motion(bar,input,y,down,hal.millis(),top)) {
    load_near_end(w,h);
    desktop_invalidate();
  }
  return true;
}
void tool_catalog_hover(int x,int y,int w,int h) {
  struct ScrollBar bar = catalog.detail ? detail_bar(w,h) : list_bar(w,h);
  struct ScrollBarInput *input = catalog.detail ? &catalog.detail_scroll : &catalog.list_scroll;
  if (scroll_bar_hover(bar,input,x,y,hal.millis())) desktop_invalidate();
}
void tool_catalog_tick(uint64_t now) {
  if (!catalog.open || screen_guard_active()) return;
  if (!catalog.detail) update_query(now);
  if (catalog.due && now >= catalog.due) send_query(now,false);
  if (catalog.pending && now >= catalog.sent && now-catalog.sent >= WAIT_MS) {
    if (catalog.requesting_ranks) {
      catalog.legacy = true;
      send_query(now,false);
      return;
    }
    catalog.pending = false;
    catalog.failed = true;
    desktop_invalidate();
  }
  bool list_expired = scroll_bar_tick(&catalog.list_scroll,now);
  bool detail_expired = scroll_bar_tick(&catalog.detail_scroll,now);
  if (list_expired || detail_expired) desktop_invalidate();
}
