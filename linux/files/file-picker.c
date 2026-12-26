#define _GNU_SOURCE
#include "file-picker.h"
#include "../apps/app-review.h"
#include "../ui/collection.h"
#include "file-wire.h"
#include "../ui/input-text.h"
#include "../monitor/monitor-view.h"
#include "strings.h"
#include "../ui/surface.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { PAGE = 24, ROW = 34, BODY_TOP = 100, OUTPUT_BYTES = 64 * 1024, NAME_BYTES = 256 };
enum Request { NO_REQUEST, LIST_DIRECTORY, ACCEPT_CHOICE };
enum Mode { OPEN_PATH, OPEN_PACKAGE, SAVE_PATH, OPEN_MANY };
enum Focus { HOME_BUTTON, PARENT_BUTTON, ADDRESS_FIELD, NAME_FIELD, FILE_LIST,
             HIDDEN_BUTTON, CANCEL_BUTTON, CHOOSE_BUTTON, FOCUS_COUNT };
struct Item {
  char name[NAME_BYTES], label[768];
  bool folder;
};
static struct {
  enum WinId owner;
  FilePickerChoice chosen;
  FilePickerChoices chosen_many;
  void *context;
  void (*release)(void *);
  struct Item items[PAGE];
  char names[FILE_PICKER_CHOICE_LIMIT][NAME_BYTES];
  char directory[PATH_MAX], display[PATH_MAX*3], pending[PATH_MAX];
  char input[DESKTOP_EDIT_BYTES], name[DESKTOP_EDIT_BYTES], attempted_name[DESKTOP_EDIT_BYTES];
  char suggested[256], filter[65], output[OUTPUT_BYTES];
  size_t start, total, top, goal, cursor, next_cursor, bytes, selected, limit;
  int count, stream;
  pid_t worker;
  unsigned notice, title;
  bool hidden, cancelled, deferred, name_error;
  enum Mode mode;
  enum Focus focus;
  enum Request request;
  struct ScrollBarInput scroll;
  uint64_t clicked;
} picker = {.stream=-1,.cursor=SIZE_MAX,.next_cursor=SIZE_MAX};

static bool folders_only(void) { return picker.filter[0] == '/'; }
static bool busy(void) { return picker.worker > 0; }
static bool saving(void) { return picker.mode == SAVE_PATH; }
static bool multiple(void) { return picker.mode == OPEN_MANY; }
static bool can_go_parent(void) { return *picker.directory && strcmp(picker.directory,"/"); }
static int body_top(void) { return BODY_TOP+(saving() ? 48 : 0); }
const char *file_picker_title(void) {
  return tr(picker.title ? picker.title : multiple() ? T_picker_many_title : T_picker_title);
}
static struct ListView rows(int w,int h) {
  int top = body_top();
  int area = h-top-84;
  if (area > PAGE*ROW) area = PAGE*ROW;
  return list_view((struct ControlRect){18,top+5,w-55,area},ROW);
}
static struct ScrollBar scrollbar(int w,int h) {
  struct ListView list = rows(w,h);
  return scroll_bar((struct ControlRect){w-34,list.area.y,18,list.area.h},picker.total,
                    (size_t)list.rows,picker.top);
}
static struct Item *item_at(size_t index) {
  return index >= picker.start && index-picker.start < (size_t)picker.count
      ? &picker.items[index-picker.start] : NULL;
}
static void close_stream(void) {
  if (picker.stream >= 0) close(picker.stream);
  picker.stream = -1;
}
static bool path_join(char out[PATH_MAX],const char *name) {
  int size = snprintf(out,PATH_MAX,"%s%s%s",picker.directory,
                      !strcmp(picker.directory,"/") ? "" : "/",name);
  if (size > 0 && size < PATH_MAX) return true;
  picker.notice = T_files_invalid;
  desktop_invalidate();
  return false;
}

