#define _GNU_SOURCE
#include "terminal.h"
#include <wchar.h>
#include "../third_party/terminal-symbols.h"
#include "../browser/client.h"
#include "../input/clipboard.h"
#include "../clock/clock-env.h"
#include "../clock/clock-zone.h"
#include "../ui/collection.h"
#include "../files/file-picker.h"
#include "../files/files-view.h"
#include "../ui/font.h"
#include "../ui/icons.h"
#include "../ui/input-text.h"
#include "../input/keyboard.h"
#include "../monitor/monitor-view.h"
#include "../../kernel/richtext.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../ui/tab-strip.h"
#include "../shell/windows.h"
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <locale.h>
#include <poll.h>
#include <pty.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include <wctype.h>

enum { COLS = 116, ROWS = 256, CELL_W = 9, CELL_H = 19 };
enum { MIN_FONT_STEP = -2, MAX_FONT_STEP = 4 };
struct TerminalFont { int width, height, pixels; };
static const struct TerminalFont terminal_fonts[] = {
  {7,14,11}, {8,16,13}, {CELL_W,CELL_H,RICH_BODY}, {11,23,18},
  {13,27,21}, {15,31,24}, {18,37,29},
};
enum { HISTORY_TRACK_WIDTH = 22, HISTORY_RIGHT_INSET = 7 };
enum { MARK_MANUAL = 1, MARK_PROMPT = 2, MARK_LANE_WIDTH = 9, MARK_TICK_HEIGHT = 3,
       MARK_COLOR = 0xf3c575, PROMPT_COLOR = 0x82aabb, MARK_FOCUS_COLOR = 0x8cdeb5 };
enum { TERMINAL_FOOT = 39, DIVIDER_WIDTH = 7, PANE_MIN_W = 175, PANE_MIN_H = 76,
       DIVIDER_SCALE = 1000, PANE_TOOLS_WIDTH = 76 };
enum { TERMINAL_INPUT_LIMIT = 2 * CLIPBOARD_CAPACITY + 64 };
enum { TERMINAL_EXIT_CHECK_MS = 80, TERMINAL_POLL_ERROR = POLLHUP | POLLERR | POLLNVAL };
enum { TAB_TITLE_BYTES = 97 };
#define WIDE_TRAIL UINT32_MAX
enum { TERM_BG = 0x20262c, TERM_FG = 0xe7f1ee, RGB_SET = 0x1000000 };
enum TextStyle { BOLD=1, FAINT=2, UNDERLINE=4, REVERSE=8, INVISIBLE=16, STRIKE=32 };
enum Escape { TEXT, ESC, CSI, STRING, STRING_ESC, G0, G1, ESC_IGNORE };
enum { FIND_BG = 0x5a4724, FIND_ACTIVE_BG = 0x315c80 };
struct FindHit { int64_t start, end; unsigned number; };
struct TerminalFind {
  char query[DESKTOP_EDIT_BYTES], scanned[DESKTOP_EDIT_BYTES];
  uint8_t matches[(ROWS*COLS+7)/8];
  struct FindHit active;
  uint64_t revision;
  unsigned count;
  bool open, case_sensitive, scanned_case, whole_word, scanned_word;
};
struct TerminalStyle { uint32_t fg, bg; unsigned flags; };
struct TerminalScreen {
  uint32_t (*cells)[COLS];
  struct TerminalStyle (*styles)[COLS];
  unsigned char wrapped[ROWS];
  uint8_t marks[ROWS];
  int col, line, first, scrollback, anchor, save_col, save_line, margin_top, margin_end;
  int marked_row; /* 列號加一，零表示目前沒有定位的標記。 */
  int64_t selection_start, selection_end;
  struct TerminalStyle pen, saved_pen;
  bool selecting;
};
struct TerminalDamage { int first, end; bool whole; };
struct Terminal {
  struct TerminalScreen screen, *primary;
  struct TerminalDamage damage;
  struct ScrollBarInput history_scroll;
  struct TerminalFind *find;
  struct Terminal *closed_next;
  char *input;
  size_t input_offset, input_end, paste_end;
  int master, cols, rows, font_step;
  pid_t child, bracketed_group, paste_group;
  uid_t owner;
  bool agent,admin,link_copied,osc_active;
  uint64_t copy_deadline;
  size_t osc_used;
  char osc[6+4*((BROWSER_URL_LIMIT+2)/3)];
  uint64_t close_deadline;
  uint64_t revision, editor_session;
  bool draft_pending, starting, ended, unread, cursor_hidden, application_cursor, application_keypad, no_wrap, bracketed_paste;
  bool graphic[2], private_csi, invalid_csi, editor_finished;
  enum Escape escape;
  uint8_t prompt_prefix, poll_slot;
  unsigned serial, par[24], param, unicode, left, charset, input_notice, export_notice;
};

/* 金庫有獨立的 PTY，保持一般終端機的工作階段與輸入不受影響。 */
// 桌面內嵌的官方程式有獨立的 PTY，不佔用一般終端機分頁。
static struct Terminal *agent_pane;
static void send_input(struct Terminal *tty,const char *s,size_t bytes);
static struct Terminal vault_terminal = {.master=-1,.cols=80,.rows=20};
struct TerminalTab {
  struct Terminal *panes[TERMINAL_PANES];
  char title[TAB_TITLE_BYTES];
  unsigned serial, focus;
  int split_at;
  bool below, dragging, zoomed;
};
struct PaneLayout {
  struct ControlRect area[TERMINAL_PANES], divider;
};
static struct TerminalTab tabs[TERMINAL_TABS];
static bool terminal_repaint;
static struct { int width,height,top,bottom; } retained_body;
static struct Terminal *closed_tabs;
static struct { unsigned char *data; size_t size; } recently_closed[TERMINAL_TABS];
static unsigned recently_closed_count;
static int tab_count, active_tab, tab_start;
static unsigned next_serial;
static uint64_t next_editor_session;
static struct {
  bool open;
  unsigned error;
  char draft[DESKTOP_EDIT_BYTES];
} rename_tab;
static struct {
  struct Terminal *tab;
  char *text;
  size_t length, sent, received;
  char reply[32];
  int stream;
  pid_t child;
  uint8_t poll_slot;
} transcript = {.stream=-1};
static struct {
  pid_t child;
  int stream;
  uint8_t poll_slot;
  char result;
  bool save;
} layout_job = {.stream=-1};
static void set_bracketed_paste(struct Terminal *tty,bool enabled);
static void poll_transcript(short events);
static void poll_layout_job(short events);
static void discard_transcript(void);
static void resize_terminal(struct Terminal *tty, int cols, int rows);
static void draw_terminal_body(int x,int y,int w,int h);

static bool terminal_body_retained(void) {
  if (window_focus() != WIN_TERMINAL || !tab_count || rename_tab.open) return false;
  const struct TerminalTab *tab = &tabs[active_tab];
  for (unsigned i=0;i<TERMINAL_PANES;++i) {
    if (tab->zoomed && i != tab->focus) continue;
    const struct Terminal *tty = tab->panes[i];
    /* 捲軸會疊加圓角輪廓，搜尋也會更新輸出區外的結果數量。 */
    if (tty && (scroll_bar_visible(&tty->history_scroll) || (tty->find && tty->find->open))) return false;
  }
  return true;
}

static int bound(int value, int min, int max) {
  return value < min ? min : value > max ? max : value;
}

static void damage_row(struct Terminal *tty,int row) {
  struct TerminalDamage *damage=&tty->damage;
  if (damage->whole) return;
  if (!damage->end || row<damage->first) damage->first=row;
  if (row>=damage->end) damage->end=row+1;
}

static const struct TerminalFont *terminal_font(const struct Terminal *tty) {
  return &terminal_fonts[tty->font_step-MIN_FONT_STEP];
}

static void terminal_row_ink(const struct TerminalFont *font,int *top,int *bottom) {
  *top=0;
  *bottom=font->height;
  int pixels=font->pixels, baseline=pixels*13/15;
  if (pixels==RICH_BODY) {
    pixels=linux_font_pixels(15);
    baseline=linux_font_pixels(13);
    int fallback=(16*pixels+7)/15;
    if (fallback>*bottom) *bottom=fallback;
  }
  linux_font_vertical_ink(pixels,baseline,top,bottom);
}

static struct PaneLayout pane_layout(const struct TerminalTab *tab, int w, int h) {
  struct PaneLayout layout = {0};
  struct ControlRect body = {0,TERMINAL_CONTENT_TOP,w,h-TERMINAL_CONTENT_TOP};
  if (!tab->panes[1] || tab->zoomed) {
    layout.area[tab->focus] = body;
    return layout;
  }
  int axis = tab->below ? body.h : body.w;
  int limit = tab->below ? PANE_MIN_H : PANE_MIN_W;
  if (tab->below)
    for (unsigned i = 0; i < TERMINAL_PANES; ++i) {
      int min = 2*terminal_font(tab->panes[i])->height+13;
      if (min > limit) limit = min;
    }
  int free_space = axis-DIVIDER_WIDTH;
  if (free_space < 2*limit) {
    layout.area[tab->focus] = body;
    return layout;
  }
  int first = bound(free_space*tab->split_at/DIVIDER_SCALE,limit,free_space-limit);
  if (tab->below) {
    layout.area[0] = (struct ControlRect){0,body.y,w,first};
    layout.divider = (struct ControlRect){0,body.y+first,w,DIVIDER_WIDTH};
    layout.area[1] = (struct ControlRect){0,body.y+first+DIVIDER_WIDTH,w,free_space-first};
  } else {
    layout.area[0] = (struct ControlRect){0,body.y,first,body.h};
    layout.divider = (struct ControlRect){first,body.y,DIVIDER_WIDTH,body.h};
    layout.area[1] = (struct ControlRect){first+DIVIDER_WIDTH,body.y,free_space-first,body.h};
  }
  return layout;
}
static void resize_pane(struct Terminal *tty, struct ControlRect area, int inset) {
  if (!tty || !area.w || !area.h) return;
  const struct TerminalFont *font = terminal_font(tty);
  int cols = bound((area.w-12-inset)/font->width,2,COLS);
  int rows = bound((area.h-13)/font->height,2,ROWS);
  resize_terminal(tty,cols,rows);
}
static struct PaneLayout resize_tab(struct TerminalTab *tab,int w,int h) {
  struct PaneLayout layout = pane_layout(tab,w,h);
  for (unsigned i = 0; i < TERMINAL_PANES; ++i)
    resize_pane(tab->panes[i],layout.area[i],HISTORY_RIGHT_INSET+HISTORY_TRACK_WIDTH);
  return layout;
}

static struct Terminal *terminal_current(bool vault) {
  if (vault) return &vault_terminal;
  const struct TerminalTab *tab = &tabs[active_tab];
  return tab_count ? tab->panes[tab->focus] : NULL;
}
static void select_pane(int index, unsigned slot) {
  struct Terminal *old = terminal_current(false);
  struct Terminal *next = tabs[index].panes[slot];
  if (index != active_tab) terminal_rename_cancel();
  if (old) {
    old->screen.selecting = false;
    old->history_scroll.dragging = false;
  }
  if (old && old != next && window_focus()==WIN_TERMINAL && ((old->find && old->find->open) ||
      (next->find && next->find->open))) desktop_discard_input();
  tabs[active_tab].dragging = false;
  active_tab = index;
  tabs[index].focus = slot;
  next->unread = false;
  input_caret_reset();
  desktop_invalidate();
}
static void select_tab(int index) {
  select_pane(index,tabs[index].focus);
}
static struct Terminal *new_pane(void) {
  struct Terminal *tty = calloc(1,sizeof *tty);
  if (!tty) return NULL;
  const struct Terminal *old = terminal_current(false);
  tty->master = -1;
  tty->cols = old ? old->cols : 80;
  tty->rows = old ? old->rows : 20;
  tty->font_step = old ? old->font_step : 0;
  tty->serial = ++next_serial;
  tty->ended = true;
  return tty;
}
static struct Terminal *append_tab(void) {
  if (tab_count == TERMINAL_TABS) return NULL;
  struct Terminal *tty = new_pane();
  if (!tty) return NULL;
  tabs[tab_count++] = (struct TerminalTab){.panes={tty},.serial=tty->serial};
  select_tab(tab_count-1);
  return tty;
}
static void clear_selection(struct Terminal *tty) {
  tty->screen.selecting = false;
  tty->screen.selection_end = tty->screen.selection_start;
}
static void selection_bounds(const struct Terminal *tty, int64_t *start, int64_t *end) {
  *start = tty->screen.selection_start;
  *end = tty->screen.selection_end;
  if (*start > *end) {
    int64_t swap = *start;
    *start = *end;
    *end = swap;
  }
}
static void erase_selection(struct Terminal *tty, int row, int from, int to) {
  int64_t offset = (int64_t)row * COLS;
  int64_t start, end;
  selection_bounds(tty, &start, &end);
  if (start < end && start < offset + to && end > offset + from)
    clear_selection(tty);
}
/* 樣式緩衝區等到首次需要時才配置，純文字工作階段只保留字元。 */
static struct TerminalStyle *style_row(struct TerminalScreen *s, int row, struct TerminalStyle style) {
  if (!s->styles && (style.fg || style.bg || style.flags))
    s->styles = calloc(ROWS,sizeof s->styles[0]);
  return s->styles ? s->styles[row % ROWS] : NULL;
}
static void fill_cells(struct Terminal *tty, int row, int from, int to) {
  struct TerminalScreen *s = &tty->screen;
  damage_row(tty,row);
  uint32_t *cells = s->cells[row % ROWS];
  erase_selection(tty,row,from,to);
  memset(cells+from,0,(size_t)(to-from)*sizeof *cells);
  struct TerminalStyle fill = {.bg=s->pen.bg};
  struct TerminalStyle *styles = style_row(s,row,fill);
  if (styles)
    for (int x = from; x < to; ++x) styles[x] = fill;
  s->wrapped[row % ROWS] = 0;
  if (!from && to >= tty->cols) {
    if (s->marks[row % ROWS]) tty->damage.whole=true;
    s->marks[row % ROWS] = 0;
    if (s->marked_row == row+1) s->marked_row = 0;
  }
}
static void erase_cells(struct Terminal *tty, int row, int from, int to) {
  if (from >= to) return;
  const uint32_t *cells = tty->screen.cells[row % ROWS];
  if (from > 0 && cells[from] == WIDE_TRAIL) --from;
  if (to < COLS && cells[to] == WIDE_TRAIL) ++to;
  fill_cells(tty,row,from,to);
}
static int region_end(const struct Terminal *tty) {
  return tty->screen.anchor + (tty->screen.margin_end ? tty->screen.margin_end : tty->rows);
}
static void scroll_region(struct Terminal *tty, int first, int end, int delta) {
  struct TerminalScreen *s = &tty->screen;
  int count = bound(delta < 0 ? -delta : delta,0,end-first);
  if (!count) return;
  tty->damage.whole=true;
  if (s->marked_row > first && s->marked_row <= end) s->marked_row = 0;
  int step = delta < 0 ? -1 : 1;
  int dst = delta < 0 ? end-1 : first;
  for (int done = 0; done < end-first; ++done, dst += step) {
    if (done >= end-first-count) {
      erase_cells(tty,dst,0,COLS);
      continue;
    }
    int to = dst % ROWS, from = (dst+step*count) % ROWS;
    erase_selection(tty,dst,0,COLS);
    memcpy(s->cells[to],s->cells[from],sizeof s->cells[0]);
    if (s->styles) memcpy(s->styles[to],s->styles[from],sizeof s->styles[0]);
    s->wrapped[to] = s->wrapped[from];
    s->marks[to] = s->marks[from];
  }
}
static void newline(struct Terminal *tty) {
  struct TerminalScreen *s = &tty->screen;
  if (s->col == tty->cols) --s->col;
  if (s->line == region_end(tty)-1 && (tty->primary || s->margin_top || s->margin_end)) {
    scroll_region(tty,s->anchor+s->margin_top,region_end(tty),1);
  } else if (s->line < s->anchor+tty->rows-1) {
    ++s->line;
  } else if (!tty->primary && !s->margin_end) {
    ++s->line;
    ++s->anchor;
    if (s->scrollback) ++s->scrollback;
    if (s->line >= s->first+ROWS) {
      erase_selection(tty,s->first,0,COLS);
      s->first = s->line-ROWS+1;
      s->scrollback = bound(s->scrollback,0,s->anchor-s->first);
    }
    erase_cells(tty,s->line,0,COLS);
  }
}
static void put_cell(struct Terminal *tty, unsigned c) {
  struct TerminalScreen *s = &tty->screen;
  if (c>0x10ffff || (c>=0xd800 && c<=0xdfff)) c=0xfffd;
  int columns=c<128 ? 1 : wcwidth((wchar_t)c);
  // 變體選擇符與零寬連接符不能再佔一格，否則後續游標定位會錯行。
  if (!columns || (c>=0x1f3fb && c<=0x1f3ff)) return;
  bool wide=columns==2 || (c>=0x1f300 && c<=0x1faff);
  if (s->col >= tty->cols || (wide && s->col+1 == tty->cols)) {
    if (tty->no_wrap) {
      if (wide) return;
      s->col = tty->cols-1;
    } else {
      s->wrapped[s->line % ROWS] = (unsigned char)s->col;
      s->col = 0;
      newline(tty);
    }
  }
  damage_row(tty,s->line);
  uint32_t *cells = s->cells[s->line % ROWS];
  int col = s->col, end = col+(wide ? 2 : 1);
  int first = col > 0 && cells[col] == WIDE_TRAIL ? col-1 : col;
  int last = end < COLS && cells[end] == WIDE_TRAIL ? end+1 : end;
  unsigned char wrap = s->wrapped[s->line % ROWS];
  if (first < col) erase_cells(tty,s->line,first,col);
  if (last > end) erase_cells(tty,s->line,end,last);
  s->wrapped[s->line % ROWS] = wrap;
  erase_selection(tty,s->line,col,end);
  cells[s->col++] = c;
  if (wide) cells[s->col++] = WIDE_TRAIL;
  struct TerminalStyle *styles = style_row(s,s->line,s->pen);
  if (styles)
    for (int x = col; x < end; ++x) styles[x] = s->pen;
}
static void edit_cells(struct Terminal *tty, int n, bool insert) {
  struct TerminalScreen *s = &tty->screen;
  int x = bound(s->col,0,tty->cols-1);
  int row = s->line % ROWS, end = tty->cols;
  n = bound(n,1,end-x);
  uint32_t *cells = s->cells[row];
  int split = insert ? end-n : x+n;
  if (cells[x] == WIDE_TRAIL) erase_cells(tty,s->line,x,x+1);
  if (split < COLS && cells[split] == WIDE_TRAIL) erase_cells(tty,s->line,split,split+1);
  if (end < COLS && cells[end] == WIDE_TRAIL) erase_cells(tty,s->line,end,end+1);
  int dst = insert ? x+n : x, src = insert ? x : x+n;
  size_t count = (size_t)(end-x-n);
  erase_selection(tty,s->line,x,end);
  memmove(cells+dst,cells+src,count*sizeof *cells);
  if (s->styles) memmove(s->styles[row]+dst,s->styles[row]+src,count*sizeof s->styles[row][0]);
  if (insert) fill_cells(tty,s->line,x,x+n);
  else fill_cells(tty,s->line,end-n,end);
}
static void cursor_save(struct TerminalScreen *s) {
  s->save_col = s->col;
  s->save_line = s->line;
  s->saved_pen = s->pen;
}
static void cursor_restore(struct Terminal *tty) {
  struct TerminalScreen *s = &tty->screen;
  s->col = bound(s->save_col,0,tty->cols-1);
  s->line = bound(s->save_line,s->anchor,s->anchor+tty->rows-1);
  s->pen = s->saved_pen;
}
static void normal_screen(struct Terminal *tty) {
  if (!tty->primary) return;
  tty->damage.whole=true;
  free(tty->screen.cells);
  free(tty->screen.styles);
  tty->screen = *tty->primary;
  tty->history_scroll = (struct ScrollBarInput){0};
  free(tty->primary);
  tty->primary = NULL;
}
static void alternate_screen(struct Terminal *tty) {
  if (tty->primary) return;
  struct TerminalScreen *main = malloc(sizeof *main);
  uint32_t (*cells)[COLS] = calloc(ROWS,sizeof *cells);
  if (!main || !cells) {
    free(main);
    free(cells);
    return;
  }
  tty->screen.selecting = false;
  *main = tty->screen;
  tty->primary = main;
  tty->screen = (struct TerminalScreen){.cells=cells};
  tty->damage.whole=true;
  tty->history_scroll = (struct ScrollBarInput){0};
}
static void release_screen(struct Terminal *tty) {
  normal_screen(tty);
  free(tty->screen.cells);
  free(tty->screen.styles);
  tty->screen = (struct TerminalScreen){0};
  tty->history_scroll = (struct ScrollBarInput){0};
}
static uint32_t palette(unsigned i) {
  static const uint32_t basic[] = {
    0x000000,0xcd3131,0x0dbc79,0xe5e510,0x3976d3,0xbc3fbc,0x11a8cd,0xe5e5e5,
    0x666666,0xf14c4c,0x23d18b,0xf5f543,0x6c9eff,0xd670d6,0x29b8db,0xffffff
  };
  static const uint32_t levels[] = {0,95,135,175,215,255};
  if (i < 16) return RGB_SET|basic[i];
  if (i >= 232) return RGB_SET|((8+10*(i-232))*0x010101);
  i -= 16;
  return RGB_SET|(levels[i/36]<<16)|(levels[i/6%6]<<8)|levels[i%6];
}
static void rendition(struct Terminal *tty) {
  struct TerminalStyle *style = &tty->screen.pen;
  for (unsigned i = 0; i <= tty->param; ++i) {
    unsigned code = tty->par[i];
    switch (code) {
    case 0: *style = (struct TerminalStyle){0}; break;
    case 1: style->flags |= BOLD; break;
    case 2: style->flags |= FAINT; break;
    case 4: style->flags |= UNDERLINE; break;
    case 7: style->flags |= REVERSE; break;
    case 8: style->flags |= INVISIBLE; break;
    case 9: style->flags |= STRIKE; break;
    case 22: style->flags &= ~(BOLD|FAINT); break;
    case 24: style->flags &= ~UNDERLINE; break;
    case 27: style->flags &= ~REVERSE; break;
    case 28: style->flags &= ~INVISIBLE; break;
    case 29: style->flags &= ~STRIKE; break;
    case 39: style->fg = 0; break;
    case 49: style->bg = 0; break;
    case 38: case 48: {
      uint32_t *color = code == 38 ? &style->fg : &style->bg;
      if (i == tty->param) return;
      unsigned mode = tty->par[++i];
      if (mode == 5 && i+1 <= tty->param) {
        unsigned index = tty->par[++i];
        if (index < 256) *color = palette(index);
      } else if (mode == 2 && i+3 <= tty->param) {
        unsigned r=tty->par[i+1], g=tty->par[i+2], b=tty->par[i+3];
        if ((r|g|b) <= 255) *color = RGB_SET|(r<<16)|(g<<8)|b;
        i += 3;
      } else return;
      break;
    }
    default:
      if (code >= 30 && code <= 37) style->fg = palette(code-30);
      if (code >= 40 && code <= 47) style->bg = palette(code-40);
      if (code >= 90 && code <= 97) style->fg = palette(code-90+8);
      if (code >= 100 && code <= 107) style->bg = palette(code-100+8);
      break;
    }
  }
}
static void private_mode(struct Terminal *tty, bool enable) {
  for (unsigned i = 0; i <= tty->param; ++i) {
    switch (tty->par[i]) {
    case 1: tty->application_cursor = enable; break;
    case 7: tty->no_wrap = !enable; break;
    case 25: tty->cursor_hidden = !enable; break;
    case 2004: set_bracketed_paste(tty,enable); break;
    case 47: case 1047: case 1049:
      if (enable) alternate_screen(tty);
      else normal_screen(tty);
      break;
    case 1048:
      if (enable) cursor_save(&tty->screen);
      else cursor_restore(tty);
      break;
    }
  }
}
static void erase_display(struct Terminal *tty, unsigned mode) {
  struct TerminalScreen *s = &tty->screen;
  int end = s->anchor+tty->rows;
  int col = bound(s->col,0,tty->cols-1);
  switch (mode) {
  case 0:
    erase_cells(tty,s->line,col,COLS);
    for (int i = s->line+1; i < end; ++i) erase_cells(tty,i,0,COLS);
    break;
  case 1:
    for (int i = s->anchor; i < s->line; ++i) erase_cells(tty,i,0,COLS);
    erase_cells(tty,s->line,0,col+1);
    break;
  case 2:
    for (int i = s->anchor; i < end; ++i) erase_cells(tty,i,0,COLS);
    break;
  case 3:
    tty->damage.whole=true;
    clear_selection(tty);
    for (int row = s->first; row < s->anchor; ++row) {
      int slot = row % ROWS;
      memset(s->cells[slot],0,sizeof s->cells[slot]);
      if (s->styles) memset(s->styles[slot],0,sizeof s->styles[slot]);
      s->wrapped[slot] = s->marks[slot] = 0;
    }
    s->marked_row = 0;
    s->first = s->anchor;
    s->scrollback = 0;
    tty->history_scroll = (struct ScrollBarInput){0};
    break;
  }
}

