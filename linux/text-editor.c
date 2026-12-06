#define _GNU_SOURCE
#include "text-editor.h"
#include "clipboard.h"
#include "collection.h"
#include "file-picker.h"
#include "file-wire.h"
#include "files-view.h"
#include "files-wire.h"
#include "input-text.h"
#include "keyboard.h"
#include "monitor-view.h"
#include "strings.h"
#include "surface.h"
#include "windows.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { LIMIT=64*1024, OUTPUT=LIMIT+PATH_MAX*3+256, TOP=78, STEP=22 };
enum Operation { IDLE, LOADING, SAVING, COPYING };
enum Decision { CANCEL, DISCARD, SAVE, DECISIONS };
enum NextDocument { STAY, CLOSE_DOCUMENT, NEW_DOCUMENT, OPEN_DOCUMENT };
static struct {
  char *text, *wire;
  char path[PATH_MAX], origin[PATH_MAX], pending[PATH_MAX], name[768], version[160];
  char destination[PATH_MAX], loading[PATH_MAX], match_query[PATH_MAX];
  size_t length, cursor, anchor, top, left, lines, received, sent;
  int last_width, last_rows;
  pid_t child;
  int stream;
  enum Operation operation;
  enum Decision decision;
  enum NextDocument next_document;
  unsigned status, format;
  struct ScrollBarInput scroll;
  bool dirty, prompt, after_save, copy_after, conflict, reveal, sent_all, selecting;
} edit = {.stream=-1};
static size_t row_at(size_t index);
static size_t row_start(size_t row);

bool text_editor_pending(void) { return edit.child > 0; }
int text_editor_fd(void) { return edit.stream; }
short text_editor_events(void) {
  bool writing = edit.operation == SAVING || edit.operation == COPYING;
  return POLLIN | (writing && !edit.sent_all ? POLLOUT : 0);
}
bool text_editor_editing(void) { return edit.text && !edit.operation && !edit.prompt; }

