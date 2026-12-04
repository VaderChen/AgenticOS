/* 在隔離的 Alpine 容器使用正式桌面和獨立的 agenticos 帳號。 */
#undef NDEBUG
#include "../linux/terminal.c"
#include "../linux/clipboard.h"
#include "../linux/font.h"
#include <assert.h>
#include <poll.h>

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t screen[WIDTH * HEIGHT], resolved[WIDTH * HEIGHT];
void occlusion_begin(uint32_t *, int, int);
void occlusion_finish(uint32_t *);

static void feed_text(struct Terminal *tty, const char *text) {
  for (const unsigned char *p = (const unsigned char *)text; *p; ++p) feed(tty, *p);
}

static void wait_io(void) {
  struct pollfd events[TERMINAL_POLL_FDS];
  poll(events,terminal_waiters(events),20);
  terminal_poll();
}

static void wait_cell(struct Terminal *tty, int row, int col, unsigned expected) {
  uint64_t until = hal.millis() + 4000;
  while (tty->screen.cells[row % ROWS][col] != expected && hal.millis() < until) wait_io();
  if (tty->screen.cells[row % ROWS][col] != expected) {
    fprintf(stderr, "第 %d 行第 %d 欄應為 U+%04x，實際為 U+%04x，PTY %d，程序 %d\n",
            row, col, expected, tty->screen.cells[row % ROWS][col], tty->master, tty->child);
    for (int y = 0; y <= tty->screen.line && y < 10; ++y) {
      for (int x = 0; x < tty->cols; ++x) {
        uint32_t cp = tty->screen.cells[y % ROWS][x];
        if (cp && cp != WIDE_TRAIL) {
          char glyph[5];
          encode_cell(cp, glyph);
          fputs(glyph, stderr);
        }
      }
      fputc('\n', stderr);
    }
  }
  assert(tty->screen.cells[row % ROWS][col] == expected);
}

static void wait_file(const char *path, const char *text) {
  uint64_t until = hal.millis() + 4000;
  while (hal.millis() < until) {
    if (!access(path, R_OK)) {
      FILE *file = fopen(path, "r");
      assert(file);
      char contents[128];
      bool found = fgets(contents, sizeof contents, file) && !strcmp(contents, text);
      fclose(file);
      if (found) return;
    }
    wait_io();
  }
  assert(!"終端機命令未產生預期的檔案");
}

static void paint(enum WinId id, int w, int h) {
  assert(id == WIN_TERMINAL);
  terminal_draw(false, w, h);
}

static void render(const char *output) {
  occlusion_begin(screen, WIDTH, HEIGHT);
  windows_draw(paint);
  occlusion_finish(resolved);
  if (!output) return;
  FILE *file = fopen(output, "wb");
  assert(file);
  fprintf(file, "P6\n%d %d\n255\n", WIDTH, HEIGHT);
  for (size_t i = 0; i < WIDTH * HEIGHT; ++i) {
    fputc((resolved[i] >> 16) & 255, file);
    fputc((resolved[i] >> 8) & 255, file);
    fputc(resolved[i] & 255, file);
  }
  assert(!fclose(file));
}

static void key(unsigned code) {
  assert(linux_surface_key(code, true));
  assert(linux_surface_key(code, false));
}

static void control(unsigned code, bool shift) {
  linux_surface_key(KEY_LEFT_CTRL, true);
  if (shift) linux_surface_key(KEY_RIGHT_SHIFT, true);
  key(code);
  if (shift) linux_surface_key(KEY_RIGHT_SHIFT, false);
  linux_surface_key(KEY_LEFT_CTRL, false);
}