bool terminal_clear_can(enum TerminalClearAction action) {
  const struct Terminal *tty = terminal_current(false);
  return tty && tty->screen.cells && action >= TERMINAL_CLEAR_SCREEN && action < TERMINAL_CLEAR_ACTIONS &&
         (action != TERMINAL_CLEAR_SCROLLBACK || tty->screen.first < tty->screen.anchor);
}
void terminal_clear_output(enum TerminalClearAction action) {
  if (!terminal_clear_can(action)) return;
  struct Terminal *tty = terminal_current(false);
  if (action != TERMINAL_CLEAR_SCREEN) erase_display(tty,3);
  if (action != TERMINAL_CLEAR_SCROLLBACK) {
    erase_display(tty,2);
    tty->screen.col = 0;
    tty->screen.line = tty->screen.anchor;
    tty->screen.scrollback = 0;
  }
  ++tty->revision;
  desktop_invalidate();
}
static void csi(struct Terminal *tty, unsigned c) {
  if (tty->invalid_csi) return;
  if (tty->private_csi) {
    if (c == 'h' || c == 'l') private_mode(tty,c == 'h');
    return;
  }
  struct TerminalScreen *s = &tty->screen;
  int top = s->anchor, bottom = top+tty->rows-1, margin = top+s->margin_top;
  int col = bound(s->col,0,tty->cols-1);
  int n = tty->par[0] ? (int)tty->par[0] : 1;
  switch (c) {
  case 'n':
    if (tty==agent_pane && n==6) {
      char response[40];
      int len=snprintf(response,sizeof response,"\033[%d;%dR",s->line-top+1,col+1);
      send_input(tty,response,len);
    }
    break;
  case 'A': case 'F':
    s->line = bound(s->line-n,top,bottom);
    s->col = c == 'F' ? 0 : col;
    break;
  case 'B': case 'E':
    s->line = bound(s->line+n,top,bottom);
    s->col = c == 'E' ? 0 : col;
    break;
  case 'C': s->col = bound(col+n,0,tty->cols-1); break;
  case 'D': s->col = bound(col-n,0,tty->cols-1); break;
  case 'G': s->col = bound(n-1,0,tty->cols-1); break;
  case 'd': s->line = bound(top+n-1,top,bottom); s->col = col; break;
  case 'f': case 'H':
    s->line = bound(top+n-1,top,bottom);
    s->col = bound((int)tty->par[1]-1,0,tty->cols-1);
    break;
  case 'K':
    if (tty->par[0] < 3)
      erase_cells(tty,s->line,tty->par[0] ? 0 : col,tty->par[0] == 1 ? col+1 : tty->cols);
    break;
  case 'J': erase_display(tty,tty->par[0]); break;
  case 'm': rendition(tty); break;
  case 'r': {
    int end = tty->par[1] ? bound((int)tty->par[1],1,tty->rows) : tty->rows;
    if (n >= end) break;
    s->margin_top = n-1;
    s->margin_end = end == tty->rows ? 0 : end;
    s->line = top;
    s->col = 0;
    break;
  }
  case 'L': case 'M':
    if (s->line >= margin && s->line < region_end(tty))
      scroll_region(tty,s->line,region_end(tty),c == 'M' ? n : -n);
    break;
  case 'S': case 'T': scroll_region(tty,margin,region_end(tty),c == 'S' ? n : -n); break;
  case '@': case 'P': edit_cells(tty,n,c == '@'); break;
  case 'X': erase_cells(tty,s->line,col,bound(col+n,0,tty->cols)); break;
  case 's': cursor_save(s); break;
  case 'u': cursor_restore(tty); break;
  }
}
static void esc(struct Terminal *tty, unsigned c) {
  struct TerminalScreen *s = &tty->screen;
  tty->escape = TEXT;
  switch (c) {
  case '[':
    tty->escape = CSI;
    memset(tty->par,0,sizeof tty->par);
    tty->param = 0;
    tty->private_csi = tty->invalid_csi = false;
    break;
  case ']': case 'P': case 'X': case '^': case '_':
    tty->osc_active = c==']' && tty->copy_deadline && hal.millis()<=tty->copy_deadline;
    tty->osc_used=0;
    tty->prompt_prefix = c == ']';
    tty->escape = STRING;
    break;
  case '(': tty->escape = G0; break;
  case ')': tty->escape = G1; break;
  case '=': tty->application_keypad = true; break;
  case '>': tty->application_keypad = false; break;
  case 'c':
    set_bracketed_paste(tty,false);
    memset(s->marks,0,sizeof s->marks);
    s->marked_row = 0;
    tty->damage.whole=true;
    break;
  case '7': cursor_save(s); break;
  case '8': cursor_restore(tty); break;
  case 'E': s->col = 0; /* fall through */
  case 'D': newline(tty); break;
  case 'M':
    if (s->line == s->anchor+s->margin_top)
      scroll_region(tty,s->line,region_end(tty),-1);
    else if (s->line > s->anchor) --s->line;
    break;
  default:
    if (c >= 0x20 && c <= 0x2f) tty->escape = ESC_IGNORE;
    break;
  }
}
static unsigned dec_graphic(unsigned c) {
  static const unsigned symbols[] = {
    0x25c6,0x2592,0x2409,0x240c,0x240d,0x240a,0x00b0,0x00b1,0x2424,0x240b,
    0x2518,0x2510,0x250c,0x2514,0x253c,0x23ba,0x23bb,0x2500,0x23bc,0x23bd,
    0x251c,0x2524,0x2534,0x252c,0x2502,0x2264,0x2265,0x03c0,0x2260,0x00a3,0x00b7
  };
  return c >= '`' && c <= '~' ? symbols[c-'`'] : c;
}
static void input_notice(struct Terminal *tty,unsigned notice);
#include "terminal-links.h"