static void close_stream(void) {
  if (edit.stream >= 0) close(edit.stream);
  edit.stream = -1;
}
static void discard_buffer(void) {
  if (edit.text) explicit_bzero(edit.text,edit.length);
  free(edit.text);
  edit.text = NULL;
  edit.name[0] = edit.version[0] = edit.path[0] = 0;
  edit.length = edit.cursor = edit.anchor = edit.top = edit.left = 0;
  edit.format = 0;
  edit.scroll = (struct ScrollBarInput){0};
  edit.selecting = false;
  edit.reveal = true;
  edit.dirty = edit.conflict = false;
}
static size_t wire_capacity(enum Operation operation) {
  return operation == LOADING ? OUTPUT : operation == COPYING ? sizeof edit.name+192 : 512;
}
static void begin(enum Operation operation) {
  char length[24];
  char format[] = {'0'+(char)edit.format,0};
  snprintf(length,sizeof length,"%zu",edit.length);
  char *argv[] = {"agenticos","--files","--ui",NULL,NULL,NULL,length,NULL};
  switch (operation) {
  case LOADING:
    argv[3] = *edit.match_query ? "editor-read-match" : "editor-read-format";
    argv[4] = edit.loading;
    argv[5] = *edit.match_query ? edit.match_query : NULL;
    argv[6] = NULL;
    break;
  case SAVING: argv[3] = "editor-save"; argv[4] = edit.path; argv[5] = edit.version; break;
  case COPYING: argv[3] = "editor-copy"; argv[4] = edit.destination; argv[5] = format; break;
  default: return;
  }
  edit.status = edit.received = edit.sent = 0;
  edit.sent_all = false;
  edit.wire = malloc(wire_capacity(operation));
  if (edit.wire) edit.child = desktop_start_helper("/opt/agenticos/agenticos",argv,&edit.stream,false);
  if (edit.child <= 0) {
    free(edit.wire);
    edit.wire = NULL;
    edit.status = T_files_io;
    edit.after_save = false;
    if (operation == LOADING) edit.match_query[0] = 0;
  } else {
    edit.operation = operation;
    if (fcntl(edit.stream,F_SETFL,O_NONBLOCK) < 0) close_stream();
    if (operation == LOADING && edit.stream >= 0) shutdown(edit.stream,SHUT_WR);
  }
  desktop_invalidate();
}
static void open_path(const char *path) {
  snprintf(edit.loading,sizeof edit.loading,"%s",path);
  desktop_discard_input();
  begin(LOADING);
}
static void new_document(void) {
  char *blank = malloc(LIMIT+1);
  if (!blank) {
    edit.status = T_out_of_memory;
  } else {
    discard_buffer();
    edit.origin[0] = 0;
    edit.text = blank;
    edit.text[0] = 0;
    edit.lines = 1;
    edit.status = 0;
    desktop_discard_input();
  }
  desktop_invalidate();
}
static bool confirm_transition(enum NextDocument target) {
  if (window_focus() == WIN_TEXT_EDITOR && text_editor_editing()) desktop_commit_input();
  if (!edit.dirty) return false;
  edit.next_document = target;
  edit.prompt = true;
  edit.decision = CANCEL;
  desktop_invalidate();
  return true;
}
static void request_new_document(void) {
  if (!edit.operation && !confirm_transition(NEW_DOCUMENT)) new_document();
}
void text_editor_show(void) {
  bool open = window_get(WIN_TEXT_EDITOR)->open;
  window_open(WIN_TEXT_EDITOR);
  if (!open) new_document();
}
static bool open_document(const char *path,const char *query) {
  if (!path || path[0] != '/' || strlen(path) >= sizeof edit.origin) return false;
  if ((query && strlen(query) >= sizeof edit.match_query) || edit.operation || edit.prompt) return false;
  window_open(WIN_TEXT_EDITOR);
  bool same_document = edit.text && !strcmp(path,edit.origin);
  if (same_document && !query && !edit.conflict) return true;
  if (same_document && query) {
    desktop_commit_input();
    if (edit.dirty) {
      edit.status = T_text_search_dirty;
      desktop_invalidate();
      return false;
    }
  }
  snprintf(edit.match_query,sizeof edit.match_query,"%s",query ? query : "");
  if (confirm_transition(OPEN_DOCUMENT)) {
    snprintf(edit.pending,sizeof edit.pending,"%s",path);
    return true;
  }
  open_path(path);
  return edit.operation == LOADING;
}
bool text_editor_open(const char *path) {
  return open_document(path,NULL);
}
void text_editor_open_match(const char *path,const char *query) {
  if (query && *query) open_document(path,query);
}
bool text_editor_close(void) {
  if (edit.operation || confirm_transition(CLOSE_DOCUMENT)) return false;
  if (window_focus() == WIN_TEXT_EDITOR) desktop_discard_input();
  discard_buffer();
  edit.origin[0] = edit.pending[0] = edit.match_query[0] = 0;
  edit.status = 0;
  edit.prompt = false;
  edit.next_document = STAY;
  return true;
}
static void apply_transition(void) {
  enum NextDocument target = edit.next_document;
  edit.next_document = STAY;
  edit.prompt = false;
  if (target == OPEN_DOCUMENT) open_path(edit.pending);
  else if (target == NEW_DOCUMENT) new_document();
  else if (target == CLOSE_DOCUMENT) {
    edit.dirty = false;
    window_close(WIN_TEXT_EDITOR);
  }
  edit.pending[0] = 0;
}
static bool valid_version(const char *version) {
  return version && *version && strlen(version) < sizeof edit.version &&
         strspn(version,"0123456789abcdef:") == strlen(version);
}
static bool loaded(char *body,uint64_t line) {
  char *path = strsep(&body,"\n"), *name = strsep(&body,"\n");
  char resolved[PATH_MAX];
  if (!path || !name || !body || strlen(name) >= sizeof edit.name ||
      strlen(body) > LIMIT || !file_wire_decode_path(path,resolved,sizeof resolved) ||
      resolved[0] != '/') return false;
  char *text = malloc(LIMIT+1);
  if (!text) return false;
  discard_buffer();
  edit.text = text;
  strcpy(edit.origin,edit.loading);
  strcpy(edit.path,resolved);
  strcpy(edit.name,name);
  strcpy(edit.text,body);
  edit.length = strlen(body);
  edit.lines = row_at(edit.length)+1;
  if (line) {
    edit.cursor = edit.anchor = row_start(line-1);
    input_caret_reset();
  }
  return true;
}
static unsigned file_status(const char *code) {
  if (!strcmp(code,"match_gone")) return T_files_search_match_gone;
  if (!strcmp(code,"changed")) return T_text_changed;
  if (!strcmp(code,"exists")) return T_files_exists;
  if (!strcmp(code,"permission")) return T_files_permission;
  if (!strcmp(code,"missing")) return T_files_missing;
  if (!strcmp(code,"unsupported") || !strcmp(code,"invalid")) return T_text_plain_only;
  if (!strcmp(code,"preview_limits")) return T_text_limit;
  return T_files_io;
}
static void finish(bool success) {
  enum Operation operation = edit.operation;
  edit.operation = IDLE;
  edit.status = T_files_io;
  bool proceed = false;
  if (success && edit.received && !memchr(edit.wire,0,edit.received)) {
    edit.wire[edit.received] = 0;
    char *body = edit.wire;
    char *header = strsep(&body,"\n");
    if (!strncmp(header,"E\t",2)) {
      edit.status = file_status(header+2);
      if (operation == SAVING && (edit.status == T_text_changed || edit.status == T_files_missing))
        edit.conflict = true;
    } else if (operation == LOADING && !strncmp(header,"T\t",2)) {
      char *fields = header+2;
      char *version = strsep(&fields,"\t"), *format = strsep(&fields,"\t");
      uint64_t line = 0;
      bool valid_line = *edit.match_query ?
                        file_wire_numbers(fields,&line,1) && line && line <= LIMIT+1 : !fields;
      if (valid_version(version) && format && *format >= '0' && *format <= '3' && !format[1] &&
          valid_line && loaded(body,line)) {
        strcpy(edit.version,version);
        edit.format = (unsigned)(*format-'0');
        edit.status = 0;
      }
    } else if (operation != LOADING && (!strncmp(header,"S\t",2) || !strncmp(header,"U\t",2)) &&
               valid_version(header+2)) {
      char *name = operation == COPYING ? strsep(&body,"\n") : NULL;
      if (operation == SAVING || (name && *name && strlen(name) < sizeof edit.name)) {
        strcpy(edit.version,header+2);
        edit.status = *header == 'S' ? T_text_saved : T_text_saved_unconfirmed;
        edit.dirty = edit.conflict = false;
        if (operation == COPYING) {
          strcpy(edit.path,edit.destination);
          strcpy(edit.origin,edit.destination);
          strcpy(edit.name,name);
          files_text_created(edit.destination);
        } else files_text_saved(edit.origin);
        proceed = edit.after_save && *header == 'S';
      }
    }
  }
  explicit_bzero(edit.wire,edit.received);
  free(edit.wire);
  edit.wire = NULL;
  edit.after_save = false;
  if (operation == LOADING) edit.match_query[0] = 0;
  desktop_invalidate();
  if (proceed) apply_transition();
}
void text_editor_poll(void) {
  if (!text_editor_pending()) return;
  if (edit.stream >= 0 && edit.operation != LOADING && !edit.sent_all) {
    if (edit.sent < edit.length) {
      ssize_t n = send(edit.stream,edit.text+edit.sent,edit.length-edit.sent,MSG_NOSIGNAL);
      if (n > 0) edit.sent += (size_t)n;
      else if (n < 0 && errno != EAGAIN && errno != EINTR) edit.sent_all = true;
    }
    if (edit.sent == edit.length || edit.sent_all) {
      shutdown(edit.stream,SHUT_WR);
      edit.sent_all = true;
    }
  }
  if (edit.stream >= 0) {
    size_t limit = wire_capacity(edit.operation);
    ssize_t n = read(edit.stream,edit.wire+edit.received,limit-1-edit.received);
    if (n > 0) {
      edit.received += (size_t)n;
      if (edit.received == limit-1) {
        edit.received = 0;
        close_stream();
      }
    } else if (n == 0 || (errno != EAGAIN && errno != EINTR)) close_stream();
  }
  if (edit.stream >= 0) return;
  int status = 0;
  pid_t done = waitpid(edit.child,&status,WNOHANG);
  if (done == 0 || (done < 0 && errno == EINTR)) return;
  edit.child = 0;
  finish(done > 0 && WIFEXITED(status) && !WEXITSTATUS(status));
}