static void check_raw_keys(struct Terminal *tty) {
  int slave;
  assert(openpty(&tty->master, &slave, NULL, NULL, NULL) == 0);
  struct termios settings;
  assert(tcgetattr(slave, &settings) == 0);
  cfmakeraw(&settings);
  assert(tcsetattr(slave, TCSANOW, &settings) == 0);
  clipboard_copy("不應寫入 PTY");
  control(KEY_PASTE, false);
  control(KEY_SPACE, false);
  feed_text(tty,"\033[?1h");
  key(KEY_UP);
  feed_text(tty,"\033[?1l");
  key(KEY_UP);
  const char expected[] = "\026\0\033OA\033[A";
  char wire[sizeof expected-1];
  struct pollfd event = {slave, POLLIN, 0};
  for (size_t i = 0; i < sizeof wire; ++i) {
    assert(poll(&event, 1, 1000) == 1);
    assert(read(slave, &wire[i], 1) == 1);
  }
  assert(!memcmp(wire,expected,sizeof wire));
  assert(close(slave) == 0 && close(tty->master) == 0);
  tty->master = -1;
  clipboard_clear();
}

static void check_history(struct Terminal *tty) {
  tty->cols = 4;
  tty->rows = 3;
  assert((tty->screen.cells = calloc(ROWS, sizeof tty->screen.cells[0])));
  feed_text(tty, "abc中D\r\n尾");
  terminal_select(12 + 2 * CELL_W, 7 + 2 * CELL_H, 150);
  assert(terminal_select_motion(12, 7, false));
  char text[128];
  assert(terminal_copy_selection(text, sizeof text) && !strcmp(text, "abc中D\n尾"));
  assert(terminal_copy_selection(text, 5) && !strcmp(text, "abc"));
  feed_text(tty, "\033[H!");
  assert(!terminal_has_selection());
  for (int row = 0; row < 10; ++row) feed_text(tty, "\r\nkeep");
  terminal_scroll(false, 3);
  int top = tty->screen.anchor - tty->screen.scrollback;
  terminal_select(12, 8, 150);
  assert(terminal_select_motion(12 + 4 * CELL_W, 8, false));
  feed_text(tty, "\r\nnew");
  assert(top == tty->screen.anchor - tty->screen.scrollback);
  assert(terminal_copy_selection(text, sizeof text) && !strcmp(text, "keep"));
  for (int row = 0; row < ROWS; ++row) feed_text(tty, "\r\nnew");
  assert(!terminal_has_selection());
}

static void check_control_stream(struct Terminal *tty) {
  release_screen(tty);
  tty->cols = 12;
  tty->rows = 6;
  assert((tty->screen.cells = calloc(ROWS,sizeof tty->screen.cells[0])));
  feed_text(tty,"shell\033[2;1H");
  assert(!tty->screen.styles);
  feed_text(tty,"\033[1;4;38;5;196;48;2;8;40;72mA\033[7mB\033[0mC");
  struct TerminalStyle *styles = tty->screen.styles[1];
  assert(styles[0].fg == (RGB_SET|0xff0000) && styles[0].bg == (RGB_SET|0x082848));
  assert(styles[0].flags == (BOLD|UNDERLINE) && cell_background(styles[1]) == 0xff0000);
  assert(!styles[2].fg && !styles[2].bg && !styles[2].flags);
  feed_text(tty,"\033[3;1H\033[44m中\033[3;2H\033[X\033[0m");
  assert(!tty->screen.cells[2][0] && !tty->screen.cells[2][1]);
  assert(tty->screen.styles[2][0].bg == palette(4) && tty->screen.styles[2][1].bg == palette(4));
  feed_text(tty,"\033[4;1Habcde\033[4;2H\033[2P\033[@!");
  assert(tty->screen.cells[3][0]=='a' && tty->screen.cells[3][1]=='!' && tty->screen.cells[3][2]=='d');
  feed_text(tty,"\033[5;1H12345678中YZ\033[5;1H\033[3P\033[6;1H123456789abc\033[D!\033[4;3H");
  assert(tty->screen.cells[4][8]=='Z' && !tty->screen.cells[4][9]);
  assert(tty->screen.cells[5][10]=='!' && tty->screen.cells[5][11]=='c');
  clipboard_copy("保留剪貼簿");
  feed_text(tty,"\033]52;c;YQ==\033\\\033PqIgnored\033\\\033[>2J");
  char pasted[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(pasted) && !strcmp(pasted,"保留剪貼簿") && tty->screen.cells[0][0]=='s');
  clipboard_clear();
  terminal_select(12,8,160);
  assert(terminal_select_motion(12+5*CELL_W,8,false));
  feed_text(tty,"\033[?1049h\033[?25lA\r\nB\r\nC\r\nD\r\nE\033[2;4r\033[4;1H\n");
  assert(tty->primary && tty->cursor_hidden && !terminal_has_selection());
  assert(tty->screen.cells[0][0]=='A' && tty->screen.cells[1][0]=='C' && tty->screen.cells[2][0]=='D');
  assert(!tty->screen.cells[3][0] && tty->screen.cells[4][0]=='E');
  feed_text(tty,"\033[2;1H\033M\033(0lqk\033(BZ");
  assert(tty->screen.cells[1][0]==0x250c && tty->screen.cells[1][1]==0x2500 && tty->screen.cells[1][3]=='Z');
  assert(tty->screen.cells[2][0]=='C' && tty->screen.cells[4][0]=='E');
  feed_text(tty,"\033[?25h\033[?1049l");
  assert(!tty->primary && !tty->cursor_hidden && tty->screen.line==3 && tty->screen.col==2);
  assert(terminal_copy_selection(pasted,sizeof pasted) && !strcmp(pasted,"shell"));
  assert(tty->screen.styles[1][0].fg == (RGB_SET|0xff0000));
  feed_text(tty,"\033[?1049h\033[6;12H!");
  resize_terminal(tty,10,5);
  assert(tty->screen.line == 4 && tty->screen.col == 9 && tty->screen.anchor == 0);
  feed_text(tty,"\033[?1049l");
  assert(tty->screen.cells[0][0]=='s' && tty->screen.line==3);
  render(NULL);
  const struct Window *window = window_get(WIN_TERMINAL);
  int x = window->x+2+12+CELL_W+4;
  int y = LINUX_STATUS_HEIGHT+window->y+36+TERMINAL_TAB_STRIP+7+CELL_H+18;
  assert(resolved[y*WIDTH+x] == 0xff0000);
  release_screen(tty);
}