static void feed(struct Terminal *tty, unsigned c) {
  if (c == 24 || c == 26) { tty->escape = TEXT; tty->left = 0; return; }
  if (tty->escape == STRING || tty->escape == STRING_ESC) {
    if (tty->osc_active) agent_osc(tty,c,tty->escape==STRING_ESC);
    static const char prompt[] = "133;A";
    bool embedded_escape = tty->escape == STRING_ESC;
    if (c == 7 || (embedded_escape && c == '\\')) {
      if (tty->prompt_prefix == sizeof prompt && (!embedded_escape || c == '\\') &&
          !tty->primary && tty != &vault_terminal) {
        tty->damage.whole=true;
        tty->screen.marks[tty->screen.line % ROWS] |= MARK_PROMPT;
      }
      tty->prompt_prefix = 0;
      tty->escape = TEXT;
    } else {
      if (embedded_escape) tty->prompt_prefix = 0;
      if (c != 27 && tty->prompt_prefix) {
        if (tty->prompt_prefix < sizeof prompt && prompt[tty->prompt_prefix-1] == (char)c)
          ++tty->prompt_prefix;
        else tty->prompt_prefix = 0;
      }
      tty->escape = c == 27 ? STRING_ESC : STRING;
    }
    return;
  }
  if (c == 27) { tty->escape = ESC; tty->left = 0; return; }
  struct TerminalScreen *s = &tty->screen;
  if (c < 32) {
    tty->left = 0;
    switch (c) {
    case '\r': s->col = 0; break;
    case '\n': case '\v': case '\f': newline(tty); break;
    case '\b': if (s->col) --s->col; break;
    case '\t': s->col = bound((s->col+8)&~7,0,tty->cols-1); break;
    case 14: tty->charset = 1; break;
    case 15: tty->charset = 0; break;
    }
    return;
  }
  if (c == 127) return;
  switch (tty->escape) {
  case ESC: esc(tty,c); return;
  case G0: case G1:
    tty->graphic[tty->escape == G1] = c == '0';
    tty->escape = TEXT;
    return;
  case ESC_IGNORE:
    if (c >= 0x30) tty->escape = TEXT;
    return;
  case CSI:
    if (c >= '0' && c <= '9') {
      if (tty->par[tty->param] < 1000)
        tty->par[tty->param] = tty->par[tty->param]*10+c-'0';
      else tty->invalid_csi = true;
    } else if (c == ';' && tty->param+1 < sizeof tty->par/sizeof *tty->par) ++tty->param;
    else if (c == '?' && !tty->private_csi && !tty->param && !tty->par[0]) tty->private_csi = true;
    else if (c >= 0x40 && c <= 0x7e) { csi(tty,c); tty->escape = TEXT; }
    else tty->invalid_csi = true;
    return;
  default: break;
  }
  if (tty->left && (c & 0xc0) == 0x80) {
    tty->unicode = (tty->unicode<<6)|(c&63);
    if (!--tty->left) put_cell(tty,tty->unicode);
    return;
  }
  tty->left = 0;
  if (c < 128) put_cell(tty,tty->graphic[tty->charset] ? dec_graphic(c) : c);
  else if (c >= 0xc2 && c <= 0xf4) {
    tty->left = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
    tty->unicode = c & (0x7f >> (tty->left+1));
  }
}
int terminal_fd(bool vault) {
  const struct Terminal *tty = terminal_current(vault);
  return tty ? tty->master : -1;
}
static short terminal_events(const struct Terminal *tty) {
  return POLLIN | (tty->input && !tty->draft_pending ? POLLOUT : 0);
}
static void watch_terminal(struct Terminal *tty, struct pollfd *waiters, size_t *count) {
  if (!tty || tty->master < 0) return;
  waiters[*count] = (struct pollfd){tty->master,terminal_events(tty),0};
  ++*count;
  tty->poll_slot = *count;
}
size_t terminal_waiters(struct pollfd *waiters) {
  size_t count = 0;
  for (int i = 0; i < tab_count; ++i)
    for (unsigned j = 0; j < TERMINAL_PANES; ++j)
      watch_terminal(tabs[i].panes[j],waiters,&count);
  watch_terminal(&vault_terminal,waiters,&count);
  watch_terminal(agent_pane,waiters,&count);
  if (transcript.stream >= 0) {
    waiters[count] = (struct pollfd){transcript.stream,POLLIN | (transcript.text ? POLLOUT : 0),0};
    ++count;
    transcript.poll_slot = count;
  }
  if (layout_job.stream >= 0) {
    waiters[count++] = (struct pollfd){layout_job.stream,POLLIN,0};
    layout_job.poll_slot = count;
  }
  return count;
}
static short received_events(const struct pollfd *waiters, size_t count, unsigned slot, int fd) {
  if (fd < 0) return 0;
  if (!waiters) return POLLIN | POLLOUT;
  return slot && slot <= count && waiters[slot-1].fd == fd ? waiters[slot-1].revents : 0;
}
bool terminal_reap_pending(void) {
  if (layout_job.child > 0 && layout_job.stream < 0) return true;
  if (transcript.child > 0 && transcript.stream < 0) return true;
  if (agent_pane && agent_pane->master<0 && agent_pane->child>0) return true;
  if (closed_tabs || (vault_terminal.master < 0 && vault_terminal.child > 0)) return true;
  for (int i = 0; i < tab_count; ++i)
    for (unsigned j = 0; j < TERMINAL_PANES; ++j) {
      const struct Terminal *tty = tabs[i].panes[j];
      if (tty && tty->master < 0 && tty->child > 0) return true;
    }
  return false;
}
static void clear_input(struct Terminal *tty) {
  tty->draft_pending = false;
  if (tty->input) explicit_bzero(tty->input,tty->input_end);
  free(tty->input);
  tty->input = NULL;
  tty->input_offset = tty->input_end = tty->paste_end = 0;
  tty->paste_group = 0;
}
static void input_notice(struct Terminal *tty,unsigned notice) {
  if (tty->input_notice == notice) return;
  tty->input_notice = notice;
  if (tty == agent_pane || tty == terminal_current(false)) desktop_invalidate();
}
static void set_bracketed_paste(struct Terminal *tty,bool enabled) {
  tty->bracketed_paste = enabled;
  tty->bracketed_group = enabled ? tcgetpgrp(tty->master) : 0;
  if (!enabled && tty->paste_end) {
    clear_input(tty);
    input_notice(tty,T_terminal_paste_interrupted);
  }
}
static bool bracketed_input(const struct Terminal *tty) {
  struct termios settings;
  // 避免程式意外結束後，把換行送進已恢復一般行輸入的 Shell。
  if (!tty->bracketed_paste || tcgetattr(tty->master,&settings) || (settings.c_lflag & ICANON)) return false;
  pid_t foreground = tcgetpgrp(tty->master);
  return (tty->bracketed_group <= 0 || tty->bracketed_group == foreground) &&
         (tty->paste_group <= 0 || tty->paste_group == foreground);
}
static ssize_t write_input(int fd,const char *text,size_t bytes) {
  ssize_t written;
  do written = write(fd,text,bytes); while (written < 0 && errno == EINTR);
  if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
  return written;
}
static bool flush_input(struct Terminal *tty) {
  if (!tty->input || tty->draft_pending) return true;
  bool paste_active = !tty->paste_end || bracketed_input(tty);
  ssize_t written = !paste_active ? -1 :
     write_input(tty->master,tty->input+tty->input_offset,tty->input_end-tty->input_offset);
  if (written < 0) {
    if (tty->paste_end) input_notice(tty,T_terminal_paste_interrupted);
    clear_input(tty);
    return false;
  }
  if (written > 0) {
    explicit_bzero(tty->input+tty->input_offset,(size_t)written);
    tty->input_offset += (size_t)written;
    if (tty->input_offset >= tty->paste_end) {
      tty->paste_end = 0;
      tty->paste_group = 0;
    }
    if (tty->input_offset == tty->input_end) clear_input(tty);
  }
  return true;
}
static bool queue_input(struct Terminal *tty,const char *text,size_t bytes,bool bracketed) {
  size_t queued = tty->input_end-tty->input_offset;
  if (bytes > TERMINAL_INPUT_LIMIT-queued || (bracketed && tty->paste_end)) return false;
  if (!tty->input) {
    tty->input = malloc(TERMINAL_INPUT_LIMIT);
    if (!tty->input) return false;
  }
  if (tty->input_offset) {
    memmove(tty->input,tty->input+tty->input_offset,queued);
    explicit_bzero(tty->input+queued,tty->input_offset);
    if (tty->paste_end) tty->paste_end -= tty->input_offset;
    tty->input_offset = 0;
    tty->input_end = queued;
  }
  memcpy(tty->input+tty->input_end,text,bytes);
  tty->input_end += bytes;
  if (bracketed) {
    tty->paste_end = tty->input_end;
    tty->paste_group = tcgetpgrp(tty->master);
  }
  return flush_input(tty);
}
// 僅系統管理員可指定一個桌面互動程式。登入、一般終端及遠端要求不適用。
static bool admin_agent(const char *id) {
  if (geteuid()!=0 || !id || (strcmp(id,"codex") && strcmp(id,"claude") && strcmp(id,"agy"))) return false;
  int dir=open("/etc/agenticos",O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW|O_RDONLY);
  if (dir<0) return false;
  struct stat st;
  int fd=(!fstat(dir,&st) && st.st_uid==0 && !(st.st_mode&022)) ?
    openat(dir,"desktop-agent-root",O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK) : -1;
  close(dir);
  if (fd<0) return false;
  char text[16];
  ssize_t n=(!fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_uid==0 && !(st.st_mode&022)) ?
    read(fd,text,sizeof text) : -1;
  close(fd);
  if (n>0 && text[n-1]=='\n') n--;
  return n==(ssize_t)strlen(id) && !memcmp(text,id,(size_t)n);
}
bool terminal_agent_root(void) {
  return agent_pane && agent_pane->admin && !agent_pane->ended;
}
// 分享參數只在 fork 時借用，剪貼簿不進入 shell、argv 或命令記錄。
struct AirDropJob { const char *const *names; int count; enum AirDropAction action; };
static void run_airdrop(const struct AirDropJob *job,char **env) {
  char *args[260]={"/opt/agenticos/agenticos","--airdrop","receive"};
  if (job->action==DROP_CHECK) args[2]="check";
  else if (job->action==DROP_CLIPBOARD) {
    const char *text=clipboard_share_text();
    size_t n=0;
    uint8_t *png=clipboard_read_png(&n);
    if (text || png) {
      int fd=memfd_create("airdrop",0);
      if (!png) n=strlen(text);
      if (fd<0 || write(fd,png ? (const void *)png : (const void *)text,n)!=(ssize_t)n ||
          lseek(fd,0,SEEK_SET)<0 || dup2(fd,3)<0) _exit(125);
      if (fd!=3) close(fd);
      args[2]="desktop";
      args[3]=png ? "png" : "text";
    } else if (*clipboard_files.path && !clipboard_files.group.count) {
      args[2]="send";
      args[3]=clipboard_files.path;
    } else {
      dprintf(2,"AirDrop: %s\n",tr(T_clipboard_join_failed));
      _exit(1);
    }
  } else if (job->action==DROP_FILES) {
    args[2]="send";
    for (int i=0;i<job->count;++i) args[3+i]=(char *)job->names[i];
  }
  execve(args[0],args,env);
  _exit(126);
}
static void start_pane(struct Terminal *tty,bool vault,const char *request,const char *directory,
                       const char *file,int working_fd,bool fallback,const struct AirDropJob *job) {
  if (!tty || tty->master >= 0 || tty->child > 0)
    return;
  tty->editor_session = 0;
  tty->editor_finished = false;
  tty->admin=tty==agent_pane && !vault && !file && !directory && working_fd<0 && admin_agent(request);
  const struct passwd *user = tty->admin ? getpwuid(0) :
      geteuid() ? getpwuid(geteuid()) : getpwnam("agenticos");
  tty->ended = true;
  if (!user || (!user->pw_uid && !tty->admin) || (tty->admin && user->pw_uid))
    return;
  tty->owner = user->pw_uid;
  int slave;
  struct winsize size = {.ws_col = tty->cols, .ws_row = tty->rows};
  if (openpty(&tty->master, &slave, NULL, NULL, &size) < 0) {
    tty->master = -1;
    return;
  }
  if (fcntl(tty->master,F_SETFD,FD_CLOEXEC) < 0 || fcntl(tty->master,F_SETFL,O_NONBLOCK) < 0) {
    close(tty->master);
    close(slave);
    tty->master = -1;
    return;
  }
  normal_screen(tty);
  if (!tty->screen.cells)
    tty->screen.cells = calloc(ROWS, sizeof tty->screen.cells[0]);
  if (!tty->screen.cells) {
    close(tty->master);
    tty->master = -1;
    close(slave);
    return;
  }
  memset(tty->screen.cells, 0, ROWS * sizeof tty->screen.cells[0]);
  ++tty->revision;
  free(tty->screen.styles);
  tty->screen = (struct TerminalScreen){.cells=tty->screen.cells};
  if (tty->export_notice != T_terminal_exporting) tty->export_notice = 0;
  tty->history_scroll = (struct ScrollBarInput){0};
  tty->escape = TEXT;
  tty->left = tty->charset = 0;
  tty->graphic[0] = tty->graphic[1] = false;
  tty->cursor_hidden = tty->application_cursor = tty->application_keypad = tty->no_wrap = false;
  tty->bracketed_paste = false;
  tty->bracketed_group = 0;
  tty->input_notice = 0;
  tty->agent = !vault && request;
  tty->link_copied=tty->osc_active=false;
  tty->copy_deadline=0;
  tty->child = fork();
  if (!tty->child) {
    close(tty->master);
    if (setsid() < 0 || ioctl(slave, TIOCSCTTY, 0) < 0)
      _exit(125);
    if (!geteuid() &&
        (fchown(slave, user->pw_uid, user->pw_gid) || initgroups(user->pw_name,user->pw_gid) ||
         setgid(user->pw_gid) || setuid(user->pw_uid)))
      _exit(125);
    for (int i = 0; i < 3; i++)
      if (dup2(slave, i) < 0)
        _exit(125);
    if (slave > 2)
      close(slave);
    if (prctl(PR_SET_PDEATHSIG, SIGHUP) || getppid() == 1)
      _exit(125);
    if (working_fd >= 0 ? fchdir(working_fd) : chdir(directory ? directory : user->pw_dir)) {
      if (directory || working_fd >= 0)
        dprintf(STDERR_FILENO,"%s\n",tr(T_files_terminal_directory_error));
      if (!fallback || !directory || working_fd >= 0 || chdir(user->pw_dir)) _exit(125);
    }
    if (working_fd >= 0) close(working_fd);
    char home[512], logname[96];
    snprintf(home, sizeof home, "HOME=%s", user->pw_dir);
    snprintf(logname, sizeof logname, "USER=%s", user->pw_name);
    struct stat shell, busybox;
    bool shell_profile = !vault && !file && !access("/opt/agenticos/terminal-profile",R_OK) &&
        !stat("/bin/sh",&shell) && !stat("/bin/busybox",&busybox) &&
        shell.st_dev == busybox.st_dev && shell.st_ino == busybox.st_ino;
    // POSIX 偏移可能對應多個城市。終端機查詢需同時保留桌面的城市與判定來源。
    char city[160],source[64];
    snprintf(city,sizeof city,"AGENTICOS_CLOCK_ZONE=%.127s",clock_zone_local_id());
    snprintf(source,sizeof source,"AGENTICOS_CLOCK_SOURCE=%s",clock_zone_source());
    char *env[] = {home,
                   logname,
                   !vault && !tty->admin && !strcmp(user->pw_name,"agenticos") ?
                   "PATH=/opt/agenticos/terminal-bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin" :
                   "PATH=/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin",
                   "TERM=xterm-256color",
                   "COLORTERM=truecolor",
                   "LANG=C.UTF-8",
                   shell_profile ? "ENV=/opt/agenticos/terminal-profile" : "PS1=$ ",
                   city, source, desktop_time_zone_env(), NULL};
    if (job) run_airdrop(job,env);
    if (vault) {
      const char *bin = "/opt/agenticos/agenticos";
      if (request)
        execle(bin, bin, "--vault", request, (char *)NULL, env);
      else
        execle(bin, bin, "--vault", (char *)NULL, env);
      _exit(126);
    }
    if (request) {
      const char *bin="/opt/agenticos/agenticos";
      execle(bin,bin,"--provider-setup",tty==agent_pane ? "account-run" : "account-login","installed",request,(char *)NULL,env);
      _exit(126);
    }
    if (file) {
      struct stat info;
      if (stat(file,&info) || !S_ISREG(info.st_mode)) {
        dprintf(STDERR_FILENO,"%s\n",tr(T_files_edit_unavailable));
        _exit(125);
      }
      execle("/bin/busybox", "busybox", "vi", file, (char *)NULL, env);
      dprintf(STDERR_FILENO,"%s\n",tr(T_files_edit_unavailable));
      _exit(126);
    }
    execle("/bin/sh", "sh", "-i", (char *)NULL, env);
    _exit(126);
  }
  close(slave);
  if (tty->child < 0) {
    close(tty->master);
    tty->master = -1;
    tty->child = 0;
    return;
  }
  tty->ended = false;
  tty->starting = true;
}
static void start_terminal(bool vault,const char *request,const char *directory,const char *file,int working_fd) {
  struct Terminal *tty = terminal_current(vault);
  if (!tty) tty = append_tab();
  start_pane(tty,vault,request,directory,file,working_fd,false,NULL);
}
void terminal_open(bool vault, const char *request) {
  start_terminal(vault,request,NULL,NULL,-1);
}
extern bool desktop_valid_terminal_draft(const char *data,size_t len);
static unsigned char new_tab_with_input(const char *draft,size_t size) {
  if (!terminal_can_open_tab()) return 5;
  struct Terminal *tty = append_tab();
  if (!tty) return 6;
  start_pane(tty,false,NULL,NULL,NULL,-1,false,NULL);
  if (tty->child <= 0 || tty->master < 0) {
    window_open(WIN_TERMINAL);
    return 6;
  }
  // 僅向新分頁送出初始輸入，等 Shell 就緒後再寫入。
  if (size) {
    tty->draft_pending = true;
    if (!queue_input(tty,draft,size,false)) {
      tty->draft_pending = false;
      window_open(WIN_TERMINAL);
      return 6;
    }
  }
  window_open(WIN_TERMINAL);
  return 0;
}
unsigned char terminal_open_draft(const char *draft,size_t size) {
  if (!desktop_valid_terminal_draft(draft,size)) return 4;
  return new_tab_with_input(draft,size);
}
bool terminal_airdrop(const char *directory,const char *const *names,int count,enum AirDropAction action) {
  if (action==DROP_CLIPBOARD && clipboard_files.group.count>0) {
    directory=clipboard_files.path;
    names=(const char *const *)clipboard_files.group.names;
    count=clipboard_files.group.count;
    action=DROP_FILES;
  }
  if (action<DROP_FILES || action>DROP_CHECK || (action==DROP_FILES)!=(count>0)) return false;
  if (count<0 || count>256 || (count && (!names || !directory || *directory!='/'))) return false;
  struct Terminal *tty=append_tab();
  if (!tty) return false;
  const struct AirDropJob job={names,count,action};
  start_pane(tty,false,NULL,directory,NULL,-1,false,&job);
  if (tty->child<=0) return false;
  window_open(WIN_TERMINAL);
  return true;
}
bool terminal_install_office(void) {
  // 僅此固定套件指令會自動送出。WebView 不可指定命令或參數。
  static const char command[] =
#include "../office/install.inc"
    "\r";
  return new_tab_with_input(command,sizeof command-1)==0;
}
void terminal_agent_login(const char *id) {
  if (!id || (strcmp(id,"codex") && strcmp(id,"claudecode") && strcmp(id,"antigravity")) || !append_tab()) return;
  start_terminal(false,id,NULL,NULL,-1);
  window_open(WIN_TERMINAL);
}
bool terminal_can_open_tab(void) { return tab_count < TERMINAL_TABS; }
void terminal_open_directory(const char *directory) {
  if (!directory || directory[0] != '/' || !append_tab()) return;
  start_terminal(false,NULL,directory,NULL,-1);
  window_open(WIN_TERMINAL);
}
static bool pane_can_use_directory(const struct Terminal *tab) {
  return tab && tab->child > 0 && tab->master >= 0 && !tab->ended &&
         !tab->starting && !tab->editor_session;
}
bool terminal_can_use_directory(void) { return pane_can_use_directory(terminal_current(false)); }
static int pane_open_directory(const struct Terminal *tab,char *path,size_t capacity) {
  if (capacity < 2 || !pane_can_use_directory(tab)) return -1;
  char source[48];
  snprintf(source,sizeof source,"/proc/%ld",(long)tab->child);
  int process = open(source,O_PATH|O_DIRECTORY|O_CLOEXEC);
  if (process < 0) return -1;
  struct stat owner;
  int fd = !fstat(process,&owner) && owner.st_uid == tab->owner ?
    openat(process,"cwd",O_PATH|O_DIRECTORY|O_CLOEXEC) : -1;
  ssize_t length = fd >= 0 ? readlinkat(process,"cwd",path,capacity) : -1;
  close(process);
  if (fd < 0) return -1;
  if (length > 0 && (size_t)length < capacity && path[0] == '/') {
    path[length] = 0;
    struct stat original, visible;
    // 目錄可能已刪除、改名、被換掉，或位於另一個掛載命名空間。
    if (!fstat(fd,&original) && !stat(path,&visible) &&
        original.st_dev == visible.st_dev && original.st_ino == visible.st_ino)
      return fd;
  }
  close(fd);
  return -1;
}
static int open_working_directory(char *path,size_t capacity) {
  return pane_open_directory(terminal_current(false),path,capacity);
}
bool terminal_working_directory(char *path, size_t capacity) {
  int fd = open_working_directory(path,capacity);
  if (fd < 0) return false;
  close(fd);
  return true;
}
void terminal_directory_action(bool duplicate) {
  struct Terminal *tab = terminal_current(false);
  if (!tab) return;
  char path[PATH_MAX];
  int fd = open_working_directory(path,sizeof path);
  tab->input_notice = 0;
  if (fd < 0) tab->input_notice = T_terminal_directory_unavailable;
  else {
    if (duplicate) {
      if (append_tab()) start_terminal(false,NULL,NULL,NULL,fd);
      else tab->input_notice = T_files_tab_limit;
    } else if (!files_open_target(path,true)) {
      tab->input_notice = T_terminal_directory_unavailable;
    }
    close(fd);
  }
  desktop_invalidate();
}
uint64_t terminal_open_editor(const char *file) {
  if (!file || file[0] != '/') return 0;
  struct Terminal *tab = append_tab();
  if (!tab) return 0;
  start_terminal(false,NULL,NULL,file,-1);
  tab->editor_session = ++next_editor_session;
  window_open(WIN_TERMINAL);
  return tab->editor_session;
}
bool terminal_editor_running(uint64_t session) {
  if (!session) return false;
  for (int i = 0; i < tab_count; ++i) {
    const struct Terminal *editor = tabs[i].panes[0];
    if (editor->editor_session == session) return editor->child > 0;
  }
  for (const struct Terminal *tab = closed_tabs; tab; tab = tab->closed_next)
    if (tab->editor_session == session) return tab->child > 0;
  return false;
}
static void hangup(struct Terminal *tty) {
  clear_input(tty);
  if (tty->master >= 0) {
    close(tty->master);
    tty->master = -1;
  }
  if (tty->child > 0) {
    kill(-tty->child, SIGHUP);
    kill(tty->child, SIGHUP);
  }
  clear_selection(tty);
  tty->ended = true;
}
static void retire_pane(struct Terminal *tty) {
  if (!tty) return;
  if (transcript.tab == tty) {
    transcript.tab = NULL;
    if (!transcript.child) discard_transcript();
  }
  hangup(tty);
  release_screen(tty);
  free(tty->find);
  if (tty->child <= 0) free(tty);
  else {
    tty->close_deadline = hal.millis()+1500;
    tty->closed_next = closed_tabs;
    closed_tabs = tty;
  }
}
void terminal_agent_retry(void) {
  if (agent_pane && agent_pane->ended) terminal_agent_close();
}
void terminal_agent_close(void) {
  retire_pane(agent_pane);
  agent_pane=NULL;
}
static size_t write_tab_layout(unsigned char *data,const struct TerminalTab *tab);
static void remember_closed_tab(const struct TerminalTab *tab) {
  if (tab->panes[0]->editor_session) return;
  unsigned char layout[TERMINAL_TAB_LAYOUT_LIMIT];
  memcpy(layout,"AOT1\1\0",6);
  size_t size = 6 + write_tab_layout(layout+6,tab);
  unsigned char *copy = malloc(size);
  if (!copy) return;
  memcpy(copy,layout,size);
  if (recently_closed_count == TERMINAL_TABS) free(recently_closed[--recently_closed_count].data);
  memmove(recently_closed+1,recently_closed,recently_closed_count*sizeof recently_closed[0]);
  recently_closed[0].data = copy;
  recently_closed[0].size = size;
  recently_closed_count++;
}
static void close_tab(int index) {
  if (tab_count == 1) { window_close(WIN_TERMINAL); return; }
  if (index == active_tab) {
    terminal_rename_cancel();
    if (terminal_find_editor()) desktop_discard_input();
  }
  terminal_current(false)->screen.selecting = false;
  tabs[active_tab].dragging = false;
  remember_closed_tab(&tabs[index]);
  for (unsigned j = 0; j < TERMINAL_PANES; ++j) retire_pane(tabs[index].panes[j]);
  memmove(tabs+index,tabs+index+1,(size_t)(tab_count-index-1)*sizeof tabs[0]);
  tabs[--tab_count] = (struct TerminalTab){0};
  int next = active_tab-(index < active_tab);
  if (active_tab >= tab_count) active_tab = tab_count-1;
  select_tab(next < tab_count ? next : tab_count-1);
}
static void unpair_tab(struct TerminalTab *tab,struct Terminal *pane) {
  tab->panes[0] = pane;
  tab->panes[1] = NULL;
  tab->focus = 0;
  tab->zoomed = tab->dragging = false;
}

bool terminal_pane_split(void) {
  return tab_count && tabs[active_tab].panes[1] && !rename_tab.open;
}

bool terminal_pane_zoomed(void) {
  return terminal_pane_split() && tabs[active_tab].zoomed;
}

unsigned char terminal_pane_action(enum TerminalPaneAction action,unsigned target_id) {
  if (!terminal_pane_split()) return 4;
  struct TerminalTab *tab = &tabs[active_tab];
  struct Terminal *focused = tab->panes[tab->focus], *other = tab->panes[1u-tab->focus];
  if (action == TERMINAL_PANE_MOVE) {
    int index = tab_count;
    unsigned slot = 0;
    if (target_id) {
      for (int i=0; i<tab_count; ++i)
        if (tabs[i].serial == target_id) { index = i; break; }
      if (index == tab_count || index == active_tab || tabs[index].panes[1] ||
          tabs[index].panes[0]->editor_session) return 6;
      tabs[index].panes[1] = focused;
      tabs[index].below = tab->below;
      tabs[index].split_at = DIVIDER_SCALE/2;
      slot = 1;
    } else {
      if (tab_count == TERMINAL_TABS) return 5;
      tabs[tab_count++] = (struct TerminalTab){.panes={focused},.serial=++next_serial};
    }
    /* 保留同一個 PTY、畫面與程序。只改變擁有窗格的分頁。 */
    select_pane(index,slot);
    unpair_tab(tab,other);
    return 0;
  }
  if (action == TERMINAL_PANE_SWAP) {
    tab->panes[tab->focus] = other;
    tab->focus = 1u-tab->focus;
    tab->panes[tab->focus] = focused;
  } else {
    tab->zoomed = action == TERMINAL_PANE_ZOOM;
  }
  select_pane(active_tab,tab->focus);
  return 0;
}

