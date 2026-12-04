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
  struct pollfd event = {terminal_fd(false), POLLIN, 0};
  poll(&event, 1, 20);
  terminal_poll();
}

static void wait_cell(struct Terminal *tty, int row, int col, unsigned expected) {
  uint64_t until = hal.millis() + 4000;
  while (tty->cells[row % ROWS][col] != expected && hal.millis() < until) wait_io();
  if (tty->cells[row % ROWS][col] != expected) {
    fprintf(stderr, "第 %d 行第 %d 欄應為 U+%04x，實際為 U+%04x，PTY %d，程序 %d\n",
            row, col, expected, tty->cells[row % ROWS][col], tty->master, tty->child);
    for (int y = 0; y <= tty->line && y < 10; ++y) {
      for (int x = 0; x < tty->cols; ++x) {
        uint32_t cp = tty->cells[y % ROWS][x];
        if (cp && cp != WIDE_TRAIL) {
          char glyph[5];
          encode_cell(cp, glyph);
          fputs(glyph, stderr);
        }
      }
      fputc('\n', stderr);
    }
  }
  assert(tty->cells[row % ROWS][col] == expected);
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
  char wire[2];
  struct pollfd event = {slave, POLLIN, 0};
  for (size_t i = 0; i < sizeof wire; ++i) {
    assert(poll(&event, 1, 1000) == 1);
    assert(read(slave, &wire[i], 1) == 1);
  }
  assert(wire[0] == 22 && wire[1] == 0);
  assert(close(slave) == 0 && close(tty->master) == 0);
  tty->master = -1;
  clipboard_clear();
}

static void check_history(struct Terminal *tty) {
  *tty = (struct Terminal){.master = -1, .cols = 4, .rows = 3};
  assert((tty->cells = calloc(ROWS, sizeof tty->cells[0])));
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
  int top = tty->anchor - tty->scrollback;
  terminal_select(12, 8, 150);
  assert(terminal_select_motion(12 + 4 * CELL_W, 8, false));
  feed_text(tty, "\r\nnew");
  assert(top == tty->anchor - tty->scrollback);
  assert(terminal_copy_selection(text, sizeof text) && !strcmp(text, "keep"));
  for (int row = 0; row < ROWS; ++row) feed_text(tty, "\r\nnew");
  assert(!terminal_has_selection());
}

int main(int argc, char **argv) {
  assert(argc == 2 && linux_font_load(argv[1]) >= 2);
  windows_size(WIDTH, HEIGHT);
  window_open(WIN_TERMINAL);
  struct Terminal *tty = &terminals[false];
  check_history(tty);
  render(NULL);
  check_raw_keys(tty);
  terminal_open(false, NULL);
  wait_cell(tty, 0, 0, '$');

  terminal_bytes(false, "printf '\\033[2J\\033[H%s\\n%s\\n' '輸出甲🌊' '輸出乙'; sleep 60\r");
  wait_cell(tty, 1, 4, 0x4e59);
  const struct Window *window = window_get(WIN_TERMINAL);
  int x = window->x + 2 + 12, y = window->y + 36 + 12;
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

  terminal_bytes(false, "exit\r");
  uint64_t until = hal.millis() + 4000;
  while ((terminal_fd(false) >= 0 || tty->child > 0) && hal.millis() < until) wait_io();
  assert(terminal_fd(false) < 0 && tty->child == 0);
  assert(linux_surface_tap(x, y, WIDTH, HEIGHT) && terminal_fd(false) < 0);
  assert(linux_surface_tap(x, window->y + window->h - 20, WIDTH, HEIGHT));
  wait_cell(tty, 0, 0, '$');
  window_close(WIN_TERMINAL);
  puts("終端機拖曳與右鍵複製、UTF-8、剪貼簿捷徑、Ctrl+C、Shell 編輯及結束後保留輸出驗證通過。");
}
