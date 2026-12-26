#define _GNU_SOURCE
#include "text-editor.h"
#include "../input/clipboard.h"
#include "../ui/collection.h"
#include "../files/file-picker.h"
#include "../files/file-wire.h"
#include "../files/files-view.h"
#include "../files/files-wire.h"
#include "../ui/input-text.h"
#include "../input/keyboard.h"
#include "../monitor/monitor-view.h"
#include "print-view.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../shell/windows.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/random.h>
#include <sys/wait.h>
#include <unistd.h>

enum { LIMIT=64*1024, OUTPUT=LIMIT+PATH_MAX*3+256, TOP=78, STEP=22, VERSION_BYTES=160 };
enum Operation { IDLE, LOADING, SAVING, COPYING };
enum Decision { CANCEL, DISCARD, SAVE, DECISIONS };
enum NextDocument { STAY, CLOSE_DOCUMENT, NEW_DOCUMENT, OPEN_DOCUMENT };
enum { FIND_BYTES = 256, FIND_ROW = 42, EDIT_LIMIT = 32, HISTORY_BYTES = 136*1024 };
enum EditorField { DOCUMENT, FIND_TEXT, REPLACE_TEXT, LOCATION_TEXT };
struct TextLocation { size_t line, column, last_line; };
struct FindInput {
  char text[FIND_BYTES];
  size_t cursor, anchor;
};
struct EditChange {
  uint64_t before, after;
  size_t start, removed, added, cursor, anchor, next_cursor, next_anchor;
  char contents[];
};
static struct {
  struct FindInput query, replacement, location;
  size_t current, count;
  unsigned notice;
  bool open, replacing, locating;
  enum EditorField focus;
} search;
static struct {
  struct EditChange *items[EDIT_LIMIT];
  size_t count, applied, bytes;
  uint64_t revision, saved, next;
} history;
struct EditorStats {
  uint64_t revision;
  size_t anchor, cursor, row, column, lines, chars;
};
static struct {
  char *text, *wire;
  char path[PATH_MAX], origin[PATH_MAX], pending[PATH_MAX], name[768];
  char version[VERSION_BYTES], expected_version[VERSION_BYTES];
  char destination[PATH_MAX], loading[PATH_MAX], match_query[PATH_MAX];
  unsigned match_options;
  size_t length, cursor, anchor, top, left, lines, received, sent;
  struct EditorStats stats;
  int last_width, last_rows;
  pid_t child;
  int stream;
  enum Operation operation;
  enum Decision decision;
  enum NextDocument next_document;
  struct TextLocation location;
  unsigned status, format;
  struct ScrollBarInput scroll;
  bool dirty, prompt, after_save, copy_after, conflict, reveal, sent_all, selecting;
} edit = {.stream=-1};
static size_t row_at(size_t index);
static size_t row_start(size_t row);
static bool locate(struct TextLocation position);
static bool valid_version(const char *version);
static void find_scan(int direction,bool select);

static size_t location_number(const char **text) {
  size_t value = 0;
  while (**text >= '0' && **text <= '9') {
    value = value*10+(size_t)(**text-'0');
    ++*text;
    if (value > LIMIT+1) return 0;
  }
  return value;
}
static bool parse_location(const char *text,struct TextLocation *position) {
  if (strlen(text) > 11) return false;
  size_t line = location_number(&text);
  if (!line) return false;
  size_t column = 1, last_line = 0;
  if (*text == ':') {
    ++text;
    column = location_number(&text);
  } else if (*text == '-') {
    ++text;
    last_line = location_number(&text);
    if (last_line < line) return false;
  }
  if (!column || *text) return false;
  *position = (struct TextLocation){line,column,last_line};
  return true;
}

static void history_drop(size_t index) {
  struct EditChange *change = history.items[index];
  size_t bytes = sizeof *change+change->removed+change->added;
  explicit_bzero(change,bytes);
  free(change);
  history.bytes -= bytes;
  --history.count;
  if (index < history.applied) --history.applied;
  memmove(history.items+index,history.items+index+1,(history.count-index)*sizeof history.items[0]);
}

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
static struct {
  char token[33];
  uint64_t revision;
  size_t cursor, anchor;
} line_state;