static void close_split(void) {
  struct TerminalTab *tab = &tabs[active_tab];
  if (!tab->panes[1]) return;
  struct Terminal *closing = tab->panes[tab->focus];
  select_pane(active_tab,1u-tab->focus);
  unpair_tab(tab,tab->panes[tab->focus]);
  retire_pane(closing);
}
static void split_pane(bool below) {
  struct TerminalTab *tab = &tabs[active_tab];
  struct Terminal *previous = terminal_current(false);
  if (!previous || previous->editor_session) return;
  if (tab->panes[1]) {
    tab->below = below;
    tab->split_at = DIVIDER_SCALE / 2;
    tab->dragging = tab->zoomed = false;
    desktop_invalidate();
    return;
  }
  struct Terminal *tty = new_pane();
  if (!tty) {
    previous->input_notice = T_terminal_pane_failed;
    desktop_invalidate();
    return;
  }
  char path[PATH_MAX];
  int cwd = open_working_directory(path,sizeof path);
  tab->panes[1] = tty;
  tab->below = below;
  tab->split_at = DIVIDER_SCALE / 2;
  select_pane(active_tab,1);
  const struct Window *window = window_get(WIN_TERMINAL);
  struct PaneLayout layout = pane_layout(tab,window->w-4,window->h-40);
  resize_pane(tty,layout.area[1],HISTORY_RIGHT_INSET+HISTORY_TRACK_WIDTH);
  start_terminal(false,NULL,NULL,NULL,cwd);
  if (cwd >= 0) close(cwd);
  if (tty->master < 0) {
    close_split();
    previous->input_notice = T_terminal_pane_failed;
  }
}
static void open_tab(void) {
  if (append_tab()) terminal_open(false,NULL);
}
void terminal_close(bool vault) {
  if (vault) {
    hangup(&vault_terminal);
    release_screen(&vault_terminal);
    return;
  }
  terminal_repaint = false;
  terminal_rename_cancel();
  if (terminal_find_editor()) desktop_discard_input();
  for (int i = 0; i < tab_count; ++i) {
    for (unsigned j = 0; j < TERMINAL_PANES; ++j) retire_pane(tabs[i].panes[j]);
    tabs[i] = (struct TerminalTab){0};
  }
  tab_count = active_tab = tab_start = 0;
  next_serial = 0;
  while (recently_closed_count) free(recently_closed[--recently_closed_count].data);
}
static bool poll_terminal(struct Terminal *tty, int burst, short events, bool check_child) {
  char buf[4096];
  bool changed = false;
  int line=tty->screen.line, col=tty->screen.col, anchor=tty->screen.anchor;
  int scrollback=tty->screen.scrollback, first=tty->screen.first;
  bool hidden=tty->cursor_hidden;
  for (int i = 0; tty->master >= 0 && (events & (POLLIN | TERMINAL_POLL_ERROR)) && i < burst; i++) {
    ssize_t got = read(tty->master, buf, sizeof buf);
    if (got < 0 && (errno == EAGAIN || errno == EINTR))
      break;
    if (got <= 0) {
      close(tty->master);
      tty->master = -1;
      clear_input(tty);
      tty->ended = true;
      normal_screen(tty);
      changed = true;
      break;
    }
    tty->starting = false;
    if (tty->draft_pending) {
      tty->draft_pending = false;
      if (!flush_input(tty)) input_notice(tty,T_terminal_paste_failed);
    }
    for (ssize_t j = 0; j < got; j++)
      feed(tty, (unsigned char)buf[j]);
    changed = true;
  }
  if (tty->child > 0 && (check_child || tty->master < 0 || (events & TERMINAL_POLL_ERROR))) {
    int status;
    pid_t result = waitpid(tty->child,&status,WNOHANG);
    if (result == tty->child || (result < 0 && errno == ECHILD)) {
      tty->editor_finished = tty->editor_session && result > 0 && WIFEXITED(status) && !WEXITSTATUS(status);
      tty->child = 0;
      tty->ended = true;
      clear_input(tty);
      changed = true;
    }
  }
  if (tty->master >= 0 && (events & POLLOUT)) flush_input(tty);
  if (changed) {
    if (anchor!=tty->screen.anchor || scrollback!=tty->screen.scrollback || first!=tty->screen.first)
      tty->damage.whole=true;
    else if (line!=tty->screen.line || col!=tty->screen.col || hidden!=tty->cursor_hidden) {
      damage_row(tty,line);
      damage_row(tty,tty->screen.line);
    }
    ++tty->revision;
  }
  return changed;
}
void terminal_poll(const struct pollfd *waiters, size_t count, uint64_t now) {
  poll_transcript(received_events(waiters,count,transcript.poll_slot,transcript.stream));
  poll_layout_job(received_events(waiters,count,layout_job.poll_slot,layout_job.stream));
  /* 後代程序可能繼續持有 slave，Shell 結束時不一定會收到 POLLHUP。 */
  static uint64_t reap_at;
  bool check_child = !waiters || now >= reap_at;
  if (check_child) reap_at = now + TERMINAL_EXIT_CHECK_MS;
  struct Terminal **next = &closed_tabs;
  while (*next) {
    struct Terminal *tty = *next;
    pid_t result = waitpid(tty->child,NULL,WNOHANG);
    if (result > 0 || (result < 0 && errno == ECHILD)) {
      *next = tty->closed_next;
      free(tty);
      continue;
    }
    if (tty->close_deadline && now >= tty->close_deadline) {
      kill(tty->child,SIGKILL);
      tty->close_deadline = 0;
    }
    next = &tty->closed_next;
  }
  bool visible = window_content_visible(WIN_TERMINAL), redraw = false, body_changed = false;
  for (int i = 0; i < tab_count; ++i) {
    for (unsigned j = 0; j < TERMINAL_PANES; ++j) {
      struct Terminal *tty = tabs[i].panes[j];
      if (!tty) continue;
      bool active = i == active_tab && (!tabs[i].zoomed || j == tabs[i].focus);
      bool starting = tty->starting, ended = tty->ended;
      bool selected = tty->screen.selection_start != tty->screen.selection_end;
      short events = received_events(waiters,count,tty->poll_slot,tty->master);
      if (!poll_terminal(tty,active ? 8 : 2,events,check_child)) continue;
      if (tty->editor_finished) {
        const struct Window *files_window = window_get(WIN_FILES);
        bool return_to_files = active && window_focus() == WIN_TERMINAL && files_window->open &&
                               !files_window->minimized && !windows_switcher_active();
        close_tab(i--);
        if (return_to_files) window_open(WIN_FILES);
        break;
      }
      if (visible && active) {
        body_changed = true;
        redraw |= starting != tty->starting || ended != tty->ended ||
                  selected != (tty->screen.selection_start != tty->screen.selection_end);
      } else if (visible && !tty->unread) redraw = true;
      if (!active) tty->unread = true;
    }
  }
  if (agent_pane && poll_terminal(agent_pane,8,
      received_events(waiters,count,agent_pane->poll_slot,agent_pane->master),check_child))
    redraw = true;
  short vault_events = received_events(waiters,count,vault_terminal.poll_slot,vault_terminal.master);
  if (poll_terminal(&vault_terminal,8,vault_events,check_child) && window_content_visible(WIN_VAULT))
    redraw = true;
  if (redraw) desktop_invalidate();
  terminal_repaint |= body_changed;
}

bool terminal_repaint_pending(void) { return terminal_repaint; }

void terminal_flush_repaint(void) {
  if (!terminal_repaint) return;
  terminal_repaint = false;
  if (!terminal_body_retained() || !retained_body.height) {
    desktop_invalidate();
    return;
  }
  struct TerminalTab *tab=&tabs[active_tab];
  struct PaneLayout layout=pane_layout(tab,retained_body.width,retained_body.height+TERMINAL_CONTENT_TOP);
  int top=retained_body.height, bottom=0;
  for (unsigned i=0;i<TERMINAL_PANES;++i) {
    struct Terminal *tty=tab->panes[i];
    struct ControlRect pane=layout.area[i];
    if (!tty || !pane.h) continue;
    int start=pane.y-TERMINAL_CONTENT_TOP;
    int end=start+pane.h;
    if (!tty->damage.whole) {
      int visible=tty->screen.anchor-tty->screen.scrollback;
      int first=bound(tty->damage.first-visible,0,tty->rows), last=bound(tty->damage.end-visible,0,tty->rows);
      if (first>=last) continue;
      const struct TerminalFont *font=terminal_font(tty);
      int ink_top, ink_bottom;
      terminal_row_ink(font,&ink_top,&ink_bottom);
      /* 字型可能伸出單列，也可能與相鄰窗格交疊。 */
      end=start+7+(last-1)*font->height+ink_bottom;
      start+=7+first*font->height+ink_top;
    } else {
      const struct TerminalFont *font=terminal_font(tty);
      int ink_top, ink_bottom;
      terminal_row_ink(font,&ink_top,&ink_bottom);
      if (ink_top < -7) start+=7+ink_top;
      int ink_end=pane.y-TERMINAL_CONTENT_TOP+7+(tty->rows-1)*font->height+ink_bottom;
      if (ink_end>end) end=ink_end;
    }
    if (start<top) top=start;
    if (end>bottom) bottom=end;
  }
  if (top<bottom) {
    const struct Terminal *focused=tab->panes[tab->focus];
    if (focused && !focused->cursor_hidden && !focused->screen.scrollback && !focused->ended) {
      const struct TerminalFont *font=terminal_font(focused);
      int caret=layout.area[tab->focus].y-TERMINAL_CONTENT_TOP+3+
                (focused->screen.line-focused->screen.anchor+1)*font->height;
      if (caret<top) top=caret;
      if (caret+2>bottom) bottom=caret+2;
    }
    retained_body.top=bound(top,0,retained_body.height);
    retained_body.bottom=bound(bottom,0,retained_body.height);
    if (!linux_refresh_opaque_rows_caret(draw_terminal_body,retained_body.top,retained_body.bottom))
      desktop_invalidate();
    retained_body.top=retained_body.bottom=0;
  }
  for (unsigned i=0;i<TERMINAL_PANES;++i)
    if (tab->panes[i]) tab->panes[i]->damage=(struct TerminalDamage){0};
}

static void send_input(struct Terminal *tty, const char *s, size_t bytes) {
  if (!tty || tty->master < 0 || !bytes) return;
  if (tty->export_notice && tty->export_notice != T_terminal_exporting) {
    tty->export_notice = 0;
    desktop_invalidate();
  }
  input_notice(tty,0);
  ssize_t sent = tty->input ? 0 : write_input(tty->master,s,bytes);
  if (sent >= 0 && (size_t)sent < bytes) queue_input(tty,s+sent,bytes-(size_t)sent,false);
  if (tty->screen.marked_row) desktop_invalidate();
  tty->screen.marked_row = 0;
  tty->screen.scrollback = 0;
}
void terminal_bytes(bool vault, const char *s) { send_input(terminal_current(vault),s,strlen(s)); }
void terminal_interrupt(bool vault) { terminal_bytes(vault, "\003"); }

static void paste_to(struct Terminal *tty,const char *text) {
  if (!tty || tty->master < 0) return;
  static const char begin[] = "\033[200~", end[] = "\033[201~";
  bool bracketed = bracketed_input(tty);
  char input[CLIPBOARD_CAPACITY+sizeof begin+sizeof end] = "";
  size_t prefix = bracketed ? sizeof begin-1 : 0;
  char *body = input+prefix;
  *body = 0;
  clipboard_append(body,CLIPBOARD_CAPACITY,text);
  unsigned notice = 0;
  if (!bracketed) {
    char *newline = strchr(body,'\n');
    if (newline) {
      if (newline[1]) notice = T_terminal_paste_first_line;
      *newline = 0;
    }
    for (char *p = body; *p; ++p) if (*p == '\t') *p = ' ';
  }
  size_t bytes = strlen(body);
  if (bytes && bracketed) {
    memcpy(input,begin,prefix);
    for (char *p = body; *p; ++p) if (*p == '\n') *p = '\r';
    memcpy(body+bytes,end,sizeof end-1);
    bytes += prefix+sizeof end-1;
  }
  input_notice(tty,notice);
  if (bytes) {
    if (!queue_input(tty,input,bytes,bracketed)) input_notice(tty,T_terminal_paste_failed);
    else {
      tty->screen.marked_row = 0;
      tty->screen.scrollback = 0;
      desktop_invalidate();
    }
  }
  explicit_bzero(input,sizeof input);
}
static void scroll_session(struct Terminal *tty, int delta) {
  if (!tty) return;
  int last = tty->screen.anchor - tty->screen.first;
  int next = (int)scroll_step((size_t)tty->screen.scrollback,(size_t)last,delta);
  bool changed = next != tty->screen.scrollback || tty->screen.marked_row;
  tty->screen.marked_row = 0;
  tty->screen.scrollback = next;
  if (last && !tty->primary && tty != &vault_terminal)
    changed |= scroll_bar_show(&tty->history_scroll,hal.millis());
  if (changed) desktop_invalidate();
}
void terminal_paste(const char *text) { paste_to(terminal_current(false),text); }
void terminal_agent_text(const char *text,bool paste) {
  if (paste) paste_to(agent_pane,text);
  else send_input(agent_pane,text,strlen(text));
}
void terminal_agent_scroll(int delta) { if (agent_pane) scroll_session(agent_pane,delta); }
void terminal_scroll(bool vault, int delta) { scroll_session(terminal_current(vault),delta); }

static int pane_at(struct PaneLayout layout, int x, int y) {
  for (unsigned i = 0; i < TERMINAL_PANES; ++i)
    if (control_contains(layout.area[i],x,y)) return (int)i;
  return -1;
}
static int font_step_for(const struct Terminal *tty,enum TerminalFontAction action) {
  if (action == TERMINAL_FONT_NORMAL) return 0;
  return bound(tty->font_step+(action == TERMINAL_FONT_LARGER ? 1 : -1),MIN_FONT_STEP,MAX_FONT_STEP);
}
bool terminal_font_can(enum TerminalFontAction action) {
  const struct Terminal *tty = terminal_current(false);
  return tty && tty->font_step != font_step_for(tty,action);
}
static void change_font(struct Terminal *tty,enum TerminalFontAction action,int w,int h) {
  int next = font_step_for(tty,action);
  if (next == tty->font_step) return;
  tty->font_step = next;
  tty->screen.selecting = false;
  tty->history_scroll.dragging = false;
  tabs[active_tab].dragging = false;
  resize_tab(&tabs[active_tab],w,h);
  input_caret_reset();
  desktop_invalidate();
}
void terminal_font_change(enum TerminalFontAction action) {
  struct Terminal *tty = terminal_current(false);
  const struct Window *window = window_get(WIN_TERMINAL);
  if (tty && window->open) change_font(tty,action,window->w-4,window->h-40);
}
bool terminal_font_key(unsigned key,bool shift) {
  if (key == KEY_EQUAL || key == KEY_KP_PLUS) terminal_font_change(TERMINAL_FONT_LARGER);
  else if ((key == KEY_MINUS && !shift) || key == KEY_KP_MINUS) terminal_font_change(TERMINAL_FONT_SMALLER);
  else if ((key == KEY_0 && !shift) || key == KEY_KP_0) terminal_font_change(TERMINAL_FONT_NORMAL);
  else return false;
  return true;
}
bool terminal_font_wheel(int x,int y,int w,int h,int lines) {
  if (!tab_count || !lines) return false;
  struct TerminalTab *tab = &tabs[active_tab];
  int pane = pane_at(pane_layout(tab,w,h),x,y);
  if (pane < 0) return false;
  change_font(tab->panes[pane],lines < 0 ? TERMINAL_FONT_LARGER : TERMINAL_FONT_SMALLER,w,h);
  return true;
}
bool terminal_pane_focus_at(int x, int y, int w, int h) {
  if (!tab_count) return false;
  const struct TerminalTab *tab = &tabs[active_tab];
  int pane = pane_at(pane_layout(tab,w,h),x,y);
  if (pane < 0) return false;
  if ((unsigned)pane != tab->focus) select_pane(active_tab,(unsigned)pane);
  return true;
}
void terminal_scroll_at(int x, int y, int w, int h, int delta) {
  if (!tab_count || !control_contains((struct ControlRect){0,0,w,h},x,y)) return;
  const struct TerminalTab *tab = &tabs[active_tab];
  int pane = pane_at(pane_layout(tab,w,h),x,y);
  if (pane >= 0) scroll_session(tab->panes[pane],delta);
  else if (y >= TERMINAL_TAB_STRIP && y < TERMINAL_CONTENT_TOP) terminal_scroll(false,delta);
}

static struct ScrollBar pane_history_bar(const struct Terminal *tty, struct ControlRect area) {
  int top = area.y+7, height = bound(area.h-7,0,tty->rows*terminal_font(tty)->height);
  int last = tty->primary ? 0 : tty->screen.anchor-tty->screen.first;
  struct ControlRect track = {area.x+area.w-HISTORY_RIGHT_INSET-HISTORY_TRACK_WIDTH,top,
                              HISTORY_TRACK_WIDTH,height};
  return scroll_bar(track,(size_t)(last+tty->rows),(size_t)tty->rows,
                    (size_t)bound(last-tty->screen.scrollback,0,last));
}
static struct ScrollBar history_bar(const struct Terminal *tty, int w, int h) {
  const struct TerminalTab *tab = &tabs[active_tab];
  return pane_history_bar(tty,pane_layout(tab,w,h).area[tab->focus]);
}

static int last_mark_row(const struct Terminal *tty) {
  const struct TerminalScreen *screen = &tty->screen;
  return bound(screen->anchor+tty->rows-1,screen->first,screen->first+ROWS-1);
}

static bool marks_available(const struct Terminal *tty) {
  return tty && tty->screen.cells && !tty->primary && (!tty->find || !tty->find->open);
}

static int manual_mark_row(const struct Terminal *tty) {
  const struct TerminalScreen *screen = &tty->screen;
  int64_t first, last;
  selection_bounds(tty,&first,&last);
  int row = first < last ? (int)(first/COLS) :
      screen->scrollback ? screen->anchor-screen->scrollback : screen->line;
  return bound(row,screen->first,last_mark_row(tty));
}

static int next_mark_row(const struct Terminal *tty, int direction) {
  const struct TerminalScreen *screen = &tty->screen;
  int last = last_mark_row(tty);
  int start = screen->marked_row-1;
  if (start < screen->first || start > last || !screen->marks[start % ROWS]) {
    start = screen->scrollback ? screen->anchor-screen->scrollback : last+1;
    if (!screen->scrollback && direction < 0 && (screen->marks[screen->line % ROWS] & MARK_PROMPT))
      start = screen->line;
  }
  for (int row = start+direction; row >= screen->first && row <= last; row += direction)
    if (screen->marks[row % ROWS]) return row;
  return -1;
}

static void reveal_mark(struct Terminal *tty,int row) {
  struct TerminalScreen *screen = &tty->screen;
  screen->marked_row = row+1;
  screen->scrollback = bound(screen->anchor-(row-tty->rows/3),0,screen->anchor-screen->first);
  screen->selecting = false;
  scroll_bar_show(&tty->history_scroll,hal.millis());
  desktop_invalidate();
}

bool terminal_mark_is_manual(void) {
  const struct Terminal *tty = terminal_current(false);
  return marks_available(tty) && (tty->screen.marks[manual_mark_row(tty) % ROWS] & MARK_MANUAL);
}

bool terminal_mark_can(enum TerminalMarkAction action) {
  const struct Terminal *tty = terminal_current(false);
  if (!marks_available(tty)) return false;
  switch (action) {
  case TERMINAL_MARK_TOGGLE: return true;
  case TERMINAL_MARK_PREVIOUS: return next_mark_row(tty,-1) >= 0;
  case TERMINAL_MARK_NEXT: return next_mark_row(tty,1) >= 0;
  case TERMINAL_MARK_CLEAR:
    for (size_t i = 0; i < ROWS; ++i) if (tty->screen.marks[i]) return true;
    break;
  default: break;
  }
  return false;
}

void terminal_mark_action(enum TerminalMarkAction action) {
  struct Terminal *tty = terminal_current(false);
  if (!marks_available(tty)) return;
  struct TerminalScreen *screen = &tty->screen;
  switch (action) {
  case TERMINAL_MARK_TOGGLE: {
    int row = manual_mark_row(tty);
    screen->marks[row % ROWS] ^= MARK_MANUAL;
    if (!screen->marks[row % ROWS] && screen->marked_row == row+1) screen->marked_row = 0;
    break;
  }
  case TERMINAL_MARK_PREVIOUS: case TERMINAL_MARK_NEXT: {
    int row = next_mark_row(tty,action == TERMINAL_MARK_PREVIOUS ? -1 : 1);
    if (row >= 0) reveal_mark(tty,row);
    return;
  }
  case TERMINAL_MARK_CLEAR:
    memset(screen->marks,0,sizeof screen->marks);
    screen->marked_row = 0;
    break;
  default: return;
  }
  desktop_invalidate();
}

