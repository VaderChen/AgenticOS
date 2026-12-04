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
#include <sys/wait.h>
#include <unistd.h>

enum { COLS = 116, ROWS = 256, CELL_W = 9, CELL_H = 19 };
#define WIDE_TRAIL UINT32_MAX
struct Terminal {
  uint32_t (*cells)[COLS];
  struct Terminal *closed_next;
  unsigned char wrapped[ROWS];
  int master, cols, rows, col, line, first, scrollback, anchor, save_col, save_line;
  pid_t child;
  uint64_t close_deadline;
  int64_t selection_start, selection_end;
  bool starting, ended, selecting, unread;
  unsigned serial, escape, par[8], param, unicode, left;
};

/* 金庫有獨立的 PTY，保持一般終端機的工作階段與輸入不受影響。 */
static struct Terminal vault_terminal = {.master=-1,.cols=80,.rows=20};
static struct Terminal *tabs[TERMINAL_TABS], *closed_tabs;
static int tab_count, active_tab, tab_start;
static unsigned next_serial;

static struct Terminal *terminal_current(bool vault) {
  return vault ? &vault_terminal : tab_count ? tabs[active_tab] : NULL;
}
static void select_tab(int index) {
  struct Terminal *old = terminal_current(false);
  if (old) old->selecting = false;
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
  tty->selecting = false;
  tty->selection_end = tty->selection_start;
}
static void selection_bounds(const struct Terminal *tty, int64_t *start, int64_t *end) {
  *start = tty->selection_start;
  *end = tty->selection_end;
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
static void blank(struct Terminal *tty, int row) {
  erase_selection(tty, row, 0, COLS);
  memset(tty->cells[row % ROWS], 0, sizeof tty->cells[0]);
  tty->wrapped[row % ROWS] = 0;
}
static void newline(struct Terminal *tty) {
  if (++tty->line >= tty->anchor + tty->rows) {
    int anchor = tty->line - tty->rows + 1;
    if (tty->scrollback) tty->scrollback += anchor - tty->anchor;
    tty->anchor = anchor;
    if (tty->line >= tty->first + ROWS) {
      erase_selection(tty, tty->first, 0, COLS);
      tty->first = tty->line - ROWS + 1;
      if (tty->scrollback > tty->anchor - tty->first)
        tty->scrollback = tty->anchor - tty->first;
    }
    blank(tty, tty->line);
  }
}
static void put_cell(struct Terminal *tty, unsigned c) {
  bool wide = c >= 0x2e80 && c <= 0xffef;
  if (tty->col >= tty->cols || (wide && tty->col + 1 == tty->cols)) {
    tty->wrapped[tty->line % ROWS] = (unsigned char)tty->col;
    tty->col = 0;
    newline(tty);
  }
  uint32_t *cells = tty->cells[tty->line % ROWS];
  int col = tty->col, end = col + (wide ? 2 : 1);
  int first = col > 0 && cells[col] == WIDE_TRAIL ? col - 1 : col;
  int last = end < COLS && cells[end] == WIDE_TRAIL ? end + 1 : end;
  erase_selection(tty, tty->line, first, last);
  if (first < col) cells[first] = 0;
  if (last > end) cells[end] = 0;
  cells[tty->col++] = c;
  if (wide) cells[tty->col++] = WIDE_TRAIL;
}
static void csi(struct Terminal *tty, unsigned c) {
  int n = tty->par[0] ? (int)tty->par[0] : 1;
  switch (c) {
  case 'A':
    tty->line -= n;
    if (tty->line < tty->anchor)
      tty->line = tty->anchor;
    break;
  case 'B':
    tty->line += n;
    if (tty->line >= tty->anchor + tty->rows)
      tty->line = tty->anchor + tty->rows - 1;
    break;
  case 'C':
    tty->col += n;
    if (tty->col >= tty->cols)
      tty->col = tty->cols - 1;
    break;
  case 'D':
    tty->col -= n;
    if (tty->col < 0)
      tty->col = 0;
    break;
  case 'G':
    tty->col = n > tty->cols ? tty->cols - 1 : n - 1;
    break;
  case 'f':
  case 'H':
    tty->line = tty->anchor + (n > tty->rows ? tty->rows : n) - 1;
    tty->col = tty->par[1] ? (int)tty->par[1] - 1 : 0;
    if (tty->col >= tty->cols)
      tty->col = tty->cols - 1;
    break;
  case 'K': {
    int from = tty->par[0] == 0 ? tty->col : 0, to = tty->par[0] == 1 ? tty->col + 1 : tty->cols;
    if (to > tty->cols)
      to = tty->cols;
    if (to > from) {
      erase_selection(tty, tty->line, from, to);
      memset(&tty->cells[tty->line % ROWS][from], 0, (to - from) * sizeof(uint32_t));
      tty->wrapped[tty->line % ROWS] = 0;
    }
    break;
  }
  case 'J':
    if (tty->par[0] == 2 || tty->par[0] == 3) {
      for (int i = 0; i < tty->rows; i++)
        blank(tty, tty->anchor + i);
      if (tty->par[0] == 3) {
        clear_selection(tty);
        tty->first = tty->anchor;
        tty->scrollback = 0;
      }
    } else if (tty->par[0] == 0) {
      erase_selection(tty, tty->line, tty->col, COLS);
      memset(&tty->cells[tty->line % ROWS][tty->col], 0, (COLS - tty->col) * sizeof(uint32_t));
      tty->wrapped[tty->line % ROWS] = 0;
      for (int i = tty->line + 1; i < tty->anchor + tty->rows; i++)
        blank(tty, i);
    }
    break;
  case 's':
    tty->save_line = tty->line;
    tty->save_col = tty->col;
    break;
  case 'u':
    tty->line = tty->save_line < tty->anchor ? tty->anchor : tty->save_line;
    tty->col = tty->save_col < tty->cols ? tty->save_col : tty->cols - 1;
    break;
  }
}
static void feed(struct Terminal *tty, unsigned c) {
  if (tty->escape == 3 || tty->escape == 4) {
    if (c == 7 || (tty->escape == 4 && c == '\\'))
      tty->escape = 0;
    else
      tty->escape = c == 27 ? 4 : 3;
    return;
  }
  if (tty->escape == 1) {
    tty->escape = c == '[' ? 2 : c == ']' ? 3 : 0;
    memset(tty->par, 0, sizeof tty->par);
    tty->param = 0;
    return;
  }
  if (tty->escape == 2) {
    if (c >= '0' && c <= '9') {
      if (tty->par[tty->param] < 1000)
        tty->par[tty->param] = tty->par[tty->param] * 10 + c - '0';
    } else if (c == ';') {
      if (tty->param < 7)
        tty->param++;
    } else if (c >= 0x40 && c <= 0x7e) {
      csi(tty, c);
      tty->escape = 0;
    }
    return;
  }
  if (c == 27) {
    tty->escape = 1;
    tty->left = 0;
    return;
  }
  if (c == '\r') {
    tty->col = 0;
    return;
  }
  if (c == '\n') {
    newline(tty);
    return;
  }
  if (c == '\b') {
    if (tty->col)
      tty->col--;
    return;
  }
  if (c == '\t') {
    tty->col = (tty->col + 8) & ~7;
    if (tty->col >= tty->cols)
      tty->col = tty->cols - 1;
    return;
  }
  if (c < 32 || c == 127)
    return;
  if (tty->left && (c & 0xc0) == 0x80) {
    tty->unicode = (tty->unicode << 6) | (c & 63);
    if (!--tty->left)
      put_cell(tty, tty->unicode);
    return;
  }
  tty->left = 0;
  if (c < 128)
    put_cell(tty, c);
  else if (c >= 0xc2 && c <= 0xf4) {
    tty->left = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
    tty->unicode = c & (0x7f >> (tty->left + 1));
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
void terminal_open(bool vault, const char *request) {
  struct Terminal *tty = terminal_current(vault);
  if (!tty) tty = append_tab();
  if (!tty || tty->master >= 0 || tty->child > 0)
    return;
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
  if (!tty->cells)
    tty->cells = calloc(ROWS, sizeof tty->cells[0]);
  if (!tty->cells) {
    close(tty->master);
    tty->master = -1;
    close(slave);
    return;
  }
  memset(tty->cells, 0, ROWS * sizeof tty->cells[0]);
  memset(tty->wrapped, 0, sizeof tty->wrapped);
  clear_selection(tty);
  tty->first = tty->anchor = tty->line = tty->col = tty->scrollback = 0;
  tty->left = tty->escape = tty->unicode = tty->param = 0;
  tty->save_col = tty->save_line = 0;
  memset(tty->par, 0, sizeof tty->par);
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
    if (prctl(PR_SET_PDEATHSIG, SIGHUP) || getppid() == 1 ||
        chdir(user->pw_dir))
      _exit(125);
    char home[512], logname[96];
    snprintf(home, sizeof home, "HOME=%s", user->pw_dir);
    snprintf(logname, sizeof logname, "USER=%s", user->pw_name);
    char *env[] = {home,
                   logname,
                   "PATH=/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin",
                   "TERM=vt100",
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
  free(tty->cells);
  if (tty->child <= 0) free(tty);
  else {
    tty->cells = NULL;
    tty->close_deadline = hal.millis()+1500;
    tty->closed_next = closed_tabs;
    closed_tabs = tty;
  }
}
static void close_tab(int index) {
  if (tab_count == 1) { window_close(WIN_TERMINAL); return; }
  tabs[active_tab]->selecting = false;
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
    free(vault_terminal.cells);
    vault_terminal.cells = NULL;
    return;
  }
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
      changed = true;
      break;
    }
    tty->starting = false;
    for (ssize_t j = 0; j < got; j++)
      feed(tty, (unsigned char)buf[j]);
    changed = true;
  }
  if (tty->child > 0) {
    pid_t result = waitpid(tty->child,NULL,WNOHANG);
    if (result == tty->child || (result < 0 && errno == ECHILD)) {
      tty->child = 0;
      tty->ended = true;
      changed = true;
    }
  }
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
  tty->scrollback = 0;
}
void terminal_bytes(bool vault, const char *s) { send_input(terminal_current(vault),s,strlen(s)); }
void terminal_interrupt(bool vault) { terminal_bytes(vault, "\003"); }
static void scroll_session(struct Terminal *tty, int delta) {
  if (!tty) return;
  int next = bound(tty->scrollback + delta, 0, tty->anchor - tty->first);
  if (next != tty->scrollback) {
    tty->scrollback = next;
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
  int row = tty->anchor - tty->scrollback + bound((y - 7) / CELL_H, 0, tty->rows - 1);
  int col = bound((x - 12 + CELL_W / 2) / CELL_W, 0, tty->cols);
  return (int64_t)row * COLS + col;
}
void terminal_select(int x, int y, int height) {
  struct Terminal *tty = terminal_current(false);
  if (!tty) return;
  clear_selection(tty);
  if (!tty->cells || y < 7 || y >= height - 39) return;
  tty->selection_start = tty->selection_end = selection_point(tty, x, y);
  tty->selecting = true;
}
bool terminal_select_motion(int x, int y, bool down) {
  struct Terminal *tty = terminal_current(false);
  if (!tty || !tty->selecting) return false;
  bool focused = window_focus() == WIN_TERMINAL;
  if (focused) tty->selection_end = selection_point(tty, x, y);
  tty->selecting = down && focused;
  return true;
}
bool terminal_has_selection(void) {
  const struct Terminal *tty = terminal_current(false);
  return tty && tty->selection_start != tty->selection_end;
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
static void selected_row(const struct Terminal *tty, int row, int64_t start, int64_t end,
                         int *left, int *right) {
  int64_t offset = (int64_t)row * COLS;
  *left = bound((int)(start - offset), 0, tty->cols);
  *right = bound((int)(end - offset), 0, tty->cols);
  const uint32_t *cells = tty->cells[row % ROWS];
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
    const uint32_t *cells = tty->cells[row % ROWS];
    int left, right;
    selected_row(tty, row, start, end, &left, &right);
    int wrap = tty->wrapped[row % ROWS];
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
static void resize_terminal(struct Terminal *tty, int cols, int rows) {
  if (cols == tty->cols && rows == tty->rows) return;
  clear_selection(tty);
  tty->cols = cols;
  tty->rows = rows;
  if (tty->col > cols) tty->col = cols;
  tty->anchor = tty->line >= rows ? tty->line-rows+1 : 0;
  if (tty->anchor < tty->first) tty->anchor = tty->first;
  scroll_session(tty,0);
  if (tty->master >= 0) {
    struct winsize size = {.ws_col=cols,.ws_row=rows};
    ioctl(tty->master,TIOCSWINSZ,&size);
  }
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
  rect(0,top,w,h-top,0x20262c);
  if (!tty) return;
  int64_t start, end;
  selection_bounds(tty, &start, &end);
  for (int y = 0; y < tty->rows; y++) {
    int row = tty->anchor - tty->scrollback + y;
    if (start < end) {
      int left, right;
      selected_row(tty, row, start, end, &left, &right);
      if (right > left) rect(12+left*CELL_W,top+7+y*CELL_H,(right-left)*CELL_W,CELL_H,0x315c80);
    }
    for (int x = 0; x < tty->cols; x++) {
      uint32_t cp = tty->cells ? tty->cells[row % ROWS][x] : 0;
      if (cp <= 32 || cp == WIDE_TRAIL)
        continue;
      char out[5];
      encode_cell(cp, out);
      label(12+x*CELL_W,top+7+y*CELL_H,out,0xe7f1ee,1,w-4);
    }
  }
  if (!tty->scrollback && !tty->ended && window_focus() == (vault ? WIN_VAULT : WIN_TERMINAL))
    input_caret(12 + tty->col * CELL_W, top+22+(tty->line-tty->anchor)*CELL_H,
                8, 2, 0x8cdeb5, "");
  rect(0, h - 39, w, 39, 0x323a43);
  if (tty->starting && !tty->ended && tty->master >= 0) linux_activity(12, h - 31, ON_DARK_ACCENT);
  if (tty->ended)
    label(12, h - 28, tr(T_terminal_ended), PAPER, 1, w - 206);
  linux_icon(IC_KEYBOARD, w - 187, h - 33, 25, PAPER, 0);
  label(w - 135, h - 28, "Ctrl+C", PAPER, 1, w - 68);
  linux_icon(IC_UP, w - 69, h - 32, 22, PAPER, 0);
  linux_icon(IC_DOWN, w - 36, h - 32, 22, PAPER, 0);
}
