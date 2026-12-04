#define _GNU_SOURCE
#include "terminal.h"
#include "icons.h"
#include "input-text.h"
#include "strings.h"
#include "surface.h"
#include "windows.h"
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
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
  unsigned char wrapped[ROWS];
  int master, cols, rows, col, line, first, scrollback, anchor, save_col, save_line;
  pid_t child;
  int64_t selection_start, selection_end;
  bool starting, ended, selecting;
  unsigned escape, par[8], param, unicode, left;
};

/* 金庫有獨立的 PTY，保持一般終端機的工作階段與輸入不受影響。 */
static struct Terminal terminals[] = {
  {.master = -1, .cols = 80, .rows = 20},
  {.master = -1, .cols = 80, .rows = 20}
};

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
int terminal_fd(bool vault) { return terminals[vault].master; }
void terminal_open(bool vault, const char *request) {
  struct Terminal *tty = &terminals[vault];
  if (tty->master >= 0 || tty->child > 0)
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
  fcntl(tty->master, F_SETFD, FD_CLOEXEC);
  fcntl(tty->master, F_SETFL, O_NONBLOCK);
  tty->ended = false;
  tty->starting = true;
}
void terminal_close(bool vault) {
  struct Terminal *tty = &terminals[vault];
  if (tty->master >= 0) {
    close(tty->master);
    tty->master = -1;
  }
  if (tty->child > 0) {
    kill(-tty->child, SIGHUP);
    kill(tty->child, SIGHUP);
  }
  clear_selection(tty);
  if (vault) {
    free(tty->cells);
    tty->cells = NULL;
  }
}
static void poll_terminal(struct Terminal *tty) {
  char buf[4096];
  int n = 0;
  for (int i = 0; tty->master >= 0 && i < 8; i++) {
    ssize_t got = read(tty->master, buf, sizeof buf);
    if (got < 0 && (errno == EAGAIN || errno == EINTR))
      break;
    if (got <= 0) {
      close(tty->master);
      tty->master = -1;
      tty->ended = true;
      n++;
      break;
    }
    tty->starting = false;
    for (ssize_t j = 0; j < got; j++)
      feed(tty, (unsigned char)buf[j]);
    n++;
  }
  if (tty->child > 0 && waitpid(tty->child, NULL, WNOHANG) == tty->child) {
    tty->child = 0;
    tty->ended = true;
    n++;
  }
  if (n)
    desktop_invalidate();
}
void terminal_poll(void) {
  poll_terminal(&terminals[0]);
  poll_terminal(&terminals[1]);
}

static void send_input(struct Terminal *tty, const char *s, size_t bytes) {
  if (tty->master >= 0) {
    ssize_t n = write(tty->master, s, bytes);
    (void)n;
  }
  tty->scrollback = 0;
}
void terminal_bytes(bool vault, const char *s) { send_input(&terminals[vault], s, strlen(s)); }
void terminal_interrupt(bool vault) { terminal_bytes(vault, "\003"); }
void terminal_scroll(bool vault, int delta) {
  struct Terminal *tty = &terminals[vault];
  int next = bound(tty->scrollback + delta, 0, tty->anchor - tty->first);
  if (next != tty->scrollback) {
    tty->scrollback = next;
    desktop_invalidate();
  }
}
void terminal_key(unsigned key, bool shift, bool control, bool alt) {
  struct Terminal *tty = &terminals[false];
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
  struct Terminal *tty = &terminals[false];
  clear_selection(tty);
  if (!tty->cells || y < 7 || y >= height - 39) return;
  tty->selection_start = tty->selection_end = selection_point(tty, x, y);
  tty->selecting = true;
}
bool terminal_select_motion(int x, int y, bool down) {
  struct Terminal *tty = &terminals[false];
  if (!tty->selecting) return false;
  bool focused = window_focus() == WIN_TERMINAL;
  if (focused) tty->selection_end = selection_point(tty, x, y);
  tty->selecting = down && focused;
  return true;
}
bool terminal_has_selection(void) {
  const struct Terminal *tty = &terminals[false];
  return tty->selection_start != tty->selection_end;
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
  const struct Terminal *tty = &terminals[false];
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
void terminal_draw(bool vault, int w, int h) {
  struct Terminal *tty = &terminals[vault];
  int nc = bound((w - 24) / CELL_W, 2, COLS), nr = bound((h - 52) / CELL_H, 2, ROWS);
  if (nc != tty->cols || nr != tty->rows) {
    clear_selection(tty);
    tty->cols = nc;
    tty->rows = nr;
    if (tty->col > tty->cols)
      tty->col = tty->cols;
    tty->anchor = tty->line >= tty->rows ? tty->line - tty->rows + 1 : 0;
    if (tty->anchor < tty->first)
      tty->anchor = tty->first;
    terminal_scroll(vault, 0);
    if (tty->master >= 0) {
      struct winsize size = {.ws_col = tty->cols, .ws_row = tty->rows};
      ioctl(tty->master, TIOCSWINSZ, &size);
    }
  }
  rect(0, 0, w, h, 0x20262c);
  int64_t start, end;
  selection_bounds(tty, &start, &end);
  for (int y = 0; y < tty->rows; y++) {
    int row = tty->anchor - tty->scrollback + y;
    if (start < end) {
      int left, right;
      selected_row(tty, row, start, end, &left, &right);
      if (right > left) rect(12 + left * CELL_W, 7 + y * CELL_H, (right - left) * CELL_W, CELL_H, 0x315c80);
    }
    for (int x = 0; x < tty->cols; x++) {
      uint32_t cp = tty->cells ? tty->cells[row % ROWS][x] : 0;
      if (cp <= 32 || cp == WIDE_TRAIL)
        continue;
      char out[5];
      encode_cell(cp, out);
      label(12 + x * CELL_W, 7 + y * CELL_H, out, 0xe7f1ee, 1, w - 4);
    }
  }
  if (!tty->scrollback && !tty->ended && window_focus() == (vault ? WIN_VAULT : WIN_TERMINAL))
    input_caret(12 + tty->col * CELL_W, 22 + (tty->line - tty->anchor) * CELL_H,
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
