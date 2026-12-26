#define _POSIX_C_SOURCE 200809L
#include "character-view.h"
#include "clipboard.h"
#include "../ui/collection.h"
#include "../ui/control-text.h"
#include "../ui/input-text.h"
#include "../monitor/monitor-view.h"
#include "strings.h"
#include "../ui/surface.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { GRID_TOP = 101, CELL = 44, FOOT = 76, MAX_RESULTS = 64, DELAY_MS = 130, TIMEOUT_MS = 3000 };
enum Field { SEARCH, GROUP, RESULTS, FIELDS };
static const struct {
  const char *key;
  unsigned title;
} groups[] = {
  {"common",T_characters_common}, {"math",T_characters_math}, {"arrows",T_characters_arrows},
  {"currency",T_characters_currency}, {"punctuation",T_characters_punctuation},
  {"shapes",T_characters_shapes}, {"letters",T_characters_letters},
};
enum { GROUPS = sizeof groups/sizeof *groups };
struct Character { char code[10], glyph[5], name[96]; };
static struct {
  char query[DESKTOP_EDIT_BYTES], requested[DESKTOP_EDIT_BYTES];
  unsigned group;
  enum Field field;
  struct Character rows[MAX_RESULTS];
  size_t count, selected, top;
  struct ScrollBarInput scroll;
  uint64_t due, started;
  bool failed, copied;
} view;
static struct {
  pid_t child;
  int fd;
  bool discard, eof;
  size_t used;
  char data[MAX_RESULTS*(sizeof(struct Character)+3)+1];
} worker = {.fd=-1};

static void close_stream(void) {
  if (worker.fd >= 0) close(worker.fd);
  worker.fd = -1;
}
static void discard_worker(void) {
  if (!worker.child || worker.discard) return;
  worker.discard = true;
  close_stream();
  kill(worker.child,SIGTERM);
}
static void schedule(uint64_t now,unsigned delay) {
  memcpy(view.requested,view.query,sizeof view.query);
  discard_worker();
  view.count = view.selected = view.top = 0;
  view.scroll = (struct ScrollBarInput){0};
  view.due = now + delay;
  if (!view.due) view.due = 1;
  view.started = now;
  view.failed = view.copied = false;
  desktop_invalidate();
}

void character_view_open(void) {
  if (!window_get(WIN_CHARACTERS)->open) schedule(hal.millis(),0);
  window_open(WIN_CHARACTERS);
}
void character_view_close(void) {
  discard_worker();
  memset(&view,0,sizeof view);
}
char *character_view_editor(void) { return view.field == SEARCH ? view.query : NULL; }
char *character_view_query(void) { return view.query; }
const char *character_view_copy_text(void) {
  if (view.field == SEARCH) return view.query;
  return !strcmp(view.query,view.requested) && view.selected < view.count ?
         view.rows[view.selected].glyph : NULL;
}

static bool parse_results(void) {
  char *line = worker.data;
  const char *end = worker.data + worker.used;
  struct Character rows[MAX_RESULTS];
  size_t count = 0;
  while (line < end) {
    char *next = memchr(line,'\n',(size_t)(end-line));
    if (!next || count == MAX_RESULTS) return false;
    *next = 0;
    char *glyph = strchr(line,'\t');
    if (!glyph) return false;
    *glyph++ = 0;
    char *name = strchr(glyph,'\t');
    if (!name) return false;
    *name++ = 0;
    size_t code_size = strlen(line), glyph_size = strlen(glyph), name_size = strlen(name);
    if (code_size < 6 || code_size >= sizeof rows[0].code || strncmp(line,"U+",2) ||
        strspn(line+2,"0123456789ABCDEF") != code_size-2 ||
        !glyph_size || glyph_size >= sizeof rows[0].glyph || name_size >= sizeof rows[0].name)
      return false;
    const char *scalar = glyph;
    if (next_unicode(&scalar) != strtoul(line+2,NULL,16) || scalar != glyph+glyph_size) return false;
    if (strspn(name,"ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 -") != name_size) return false;
    memcpy(rows[count].code,line,code_size+1);
    memcpy(rows[count].glyph,glyph,glyph_size+1);
    memcpy(rows[count].name,name,name_size+1);
    ++count;
    line = next+1;
  }
  memcpy(view.rows,rows,count*sizeof rows[0]);
  view.count = count;
  view.selected = view.top = 0;
  return true;
}