static void begin(enum Request request,const char *path,size_t offset) {
  if (busy()) return;
  char number[32];
  snprintf(number,sizeof number,"%zu",offset);
  char *args[7+FILE_PICKER_CHOICE_LIMIT] = {"agenticos","--files","--ui",NULL,(char *)path};
  if (request == LIST_DIRECTORY) {
    args[3] = "picker-list";
    args[5] = number;
    args[6] = picker.filter;
    args[7] = picker.hidden ? "show" : "hide";
  } else if (saving()) {
    args[3] = "picker-destination";
    args[5] = *picker.name ? picker.name : picker.suggested;
    snprintf(picker.attempted_name,sizeof picker.attempted_name,"%s",args[5]);
  } else if (multiple() && picker.selected > 1) {
    args[3] = "picker-accept-many";
    args[5] = picker.filter;
    for (size_t i = 0; i < picker.selected; ++i) args[6+i] = picker.names[i];
  } else {
    args[3] = picker.mode == OPEN_PACKAGE ? "app-info" : "picker-accept";
    if (picker.mode != OPEN_PACKAGE) args[5] = picker.filter;
  }
  if (file_picker_editor()) picker.focus = FILE_LIST;
  picker.notice = 0;
  picker.name_error = false;
  picker.bytes = 0;
  picker.clicked = 0;
  picker.request = request;
  picker.worker = desktop_start_helper("/opt/agenticos/agenticos",args,&picker.stream,false);
  if (!busy()) {
    picker.notice = T_files_io;
    picker.request = NO_REQUEST;
  } else {
    shutdown(picker.stream,SHUT_WR);
    if (fcntl(picker.stream,F_SETFL,O_NONBLOCK) < 0) {
      close_stream();
      kill(picker.worker,SIGTERM);
    }
  }
  desktop_invalidate();
}

static void change_directory(const char *path) {
  picker.goal = 0;
  picker.next_cursor = SIZE_MAX;
  begin(LIST_DIRECTORY,path,0);
}
static void open_picker(enum WinId owner,const char *directory,const char *extensions,
                        FilePickerChoice chosen,FilePickerChoices chosen_many,void *context,
                        enum Mode mode,const char *suggested,unsigned title,size_t limit,
                        void (*release)(void *)) {
  // 對話是桌面的一部分，沒有可供 window_get 查詢的視窗。
  bool desktop = owner == WIN_NONE && mode == OPEN_PATH && chosen && extensions;
  if ((!chosen && !chosen_many && mode != OPEN_PACKAGE) || (!desktop &&
      ((unsigned)owner >= WIN_COUNT || owner == WIN_FILE_PICKER || !window_get(owner)->open))) {
    if (release) release(context);
    return;
  }
  if (window_get(WIN_FILE_PICKER)->open) window_close(WIN_FILE_PICKER);
  picker.owner = owner;
  picker.chosen = chosen;
  picker.chosen_many = chosen_many;
  picker.context = context;
  picker.release = release;
  picker.mode = mode;
  picker.title = title;
  picker.directory[0] = picker.display[0] = picker.input[0] = 0;
  picker.start = picker.total = picker.top = 0;
  picker.cursor = SIZE_MAX;
  picker.count = 0;
  picker.selected = 0;
  picker.limit = limit;
  picker.name[0] = 0;
  picker.focus = FILE_LIST;
  picker.hidden = false;
  picker.scroll = (struct ScrollBarInput){0};
  picker.notice = 0;
  picker.name_error = false;
  snprintf(picker.filter,sizeof picker.filter,"%s",extensions ? extensions : "/");
  snprintf(picker.suggested,sizeof picker.suggested,"%s",suggested ? suggested : "");
  snprintf(picker.pending,sizeof picker.pending,"%s",directory && *directory ? directory : ".");
  window_open(WIN_FILE_PICKER);
  picker.deferred = busy();
  if (!picker.deferred) change_directory(picker.pending);
}
void file_picker_open(enum WinId owner,const char *directory,const char *extensions,
                      FilePickerChoice chosen,void *context) {
  open_picker(owner,directory,extensions,chosen,NULL,context,OPEN_PATH,NULL,0,0,NULL);
}
void file_picker_open_folder(enum WinId owner,const char *directory,unsigned title,
                             FilePickerChoice chosen,void *context,void (*release)(void *)) {
  open_picker(owner,directory,NULL,chosen,NULL,context,OPEN_PATH,NULL,title,0,release);
}
void file_picker_open_many(enum WinId owner,const char *directory,const char *extensions,
                           size_t limit,FilePickerChoices chosen,void *context) {
  if (chosen && extensions && limit && limit <= FILE_PICKER_CHOICE_LIMIT)
    open_picker(owner,directory,extensions,NULL,chosen,context,OPEN_MANY,NULL,0,limit,NULL);
}
void file_picker_open_app(enum WinId owner,const char *directory) {
  open_picker(owner,directory,"aosapp",NULL,NULL,NULL,OPEN_PACKAGE,NULL,0,0,NULL);
}
void file_picker_save(enum WinId owner,const char *directory,const char *suggested,unsigned title,
                      FilePickerChoice chosen,void *context) {
  open_picker(owner,directory,"*",chosen,NULL,context,SAVE_PATH,suggested,title,0,NULL);
}
bool file_picker_belongs_to(enum WinId owner) {
  return (picker.chosen || picker.chosen_many || picker.mode == OPEN_PACKAGE) && picker.owner == owner;
}
void file_picker_window_closed(enum WinId window) {
  if (window != WIN_FILE_PICKER) {
    if (file_picker_belongs_to(window)) window_close(WIN_FILE_PICKER);
    return;
  }
  if (file_picker_editor() && window_focus() == WIN_FILE_PICKER) desktop_discard_input();
  picker.chosen = NULL;
  picker.chosen_many = NULL;
  if (picker.release) picker.release(picker.context);
  picker.context = NULL;
  picker.release = NULL;
  picker.title = 0;
  picker.selected = 0;
  picker.mode = OPEN_PATH;
  picker.focus = FILE_LIST;
  picker.deferred = false;
  picker.scroll = (struct ScrollBarInput){0};
  if (busy()) {
    picker.cancelled = true;
    close_stream();
    kill(picker.worker,SIGTERM);
  }
}