static void discard_buffer(void) {
  line_state.token[0] = 0;
  while (history.count) history_drop(history.count-1);
  history.revision = history.saved = history.next = 0;
  edit.stats = (struct EditorStats){0};
  explicit_bzero(&search,sizeof search);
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
  char *argv[] = {"agenticos","--files","--ui",NULL,NULL,NULL,length,NULL,NULL};
  switch (operation) {
  case LOADING:
    argv[3] = *edit.match_query ? "editor-read-match" : "editor-read-format";
    argv[4] = edit.loading;
    argv[5] = *edit.match_query ? edit.match_query : NULL;
    text_match_args(argv+6,edit.match_options);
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
    if (operation == LOADING) {
      edit.match_query[0] = 0;
      edit.expected_version[0] = 0;
      edit.location = (struct TextLocation){0};
    }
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
static void new_document(bool foreground) {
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
    if (foreground) desktop_discard_input();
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
  if (!edit.operation && !confirm_transition(NEW_DOCUMENT)) new_document(true);
}
void text_editor_prepare_background(void) {
  if (!window_get(WIN_TEXT_EDITOR)->open) new_document(false);
}
void text_editor_show(void) {
  bool open = window_get(WIN_TEXT_EDITOR)->open;
  window_open(WIN_TEXT_EDITOR);
  if (!open) new_document(true);
}
static bool open_document(const char *path,const char *query,unsigned options,
                          struct TextLocation position,const char *version) {
  if (!path || path[0] != '/' || strlen(path) >= sizeof edit.origin) return false;
  if ((query && strlen(query) >= sizeof edit.match_query) || edit.operation || edit.prompt) return false;
  window_open(WIN_TEXT_EDITOR);
  bool same_document = edit.text && (!strcmp(path,edit.origin) || (position.line && !strcmp(path,edit.path)));
  if (same_document && !query && !version && (!edit.conflict || position.line)) {
    if (!position.line) return true;
    desktop_commit_input();
    return locate(position);
  }
  if (same_document && query) {
    desktop_commit_input();
    if (edit.dirty) {
      edit.status = T_text_search_dirty;
      desktop_invalidate();
      return false;
    }
  }
  snprintf(edit.match_query,sizeof edit.match_query,"%s",query ? query : "");
  strcpy(edit.expected_version,version ? version : "");
  edit.match_options = options;
  edit.location = position;
  if (confirm_transition(OPEN_DOCUMENT)) {
    snprintf(edit.pending,sizeof edit.pending,"%s",path);
    return true;
  }
  open_path(path);
  return edit.operation == LOADING;
}
bool text_editor_open(const char *path) {
  return open_document(path,NULL,0,(struct TextLocation){0},NULL);
}
bool text_editor_open_at(const char *path,const char *location) {
  struct TextLocation position;
  return parse_location(location,&position) && open_document(path,NULL,0,position,NULL);
}
bool text_editor_open_version(const char *path,unsigned line,const char *version) {
  return line && line <= LIMIT+1 && valid_version(version) &&
         open_document(path,NULL,0,(struct TextLocation){.line=line,.column=1},version);
}
void text_editor_open_match(const char *path,const char *query,unsigned options) {
  if (query && *query) open_document(path,query,options,(struct TextLocation){0},NULL);
}
bool text_editor_close(void) {
  if (edit.operation || confirm_transition(CLOSE_DOCUMENT)) return false;
  if (window_focus() == WIN_TEXT_EDITOR) desktop_discard_input();
  discard_buffer();
  edit.origin[0] = edit.pending[0] = edit.match_query[0] = 0;
  edit.expected_version[0] = 0;
  edit.status = 0;
  edit.prompt = false;
  edit.next_document = STAY;
  edit.location = (struct TextLocation){0};
  return true;
}
static void apply_transition(void) {
  enum NextDocument target = edit.next_document;
  edit.next_document = STAY;
  edit.prompt = false;
  if (target == OPEN_DOCUMENT) open_path(edit.pending);
  else if (target == NEW_DOCUMENT) new_document(true);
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
      if (valid_version(version) && *edit.expected_version && strcmp(version,edit.expected_version)) {
        edit.status = T_files_diff_stale;
      } else if (valid_version(version) && format && *format >= '0' && *format <= '3' && !format[1] &&
          valid_line && loaded(body,line)) {
        strcpy(edit.version,version);
        edit.format = (unsigned)(*format-'0');
        edit.status = 0;
        if (edit.location.line) locate(edit.location);
      }
    } else if (operation != LOADING && (!strncmp(header,"S\t",2) || !strncmp(header,"U\t",2)) &&
               valid_version(header+2)) {
      char *name = operation == COPYING ? strsep(&body,"\n") : NULL;
      if (operation == SAVING || (name && *name && strlen(name) < sizeof edit.name)) {
        strcpy(edit.version,header+2);
        edit.status = *header == 'S' ? T_text_saved : T_text_saved_unconfirmed;
        line_state.token[0] = 0;
        history.saved = history.revision;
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
  if (operation == LOADING) {
    edit.match_query[0] = 0;
    edit.expected_version[0] = 0;
    edit.location = (struct TextLocation){0};
  }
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
static struct FindInput *find_field(void) {
  if (search.focus == FIND_TEXT) return &search.query;
  if (search.focus == REPLACE_TEXT) return &search.replacement;
  if (search.focus == LOCATION_TEXT) return &search.location;
  return NULL;
}
bool text_editor_find_focused(void) { return search.focus != DOCUMENT && text_editor_editing(); }
bool text_editor_has_selection(void) {
  if (!text_editor_editing()) return false;
  struct FindInput *field = find_field();
  return field ? field->cursor != field->anchor : edit.cursor != edit.anchor;
}
static void move_to(size_t index,bool extend) {
  if (edit.status==T_text_select_multiple_lines) edit.status=0;
  line_state.token[0] = 0;
  edit.cursor = index;
  if (!extend) edit.anchor = index;
  edit.reveal = true;
  input_caret_reset();
  find_scan(0,false);
  desktop_invalidate();
}
static bool locate(struct TextLocation position) {
  if (position.line > edit.lines || position.last_line > edit.lines) {
    search.notice = T_text_location_range;
  } else {
    size_t at = row_start(position.line-1);
    size_t end = position.last_line ? line_end(row_start(position.last_line-1)) :
                                     seek_column(at,position.column-1);
    if (position.last_line || column_at(end)+1 == position.column) {
      if (search.locating) keyboard_hide();
      search.locating = search.open = search.replacing = false;
      search.focus = DOCUMENT;
      search.notice = 0;
      if (position.last_line) edit.anchor = at;
      move_to(end,position.last_line != 0);
      return true;
    }
    search.notice = T_text_location_range;
  }
  desktop_invalidate();
  return false;
}

// 游標閃爍或視窗重繪時，重用同一版文件與選取範圍的統計。
static struct EditorStats editor_stats(void) {
  if (edit.stats.row && edit.stats.revision == history.revision &&
      edit.stats.cursor == edit.cursor && edit.stats.anchor == edit.anchor) return edit.stats;
  struct EditorStats stats = {.revision=history.revision,.cursor=edit.cursor,.anchor=edit.anchor,
    .row=row_at(edit.cursor)+1,.column=column_at(edit.cursor)+1};
  size_t start = selection_begin(), end = selection_end();
  for (size_t i = start; i < end; i = next(i)) {
    ++stats.chars;
    if (edit.text[i] == '\n') ++stats.lines;
  }
  if (end > start && edit.text[end-1] != '\n') ++stats.lines;
  edit.stats = stats;
  return stats;
}

// 只在前景文件可編輯時簽發。讀取相同位置不會使另一位查詢者的代碼失效。
static const char *line_token(void) {
  if (window_focus() != WIN_TEXT_EDITOR || !text_editor_editing() || edit.selecting ||
      find_field() || desktop_input_composing()) return "-";
  if (!line_state.token[0] || line_state.revision != history.revision ||
      line_state.cursor != edit.cursor || line_state.anchor != edit.anchor) {
    unsigned char random[16];
    if (getrandom(random,sizeof random,GRND_NONBLOCK) != sizeof random) return "-";
    for (size_t i=0;i<sizeof random;++i)
      snprintf(line_state.token+2*i,3,"%02x",random[i]);
    line_state.revision = history.revision;
    line_state.cursor = edit.cursor;
    line_state.anchor = edit.anchor;
  }
  return line_state.token;
}

size_t text_editor_position_reply(char *out,size_t capacity,unsigned protocol) {
  if (protocol == 4) {
    int prefix = snprintf(out,capacity,"v4\t%s\t",line_token());
    if (prefix < 0 || (size_t)prefix >= capacity) return 0;
    size_t length = text_editor_position_reply(out+prefix,capacity-(size_t)prefix,3);
    return length ? (size_t)prefix+length : 0;
  }
  static const char hex[] = "0123456789abcdef";
  bool active = window_get(WIN_TEXT_EDITOR)->open;
  const unsigned char *path = (const unsigned char *)(active ? edit.origin : "");
  size_t bytes = strlen((const char *)path);
  bool loaded = active && edit.text;
  struct EditorStats stats = loaded ? editor_stats() : (struct EditorStats){0};
  int version;
  if (protocol == 3) {
    size_t start = loaded ? selection_begin() : 0, end = loaded ? selection_end() : 0;
    version = snprintf(out,capacity,"v3\t%zu\t%zu\t%zu\t%zu\t%zu\t%zu",
                       loaded ? row_at(edit.anchor)+1 : 0,loaded ? column_at(edit.anchor)+1 : 0,
                       loaded ? edit.lines : 0,loaded ? edit.length : 0,end-start,stats.chars);
  } else if (protocol == 2) {
    version = snprintf(out,capacity,"v2\t%zu\t%zu",loaded ? row_at(edit.anchor)+1 : 0,
                       loaded ? column_at(edit.anchor)+1 : 0);
  } else version = snprintf(out,capacity,"v1");
  if (version < 0 || (size_t)version >= capacity) return 0;
  out += version;
  capacity -= (size_t)version;
  int prefix = snprintf(out,capacity,"\t%d\t%d\t%d\t%d\t%zu\t%zu\t",active,active && edit.dirty,
                        active && edit.operation,active && edit.prompt,
                        stats.row,stats.column);
  if (prefix < 0 || (size_t)prefix >= capacity || bytes*2+2 > capacity-(size_t)prefix) return 0;
  char *field = out+prefix;
  for (size_t i = 0; i < bytes; ++i) {
    *field++ = hex[path[i]>>4];
    *field++ = hex[path[i]&15];
  }
  *field++ = '\n';
  *field = 0;
  return (size_t)version+(size_t)(field-out);
}
size_t text_editor_position(char *out,size_t capacity) {
  return text_editor_position_reply(out,capacity,1);
}
static void history_record(const char *text,size_t length,size_t begin,size_t end,
                           size_t cursor,size_t anchor) {
  while (history.count > history.applied) history_drop(history.count-1);
  size_t removed = end-begin, bytes = sizeof(struct EditChange)+removed+length;
  while (history.count == EDIT_LIMIT || history.bytes > HISTORY_BYTES-bytes) history_drop(0);
  struct EditChange *change = malloc(bytes);
  uint64_t before = history.revision;
  history.revision = ++history.next;
  if (!change) {
    while (history.count) history_drop(history.count-1);
    return;
  }
  *change = (struct EditChange){.before=before,.after=history.revision,.start=begin,
    .removed=removed,.added=length,.cursor=edit.cursor,.anchor=edit.anchor,
    .next_cursor=cursor,.next_anchor=anchor};
  memcpy(change->contents,edit.text+begin,removed);
  memcpy(change->contents+removed,text,length);
  history.items[history.count++] = change;
  history.applied = history.count;
  history.bytes += bytes;
}
static void apply_edit(const char *text,size_t length,size_t begin,size_t end) {
  memmove(edit.text+begin+length,edit.text+end,edit.length-end+1);
  memcpy(edit.text+begin,text,length);
  edit.length = edit.length-(end-begin)+length;
  edit.lines = row_at(edit.length)+1;
  edit.dirty = history.revision != history.saved;
  edit.status = edit.conflict ? T_text_changed : 0;
  search.notice = 0;
}
static bool replace_selected(const char *text,size_t length,size_t begin,size_t end,
                           size_t cursor,size_t anchor) {
  size_t remain = edit.length-(end-begin);
  if (length > LIMIT-remain) {
    edit.status = T_text_limit;
    desktop_invalidate();
    return false;
  }
  if (length == end-begin && !memcmp(text,edit.text+begin,length)) {
    if (length) {
      edit.anchor = anchor;
      move_to(cursor,true);
    }
    return false;
  }
  history_record(text,length,begin,end,cursor,anchor);
  apply_edit(text,length,begin,end);
  edit.anchor = anchor;
  move_to(cursor,true);
  return true;
}
static bool replace(const char *text,size_t length,size_t begin,size_t end) {
  return replace_selected(text,length,begin,end,begin+length,begin+length);
}

// 以原始位移計算兩端，保留反向選取。游標落在移除的空白中時退到行首。
static size_t indent_offset(size_t pos,size_t start,size_t drop,size_t add) {
  if (pos < start || (pos == start && edit.cursor != edit.anchor)) return 0;
  return add ? add : (pos-start < drop ? pos-start : drop);
}
static size_t selected_line_end(void) {
  size_t hi = selection_end();
  // 若選取剛好結束在下一行開頭，不更動該行。
  return line_end(hi > selection_begin() ? hi-1 : hi);
}
enum LineOrder { LINES_ASC, LINES_DESC, LINES_NATURAL_ASC, LINES_NATURAL_DESC, LINES_REVERSE, LINES_UNIQUE };
struct LineSpan { uint32_t start, length; };

static int line_content_compare(const void *a,const void *b) {
  const struct LineSpan *x=a, *y=b;
  int cmp=memcmp(edit.text+x->start,edit.text+y->start,x->length<y->length ? x->length : y->length);
  return cmp ? cmp : (x->length>y->length)-(x->length<y->length);
}
static int line_position_compare(const void *a,const void *b) {
  const struct LineSpan *x=a, *y=b;
  return (x->start>y->start)-(x->start<y->start);
}
static int line_stable_compare(const void *a,const void *b) {
  int cmp=line_content_compare(a,b);
  return cmp ? cmp : line_position_compare(a,b);
}

// 數字先比有效位數，再比內容，避免長編號溢位。等值時兩個方向都保留原行序。
static bool line_digit(unsigned char c) { return c>='0' && c<='9'; }
static int line_natural_content(const struct LineSpan *a,const struct LineSpan *b) {
  const unsigned char *x=(const unsigned char *)edit.text+a->start, *xe=x+a->length;
  const unsigned char *y=(const unsigned char *)edit.text+b->start, *ye=y+b->length;
  while (x<xe && y<ye) {
    if (line_digit(*x) && line_digit(*y)) {
      while (x<xe && *x=='0') ++x;
      while (y<ye && *y=='0') ++y;
      const unsigned char *xs=x, *ys=y;
      while (x<xe && line_digit(*x)) ++x;
      while (y<ye && line_digit(*y)) ++y;
      if (x-xs!=y-ys) return x-xs<y-ys ? -1 : 1;
      int cmp=memcmp(xs,ys,(size_t)(x-xs));
      if (cmp) return cmp;
    } else {
      if (*x!=*y) return *x-*y;
      ++x;
      ++y;
    }
  }
  return (x<xe)-(y<ye);
}
static int line_natural_asc(const void *a,const void *b) {
  int cmp=line_natural_content(a,b);
  return cmp ? cmp : line_position_compare(a,b);
}
static int line_natural_desc(const void *a,const void *b) {
  int cmp=line_natural_content(b,a);
  return cmp ? cmp : line_position_compare(a,b);
}

// 只排序原文的範圍索引。換行符號依原位置保留，不參與比較。
static void order_lines(enum LineOrder mode) {
  size_t begin=line_start(selection_begin()), end=selected_line_end(), count=1;
  for (size_t i=begin;i<end;++i) if (edit.text[i]=='\n') ++count;
  if (count<2) {
    edit.status=T_text_select_multiple_lines;
    desktop_invalidate();
    return;
  }
  size_t limit=end+(end<edit.length);
  struct LineSpan *lines=malloc(count*sizeof *lines);
  char *buf=malloc(limit-begin);
  if (!lines || !buf) {
    free(lines);
    free(buf);
    edit.status=T_out_of_memory;
    desktop_invalidate();
    return;
  }
  size_t at=begin;
  for (size_t i=0;i<count;++i) {
    size_t stop=line_end(at);
    size_t length=stop-at;
    if (length && stop<edit.length && edit.text[stop-1]=='\r') --length;
    lines[i]=(struct LineSpan){(uint32_t)at,(uint32_t)length};
    at=stop+1;
  }
  if (mode==LINES_NATURAL_ASC) qsort(lines,count,sizeof *lines,line_natural_asc);
  else if (mode==LINES_NATURAL_DESC) qsort(lines,count,sizeof *lines,line_natural_desc);
  else if (mode!=LINES_REVERSE) qsort(lines,count,sizeof *lines,line_stable_compare);
  if (mode==LINES_UNIQUE) {
    size_t kept=1;
    for (size_t i=1;i<count;++i)
      if (line_content_compare(&lines[kept-1],&lines[i])) lines[kept++]=lines[i];
    count=kept;
    qsort(lines,count,sizeof *lines,line_position_compare);
  }
  size_t used=0;
  at=begin;
  for (size_t i=0;i<count;++i) {
    struct LineSpan row=lines[mode==LINES_DESC || mode==LINES_REVERSE ? count-1-i : i];
    memcpy(buf+used,edit.text+row.start,row.length);
    used+=row.length;
    size_t stop=i+1==count ? end : line_end(at);
    if (stop<edit.length) {
      if (stop>at && edit.text[stop-1]=='\r') buf[used++]='\r';
      buf[used++]='\n';
    }
    at=stop+1;
  }
  if (used!=limit-begin || memcmp(buf,edit.text+begin,used)) {
    bool forward=edit.cursor>edit.anchor;
    replace_selected(buf,used,begin,limit,forward ? begin+used : begin,forward ? begin : begin+used);
  }
  explicit_bzero(buf,used);
  free(buf);
  free(lines);
}

// 與縮排行為共用選取邊界。刪除末行時連同前一個換行移除。
static void delete_lines(void) {
  size_t begin = line_start(selection_begin()), end = selected_line_end();
  size_t column = column_at(selection_begin()), cursor;
  if (end < edit.length) {
    ++end;
    cursor = begin+(seek_column(end,column)-end);
  } else {
    if (begin) --begin;
    cursor = begin ? seek_column(line_start(begin),column) : 0;
  }
  replace_selected("",0,begin,end,cursor,cursor);
}

static bool line_padding(char c) { return c == ' ' || c == '\t'; }

// 在整個選取範圍外插行，複製相鄰行的前導空白，不切開原文。
static void insert_line(bool above) {
  size_t at = above ? line_start(selection_begin()) : selected_line_end();
  size_t start = above ? at : line_start(at), indent = 0;
  while (start+indent < edit.length && line_padding(edit.text[start+indent])) ++indent;
  if (indent+1 > LIMIT-edit.length) {
    edit.status = T_text_limit;
    desktop_invalidate();
    return;
  }
  char *buf = malloc(indent+1);
  if (!buf) { edit.status = T_out_of_memory; desktop_invalidate(); return; }
  memcpy(buf+(above ? 0 : 1),edit.text+start,indent);
  buf[above ? indent : 0] = '\n';
  size_t cursor = at+indent+(above ? 0 : 1);
  replace_selected(buf,indent+1,at,at,cursor,cursor);
  free(buf);
}

// 只重寫首尾接縫之間的文字。多行一次進入復原紀錄。
static void join_lines(void) {
  size_t begin = line_start(selection_begin()), first = line_end(begin);
  if (first == edit.length) return;
  size_t end = selected_line_end();
  if (end == first) end = line_end(first+1);
  size_t from = first;
  while (from > begin && line_padding(edit.text[from-1])) --from;
  size_t last_start = line_start(end), last = last_start;
  while (last < end && line_padding(edit.text[last])) ++last;
  char *buf = malloc(last-from);
  if (!buf) { edit.status = T_out_of_memory; desktop_invalidate(); return; }
  size_t used = 0;
  for (size_t at = first+1; at < last_start;) {
    size_t finish = line_end(at), next_line = finish+1;
    while (at < finish && line_padding(edit.text[at])) ++at;
    while (finish > at && line_padding(edit.text[finish-1])) --finish;
    if (at < finish) {
      if (from > begin || used) buf[used++] = ' ';
      memcpy(buf+used,edit.text+at,finish-at);
      used += finish-at;
    }
    at = next_line;
  }
  if (last < end && (from > begin || used)) buf[used++] = ' ';
  size_t cursor = from, anchor = from;
  if (edit.anchor != edit.cursor) {
    size_t limit = end-last+from+used;
    cursor = edit.cursor < edit.anchor ? begin : limit;
    anchor = edit.cursor < edit.anchor ? limit : begin;
  }
  replace_selected(buf,used,from,last,cursor,anchor);
  explicit_bzero(buf,used);
  free(buf);
}

static const char *line_comment_prefix(void) {
  static const struct { const char *prefix, *extensions; } styles[] = {
    {"//", "c h cc cpp cxx hh hpp cs go rs js jsx mjs cjs ts tsx java kt kts swift m mm dart scala php jsonc"},
    {"#", "py pyi sh zsh bash fish rb pl pm r yaml yml toml ps1 tcl jl cmake"},
    {"--", "sql lua hs elm adb ads"}
  };
  if (!*edit.name) return "//";
  if (!strcasecmp(edit.name,"Makefile") || !strcasecmp(edit.name,"Dockerfile") ||
      !strcasecmp(edit.name,"CMakeLists.txt")) return "#";
  const char *ext = strrchr(edit.name,'.');
  if (!ext || !ext[1]) return NULL;
  ++ext;
  for (size_t i=0;i<sizeof styles/sizeof *styles;++i) {
    const char *p=styles[i].extensions;
    while (*p) {
      size_t n=strcspn(p," ");
      if (!strncasecmp(ext,p,n) && !ext[n]) return styles[i].prefix;
      p+=n;
      if (*p) ++p;
    }
  }
  return NULL;
}

// 跳過縮排、空行及腳本第一行的直譯器宣告。
static size_t comment_start(size_t at,size_t stop) {
  if (!at && stop>=2 && !memcmp(edit.text,"#!",2)) return stop;
  while (at<stop && line_padding(edit.text[at])) ++at;
  return at;
}

static void format_line_edges(bool comment) {
  const char *prefix=comment ? line_comment_prefix() : "";
  if (!prefix) { edit.status=T_text_comment_unknown; desktop_invalidate(); return; }
  size_t begin=line_start(selection_begin()), end=selected_line_end(), n=strlen(prefix);
  if (begin==end) return;
  // 混合選取時所有有效行都加一層，下一次切換便能還原原有註解。
  bool remove=true;
  if (comment) {
    for (size_t at=begin;at<end;) {
      size_t stop=line_end(at), next=stop+1;
      if (stop>at && edit.text[stop-1]=='\r') --stop;
      size_t pos=comment_start(at,stop);
      if (pos<stop && (stop-pos<n || memcmp(edit.text+pos,prefix,n))) { remove=false; break; }
      at=next;
    }
  }
  size_t capacity=LIMIT-(edit.length-(end-begin));
  // 每個新增前綴至少對應一個原始字元，短選取不必配置整份文件的容量。
  size_t bound=(end-begin)*(remove ? 1 : n+2);
  if (capacity>bound) capacity=bound;
  char *buf=malloc(capacity);
  if (!buf) { edit.status=T_out_of_memory; desktop_invalidate(); return; }
  size_t used=0, cursor=edit.cursor, anchor=edit.anchor;
  for (size_t at=begin;at<end;) {
    size_t stop=line_end(at), next=stop<end ? stop+1 : stop;
    if (stop>at && edit.text[stop-1]=='\r') --stop;
    size_t pos=stop, drop=0, add=0;
    if (comment) {
      pos=comment_start(at,stop);
      if (pos<stop) {
        if (remove) drop=n+(pos+n<stop && edit.text[pos+n]==' ');
        else add=n+1;
      }
    } else {
      while (pos>at && line_padding(edit.text[pos-1])) --pos;
      drop=stop-pos;
    }
    if (next-at-drop+add>capacity-used) {
      edit.status=T_text_limit;
      desktop_invalidate();
      goto cleanup;
    }
    memcpy(buf+used,edit.text+at,pos-at);
    used+=pos-at;
    if (add) {
      memcpy(buf+used,prefix,n);
      used+=n;
      buf[used++]=' ';
    }
    size_t tail=next-pos-drop;
    memcpy(buf+used,edit.text+pos+drop,tail);
    used+=tail;
    size_t dc=indent_offset(edit.cursor,pos,drop,add), da=indent_offset(edit.anchor,pos,drop,add);
    cursor=add ? cursor+dc : cursor-dc;
    anchor=add ? anchor+da : anchor-da;
    at=next;
  }
  if (used!=end-begin) replace_selected(buf,used,begin,end,cursor,anchor);
cleanup:
  explicit_bzero(buf,used);
  free(buf);
}

static void indent_lines(bool outdent) {
  size_t begin = line_start(selection_begin()), end = selected_line_end();
  if (begin == end) return;
  size_t capacity = LIMIT-(edit.length-(end-begin));
  if (capacity > 2*(end-begin)) capacity = 2*(end-begin);
  char *buf = malloc(capacity);
  if (!buf) { edit.status = T_out_of_memory; desktop_invalidate(); return; }
  size_t used = 0, cursor = edit.cursor, anchor = edit.anchor;
  for (size_t at = begin; at < end;) {
    size_t stop = line_end(at), next = stop < end ? stop+1 : stop;
    size_t drop = 0, add = !outdent && stop > at;
    if (outdent) {
      if (edit.text[at] == '\t') drop = 1;
      else while (drop < 4 && edit.text[at+drop] == ' ') ++drop;
    }
    size_t copy = next-at-drop;
    if (add+copy > capacity-used) {
      edit.status = T_text_limit;
      desktop_invalidate();
      goto cleanup;
    }
    if (add) buf[used++] = '\t';
    memcpy(buf+used,edit.text+at+drop,copy);
    used += copy;
    size_t dc = indent_offset(edit.cursor,at,drop,add);
    size_t da = indent_offset(edit.anchor,at,drop,add);
    cursor = outdent ? cursor-dc : cursor+dc;
    anchor = outdent ? anchor-da : anchor+da;
    at = next;
  }
  if (used != end-begin) replace_selected(buf,used,begin,end,cursor,anchor);
cleanup:
  explicit_bzero(buf,used);
  free(buf);
}
static void history_apply(bool redo) {
  if (redo ? history.applied == history.count : !history.applied) return;
  const struct EditChange *change = history.items[redo ? history.applied++ : --history.applied];
  size_t start = change->start;
  if (redo) {
    history.revision = change->after;
    apply_edit(change->contents+change->removed,change->added,start,start+change->removed);
    edit.anchor = change->next_anchor;
    move_to(change->next_cursor,true);
  } else {
    history.revision = change->before;
    apply_edit(change->contents,change->removed,start,start+change->added);
    edit.anchor = change->anchor;
    move_to(change->cursor,true);
  }
}
static void find_scan(int direction,bool select) {
  if (!search.open) return;
  search.current = search.count = 0;
  size_t bytes = strlen(search.query.text);
  if (!bytes) return;
  size_t before = selection_begin(), after = selection_end();
  size_t candidate = 0, ordinal = 0, edge = 0;
  for (const char *p = edit.text; (p = strstr(p,search.query.text)); p += bytes) {
    size_t at = (size_t)(p-edit.text);
    ++search.count;
    if (at == before && at+bytes == after) search.current = search.count;
    if (search.count == 1 || direction < 0) edge = at;
    if (direction < 0 ? at < before : !ordinal && at >= (direction ? after : before)) {
      candidate = at;
      ordinal = search.count;
    }
  }
  if (select && search.count) {
    edit.anchor = ordinal ? candidate : edge;
    edit.cursor = edit.anchor+bytes;
    search.current = ordinal ? ordinal : direction < 0 ? search.count : 1;
    edit.reveal = true;
  }
}
static void field_replace(struct FindInput *field,const char *text,size_t length) {
  size_t begin = field->anchor < field->cursor ? field->anchor : field->cursor;
  size_t end = field->anchor > field->cursor ? field->anchor : field->cursor;
  size_t old = strlen(field->text);
  if (length >= FIND_BYTES-(old-(end-begin))) {
    search.notice = field == &search.location ? T_text_location_invalid : T_text_find_limit;
  } else {
    memmove(field->text+begin+length,field->text+end,old-end+1);
    memcpy(field->text+begin,text,length);
    field->anchor = field->cursor = begin+length;
    search.notice = 0;
    if (field == &search.query) {
      bool selected = search.current != 0;
      find_scan(0,true);
      if (selected && !search.current) edit.anchor = edit.cursor;
    }
  }
  input_caret_reset();
  desktop_invalidate();
}
static size_t field_step(const char *text,size_t index,bool backwards) {
  if (backwards) {
    while (index && ((unsigned char)text[--index]&0xc0) == 0x80) {}
  } else if (text[index]) {
    do ++index; while (((unsigned char)text[index]&0xc0) == 0x80);
  }
  return index;
}
void text_editor_insert(const char *text) {
  if (!text_editor_editing() || !*text) return;
  struct FindInput *field = find_field();
  if (field) {
    size_t length = strcspn(text,"\r\n");
    if (length) field_replace(field,text,length);
  } else replace(text,strlen(text),selection_begin(),selection_end());
}
void text_editor_delete(bool backward) {
  if (!text_editor_editing()) return;
  struct FindInput *field = find_field();
  if (field) {
    if (field->anchor == field->cursor)
      field->anchor = field_step(field->text,field->cursor,backward);
    field_replace(field,"",0);
    return;
  }
  size_t begin = selection_begin(), end = selection_end();
  if (begin == end) {
    if (backward) begin = previous(begin);
    else end = next(end);
  }
  replace("",0,begin,end);
}
bool text_editor_share_selection(char *out,size_t capacity) {
  if (!text_editor_has_selection() || find_field()) return false;
  size_t start=selection_begin(),n=selection_end()-start;
  if (!n || n>=capacity) return false;
  memcpy(out,edit.text+start,n);
  out[n]=0;
  return true;
}
bool text_editor_receive_text(const char *text,bool drop) {
  if (!text_editor_editing() || find_field() || !*text) return false;
  size_t begin=selection_begin(),end=selection_end(),n=strlen(text);
  if (n>LIMIT-(edit.length-(end-begin))) return false;
  return !drop || replace(text,n,begin,end);
}
void text_editor_copy(bool cut) {
  if (!text_editor_has_selection()) return;
  struct FindInput *field = find_field();
  char *text = field ? field->text : edit.text;
  size_t begin = field ? field->cursor : selection_begin(), end = field ? field->anchor : selection_end();
  if (begin > end) { size_t swap = begin; begin = end; end = swap; }
  if (end-begin >= CLIPBOARD_CAPACITY) {
    edit.status = T_text_clipboard_limit;
    desktop_invalidate();
    return;
  }
  char saved = text[end];
  text[end] = 0;
  clipboard_copy(text+begin);
  text[end] = saved;
  if (cut) text_editor_delete(false);
}

static void find_focus(enum EditorField field) {
  desktop_commit_input();
  search.focus = field;
  input_caret_reset();
  desktop_invalidate();
}
static void find_open(bool replacing) {
  desktop_commit_input();
  if (!search.open && edit.anchor != edit.cursor) {
    size_t start = selection_begin(), bytes = selection_end()-start;
    if (bytes < FIND_BYTES && !memchr(edit.text+start,'\n',bytes)) {
      memcpy(search.query.text,edit.text+start,bytes);
      search.query.text[bytes] = 0;
    }
  }
  search.open = true;
  search.locating = false;
  search.replacing = replacing;
  search.query.anchor = 0;
  search.query.cursor = strlen(search.query.text);
  search.notice = 0;
  find_focus(FIND_TEXT);
  find_scan(0,true);
}
static void find_close(void) {
  desktop_discard_input();
  search.open = search.replacing = search.locating = false;
  search.focus = DOCUMENT;
  search.notice = 0;
  edit.reveal = true;
  input_caret_reset();
  desktop_invalidate();
}
static void location_open(void) {
  desktop_commit_input();
  search.open = search.replacing = false;
  search.locating = true;
  search.notice = 0;
  struct FindInput *field = &search.location;
  snprintf(field->text,sizeof field->text,"%zu",row_at(edit.cursor)+1);
  field->anchor = 0;
  field->cursor = strlen(field->text);
  find_focus(LOCATION_TEXT);
}
static void location_submit(void) {
  desktop_commit_input();
  struct TextLocation position;
  if (parse_location(search.location.text,&position)) locate(position);
  else {
    search.notice = T_text_location_invalid;
    desktop_invalidate();
  }
}
static void find_move(int direction) {
  desktop_commit_input();
  search.notice = 0;
  find_scan(direction,true);
  input_caret_reset();
  desktop_invalidate();
}
static void find_apply(bool all) {
  desktop_commit_input();
  find_scan(0,false);
  if (!search.count || !strcmp(search.query.text,search.replacement.text)) return;
  size_t query = strlen(search.query.text), replacement = strlen(search.replacement.text);
  if (!all) {
    if (!search.current) find_scan(0,true);
    if (!replace(search.replacement.text,replacement,selection_begin(),selection_end())) return;
    find_scan(1,true);
  } else {
    size_t length = edit.length-search.count*query+search.count*replacement;
    if (length > LIMIT) {
      search.notice = T_text_limit;
      desktop_invalidate();
      return;
    }
    char *updated = malloc(length+1);
    if (!updated) {
      search.notice = T_out_of_memory;
      desktop_invalidate();
      return;
    }
    char *dst = updated;
    const char *src = edit.text, *hit;
    while ((hit = strstr(src,search.query.text))) {
      size_t unchanged = (size_t)(hit-src);
      memcpy(dst,src,unchanged);
      dst += unchanged;
      memcpy(dst,search.replacement.text,replacement);
      dst += replacement;
      src = hit+query;
    }
    strcpy(dst,src);
    bool changed = replace(updated,length,0,edit.length);
    explicit_bzero(updated,length);
    free(updated);
    if (!changed) return;
    move_to(0,false);
  }
  search.notice = all ? T_text_replaced_all : T_text_replaced_one;
  find_focus(DOCUMENT);
}
static bool find_field_key(unsigned key,bool shift) {
  struct FindInput *field = find_field();
  if (!field) return false;
  if (key == KEY_DELETE) {
    desktop_commit_input();
    text_editor_delete(false);
    return true;
  }
  if (key != KEY_LEFT && key != KEY_RIGHT && key != KEY_HOME && key != KEY_END) return false;
  desktop_commit_input();
  if (key == KEY_HOME) field->cursor = 0;
  else if (key == KEY_END) field->cursor = strlen(field->text);
  else if (!shift && field->anchor != field->cursor) {
    if ((field->anchor < field->cursor) == (key == KEY_LEFT)) field->cursor = field->anchor;
  } else field->cursor = field_step(field->text,field->cursor,key == KEY_LEFT);
  if (!shift) field->anchor = field->cursor;
  input_caret_reset();
  desktop_invalidate();
  return true;
}

static bool location_field_key(unsigned key,bool shift) {
  if (find_field_key(key,shift)) return true;
  if (key == KEY_BACKSPACE) { text_editor_delete(true); return true; }
  const char value = text_key(key,shift);
  if ((value >= '0' && value <= '9') || value == ':' || value == '-') field_replace(&search.location,&value,1);
  return value >= 32;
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
    edit.expected_version[0] = 0;
    edit.location = (struct TextLocation){0};
    desktop_invalidate();
  }
}
static void print_document(void) {
  desktop_commit_input();
  if (!edit.length || !print_view_open_text(*edit.name ? edit.name : tr(T_text_untitled),edit.text,edit.length)) {
    edit.status=edit.length ? T_print_stage_failed : T_print_empty_text;
    desktop_invalidate();
  }
}

// 搬移時只交換相鄰行的內容，保留行間分隔符。複製時只插入新增的部分。
void text_editor_move_lines(bool downward,bool duplicate) {
  if (edit.prompt || !text_editor_editing() || find_field() || desktop_commit_input()) return;
  size_t begin = line_start(selection_begin()), end = selected_line_end();
  size_t from = begin, to = end, dest = begin, length = end-begin;
  if (duplicate) {
    if (length+1 > LIMIT-edit.length) {
      edit.status = T_text_limit;
      desktop_invalidate();
      return;
    }
    from = to = downward ? end : begin;
    if (downward) dest = end+1;
  } else if (downward) {
    if (end == edit.length) return;
    to = line_end(end+1);
    dest = begin+(to-end);
  } else {
    if (!begin) return;
    from = dest = line_start(begin-1);
  }
  size_t size = duplicate ? length+1 : to-from;
  char *buf = malloc(size);
  if (!buf) { edit.status = T_out_of_memory; desktop_invalidate(); return; }
  size_t other = size-length-1;
  if (downward) {
    if (other) memcpy(buf,edit.text+end+1,other);
    buf[other] = '\n';
    memcpy(buf+other+1,edit.text+begin,length);
  } else {
    memcpy(buf,edit.text+begin,length);
    buf[length] = '\n';
    if (other) memcpy(buf+length+1,edit.text+from,other);
  }
  size_t cursor = dest+(edit.cursor-begin), anchor = dest+(edit.anchor-begin);
  // 搬到檔尾時，原本選取的換行可能已不存在。
  size_t limit = edit.length-(to-from)+size;
  replace_selected(buf,size,from,to,cursor > limit ? limit : cursor,anchor > limit ? limit : anchor);
  explicit_bzero(buf,size);
  free(buf);
}

size_t text_editor_line_request(const char *request,char *out,size_t capacity) {
  if (capacity < TEXT_EDITOR_POSITION_REPLY || strlen(request) < 34 || request[32] != '\t') return 0;
  const char *token = line_token();
  if (*token == '-' || memcmp(token,request,32)) return 0;
  const char *action = request+33;
  uint64_t before = history.revision;
  size_t cursor = edit.cursor, anchor = edit.anchor;
  if (!strcmp(action,"join")) join_lines();
  else if (!strcmp(action,"natural-asc")) order_lines(LINES_NATURAL_ASC);
  else if (!strcmp(action,"natural-desc")) order_lines(LINES_NATURAL_DESC);
  else if (!strcmp(action,"sort-asc")) order_lines(LINES_ASC);
  else if (!strcmp(action,"sort-desc")) order_lines(LINES_DESC);
  else if (!strcmp(action,"reverse")) order_lines(LINES_REVERSE);
  else if (!strcmp(action,"unique")) order_lines(LINES_UNIQUE);
  else if (!strcmp(action,"delete")) delete_lines();
  else if (!strcmp(action,"insert-above")) insert_line(true);
  else if (!strcmp(action,"insert-below")) insert_line(false);
  else if (!strcmp(action,"toggle-comment")) format_line_edges(true);
  else if (!strcmp(action,"trim-end")) format_line_edges(false);
  else if (!strcmp(action,"indent")) indent_lines(false);
  else if (!strcmp(action,"outdent")) indent_lines(true);
  else if (!strcmp(action,"move-up")) text_editor_move_lines(false,false);
  else if (!strcmp(action,"move-down")) text_editor_move_lines(true,false);
  else if (!strcmp(action,"copy-up")) text_editor_move_lines(false,true);
  else if (!strcmp(action,"copy-down")) text_editor_move_lines(true,true);
  else if (!strcmp(action,"undo")) history_apply(false);
  else if (!strcmp(action,"redo")) history_apply(true);
  else return 0;
  if (before == history.revision && cursor == edit.cursor && anchor == edit.anchor) return 0;
  return text_editor_position_reply(out,capacity,4);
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
      if (key == KEY_F || key == KEY_H) find_open(key == KEY_H);
      else if (key == KEY_P && !shift) print_document();
      else if (key == KEY_G && search.open) find_move(shift ? -1 : 1);
      else if (!shift && (key == KEY_G || key == KEY_L)) location_open();
      else if ((key == KEY_ENTER || key == KEY_KP_ENTER) && search.replacing) find_apply(shift);
      else if ((key == KEY_ENTER || key == KEY_KP_ENTER) && !find_field() && !desktop_commit_input())
        insert_line(shift);
      else if (key == KEY_S) {
        desktop_commit_input();
        if (shift) save_copy(false);
        else save(false);
      }
      else if (key == KEY_A) {
        desktop_commit_input();
        struct FindInput *field = find_field();
        if (field) {
          field->anchor = 0;
          field->cursor = strlen(field->text);
          desktop_invalidate();
        } else { edit.anchor = 0; move_to(edit.length,true); }
      }
      else if ((key == KEY_LEFTBRACE || key == KEY_RIGHTBRACE) && !find_field() && !desktop_commit_input())
        indent_lines(key == KEY_LEFTBRACE);
      else if (key == KEY_SLASH && !shift && !find_field() && !desktop_commit_input()) format_line_edges(true);
      else if (key == KEY_J && !find_field() && !desktop_commit_input()) {
        if (shift) format_line_edges(false);
        else join_lines();
      }
      else if (shift && (key==KEY_1 || key==KEY_2) && !find_field() && !desktop_commit_input())
        order_lines(key==KEY_1 ? LINES_NATURAL_ASC : LINES_NATURAL_DESC);
      else if (shift && (key==KEY_U || key==KEY_D || key==KEY_R || key==KEY_B) &&
               !find_field() && !desktop_commit_input())
        order_lines(key==KEY_U ? LINES_ASC : key==KEY_D ? LINES_DESC : key==KEY_R ? LINES_REVERSE : LINES_UNIQUE);
      else if (key == KEY_K && shift && !find_field() && !desktop_commit_input()) delete_lines();
      else if (key == KEY_Z && !find_field() && !desktop_commit_input()) history_apply(shift);
      else if (key == KEY_CUT) text_editor_copy(true);
    }
    return true;
  }
  if (!text_editor_editing()) return true;
  if (search.locating) {
    if (key == KEY_ESCAPE) { find_close(); keyboard_hide(); return true; }
    if (key == KEY_TAB) {
      find_focus(search.focus == LOCATION_TEXT ? DOCUMENT : LOCATION_TEXT);
      return true;
    }
    if (search.focus == LOCATION_TEXT && (key == KEY_ENTER || key == KEY_KP_ENTER)) {
      if (!desktop_commit_input()) location_submit();
      return true;
    }
    if (search.focus == LOCATION_TEXT && location_field_key(key,shift)) return true;
  }
  if (search.open) {
    if (key == KEY_ESCAPE) { find_close(); return true; }
    if (key == KEY_F3) { find_move(shift ? -1 : 1); return true; }
    if (find_field()) {
      if (key == KEY_TAB) {
        enum EditorField focus = DOCUMENT;
        if (search.replacing && (search.focus == FIND_TEXT) != shift)
          focus = shift ? FIND_TEXT : REPLACE_TEXT;
        find_focus(focus);
        return true;
      }
      if (key == KEY_ENTER || key == KEY_KP_ENTER) {
        if (!desktop_commit_input()) {
          if (search.focus == REPLACE_TEXT) find_apply(false);
          else find_move(shift ? -1 : 1);
        }
        return true;
      }
      if (find_field_key(key,shift)) return true;
    }
  }
  if (key == KEY_TAB) {
    if (!desktop_commit_input()) {
      if (shift || edit.anchor != edit.cursor) indent_lines(shift);
      else text_editor_insert("\t");
    }
    return true;
  }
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
  return !(key == KEY_BACKSPACE || text_key(key,shift) >= 32);
}

static int document_top(void) {
  return TOP+FIND_ROW*(search.open+search.replacing+search.locating);
}
static int visible_rows(int h) {
  int bottom = h-42;
  const struct Window *win=window_get(WIN_TEXT_EDITOR);
  bottom=keyboard_content_height_for(win->x+2,win->y+36,win->w-4,bottom);
  int available = bottom-document_top();
  return available > STEP ? available/STEP : 1;
}
static struct ScrollBar bar(int w,int h) {
  int rows = visible_rows(h);
  return scroll_bar((struct ControlRect){w-32,document_top(),20,rows*STEP},edit.lines,(size_t)rows,edit.top);
}
void text_editor_scroll(int lines,int h) {
  if (!edit.text) return;
  edit.top = scroll_step(edit.top,scroll_last(edit.lines,(size_t)visible_rows(h)),lines);
  edit.reveal = false;
  scroll_bar_show(&edit.scroll,hal.millis());
  desktop_invalidate();
}
enum ToolbarAction { TOOL_NEW, TOOL_OPEN, TOOL_FIND, TOOL_LOCATION, TOOL_PRINT, TOOL_COPY, TOOL_SAVE, TOOL_ACTIONS };
static bool action_visible(enum ToolbarAction action) {
  if (action == TOOL_PRINT) return text_editor_editing() && edit.length;
  if (action == TOOL_LOCATION) return text_editor_editing();
  return action != TOOL_COPY || (*edit.path && !edit.conflict);
}
static struct ControlRect toolbar_box(enum ToolbarAction action,int w) {
  int create = 38, open = 38;
  switch (action) {
  case TOOL_NEW: return (struct ControlRect){14,10,create,36};
  case TOOL_OPEN: return (struct ControlRect){22+create,10,open,36};
  case TOOL_FIND: return (struct ControlRect){30+create+open,10,36,36};
  case TOOL_LOCATION: return (struct ControlRect){74+create+open,10,36,36};
  case TOOL_PRINT: return (struct ControlRect){118+create+open,10,36,36};
  case TOOL_COPY: return (struct ControlRect){w-102,10,40,36};
  case TOOL_SAVE: return (struct ControlRect){w-54,10,40,36};
  default: return (struct ControlRect){0};
  }
}
static void toolbar_action(enum ToolbarAction action) {
  if (edit.operation) return;
  if (action == TOOL_NEW) request_new_document();
  else if (action == TOOL_OPEN) request_open_document();
  else if (text_editor_editing()) {
    if (action == TOOL_PRINT) { print_document(); return; }
    if (action == TOOL_LOCATION) {
      if (search.locating) { find_close(); keyboard_hide(); }
      else location_open();
      return;
    }
    if (action == TOOL_FIND) {
      if (search.open) find_close();
      else find_open(false);
      return;
    }
    desktop_commit_input();
    if (action == TOOL_COPY) save_copy(false);
    else save(false);
  }
}
static struct ControlRect prompt_button(int w,int h,int index) {
  return (struct ControlRect){w/2-172+index*116,h/2+16,108,36};
}
static bool text_editor_text_hit(int x,int y,int w,int h) {
  int top = document_top();
  return text_editor_editing() && x >= 16 && x < w-32 && y >= top && y < top+visible_rows(h)*STEP;
}
enum FindAction { FIND_PREVIOUS, FIND_NEXT, FIND_TOGGLE_REPLACE, FIND_CLOSE, REPLACE_ONE, REPLACE_ALL, FIND_ACTIONS };
static struct ControlRect find_box(enum FindAction action,int w) {
  if (action < REPLACE_ONE) return (struct ControlRect){w-161+36*(int)action,TOP,32,34};
  return (struct ControlRect){w-233+110*(int)(action-REPLACE_ONE),TOP+FIND_ROW,104,34};
}
static struct ControlRect field_box(enum EditorField field,int w) {
  if (field == REPLACE_TEXT) return (struct ControlRect){20,TOP+FIND_ROW,w-257,34};
  if (field == LOCATION_TEXT) return (struct ControlRect){20,TOP,w-117,34};
  return (struct ControlRect){20,TOP,w-283,34};
}
static enum EditorField field_at(int x,int y,int w) {
  if (search.open && control_contains(field_box(FIND_TEXT,w),x,y)) return FIND_TEXT;
  if (search.replacing && control_contains(field_box(REPLACE_TEXT,w),x,y)) return REPLACE_TEXT;
  if (search.locating && control_contains(field_box(LOCATION_TEXT,w),x,y)) return LOCATION_TEXT;
  return DOCUMENT;
}
bool text_editor_pointer_field(int x,int y,int w,int h) {
  return text_editor_editing() && (field_at(x,y,w)!=DOCUMENT || text_editor_text_hit(x,y,w,h));
}
bool text_editor_context_field(int x,int y,int w,int h) {
  if (!text_editor_editing()) return false;
  enum EditorField field = field_at(x,y,w);
  if (field == DOCUMENT && !text_editor_text_hit(x,y,w,h)) return false;
  if (search.focus != field) find_focus(field);
  return true;
}
static int field_glyph(const char **cursor,char glyph[5]) {
  size_t bytes = field_step(*cursor,0,false);
  if (bytes > 4) bytes = 4;
  memcpy(glyph,*cursor,bytes);
  glyph[bytes] = 0;
  *cursor += bytes;
  if (glyph[0] == '\t') strcpy(glyph,"    ");
  return text_width(glyph);
}
static size_t visible_field_start(const struct FindInput *field,int width) {
  const char *start = field->text, *first = start;
  char glyph[5];
  int measured = 0;
  for (const char *p = start; (size_t)(p-start) < field->cursor; ) measured += field_glyph(&p,glyph);
  while (measured > width && (size_t)(first-start) < field->cursor) measured -= field_glyph(&first,glyph);
  return (size_t)(first-start);
}
static size_t field_hit(const struct FindInput *field,struct ControlRect box,int x) {
  const char *start = field->text;
  const char *p = start+visible_field_start(field,box.w-23);
  int pen = box.x+10;
  while (*p) {
    const char *next = p;
    char glyph[5];
    int width = field_glyph(&next,glyph);
    if (pen+width/2 > x) break;
    pen += width;
    p = next;
  }
  return (size_t)(p-start);
}
static bool find_tap(int x,int y,int w,bool extend) {
  enum EditorField target = field_at(x,y,w);
  if (target != DOCUMENT) {
    bool same = search.focus == target;
    find_focus(target);
    struct FindInput *field = find_field();
    field->cursor = field_hit(field,field_box(target,w),x);
    if (!extend || !same) field->anchor = field->cursor;
    return true;
  }
  for (enum FindAction action = FIND_PREVIOUS; action < FIND_ACTIONS; ++action) {
    if (action >= REPLACE_ONE && !search.replacing) break;
    if (!control_contains(find_box(action,w),x,y)) continue;
    switch (action) {
    case FIND_PREVIOUS: find_move(-1); break;
    case FIND_NEXT: find_move(1); break;
    case FIND_TOGGLE_REPLACE:
      search.replacing = !search.replacing;
      if (!search.replacing && search.focus == REPLACE_TEXT) find_focus(FIND_TEXT);
      edit.reveal = true;
      desktop_invalidate();
      break;
    case FIND_CLOSE: find_close(); break;
    case REPLACE_ONE: find_apply(false); break;
    case REPLACE_ALL: find_apply(true); break;
    default: break;
    }
    return true;
  }
  return false;
}
static void draw_find_field(enum EditorField id,int w) {
  const struct FindInput *field = id == FIND_TEXT ? &search.query :
                                  id == LOCATION_TEXT ? &search.location : &search.replacement;
  struct ControlRect box = field_box(id,w);
  bool focused = search.focus == id && text_editor_find_focused() && window_focus() == WIN_TEXT_EDITOR;
  control_field(box.x,box.y,box.w,box.h,focused);
  int x = box.x+10, right = box.x+box.w-10, caret = x;
  if (*field->text) {
    size_t lo = field->anchor < field->cursor ? field->anchor : field->cursor;
    size_t hi = field->anchor > field->cursor ? field->anchor : field->cursor;
    size_t from = focused ? visible_field_start(field,box.w-23) : 0;
    for (const char *p = field->text+from; ; ) {
      size_t index = (size_t)(p-field->text);
      if (index == field->cursor) caret = x;
      if (!*p) break;
      char glyph[5];
      int width = field_glyph(&p,glyph);
      if (x+width > right) break;
      if (focused && index >= lo && index < hi) rect(x,box.y+6,width,22,TINT);
      label(x,box.y+9,glyph,INK,1,right);
      x += width;
    }
  } else {
    unsigned hint = id == FIND_TEXT ? T_files_search :
                    id == LOCATION_TEXT ? T_text_location_hint : T_text_replacement;
    label(x+4,box.y+9,tr(hint),DIM,1,right);
  }
  if (focused) {
    char composing[192] = "";
    desktop_input_preview(composing,sizeof composing);
    input_caret(caret,box.y+7,2,20,ACCENT,*composing ? composing : field->text);
    if (*composing && !keyboard_visible())
      label(w/2,box.y+35,composing,ACCENT,1,w-15);
  }
}
static struct ControlRect location_button(bool close,int w) {
  return (struct ControlRect){w-(close ? 50 : 90),TOP,32,34};
}
static bool location_tap(int x,int y,int w,bool extend) {
  if (control_contains(location_button(false,w),x,y)) location_submit();
  else if (control_contains(location_button(true,w),x,y)) { find_close(); keyboard_hide(); }
  else if (field_at(x,y,w) == LOCATION_TEXT) {
    find_focus(LOCATION_TEXT);
    struct ControlRect box = field_box(LOCATION_TEXT,w);
    search.location.cursor = field_hit(&search.location,box,x);
    if (!extend) search.location.anchor = search.location.cursor;
  } else return false;
  return true;
}
static void draw_find(int w) {
  draw_find_field(FIND_TEXT,w);
  if (*search.query.text) {
    char count[32];
    snprintf(count,sizeof count,"%zu/%zu",search.current,search.count);
    row_label(w-259,TOP,94,34,count,DIM,1,true);
  }
  static const unsigned titles[] = {T_hint_previous_match,T_hint_next_match,T_text_find_replace,T_hint_close_search};
  static const enum Icon icons[] = {IC_UP,IC_DOWN,IC_RELOAD,IC_CLOSE};
  for (enum FindAction action = FIND_PREVIOUS; action <= FIND_CLOSE; ++action)
    control_icon_action(find_box(action,w),icons[action],titles[action],action == FIND_TOGGLE_REPLACE && search.replacing);
  if (!search.replacing) return;
  draw_find_field(REPLACE_TEXT,w);
  for (enum FindAction action = REPLACE_ONE; action <= REPLACE_ALL; ++action) {
    struct ControlRect box = find_box(action,w);
    const char *caption = tr(action == REPLACE_ONE ? T_text_replace_one : T_text_replace_all);
    control_face(box.x,box.y,box.w,box.h,false);
    row_label(box.x,box.y,box.w,box.h,caption,search.count ? INK : DIM,1,true);
  }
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
  size_t start = row_start(edit.top+(size_t)(y-document_top())/STEP);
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
struct EditorFooter {
  struct ControlRect box;
  unsigned notice;
  char value[192];
};
static struct EditorFooter editor_footer(int w,int h) {
  struct EditorFooter footer = {0};
  if (search.notice == T_text_location_range || (search.locating && search.notice) ||
      (search.open && search.notice && (!edit.status || edit.status == T_text_saved)))
    footer.notice = search.notice;
  else if (edit.status || edit.dirty) footer.notice = edit.status ? edit.status : T_text_unsaved;
  if (!text_editor_editing()) return footer;
  int left = 16 + (footer.notice ? text_width(tr(footer.notice))+16 : 0);
  int available = w-16-left;
  if (available <= 0) return footer;
  struct EditorStats stats = editor_stats();
  char caret[80];
  snprintf(caret,sizeof caret,"%s %zu  %s %zu",tr(T_text_caret_line),stats.row,
           tr(T_text_caret_column),stats.column);
  if (stats.chars) {
    snprintf(footer.value,sizeof footer.value,"%s %zu  %s %zu  ·  %s",
             tr(T_text_selection_lines),stats.lines,tr(T_text_selection_chars),stats.chars,caret);
    if (text_width(footer.value) > available)
      snprintf(footer.value,sizeof footer.value,"%s %zu  ·  %zu:%zu",
               tr(T_text_selection_chars),stats.chars,stats.row,stats.column);
  } else snprintf(footer.value,sizeof footer.value,"%s",caret);
  if (text_width(footer.value) > available)
    snprintf(footer.value,sizeof footer.value,"%zu:%zu",stats.row,stats.column);
  int width = text_width(footer.value);
  if (width <= available) footer.box = (struct ControlRect){w-16-width,h-33,width,30};
  return footer;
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
  if (y >= h-33 && control_contains(editor_footer(w,h).box,x,y)) {
    char composing[192] = "";
    if (!find_field() && !keyboard_visible()) desktop_input_preview(composing,sizeof composing);
    if (!*composing) toolbar_action(TOOL_LOCATION);
    return;
  }
  if (text_editor_editing() && search.open && find_tap(x,y,w,extend)) return;
  if (text_editor_editing() && search.locating && location_tap(x,y,w,extend)) return;
  if (edit.text && scroll_bar_press(bar(w,h),&edit.scroll,x,y,hal.millis(),&edit.top)) {
    edit.reveal = false;
    desktop_invalidate();
  } else if (text_editor_text_hit(x,y,w,h)) {
    find_focus(DOCUMENT);
    move_to(hit_text(x,y),extend);
    edit.selecting = true;
  }
}
void text_editor_draw(int w,int h) {
  const unsigned captions[] = {T_text_new,T_open,T_text_find,T_text_location,T_print_send,T_picker_save_title,
                               edit.conflict ? T_picker_save_title : T_files_confirm};
  const enum Icon icons[] = {IC_NEW,IC_FOLDER,IC_SEARCH,IC_FORWARD,IC_PRINTER,IC_COPY,edit.conflict ? IC_COPY : IC_DISK};
  for (enum ToolbarAction action = TOOL_NEW; action < TOOL_ACTIONS; ++action) {
    if (!action_visible(action)) continue;
    struct ControlRect button = toolbar_box(action,w);
    bool primary = action == TOOL_SAVE && text_editor_editing() && (edit.dirty || !*edit.path);
    bool active = (action == TOOL_FIND && search.open) || (action == TOOL_LOCATION && search.locating);
    control_icon_action(button,icons[action],captions[action],primary || active);
  }
  if (edit.text) label(17,53,*edit.name ? edit.name : tr(T_text_untitled),DIM,1,w-16);
  if (search.open) draw_find(w);
  if (search.locating) {
    draw_find_field(LOCATION_TEXT,w);
    control_icon_action(location_button(false,w),IC_CHECK,T_text_location_go,true);
    control_icon_action(location_button(true,w),IC_CLOSE,T_cancel_action,false);
  }
  int top = document_top();
  control_card(12,top-4,w-24,h-top-33);
  char composing[192] = "";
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
      struct EditorStats stats = editor_stats();
      size_t row = stats.row-1, col = stats.column-1;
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
      int y = top+(int)i*STEP, x = 59, caret = -1;
      size_t end = line_end(start), at = seek_column(start,edit.left);
      char line[16];
      snprintf(line,sizeof line,"%zu",edit.top+i+1);
      row_label(17,y,37,STEP,line,DIM,1,false);
      while (at <= end) {
        if (text_editor_editing() && !find_field() && window_focus() == WIN_TEXT_EDITOR && at == edit.cursor) caret = x;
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
        desktop_input_preview(composing,sizeof composing);
        input_caret(caret,y+3,2,16,ACCENT,composing);
      }
      if (end == edit.length) break;
      start = end+1;
    }
    scroll_bar_draw(bar(w,h),&edit.scroll);
  }
  if (edit.operation) {
    linux_activity(16,h-32,ACCENT);
    label(44,h-27,tr(edit.operation == LOADING ? T_monitor_loading : T_text_saving),DIM,1,w-15);
  } else {
    struct EditorFooter footer = editor_footer(w,h);
    bool preview = *composing && !keyboard_visible();
    if (footer.notice) label(16,h-27,tr(footer.notice),DIM,1,preview ? w/2-8 : w-15);
    if (preview) label(w/2,h-27,composing,ACCENT,1,w-15);
    else if (footer.box.w) {
      control_hint(footer.box,T_text_caret_jump);
      label(footer.box.x,h-27,footer.value,ACCENT,1,w-15);
    }
  }
  if (edit.prompt) {
    control_hint_block((struct ControlRect){0,0,w,h});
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

const char *text_editor_share_source(void) {
  return edit.text && !edit.dirty && !edit.operation && !edit.prompt ? edit.origin : NULL;
}