static void wait_fullscreen(const struct Terminal *tty, bool active) {
  uint64_t until = hal.millis()+5000;
  while ((tty->primary != NULL) != active && hal.millis() < until) wait_io();
  assert((tty->primary != NULL) == active);
}

static void check_vim(struct Terminal *tty) {
  terminal_bytes(false,"tput colors > terminal-colors\r");
  wait_file("/home/agenticos/terminal-colors","256\n");
  terminal_bytes(false,"printf '%s\\n' 'AgenticOS 終端機' 'B 方向鍵測試' > terminal-demo; "
                       "printf '\\033[2J\\033[H%s\\n' 'SHELL-HISTORY'; "
                       "vim -Nu NONE -i NONE -n --noplugin -c 'set laststatus=2 termguicolors background=dark' "
                       "-c 'hi StatusLine gui=NONE guifg=#ffffff guibg=#0958aa' "
                       "-c 'hi NonText gui=NONE guifg=#809ac6' terminal-demo\r");
  wait_fullscreen(tty,true);
  wait_cell(tty,0,0,'A');
  wait_cell(tty,1,0,'B');
  assert(tty->primary->cells[0][0]=='S');
  key(KEY_DOWN);
  uint64_t until = hal.millis()+5000;
  while (tty->screen.line != 1 && hal.millis() < until) wait_io();
  assert(tty->screen.line == 1);
  render(getenv("AOS_TERMINAL_VIM_SCREENSHOT"));
  terminal_bytes(false,":q!\r");
  wait_fullscreen(tty,false);
  wait_cell(tty,0,0,'S');
  puts("Vim 全螢幕、方向鍵、256 色能力與 Shell 畫面還原均通過。");
}