static size_t next(size_t index) {
  if (index >= edit.length) return edit.length;
  do ++index; while (index < edit.length && (edit.text[index]&0xc0) == 0x80);
  return index;
}
static size_t previous(size_t index) {
  if (!index) return 0;
  do --index; while (index && (edit.text[index]&0xc0) == 0x80);
  return index;
}
static size_t line_end(size_t at) {
  return at+strcspn(edit.text+at,"\n");
}
static size_t line_start(size_t at) {
  while (at && edit.text[at-1] != '\n') --at;
  return at;
}
static size_t column_at(size_t at) {
  size_t col = 0;
  for (size_t i = line_start(at); i < at; i = next(i)) ++col;
  return col;
}
static size_t seek_column(size_t start,size_t col) {
  while (col-- && edit.text[start] && edit.text[start] != '\n') start = next(start);
  return start;
}
static size_t row_at(size_t index) {
  size_t row = 0;
  for (size_t i = 0; i < index; ++i) row += edit.text[i] == '\n';
  return row;
}
static size_t selection_begin(void) { return edit.anchor < edit.cursor ? edit.anchor : edit.cursor; }
static size_t selection_end(void) { return edit.anchor > edit.cursor ? edit.anchor : edit.cursor; }
bool text_editor_has_selection(void) { return text_editor_editing() && edit.cursor != edit.anchor; }
static void move_to(size_t index,bool extend) {
  edit.cursor = index;
  if (!extend) edit.anchor = index;
  edit.reveal = true;
  input_caret_reset();
  desktop_invalidate();
}
static void replace(const char *text,size_t length,size_t begin,size_t end) {
  size_t remain = edit.length-(end-begin);
  if (length > LIMIT-remain) {
    edit.status = T_text_limit;
    desktop_invalidate();
    return;
  }
  if (!length && begin == end) return;
  memmove(edit.text+begin+length,edit.text+end,edit.length-end+1);
  memcpy(edit.text+begin,text,length);
  edit.length = remain+length;
  edit.lines = row_at(edit.length)+1;
  edit.dirty = true;
  edit.status = edit.conflict ? T_text_changed : 0;
  move_to(begin+length,false);
}
void text_editor_insert(const char *text) {
  if (!text_editor_editing() || !*text) return;
  replace(text,strlen(text),selection_begin(),selection_end());
}
void text_editor_delete(bool backward) {
  if (!text_editor_editing()) return;
  size_t begin = selection_begin(), end = selection_end();
  if (begin == end) {
    if (backward) begin = previous(begin);
    else end = next(end);
  }
  replace("",0,begin,end);
}
void text_editor_copy(bool cut) {
  if (!text_editor_has_selection()) return;
  size_t begin = selection_begin(), end = selection_end();
  if (end-begin >= CLIPBOARD_CAPACITY) {
    edit.status = T_text_clipboard_limit;
    desktop_invalidate();
    return;
  }
  char saved = edit.text[end];
  edit.text[end] = 0;
  clipboard_copy(edit.text+begin);
  edit.text[end] = saved;
  if (cut) text_editor_delete(false);
}