static void finish_worker(uint64_t now) {
  if (worker.fd >= 0) {
    while (worker.used < sizeof worker.data-1) {
      ssize_t n = read(worker.fd,worker.data+worker.used,sizeof worker.data-1-worker.used);
      if (n > 0) { worker.used += (size_t)n; continue; }
      if (n < 0 && errno == EINTR) continue;
      if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
      worker.eof = n == 0;
      close_stream();
      break;
    }
    if (worker.used == sizeof worker.data-1 || now-view.started >= TIMEOUT_MS) {
      close_stream();
      kill(worker.child,SIGTERM);
    }
    if (worker.fd >= 0) return;
  }
  int status;
  pid_t done = waitpid(worker.child,&status,WNOHANG);
  if (!done || (done < 0 && errno == EINTR)) return;
  if (!worker.discard) {
    view.failed = done != worker.child || !WIFEXITED(status) || WEXITSTATUS(status) != 0 ||
                  !worker.eof || memchr(worker.data,0,worker.used) || !parse_results();
    desktop_invalidate();
  }
  worker.child = 0;
}

static void begin_worker(void) {
  char *args[] = {"agenticos","--characters","--category",(char *)groups[view.group].key,
                  "--",view.requested,NULL};
  view.due = 0;
  worker.child = desktop_start_helper("/opt/agenticos/agenticos",args,&worker.fd,false);
  worker.used = 0;
  worker.discard = worker.eof = false;
  if (worker.child <= 0) {
    worker.child = 0;
    view.failed = true;
  } else if (fcntl(worker.fd,F_SETFL,O_NONBLOCK) < 0 || shutdown(worker.fd,SHUT_WR) < 0) {
    close_stream();
    kill(worker.child,SIGTERM);
  }
  desktop_invalidate();
}

void character_view_tick(uint64_t now) {
  if (window_get(WIN_CHARACTERS)->open && strcmp(view.query,view.requested)) {
    view.field = SEARCH;
    schedule(now,DELAY_MS);
  }
  if (worker.child) finish_worker(now);
  if (view.due && now >= view.due && !worker.child) begin_worker();
  if (scroll_bar_tick(&view.scroll,now) && window_content_visible(WIN_CHARACTERS)) desktop_invalidate();
}
unsigned character_view_wait(uint64_t now,unsigned idle_ms) {
  if (worker.child) return idle_ms < 25 ? idle_ms : 25;
  if (!view.due) return idle_ms;
  if (now >= view.due) return 0;
  return view.due-now < idle_ms ? (unsigned)(view.due-now) : idle_ms;
}

static struct ControlRect copy_box(int w) { return control_quick_button(w-52,11); }
static struct ControlRect input_box(int w) {
  return (struct ControlRect){12,10,copy_box(w).x-20,38};
}
bool character_view_input_hit(int x,int y,int w) {
  struct ControlRect field=input_box(w);
  return control_contains(field,x,y) && (!*view.query || !control_contains(control_search_clear_box(field),x,y));
}
static void group_boxes(int w,struct ControlRect boxes[GROUPS]) {
  int widths[GROUPS], needed = 0;
  for (unsigned i=0;i<GROUPS;++i) {
    widths[i] = text_width(tr(groups[i].title))+10;
    needed += widths[i];
  }
  int room = w-24, cumulative = 0, x = 12;
  if (room<needed) {
    for (unsigned i=0;i<GROUPS;++i) {
      boxes[i]=control_segment((struct ControlRect){12,56,room+4,34},i,GROUPS);
      boxes[i].w-=4;
    }
    return;
  }
  for (int i=0;i<GROUPS;++i) {
    cumulative += widths[i];
    int right = 12+cumulative+(room-needed)*(i+1)/GROUPS;
    boxes[i] = (struct ControlRect){x,56,right-x-4,34};
    x = right;
  }
}
struct Grid { int cols, rows; };
static struct Grid grid(int w,int h) {
  return (struct Grid){(w-42)/CELL,(h-GRID_TOP-FOOT)/CELL};
}
static struct ScrollBar grid_bar(int w,int h) {
  struct Grid g = grid(w,h);
  size_t total = g.cols > 0 ? (view.count+(size_t)g.cols-1)/(size_t)g.cols : 0;
  return scroll_bar((struct ControlRect){w-27,GRID_TOP,20,g.rows*CELL},
                    total,g.rows > 0 ? (size_t)g.rows : 0,view.top);
}
static struct ControlRect cell(int col,int row) {
  return (struct ControlRect){12+col*CELL,GRID_TOP+row*CELL,CELL-4,CELL-4};
}
static void select_character(size_t index,struct Grid g) {
  if (index >= view.count || g.cols < 1 || g.rows < 1) return;
  size_t row = index/(size_t)g.cols;
  if (row < view.top) view.top = row;
  else if (row-view.top >= (size_t)g.rows) view.top = row-(size_t)g.rows+1;
  view.selected = index;
  view.field = RESULTS;
  view.copied = false;
  scroll_bar_show(&view.scroll,hal.millis());
  desktop_invalidate();
}
static void select_group(unsigned group) {
  desktop_discard_input();
  view.group = group;
  view.query[0] = 0;
  view.field = GROUP;
  schedule(hal.millis(),0);
}
static void copy_selected(void) {
  if (strcmp(view.query,view.requested) || view.selected >= view.count) return;
  clipboard_copy(view.rows[view.selected].glyph);
  view.copied = true;
  desktop_invalidate();
}