static bool number(const char *value,size_t *out) {
  if (!value || *value < '0' || *value > '9') return false;
  char *end;
  errno = 0;
  unsigned long long n = strtoull(value,&end,10);
  if (errno || *end || n > SIZE_MAX) return false;
  *out = (size_t)n;
  return true;
}
static bool receive_listing(char *header,char *body) {
  char *path = strsep(&header,"\t"), *begin_at = strsep(&header,"\t"), *entries = strsep(&header,"\t");
  size_t first, total;
  char directory[PATH_MAX];
  if (!header || strlen(header) >= sizeof picker.display ||
      !file_wire_decode_path(path,directory,sizeof directory) || directory[0] != '/' ||
      !number(begin_at,&first) || !number(entries,&total) || first > total) return false;
  struct Item items[PAGE];
  int count = 0;
  while (body && *body && count < PAGE) {
    char *line = strsep(&body,"\n"), *kind = strsep(&line,"\t");
    (void)strsep(&line,"\t"); /* 使用共用的檔案清單格式，略過大小欄。 */
    char *name = strsep(&line,"\t");
    struct Item *item = &items[count];
    if (!line || !kind || (strcmp(kind,"d") && strcmp(kind,"f")) ||
        !name || !file_wire_decode_path(name,item->name,sizeof item->name) ||
        strchr(item->name,'/') || !strcmp(item->name,".") || !strcmp(item->name,"..") ||
        strlen(line) >= sizeof item->label) return false;
    item->folder = kind[0] == 'd';
    strcpy(item->label,line);
    ++count;
  }
  if ((body && *body) || (size_t)count > total-first) return false;
  memcpy(picker.items,items,(size_t)count*sizeof items[0]);
  bool first_directory = !*picker.directory;
  if (strcmp(picker.directory,directory)) picker.selected = 0;
  strcpy(picker.directory,directory);
  strcpy(picker.display,header);
  picker.start = first;
  picker.total = total;
  picker.count = count;
  picker.top = picker.goal >= first && picker.goal-first < (size_t)count ? picker.goal : first;
  picker.cursor = picker.next_cursor;
  if (!item_at(picker.cursor)) picker.cursor = SIZE_MAX;
  if (saving() && first_directory) {
    picker.focus = NAME_FIELD;
    input_caret_reset();
  } else if (picker.focus == PARENT_BUTTON && !can_go_parent()) {
    picker.focus = HOME_BUTTON;
  }
  scroll_bar_show(&picker.scroll,hal.millis());
  return true;
}