bool terminal_mark_key(unsigned key) {
  if (!marks_available(terminal_current(false))) return false;
  switch (key) {
  case KEY_M: terminal_mark_action(TERMINAL_MARK_TOGGLE); return true;
  case KEY_UP: terminal_mark_action(TERMINAL_MARK_PREVIOUS); return true;
  case KEY_DOWN: terminal_mark_action(TERMINAL_MARK_NEXT); return true;
  default: return false;
  }
}

static int mark_tick_y(const struct Terminal *tty,struct ControlRect track,int row) {
  int span = last_mark_row(tty)-tty->screen.first;
  return track.y+(row-tty->screen.first)*(track.h-MARK_TICK_HEIGHT)/(span > 0 ? span : 1);
}

static bool mark_lane_press(struct Terminal *tty,struct ControlRect track,int x,int y) {
  if (!marks_available(tty) || track.h < MARK_TICK_HEIGHT ||
      !control_contains((struct ControlRect){track.x,track.y,MARK_LANE_WIDTH,track.h},x,y))
    return false;
  int chosen = -1, distance = 6;
  int last = last_mark_row(tty);
  for (int row = tty->screen.first; row <= last; ++row) {
    if (!tty->screen.marks[row % ROWS]) continue;
    int gap = abs(y-mark_tick_y(tty,track,row)-MARK_TICK_HEIGHT/2);
    if (gap < distance) { chosen = row; distance = gap; }
  }
  if (chosen < 0) return false;
  reveal_mark(tty,chosen);
  return true;
}

bool terminal_scroll_press(int x,int y,int w,int h) {
  struct Terminal *tty = terminal_current(false);
  if (!tty) return false;
  struct ScrollBar bar = history_bar(tty,w,h);
  if (mark_lane_press(tty,bar.track,x,y)) return true;
  size_t first = bar.last-(size_t)bound(tty->screen.scrollback,0,(int)bar.last);
  if (!scroll_bar_press(bar,&tty->history_scroll,x,y,hal.millis(),&first)) return false;
  tty->screen.scrollback = (int)(bar.last-first);
  tty->screen.marked_row = 0;
  tty->screen.selecting = false;
  desktop_invalidate();
  return true;
}

bool terminal_scroll_motion(int y,int w,int h,bool down) {
  struct Terminal *tty = terminal_current(false);
  if (!tty || !tty->history_scroll.dragging) return false;
  if (window_focus() != WIN_TERMINAL) {
    terminal_scroll_cancel();
    return false;
  }
  struct ScrollBar bar = history_bar(tty,w,h);
  size_t first;
  if (scroll_bar_motion(bar,&tty->history_scroll,y,down,hal.millis(),&first))
    tty->screen.scrollback = (int)(bar.last-first);
  return true;
}

void terminal_scroll_cancel(void) {
  struct Terminal *tty = terminal_current(false);
  if (!tty || !tty->history_scroll.dragging) return;
  tty->history_scroll.dragging = false;
  scroll_bar_show(&tty->history_scroll,hal.millis());
  desktop_invalidate();
}

void terminal_scroll_hover(int x,int y,int w,int h) {
  if (!tab_count) return;
  const struct TerminalTab *tab = &tabs[active_tab];
  struct PaneLayout layout = pane_layout(tab,w,h);
  int pane = pane_at(layout,x,y);
  if (pane < 0) return;
  struct Terminal *tty = tab->panes[pane];
  if (scroll_bar_hover(pane_history_bar(tty,layout.area[pane]),&tty->history_scroll,x,y,hal.millis()))
    desktop_invalidate();
}

void terminal_scroll_tick(uint64_t now) {
  struct Terminal *active = terminal_current(false);
  if (active && (window_focus() != WIN_TERMINAL || windows_switcher_active())) {
    tabs[active_tab].dragging = false;
    terminal_scroll_cancel();
  }
  for (int i = 0; i < tab_count; ++i)
    for (unsigned j = 0; j < TERMINAL_PANES; ++j) {
      struct Terminal *tty = tabs[i].panes[j];
      if (tty && scroll_bar_tick(&tty->history_scroll,now) &&
          i == active_tab && window_content_visible(WIN_TERMINAL))
        desktop_invalidate();
    }
}

bool terminal_application_keypad(void) {
  struct Terminal *tty = terminal_current(false);
  return tty && tty->application_keypad;
}

static void pane_bytes(struct Terminal *tty,const char *bytes) { send_input(tty,bytes,strlen(bytes)); }
static void pane_key(struct Terminal *tty,unsigned key, bool shift, bool control, bool alt) {
  if (!tty) return;
  if (tty->agent) {
    tty->link_copied=false;
    tty->copy_deadline=(key==KEY_COPY && !shift && !control && !alt) ? hal.millis()+1500 : 0;
    tty->osc_active=false;
  }
  static const char lower[] = "\0\0331234567890-=\177\tqwertyuiop[]"
                              "\r\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
  static const char upper[] = "\0\033!@#$%^&*()_+\177\tQWERTYUIOP{}"
                              "\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
  if (shift && (key == KEY_PAGEUP || key == KEY_PAGEDOWN)) {
    scroll_session(tty, key == KEY_PAGEUP ? tty->rows : -tty->rows);
    return;
  }
  if (shift && key == KEY_TAB) { pane_bytes(tty,"\033[Z"); return; }
  char pad = keypad_character(key);
  if (tty->application_keypad && (pad || key == KEY_KP_ENTER)) {
    const char *keys = "0123456789.*+-/,=";
    const char *codes = "pqrstuvwxynjkmolX";
    char sequence[] = "\033OM";
    if (pad) sequence[2] = codes[strchr(keys,pad)-keys];
    pane_bytes(tty,sequence);
    return;
  }
  static const char *const cursor_keys[] = {
    [KEY_UP-KEY_HOME]="\033OA", [KEY_DOWN-KEY_HOME]="\033OB", [KEY_RIGHT-KEY_HOME]="\033OC",
    [KEY_LEFT-KEY_HOME]="\033OD", [KEY_HOME-KEY_HOME]="\033OH", [KEY_END-KEY_HOME]="\033OF"
  };
  if (tty->application_cursor && key >= KEY_HOME &&
      key-KEY_HOME < sizeof cursor_keys/sizeof *cursor_keys && cursor_keys[key-KEY_HOME]) {
    pane_bytes(tty,cursor_keys[key-KEY_HOME]);
    return;
  }
  static const char *const sequences[] = {
    [KEY_KP_ENTER] = "\r",
    [KEY_HOME] = "\033[1~", [KEY_END] = "\033[4~",
    [KEY_INSERT] = "\033[2~", [KEY_DELETE] = "\033[3~",
    [KEY_PAGEUP] = "\033[5~", [KEY_PAGEDOWN] = "\033[6~",
    [KEY_UP] = "\033[A", [KEY_DOWN] = "\033[B",
    [KEY_RIGHT] = "\033[C", [KEY_LEFT] = "\033[D",
    [KEY_F1] = "\033OP", [KEY_F2] = "\033OQ", [KEY_F3] = "\033OR", [KEY_F4] = "\033OS",
    [KEY_F5] = "\033[15~", [KEY_F6] = "\033[17~", [KEY_F7] = "\033[18~", [KEY_F8] = "\033[19~",
    [KEY_F9] = "\033[20~", [KEY_F10] = "\033[21~", [KEY_F11] = "\033[23~", [KEY_F12] = "\033[24~"
  };
  if (key < sizeof sequences / sizeof sequences[0] && sequences[key]) {
    pane_bytes(tty, sequences[key]);
    return;
  }
  if (pad || (key < sizeof lower - 1 && lower[key])) {
    char c = pad ? pad : (shift ? upper : lower)[key];
    if (control) {
      if ((c >= '@' && c <= '_') || (c >= 'a' && c <= 'z')) c &= 31;
      else if (c == ' ' || c == '2') c = 0;
      else if (c == '?') c = 127;
    }
    char bytes[] = {'\033', c};
    send_input(tty, bytes + !alt, alt ? 2 : 1);
  }
}
void terminal_key(unsigned key,bool shift,bool control,bool alt) {
  pane_key(terminal_current(false),key,shift,control,alt);
}
void terminal_agent_key(unsigned key,bool shift,bool control,bool alt) {
  pane_key(agent_pane,key,shift,control,alt);
}
static int64_t selection_point(const struct Terminal *tty, int x, int y) {
  const struct TerminalFont *font = terminal_font(tty);
  int row = tty->screen.anchor - tty->screen.scrollback + bound((y-7)/font->height,0,tty->rows-1);
  int col = bound((x-12+font->width/2)/font->width,0,tty->cols);
  return (int64_t)row * COLS + col;
}
void terminal_select(int x, int y, int height) {
  struct Terminal *tty = terminal_current(false);
  if (!tty) return;
  clear_selection(tty);
  if (!tty->screen.cells || y < 7 || y >= height - 39) return;
  tty->screen.selection_start = tty->screen.selection_end = selection_point(tty, x, y);
  tty->screen.selecting = true;
}
bool terminal_select_motion(int x, int y, bool down) {
  struct Terminal *tty = terminal_current(false);
  if (!tty || !tty->screen.selecting) return false;
  bool focused = window_focus() == WIN_TERMINAL;
  if (focused) tty->screen.selection_end = selection_point(tty, x, y);
  tty->screen.selecting = down && focused;
  return true;
}
bool terminal_body_tap(int x, int y, int w, int h) {
  if (!tab_count) return false;
  struct TerminalTab *tab = &tabs[active_tab];
  struct PaneLayout layout = pane_layout(tab,w,h);
  if (control_contains(layout.divider,x,y)) {
    terminal_scroll_cancel();
    terminal_current(false)->screen.selecting = false;
    tab->dragging = true;
    return true;
  }
  if (!terminal_pane_focus_at(x,y,w,h)) return false;
  struct ControlRect area = layout.area[tab->focus];
  if (agent_link_at(terminal_current(false),x-area.x,y-area.y,true)) return true;
  if (!terminal_scroll_press(x,y,w,h))
    terminal_select(x-area.x,y-area.y,area.h+TERMINAL_FOOT);
  return true;
}
bool terminal_body_motion(int x, int y, int w, int h, bool down) {
  if (!tab_count) return false;
  struct TerminalTab *tab = &tabs[active_tab];
  struct PaneLayout layout = pane_layout(tab,w,h);
  if (tab->dragging) {
    if (window_focus() == WIN_TERMINAL && !windows_switcher_active() && layout.divider.w) {
      int axis = tab->below ? h-TERMINAL_CONTENT_TOP : w;
      int length = axis-DIVIDER_WIDTH, limit = tab->below ? PANE_MIN_H : PANE_MIN_W;
      int pointer = (tab->below ? y-TERMINAL_CONTENT_TOP : x)-DIVIDER_WIDTH/2;
      int split_at = bound(pointer,limit,length-limit)*DIVIDER_SCALE/length;
      if (split_at != tab->split_at) {
        tab->split_at = split_at;
        desktop_invalidate();
      }
      tab->dragging = down;
    } else tab->dragging = false;
    return true;
  }
  if (terminal_scroll_motion(y,w,h,down)) return true;
  struct ControlRect area = layout.area[tab->focus];
  return terminal_select_motion(x-area.x,y-area.y,down);
}
bool terminal_has_selection(void) {
  const struct Terminal *tty = terminal_current(false);
  return tty && tty->screen.selection_start != tty->screen.selection_end;
}
static size_t encode_cell(uint32_t cp, char out[5]) {
  out[0] = 0;
  if (cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) cp = 0xfffd;
  if (cp <= 0xffff) {
    append_unicode(out, 5, cp);
    return strlen(out);
  }
  out[0] = (char)(0xf0 | (cp >> 18));
  out[1] = (char)(0x80 | ((cp >> 12) & 63));
  out[2] = (char)(0x80 | ((cp >> 6) & 63));
  out[3] = (char)(0x80 | (cp & 63));
  out[4] = 0;
  return 4;
}

static locale_t find_locale(void) {
  static bool initialized;
  static locale_t unicode;
  if (!initialized) {
    unicode = newlocale(LC_CTYPE_MASK,"C.UTF-8",NULL);
    initialized = true;
  }
  return unicode;
}