void character_view_draw(int w,int h) {
  struct ControlRect input = input_box(w);
  bool focused = window_focus() == WIN_CHARACTERS && view.field == SEARCH;
  control_field(input.x,input.y,input.w,input.h,focused);
  linux_icon(IC_SEARCH,input.x+8,input.y+8,21,DIM,0);
  input_draw_line(input.x+37,input.y+10,control_search_end(input,*view.query,T_hint_clear_search),view.query,tr(T_characters_search),focused);
  if (h < GRID_TOP) return;
  struct ControlRect boxes[GROUPS];
  group_boxes(w,boxes);
  static const char *const symbols[GROUPS]={"★","±","→","$","!?","◆","Aa"};
  bool compact=false;
  for (unsigned i=0;i<GROUPS;++i)
    if (text_width_pixels(tr(groups[i].title),12)>boxes[i].w-6) compact=true;
  for (unsigned i=0;i<GROUPS;++i) {
    struct ControlRect box = boxes[i];
    bool active = i==view.group && !*view.query;
    bool cursor = i==view.group && view.field==GROUP && window_focus()==WIN_CHARACTERS;
    if (cursor) rounded(box.x-1,box.y-1,box.w+2,box.h+2,CONTROL_RADIUS,ACCENT);
    control_row(box.x,box.y,box.w,box.h,active);
    if (compact) control_hint(box,groups[i].title);
    control_fit_caption((struct ControlRect){box.x+3,box.y,box.w-6,box.h},
                        compact ? symbols[i] : tr(groups[i].title),active ? ACCENT : INK,
                        linux_font_pixels(compact ? 17 : 15),true);
  }
  if (view.due || (worker.child && !worker.discard)) {
    linux_activity(16,GRID_TOP,ACCENT);
    label(46,GRID_TOP+3,tr(T_characters_loading),DIM,1,w-12);
    return;
  }
  if (!view.count) {
    if (view.failed) control_icon_action(copy_box(w),IC_RELOAD,T_hardware_refresh,false);
    control_status_card((struct ControlRect){12,GRID_TOP,w-24,h-GRID_TOP-12},
                        view.failed ? IC_INFO : IC_SEARCH,view.failed ? T_characters_failed : T_characters_empty,
                        view.failed ? T_characters_retry_hint : T_characters_search,view.failed);
    return;
  }
  struct Grid g = grid(w,h);
  if (g.cols < 1 || g.rows < 1) return;
  control_icon_action(copy_box(w),IC_COPY,T_clipboard_copy,false);
  struct ScrollBar bar = grid_bar(w,h);
  if (view.top > bar.last) view.top = bar.last;
  size_t at = view.top*(size_t)g.cols;
  for (int row=0;row<g.rows && at<view.count;++row)
    for (int col=0;col<g.cols && at<view.count;++col,++at) {
      struct ControlRect r = cell(col,row);
      control_row(r.x,r.y,r.w,r.h,at==view.selected);
      row_label(r.x,r.y,r.w,r.h,view.rows[at].glyph,at==view.selected ? ACCENT : INK,2,true);
    }
  scroll_bar_draw(bar,&view.scroll);
  const struct Character *item = &view.rows[view.selected];
  rect(12,h-FOOT,w-24,1,LINE);
  label(16,h-64,item->code,INK,1,w-16);
  if (view.copied)
    label(30+text_width(item->code),h-64,tr(T_characters_copied),ACCENT,1,w-16);
  wrap(16,h-44,w-16,*item->name ? item->name : tr(T_characters_unnamed),h-44,h-6,INK);
}

