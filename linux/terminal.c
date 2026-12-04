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
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

enum { COLS = 116, ROWS = 256, CELL_W = 9, CELL_H = 19 };
struct Terminal {
  uint32_t (*cells)[COLS];
  int master, cols, rows, col, line, first, scrollback, anchor, save_col, save_line;
  pid_t child;
  bool starting, shifted, control, alt, ended;
  unsigned escape, par[8], param, unicode, left;
};

/* 金庫有獨立的 PTY，保持一般終端機的工作階段與輸入不受影響。 */
static struct Terminal terminals[] = {
  {.master = -1, .cols = 80, .rows = 20},
  {.master = -1, .cols = 80, .rows = 20}
};
static char queued_vault[2304];

static void blank(struct Terminal *tty, int row) {
  memset(tty->cells[row % ROWS], 0, sizeof tty->cells[0]);
}
static void newline(struct Terminal *tty) {
  if (++tty->line >= tty->anchor + tty->rows) {
    tty->anchor = tty->line - tty->rows + 1;
    if (tty->line >= tty->first + ROWS)
      tty->first = tty->line - ROWS + 1;
    blank(tty, tty->line);
  }
}
static void put_cell(struct Terminal *tty, unsigned c) {
  if (tty->col >= tty->cols) {
    tty->col = 0;
    newline(tty);
  }
  tty->cells[tty->line % ROWS][tty->col++] = c;
  if (c >= 0x2e80 && c <= 0xffef && tty->col < tty->cols)
    tty->cells[tty->line % ROWS][tty->col++] = 0;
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
    if (to > from)
      memset(&tty->cells[tty->line % ROWS][from], 0, (to - from) * sizeof(uint32_t));
    break;
  }
  case 'J':
    if (tty->par[0] == 2 || tty->par[0] == 3) {
      for (int i = 0; i < tty->rows; i++)
        blank(tty, tty->anchor + i);
      if (tty->par[0] == 3)
        tty->first = tty->anchor;
    } else if (tty->par[0] == 0) {
      memset(&tty->cells[tty->line % ROWS][tty->col], 0, (COLS - tty->col) * sizeof(uint32_t));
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
  tty->control = tty->alt = tty->shifted = false;
  if (vault) {
    queued_vault[0] = 0;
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
  if (queued_vault[0] && terminal_fd(true) < 0 && terminals[1].child <= 0) {
    terminal_open(true, queued_vault);
    queued_vault[0] = 0;
  }
}

void terminal_request(const char *request) {
  if (!request || !*request || strlen(request) >= sizeof queued_vault) return;
  if (terminal_fd(true) < 0 && terminals[1].child <= 0)
    terminal_open(true, request);
  else if (!queued_vault[0])
    memcpy(queued_vault, request, strlen(request) + 1);
}

void terminal_bytes(bool vault, const char *s) {
  struct Terminal *tty = &terminals[vault];
  if (tty->master >= 0) {
    ssize_t n = write(tty->master, s, strlen(s));
    (void)n;
  }
  tty->scrollback = 0;
}
void terminal_interrupt(bool vault) { terminal_bytes(vault, "\003"); }
void terminal_scroll(bool vault, int delta) {
  struct Terminal *tty = &terminals[vault];
  tty->scrollback += delta;
  if (tty->scrollback < 0)
    tty->scrollback = 0;
  if (tty->scrollback > tty->anchor - tty->first)
    tty->scrollback = tty->anchor - tty->first;
}
bool terminal_key(bool vault, unsigned key, bool down) {
  struct Terminal *tty = &terminals[vault];
  if (key == 42 || key == 54) {
    tty->shifted = down;
    return true;
  }
  if (key == 29 || key == 97) {
    tty->control = down;
    return true;
  }
  if (key == 56 || key == 100) {
    tty->alt = down;
    return true;
  }
  if (!down)
    return true;
  static const char lower[] = "\0\0331234567890-=\177\tqwertyuiop[]"
                              "\r\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
  static const char upper[] = "\0\033!@#$%^&*()_+\177\tQWERTYUIOP{}"
                              "\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
  if (key == KEY_PAGEUP || key == KEY_PAGEDOWN) {
    terminal_scroll(vault, key == KEY_PAGEUP ? tty->rows / 2 : -tty->rows / 2);
    return true;
  }
  if (key == 103 || key == 108 || key == 105 || key == 106) {
    terminal_bytes(vault, key == 103   ? "\033[A"
                   : key == 108 ? "\033[B"
                   : key == 106 ? "\033[C"
                                : "\033[D");
    return true;
  }
  if (key < sizeof lower - 1 && lower[key]) {
    char a[2] = {(tty->shifted ? upper : lower)[key], 0};
    if (tty->control && a[0] >= '@')
      a[0] &= 31;
    if (tty->alt)
      terminal_bytes(vault, "\033");
    terminal_bytes(vault, a);
  }
  return true;
}
void terminal_draw(bool vault, int w, int h) {
  struct Terminal *tty = &terminals[vault];
  int nc = (w - 24) / CELL_W, nr = (h - 52) / CELL_H;
  if (nc > COLS)
    nc = COLS;
  if (nr < 2)
    nr = 2;
  if (nc != tty->cols || nr != tty->rows) {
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
  for (int y = 0; y < tty->rows; y++)
    for (int x = 0; x < tty->cols; x++) {
      uint32_t cp = tty->cells ? tty->cells[(tty->anchor - tty->scrollback + y) % ROWS][x] : 0;
      if (cp <= 32)
        continue;
      char out[8] = {0};
      append_unicode(out, sizeof out, cp);
      label(12 + x * CELL_W, 7 + y * CELL_H, out, 0xe7f1ee, 1, w - 4);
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