static void copy_picked(const char *path,void *context) {
  (void)context;
  if (!edit.text || edit.operation || strlen(path) >= sizeof edit.destination) return;
  strcpy(edit.destination,path);
  edit.after_save = edit.copy_after;
  edit.prompt = false;
  begin(COPYING);
}
static void document_directory(char directory[PATH_MAX]) {
  strcpy(directory,*edit.path ? edit.path : ".");
  char *slash = strrchr(directory,'/');
  if (slash) slash[slash == directory ? 1 : 0] = 0;
}
static void file_picked(const char *path,void *context) {
  (void)context;
  text_editor_open(path);
}
static void request_open_document(void) {
  if (edit.operation || edit.prompt) return;
  desktop_commit_input();
  char directory[PATH_MAX];
  document_directory(directory);
  file_picker_open(WIN_TEXT_EDITOR,directory,"*",file_picked,NULL);
}
static void copy_name(char suggestion[256]) {
  const char *extension = strrchr(edit.name,'.');
  if (!extension || extension == edit.name || strlen(extension) > 32) extension = "";
  size_t stem = *extension ? (size_t)(extension-edit.name) : strlen(edit.name);
  const char suffix[] = " (copy)";
  size_t limit = 256-sizeof suffix-strlen(extension);
  if (stem > limit) {
    stem = limit;
    while (stem && (edit.name[stem]&0xc0) == 0x80) --stem;
  }
  snprintf(suggestion,256,"%.*s%s%s",(int)stem,edit.name,suffix,extension);
}
static void save_copy(bool close_after) {
  if (!edit.text || edit.operation) return;
  char directory[PATH_MAX], suggestion[256];
  document_directory(directory);
  if (*edit.path) copy_name(suggestion);
  else snprintf(suggestion,sizeof suggestion,"%s.txt",tr(T_text_untitled));
  edit.copy_after = close_after;
  edit.prompt = false;
  unsigned title = *edit.path ? T_picker_save_title : T_picker_save_document;
  file_picker_save(WIN_TEXT_EDITOR,directory,suggestion,title,copy_picked,NULL);
}
static void save(bool close_after) {
  if (!edit.text || edit.operation) return;
  if (edit.conflict || !*edit.path) { save_copy(close_after); return; }
  if (!edit.dirty) return;
  edit.after_save = close_after;
  edit.prompt = false;
  begin(SAVING);
}
static void decide(enum Decision decision) {
  if (decision == SAVE) save(true);
  else if (decision == DISCARD) apply_transition();
  else {
    edit.prompt = false;
    edit.next_document = STAY;
    edit.pending[0] = edit.match_query[0] = 0;
    desktop_invalidate();
  }
}
bool text_editor_key(unsigned key,bool down,bool shift,bool shortcut) {
  if (!down) return true;
  if (edit.prompt) {
    if (key == KEY_ESCAPE) decide(CANCEL);
    else if (key == KEY_ENTER || key == KEY_KP_ENTER) decide(edit.decision);
    else if (key == KEY_TAB || key == KEY_LEFT || key == KEY_RIGHT) {
      int step = key == KEY_LEFT || (key == KEY_TAB && shift) ? DECISIONS-1 : 1;
      edit.decision = (edit.decision+step)%DECISIONS;
      desktop_invalidate();
    }
    return true;
  }
  if (shortcut) {
    if (key == KEY_W) window_close(WIN_TEXT_EDITOR);
    else if (key == KEY_N) request_new_document();
    else if (key == KEY_O) request_open_document();
    else if (text_editor_editing()) {
      if (key == KEY_S) {
        desktop_commit_input();
        if (shift) save_copy(false);
        else save(false);
      }
      else if (key == KEY_A) { edit.anchor = 0; move_to(edit.length,true); }
      else if (key == KEY_CUT) text_editor_copy(true);
    }
    return true;
  }
  if (!text_editor_editing()) return true;
  if (key == KEY_ENTER || key == KEY_KP_ENTER) {
    if (!desktop_commit_input()) text_editor_insert("\n");
    return true;
  }
  if (key == KEY_ESCAPE) { desktop_discard_input(); return true; }
  if (key == KEY_DELETE) { desktop_commit_input(); text_editor_delete(false); return true; }
  if (key == KEY_UP || key == KEY_DOWN || key == KEY_LEFT || key == KEY_RIGHT ||
      key == KEY_HOME || key == KEY_END) {
    desktop_commit_input();
    size_t at = edit.cursor;
    if (key == KEY_LEFT) at = !shift && text_editor_has_selection() ? selection_begin() : previous(at);
    else if (key == KEY_RIGHT) at = !shift && text_editor_has_selection() ? selection_end() : next(at);
    else if (key == KEY_HOME) at = line_start(at);
    else if (key == KEY_END) at = line_end(at);
    else {
      size_t start = line_start(at), end = line_end(at), col = column_at(at);
      if (key == KEY_UP && start) at = seek_column(line_start(start-1),col);
      if (key == KEY_DOWN && end < edit.length) at = seek_column(end+1,col);
    }
    move_to(at,shift);
    return true;
  }
  return !(key == KEY_BACKSPACE || key == KEY_TAB || text_key(key,shift) >= 32);
}