static unsigned error_label(const char *code,enum Request request) {
  if (!strcmp(code,"permission")) return T_files_permission;
  if (!strcmp(code,"missing")) return T_files_missing;
  if (!strcmp(code,"not_directory")) return T_files_not_directory;
  if (!strcmp(code,"invalid")) return T_files_invalid;
  if (!strcmp(code,"exists")) return T_files_exists;
  if (!strcmp(code,"app_manifest_changed")) return T_app_review_changed;
  if (request == ACCEPT_CHOICE && picker.mode == OPEN_PACKAGE && !strcmp(code,"app_manifest_invalid")) return T_app_error;
  if (!strcmp(code,"app_manifest_limit")) return T_app_review_limit;
  return T_files_io;
}
static void finish_choice(const char *value) {
  FilePickerChoice chosen = picker.chosen;
  enum WinId owner = picker.owner;
  void *context = picker.context;
  void (*release)(void *) = picker.release;
  picker.release = NULL;
  window_close(WIN_FILE_PICKER);
  if (owner == WIN_NONE) {
    chosen(value,context);
  } else if (window_get(owner)->open) {
    window_open(owner);
    chosen(value,context);
  }
  if (release) release(context);
}
static void finish_choices(void) {
  FilePickerChoices chosen = picker.chosen_many;
  enum WinId owner = picker.owner;
  void *context = picker.context;
  const size_t count = picker.selected;
  const char *names[FILE_PICKER_CHOICE_LIMIT];
  char copies[FILE_PICKER_CHOICE_LIMIT][NAME_BYTES], directory[PATH_MAX];
  strcpy(directory,picker.directory);
  for (size_t i = 0; i < count; ++i) {
    strcpy(copies[i],picker.names[i]);
    names[i] = copies[i];
  }
  window_close(WIN_FILE_PICKER);
  if (window_get(owner)->open) {
    window_open(owner);
    chosen(directory,names,count,context);
  }
}
int file_picker_fd(void) { return picker.stream; }
bool file_picker_reap_pending(void) { return busy() && picker.stream < 0; }
void file_picker_poll(void) {
  if (!busy()) return;
  if (picker.stream >= 0) {
    size_t room = sizeof picker.output-picker.bytes-1;
    if (!room) {
      picker.bytes = 0;
      close_stream();
      kill(picker.worker,SIGTERM);
    } else {
      ssize_t n = read(picker.stream,picker.output+picker.bytes,room);
      if (n > 0) { picker.bytes += (size_t)n; return; }
      if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return;
      if (n < 0) picker.bytes = 0;
      close_stream();
    }
  }
  int status;
  pid_t waited = waitpid(picker.worker,&status,WNOHANG);
  if (!waited || (waited < 0 && errno == EINTR)) return;
  picker.worker = 0;
  enum Request request = picker.request;
  picker.request = NO_REQUEST;
  if (picker.cancelled) {
    picker.cancelled = false;
    if (picker.deferred) {
      picker.deferred = false;
      change_directory(picker.pending);
    }
    return;
  }
  if (!picker.chosen && !picker.chosen_many && picker.mode != OPEN_PACKAGE) return;
  picker.output[picker.bytes] = 0;
  char *body = picker.output, *header = strsep(&body,"\n");
  picker.notice = T_files_io;
  if (waited > 0 && WIFEXITED(status) && !WEXITSTATUS(status)) {
    if (!strncmp(header,"E\t",2)) picker.notice = error_label(header+2,request);
    else if (request == LIST_DIRECTORY && !strncmp(header,"L\t",2) &&
             receive_listing(header+2,body)) picker.notice = 0;
    else if (request == ACCEPT_CHOICE && multiple() && picker.selected > 1 && !strcmp(header,"K")) {
      finish_choices();
      return;
    } else if (request == ACCEPT_CHOICE && picker.mode == OPEN_PACKAGE && !strncmp(header,"A\t",2) &&
             app_review_offer(header+2,body)) {
      window_close(WIN_FILE_PICKER);
      return;
    } else if (request == ACCEPT_CHOICE && picker.mode != OPEN_PACKAGE && !strncmp(header,"K\t",2)) {
      char path[PATH_MAX];
      if (file_wire_decode_path(header+2,path,sizeof path) && path[0] == '/') {
        if (multiple()) {
          char expected[PATH_MAX];
          if (picker.selected == 1 && path_join(expected,picker.names[0]) && !strcmp(expected,path)) {
            finish_choices();
            return;
          }
        } else {
          finish_choice(path);
          return;
        }
      }
    }
  }
  if (saving() && request == ACCEPT_CHOICE) {
    picker.name_error = true;
    picker.focus = NAME_FIELD;
    input_caret_reset();
  }
  desktop_invalidate();
}