static void check_tabs(struct Terminal *first) {
  const struct Window *window = window_get(WIN_TERMINAL);
  int x = window->x+2, y = window->y+36;
  struct TabStrip strip = terminal_tabs_layout(window->w-4);
  terminal_bytes(false,"tab_state=first; while [ ! -e terminal-tabs-go ]; do sleep .02; done; "
                       "head -c 98304 /dev/zero | tr '\\000' a; echo background > terminal-tab-first\r");
  assert(linux_surface_tap(x+strip.add.x+8,y+12,WIDTH,HEIGHT));
  struct Terminal *second = terminal_current(false);
  assert(tab_count == 2 && second && second != first && second->serial != first->serial);
  pid_t first_pid = first->child, second_pid = second->child;
  assert(first_pid > 0 && second_pid > 0 && first_pid != second_pid);
  wait_cell(second,0,0,'$');
  clipboard_copy("test -z \"$tab_state\" && echo unset > terminal-tab-second; : > terminal-tabs-go\n: > should-not-run");
  control(KEY_PASTE,true);
  key(KEY_ENTER);
  wait_file("/home/agenticos/terminal-tab-second","unset\n");
  wait_file("/home/agenticos/terminal-tab-first","background\n");
  assert(access("/home/agenticos/should-not-run",F_OK) < 0);
  assert(first->unread && !second->unread && first->child == first_pid && second->child == second_pid);
  struct pollfd events[TERMINAL_POLL_FDS];
  assert(terminal_waiters(events) == 2);
  assert(events[0].fd == first->master && events[1].fd == second->master);
  terminal_bytes(false,"printf '\\033[2J\\033[H%s\\n' '第二個工作階段'\r");
  wait_cell(second,0,0,0x7b2c);
  render(getenv("AOS_TERMINAL_TABS_SCREENSHOT"));

  control(KEY_PAGEUP,false);
  assert(terminal_current(false) == first && !first->unread);
  terminal_scroll(false,5);
  int scrollback = first->screen.scrollback;
  assert(scrollback == 5);
  control(KEY_PAGEDOWN,false);
  assert(terminal_current(false) == second && !second->screen.scrollback);
  strip = terminal_tabs_layout(window->w-4);
  struct ControlRect first_rect = tab_rect(strip,0);
  assert(linux_surface_tap(x+first_rect.x+10,y+12,WIDTH,HEIGHT));
  assert(terminal_current(false) == first && first->screen.scrollback == scrollback);
  terminal_bytes(false,"echo \"$tab_state\" > terminal-tab-kept\r");
  wait_file("/home/agenticos/terminal-tab-kept","first\n");

  int old_cols = first->cols;
  int right = window->x+window->w-3, bottom = window->y+window->h-3;
  assert(windows_press(right,bottom,NULL) && windows_move(right-240,bottom-140,false));
  render(NULL);
  struct winsize first_size, second_size;
  assert(!ioctl(first->master,TIOCGWINSZ,&first_size) && !ioctl(second->master,TIOCGWINSZ,&second_size));
  assert(first_size.ws_col < old_cols && first_size.ws_col == second_size.ws_col &&
         first_size.ws_row == second_size.ws_row && first_size.ws_col == first->cols);

  control(KEY_T,true);
  assert(tab_count == 3 && terminal_current(false) != first && terminal_current(false) != second);
  struct Terminal *third = terminal_current(false);
  wait_cell(third,0,0,'$');
  control(KEY_W,true);
  assert(tab_count == 2 && terminal_current(false) == second);
  strip = terminal_tabs_layout(window->w-4);
  first_rect = tab_rect(strip,0);
  assert(linux_surface_tap(x+first_rect.x+first_rect.w-12,y+12,WIDTH,HEIGHT));
  assert(tab_count == 1 && terminal_current(false) == second && second->child == second_pid);
  window_close(WIN_TERMINAL);
  assert(!tab_count && !terminal_waiters(events));
  uint64_t until = hal.millis()+4000;
  while (terminal_reap_pending() && hal.millis() < until) wait_io();
  assert(!terminal_reap_pending());
  assert(kill(first_pid,0) < 0 && errno == ESRCH);
  assert(kill(second_pid,0) < 0 && errno == ESRCH);
}

