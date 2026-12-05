#define _GNU_SOURCE
#include "terminal.h"
#include "collection.h"
#include "icons.h"
#include "input-text.h"
#include "strings.h"
#include "surface.h"
#include "tab-strip.h"
#include "windows.h"
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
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
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wctype.h>

enum { COLS = 116, ROWS = 256, CELL_W = 9, CELL_H = 19 };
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
  bool open, case_sensitive, scanned_case;
};
struct TerminalStyle { uint32_t fg, bg; unsigned flags; };
struct TerminalScreen {
  uint32_t (*cells)[COLS];
  struct TerminalStyle (*styles)[COLS];
  unsigned char wrapped[ROWS];
  int col, line, first, scrollback, anchor, save_col, save_line, margin_top, margin_end;
  int64_t selection_start, selection_end;
  struct TerminalStyle pen, saved_pen;
  bool selecting;
};
struct Terminal {
  struct TerminalScreen screen, *primary;
  struct TerminalFind *find;
  struct Terminal *closed_next;
  int master, cols, rows;
  pid_t child;
  uint64_t close_deadline;
  uint64_t revision, editor_session;
  bool starting, ended, unread, cursor_hidden, application_cursor, application_keypad, no_wrap;
  bool graphic[2], private_csi, invalid_csi, editor_finished;
  enum Escape escape;
  unsigned serial, par[24], param, unicode, left, charset;
};

/* 金庫有獨立的 PTY，保持一般終端機的工作階段與輸入不受影響。 */
static struct Terminal vault_terminal = {.master=-1,.cols=80,.rows=20};
static struct Terminal *tabs[TERMINAL_TABS], *closed_tabs;
static int tab_count, active_tab, tab_start;
static unsigned next_serial;
static uint64_t next_editor_session;

static struct Terminal *terminal_current(bool vault) {
  return vault ? &vault_terminal : tab_count ? tabs[active_tab] : NULL;
}
static void select_tab(int index) {
  struct Terminal *old = terminal_current(false);
  if (old) old->screen.selecting = false;
  if (old && old != tabs[index] && ((old->find && old->find->open) ||
      (tabs[index]->find && tabs[index]->find->open))) desktop_discard_input();
  active_tab = index;
  tabs[index]->unread = false;
  input_caret_reset();
  desktop_invalidate();
}
static struct Terminal *append_tab(void) {
  if (tab_count == TERMINAL_TABS) return NULL;
  struct Terminal *tab = calloc(1,sizeof *tab);
  if (!tab) return NULL;
  struct Terminal *old = terminal_current(false);
  tab->master = -1;
  tab->cols = old ? old->cols : 80;
  tab->rows = old ? old->rows : 20;
  tab->serial = ++next_serial;
  tab->ended = true;
  tabs[tab_count++] = tab;
  select_tab(tab_count-1);
  return tab;
}