static struct ControlRect address(int w) { return (struct ControlRect){14,54,w-76,34}; }
static struct ControlRect address_go(int w) { return (struct ControlRect){w-54,53,40,36}; }
static struct ControlRect name_box(int w) { return (struct ControlRect){102,101,w-116,34}; }
char *file_picker_editor(void) {
  if (picker.focus == NAME_FIELD) return picker.name;
  if (picker.focus == ADDRESS_FIELD) return picker.input;
  return NULL;
}
static bool focus_control(enum Focus focus) {
  if (busy()) return false;
  if (picker.focus == focus) return true;
  if (file_picker_editor()) desktop_discard_input();
  if (focus == ADDRESS_FIELD) {
    size_t length = strlen(picker.directory);
    if (length < sizeof picker.input) memcpy(picker.input,picker.directory,length+1);
    else picker.input[0] = 0;
  }
  picker.focus = focus;
  if (file_picker_editor()) input_caret_reset();
  desktop_invalidate();
  return true;
}
bool file_picker_focus_input(int x,int y,int w) {
  if (saving() && control_contains(name_box(w),x,y)) return focus_control(NAME_FIELD);
  return control_contains(address(w),x,y) && focus_control(ADDRESS_FIELD);
}
static void submit_address(void) {
  if (picker.focus != ADDRESS_FIELD || desktop_commit_input()) return;
  if (*picker.input && picker.input[0] != '/') {
    picker.name_error = false;
    picker.notice = T_files_invalid;
    desktop_invalidate();
    return;
  }
  change_directory(*picker.input ? picker.input : ".");
}

static void show_top(size_t top,size_t cursor,int visible) {
  if (busy()) return;
  picker.goal = top;
  picker.next_cursor = cursor;
  size_t remaining = top < picker.total ? picker.total-top : 0;
  size_t span = (size_t)visible < remaining ? (size_t)visible : remaining;
  if (span && (!item_at(top) || !item_at(top+span-1))) {
    size_t margin = (PAGE-(size_t)visible)/2;
    begin(LIST_DIRECTORY,picker.directory,top > margin ? top-margin : 0);
  } else {
    picker.top = top;
    picker.cursor = cursor;
    desktop_invalidate();
  }
}
static void scroll_rows(int lines,int visible) {
  if (!visible || !picker.total) return;
  scroll_bar_show(&picker.scroll,hal.millis());
  show_top(scroll_step(picker.top,scroll_last(picker.total,(size_t)visible),lines),picker.cursor,visible);
}
void file_picker_scroll(int x,int y,int w,int h,int lines) {
  int top = body_top();
  if (control_contains((struct ControlRect){14,top,w-28,h-top-55},x,y))
    scroll_rows(lines,rows(w,h).rows);
}
void file_picker_hover(int x,int y,int w,int h) {
  if (scroll_bar_hover(scrollbar(w,h),&picker.scroll,x,y,hal.millis())) desktop_invalidate();
}
bool file_picker_motion(int y,bool down,int w,int h) {
  if (!picker.scroll.dragging) return false;
  size_t next = picker.top;
  if (scroll_bar_motion(scrollbar(w,h),&picker.scroll,y,down,hal.millis(),&next))
    show_top(next,picker.cursor,rows(w,h).rows);
  return true;
}
void file_picker_tick(uint64_t now) {
  if (scroll_bar_tick(&picker.scroll,now) && window_content_visible(WIN_FILE_PICKER)) desktop_invalidate();
}