void character_view_tap(int x,int y,int w,int h) {
  if (*view.query && control_contains(control_search_clear_box(input_box(w)),x,y)) {
    select_group(view.group);
    view.field=SEARCH;
    input_caret_reset();
    return;
  }
  if (character_view_input_hit(x,y,w)) { view.field = SEARCH; input_caret_reset(); return; }
  struct ControlRect boxes[GROUPS];
  group_boxes(w,boxes);
  for (unsigned i=0;i<GROUPS;++i) {
    if (!control_contains(boxes[i],x,y)) continue;
    select_group(i);
    return;
  }
  if (!view.count) {
    if (view.failed && control_contains(copy_box(w),x,y)) schedule(hal.millis(),0);
    return;
  }
  if (control_contains(copy_box(w),x,y)) { copy_selected(); return; }
  if (scroll_bar_press(grid_bar(w,h),&view.scroll,x,y,hal.millis(),&view.top)) { desktop_invalidate(); return; }
  struct Grid g = grid(w,h);
  if (x < 12 || y < GRID_TOP || g.cols < 1 || g.rows < 1) return;
  int col = (x-12)/CELL, row = (y-GRID_TOP)/CELL;
  if (col < g.cols && row < g.rows && control_contains(cell(col,row),x,y))
    select_character((view.top+(size_t)row)*(size_t)g.cols+(size_t)col,g);
}
bool character_view_key(unsigned key,bool down,bool shift,int w,int h) {
  if (key==KEY_F5) {
    if (down) schedule(hal.millis(),0);
    return true;
  }
  if (key == KEY_ESCAPE) {
    if (down) window_close(WIN_CHARACTERS);
    return true;
  }
  if (key == KEY_TAB) {
    if (down) {
      desktop_commit_input();
      view.field = (enum Field)((view.field+(shift ? FIELDS-1 : 1))%FIELDS);
      input_caret_reset();
      desktop_invalidate();
    }
    return true;
  }
  if (key == KEY_ENTER || key == KEY_KP_ENTER) {
    if (down && !desktop_commit_input() && view.field != GROUP) copy_selected();
    return true;
  }
  bool horizontal = key==KEY_LEFT || key==KEY_RIGHT;
  if (view.field == GROUP && horizontal) {
    if (down) select_group((view.group+(key==KEY_LEFT ? GROUPS-1 : 1))%GROUPS);
    return true;
  }
  bool vertical = key==KEY_UP || key==KEY_DOWN || key==KEY_PAGEUP || key==KEY_PAGEDOWN;
  if ((horizontal && view.field==RESULTS) || vertical) {
    if (down && view.count) {
      struct Grid g = grid(w,h);
      int step = key==KEY_LEFT ? -1 : key==KEY_RIGHT ? 1 : key==KEY_UP ? -g.cols :
                 key==KEY_DOWN ? g.cols : (key==KEY_PAGEUP ? -1 : 1)*g.cols*g.rows;
      size_t next = view.field == RESULTS ? scroll_step(view.selected,view.count-1,step) : view.selected;
      select_character(next,g);
    }
    return true;
  }
  return view.field != SEARCH;
}
void character_view_scroll(int lines,int w,int h) {
  struct ScrollBar bar = grid_bar(w,h);
  view.top = scroll_step(view.top,bar.last,lines);
  scroll_bar_show(&view.scroll,hal.millis());
  desktop_invalidate();
}
bool character_view_motion(int y,bool down,int w,int h) {
  if (!view.scroll.dragging) return false;
  if (scroll_bar_motion(grid_bar(w,h),&view.scroll,y,down,hal.millis(),&view.top) || !down)
    desktop_invalidate();
  return true;
}
void character_view_hover(int x,int y,int w,int h) {
  if (scroll_bar_hover(grid_bar(w,h),&view.scroll,x,y,hal.millis())) desktop_invalidate();
}