static int bound(int value, int min, int max) {
  return value < min ? min : value > max ? max : value;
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
  uint32_t *cells = s->cells[row % ROWS];
  erase_selection(tty,row,from,to);
  memset(cells+from,0,(size_t)(to-from)*sizeof *cells);
  struct TerminalStyle fill = {.bg=s->pen.bg};
  struct TerminalStyle *styles = style_row(s,row,fill);
  if (styles)
    for (int x = from; x < to; ++x) styles[x] = fill;
  s->wrapped[row % ROWS] = 0;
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
  bool wide = c >= 0x2e80 && c <= 0xffef;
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
  free(tty->screen.cells);
  free(tty->screen.styles);
  tty->screen = *tty->primary;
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
}
static void release_screen(struct Terminal *tty) {
  normal_screen(tty);
  free(tty->screen.cells);
  free(tty->screen.styles);
  tty->screen = (struct TerminalScreen){0};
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
    clear_selection(tty);
    s->first = s->anchor;
    s->scrollback = 0;
    break;
  }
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
  case ']': case 'P': case 'X': case '^': case '_': tty->escape = STRING; break;
  case '(': tty->escape = G0; break;
  case ')': tty->escape = G1; break;
  case '=': tty->application_keypad = true; break;
  case '>': tty->application_keypad = false; break;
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
static void feed(struct Terminal *tty, unsigned c) {
  if (c == 24 || c == 26) { tty->escape = TEXT; tty->left = 0; return; }
  if (tty->escape == STRING || tty->escape == STRING_ESC) {
    /* OSC 等控制字串保留在 PTY 內，不能改變系統剪貼簿。 */
    tty->escape = c == 7 || (tty->escape == STRING_ESC && c == '\\') ? TEXT : c == 27 ? STRING_ESC : STRING;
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
size_t terminal_waiters(struct pollfd *waiters) {
  size_t count = 0;
  for (int i = 0; i < tab_count; ++i)
    if (tabs[i]->master >= 0) waiters[count++] = (struct pollfd){tabs[i]->master,POLLIN,0};
  if (vault_terminal.master >= 0) waiters[count++] = (struct pollfd){vault_terminal.master,POLLIN,0};
  return count;
}
bool terminal_reap_pending(void) {
  if (closed_tabs || (vault_terminal.master < 0 && vault_terminal.child > 0)) return true;
  for (int i = 0; i < tab_count; ++i)
    if (tabs[i]->master < 0 && tabs[i]->child > 0) return true;
  return false;
}
static void start_terminal(bool vault, const char *request, const char *directory, const char *file) {
  struct Terminal *tty = terminal_current(vault);
  if (!tty) tty = append_tab();
  if (!tty || tty->master >= 0 || tty->child > 0)
    return;
  tty->editor_session = 0;
  tty->editor_finished = false;
  const struct passwd *user =
      geteuid() ? getpwuid(geteuid()) : getpwnam("agenticos");
  tty->ended = true;
  if (!user || !user->pw_uid)
    return;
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
  tty->escape = TEXT;
  tty->left = tty->charset = 0;
  tty->graphic[0] = tty->graphic[1] = false;
  tty->cursor_hidden = tty->application_cursor = tty->application_keypad = tty->no_wrap = false;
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
    if (chdir(directory ? directory : user->pw_dir)) {
      if (directory) dprintf(STDERR_FILENO,"%s\n",tr(T_files_terminal_directory_error));
      _exit(125);
    }
    char home[512], logname[96];
    snprintf(home, sizeof home, "HOME=%s", user->pw_dir);
    snprintf(logname, sizeof logname, "USER=%s", user->pw_name);
    char *env[] = {home,
                   logname,
                   "PATH=/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin",
                   "TERM=xterm-256color",
                   "COLORTERM=truecolor",
                   "LANG=C.UTF-8",
                   "PS1=$ ",
                   NULL};
    if (vault) {
      const char *bin = "/opt/agenticos/agenticos";
      if (request)
        execle(bin, bin, "--vault", request, (char *)NULL, env);
      else
        execle(bin, bin, "--vault", (char *)NULL, env);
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
void terminal_open(bool vault, const char *request) {
  start_terminal(vault,request,NULL,NULL);
}
bool terminal_can_open_tab(void) { return tab_count < TERMINAL_TABS; }
void terminal_open_directory(const char *directory) {
  if (!directory || directory[0] != '/' || !append_tab()) return;
  start_terminal(false,NULL,directory,NULL);
  window_open(WIN_TERMINAL);
}
uint64_t terminal_open_editor(const char *file) {
  if (!file || file[0] != '/') return 0;
  struct Terminal *tab = append_tab();
  if (!tab) return 0;
  start_terminal(false,NULL,NULL,file);
  tab->editor_session = ++next_editor_session;
  window_open(WIN_TERMINAL);
  return tab->editor_session;
}
bool terminal_editor_running(uint64_t session) {
  if (!session) return false;
  for (int i = 0; i < tab_count; ++i)
    if (tabs[i]->editor_session == session) return tabs[i]->child > 0;
  for (const struct Terminal *tab = closed_tabs; tab; tab = tab->closed_next)
    if (tab->editor_session == session) return tab->child > 0;
  return false;
}
static void hangup(struct Terminal *tty) {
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
static void retire_tab(struct Terminal *tty) {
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
static void close_tab(int index) {
  if (tab_count == 1) { window_close(WIN_TERMINAL); return; }
  if (index == active_tab && terminal_find_editor()) desktop_discard_input();
  tabs[active_tab]->screen.selecting = false;
  retire_tab(tabs[index]);
  memmove(tabs+index,tabs+index+1,(size_t)(tab_count-index-1)*sizeof tabs[0]);
  tabs[--tab_count] = NULL;
  int next = active_tab-(index < active_tab);
  select_tab(next < tab_count ? next : tab_count-1);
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
  if (terminal_find_editor()) desktop_discard_input();
  for (int i = 0; i < tab_count; ++i) {
    retire_tab(tabs[i]);
    tabs[i] = NULL;
  }
  tab_count = active_tab = tab_start = 0;
  next_serial = 0;
}
static bool poll_terminal(struct Terminal *tty, int burst) {
  char buf[4096];
  bool changed = false;
  for (int i = 0; tty->master >= 0 && i < burst; i++) {
    ssize_t got = read(tty->master, buf, sizeof buf);
    if (got < 0 && (errno == EAGAIN || errno == EINTR))
      break;
    if (got <= 0) {
      close(tty->master);
      tty->master = -1;
      tty->ended = true;
      normal_screen(tty);
      changed = true;
      break;
    }
    tty->starting = false;
    for (ssize_t j = 0; j < got; j++)
      feed(tty, (unsigned char)buf[j]);
    changed = true;
  }
  if (tty->child > 0) {
    int status;
    pid_t result = waitpid(tty->child,&status,WNOHANG);
    if (result == tty->child || (result < 0 && errno == ECHILD)) {
      tty->editor_finished = tty->editor_session && result > 0 && WIFEXITED(status) && !WEXITSTATUS(status);
      tty->child = 0;
      tty->ended = true;
      changed = true;
    }
  }
  if (changed) ++tty->revision;
  return changed;
}
void terminal_poll(void) {
  struct Terminal **next = &closed_tabs;
  while (*next) {
    struct Terminal *tty = *next;
    pid_t result = waitpid(tty->child,NULL,WNOHANG);
    if (result > 0 || (result < 0 && errno == ECHILD)) {
      *next = tty->closed_next;
      free(tty);
      continue;
    }
    if (tty->close_deadline && hal.millis() >= tty->close_deadline) {
      kill(tty->child,SIGKILL);
      tty->close_deadline = 0;
    }
    next = &tty->closed_next;
  }
  bool visible = window_content_visible(WIN_TERMINAL), redraw = false;
  for (int i = 0; i < tab_count; ++i) {
    struct Terminal *tty = tabs[i];
    bool active = i == active_tab;
    if (!poll_terminal(tty,active ? 8 : 2)) continue;
    if (tty->editor_finished) {
      const struct Window *files_window = window_get(WIN_FILES);
      bool return_to_files = active && window_focus() == WIN_TERMINAL && files_window->open &&
                             !files_window->minimized && !windows_switcher_active();
      close_tab(i--);
      if (return_to_files) window_open(WIN_FILES);
      continue;
    }
    if (visible && (active || !tty->unread)) redraw = true;
    if (!active) tty->unread = true;
  }
  if (poll_terminal(&vault_terminal,8) && window_content_visible(WIN_VAULT)) redraw = true;
  if (redraw) desktop_invalidate();
}

static void send_input(struct Terminal *tty, const char *s, size_t bytes) {
  if (!tty) return;
  if (tty->master >= 0) {
    ssize_t n = write(tty->master, s, bytes);
    (void)n;
  }
  tty->screen.scrollback = 0;
}
void terminal_bytes(bool vault, const char *s) { send_input(terminal_current(vault),s,strlen(s)); }
void terminal_interrupt(bool vault) { terminal_bytes(vault, "\003"); }
static void scroll_session(struct Terminal *tty, int delta) {
  if (!tty) return;
  int next = bound(tty->screen.scrollback + delta, 0, tty->screen.anchor - tty->screen.first);
  if (next != tty->screen.scrollback) {
    tty->screen.scrollback = next;
    desktop_invalidate();
  }
}
void terminal_scroll(bool vault, int delta) { scroll_session(terminal_current(vault),delta); }
void terminal_key(unsigned key, bool shift, bool control, bool alt) {
  struct Terminal *tty = terminal_current(false);
  if (!tty) return;
  static const char lower[] = "\0\0331234567890-=\177\tqwertyuiop[]"
                              "\r\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
  static const char upper[] = "\0\033!@#$%^&*()_+\177\tQWERTYUIOP{}"
                              "\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
  if (shift && (key == KEY_PAGEUP || key == KEY_PAGEDOWN)) {
    terminal_scroll(false, key == KEY_PAGEUP ? tty->rows : -tty->rows);
    return;
  }
  if (shift && key == KEY_TAB) { terminal_bytes(false,"\033[Z"); return; }
  if (tty->application_keypad && key == KEY_KP_ENTER) { terminal_bytes(false,"\033OM"); return; }
  static const char *const cursor_keys[] = {
    [KEY_UP-KEY_HOME]="\033OA", [KEY_DOWN-KEY_HOME]="\033OB", [KEY_RIGHT-KEY_HOME]="\033OC",
    [KEY_LEFT-KEY_HOME]="\033OD", [KEY_HOME-KEY_HOME]="\033OH", [KEY_END-KEY_HOME]="\033OF"
  };
  if (tty->application_cursor && key >= KEY_HOME &&
      key-KEY_HOME < sizeof cursor_keys/sizeof *cursor_keys && cursor_keys[key-KEY_HOME]) {
    terminal_bytes(false,cursor_keys[key-KEY_HOME]);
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
    terminal_bytes(false, sequences[key]);
    return;
  }
  if (key < sizeof lower - 1 && lower[key]) {
    char c = (shift ? upper : lower)[key];
    if (control) {
      if ((c >= '@' && c <= '_') || (c >= 'a' && c <= 'z')) c &= 31;
      else if (c == ' ' || c == '2') c = 0;
      else if (c == '?') c = 127;
    }
    char bytes[] = {'\033', c};
    send_input(tty, bytes + !alt, alt ? 2 : 1);
  }
}
static int64_t selection_point(const struct Terminal *tty, int x, int y) {
  int row = tty->screen.anchor - tty->screen.scrollback + bound((y - 7) / CELL_H, 0, tty->rows - 1);
  int col = bound((x - 12 + CELL_W / 2) / CELL_W, 0, tty->cols);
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

static uint32_t fold_find(uint32_t cp, bool sensitive) {
  if (sensitive) return cp;
  if (cp < 128) return cp >= 'A' && cp <= 'Z' ? cp + ('a'-'A') : cp;
  static bool initialized;
  static locale_t unicode;
  if (!initialized) {
    unicode = newlocale(LC_CTYPE_MASK,"C.UTF-8",NULL);
    initialized = true;
  }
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
        record_hit(find,order,positions[(seen-count)%count],until);
        matched = prefix[matched-1];
      }
    }
    if (!wrap || wrap > tty->cols) matched = 0;
  }
}

static void reveal_hit(struct Terminal *tty) {
  struct FindHit match = tty->find->active;
  if (!match.number) return;
  int first = (int)(match.start/COLS), last = (int)((match.end-1)/COLS);
  int top = tty->screen.anchor-tty->screen.scrollback;
  if (first >= top && last < top+tty->rows) return;
  int margin = bound(tty->rows-(last-first+1),0,tty->rows)/2;
  tty->screen.scrollback = bound(tty->screen.anchor-(first-margin),0,tty->screen.anchor-tty->screen.first);
}

static void refresh_find(struct Terminal *tty, int direction) {
  struct TerminalFind *find = tty->find;
  if (!find || !find->open) return;
  bool new_query = find->scanned_case != find->case_sensitive || strcmp(find->query,find->scanned);
  if (!direction && !new_query && find->revision == tty->revision) return;
  memcpy(find->scanned,find->query,sizeof find->scanned);
  find->scanned_case = find->case_sensitive;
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
  if (direction || new_query || !old_match || !order.current.number) reveal_hit(tty);
}

void terminal_find_open(void) {
  struct Terminal *tty = terminal_current(false);
  if (!tty) return;
  if (!tty->find) tty->find = calloc(1,sizeof *tty->find);
  if (!tty->find) return;
  if (!tty->find->open) {
    tty->find->open = true;
    clear_selection(tty);
    desktop_discard_input();
  }
  refresh_find(tty,0);
  reveal_hit(tty);
  input_caret_reset();
  desktop_invalidate();
}

char *terminal_find_editor(void) {
  struct Terminal *tty = terminal_current(false);
  return tty && tty->find && tty->find->open ? tty->find->query : NULL;
}

void terminal_find_close(void) {
  struct Terminal *tty = terminal_current(false);
  if (!tty || !tty->find || !tty->find->open) return;
  tty->find->open = false;
  desktop_discard_input();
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
bool terminal_copy_selection(char *text, size_t capacity) {
  const struct Terminal *tty = terminal_current(false);
  if (!capacity || !terminal_has_selection()) return false;
  int64_t start, end;
  selection_bounds(tty, &start, &end);
  int last = (int)((end - 1) / COLS);
  size_t used = 0;
  for (int row = (int)(start / COLS); row <= last; ++row) {
    const uint32_t *cells = tty->screen.cells[row % ROWS];
    int left, right;
    selected_row(tty, row, start, end, &left, &right);
    int wrap = tty->screen.wrapped[row % ROWS];
    if (wrap && right > wrap) right = wrap;
    while (right > left && !cells[right - 1]) --right;
    for (int col = left; col < right; ++col) {
      if (cells[col] == WIDE_TRAIL) continue;
      char glyph[5];
      size_t size = encode_cell(cells[col] ? cells[col] : ' ', glyph);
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
  return used != 0;
}
bool terminal_tab_key(unsigned key, bool open_close, bool switch_tab) {
  if (open_close && key == KEY_T) { open_tab(); return true; }
  if (open_close && key == KEY_W) {
    if (tab_count) close_tab(active_tab);
    return true;
  }
  if (switch_tab && (key == KEY_PAGEUP || key == KEY_PAGEDOWN)) {
    if (tab_count > 1) {
      int step = key == KEY_PAGEUP ? tab_count-1 : 1;
      select_tab((active_tab+step)%tab_count);
    }
    return true;
  }
  return false;
}

static struct TabStrip terminal_tabs_layout(int w) {
  return tab_strip_layout(w,12,tab_count,active_tab,&tab_start);
}
bool terminal_tab_tap(int x, int y, int w) {
  if (y < 0 || y >= TERMINAL_TAB_STRIP) return false;
  struct TabStrip strip = terminal_tabs_layout(w);
  if (control_contains(strip.add,x,y)) open_tab();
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
static void draw_terminal_tabs(int w) {
  struct TabStrip strip = terminal_tabs_layout(w);
  rect(0,0,w,TERMINAL_TAB_STRIP,NAV);
  rect(0,TERMINAL_TAB_STRIP-1,w,1,LINE);
  if (strip.first) tab_icon(strip.back,IC_BACK);
  if (strip.first+strip.shown < tab_count) tab_icon(strip.forward,IC_FORWARD);
  if (tab_count < TERMINAL_TABS) tab_icon(strip.add,IC_ADD);
  for (int i = 0; i < strip.shown; ++i) {
    int index = strip.first+i;
    const struct Terminal *tab = tabs[index];
    struct ControlRect r = tab_rect(strip,i);
    control_row(r.x,r.y,r.w,r.h,index==active_tab);
    int left = r.x+8, end = r.x+r.w-(tab_count > 1 ? 30 : 8);
    if (tab->unread) {
      rounded(left,r.y+12,6,6,3,ACCENT);
      left += 12;
    }
    char title[96];
    snprintf(title,sizeof title,"%s %u",tr(T_terminal),tab->serial);
    row_label(left,r.y,end-left,r.h,title,tab->ended ? DIM : INK,1,false);
    if (tab_count > 1) linux_icon(IC_CLOSE,r.x+r.w-24,r.y+7,16,DIM,0);
  }
}
static void resize_screen(struct TerminalScreen *s, int cols, int rows, int old_rows, bool alt) {
  s->selecting = false;
  s->selection_end = s->selection_start;
  s->col = bound(s->col,0,cols-1);
  if (rows != old_rows) {
    s->margin_top = s->margin_end = 0;
    if (alt) s->line = bound(s->line,0,rows-1);
    else if (rows > old_rows) s->anchor = bound(s->anchor+old_rows-rows,s->first,s->anchor);
    else if (s->line >= s->anchor+rows) s->anchor = s->line-rows+1;
  }
  s->scrollback = bound(s->scrollback,0,s->anchor-s->first);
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
static void draw_cell_backgrounds(const struct TerminalStyle *styles, int cols, int y) {
  if (!styles) return;
  int left = 0;
  while (left < cols) {
    uint32_t color = cell_background(styles[left]);
    int right = left+1;
    while (right < cols && cell_background(styles[right]) == color) ++right;
    if (color != TERM_BG) rect(12+left*CELL_W,y,(right-left)*CELL_W,CELL_H,color);
    left = right;
  }
}
static void draw_cells(const uint32_t *cells, const struct TerminalStyle *styles, int cols, int y, int right) {
  if (!cells) return;
  for (int col = 0; col < cols; ++col) {
    uint32_t cp = cells[col];
    if (cp == WIDE_TRAIL || (cp <= 32 && !styles)) continue;
    struct TerminalStyle style = styles ? styles[col] : (struct TerminalStyle){0};
    if (style.flags&INVISIBLE) continue;
    int x = 12+col*CELL_W;
    uint32_t fg = style.flags&REVERSE ? rgb(style.bg,TERM_BG) : rgb(style.fg,TERM_FG);
    if (style.flags&FAINT) fg = ((fg&0xfefefe)>>1)+((cell_background(style)&0xfefefe)>>1);
    if (cp > 32) {
      char out[5];
      encode_cell(cp,out);
      label(x,y,out,fg,1,right);
      if (style.flags&BOLD) label(x+1,y,out,fg,1,right);
    }
    int width = CELL_W*(1+(col+1 < cols && cells[col+1] == WIDE_TRAIL));
    if (style.flags&UNDERLINE) rect(x,y+16,width,1,fg);
    if (style.flags&STRIKE) rect(x,y+9,width,1,fg);
  }
}

static uint32_t find_color(const struct TerminalFind *find, int row, int col) {
  int64_t index = (int64_t)row*COLS+col;
  if (find->active.number && index >= find->active.start && index < find->active.end) return FIND_ACTIVE_BG;
  unsigned slot = (unsigned)(index % (ROWS*COLS));
  return find->matches[slot/8] & (1u << (slot%8)) ? FIND_BG : 0;
}

static void draw_find_matches(const struct Terminal *tty, int row, int pixel) {
  const struct TerminalFind *find = tty->find;
  if (!find || !find->open || !find->count) return;
  int wrap = tty->screen.wrapped[row%ROWS];
  int limit = wrap ? bound(wrap,0,tty->cols) : tty->cols;
  for (int col = 0; col < limit;) {
    uint32_t color = find_color(find,row,col);
    int end = col+1;
    while (end < limit && find_color(find,row,end) == color) ++end;
    if (color) rect(12+col*CELL_W,pixel,(end-col)*CELL_W,CELL_H,color);
    col = end;
  }
}

struct FindBar { struct ControlRect field, count, mode, older, newer, close; };
static struct FindBar find_bar(int w, int h) {
  int y = h-35, buttons = w-134, stats = buttons-84;
  return (struct FindBar){
    {8,y,stats-12,31}, {stats,y,80,31},
    {buttons,y,30,31}, {buttons+32,y,30,31}, {buttons+64,y,30,31}, {buttons+96,y,30,31}
  };
}
static struct ControlRect find_button(int w, int h) { return (struct ControlRect){w-235,h-35,30,31}; }

bool terminal_find_field(int x, int y, int w, int h) {
  struct Terminal *tty = terminal_current(false);
  if (!tty || !tty->find || !tty->find->open || !control_contains(find_bar(w,h).field,x,y)) return false;
  clear_selection(tty);
  input_caret_reset();
  return true;
}

bool terminal_find_tap(int x, int y, int w, int h) {
  if (y < h-39) return false;
  struct Terminal *tty = terminal_current(false);
  if (!tty) return false;
  if (!tty->find || !tty->find->open) {
    if (!control_contains(find_button(w,h),x,y)) return false;
    terminal_find_open();
    return true;
  }
  struct FindBar bar = find_bar(w,h);
  if (control_contains(bar.close,x,y)) terminal_find_close();
  else if (control_contains(bar.mode,x,y)) {
    tty->find->case_sensitive = !tty->find->case_sensitive;
    terminal_find_move(0);
  } else if (control_contains(bar.older,x,y)) terminal_find_move(-1);
  else if (control_contains(bar.newer,x,y)) terminal_find_move(1);
  else terminal_find_field(x,y,w,h);
  return true;
}

static void draw_find_icon(struct ControlRect button, enum Icon icon, bool enabled) {
  control_face(button.x,button.y,button.w,button.h,false);
  linux_icon(icon,button.x+6,button.y+6,18,enabled ? ACCENT : DIM,0);
}

static void draw_find_bar(const struct TerminalFind *find, int w, int h) {
  struct FindBar bar = find_bar(w,h);
  bool focused = window_focus() == WIN_TERMINAL;
  control_field(bar.field.x,bar.field.y,bar.field.w,bar.field.h,focused);
  linux_icon(IC_SEARCH,bar.field.x+6,bar.field.y+7,17,DIM,0);
  char pending[160] = "";
  char preview[DESKTOP_EDIT_BYTES+sizeof pending+2];
  const char *value = find->query;
  if (focused) desktop_input_preview(pending,sizeof pending);
  if (*pending) {
    snprintf(preview,sizeof preview,"%s  %s",find->query,pending);
    value = preview;
  }
  input_draw_line(bar.field.x+27,bar.field.y+7,bar.field.x+bar.field.w-5,
                  value,tr(T_terminal_find),focused);
  char count[40];
  const char *caption = *find->query ? tr(T_terminal_find_empty) : "";
  if (find->count) {
    snprintf(count,sizeof count,"%u / %u",find->active.number,find->count);
    caption = count;
  }
  row_label(bar.count.x,bar.count.y,bar.count.w,bar.count.h,caption,PAPER,1,true);
  control_face(bar.mode.x,bar.mode.y,bar.mode.w,bar.mode.h,find->case_sensitive);
  row_label(bar.mode.x,bar.mode.y,bar.mode.w,bar.mode.h,"Aa",find->case_sensitive ? PAPER : INK,1,true);
  draw_find_icon(bar.older,IC_UP,find->count > 0);
  draw_find_icon(bar.newer,IC_DOWN,find->count > 0);
  draw_find_icon(bar.close,IC_CLOSE,true);
}

void terminal_draw(bool vault, int w, int h) {
  struct Terminal *tty = terminal_current(vault);
  int top = vault ? 0 : TERMINAL_TAB_STRIP;
  int cols = bound((w-24)/CELL_W,2,COLS), rows = bound((h-top-52)/CELL_H,2,ROWS);
  if (vault) resize_terminal(tty,cols,rows);
  else {
    for (int i = 0; i < tab_count; ++i) resize_terminal(tabs[i],cols,rows);
    draw_terminal_tabs(w);
  }
  rect(0,top,w,h-top,TERM_BG);
  if (!tty) return;
  if (!vault) refresh_find(tty,0);
  int64_t start, end;
  selection_bounds(tty, &start, &end);
  for (int y = 0; y < tty->rows; y++) {
    int row = tty->screen.anchor - tty->screen.scrollback + y;
    int pixel = top+7+y*CELL_H;
    const struct TerminalStyle *styles = tty->screen.styles ? tty->screen.styles[row % ROWS] : NULL;
    draw_cell_backgrounds(styles,tty->cols,pixel);
    if (!vault) draw_find_matches(tty,row,pixel);
    if (start < end) {
      int left, right;
      selected_row(tty, row, start, end, &left, &right);
      if (right > left) rect(12+left*CELL_W,pixel,(right-left)*CELL_W,CELL_H,0x315c80);
    }
    draw_cells(tty->screen.cells ? tty->screen.cells[row % ROWS] : NULL,styles,tty->cols,pixel,w-4);
  }
  bool finding = !vault && tty->find && tty->find->open;
  if (!finding && !tty->cursor_hidden && !tty->screen.scrollback && !tty->ended &&
      window_focus() == (vault ? WIN_VAULT : WIN_TERMINAL))
    input_caret(12+bound(tty->screen.col,0,cols-1)*CELL_W,top+22+(tty->screen.line-tty->screen.anchor)*CELL_H,
                8, 2, 0x8cdeb5, "");
  rect(0, h - 39, w, 39, 0x323a43);
  if (finding) { draw_find_bar(tty->find,w,h); return; }
  if (tty->starting && !tty->ended && tty->master >= 0) linux_activity(12, h - 31, ON_DARK_ACCENT);
  if (tty->ended)
    label(12, h - 28, tr(tty->editor_session ? T_files_edit_unavailable : T_terminal_ended),
          PAPER, 1, w - (vault ? 206 : 240));
  if (!vault) {
    struct ControlRect button = find_button(w,h);
    linux_icon(IC_SEARCH,button.x+5,button.y+5,22,PAPER,0);
  }
  linux_icon(IC_KEYBOARD, w - 187, h - 33, 25, PAPER, 0);
  label(w - 135, h - 28, "Ctrl+C", PAPER, 1, w - 68);
  linux_icon(IC_UP, w - 69, h - 32, 22, PAPER, 0);
  linux_icon(IC_DOWN, w - 36, h - 32, 22, PAPER, 0);
}