static void parent_folder(void) {
  if (!can_go_parent()) return;
  char path[PATH_MAX];
  strcpy(path,picker.directory);
  char *slash = strrchr(path,'/');
  slash[slash == path ? 1 : 0] = 0;
  change_directory(path);
}
static bool can_choose(void) {
  if (busy() || !*picker.directory) return false;
  if (saving()) return *picker.name || *picker.suggested;
  return picker.selected || folders_only() || item_at(picker.cursor) != NULL;
}
static void toggle_hidden(void) {
  picker.hidden = !picker.hidden;
  change_directory(*picker.directory ? picker.directory : ".");
}
static size_t name_index(const char *name) {
  size_t i = 0;
  while (i < picker.selected && strcmp(picker.names[i],name)) ++i;
  return i;
}
static void toggle_choice(const char *name) {
  size_t i = name_index(name);
  picker.notice = 0;
  if (i < picker.selected) {
    --picker.selected;
    memmove(picker.names+i,picker.names+i+1,(picker.selected-i)*sizeof picker.names[0]);
  } else if (picker.selected < picker.limit) {
    strcpy(picker.names[picker.selected++],name);
  } else picker.notice = T_picker_selection_limit;
  desktop_invalidate();
}
static void save_destination(void) {
  if (can_choose() && !desktop_commit_input()) begin(ACCEPT_CHOICE,picker.directory,0);
}
void file_picker_submit(void) {
  if (picker.focus == NAME_FIELD) save_destination();
  else submit_address();
}
static void activate(bool navigate) {
  struct Item *item = item_at(picker.cursor);
  if (saving()) {
    if (navigate && item && item->folder) {
      char path[PATH_MAX];
      if (path_join(path,item->name)) change_directory(path);
    } else save_destination();
    return;
  }
  if (!can_choose()) return;
  if (multiple() && !(navigate && item && item->folder)) {
    if (!picker.selected && item && !item->folder) toggle_choice(item->name);
    if (picker.selected) {
      char path[PATH_MAX];
      for (size_t i = 0; i < picker.selected; ++i)
        if (!path_join(path,picker.names[i])) return;
      begin(ACCEPT_CHOICE,picker.selected == 1 ? path : picker.directory,0);
      return;
    }
  }
  if (item) {
    char path[PATH_MAX];
    if (!path_join(path,item->name)) return;
    if (item->folder && (navigate || !folders_only())) change_directory(path);
    else begin(ACCEPT_CHOICE,path,0);
  } else if (folders_only()) begin(ACCEPT_CHOICE,picker.directory,0);
}

static struct ControlRect cancel_box(int w,int h) { return (struct ControlRect){w-263,h-45,116,36}; }
static struct ControlRect choose_box(int w,int h) { return (struct ControlRect){w-139,h-45,125,36}; }
static struct ControlRect hidden_box(int h) { return (struct ControlRect){14,h-45,40,36}; }
static struct ControlRect browse_button(bool parent) {
  return (struct ControlRect){parent ? 60 : 14,9,38,36};
}
void file_picker_tap(int x,int y,int w,int h) {
  if (control_contains(cancel_box(w,h),x,y)) { window_close(WIN_FILE_PICKER); return; }
  if (busy() || file_picker_focus_input(x,y,w)) return;
  if (control_contains(address_go(w),x,y)) {
    submit_address();
    return;
  }
  if (saving() && control_contains(choose_box(w,h),x,y)) { save_destination(); return; }
  focus_control(FILE_LIST);
  size_t next = picker.top;
  if (scroll_bar_press(scrollbar(w,h),&picker.scroll,x,y,hal.millis(),&next)) {
    show_top(next,picker.cursor,rows(w,h).rows);
    return;
  }
  if (control_contains(browse_button(false),x,y)) change_directory(".");
  else if (can_go_parent() && control_contains(browse_button(true),x,y))
    parent_folder();
  else if (control_contains(hidden_box(h),x,y)) toggle_hidden();
  else if (control_contains(choose_box(w,h),x,y)) activate(false);
  else {
    int row = list_view_hit(rows(w,h),x,y);
    if (row >= 0 && item_at(picker.top+(size_t)row)) {
      size_t target = picker.top+(size_t)row;
      uint64_t now = hal.millis();
      bool again = picker.cursor == target && picker.clicked && now-picker.clicked <= 450;
      picker.cursor = target;
      picker.clicked = now;
      if (multiple() && !item_at(target)->folder) toggle_choice(item_at(target)->name);
      else if ((again && (!saving() || item_at(target)->folder)) ||
          (x >= w-78 && item_at(target)->folder)) activate(true);
    }
  }
  desktop_invalidate();
}