static bool find_word_char(uint32_t cp) {
  if (cp < 128)
    return cp == '_' || (cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z');
  locale_t unicode = find_locale();
  return unicode && iswalnum_l((wint_t)cp,unicode);
}

// 只在命中後讀取相鄰字元。自動折行延續同一行，寬字的尾格不算分隔符。
static bool find_word_neighbor(const struct Terminal *tty, int64_t position, int step, int end) {
  const struct TerminalScreen *screen = &tty->screen;
  int row = (int)(position/COLS), col = (int)(position%COLS)+step;
  if (col < 0) {
    if (row == screen->first) return false;
    int wrap = screen->wrapped[(row-1)%ROWS];
    if (!wrap || wrap > tty->cols) return false;
    --row;
    col = wrap-1;
  } else {
    int wrap = screen->wrapped[row%ROWS];
    if (wrap && wrap <= tty->cols && col == wrap) {
      if (++row >= end) return false;
      col = 0;
    } else if (col >= tty->cols) return false;
  }
  const uint32_t *cells = screen->cells[row%ROWS];
  if (step < 0 && col && cells[col] == WIDE_TRAIL) --col;
  if (screen->styles && (screen->styles[row%ROWS][col].flags & INVISIBLE)) return false;
  return cells[col] != WIDE_TRAIL && find_word_char(cells[col]);
}

static uint32_t fold_find(uint32_t cp, bool sensitive) {
  if (sensitive) return cp;
  if (cp < 128) return cp >= 'A' && cp <= 'Z' ? cp + ('a'-'A') : cp;
  locale_t unicode = find_locale();
  return unicode ? (uint32_t)towlower_l((wint_t)cp,unicode) : cp;
}

struct FindOrder { struct FindHit first, last, older, newer, current; int64_t marked; };

static void record_hit(struct TerminalFind *find, struct FindOrder *order, int64_t start, int64_t end) {
  struct FindHit hit = {start,end,++find->count};
  if (!order->first.number) order->first = hit;
  order->last = hit;
  if (start < find->active.start) order->older = hit;
  else if (start == find->active.start) order->current = hit;
  else if (!order->newer.number) order->newer = hit;

  /* 重疊命中只需補上尚未標記的儲存格。 */
  for (int64_t p = start > order->marked ? start : order->marked; p < end; ++p) {
    unsigned slot = (unsigned)(p % (ROWS*COLS));
    find->matches[slot/8] |= (uint8_t)(1u << (slot%8));
  }
  order->marked = end;
}

static void scan_find(struct Terminal *tty, struct FindOrder *order) {
  struct TerminalFind *find = tty->find;
  const struct TerminalScreen *screen = &tty->screen;
  uint32_t pattern[DESKTOP_EDIT_BYTES];
  uint16_t prefix[DESKTOP_EDIT_BYTES] = {0};
  int64_t positions[DESKTOP_EDIT_BYTES];
  unsigned count = 0, matched = 0, seen = 0;
  for (const char *p = find->scanned; *p;)
    pattern[count++] = fold_find(next_unicode(&p),find->scanned_case);
  if (!count || !screen->cells) return;
  for (unsigned i = 1; i < count; ++i) {
    unsigned n = prefix[i-1];
    while (n && pattern[i] != pattern[n]) n = prefix[n-1];
    prefix[i] = (uint16_t)(n+(pattern[i] == pattern[n]));
  }

  int end = bound(screen->anchor+tty->rows,screen->first,screen->first+ROWS);
  for (int row = screen->first; row < end; ++row) {
    const uint32_t *cells = screen->cells[row%ROWS];
    const struct TerminalStyle *style = screen->styles ? screen->styles[row%ROWS] : NULL;
    int wrap = screen->wrapped[row%ROWS];
    int stop = wrap ? bound(wrap,0,tty->cols) : tty->cols;
    if (!wrap) while (stop > 0 && !cells[stop-1]) --stop;
    for (int col = 0; col < stop; ++col) {
      if (cells[col] == WIDE_TRAIL) continue;
      if (style && style[col].flags&INVISIBLE) { matched = 0; continue; }
      uint32_t cp = fold_find(cells[col] ? cells[col] : ' ',find->scanned_case);
      int64_t cell = (int64_t)row*COLS+col;
      positions[seen++ % count] = cell;
      while (matched && pattern[matched] != cp) matched = prefix[matched-1];
      if (pattern[matched] != cp) continue;
      if (++matched == count) {
        int64_t until = cell+1+(col+1 < stop && cells[col+1] == WIDE_TRAIL);
        int64_t start = positions[(seen-count)%count];
        if (!find->scanned_word || (!find_word_neighbor(tty,start,-1,end) &&
                                   !find_word_neighbor(tty,until-1,1,end)))
          record_hit(find,order,start,until);
        matched = prefix[matched-1];
      }
    }
    if (!wrap || wrap > tty->cols) matched = 0;
  }
}

static void reveal_hit(struct Terminal *tty, bool show_position) {
  struct FindHit match = tty->find->active;
  if (!match.number) return;
  tty->screen.marked_row = 0;
  int first = (int)(match.start/COLS), last = (int)((match.end-1)/COLS);
  int top = tty->screen.anchor-tty->screen.scrollback;
  if (first >= top && last < top+tty->rows) return;
  int margin = bound(tty->rows-(last-first+1),0,tty->rows)/2;
  tty->screen.scrollback = bound(tty->screen.anchor-(first-margin),0,tty->screen.anchor-tty->screen.first);
  if (show_position && !tty->primary) scroll_bar_show(&tty->history_scroll,hal.millis());
}

static void refresh_find(struct Terminal *tty, int direction) {
  struct TerminalFind *find = tty->find;
  if (!find || !find->open) return;
  bool new_query = find->scanned_case != find->case_sensitive ||
                   find->scanned_word != find->whole_word || strcmp(find->query,find->scanned);
  if (!direction && !new_query && find->revision == tty->revision) return;
  memcpy(find->scanned,find->query,sizeof find->scanned);
  find->scanned_case = find->case_sensitive;
  find->scanned_word = find->whole_word;
  find->revision = tty->revision;
  unsigned old_match = find->active.number;
  find->count = 0;
  memset(find->matches,0,sizeof find->matches);
  struct FindOrder order = {0};
  scan_find(tty,&order);
  if (new_query || !old_match) find->active = order.last;
  else if (direction < 0) find->active = order.older.number ? order.older : order.last;
  else if (direction > 0) find->active = order.newer.number ? order.newer : order.first;
  else find->active = order.current.number ? order.current : order.last;
  if (direction || new_query || !old_match || !order.current.number) reveal_hit(tty,direction || new_query);
}

static void find_from_selection(struct Terminal *tty);

void terminal_find_open(void) {
  struct Terminal *tty = terminal_current(false);
  if (!tty) return;
  if (!tty->find) tty->find = calloc(1,sizeof *tty->find);
  if (!tty->find) return;
  if (!tty->find->open) {
    tty->find->open = true;
    find_from_selection(tty);
    clear_selection(tty);
    desktop_discard_input();
  }
  refresh_find(tty,0);
  reveal_hit(tty,true);
  input_caret_reset();
  desktop_invalidate();
}

char *terminal_find_editor(void) {
  struct Terminal *tty = terminal_current(false);
  return tty && tty->find && tty->find->open ? tty->find->query : NULL;
}

char *terminal_rename_editor(void) { return rename_tab.open ? rename_tab.draft : NULL; }
char *terminal_input_editor(void) {
  return rename_tab.open ? rename_tab.draft : terminal_find_editor();
}

void terminal_rename_open(void) {
  if (rename_tab.open || !tab_count) return;
  desktop_discard_input();
  clear_selection(terminal_current(false));
  strcpy(rename_tab.draft,tabs[active_tab].title);
  rename_tab.error = 0;
  rename_tab.open = true;
  input_caret_reset();
  desktop_invalidate();
}

void terminal_rename_cancel(void) {
  if (!rename_tab.open) return;
  if (window_focus() == WIN_TERMINAL) desktop_discard_input();
  rename_tab.open = false;
  rename_tab.draft[0] = 0;
  desktop_invalidate();
}

static bool valid_tab_title(const char *input) {
  char title[TAB_TITLE_BYTES] = "";
  clipboard_append(title,sizeof title,input);
  bool valid = !strcmp(title,input) && !strpbrk(title,"\n\t");
  for (const char *p = title; valid && *p;) {
    unsigned cp = next_unicode(&p);
    valid = cp < 0x80 || cp >= 0xa0;
  }
  return valid;
}
bool terminal_rename_accept(void) {
  if (!rename_tab.open || !tab_count || desktop_commit_input()) return false;
  const char *input = rename_tab.draft;
  if (!valid_tab_title(input)) {
    rename_tab.error = strlen(input) >= TAB_TITLE_BYTES ? T_terminal_tab_name_limit : T_terminal_tab_name_invalid;
    desktop_invalidate();
    return false;
  }
  strcpy(tabs[active_tab].title,input);
  terminal_rename_cancel();
  return true;
}

void terminal_find_close(void) {
  struct Terminal *tty = terminal_current(false);
  if (!tty || !tty->find || !tty->find->open) return;
  tty->find->open = false;
  desktop_discard_input();
}

void terminal_find_toggle_word(void) {
  struct Terminal *tty = terminal_current(false);
  if (!tty || !tty->find || !tty->find->open) return;
  tty->find->whole_word = !tty->find->whole_word;
  terminal_find_move(0);
}

void terminal_find_move(int direction) {
  struct Terminal *tty = terminal_current(false);
  if (!tty) return;
  refresh_find(tty,direction);
  input_caret_reset();
  desktop_invalidate();
}
static void selected_row(const struct Terminal *tty, int row, int64_t start, int64_t end,
                         int *left, int *right) {
  int64_t offset = (int64_t)row * COLS;
  *left = bound((int)(start - offset), 0, tty->cols);
  *right = bound((int)(end - offset), 0, tty->cols);
  const uint32_t *cells = tty->screen.cells[row % ROWS];
  if (*left > 0 && *left < *right && cells[*left] == WIDE_TRAIL) --*left;
  if (*right > *left && *right < tty->cols && cells[*right] == WIDE_TRAIL) ++*right;
}
static size_t copy_cells(const struct Terminal *tty, int64_t start, int64_t end,
                         char *text, size_t capacity, bool selection, bool export) {
  int last = (int)((end - 1) / COLS);
  size_t used = 0;
  for (int row = (int)(start / COLS); row <= last; ++row) {
    const uint32_t *cells = tty->screen.cells[row % ROWS];
    const struct TerminalStyle *styles = tty->screen.styles ? tty->screen.styles[row % ROWS] : NULL;
    int left = 0, right = COLS;
    if (selection) selected_row(tty, row, start, end, &left, &right);
    int wrap = tty->screen.wrapped[row % ROWS];
    if (wrap && right > wrap) right = wrap;
    while (right > left && !cells[right - 1]) --right;
    for (int col = left; col < right; ++col) {
      if (cells[col] == WIDE_TRAIL) continue;
      char glyph[5];
      uint32_t cp = cells[col];
      /* 匯出可讀文字時遮蔽畫面刻意隱藏的字元，並略過內嵌控制碼。 */
      if (export && ((styles && (styles[col].flags & INVISIBLE)) ||
                     cp < 32 || (cp >= 127 && cp < 160) ||
                     (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff)) cp = 0;
      size_t size = encode_cell(cp ? cp : ' ', glyph);
      if (size >= capacity - used) goto done;
      memcpy(text + used, glyph, size);
      used += size;
    }
    if (row != last && !wrap) {
      if (used + 1 == capacity) break;
      text[used++] = '\n';
    }
  }
done:
  text[used] = 0;
  return used;
}

// 以匯出模式遮蔽不可見字元。多留一個 UTF-8 字元，避免過長選取被截成另一個查詢。
static void find_from_selection(struct Terminal *tty) {
  int64_t start, end;
  selection_bounds(tty,&start,&end);
  if (start == end || !tty->screen.cells) return;
  char text[DESKTOP_EDIT_BYTES+4];
  size_t size = copy_cells(tty,start,end,text,sizeof text,true,true);
  if (size < sizeof tty->find->query && !strchr(text,'\n') && strspn(text," ") < size)
    memcpy(tty->find->query,text,size+1);
}

bool terminal_share_selection(char *out,size_t capacity) {
  const struct Terminal *tty=terminal_current(false);
  if (!tty || !tty->screen.cells || !terminal_has_selection() || capacity<5) return false;
  int64_t start,end;
  selection_bounds(tty,&start,&end);
  // 保留額外四個位元組以辨識截斷，並沿用匯出日誌的隱藏字元遮蔽。
  size_t n=copy_cells(tty,start,end,out,capacity,true,true);
  return n && n<capacity-4;
}
bool terminal_copy_selection(char *text, size_t capacity) {
  if (!capacity || !terminal_has_selection()) return false;
  const struct Terminal *tty = terminal_current(false);
  int64_t start, end;
  selection_bounds(tty, &start, &end);
  return copy_cells(tty,start,end,text,capacity,true,false) != 0;
}

bool terminal_can_export(bool selection) {
  const struct Terminal *tab = terminal_current(false);
  return tab && tab->screen.cells && !transcript.child &&
         (!selection || terminal_has_selection());
}

static void discard_transcript(void) {
  if (transcript.text) {
    explicit_bzero(transcript.text,transcript.length);
    free(transcript.text);
    transcript.text = NULL;
  }
}
static void export_status(unsigned notice) {
  if (transcript.tab) transcript.tab->export_notice = notice;
  desktop_invalidate();
}
static void close_transcript_stream(void) {
  close(transcript.stream);
  transcript.stream = -1;
  discard_transcript();
}
static void poll_transcript(short events) {
  if (!transcript.child) {
    if (transcript.text && !file_picker_belongs_to(WIN_TERMINAL)) {
      discard_transcript();
      transcript.tab = NULL;
    }
    return;
  }
  if (transcript.stream >= 0 && transcript.text && (events & POLLOUT)) {
    ssize_t n = send(transcript.stream,transcript.text+transcript.sent,
                     transcript.length-transcript.sent,MSG_NOSIGNAL);
    if (n > 0) {
      transcript.sent += (size_t)n;
      if (transcript.sent == transcript.length) {
        shutdown(transcript.stream,SHUT_WR);
        discard_transcript();
      }
    } else if (n < 0 && errno != EAGAIN && errno != EINTR) {
      close_transcript_stream();
    }
  }
  if (transcript.stream >= 0) {
    if (!(events & (POLLIN | TERMINAL_POLL_ERROR))) return;
    char message[512];
    ssize_t n = recv(transcript.stream,message,sizeof message,0);
    if (n > 0) {
      size_t room = sizeof transcript.reply-1-transcript.received;
      size_t copy = (size_t)n < room ? (size_t)n : room;
      memcpy(transcript.reply+transcript.received,message,copy);
      transcript.received += copy;
      transcript.reply[transcript.received] = 0;
      return;
    }
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
    close_transcript_stream();
  }
  int status;
  pid_t result = waitpid(transcript.child,&status,WNOHANG);
  if (!result || (result < 0 && errno == EINTR)) return;
  transcript.child = 0;
  unsigned notice = T_files_io;
  if (result > 0 && WIFEXITED(status) && !WEXITSTATUS(status)) {
    if (!strncmp(transcript.reply,"S\t",2)) notice = T_text_saved;
    else if (!strncmp(transcript.reply,"U\t",2)) notice = T_text_saved_unconfirmed;
    else if (!strcmp(transcript.reply,"E\texists\n")) notice = T_files_exists;
    else if (!strcmp(transcript.reply,"E\tpermission\n")) notice = T_files_permission;
  }
  export_status(notice);
  transcript.tab = NULL;
}

bool terminal_layout_available(void) { return layout_job.child <= 0; }

void terminal_layout_action(bool save) {
  if (!terminal_layout_available() || (save && !tab_count)) return;
  char *args[] = {"agenticos","--terminal-layout",save ? "save" : "open","--ui",NULL};
  layout_job.child = desktop_start_helper("/opt/agenticos/agenticos",args,&layout_job.stream,false);
  layout_job.save = save;
  layout_job.result = 0;
  if (layout_job.child <= 0 || fcntl(layout_job.stream,F_SETFL,O_NONBLOCK) < 0) {
    if (layout_job.stream >= 0) close(layout_job.stream);
    layout_job.stream = -1;
    if (layout_job.child > 0) kill(layout_job.child,SIGTERM);
  } else shutdown(layout_job.stream,SHUT_WR);
  if (terminal_current(false)) input_notice(terminal_current(false),layout_job.child > 0 ? 0 : T_terminal_layout_failed);
  desktop_invalidate();
}

static void poll_layout_job(short events) {
  if (layout_job.child <= 0) return;
  if (layout_job.stream >= 0) {
    if (!(events & (POLLIN | TERMINAL_POLL_ERROR))) return;
    char result[8];
    ssize_t size = read(layout_job.stream,result,sizeof result);
    if (size < 0 && (errno == EINTR || errno == EAGAIN)) return;
    if (size > 0) {
      layout_job.result = size == 1 && !layout_job.result ? result[0] : '?';
      return;
    }
    close(layout_job.stream);
    layout_job.stream = -1;
  }
  int status;
  pid_t child = waitpid(layout_job.child,&status,WNOHANG);
  if (!child || (child < 0 && errno == EINTR)) return;
  unsigned notice = T_terminal_layout_failed;
  if (child > 0 && WIFEXITED(status) && !WEXITSTATUS(status)) {
    switch (layout_job.result) {
    case 's': notice = layout_job.save ? T_terminal_layout_saved : T_terminal_layout_opened; break;
    case 'm': notice = T_terminal_layout_missing; break;
    case 'c': notice = T_terminal_layout_capacity; break;
    }
  }
  layout_job.child = 0;
  if (terminal_current(false)) input_notice(terminal_current(false),notice);
}

static void export_picked(const char *path,void *context) {
  (void)context;
  if (!transcript.text || !transcript.tab) return;
  char length[24];
  snprintf(length,sizeof length,"%zu",transcript.length);
  char *args[] = {"agenticos","--files","--ui","document-copy",(char *)path,"0",length,NULL};
  transcript.received = transcript.sent = 0;
  transcript.reply[0] = 0;
  transcript.child = desktop_start_helper("/opt/agenticos/agenticos",args,&transcript.stream,false);
  if (transcript.child <= 0) {
    transcript.child = 0;
    transcript.stream = -1;
    discard_transcript();
    export_status(T_files_io);
    transcript.tab = NULL;
    return;
  }
  if (fcntl(transcript.stream,F_SETFL,O_NONBLOCK) < 0) close_transcript_stream();
  export_status(T_terminal_exporting);
}

void terminal_export(bool selection) {
  if (!terminal_can_export(selection)) return;
  struct Terminal *tty = terminal_current(false);
  discard_transcript();
  transcript.tab = tty;
  int64_t start = (int64_t)tty->screen.first*COLS, end;
  if (selection) selection_bounds(tty,&start,&end);
  else {
    int last = bound(tty->screen.anchor+tty->rows-1,tty->screen.first,tty->screen.first+ROWS-1);
    while (last > tty->screen.line) {
      const uint32_t *cells = tty->screen.cells[last % ROWS];
      int col = 0;
      while (col < COLS && !cells[col]) ++col;
      if (col < COLS) break;
      --last;
    }
    end = ((int64_t)last+1)*COLS;
  }
  enum { CAPACITY = ROWS*(COLS*4+1)+2 };
  transcript.text = malloc(CAPACITY);
  if (!transcript.text) {
    export_status(T_out_of_memory);
    transcript.tab = NULL;
    return;
  }
  transcript.length = copy_cells(tty,start,end,transcript.text,CAPACITY,selection,true);
  if (!transcript.length) {
    discard_transcript();
    export_status(T_terminal_export_empty);
    transcript.tab = NULL;
    return;
  }
  if (!selection && transcript.text[transcript.length-1] != '\n') {
    transcript.text[transcript.length++] = '\n';
    transcript.text[transcript.length] = 0;
  }
  char name[64];
  snprintf(name,sizeof name,"terminal-%u%s.txt",tty->serial,selection ? "-selection" : "");
  export_status(0);
  file_picker_save(WIN_TERMINAL,".",name,selection ? T_terminal_export_selection : T_terminal_export,
                   export_picked,NULL);
}
static unsigned char locate_tab(unsigned id,int *source) {
  if (!window_get(WIN_TERMINAL)->open || rename_tab.open) return 4;
  int index = 0;
  while (index < tab_count && tabs[index].serial != id) ++index;
  if (index == tab_count) return 6;
  *source = index;
  return 0;
}

// 只改變終端機內的選取項目，不將背景視窗帶到前景。0 保留原窗格。
unsigned char terminal_focus_tab(unsigned id,unsigned pane) {
  int index;
  unsigned char status=locate_tab(id,&index);
  if (status) return status;
  unsigned slot=pane ? pane-1 : tabs[index].focus;
  if (slot>=TERMINAL_PANES || !tabs[index].panes[slot]) return 7;
  if (index!=active_tab || slot!=tabs[index].focus) select_pane(index,slot);
  return 0;
}

// 由桌面依當下的排列解析位置，切換及驗證窗格在同一次事件內完成。
unsigned char terminal_focus_relative(const char *selector,unsigned pane) {
  if (!tab_count) return 6;
  int index;
  if (!strcmp(selector,"first")) index=0;
  else if (!strcmp(selector,"last")) index=tab_count-1;
  else if (!strcmp(selector,"next")) index=(active_tab+1)%tab_count;
  else if (!strcmp(selector,"previous")) index=(active_tab+tab_count-1)%tab_count;
  else return 6;
  return terminal_focus_tab(tabs[index].serial,pane);
}

static unsigned char tab_destination(unsigned id,int step,unsigned position,int *source,int *destination) {
  int index;
  unsigned char status=locate_tab(id,&index);
  if (status) return status;
  int other = step ? index+step : (int)position-1;
  if (other < 0 || other >= tab_count) return 7;
  *source = index;
  *destination = other;
  return 0;
}
bool terminal_can_move_tab(unsigned id,bool right) {
  int source, destination;
  return !tab_destination(id,right ? 1 : -1,0,&source,&destination);
}
static unsigned char reorder_tab(unsigned id,int step,unsigned position) {
  int index, other;
  unsigned char status = tab_destination(id,step,position,&index,&other);
  if (status) return status;
  if (index == other) return 0;
  // 每次只搬動受影響的區間，保留原本聚焦的 PTY 與所有窗格狀態。
  bool focused = active_tab == index;
  struct TerminalTab moved = tabs[index];
  if (index < other) {
    memmove(tabs+index,tabs+index+1,(size_t)(other-index)*sizeof moved);
    if (active_tab > index && active_tab <= other) --active_tab;
  } else {
    memmove(tabs+other+1,tabs+other,(size_t)(index-other)*sizeof moved);
    if (active_tab >= other && active_tab < index) ++active_tab;
  }
  tabs[other] = moved;
  if (focused) active_tab = other;
  desktop_invalidate();
  return 0;
}
unsigned char terminal_place_tab(unsigned id,unsigned position) {
  if (!position || position > TERMINAL_TABS) return 7;
  return reorder_tab(id,0,position);
}
unsigned char terminal_move_tab(unsigned id,bool right) {
  return reorder_tab(id,right ? 1 : -1,0);
}
bool terminal_move_tab_key(unsigned key) {
  if (key==KEY_9) {
    terminal_focus_relative("last",0);
    return true;
  }
  if (key>=KEY_1 && key<=KEY_8) {
    int index=(int)(key-KEY_1);
    if (index<tab_count) terminal_focus_tab(tabs[index].serial,0);
    return true;
  }
  if (key != KEY_PAGEUP && key != KEY_PAGEDOWN) return false;
  if (tab_count) terminal_move_tab(tabs[active_tab].serial,key == KEY_PAGEDOWN);
  return true;
}
bool terminal_tab_key(unsigned key, bool open_close, bool switch_tab) {
  if (open_close && key == KEY_T) { open_tab(); return true; }
  if (open_close && key == KEY_W) {
    if (tab_count) close_tab(active_tab);
    return true;
  }
  if (switch_tab && (key == KEY_PAGEUP || key == KEY_PAGEDOWN)) {
    terminal_focus_relative(key == KEY_PAGEUP ? "previous" : "next",0);
    return true;
  }
  return false;
}

bool terminal_pane_key(unsigned key, bool shift) {
  const struct Terminal *tty = terminal_current(false);
  if (!tty || tty->editor_session) return false;
  const struct TerminalTab *tab = &tabs[active_tab];
  if (shift && (key == KEY_EQUAL || key == KEY_MINUS)) {
    split_pane(key == KEY_MINUS);
    return true;
  }
  if (shift && key == KEY_W && tab->panes[1]) {
    close_split();
    return true;
  }
  if (shift && tab->panes[1] && key == KEY_Z) {
    terminal_pane_action(tab->zoomed ? TERMINAL_PANE_RESTORE : TERMINAL_PANE_ZOOM,0);
    return true;
  }
  if (shift || !tab->panes[1]) return false;
  if (key == (tab->below ? KEY_UP : KEY_LEFT)) select_pane(active_tab,0);
  else if (key == (tab->below ? KEY_DOWN : KEY_RIGHT)) select_pane(active_tab,1);
  else return false;
  return true;
}

struct PaneTools { struct ControlRect columns, rows, focus, close, actions; };
static void terminal_button(struct ControlRect r,enum Icon icon,unsigned title,bool enabled) {
  control_draw_icon(r,icon,false,enabled);
  control_hint(r,title);
}
bool terminal_settings_hit(int x,int y,int w) {
  return w>=540 && control_contains((struct ControlRect){w-39,4,32,30},x,y);
}
static struct PaneTools pane_tools(int w) {
  struct PaneTools tools = {0};
  const struct Terminal *tty = terminal_current(false);
  if (!tty || tty->editor_session) return tools;
  bool pair = tabs[active_tab].panes[1] != NULL;
  if (w>=540) w-=42;
  int x = w-PANE_TOOLS_WIDTH*(pair ? 2 : 1)-(pair ? 36 : 0)+2;
  tools.columns = (struct ControlRect){x,4,32,30};
  tools.rows = (struct ControlRect){x+36,4,32,30};
  if (pair) {
    tools.focus = (struct ControlRect){x+72,4,32,30};
    tools.close = (struct ControlRect){x+108,4,32,30};
    tools.actions = (struct ControlRect){x+144,4,32,30};
  }
  return tools;
}
bool terminal_pane_menu_hit(int x,int y,int w) {
  return terminal_pane_split() && control_contains(pane_tools(w).actions,x,y);
}
static int terminal_tab_right(int w) {
  struct PaneTools tools = pane_tools(w);
  return tools.columns.w ? tools.columns.x-4 : w-(w>=540 ? 42 : 0);
}
enum { REOPEN_TAB_SPACE = 38 };
static struct ControlRect reopen_tab_button(int right) {
  return (struct ControlRect){right-46-REOPEN_TAB_SPACE,3,
    right >= 192 && recently_closed_count && terminal_can_open_tab() ? 34 : 0,30};
}
static struct TabStrip terminal_tabs_layout(int w) {
  int right = terminal_tab_right(w);
  int space = reopen_tab_button(right).w ? REOPEN_TAB_SPACE : 0;
  struct TabStrip strip = tab_strip_layout(right-space,8,tab_count,active_tab,&tab_start);
  strip.add.x += space;
  if (!space && !strip.forward.w) strip.add.x=strip.left+strip.shown*strip.width+4;
  return strip;
}
bool terminal_tab_tap(int x, int y, int w) {
  if (y < 0 || y >= TERMINAL_TAB_STRIP) return false;
  struct PaneTools tools = pane_tools(w);
  if (control_contains(tools.columns,x,y)) { split_pane(false); return true; }
  if (control_contains(tools.rows,x,y)) { split_pane(true); return true; }
  if (control_contains(tools.focus,x,y)) { select_pane(active_tab,1u-tabs[active_tab].focus); return true; }
  if (control_contains(tools.close,x,y)) { close_split(); return true; }
  struct TabStrip strip = terminal_tabs_layout(w);
  if (control_contains(strip.add,x,y)) open_tab();
  else if (control_contains(reopen_tab_button(terminal_tab_right(w)),x,y)) terminal_reopen_last_tab();
  else if (strip.first && control_contains(strip.back,x,y)) select_tab(strip.first-1);
  else if (strip.first+strip.shown < tab_count && control_contains(strip.forward,x,y))
    select_tab(strip.first+strip.shown);
  else for (int i = 0; i < strip.shown; ++i) {
    struct ControlRect r = tab_rect(strip,i);
    if (!control_contains(r,x,y)) continue;
    int index = strip.first+i;
    if (tab_count > 1 && x >= r.x+r.w-28) close_tab(index);
    else select_tab(index);
    break;
  }
  return true;
}
unsigned terminal_tab_context(int x, int y, int w) {
  if (y < 0 || y >= TERMINAL_TAB_STRIP) return 0;
  struct TabStrip strip = terminal_tabs_layout(w);
  for (int i = 0; i < strip.shown; ++i)
    if (control_contains(tab_rect(strip,i),x,y)) {
      select_tab(strip.first+i);
      return tabs[active_tab].serial;
    }
  return 0;
}
size_t terminal_tabs_status(char *reply,size_t capacity,bool include_recently_closed) {
  bool open = window_get(WIN_TERMINAL)->open;
  int written = include_recently_closed ? snprintf(reply,capacity,"v2\t%u\n",open ? recently_closed_count : 0) :
                                         snprintf(reply,capacity,"v1\n");
  if (written < 0 || (size_t)written >= capacity) return 0;
  size_t used = (size_t)written;
  if (!open) return used;
  for (int i = 0; i < tab_count; ++i) {
    const struct TerminalTab *tab = &tabs[i];
    const struct Terminal *second = tab->panes[1];
    bool ended = tab->panes[0]->ended && (!second || second->ended);
    written = snprintf(reply+used,capacity-used,"%u\t%d\t%u\t%u\t%d\t%s\n",
                       tab->serial,i == active_tab,second ? 2u : 1u,tab->focus+1,ended,tab->title);
    if (written < 0 || (size_t)written >= capacity-used) return 0;
    used += (size_t)written;
  }
  return used;
}

/* 每一分頁記錄標題、分割設定及各窗格路徑。 */
static size_t write_tab_layout(unsigned char *data,const struct TerminalTab *tab) {
  _Static_assert(TAB_TITLE_BYTES + 5 + TERMINAL_PANES*(PATH_MAX+2) <= TERMINAL_TAB_LAYOUT_LIMIT-6,
                 "終端機分頁配置容量不足");
  size_t title = strlen(tab->title), used = 0;
  unsigned count = tab->panes[1] ? 2 : 1;
  unsigned ratio = count == 2 ? (unsigned)tab->split_at : DIVIDER_SCALE/2;
  data[used++] = title;
  data[used++] = count;
  data[used++] = tab->focus;
  data[used++] = count == 2 && tab->below;
  data[used++] = ratio & 255;
  data[used++] = ratio >> 8;
  memcpy(data+used,tab->title,title);
  used += title;
  for (unsigned p = 0; p < count; ++p) {
    const struct Terminal *pane = tab->panes[p];
    char path[PATH_MAX];
    int fd = pane_open_directory(pane,path,sizeof path);
    size_t length = fd >= 0 ? strlen(path) : 0;
    if (fd >= 0) close(fd);
    data[used++] = pane->font_step-MIN_FONT_STEP;
    data[used++] = length & 255;
    data[used++] = length >> 8;
    if (length) memcpy(data+used,path,length);
    used += length;
  }
  return used;
}
size_t terminal_layout_snapshot(unsigned char *data,size_t capacity) {
  if (!tab_count || capacity < TERMINAL_LAYOUT_LIMIT) return 0;
  memcpy(data,"AOT1",4);
  data[4] = tab_count;
  data[5] = active_tab;
  size_t used = 6;
  for (int i = 0; i < tab_count; ++i) used += write_tab_layout(data+used,&tabs[i]);
  return used;
}

struct LayoutReader { const unsigned char *body; size_t left; };
static const unsigned char *layout_take(struct LayoutReader *reader,size_t size) {
  if (size > reader->left) return NULL;
  const unsigned char *field = reader->body;
  reader->body += size;
  reader->left -= size;
  return field;
}

unsigned char terminal_layout_restore(const unsigned char *data,size_t size) {
  if (size < 6 || size > TERMINAL_LAYOUT_LIMIT || memcmp(data,"AOT1",4) ||
      !data[4] || data[4] > TERMINAL_TABS || data[5] >= data[4]) return 6;
  unsigned count = data[4];
  if (count > (unsigned)(TERMINAL_TABS-tab_count)) return 5;
  struct LayoutReader reader = {data+6,size-6};
  struct TerminalTab staged[TERMINAL_TABS] = {0};
  struct { const unsigned char *data; unsigned length; int font; } panes[TERMINAL_TABS][TERMINAL_PANES] = {0};
  for (unsigned i = 0; i < count; ++i) {
    const unsigned char *tab = layout_take(&reader,6);
    if (!tab || tab[0] >= TAB_TITLE_BYTES || !tab[1] || tab[1] > TERMINAL_PANES ||
        tab[2] >= tab[1] || tab[3] > 1) return 6;
    unsigned ratio = tab[4] + ((unsigned)tab[5]<<8);
    if (ratio > DIVIDER_SCALE || (tab[1] == 1 && (tab[3] || ratio != DIVIDER_SCALE/2))) return 6;
    const unsigned char *title = layout_take(&reader,tab[0]);
    if (!title || memchr(title,0,tab[0])) return 6;
    memcpy(staged[i].title,title,tab[0]);
    if (!valid_tab_title(staged[i].title)) return 6;
    staged[i].focus = tab[2];
    staged[i].below = tab[3];
    staged[i].split_at = ratio;
    for (unsigned p = 0; p < tab[1]; ++p) {
      const unsigned char *pane = layout_take(&reader,3);
      if (!pane || pane[0] > MAX_FONT_STEP-MIN_FONT_STEP) return 6;
      unsigned length = pane[1] + ((unsigned)pane[2]<<8);
      const unsigned char *path = layout_take(&reader,length);
      if (!path || length >= PATH_MAX || (length && (*path != '/' || memchr(path,0,length)))) return 6;
      panes[i][p].data = path;
      panes[i][p].length = length;
      panes[i][p].font = pane[0]+MIN_FONT_STEP;
    }
  }
  if (reader.left) return 6;
  for (unsigned i = 0; i < count; ++i) {
    for (unsigned p = 0; p < TERMINAL_PANES && panes[i][p].data; ++p) {
      struct Terminal *tty = new_pane();
      if (!tty) goto failed;
      staged[i].panes[p] = tty;
      tty->font_step = panes[i][p].font;
      char path[PATH_MAX];
      unsigned length = panes[i][p].length;
      memcpy(path,panes[i][p].data,length);
      path[length] = 0;
      start_pane(tty,false,NULL,length ? path : NULL,NULL,-1,true,NULL);
      if (tty->master < 0) goto failed;
    }
    staged[i].serial = staged[i].panes[0]->serial;
  }
  int selected = tab_count+data[5];
  memcpy(tabs+tab_count,staged,count*sizeof staged[0]);
  tab_count += count;
  select_tab(selected);
  window_open(WIN_TERMINAL);
  return 0;
failed:
  for (unsigned i = 0; i < count; ++i)
    for (unsigned p = 0; p < TERMINAL_PANES; ++p) retire_pane(staged[i].panes[p]);
  return 4;
}

unsigned char terminal_reopen_last_tab(void) {
  if (!recently_closed_count) return 7;
  unsigned char status = terminal_layout_restore(recently_closed[0].data,recently_closed[0].size);
  if (status == 0) {
    free(recently_closed[0].data);
    memmove(recently_closed,recently_closed+1,--recently_closed_count*sizeof recently_closed[0]);
  } else if (terminal_current(false)) {
    input_notice(terminal_current(false),status == 5 ? T_files_tab_limit : T_terminal_layout_failed);
  }
  return status;
}

static void draw_terminal_tabs(int w) {
  struct TabStrip strip = terminal_tabs_layout(w);
  rect(0,0,w,TERMINAL_TAB_STRIP,NAV);
  rect(0,TERMINAL_TAB_STRIP-1,w,1,LINE);
  if (strip.first) { tab_icon(strip.back,IC_BACK); control_hint(strip.back,T_hint_previous_tab); }
  if (strip.first+strip.shown < tab_count) {
    tab_icon(strip.forward,IC_FORWARD);
    control_hint(strip.forward,T_hint_next_tab);
  }
  if (tab_count < TERMINAL_TABS) terminal_button(strip.add,IC_ADD,T_files_new_tab,true);
  if (w>=540) control_icon_action((struct ControlRect){w-39,4,32,30},IC_SETTINGS,T_terminal_bar_settings,false);
  struct ControlRect reopen = reopen_tab_button(terminal_tab_right(w));
  if (reopen.w) { tab_icon(reopen,IC_RESTORE); control_hint(reopen,T_files_reopen_tab); }
  for (int i = 0; i < strip.shown; ++i) {
    int index = strip.first+i;
    const struct TerminalTab *tab = &tabs[index];
    const struct Terminal *primary = tab->panes[0], *paired = tab->panes[1];
    struct ControlRect r = tab_rect(strip,i);
    if (index==active_tab) {
      control_row(r.x,r.y,r.w,r.h,false);
      rect(r.x+6,r.y,r.w-12,2,ACCENT);
    }
    int left = r.x+8, end = r.x+r.w-(tab_count > 1 ? 30 : 8);
    if (primary->unread || (paired && paired->unread)) {
      rounded(left,r.y+12,6,6,3,ACCENT);
      left += 12;
    }
    char title[TAB_TITLE_BYTES];
    if (*tab->title) strcpy(title,tab->title);
    else snprintf(title,sizeof title,"%s %u",tr(T_terminal),tab->serial);
    row_label(left,r.y,end-left,r.h,title,primary->ended && (!paired || paired->ended) ? DIM : INK,1,false);
    if (tab_count > 1) {
      linux_icon(IC_CLOSE,r.x+r.w-24,r.y+7,16,DIM,0);
      control_hint((struct ControlRect){r.x+r.w-28,r.y,28,r.h},T_hint_close_tab);
    }
  }
  struct PaneTools tools = pane_tools(w);
  if (tools.columns.w) {
    terminal_button(tools.columns,IC_SPLIT_COLUMNS,T_terminal_bar_columns,true);
    terminal_button(tools.rows,IC_SPLIT_ROWS,T_terminal_bar_rows,true);
  }
  if (tools.focus.w) {
    tab_icon(tools.focus,IC_PANE_FOCUS);
    tab_icon(tools.close,IC_CLOSE);
    tab_icon(tools.actions,IC_MORE);
    control_hint(tools.focus,T_hint_focus_pane);
    control_hint(tools.close,T_hint_close_pane);
    control_hint(tools.actions,T_terminal_pane_actions);
  }
}
static void resize_screen(struct TerminalScreen *s, int cols, int rows, int old_rows, bool alt) {
  int first_visible = s->anchor-s->scrollback;
  s->selecting = false;
  s->selection_end = s->selection_start;
  s->col = bound(s->col,0,cols-1);
  if (rows != old_rows) {
    s->margin_top = s->margin_end = 0;
    if (alt) s->line = bound(s->line,0,rows-1);
    else if (rows > old_rows) s->anchor = bound(s->anchor+old_rows-rows,s->first,s->anchor);
    else if (s->line >= s->anchor+rows) s->anchor = s->line-rows+1;
  }
  if (s->scrollback) s->scrollback = bound(s->anchor-first_visible,0,s->anchor-s->first);
}
static void resize_terminal(struct Terminal *tty, int cols, int rows) {
  if (cols == tty->cols && rows == tty->rows) return;
  resize_screen(&tty->screen,cols,rows,tty->rows,tty->primary != NULL);
  if (tty->primary) resize_screen(tty->primary,cols,rows,tty->rows,false);
  tty->cols = cols;
  tty->rows = rows;
  ++tty->revision;
  if (tty->master >= 0) {
    struct winsize size = {.ws_col=cols,.ws_row=rows};
    ioctl(tty->master,TIOCSWINSZ,&size);
  }
}
static uint32_t rgb(uint32_t color, uint32_t fallback) {
  return color ? color & 0xffffff : fallback;
}
static uint32_t cell_background(struct TerminalStyle style) {
  return style.flags&REVERSE ? rgb(style.fg,TERM_FG) : rgb(style.bg,TERM_BG);
}
static void draw_cell_backgrounds(const struct TerminalStyle *styles,int cols,int base,int y,
                                  const struct TerminalFont *font) {
  if (!styles) return;
  int left = 0;
  while (left < cols) {
    uint32_t color = cell_background(styles[left]);
    int right = left+1;
    while (right < cols && cell_background(styles[right]) == color) ++right;
    if (color != TERM_BG) rect(base+left*font->width,y,(right-left)*font->width,font->height,color);
    left = right;
  }
}
static bool terminal_symbol(unsigned cp,int x,int y,int width,int height,uint32_t color) {
  if (cp<0x1f000 || cp>0x1faff) return false;
  const unsigned char *glyph=terminal_symbols[cp-0x1f000];
  int size=bound(width-1,1,height-1);
  bool found=false;
  for (int row=0;row<size;row++) {
    int src=row*16/size;
    unsigned bits=(glyph[src*2]<<8)|glyph[src*2+1];
    for (int i=0;i<size;i++) if (bits & (0x8000u>>(i*16/size))) {
      rect(x+i,y+(height-size)/2+row,1,1,color);
      found=true;
    }
  }
  return found;
}
static void draw_cells(const uint32_t *cells, const struct TerminalStyle *styles, int cols,
                       int base, int y, int right,const struct TerminalFont *font) {
  if (!cells) return;
  for (int col = 0; col < cols; ++col) {
    uint32_t cp = cells[col];
    if (cp == WIDE_TRAIL || (cp <= 32 && !styles)) continue;
    struct TerminalStyle style = styles ? styles[col] : (struct TerminalStyle){0};
    if (style.flags&INVISIBLE) continue;
    int x = base+col*font->width;
    uint32_t fg = style.flags&REVERSE ? rgb(style.bg,TERM_BG) : rgb(style.fg,TERM_FG);
    if (style.flags&FAINT) fg = ((fg&0xfefefe)>>1)+((cell_background(style)&0xfefefe)>>1);
    int width = font->width*(1+(col+1 < cols && cells[col+1] == WIDE_TRAIL));
    int baseline=y+font->pixels*13/15;
    if (cp>32 && x+width<=right &&
        !linux_font_cell(x,baseline,cp,fg,font->pixels,width,style.flags&BOLD) &&
        !terminal_symbol(cp,x,y,width,font->height,fg)) {
      int size=font->pixels;
      int advance=rich_advance(cp,size);
      if (advance>width) size=size*width/advance;
      rich_glyph(x,baseline,cp,size,RT_CODE | (style.flags&BOLD ? RT_BOLD : 0),fg);
    }
    if (style.flags&UNDERLINE) rect(x,y+font->height-3,width,1,fg);
    if (style.flags&STRIKE) rect(x,y+font->height/2,width,1,fg);
  }
}

static uint32_t find_color(const struct TerminalFind *find, int row, int col) {
  int64_t index = (int64_t)row*COLS+col;
  if (find->active.number && index >= find->active.start && index < find->active.end) return FIND_ACTIVE_BG;
  unsigned slot = (unsigned)(index % (ROWS*COLS));
  return find->matches[slot/8] & (1u << (slot%8)) ? FIND_BG : 0;
}

static void draw_find_matches(const struct Terminal *tty,int row,int base,int pixel,const struct TerminalFont *font) {
  const struct TerminalFind *find = tty->find;
  if (!find || !find->open || !find->count) return;
  int wrap = tty->screen.wrapped[row%ROWS];
  int limit = wrap ? bound(wrap,0,tty->cols) : tty->cols;
  for (int col = 0; col < limit;) {
    uint32_t color = find_color(find,row,col);
    int end = col+1;
    while (end < limit && find_color(find,row,end) == color) ++end;
    if (color) rect(base+col*font->width,pixel,(end-col)*font->width,font->height,color);
    col = end;
  }
}

struct FindBar { struct ControlRect field, count, word, mode, older, newer, close; };
enum { TERMINAL_TOOL_Y = TERMINAL_TAB_STRIP+5 };
enum { TOOL_FIND = TERMINAL_TOOLS_END, TOOL_DUPLICATE, TOOL_FOLDER, TOOL_EXPORT };
// 繪製和點擊共用同一組座標。按鈕固定寬度，各語言說明由滑鼠提示顯示。
enum { BAR_SCALE, BAR_MINUS, BAR_PLUS, BAR_FONT, BAR_EXPORT, BAR_FOLDER, BAR_COPY, BAR_PASTE,
       BAR_FIND, BAR_KEYS, BAR_CLEAR, BAR_CLOSE, BAR_UP, BAR_DOWN, BAR_COUNT };
static const unsigned bar_titles[BAR_COUNT] = {
  T_terminal_font_size,T_terminal_font_smaller,T_terminal_font_larger,T_terminal_font_size,
  T_terminal_bar_export,T_terminal_bar_folder,T_terminal_bar_copy,T_clipboard_paste,
  T_files_search,T_terminal_bar_keyboard,T_terminal_clear_screen,T_hint_close_tab,T_hint_scroll_up,T_hint_scroll_down
};
struct TerminalBar { struct ControlRect box[BAR_COUNT]; };
static struct TerminalBar terminal_bar(int w) {
  struct TerminalBar bar={0};
  int space=w-16-4*(BAR_COUNT-1)-54-32*(BAR_COUNT-1);
  for (int i=0;i<BAR_COUNT;i++) bar.box[i]=(struct ControlRect){0,TERMINAL_TOOL_Y,i==BAR_SCALE?54:32,CONTROL_QUICK_HEIGHT};
  int x=8;
  for (int i=0;i<BAR_COUNT;i++) {
    if (i==BAR_EXPORT) x+=space/2;
    if (i==BAR_UP) x+=space-space/2;
    bar.box[i].x=x;
    x+=bar.box[i].w+4;
  }
  return bar;
}
static bool wide_bar(int w) { return w>=540; }
enum TerminalBarAction terminal_bar_tap(int x,int y,int w) {
  if (!wide_bar(w) || y<TERMINAL_TAB_STRIP || y>=TERMINAL_CONTENT_TOP ||
      terminal_find_editor() || terminal_rename_editor()) return BAR_IGNORE;
  struct TerminalBar bar=terminal_bar(w);
  for (int i=0;i<BAR_COUNT;i++) if (control_contains(bar.box[i],x,y)) {
    switch (i) {
    case BAR_SCALE: terminal_font_change(TERMINAL_FONT_NORMAL); break;
    case BAR_MINUS: terminal_font_change(TERMINAL_FONT_SMALLER); break;
    case BAR_PLUS: terminal_font_change(TERMINAL_FONT_LARGER); break;
    case BAR_COPY: return terminal_has_selection()?BAR_DO_COPY:BAR_HANDLED;
    case BAR_PASTE: return BAR_DO_PASTE;
    case BAR_CLEAR: if (terminal_clear_can(TERMINAL_CLEAR_SCREEN)) terminal_clear_output(TERMINAL_CLEAR_SCREEN); break;
    case BAR_CLOSE: if (tab_count) close_tab(active_tab); break;
    case BAR_KEYS: keyboard_toggle(); break;
    case BAR_UP: terminal_scroll(false,5); break;
    case BAR_DOWN: terminal_scroll(false,-5); break;
    case BAR_FOLDER: if (terminal_can_use_directory()) terminal_directory_action(false); break;
    case BAR_EXPORT: if (terminal_can_export(false)) terminal_export(false); break;
    case BAR_FIND: terminal_find_open(); break;
    default: return BAR_IGNORE;
    }
    return BAR_HANDLED;
  }
  return BAR_HANDLED;
}
static void draw_terminal_bar(struct Terminal *tty,int w) {
  struct TerminalBar bar=terminal_bar(w);
  char scale[12];
  snprintf(scale,sizeof scale,"%d%%",(terminal_font(tty)->pixels*100+RICH_BODY/2)/RICH_BODY);
  const char *labels[]={scale,"−","+","Aa"};
  for (int i=0;i<=BAR_FONT;i++) {
    struct ControlRect r=bar.box[i];
    control_face(r.x,r.y,r.w,r.h,false);
    row_label(r.x,r.y,r.w,r.h,labels[i],INK,1,true);
    control_hint(r,bar_titles[i]);
  }
  const enum Icon icons[]={IC_INSTALL,IC_FOLDER,IC_COPY,IC_PASTE,IC_SEARCH,IC_KEYBOARD,IC_DELETE,IC_CLOSE,IC_UP,IC_DOWN};
  for (int i=BAR_EXPORT;i<BAR_COUNT;i++) {
    bool enabled=i==BAR_EXPORT ? terminal_can_export(false) : i==BAR_FOLDER ? terminal_can_use_directory() :
      i==BAR_COPY ? terminal_has_selection() : i==BAR_CLEAR ? terminal_clear_can(TERMINAL_CLEAR_SCREEN) : true;
    terminal_button(bar.box[i],icons[i-BAR_EXPORT],bar_titles[i],enabled);
  }
}
static struct ControlRect terminal_tool_box(int w,int slot) {
  int pitch = bound((w-16)/8,28,CONTROL_QUICK_WIDTH+CONTROL_QUICK_GAP);
  struct ControlRect box = control_quick_button(w-8-pitch*(slot+1)+2,TERMINAL_TOOL_Y);
  if (box.w > pitch-4) box.w = pitch-4;
  return box;
}
enum TerminalTool terminal_tool_at(int x,int y,int w) {
  for (enum TerminalTool tool = 0; tool < TERMINAL_TOOLS_END; ++tool)
    if (control_contains(terminal_tool_box(w,tool),x,y)) return tool;
  return TERMINAL_TOOLS_END;
}
static struct FindBar find_bar(int w) {
  int y = TERMINAL_TOOL_Y+2, buttons = w-134, stats = buttons-128;
  return (struct FindBar){
    {8,y,stats-12,31}, {stats,y,80,31}, {buttons-44,y,42,31},
    {buttons,y,30,31}, {buttons+32,y,30,31}, {buttons+64,y,30,31}, {buttons+96,y,30,31}
  };
}
static struct ControlRect find_button(int w) { return terminal_tool_box(w,TOOL_FIND); }
static struct ControlRect directory_button(int w,bool duplicate) {
  return terminal_tool_box(w,duplicate ? TOOL_DUPLICATE : TOOL_FOLDER);
}
static struct ControlRect export_button(int w) {
  if (wide_bar(w)) return terminal_bar(w).box[BAR_EXPORT];
  return terminal_tool_box(w,terminal_can_use_directory() ? TOOL_EXPORT : TOOL_DUPLICATE);
}
static struct ControlRect font_button(int w) {
  if (wide_bar(w)) return terminal_bar(w).box[BAR_FONT];
  struct ControlRect save = export_button(w);
  return save.x >= 64 && !terminal_find_editor() ? (struct ControlRect){save.x-59,TERMINAL_TOOL_Y,54,CONTROL_QUICK_HEIGHT}
                                                  : (struct ControlRect){0};
}
bool terminal_font_hit(int x,int y,int w) {
  return terminal_current(false) && control_contains(font_button(w),x,y);
}
bool terminal_export_tap(int x, int y, int w) {
  if (terminal_find_editor() || !terminal_can_export(false) ||
      !control_contains(export_button(w),x,y)) return false;
  terminal_export(false);
  return true;
}

bool terminal_directory_tap(int x, int y, int w) {
  if (!terminal_can_use_directory() || terminal_find_editor()) return false;
  if (control_contains(directory_button(w,false),x,y)) terminal_directory_action(false);
  else if (control_contains(directory_button(w,true),x,y)) terminal_directory_action(true);
  else return false;
  return true;
}

bool terminal_find_field(int x, int y, int w) {
  struct Terminal *tty = terminal_current(false);
  if (!tty || !tty->find || !tty->find->open || !control_contains(find_bar(w).field,x,y)) return false;
  clear_selection(tty);
  input_caret_reset();
  return true;
}

bool terminal_find_tap(int x, int y, int w) {
  if (y < TERMINAL_TAB_STRIP || y >= TERMINAL_CONTENT_TOP) return false;
  struct Terminal *tty = terminal_current(false);
  if (!tty) return false;
  if (!tty->find || !tty->find->open) {
    if (!control_contains(find_button(w),x,y)) return false;
    terminal_find_open();
    return true;
  }
  struct FindBar bar = find_bar(w);
  if (control_contains(bar.close,x,y)) terminal_find_close();
  else if (control_contains(bar.word,x,y)) terminal_find_toggle_word();
  else if (control_contains(bar.mode,x,y)) {
    tty->find->case_sensitive = !tty->find->case_sensitive;
    terminal_find_move(0);
  } else if (control_contains(bar.older,x,y)) terminal_find_move(-1);
  else if (control_contains(bar.newer,x,y)) terminal_find_move(1);
  else terminal_find_field(x,y,w);
  return true;
}

static void draw_editor_line(struct ControlRect field,int inset,const char *text,unsigned title) {
  bool focused = window_focus() == WIN_TERMINAL;
  char pending[160] = "";
  char preview[DESKTOP_EDIT_BYTES+sizeof pending+2];
  if (focused) desktop_input_preview(pending,sizeof pending);
  if (*pending) {
    snprintf(preview,sizeof preview,"%s  %s",text,pending);
    text = preview;
  }
  input_draw_line(field.x+inset,field.y+7,field.x+field.w-5,text,tr(title),focused);
}

struct RenameBar { struct ControlRect field, apply, cancel; };
static struct RenameBar rename_bar(int w) {
  const int y = TERMINAL_TOOL_Y+2;
  return (struct RenameBar){{8,y,w-84,30},{w-70,y,30,30},{w-36,y,30,30}};
}
bool terminal_rename_field(int x,int y,int w) {
  return rename_tab.open && control_contains(rename_bar(w).field,x,y);
}
bool terminal_rename_tap(int x,int y,int w) {
  if (!rename_tab.open) return false;
  struct RenameBar bar = rename_bar(w);
  if (control_contains(bar.apply,x,y)) terminal_rename_accept();
  else if (control_contains(bar.cancel,x,y)) terminal_rename_cancel();
  return true;
}

static void draw_rename_bar(int w) {
  struct RenameBar bar = rename_bar(w);
  struct ControlRect field = bar.field;
  control_field(field.x,field.y,field.w,field.h,window_focus() == WIN_TERMINAL);
  draw_editor_line(field,8,rename_tab.draft,T_terminal_rename_tab);
  control_icon_action(bar.apply,IC_CHECK,T_done,true);
  control_icon_action(bar.cancel,IC_CLOSE,T_cancel_action,false);
  if (rename_tab.error) control_hint_label(8,TERMINAL_CONTENT_TOP+4,w-16,tr(rename_tab.error));
}

static void draw_find_bar(const struct TerminalFind *find, int w) {
  struct FindBar bar = find_bar(w);
  bool focused = window_focus() == WIN_TERMINAL;
  control_field(bar.field.x,bar.field.y,bar.field.w,bar.field.h,focused);
  linux_icon(IC_SEARCH,bar.field.x+6,bar.field.y+7,17,DIM,0);
  draw_editor_line(bar.field,27,find->query,T_terminal_find);
  char count[40];
  const char *caption = *find->query ? tr(T_terminal_find_empty) : "";
  if (find->count) {
    snprintf(count,sizeof count,"%u / %u",find->active.number,find->count);
    caption = count;
  }
  row_label(bar.count.x,bar.count.y,bar.count.w,bar.count.h,caption,INK,1,true);
  control_face(bar.word.x,bar.word.y,bar.word.w,bar.word.h,find->whole_word);
  row_label(bar.word.x,bar.word.y,bar.word.w,bar.word.h,"|ab|",find->whole_word ? ON_ACCENT : INK,1,true);
  control_hint(bar.word,T_hint_search_word);
  control_face(bar.mode.x,bar.mode.y,bar.mode.w,bar.mode.h,find->case_sensitive);
  row_label(bar.mode.x,bar.mode.y,bar.mode.w,bar.mode.h,"Aa",find->case_sensitive ? ON_ACCENT : INK,1,true);
  control_draw_icon(bar.older,IC_UP,false,find->count > 0);
  control_draw_icon(bar.newer,IC_DOWN,false,find->count > 0);
  control_icon_face(bar.close,IC_CLOSE,false);
  control_hint(bar.mode,T_hint_case_sensitive);
  control_hint(bar.older,T_hint_previous_match);
  control_hint(bar.newer,T_hint_next_match);
  control_hint(bar.close,T_hint_close_search);
}

static void draw_mark_ticks(const struct Terminal *tty,struct ControlRect track) {
  if (tty->primary || !tty->screen.cells || track.h < MARK_TICK_HEIGHT) return;
  int last = last_mark_row(tty);
  for (int row = tty->screen.first; row <= last; ++row) {
    unsigned mark = tty->screen.marks[row % ROWS];
    if (!mark) continue;
    bool active = tty->screen.marked_row == row+1;
    unsigned color = active ? MARK_FOCUS_COLOR : (mark & MARK_MANUAL) ? MARK_COLOR : PROMPT_COLOR;
    rect(track.x+2,mark_tick_y(tty,track,row),MARK_LANE_WIDTH-3,MARK_TICK_HEIGHT,color);
  }
}

static void draw_pane(struct Terminal *tty,struct ControlRect area,bool vault,bool focused,int top,int bottom) {
  if (!tty || !area.w || !area.h) return;
  const struct TerminalFont *font = terminal_font(tty);
  int base = area.x+12;
  if (!vault) refresh_find(tty,0);
  int64_t start, end;
  selection_bounds(tty, &start, &end);
  int ink_top=0, ink_bottom=0;
  if (bottom>top) terminal_row_ink(font,&ink_top,&ink_bottom);
  for (int y = 0; y < tty->rows; y++) {
    int row = tty->screen.anchor - tty->screen.scrollback + y;
    int pixel = area.y+7+y*font->height;
    if (bottom>top && (pixel+ink_bottom<=top || pixel+ink_top>=bottom)) continue;
    if (!vault && tty->screen.marked_row == row+1)
      rect(area.x+5,pixel+2,3,font->height-4,MARK_FOCUS_COLOR);
    const struct TerminalStyle *styles = tty->screen.styles ? tty->screen.styles[row % ROWS] : NULL;
    draw_cell_backgrounds(styles,tty->cols,base,pixel,font);
    if (!vault) draw_find_matches(tty,row,base,pixel,font);
    if (start < end) {
      int left, right;
      selected_row(tty, row, start, end, &left, &right);
      if (right > left) rect(base+left*font->width,pixel,(right-left)*font->width,font->height,0x315c80);
    }
    draw_cells(tty->screen.cells ? tty->screen.cells[row % ROWS] : NULL,styles,tty->cols,
               base,pixel,area.x+area.w-4,font);
  }
  bool finding = !vault && tty->find && tty->find->open;
  if (focused && !finding && !tty->cursor_hidden && !tty->screen.scrollback && !tty->ended)
    input_caret(base+bound(tty->screen.col,0,tty->cols-1)*font->width,
                area.y+7+font->height-4+(tty->screen.line-tty->screen.anchor)*font->height,
                font->width-1, 2, 0x8cdeb5, "");
  if (!vault) {
    struct ScrollBar bar = pane_history_bar(tty,area);
    draw_mark_ticks(tty,bar.track);
    scroll_bar_draw(bar,&tty->history_scroll);
  }
}

static void draw_terminal_body(int x,int y,int w,int h) {
  const struct TerminalTab *tab = &tabs[active_tab];
  struct PaneLayout layout = pane_layout(tab,w,h+TERMINAL_CONTENT_TOP);
  bool focused = window_focus() == WIN_TERMINAL;
  rect(x,y,w,h,TERM_BG);
  for (unsigned i=0;i<TERMINAL_PANES;++i) {
    layout.area[i].x += x;
    layout.area[i].y += y-TERMINAL_CONTENT_TOP;
    draw_pane(tab->panes[i],layout.area[i],false,focused && tab->focus == i,
              y+retained_body.top,y+retained_body.bottom);
  }
  if (layout.divider.w) {
    struct ControlRect edge = layout.divider, active = layout.area[tab->focus];
    edge.x += x;
    edge.y += y-TERMINAL_CONTENT_TOP;
    rect(edge.x,edge.y,edge.w,edge.h,tab->dragging ? ACCENT : CONTROL_BOUNDARY);
    if (tab->below) rect(edge.x+(edge.w-26)/2,edge.y+2,26,3,LINE);
    else rect(edge.x+2,edge.y+(edge.h-26)/2,3,26,LINE);
    if (focused) rect(active.x,active.y,active.w,2,ACCENT);
  }
}

bool terminal_agent_cursor(int *x,int *y,int *height) {
  if (!agent_pane || agent_pane->ended) return false;
  const struct TerminalFont *font=terminal_font(agent_pane);
  const struct TerminalScreen *s=&agent_pane->screen;
  *x=12+bound(s->col,0,agent_pane->cols-1)*font->width;
  *y=7+bound(s->line-s->anchor+s->scrollback,0,agent_pane->rows-1)*font->height;
  *height=font->height;
  return true;
}
bool terminal_agent_draw(const char *id,int w,int h,int top) {
  struct ControlRect area={0,top,w,h-top};
  if (area.h<32 || w<48 || !id || !*id) return false;
  rect(0,top,w,h-top,TERM_BG);
  if (!agent_pane) {
    agent_pane=new_pane();
    if (!agent_pane) return false;
    resize_pane(agent_pane,area,16);
    start_pane(agent_pane,false,id,NULL,NULL,-1,false,NULL);
  } else resize_pane(agent_pane,area,16);
  draw_pane(agent_pane,area,false,window_focus()==WIN_NONE,0,0);
  return !agent_pane->ended;
}
void terminal_draw(bool vault, int w, int h) {
  struct Terminal *tty = terminal_current(vault);
  if (vault) {
    rect(0,0,w,h,TERM_BG);
    struct ControlRect area = {0,0,w,h-TERMINAL_FOOT};
    resize_pane(tty,area,12);
    draw_pane(tty,area,true,window_focus() == WIN_VAULT,0,0);
  } else {
    for (int i = 0; i < tab_count; ++i) resize_tab(&tabs[i],w,h);
    draw_terminal_tabs(w);
    retained_body.height=0;
    if (!tty) {
      rect(0,TERMINAL_TAB_STRIP,w,h-TERMINAL_TAB_STRIP,TERM_BG);
      return;
    }
    draw_terminal_body(0,TERMINAL_CONTENT_TOP,w,h-TERMINAL_CONTENT_TOP);
    if (terminal_body_retained()) {
      retained_body.width=w;
      retained_body.height=h-TERMINAL_CONTENT_TOP;
      linux_retain_opaque_region(0,TERMINAL_CONTENT_TOP,w,h-TERMINAL_CONTENT_TOP,draw_terminal_body);
    }
    for (unsigned i=0;i<TERMINAL_PANES;++i)
      if (tabs[active_tab].panes[i]) tabs[active_tab].panes[i]->damage=(struct TerminalDamage){0};
  }
  bool finding = !vault && tty->find && tty->find->open;
  int tools_y = vault ? h-TERMINAL_FOOT : TERMINAL_TAB_STRIP;
  rect(0,tools_y,w,vault ? TERMINAL_FOOT : TERMINAL_CONTENT_TOP-TERMINAL_TAB_STRIP,NAV);
  if (!vault && rename_tab.open) { draw_rename_bar(w); return; }
  if (finding) { draw_find_bar(tty->find,w); return; }
  if (!vault && wide_bar(w)) {
    draw_terminal_bar(tty,w);
    unsigned notice=tty->export_notice ? tty->export_notice : tty->ended ? T_terminal_ended : tty->input_notice;
    if (notice) control_hint_label(8,TERMINAL_CONTENT_TOP+4,w-16,tr(notice));
    return;
  }
  struct ControlRect zoom = vault ? (struct ControlRect){0} : font_button(w);
  int notice_right = vault ? w-206 : zoom.w ? zoom.x-4 : export_button(w).x-4;
  bool loading_layout = !vault && !terminal_layout_available();
  if (loading_layout || (tty->starting && !tty->ended && tty->master >= 0))
    if (notice_right > 35) linux_activity(12,tools_y+8,ACCENT);
  if (loading_layout)
    label(34,tools_y+12,tr(T_terminal_layout_working),INK,1,notice_right);
  else if (!vault && tty->export_notice)
    label(12,tools_y+12,tr(tty->export_notice),INK,1,notice_right);
  else if (tty->ended)
    label(12,tools_y+12,tr(tty->editor_session ? T_files_edit_unavailable : T_terminal_ended),
          INK, 1, notice_right);
  else if (!vault && tty->input_notice)
    label(12,tools_y+12,tr(tty->input_notice),INK,1,notice_right);
  if (!vault) {
    if (zoom.w) {
      char percent[12];
      snprintf(percent,sizeof percent,"%d%%",(terminal_font(tty)->pixels*100+RICH_BODY/2)/RICH_BODY);
      control_row(zoom.x,zoom.y,zoom.w,zoom.h,false);
      row_label(zoom.x,zoom.y,zoom.w,zoom.h,percent,INK,1,true);
      control_hint(zoom,T_terminal_font_size);
    }
    if (terminal_can_use_directory()) {
      struct ControlRect folder = directory_button(w,false), duplicate = directory_button(w,true);
      control_icon_action(folder,IC_FOLDER,T_terminal_show_directory,false);
      control_draw_icon(duplicate,IC_COPY,false,terminal_can_open_tab());
      control_hint(duplicate,T_terminal_duplicate_directory);
    }
    struct ControlRect save = export_button(w);
    if (tty->export_notice == T_terminal_exporting) {
      control_face(save.x,save.y,save.w,save.h,false);
      linux_activity(save.x+5,save.y+5,ACCENT);
    } else control_draw_icon(save,IC_INSTALL,false,terminal_can_export(false));
    control_hint(save,T_terminal_export);
    control_icon_action(find_button(w),IC_SEARCH,T_terminal_find,false);
  }
  bool selection = terminal_has_selection();
  bool keyboard = keyboard_visible();
  int dy = vault ? h-TERMINAL_FOOT-TERMINAL_TAB_STRIP : 0;
  struct ControlRect keys = terminal_tool_box(w,TERMINAL_KEYBOARD),
                     cancel = terminal_tool_box(w,TERMINAL_COPY_OR_INTERRUPT),
                     up = terminal_tool_box(w,TERMINAL_SCROLL_UP),
                     down = terminal_tool_box(w,TERMINAL_SCROLL_DOWN);
  keys.y += dy; cancel.y += dy; up.y += dy; down.y += dy;
  control_icon_action(keys,IC_KEYBOARD,keyboard ? T_hint_hide_keyboard : T_show_keyboard,keyboard);
  control_icon_action(cancel,selection ? IC_COPY : IC_CLOSE,
                      selection ? T_clipboard_copy : T_hint_cancel_command,false);
  control_icon_action(up,IC_UP,T_hint_scroll_up,false);
  control_icon_action(down,IC_DOWN,T_hint_scroll_down,false);
}