static int visible_rows(int h) {
  int bottom = h-42;
  if (keyboard_visible()) {
    int keyboard_top = windows_height()-KEYBOARD_HEIGHT-KEYBOARD_BAR_HEIGHT-window_get(WIN_TEXT_EDITOR)->y-36;
    if (keyboard_top < bottom) bottom = keyboard_top;
  }
  return bottom > TOP+STEP ? (bottom-TOP)/STEP : 1;
}
static struct ScrollBar bar(int w,int h) {
  int rows = visible_rows(h);
  return scroll_bar((struct ControlRect){w-32,TOP,20,rows*STEP},edit.lines,(size_t)rows,edit.top);
}
void text_editor_scroll(int lines,int h) {
  if (!edit.text) return;
  edit.top = scroll_step(edit.top,scroll_last(edit.lines,(size_t)visible_rows(h)),lines);
  edit.reveal = false;
  scroll_bar_show(&edit.scroll,hal.millis());
  desktop_invalidate();
}
enum ToolbarAction { TOOL_NEW, TOOL_OPEN, TOOL_COPY, TOOL_SAVE, TOOL_ACTIONS };
static bool action_visible(enum ToolbarAction action) {
  return action != TOOL_COPY || (*edit.path && !edit.conflict);
}
static struct ControlRect toolbar_box(enum ToolbarAction action,int w) {
  bool tight = w < 480;
  int create = 38, open = 38;
  int copy = tight ? 108 : 148, save = edit.conflict ? copy : tight ? 76 : 108;
  switch (action) {
  case TOOL_NEW: return (struct ControlRect){14,10,create,36};
  case TOOL_OPEN: return (struct ControlRect){22+create,10,open,36};
  case TOOL_COPY: return (struct ControlRect){w-22-save-copy,10,copy,36};
  case TOOL_SAVE: return (struct ControlRect){w-14-save,10,save,36};
  default: return (struct ControlRect){0};
  }
}
static void toolbar_action(enum ToolbarAction action) {
  if (edit.operation) return;
  if (action == TOOL_NEW) request_new_document();
  else if (action == TOOL_OPEN) request_open_document();
  else if (text_editor_editing()) {
    desktop_commit_input();
    if (action == TOOL_COPY) save_copy(false);
    else save(false);
  }
}
static struct ControlRect prompt_button(int w,int h,int index) {
  return (struct ControlRect){w/2-172+index*116,h/2+16,108,36};
}
bool text_editor_text_hit(int x,int y,int w,int h) {
  return text_editor_editing() && x >= 16 && x < w-32 && y >= TOP && y < TOP+visible_rows(h)*STEP;
}
static int glyph(size_t index,char out[5]) {
  if (edit.text[index] == '\t') strcpy(out,"    ");
  else {
    size_t n = next(index)-index;
    if (!n || n > 4) n = 1;
    memcpy(out,edit.text+index,n);
    out[n] = 0;
  }
  return text_width(out);
}
static size_t row_start(size_t row) {
  size_t at = 0;
  for (size_t i = 0; i < row; ++i) {
    at = line_end(at);
    if (at >= edit.length) break;
    ++at;
  }
  return at;
}
static size_t hit_text(int x,int y) {
  size_t start = row_start(edit.top+(size_t)(y-TOP)/STEP);
  size_t at = seek_column(start,edit.left), end = line_end(start);
  int pen = 59;
  while (at < end) {
    char cell[5];
    int width = glyph(at,cell);
    if (x < pen+width/2) break;
    pen += width;
    at = next(at);
  }
  return at;
}
bool text_editor_motion(int x,int y,int w,int h,bool down) {
  if (edit.scroll.dragging) {
    if (scroll_bar_motion(bar(w,h),&edit.scroll,y,down,hal.millis(),&edit.top)) {
      edit.reveal = false;
      desktop_invalidate();
    }
    return true;
  }
  if (!edit.selecting) return false;
  if (!down || !text_editor_editing()) edit.selecting = false;
  else if (text_editor_text_hit(x,y,w,h)) move_to(hit_text(x,y),true);
  return true;
}
void text_editor_hover(int x,int y,int w,int h) {
  if (edit.text && scroll_bar_hover(bar(w,h),&edit.scroll,x,y,hal.millis())) desktop_invalidate();
}
void text_editor_tick(uint64_t now) {
  if (scroll_bar_tick(&edit.scroll,now) && window_content_visible(WIN_TEXT_EDITOR)) desktop_invalidate();
}
void text_editor_tap(int x,int y,int w,int h,bool extend) {
  if (edit.prompt) {
    for (enum Decision choice = CANCEL; choice < DECISIONS; ++choice) {
      if (!control_contains(prompt_button(w,h,choice),x,y)) continue;
      decide(choice);
      break;
    }
    return;
  }
  for (enum ToolbarAction action = TOOL_NEW; action < TOOL_ACTIONS; ++action) {
    if (!action_visible(action) || !control_contains(toolbar_box(action,w),x,y)) continue;
    toolbar_action(action);
    return;
  }
  if (edit.text && scroll_bar_press(bar(w,h),&edit.scroll,x,y,hal.millis(),&edit.top)) {
    edit.reveal = false;
    desktop_invalidate();
  } else if (text_editor_text_hit(x,y,w,h)) {
    desktop_commit_input();
    move_to(hit_text(x,y),extend);
    edit.selecting = true;
  }
}
void text_editor_draw(int w,int h) {
  const unsigned captions[] = {T_text_new,T_open,T_picker_save_title,
                               edit.conflict ? T_picker_save_title : T_files_confirm};
  const enum Icon icons[] = {IC_NEW,IC_FOLDER,IC_COPY,edit.conflict ? IC_COPY : IC_CHECK};
  for (enum ToolbarAction action = TOOL_NEW; action < TOOL_ACTIONS; ++action) {
    if (!action_visible(action)) continue;
    struct ControlRect button = toolbar_box(action,w);
    const char *caption = tr(captions[action]);
    bool primary = action == TOOL_SAVE && text_editor_editing() && (edit.dirty || !*edit.path);
    if (action == TOOL_NEW || action == TOOL_OPEN)
      control_icon_action(button,icons[action],captions[action],false);
    else if (text_width(caption)+34 <= button.w)
      control_action(button.x,button.y,button.w,icons[action],caption,primary);
    else {
      control_face(button.x,button.y,button.w,button.h,primary);
      row_label(button.x+4,button.y,button.w-8,button.h,caption,primary ? PAPER : INK,1,true);
    }
  }
  if (edit.text) label(17,53,*edit.name ? edit.name : tr(T_text_untitled),DIM,1,w-16);
  control_card(12,TOP-4,w-24,h-TOP-33);
  if (edit.text) {
    int shown = visible_rows(h);
    size_t rows = (size_t)shown;
    size_t last = scroll_last(edit.lines,rows);
    if (edit.top > last) edit.top = last;
    if (edit.last_width != w || edit.last_rows != shown) {
      edit.last_width = w;
      edit.last_rows = shown;
      edit.reveal = true;
    }
    if (edit.reveal) {
      size_t row = row_at(edit.cursor), col = column_at(edit.cursor);
      if (row < edit.top) edit.top = row;
      if (row >= edit.top+rows) edit.top = row-rows+1;
      if (col < edit.left) edit.left = col;
      size_t start = line_start(edit.cursor);
      int pixels = 0, available = w-91;
      size_t first = seek_column(start,edit.left);
      for (size_t i = first; i < edit.cursor; i = next(i)) {
        char cell[5];
        pixels += glyph(i,cell);
      }
      while (pixels > available && edit.left < col) {
        char cell[5];
        pixels -= glyph(first,cell);
        first = next(first);
        ++edit.left;
      }
      edit.reveal = false;
    }
    size_t start = row_start(edit.top), before = selection_begin(), after = selection_end();
    for (size_t i = 0; i < rows; ++i) {
      int y = TOP+(int)i*STEP, x = 59, caret = -1;
      size_t end = line_end(start), at = seek_column(start,edit.left);
      char line[16];
      snprintf(line,sizeof line,"%zu",edit.top+i+1);
      row_label(17,y,37,STEP,line,DIM,1,false);
      while (at <= end) {
        if (text_editor_editing() && window_focus() == WIN_TEXT_EDITOR && at == edit.cursor) caret = x;
        if (at == end) break;
        char cell[5];
        int width = glyph(at,cell);
        if (x+width > w-28) break;
        if (at >= before && at < after) rect(x,y,width,STEP,TINT);
        label(x,y+3,cell,INK,1,w-25);
        x += width;
        at = next(at);
      }
      if (caret >= 0) {
        char composing[192] = "";
        desktop_input_preview(composing,sizeof composing);
        input_caret(caret,y+3,2,16,ACCENT,composing);
        if (*composing && !keyboard_visible())
          label(w/2,h-27,composing,ACCENT,1,w-15);
      }
      if (end == edit.length) break;
      start = end+1;
    }
    scroll_bar_draw(bar(w,h),&edit.scroll);
  }
  if (edit.operation) {
    linux_activity(16,h-32,ACCENT);
    label(44,h-27,tr(edit.operation == LOADING ? T_monitor_loading : T_text_saving),DIM,1,w-15);
  } else if (edit.status || edit.dirty) {
    label(16,h-27,tr(edit.status ? edit.status : T_text_unsaved),DIM,1,w-15);
  }
  if (edit.prompt) {
    control_card(w/2-193,h/2-52,386,118);
    label(w/2-172,h/2-34,tr(T_text_confirm),INK,1,w/2+172);
    const unsigned labels[] = {T_cancel_action,T_text_discard,edit.conflict ? T_picker_save_title : T_files_confirm};
    static const enum Icon icons[] = {IC_BACK,IC_DELETE,IC_CHECK};
    for (enum Decision choice = CANCEL; choice < DECISIONS; ++choice) {
      struct ControlRect r = prompt_button(w,h,choice);
      control_action(r.x,r.y,r.w,icons[choice],tr(labels[choice]),edit.decision==choice);
    }
  }
}