static bool focus_available(enum Focus focus) {
  switch (focus) {
  case PARENT_BUTTON: return can_go_parent();
  case NAME_FIELD: return saving();
  case CHOOSE_BUTTON: return can_choose();
  default: return true;
  }
}

static void next_focus(bool reverse) {
  if (file_picker_editor() && desktop_commit_input()) return;
  unsigned index = picker.focus;
  unsigned step = reverse ? FOCUS_COUNT-1 : 1;
  do index = (index+step)%FOCUS_COUNT;
  while (!focus_available((enum Focus)index));
  focus_control((enum Focus)index);
}

static void activate_button(void) {
  switch (picker.focus) {
  case HOME_BUTTON: change_directory("."); break;
  case PARENT_BUTTON: parent_folder(); break;
  case HIDDEN_BUTTON: toggle_hidden(); break;
  case CANCEL_BUTTON: window_close(WIN_FILE_PICKER); break;
  case CHOOSE_BUTTON: activate(false); break;
  default: break;
  }
}

bool file_picker_key(unsigned key,bool down,bool location_shortcut,bool reverse) {
  if (!down) return !file_picker_editor();
  if (key == KEY_ESCAPE) {
    if (file_picker_editor()) focus_control(FILE_LIST);
    else window_close(WIN_FILE_PICKER);
    return true;
  }
  if (busy()) return true;
  if (location_shortcut) return focus_control(ADDRESS_FIELD);
  if (key == KEY_TAB) {
    next_focus(reverse);
    return true;
  }
  if (key == KEY_ENTER || key == KEY_KP_ENTER) {
    if (file_picker_editor()) file_picker_submit();
    else if (picker.focus == FILE_LIST) activate(true);
    else activate_button();
    return true;
  }
  if (file_picker_editor()) return false;
  if (picker.focus != FILE_LIST) {
    if (key == KEY_SPACE) activate_button();
    return true;
  }
  const struct Window *window = window_get(WIN_FILE_PICKER);
  int visible = rows(window->w-4,window->h-40).rows;
  if (key == KEY_SPACE && multiple()) {
    struct Item *selected = item_at(picker.cursor);
    if (selected && !selected->folder) toggle_choice(selected->name);
  } else if (key == KEY_BACKSPACE || key == KEY_LEFT) parent_folder();
  else if (key == KEY_RIGHT) {
    struct Item *selected = item_at(picker.cursor);
    if (selected && selected->folder) activate(true);
  } else if (key == KEY_UP || key == KEY_DOWN || key == KEY_HOME || key == KEY_END ||
             key == KEY_PAGEUP || key == KEY_PAGEDOWN) {
    if (!picker.total || !visible) return true;
    size_t cursor = picker.cursor < picker.total ? picker.cursor : picker.top;
    if (key == KEY_HOME) cursor = 0;
    else if (key == KEY_END) cursor = picker.total-1;
    else if (picker.cursor < picker.total || key == KEY_PAGEUP || key == KEY_PAGEDOWN)
      cursor = scroll_step(cursor,picker.total-1,
          key == KEY_UP ? -1 : key == KEY_DOWN ? 1 : key == KEY_PAGEUP ? -visible : visible);
    size_t top = picker.top;
    if (cursor < top) top = cursor;
    if (cursor-top >= (size_t)visible) top = cursor-(size_t)visible+1;
    scroll_bar_show(&picker.scroll,hal.millis());
    show_top(top,cursor,visible);
  }
  return true;
}

static void button_focus(struct ControlRect box,enum Focus focus) {
  if (picker.focus != focus) return;
  /* 保留內側空隙，焦點框在藍色確認鈕與已啟用的圖示上也能看清楚。 */
  rounded(box.x-4,box.y-4,box.w+8,box.h+8,CONTROL_RADIUS+4,ACCENT);
  rounded(box.x-2,box.y-2,box.w+4,box.h+4,CONTROL_RADIUS+2,PAPER);
}