int main(int argc, char **argv) {
  assert(argc == 2 && linux_font_load(argv[1]) >= 2);
  desktop_set_language(1);
  windows_size(WIDTH, HEIGHT);
  window_open(WIN_TERMINAL);
  struct Terminal *tty = append_tab();
  assert(tty);
  check_history(tty);
  check_control_stream(tty);
  render(NULL);
  check_raw_keys(tty);
  terminal_open(false, NULL);
  wait_cell(tty, 0, 0, '$');

  terminal_bytes(false, "printf '\\033[2J\\033[H%s\\n%s\\n' '輸出甲🌊' '輸出乙'; sleep 60\r");
  wait_cell(tty, 1, 4, 0x4e59);
  const struct Window *window = window_get(WIN_TERMINAL);
  int x = window->x+2+12, y = window->y+36+TERMINAL_TAB_STRIP+12;
  assert(linux_surface_tap(x, y, WIDTH, HEIGHT));
  assert(linux_window_motion(x + 6 * CELL_W, y + CELL_H, true, WIDTH, HEIGHT));
  assert(linux_window_motion(x + 6 * CELL_W, y + CELL_H, false, WIDTH, HEIGHT));
  render(getenv("AOS_TERMINAL_SCREENSHOT"));
  assert((resolved[(y + LINUX_STATUS_HEIGHT + 12) * WIDTH + x] & 0xffffff) == 0x315c80);

  control(KEY_COPY, true);
  char text[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(text) && !strcmp(text, "輸出甲🌊\n輸出乙"));
  clipboard_clear();
  assert(linux_context_menu(x, y, WIDTH, HEIGHT));
  assert(linux_surface_tap(x + 15, y + 12, WIDTH, HEIGHT));
  assert(clipboard_paste(text) && !strcmp(text, "輸出甲🌊\n輸出乙"));
  clipboard_clear();
  linux_surface_key(KEY_LEFT_SUPER, true);
  key(KEY_COPY);
  linux_surface_key(KEY_LEFT_SUPER, false);
  assert(clipboard_paste(text) && !strcmp(text, "輸出甲🌊\n輸出乙"));

  control(KEY_COPY, false);
  wait_cell(tty, 3, 0, '$');
  clipboard_copy("printf '%s\\n' 貼上完成 > paste-result\n: > extra-result");
  control(KEY_PASTE, true);
  assert(access("/home/agenticos/paste-result", F_OK) < 0);
  key(KEY_KP_ENTER);
  wait_file("/home/agenticos/paste-result", "貼上完成\n");
  assert(access("/home/agenticos/extra-result", F_OK) < 0);

  clipboard_copy("echo xell");
  linux_surface_key(KEY_LEFT_SHIFT, true);
  key(KEY_INSERT);
  linux_surface_key(KEY_LEFT_SHIFT, false);
  key(KEY_HOME);
  for (int i = 0; i < 5; ++i) key(KEY_RIGHT);
  key(KEY_DELETE);
  key(35); /* h */
  key(KEY_END);
  key(24); /* o */
  terminal_bytes(false, " > key-result");
  key(KEY_ENTER);
  wait_file("/home/agenticos/key-result", "hello\n");

  clipboard_copy("echo menu > menu-result");
  assert(linux_context_menu(x, y, WIDTH, HEIGHT));
  assert(linux_surface_tap(x + 15, y + 46, WIDTH, HEIGHT));
  assert(access("/home/agenticos/menu-result", F_OK) < 0);
  key(KEY_ENTER);
  wait_file("/home/agenticos/menu-result", "menu\n");

  clipboard_copy("echo command > command-result");
  linux_surface_key(KEY_RIGHT_SUPER, true);
  key(KEY_PASTE);
  linux_surface_key(KEY_RIGHT_SUPER, false);
  key(KEY_ENTER);
  wait_file("/home/agenticos/command-result", "command\n");
  if (getenv("AOS_TERMINAL_CHECK_VIM")) check_vim(tty);

  terminal_bytes(false, "exit\r");
  uint64_t until = hal.millis() + 4000;
  while ((terminal_fd(false) >= 0 || tty->child > 0) && hal.millis() < until) wait_io();
  assert(terminal_fd(false) < 0 && tty->child == 0);
  assert(linux_surface_tap(x, y, WIDTH, HEIGHT) && terminal_fd(false) < 0);
  assert(linux_surface_tap(x, window->y + window->h - 20, WIDTH, HEIGHT));
  wait_cell(tty, 0, 0, '$');
  check_tabs(tty);
  puts("終端機互動、剪貼簿、獨立分頁、背景輸出、縮放與 Shell 回收均通過。");
}
