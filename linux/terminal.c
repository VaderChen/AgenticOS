#define _GNU_SOURCE
#include "terminal.h"
#include "icons.h"
#include "strings.h"
#include "surface.h"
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
static uint32_t cells[ROWS][COLS];
static int master = -1, cols = 80, rows = 20, col, line, first, scrollback,
           anchor, save_col, save_line;
static pid_t child;
static bool starting;
static bool shifted, control, alt, ended;
static unsigned escape, par[8], param, unicode, left;
static void blank(int row) { memset(cells[row % ROWS], 0, sizeof cells[0]); }
static void newline(void) {
  if (++line >= anchor + rows) {
    anchor = line - rows + 1;
    if (line >= first + ROWS)
      first = line - ROWS + 1;
    blank(line);
  }
}
static void put_cell(unsigned c) {
  if (col >= cols) {
    col = 0;
    newline();
  }
  cells[line % ROWS][col++] = c;
  if (c >= 0x2e80 && c <= 0xffef && col < cols)
    cells[line % ROWS][col++] = 0;
}
static void csi(unsigned c) {
  int n = par[0] ? (int)par[0] : 1;
  switch (c) {
  case 'A':
    line -= n;
    if (line < anchor)
      line = anchor;
    break;
  case 'B':
    line += n;
    if (line >= anchor + rows)
      line = anchor + rows - 1;
    break;
  case 'C':
    col += n;
    if (col >= cols)
      col = cols - 1;
    break;
  case 'D':
    col -= n;
    if (col < 0)
      col = 0;
    break;
  case 'G':
    col = n > cols ? cols - 1 : n - 1;
    break;
  case 'f':
  case 'H':
    line = anchor + (n > rows ? rows : n) - 1;
    col = par[1] ? (int)par[1] - 1 : 0;
    if (col >= cols)
      col = cols - 1;
    break;
  case 'K': {
    int from = par[0] == 0 ? col : 0, to = par[0] == 1 ? col + 1 : cols;
    if (to > cols)
      to = cols;
    if (to > from)
      memset(&cells[line % ROWS][from], 0, (to - from) * sizeof(uint32_t));
    break;
  }
  case 'J':
    if (par[0] == 2 || par[0] == 3) {
      for (int i = 0; i < rows; i++)
        blank(anchor + i);
      if (par[0] == 3)
        first = anchor;
    } else if (par[0] == 0) {
      memset(&cells[line % ROWS][col], 0, (COLS - col) * sizeof(uint32_t));
      for (int i = line + 1; i < anchor + rows; i++)
        blank(i);
    }
    break;
  case 's':
    save_line = line;
    save_col = col;
    break;
  case 'u':
    line = save_line < anchor ? anchor : save_line;
    col = save_col < cols ? save_col : cols - 1;
    break;
  }
}
static void feed(unsigned c) {
  if (escape == 3 || escape == 4) {
    if (c == 7 || (escape == 4 && c == '\\'))
      escape = 0;
    else
      escape = c == 27 ? 4 : 3;
    return;
  }
  if (escape == 1) {
    escape = c == '[' ? 2 : c == ']' ? 3 : 0;
    memset(par, 0, sizeof par);
    param = 0;
    return;
  }
  if (escape == 2) {
    if (c >= '0' && c <= '9') {
      if (par[param] < 1000)
        par[param] = par[param] * 10 + c - '0';
    } else if (c == ';') {
      if (param < 7)
        param++;
    } else if (c >= 0x40 && c <= 0x7e) {
      csi(c);
      escape = 0;
    }
    return;
  }
  if (c == 27) {
    escape = 1;
    left = 0;
    return;
  }
  if (c == '\r') {
    col = 0;
    return;
  }
  if (c == '\n') {
    newline();
    return;
  }
  if (c == '\b') {
    if (col)
      col--;
    return;
  }
  if (c == '\t') {
    col = (col + 8) & ~7;
    if (col >= cols)
      col = cols - 1;
    return;
  }
  if (c < 32 || c == 127)
    return;
  if (left && (c & 0xc0) == 0x80) {
    unicode = (unicode << 6) | (c & 63);
    if (!--left)
      put_cell(unicode);
    return;
  }
  left = 0;
  if (c < 128)
    put_cell(c);
  else if (c >= 0xc2 && c <= 0xf4) {
    left = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
    unicode = c & (0x7f >> (left + 1));
  }
}
int terminal_fd(void) { return master; }
void terminal_open(void) {
  if (master >= 0 || child > 0)
    return;
  const struct passwd *user =
      geteuid() ? getpwuid(geteuid()) : getpwnam("agenticos");
  ended = true;
  if (!user || !user->pw_uid)
    return;
  int slave;
  struct winsize size = {.ws_col = cols, .ws_row = rows};
  if (openpty(&master, &slave, NULL, NULL, &size) < 0) {
    master = -1;
    return;
  }
  memset(cells, 0, sizeof cells);
  first = anchor = line = col = scrollback = 0;
  left = escape = 0;
  child = fork();
  if (!child) {
    close(master);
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
    execle("/bin/sh", "sh", "-i", (char *)NULL, env);
    _exit(126);
  }
  close(slave);
  if (child < 0) {
    close(master);
    master = -1;
    child = 0;
    return;
  }
  fcntl(master, F_SETFD, FD_CLOEXEC);
  fcntl(master, F_SETFL, O_NONBLOCK);
  ended = false;
  starting = true;
}
void terminal_close(void) {
  if (master >= 0) {
    close(master);
    master = -1;
  }
  if (child > 0) {
    kill(-child, SIGHUP);
    kill(child, SIGHUP);
  }
  control = alt = shifted = false;
}
void terminal_poll(void) {
  char buf[4096];
  int n = 0;
  for (int i = 0; master >= 0 && i < 8; i++) {
    ssize_t got = read(master, buf, sizeof buf);
    if (got < 0 && (errno == EAGAIN || errno == EINTR))
      break;
    if (got <= 0) {
      close(master);
      master = -1;
      ended = true;
      n++;
      break;
    }
    starting = false;
    for (ssize_t j = 0; j < got; j++)
      feed((unsigned char)buf[j]);
    n++;
  }
  if (child > 0 && waitpid(child, NULL, WNOHANG) == child) {
    child = 0;
    ended = true;
    n++;
  }
  if (n)
    desktop_invalidate();
}
void terminal_bytes(const char *s) {
  if (master >= 0) {
    ssize_t n = write(master, s, strlen(s));
    (void)n;
  }
  scrollback = 0;
}
void terminal_interrupt(void) { terminal_bytes("\003"); }
void terminal_scroll(int delta) {
  scrollback += delta;
  if (scrollback < 0)
    scrollback = 0;
  if (scrollback > anchor - first)
    scrollback = anchor - first;
}
bool terminal_key(unsigned key, bool down) {
  if (key == 42 || key == 54) {
    shifted = down;
    return true;
  }
  if (key == 29 || key == 97) {
    control = down;
    return true;
  }
  if (key == 56 || key == 100) {
    alt = down;
    return true;
  }
  if (!down)
    return true;
  static const char lower[] = "\0\0331234567890-=\177\tqwertyuiop[]"
                              "\r\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
  static const char upper[] = "\0\033!@#$%^&*()_+\177\tQWERTYUIOP{}"
                              "\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
  if (key == KEY_PAGEUP || key == KEY_PAGEDOWN) {
    terminal_scroll(key == KEY_PAGEUP ? rows / 2 : -rows / 2);
    return true;
  }
  if (key == 103 || key == 108 || key == 105 || key == 106) {
    terminal_bytes(key == 103   ? "\033[A"
                   : key == 108 ? "\033[B"
                   : key == 106 ? "\033[C"
                                : "\033[D");
    return true;
  }
  if (key < sizeof lower - 1 && lower[key]) {
    char a[2] = {(shifted ? upper : lower)[key], 0};
    if (control && a[0] >= '@')
      a[0] &= 31;
    if (alt)
      terminal_bytes("\033");
    terminal_bytes(a);
  }
  return true;
}
void terminal_draw(int w, int h) {
  int nc = (w - 24) / CELL_W, nr = (h - 52) / CELL_H;
  if (nc > COLS)
    nc = COLS;
  if (nr < 2)
    nr = 2;
  if (nc != cols || nr != rows) {
    cols = nc;
    rows = nr;
    if (col > cols)
      col = cols;
    anchor = line >= rows ? line - rows + 1 : 0;
    if (anchor < first)
      anchor = first;
    terminal_scroll(0);
    if (master >= 0) {
      struct winsize size = {.ws_col = cols, .ws_row = rows};
      ioctl(master, TIOCSWINSZ, &size);
    }
  }
  rect(0, 0, w, h, 0x20262c);
  for (int y = 0; y < rows; y++)
    for (int x = 0; x < cols; x++) {
      uint32_t cp = cells[(anchor - scrollback + y) % ROWS][x];
      if (cp <= 32)
        continue;
      char out[8] = {0};
      append_unicode(out, sizeof out, cp);
      label(12 + x * CELL_W, 7 + y * CELL_H, out, 0xe7f1ee, 1, w - 4);
    }
  if (!scrollback && !ended)
    rect(12 + col * CELL_W, 22 + (line - anchor) * CELL_H, 8, 2, 0x8cdeb5);
  rect(0, h - 39, w, 39, 0x323a43);
  if (starting && !ended && master >= 0) linux_activity(12, h - 31, ON_DARK_ACCENT);
  if (ended)
    label(12, h - 28, tr(T_terminal_ended), PAPER, 1, w - 206);
  linux_icon(IC_KEYBOARD, w - 187, h - 33, 25, PAPER, 0);
  label(w - 135, h - 28, "Ctrl+C", PAPER, 1, w - 68);
  linux_icon(IC_UP, w - 69, h - 32, 22, PAPER, 0);
  linux_icon(IC_DOWN, w - 36, h - 32, 22, PAPER, 0);
}