void file_picker_draw(int w,int h) {
  struct ControlRect home = browse_button(false), parent = browse_button(true);
  button_focus(home,HOME_BUTTON);
  control_icon_action(home,IC_FOLDER,T_files_home,false);
  if (can_go_parent()) {
    button_focus(parent,PARENT_BUTTON);
    control_icon_action(parent,IC_UP,T_picker_parent,false);
  }
  struct ControlRect path = address(w), cancel = cancel_box(w,h), choose = choose_box(w,h);
  bool address_focused = picker.focus == ADDRESS_FIELD;
  control_field(path.x,path.y,path.w,path.h,address_focused);
  if (address_focused)
    input_draw_line(path.x+9,path.y+10,path.x+path.w-9,picker.input,NULL,true);
  else label(path.x+9,path.y+10,picker.display,INK,1,path.x+path.w-9);
  if (address_focused) control_icon_action(address_go(w),IC_FORWARD,T_picker_go,true);
  int top = body_top();
  if (saving()) {
    struct ControlRect name = name_box(w);
    bool focused = picker.focus == NAME_FIELD;
    label(16,name.y+9,tr(T_picker_filename),INK,1,name.x-7);
    control_field(name.x,name.y,name.w,name.h,focused);
    input_draw_line(name.x+9,name.y+9,name.x+name.w-9,picker.name,picker.suggested,focused);
  }
  control_field(14,top,w-28,h-top-53,picker.focus == FILE_LIST);
  struct ListView list = rows(w,h);
  for (int i = 0; i < list.rows; ++i) {
    size_t index = picker.top+(size_t)i;
    struct Item *item = item_at(index);
    if (!item) break;
    struct ControlRect row = list_view_row(list,i);
    bool chosen = multiple() && !item->folder && name_index(item->name) < picker.selected;
    list_view_row_draw(row,index == picker.cursor || chosen,(i&1) != 0);
    linux_icon(item->folder ? IC_FOLDER : IC_FILE,row.x+6,row.y+7,20,ACCENT,0);
    label(row.x+33,row.y+10,item->label,INK,1,row.x+row.w-35);
    if (item->folder) linux_icon(IC_FORWARD,row.x+row.w-23,row.y+7,20,DIM,0);
    else if (multiple()) {
      control_field(row.x+row.w-23,row.y+8,18,18,chosen);
      if (chosen) linux_icon(IC_CHECK,row.x+row.w-23,row.y+8,18,ACCENT,0);
    }
  }
  scroll_bar_draw(scrollbar(w,h),&picker.scroll);
  int notice = h-78;
  unsigned message = picker.notice;
  if (picker.name_error && (message == T_files_exists || message == T_files_invalid) &&
      strcmp(picker.attempted_name,*picker.name ? picker.name : picker.suggested))
    message = 0;
  if (busy()) {
    linux_activity(22,notice-3,ACCENT);
    label(50,notice,tr(T_monitor_loading),DIM,1,w-25);
  } else if (message || !picker.count) {
    label(22,notice,tr(message ? message : T_picker_empty),DIM,1,w-25);
  } else if (multiple()) {
    char count[100];
    snprintf(count,sizeof count,tr(T_files_selected_count),(unsigned)picker.selected);
    label(22,notice,count,DIM,1,w-25);
  }
  struct ControlRect hidden = hidden_box(h);
  button_focus(hidden,HIDDEN_BUTTON);
  control_icon_action(hidden,IC_VISIBILITY,picker.hidden ? T_hint_hide_hidden : T_picker_hidden,picker.hidden);
  button_focus(cancel,CANCEL_BUTTON);
  control_action(cancel.x,cancel.y,cancel.w,IC_CLOSE,tr(T_cancel_action),false);
  if (can_choose()) {
    button_focus(choose,CHOOSE_BUTTON);
    control_action(choose.x,choose.y,choose.w,IC_CHECK,
                   tr(saving() ? T_files_confirm : folders_only() ? T_picker_choose : T_open),true);
  }
}
