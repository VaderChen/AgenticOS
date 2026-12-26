/* 在隔離的 Alpine 容器使用正式桌面和獨立的 agenticos 帳號。 */
#undef NDEBUG
#include "../linux/terminal/terminal.c"
#include "../linux/input/clipboard.h"
#include "../linux/shell/desktop-open.h"
#include "../linux/ui/font.h"
#include "../linux/graphics/damage.h"
#include <assert.h>
#include <poll.h>

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t screen[WIDTH * HEIGHT], resolved[WIDTH * HEIGHT];
void occlusion_begin(uint32_t *, int, int);
void occlusion_finish(uint32_t *);
void occlusion_draw_scene(void);
struct DamageRegions occlusion_take_retained_damage(void);

static void feed_text(struct Terminal *tty, const char *text) {
  for (const unsigned char *p = (const unsigned char *)text; *p; ++p) feed(tty, *p);
}

static void wait_io(void) {
  struct pollfd events[TERMINAL_POLL_FDS];
  size_t count = terminal_waiters(events);
  int ready = poll(events,count,20);
  terminal_poll(ready >= 0 ? events : NULL,count,hal.millis());
}

static void write_terminal_frame(int fd,const char *text) {
  assert(write(fd,text,strlen(text))==(ssize_t)strlen(text));
  struct pollfd events[TERMINAL_POLL_FDS];
  size_t count=terminal_waiters(events);
  assert(poll(events,count,1000)>0);
  terminal_poll(events,count,hal.millis());
  assert(terminal_repaint_pending());
}

static struct Region check_terminal_frame(int fd,const char *text,bool retained) {
  static uint32_t partial[WIDTH*HEIGHT];
  write_terminal_frame(fd,text);
  terminal_flush_repaint();
  struct DamageRegions damage=occlusion_take_retained_damage();
  assert(damage.count==(unsigned)retained);
  if (retained) occlusion_finish(partial);
  occlusion_draw_scene();
  occlusion_finish(resolved);
  if (retained) {
    const struct Window *window=window_get(WIN_TERMINAL);
    for (int y=window->y+LINUX_STATUS_HEIGHT+36; y<window->y+LINUX_STATUS_HEIGHT+window->h-4; ++y) {
      size_t at=(size_t)y*WIDTH+window->x+2;
      assert(!memcmp(partial+at,resolved+at,(size_t)(window->w-4)*sizeof *partial));
    }
  }
  return damage.areas[0];
}

static int terminal_frame_pty(struct Terminal *tty) {
  int slave;
  assert(!openpty(&tty->master,&slave,NULL,NULL,NULL));
  struct termios settings;
  assert(!tcgetattr(slave,&settings));
  cfmakeraw(&settings);
  assert(!tcsetattr(slave,TCSANOW,&settings));
  assert(!fcntl(tty->master,F_SETFL,O_NONBLOCK));
  tty->screen.cells=calloc(ROWS,sizeof tty->screen.cells[0]);
  assert(tty->screen.cells);
  tty->ended=false;
  return slave;
}

static void check_terminal_row_damage(void) {
  struct Terminal *tty=append_tab();
  assert(tty);
  int slave=terminal_frame_pty(tty);
  window_open(WIN_TERMINAL);
  occlusion_begin(screen,WIDTH,HEIGHT);
  occlusion_draw_scene();
  occlusion_finish(resolved);
  assert(retained_body.height && tty->rows>=8);
  check_terminal_frame(slave,"\033[4;1H\033[1;44mA輸出\033[0m\033[5;1H底線yj\033[4;5H",true);
  struct Region single=check_terminal_frame(slave,"\033[4mZ\033[0m",true);
  assert(single.h>0 && single.h<(unsigned)retained_body.height/2);
  check_terminal_frame(slave,"\033[D\033[?25l",true);
  check_terminal_frame(slave,"\033[?25h\033[6;3H",true);
  check_terminal_frame(slave,"\033[4;1H\033[K",true);
  check_terminal_frame(slave,"\033[?1049h\033[H\033[48;2;46;63;70m替代畫面\033[0m",true);
  check_terminal_frame(slave,"\033[?1049l",true);
  check_terminal_frame(slave,"\033[2J\033[H",true);
  check_terminal_frame(slave,"\033[8;1H\033]133;A\a標記",true);
  struct Region scrolled=check_terminal_frame(slave,"\033[999;1H\n\n",true);
  assert(scrolled.h>single.h);
  tty->history_scroll.expires=hal.millis()+SCROLLBAR_IDLE_MS;
  desktop_invalidate();
  occlusion_draw_scene();
  occlusion_finish(resolved);
  check_terminal_frame(slave,"捲軸",false);
  tty->history_scroll=(struct ScrollBarInput){0};
  occlusion_draw_scene();
  occlusion_finish(resolved);
  check_terminal_frame(slave,"\033[3J",true);
  tty->font_step=3;
  linux_font_set_percent(150);
  occlusion_draw_scene();
  occlusion_finish(resolved);
  check_terminal_frame(slave,"\033[2;1H \033[1mＷ测试ú\033[0m\033[3;1H",true);
  linux_font_set_percent(100);

  struct Terminal *right=new_pane();
  assert(right);
  struct TerminalTab *tab=&tabs[active_tab];
  tab->panes[1]=right;
  tab->split_at=DIVIDER_SCALE/2;
  int other=terminal_frame_pty(right);
  desktop_invalidate();
  occlusion_draw_scene();
  occlusion_finish(resolved);
  check_terminal_frame(other,"\033[3;1H另一窗格",true);
  tab->below=true;
  desktop_invalidate();
  occlusion_draw_scene();
  occlusion_finish(resolved);
  check_terminal_frame(other,"\033[H另一行",true);
  close(other);
  close(slave);
  window_close(WIN_TERMINAL);
  printf("逐像素檢查通過，單列更新掃描 %u × %u 像素。\n",single.w,single.h);
}

static void check_pty_events(void) {
  struct Terminal *first = append_tab();
  struct Terminal *second = append_tab();
  assert(first && second);
  int primary, other;
  assert(!openpty(&first->master,&primary,NULL,NULL,NULL));
  assert(!openpty(&second->master,&other,NULL,NULL,NULL));
  assert(!fcntl(first->master,F_SETFL,O_NONBLOCK) && !fcntl(second->master,F_SETFL,O_NONBLOCK));
  first->screen.cells = calloc(ROWS,sizeof first->screen.cells[0]);
  second->screen.cells = calloc(ROWS,sizeof second->screen.cells[0]);
  assert(first->screen.cells && second->screen.cells);
  struct pollfd waiters[TERMINAL_POLL_FDS];
  size_t count = terminal_waiters(waiters);
  assert(count == 2 && poll(waiters,count,0) == 0);
  uint64_t now = hal.millis();
  // 在核心回報的快照之後送入輸出，下一次喚醒才應處理。
  assert(write(primary,"A",1) == 1);
  terminal_poll(waiters,count,now);
  assert(!first->screen.cells[0][0] && !second->screen.cells[0][0]);
  assert(poll(waiters,count,1000) > 0);
  terminal_poll(waiters,count,now);
  assert(first->screen.cells[0][0] == 'A' && !second->screen.cells[0][0]);

  // 模擬子程序退出時，仍有其他程序持有另一端的 PTY。
  second->child = fork();
  assert(second->child >= 0);
  if (!second->child) _exit(0);
  siginfo_t exited;
  assert(!waitid(P_PID,(id_t)second->child,&exited,WEXITED | WNOWAIT));
  count = terminal_waiters(waiters);
  assert(count == 2 && poll(waiters,count,0) == 0);
  terminal_poll(waiters,count,now+TERMINAL_EXIT_CHECK_MS-1);
  assert(second->child > 0);
  terminal_poll(waiters,count,now+TERMINAL_EXIT_CHECK_MS);
  assert(second->child == 0 && second->ended);

  close(primary);
  wait_io();
  assert(first->master < 0 && first->ended);
  close(other);
  terminal_close(false);
  assert(!terminal_waiters(waiters) && !terminal_reap_pending());
  puts("PTY 事件分流、背景輸出、關閉通知及未收到關閉通知時的程序回收通過。");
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
  fprintf(stderr,"終端機命令未產生預期檔案 %s\n",path);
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

static void alt_key(unsigned code, bool shift) {
  linux_surface_key(KEY_LEFT_ALT,true);
  if (shift) linux_surface_key(KEY_RIGHT_SHIFT,true);
  key(code);
  if (shift) linux_surface_key(KEY_RIGHT_SHIFT,false);
  linux_surface_key(KEY_LEFT_ALT,false);
}

static void set_query(struct Terminal *tty, const char *query) {
  char *editor = terminal_find_editor();
  assert(editor == tty->find->query);
  editor[0] = 0;
  clipboard_copy(query);
  control(KEY_PASTE,false);
  assert(!strcmp(editor,query));
  terminal_find_move(0);
}

static void check_find(void) {
  struct Terminal *tty = append_tab();
  assert(tty);
  tty->cols = 8;
  tty->rows = 3;
  assert((tty->screen.cells = calloc(ROWS,sizeof tty->screen.cells[0])));
  feed_text(tty,"ab診斷錯誤尾\r\n");
  for (int i = 0; i < 10; ++i) feed_text(tty,"狀態\r\n");
  feed_text(tty,"cd診斷錯誤末\r\n斷\r\n錯誤\r\n\033[8m斷錯誤\033[0m\r\n");
  int slave;
  assert(!openpty(&tty->master,&slave,NULL,NULL,NULL));
  assert(!fcntl(tty->master,F_SETFL,O_NONBLOCK));
  struct termios settings;
  assert(!tcgetattr(slave,&settings));
  cfmakeraw(&settings);
  assert(!tcsetattr(slave,TCSANOW,&settings));
  control(KEY_F,true);
  assert(terminal_find_editor());
  on_key(KEY_D,true);
  on_key(KEY_D,false);
  assert(!strcmp(terminal_find_editor(),"d"));
  on_key(KEY_BACKSPACE,true);
  assert(!*terminal_find_editor());
  desktop_set_language(2);
  desktop_select_input(1);
  on_key(KEY_H,true);
  on_key(KEY_H,false);
  on_key(KEY_A,true);
  on_key(KEY_A,false);
  char pending[40] = "";
  desktop_input_preview(pending,sizeof pending);
  assert(!strcmp(pending,"は") && !*terminal_find_editor());
  key(KEY_ENTER);
  assert(!strcmp(terminal_find_editor(),"は"));
  desktop_set_language(1);
  desktop_select_input(0);
  terminal_find_editor()[0] = 0;
  clipboard_copy("斷錯誤\n下面是另一行");
  control(KEY_PASTE,false);
  assert(!strcmp(terminal_find_editor(),"斷錯誤"));
  terminal_find_move(0);
  assert(tty->find->count == 2 && tty->find->active.number == 2);
  assert(tty->find->active.start/COLS < (tty->find->active.end-1)/COLS);
  key(KEY_ENTER);
  assert(tty->find->active.number == 1 && tty->screen.scrollback > 0);
  linux_surface_key(KEY_LEFT_SHIFT,true);
  key(KEY_ENTER);
  linux_surface_key(KEY_LEFT_SHIFT,false);
  assert(tty->find->active.number == 2);
  struct pollfd event = {slave,POLLIN,0};
  assert(!poll(&event,1,0));

  const char output[] = "ef診斷錯誤末\r\n";
  uint64_t revision = tty->revision, deadline = hal.millis()+1000;
  assert(write(slave,output,sizeof output-1) == (ssize_t)(sizeof output-1));
  while (tty->revision == revision && hal.millis() < deadline) wait_io();
  assert(tty->revision != revision);
  terminal_find_move(0);
  assert(tty->find->count == 3 && tty->find->active.number == 2);

  struct Terminal *second = append_tab();
  assert(second && !terminal_find_editor());
  assert((second->screen.cells = calloc(ROWS,sizeof second->screen.cells[0])));
  feed_text(second,"other tab\r\n");
  linux_surface_key(KEY_LEFT_SUPER,true);
  key(KEY_F);
  linux_surface_key(KEY_LEFT_SUPER,false);
  set_query(second,"other");
  assert(second->find->count == 1);
  select_tab(0);
  assert(terminal_current(false) == tty && !strcmp(tty->find->query,"斷錯誤") && tty->find->active.number == 2);
  close_tab(1);
  for (int i = 0; i < ROWS+4; ++i) feed_text(tty,"狀態\r\n");
  ++tty->revision;
  terminal_find_move(0);
  assert(!tty->find->count && !tty->find->active.number && tty->screen.first > 0);

  render(NULL);
  feed_text(tty,"\r\n[03:52:12] INFO  檔案系統檢查開始\r\n");
  feed_text(tty,"[03:52:13] WARN  找不到可用的診斷資料\r\n");
  feed_text(tty,"[03:52:15] INFO  正在讀取記錄\r\n");
  feed_text(tty,"[03:52:16] warn  讀取逾時，重新嘗試\r\n");
  feed_text(tty,"[03:52:18] IMPORTANT  ÄPFEL 核對完成\r\n");
  ++tty->revision;
  set_query(tty,"äpfel");
  assert(tty->find->count == 1);
  set_query(tty,"warn");
  const struct Window *window = window_get(WIN_TERMINAL);
  int w = window->w-4;
  struct ControlRect aa = find_bar(w).mode;
  assert(aa.y >= TERMINAL_TAB_STRIP && aa.y+aa.h < TERMINAL_CONTENT_TOP);
  assert(linux_surface_tap(window->x+2+aa.x+12,window->y+36+aa.y+10,WIDTH,HEIGHT));
  assert(tty->find->case_sensitive && tty->find->count == 1);
  assert(linux_surface_tap(window->x+2+aa.x+12,window->y+36+aa.y+10,WIDTH,HEIGHT));
  assert(!tty->find->case_sensitive && tty->find->count == 2);
  struct FindBar narrow=find_bar(window->min_w-4);
  assert(narrow.field.w>=40 && narrow.count.x+narrow.count.w<=narrow.word.x &&
         narrow.word.x+narrow.word.w<=narrow.mode.x);
  render(getenv("AOS_TERMINAL_FIND_SCREENSHOT"));

  /* Vim 等程式的替代畫面與原本的歷程各自比對。 */
  feed_text(tty,"\033[?1049hWARN 畫面\r\n");
  ++tty->revision;
  terminal_find_move(0);
  assert(tty->primary && tty->find->count == 1);
  feed_text(tty,"\033[?1049l");
  ++tty->revision;
  terminal_find_move(0);
  assert(!tty->primary && tty->find->count == 2);
  feed_text(tty,"\r\nwarning pre_warn warn2 xwarn WARN-1 診warn warn斷\r\n");
  ++tty->revision;
  terminal_find_move(0);
  assert(tty->find->count == 9);
  control(KEY_B,false);
  assert(tty->find->whole_word && tty->find->count == 3);
  struct ControlRect word = find_bar(w).word;
  assert(linux_surface_tap(window->x+2+word.x+10,window->y+36+word.y+10,WIDTH,HEIGHT));
  assert(!tty->find->whole_word && tty->find->count == 9);
  tty->cols=8;
  feed_text(tty,"\r\n1234567 token\r\n12345678token\r\n   tokenX\r\n   token\r\nX\r\n");
  ++tty->revision;
  set_query(tty,"token");
  assert(tty->find->count==4);
  control(KEY_B,false);
  assert(tty->find->whole_word && tty->find->count==2);
  key(KEY_F3);
  assert(tty->find->active.number==1);
  linux_surface_key(KEY_LEFT_SHIFT,true);
  key(KEY_F3);
  linux_surface_key(KEY_LEFT_SHIFT,false);
  assert(tty->find->active.number==2);
  int64_t token_start=tty->find->active.start;
  set_query(tty,"斷錯誤");
  assert(tty->find->count==0);
  feed_text(tty,"\r\n      斷錯誤!\r\n");
  ++tty->revision;
  terminal_find_move(0);
  assert(tty->find->count==1);
  assert(tty->find->active.start/COLS < (tty->find->active.end-1)/COLS);
  int64_t match_end=tty->find->active.end;
  key(KEY_ESCAPE);
  assert(!terminal_find_editor() && !poll(&event,1,0));
  tty->screen.selection_start=match_end;
  tty->screen.selection_end=tty->find->active.start;
  strcpy(tty->find->query,"prior");
  control(KEY_F,true);
  assert(!strcmp(terminal_find_editor(),"斷錯誤") && !terminal_has_selection());
  key(KEY_ESCAPE);
  tty->screen.selection_start=token_start;
  tty->screen.selection_end=match_end;
  control(KEY_F,true);
  assert(!strcmp(terminal_find_editor(),"斷錯誤"));
  key(KEY_ESCAPE);
  tty->screen.selection_start=token_start;
  tty->screen.selection_end=token_start+5;
  control(KEY_F,true);
  assert(!strcmp(terminal_find_editor(),"token") && tty->find->count==2);
  assert(!poll(&event,1,0));
  desktop_set_language(2);
  desktop_select_input(1);
  on_key(KEY_A,true);
  on_key(KEY_A,false);
  pending[0] = 0;
  desktop_input_preview(pending,sizeof pending);
  assert(*pending);
  assert(!close(slave));
  terminal_close(false);
  pending[0] = 0;
  desktop_input_preview(pending,sizeof pending);
  assert(!*pending);
  desktop_set_language(1);
  desktop_select_input(0);
  clipboard_clear();
  puts("終端機搜尋的跨折行、多語輸入、即時輸出、歷程淘汰與 PTY 輸入隔離均通過。");
}

static size_t fill_pty(int fd) {
  char filler[1024];
  memset(filler,'x',sizeof filler);
  size_t filled = 0;
  while (filled < 128*1024) {
    ssize_t n = write(fd,filler,sizeof filler);
    if (n < 0 && errno == EAGAIN) return filled;
    assert(n > 0);
    filled += (size_t)n;
  }
  assert(!"PTY 無法製造輸入背壓");
  return 0;
}

static void check_bracketed_wire(struct Terminal *tty,int slave) {
  assert(!fcntl(tty->master,F_SETFL,O_NONBLOCK));
  assert(!fcntl(slave,F_SETFL,O_NONBLOCK));
  feed_text(tty,"\033[?2004h");
  assert(bracketed_input(tty));
  pid_t group = tty->bracketed_group;
  tty->bracketed_group = INT32_MAX;
  assert(!bracketed_input(tty));
  tty->bracketed_group = group;
  size_t filler = fill_pty(tty->master);
  char clipboard[CLIPBOARD_CAPACITY] = "甲\r\n\t乙\033[201~\003";
  size_t repeated = sizeof clipboard-strlen(clipboard)-1;
  memset(clipboard+strlen(clipboard),'z',repeated);
  clipboard_copy(clipboard);
  control(KEY_PASTE,false);
  assert(tty->input && tty->paste_end);
  terminal_bytes(false,"Q");
  struct pollfd waiters[TERMINAL_POLL_FDS];
  assert(terminal_waiters(waiters) == 1 && (waiters[0].events & POLLOUT));
  char expected[CLIPBOARD_CAPACITY+32] = "\033[200~甲\r\t乙[201~";
  size_t prefix = strlen(expected);
  memset(expected+prefix,'z',repeated);
  strcpy(expected+prefix+repeated,"\033[201~Q");
  size_t received = 0, total = filler+strlen(expected);
  uint64_t deadline = hal.millis()+4000;
  while (received < total && hal.millis() < deadline) {
    struct pollfd event = {slave,POLLIN,0};
    if (poll(&event,1,10) > 0) {
      char bytes[2048];
      ssize_t n = read(slave,bytes,sizeof bytes);
      assert(n >= 0 || errno == EAGAIN);
      for (ssize_t i = 0; i < n; ++i, ++received) {
        assert(received < total);
        assert(bytes[i] == (received < filler ? 'x' : expected[received-filler]));
      }
    }
    wait_io();
  }
  assert(received == total && !tty->input && !tty->paste_end);
  assert(terminal_waiters(waiters) == 1 && !(waiters[0].events & POLLOUT));

  assert(fill_pty(tty->master));
  control(KEY_PASTE,false);
  assert(tty->paste_end);
  feed_text(tty,"\033[?2004l\033[?2004h");
  wait_io();
  assert(!tty->input && tty->input_notice == T_terminal_paste_interrupted && bracketed_input(tty));
  struct termios settings;
  assert(!tcgetattr(slave,&settings));
  settings.c_lflag |= ICANON;
  assert(!tcsetattr(slave,TCSANOW,&settings) && !bracketed_input(tty));
  feed_text(tty,"\033c");
  assert(!tty->bracketed_paste);
  puts("括號貼上的換行、UTF-8、字元過濾、完整傳輸及模式切換均通過。");
}

static void check_raw_keys(struct Terminal *tty) {
  int slave;
  assert(openpty(&tty->master, &slave, NULL, NULL, NULL) == 0);
  struct termios settings;
  assert(tcgetattr(slave, &settings) == 0);
  cfmakeraw(&settings);
  assert(tcsetattr(slave, TCSANOW, &settings) == 0);
  clipboard_copy("貼入 PTY");
  control(KEY_PASTE, false);
  control(KEY_F, false);
  control(KEY_SPACE, false);
  feed_text(tty,"\033[?1h");
  key(KEY_UP);
  feed_text(tty,"\033[?1l");
  key(KEY_UP);
  const char expected[] = "貼入 PTY\006\0\033OA\033[A";
  char wire[sizeof expected-1];
  struct pollfd event = {slave, POLLIN, 0};
  for (size_t i = 0; i < sizeof wire; ++i) {
    assert(poll(&event, 1, 1000) == 1);
    assert(read(slave, &wire[i], 1) == 1);
  }
  assert(!memcmp(wire,expected,sizeof wire));
  check_bracketed_wire(tty,slave);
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

static void check_marks(void) {
  window_open(WIN_TERMINAL);
  struct Terminal *tty = append_tab();
  assert(tty && (tty->screen.cells = calloc(ROWS,sizeof tty->screen.cells[0])));
  render(NULL);
  feed_text(tty,"手動標記");
  control(KEY_M,true);
  assert(tty->screen.marks[0] == MARK_MANUAL && terminal_mark_is_manual());
  feed_text(tty,"\r\n\033P133;A\033\\\033]133;A!\007\033]133;A\030");
  assert(!tty->screen.marks[1]);
  for (int row = 0; row < 40; ++row) feed_text(tty,"模擬輸出\r\n");
  int prompt_row = tty->screen.line;
  feed_text(tty,"\033]133;A\033\\提示符號\r\n");
  assert(tty->screen.marks[prompt_row] == MARK_PROMPT);
  for (int row = 0; row < 45; ++row) feed_text(tty,"背景輸出\r\n");

  control(KEY_UP,true);
  assert(tty->screen.marked_row == prompt_row+1 && tty->screen.scrollback > 0);
  control(KEY_UP,true);
  assert(tty->screen.marked_row == 1 && !terminal_mark_can(TERMINAL_MARK_PREVIOUS));
  control(KEY_DOWN,true);
  assert(tty->screen.marked_row == prompt_row+1 && !terminal_mark_can(TERMINAL_MARK_NEXT));
  const struct Window *w = window_get(WIN_TERMINAL);
  render(getenv("AOS_TERMINAL_MARKS_SCREENSHOT"));
  struct ControlRect track = history_bar(tty,w->w-4,w->h-40).track;
  int x = w->x+2+track.x+3, y = w->y+36+mark_tick_y(tty,track,0)+1;
  assert(linux_surface_tap(x,y,WIDTH,HEIGHT) && tty->screen.marked_row == 1);

  x = w->x+2+16;
  y = w->y+36+TERMINAL_CONTENT_TOP+15;
  clipboard_clear();
  assert(!terminal_has_selection() && !terminal_can_use_directory());
  assert(linux_context_menu(x,y,WIDTH,HEIGHT));
  key(KEY_DOWN); /* 清除輸出 */
  key(KEY_DOWN); /* 輸出標記 */
  key(KEY_RIGHT);
  key(KEY_DOWN);
  key(KEY_ENTER);
  assert(!tty->screen.marks[0] && terminal_mark_can(TERMINAL_MARK_CLEAR));
  struct Terminal *other = append_tab();
  assert(other && (other->screen.cells = calloc(ROWS,sizeof other->screen.cells[0])));
  assert(!terminal_mark_can(TERMINAL_MARK_CLEAR));
  select_tab(0);
  close_tab(1);
  feed_text(tty,"\033[?1049h\033]133;A\007");
  assert(tty->primary && !tty->screen.marks[0] && !terminal_mark_can(TERMINAL_MARK_TOGGLE));
  feed_text(tty,"\033[?1049l");
  assert(tty->screen.marks[prompt_row] == MARK_PROMPT);
  for (int row = 0; row < ROWS; ++row) feed_text(tty,"循環日誌\r\n");
  assert(!terminal_mark_can(TERMINAL_MARK_CLEAR));

  feed_text(tty,"\033[2J\033[H\033]133;A\007已標記\033[1S");
  assert(!terminal_mark_can(TERMINAL_MARK_CLEAR));
  feed_text(tty,"\033[2;1H\033]133;A\007已標記\033[1S");
  assert(tty->screen.marks[tty->screen.anchor % ROWS] == MARK_PROMPT);
  feed_text(tty,"\033[2J");
  assert(!terminal_mark_can(TERMINAL_MARK_CLEAR));

  terminal_open(false,NULL);
  wait_cell(tty,0,0,'$');
  terminal_bytes(false,"printf '\\033]133;A\\007%s\\n' '提示標記完成'\r");
  wait_cell(tty,1,0,0x63d0);
  wait_cell(tty,2,0,'$');
  assert(tty->screen.marks[1] == MARK_PROMPT);
  assert(!terminal_mark_is_manual());
  terminal_mark_action(TERMINAL_MARK_CLEAR);
  assert(!terminal_mark_can(TERMINAL_MARK_CLEAR));
  window_close(WIN_TERMINAL);
  puts("終端機輸出標記、右鍵選單、捲軸定位、OSC 提示及歷程回收通過。");
}

static void check_shell_prompt_marks(void) {
  window_open(WIN_TERMINAL);
  terminal_open(false,NULL);
  struct Terminal *tty = terminal_current(false);
  assert(tty);
  wait_cell(tty,0,0,'$');
  assert(tty->screen.col == 2 && tty->screen.marks[0] == MARK_PROMPT);
  assert(!terminal_mark_can(TERMINAL_MARK_PREVIOUS));

  terminal_bytes(false,"cho edited\001e\r");
  wait_cell(tty,1,0,'e');
  wait_cell(tty,2,0,'$');
  assert(!tty->screen.marks[1] && tty->screen.marks[2] == MARK_PROMPT);
  terminal_bytes(false,"env | grep -E '^(ENV|PS1)=' || echo clean\r");
  wait_cell(tty,3,0,'c');
  wait_cell(tty,4,0,'$');
  assert(!tty->screen.marks[3] && tty->screen.marks[4] == MARK_PROMPT);
  control(KEY_UP,true);
  assert(tty->screen.marked_row == 3);
  control(KEY_UP,true);
  assert(tty->screen.marked_row == 1);
  control(KEY_DOWN,true);
  assert(tty->screen.marked_row == 3);
  window_close(WIN_TERMINAL);
  puts("內建 Shell 自動標記、行編輯、提示符號間的跳轉及子程序環境通過。");
}

static void check_clear_output(void) {
  window_open(WIN_TERMINAL);
  terminal_open(false,NULL);
  struct Terminal *tty = terminal_current(false);
  assert(tty);
  wait_cell(tty,0,0,'$');
  render(NULL);
  pid_t shell = tty->child;
  struct TerminalScreen *s = &tty->screen;
  feed_text(tty,"\033[31m");
  for (int row = 0; row < ROWS+20; ++row) feed_text(tty,"\r\nold-output");
  feed_text(tty,"\r\n\033[0mlive-screen");
  assert(s->first > 0 && s->anchor > s->first);
  int discarded = (s->first+1)%ROWS, cursor = s->line, anchor = s->anchor;
  assert(s->cells[discarded][0] == 'o' && s->styles[discarded][0].fg);
  s->marks[discarded] = MARK_MANUAL;
  s->marks[cursor%ROWS] = MARK_PROMPT;
  s->wrapped[discarded] = 4;
  terminal_scroll(false,2);

  struct Terminal *other = append_tab();
  assert(other && (other->screen.cells = calloc(ROWS,sizeof other->screen.cells[0])));
  feed_text(other,"other-tab");
  select_tab(0);
  uint64_t revision = tty->revision;
  control(KEY_K,true);
  assert(tty->revision > revision && s->first == anchor && !s->scrollback);
  assert(!s->cells[discarded][0] && !s->styles[discarded][0].fg &&
         !s->wrapped[discarded] && !s->marks[discarded]);
  assert(s->line == cursor && s->cells[cursor%ROWS][0] == 'l' && s->marks[cursor%ROWS] == MARK_PROMPT);
  assert(other->screen.cells[0][0] == 'o' && tty->child == shell);

  for (int row = 0; row < tty->rows+3; ++row) feed_text(tty,"\r\ncontext-example");
  int old_first = s->first;
  const struct Window *window = window_get(WIN_TERMINAL);
  int x = window->x+24, y = window->y+36+TERMINAL_CONTENT_TOP+15;
  clipboard_clear();
  assert(linux_context_menu(x,y,WIDTH,HEIGHT));
  key(KEY_DOWN); /* 開啟工作資料夾 */
  key(KEY_DOWN); /* 在此資料夾新增分頁 */
  key(KEY_DOWN); /* 清除輸出 */
  key(KEY_RIGHT);
  key(KEY_DOWN); /* 清除畫面 */
  key(KEY_ENTER);
  assert(!linux_context_menu_active() && s->first == old_first && s->line == s->anchor);
  assert(!s->cells[s->anchor%ROWS][0] && s->cells[(s->anchor-1)%ROWS][0] == 'c');

  feed_text(tty,"\033[Hmain-screen\033[?1049hfull-screen");
  assert(tty->primary && !terminal_clear_can(TERMINAL_CLEAR_SCROLLBACK));
  terminal_clear_output(TERMINAL_CLEAR_ALL);
  assert(!s->cells[0][0] && tty->primary->cells[tty->primary->anchor%ROWS][0] == 'm');
  feed_text(tty,"\033[?1049l");
  assert(s->first == old_first && s->cells[s->anchor%ROWS][0] == 'm');
  terminal_bytes(false,"printf '\\033[3J'; printf 'same-shell\\n' > clear-output-proof\r");
  wait_file("/home/agenticos/clear-output-proof","same-shell\n");
  uint64_t deadline = hal.millis()+4000;
  while (s->first < s->anchor && hal.millis() < deadline) wait_io();
  assert(s->first > old_first && s->first == s->anchor && tty->child == shell);
  assert(!unlink("/home/agenticos/clear-output-proof"));
  window_close(WIN_TERMINAL);
  puts("終端機清除畫面、歷程、右鍵子選單、全螢幕隔離與 PTY 控制序列通過。");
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
  int y = LINUX_STATUS_HEIGHT+window->y+36+TERMINAL_CONTENT_TOP+7+CELL_H+18;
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
  assert(bracketed_input(tty));
  terminal_bytes(false,"i");
  clipboard_copy("新的一行\r\n\t保留縮排");
  control(KEY_PASTE,false);
  terminal_bytes(false,"\033:w! vim-paste-result\r");
  const char *path = "/home/agenticos/vim-paste-result";
  wait_file(path,"AgenticOS 終端機\n");
  FILE *file = fopen(path,"r");
  char line[96];
  assert(file && fgets(line,sizeof line,file) && !strcmp(line,"AgenticOS 終端機\n"));
  assert(fgets(line,sizeof line,file) && !strcmp(line,"新的一行\n"));
  assert(fgets(line,sizeof line,file) && !strcmp(line,"\t保留縮排B 方向鍵測試\n"));
  assert(!fclose(file));
  terminal_bytes(false,":q!\r");
  wait_fullscreen(tty,false);
  wait_cell(tty,0,0,'S');
  puts("Vim 全螢幕、方向鍵、多行貼上、256 色能力與 Shell 畫面還原均通過。");
}

static void check_bash_paste(struct Terminal *tty) {
  terminal_bytes(false,"INPUTRC=/dev/null /bin/bash --noprofile --norc\r");
  uint64_t until = hal.millis()+5000;
  while (!bracketed_input(tty) && hal.millis() < until) wait_io();
  assert(bracketed_input(tty));
  clipboard_copy("printf '%s\\n' '甲\r\n乙' > bracketed-result");
  control(KEY_PASTE,false);
  for (int i = 0; i < 8; ++i) wait_io();
  const char *path = "/home/agenticos/bracketed-result";
  assert(access(path,F_OK) < 0);
  key(KEY_ENTER);
  wait_file(path,"甲\n");
  char lines[32];
  FILE *file = fopen(path,"r");
  assert(file && fgets(lines,sizeof lines,file) && !strcmp(lines,"甲\n"));
  assert(fgets(lines,sizeof lines,file) && !strcmp(lines,"乙\n") && !fclose(file));
  until = hal.millis()+5000;
  while (!bracketed_input(tty) && hal.millis() < until) wait_io();
  assert(bracketed_input(tty));
  terminal_bytes(false,"exit\r");
  until = hal.millis()+5000;
  while (tty->bracketed_paste && hal.millis() < until) wait_io();
  assert(!tty->bracketed_paste);
  puts("Bash 多行貼上保留內容，按 Enter 後才執行。");
}

static void check_history_scrollbar(struct Terminal *tty) {
  const struct Window *window = window_get(WIN_TERMINAL);
  int w = window->w-4, h = window->h-40;
  int left = window->x+2, top = window->y+36;
  struct ScrollBar bar = history_bar(tty,w,h);
  assert(bar.last > 10 && !tty->screen.scrollback && !scroll_bar_visible(&tty->history_scroll));
  assert(bar.track.x >= 12 + tty->cols*CELL_W);
  int x = left+bar.track.x+bar.track.w/2, y = top+bar.thumb.y+bar.thumb.h/2;
  linux_window_scroll_hover(x,y);
  assert(scroll_bar_visible(&tty->history_scroll));
  render(NULL);
  size_t sample = (size_t)(y+LINUX_STATUS_HEIGHT)*WIDTH+x;
  assert((resolved[sample]&0xffffff) == 0x828e9e);
  terminal_scroll_tick(tty->history_scroll.expires);
  assert(!scroll_bar_visible(&tty->history_scroll));
  render(NULL);
  assert((resolved[sample]&0xffffff) == TERM_BG);

  terminal_select(12,8,h-TERMINAL_CONTENT_TOP);
  assert(terminal_select_motion(12+3*CELL_W,8,false) && terminal_has_selection());
  assert(linux_surface_tap(x,y,WIDTH,HEIGHT) && tty->history_scroll.dragging);
  assert(linux_window_motion(x,top+bar.track.y-4,true,WIDTH,HEIGHT));
  assert(tty->screen.scrollback == (int)bar.last && terminal_has_selection());
  terminal_scroll_tick(tty->history_scroll.expires);
  assert(scroll_bar_visible(&tty->history_scroll));
  render(getenv("AOS_TERMINAL_SCROLL_SCREENSHOT"));
  assert(linux_window_motion(x,top+bar.track.y+bar.track.h+5,false,WIDTH,HEIGHT));
  assert(!tty->history_scroll.dragging && !tty->screen.scrollback);

  int middle = top+bar.track.y+bar.track.h/2;
  assert(linux_surface_tap(x,middle,WIDTH,HEIGHT) && tty->history_scroll.dragging);
  assert(tty->screen.scrollback > 0 && tty->screen.scrollback < (int)bar.last);
  int saved = tty->screen.scrollback;
  window_open(WIN_SETTINGS);
  terminal_scroll_tick(hal.millis());
  assert(!tty->history_scroll.dragging && tty->screen.scrollback == saved);
  window_close(WIN_SETTINGS);
  assert(window_focus() == WIN_TERMINAL);
  int visible = tty->screen.anchor-tty->screen.scrollback;
  control(KEY_EQUAL,true);
  assert(tty->font_step == 1 && tty->screen.anchor-tty->screen.scrollback == visible);
  control(KEY_0,false);
  assert(!tty->font_step && tty->screen.anchor-tty->screen.scrollback == visible);
  saved = tty->screen.scrollback;
  feed_text(tty,"\033[?1049h");
  assert(tty->primary && !history_bar(tty,w,h).last && !scroll_bar_visible(&tty->history_scroll));
  feed_text(tty,"\033[?1049l");
  assert(!tty->primary && tty->screen.scrollback == saved);
  terminal_scroll(false,-(int)bar.last);
  assert(!tty->screen.scrollback);
  puts("終端機歷程捲軸的拖曳、跳轉、自動隱藏及全螢幕還原均通過。");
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
  check_history_scrollbar(first);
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

static void check_terminal_cli_output(const char *option,const char *action,const char *flag,const char *extra,const char *format,bool allowed,int exit_code,const char *expected) {
  const struct passwd *user = getpwnam("agenticos");
  assert(user && user->pw_uid);
  int output[2];
  assert(!pipe2(output,O_CLOEXEC));
  pid_t child = fork();
  assert(child >= 0);
  if (!child) {
    assert(!setgid(user->pw_gid) && !setuid(user->pw_uid));
    assert(dup2(output[1],STDOUT_FILENO) == STDOUT_FILENO);
    assert(!setenv("HOME",user->pw_dir,1));
    if (!strcmp(option,"--mcp")) {
      int data[2];
      assert(!pipe(data));
      dprintf(data[1],"{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-11-25\"}}\n"
              "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}\n"
              "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":\"%s\",\"arguments\":%s}}\n",action,flag);
      close(data[1]);
      assert(dup2(data[0],STDIN_FILENO)==STDIN_FILENO);
      close(data[0]);
      execl("/opt/agenticos/agenticos","agenticos","--mcp","--desktop-agent",(char *)NULL);
      _exit(127);
    }
    char *const args[] = {"agenticos",(char *)option,(char *)action,(char *)flag,(char *)extra,(char *)format,NULL};
    execv("/opt/agenticos/agenticos",args);
    _exit(127);
  }
  close(output[1]);
  uint64_t deadline = hal.millis()+4000;
  int status;
  for (;;) {
    struct pollfd events[DESKTOP_OPEN_FDS];
    desktop_open_waiters(events);
    assert(poll(events,DESKTOP_OPEN_FDS,10) >= 0 || errno == EINTR);
    desktop_open_poll(events,hal.millis(),allowed);
    if (waitpid(child,&status,WNOHANG) == child) break;
    assert(hal.millis() < deadline);
  }
  assert(WIFEXITED(status) && WEXITSTATUS(status) == exit_code);
  char result[8192] = "";
  ssize_t size = read(output[0],result,sizeof result-1);
  close(output[0]);
  if (expected) {
    if (size <= 0 || !strstr(result,expected))
      fprintf(stderr,"%s %s %s 預期 %s，實際 %s\n",option,action ? action : "",flag ? flag : "",expected,result);
    assert(size > 0 && strstr(result,expected));
  }
  else assert(size == 0);
}

static void check_terminal_cli_request(const char *option,const char *action,const char *flag,const char *extra,bool allowed,int exit_code,const char *expected) {
  check_terminal_cli_output(option,action,flag,extra,NULL,allowed,exit_code,expected);
}

static void check_terminal_cli_args(const char *option,const char *action,const char *flag,bool allowed,int exit_code,const char *expected) {
  check_terminal_cli_request(option,action,flag,NULL,allowed,exit_code,expected);
}

static void check_terminal_cli(const char *option,bool allowed,const char *expected) {
  check_terminal_cli_args(option,"--json",NULL,allowed,allowed ? 0 : 1,expected);
}

static void pump_files(void) {
  struct pollfd files = {.fd=files_fd(),.events=POLLIN};
  poll(&files,1,20);
  files_poll();
}

static void check_working_directory(void) {
  const char *directory = "/home/agenticos/操作 測試";
  window_open(WIN_TERMINAL);
  terminal_open(false,NULL);
  struct Terminal *original = terminal_current(false);
  wait_cell(original,0,0,'$');
  terminal_bytes(false,"mkdir -- '操作 測試' && cd -- '操作 測試' && pwd > ~/terminal-cwd\r");
  wait_file("/home/agenticos/terminal-cwd","/home/agenticos/操作 測試\n");
  char path[PATH_MAX];
  assert(terminal_working_directory(path,sizeof path) && !strcmp(path,directory));
  assert(!terminal_working_directory(path,6));

  desktop_open_start();
  check_terminal_cli("--terminal-directory",true,directory);
  check_terminal_cli("--terminal-directory",false,directory);

  control(KEY_D,true);
  struct Terminal *copy = terminal_current(false);
  assert(copy != original && tab_count == 2 && copy->child != original->child);
  wait_cell(copy,0,0,'$');
  assert(terminal_working_directory(path,sizeof path) && !strcmp(path,directory));
  terminal_bytes(false,"pwd > ~/terminal-cwd-copy\r");
  wait_file("/home/agenticos/terminal-cwd-copy","/home/agenticos/操作 測試\n");

  const struct Window *window = window_get(WIN_TERMINAL);
  struct TabStrip strip = terminal_tabs_layout(window->w-4);
  struct ControlRect first = tab_rect(strip,0);
  clear_selection(original);
  clipboard_clear();
  assert(linux_context_menu(window->x+2+first.x+10,window->y+36+first.y+10,WIDTH,HEIGHT));
  assert(terminal_current(false) == original);
  key(KEY_DOWN);
  key(KEY_ENTER);
  assert(window_focus() == WIN_FILES);
  uint64_t deadline = hal.millis()+4000;
  while (!files_can_transfer(FILE_NEW_FILE) && hal.millis() < deadline) pump_files();
  files_transfer(FILE_NEW_FILE);
  char *name = files_editor();
  assert(name);
  strcpy(name,"file-view-proof");
  files_accept();
  const char *proof = "/home/agenticos/操作 測試/file-view-proof";
  deadline = hal.millis()+4000;
  while (access(proof,F_OK) && hal.millis() < deadline) pump_files();
  assert(!unlink(proof));
  window_close(WIN_FILES);

  assert(!rmdir(directory));
  assert(!terminal_working_directory(path,sizeof path));
  terminal_directory_action(true);
  assert(tab_count == 2 && original->input_notice == T_terminal_directory_unavailable);
  control(KEY_T,true);
  wait_cell(terminal_current(false),0,0,'$');
  assert(terminal_working_directory(path,sizeof path) && !strcmp(path,"/home/agenticos"));
  const char opaque[] = "/home/agenticos/folder-\xff";
  const struct passwd *account = getpwnam("agenticos");
  assert(account && !mkdir(opaque,0700) && !chown(opaque,account->pw_uid,account->pw_gid));
  terminal_open_directory(opaque);
  wait_cell(terminal_current(false),0,0,'$');
  assert(terminal_working_directory(path,sizeof path) && !strcmp(path,opaque));
  check_terminal_cli("--terminal-directory",true,"\"path_hex\":\"2f686f6d652f6167656e7469636f732f666f6c6465722dff\"");
  window_close(WIN_TERMINAL);
  assert(!terminal_working_directory(path,sizeof path));
  assert(!rmdir(opaque));
  puts("終端機工作目錄、同目錄分頁、檔案管理器和 CLI 權限邊界均通過。");
}

static void check_tab_order(void) {
  desktop_open_start();
  window_open(WIN_TERMINAL);
  terminal_open(false,NULL);
  struct Terminal *first = terminal_current(false);
  wait_cell(first,0,0,'$');
  control(KEY_T,true);
  struct Terminal *left = terminal_current(false);
  wait_cell(left,0,0,'$');
  split_pane(false);
  struct Terminal *right = terminal_current(false);
  assert(first != left && right != left && tab_count == 2);
  wait_cell(right,0,0,'$');
  pid_t pid = right->child;
  strcpy(tabs[1].title,"開發環境");
  char id[16];
  snprintf(id,sizeof id,"%u",tabs[1].serial);
  terminal_bytes(false,"marker=preserved\r");
  control(KEY_PAGEUP,true);
  assert(active_tab == 0 && terminal_current(false) == right && tabs[0].panes[0] == left);
  assert(!strcmp(tabs[0].title,"開發環境") && tabs[1].panes[0] == first);
  control(KEY_PAGEUP,true);
  assert(active_tab == 0 && !recently_closed_count);
  check_terminal_cli_args("--terminal-tabs","move-left",id,true,1,NULL);
  check_terminal_cli_args("--terminal-tabs","move-right",id,false,1,NULL);
  check_terminal_cli_args("--terminal-tabs","move-right","4294967295",true,1,NULL);
  assert(active_tab == 0 && terminal_current(false) == right);
  control(KEY_PAGEDOWN,false);
  assert(active_tab == 1 && terminal_current(false) == first);
  right->unread = true;
  check_terminal_cli_args("--terminal-tabs","move-right",id,true,0,NULL);
  assert(active_tab == 0 && terminal_current(false) == first && right->unread);
  assert(tabs[1].panes[1] == right && tabs[1].focus == 1 && right->child == pid);
  check_terminal_cli("--terminal-tabs",true,"\"title\":\"開發環境\",\"active\":false,\"panes\":2");
  control(KEY_PAGEDOWN,true);
  assert(active_tab == 1 && terminal_current(false) == first);
  control(KEY_PAGEUP,false);
  assert(terminal_current(false) == right && !right->unread);
  const struct Window *window = window_get(WIN_TERMINAL);
  for (unsigned language = 0; language < 4; ++language) {
    desktop_set_language(language);
    for (int source = 0; source < 2; ++source) {
      assert(active_tab == source);
      struct TabStrip strip = terminal_tabs_layout(window->w-4);
      struct ControlRect tab = tab_rect(strip,active_tab-strip.first);
      int x = window->x+2+tab.x+10, y = window->y+36+tab.y+10;
      assert(linux_context_menu(x,y,WIDTH,HEIGHT));
      render(NULL);
      if (language == 1) {
        // 分頁選單共 14 列，貼近下緣時會整體上移。
        int top = bound(y,2,HEIGHT-14*36-12-2);
        assert(linux_surface_tap(x+18,top+6+(12-source)*36+18,WIDTH,HEIGHT));
      } else {
        key(KEY_UP); // 重新命名
        key(KEY_UP); // 略過已碰到邊界的方向
        key(KEY_ENTER);
      }
      assert(!linux_context_menu_active() && active_tab == 1-source);
      assert(terminal_current(false) == right && tabs[active_tab].panes[0] == left);
      assert(!strcmp(tabs[active_tab].title,"開發環境") && right->child == pid);
    }
  }
  desktop_set_language(1);
  assert(active_tab == 0 && terminal_current(false) == right);
  struct Terminal *third = append_tab();
  assert(third);
  select_tab(1);
  for (int repeat = 0; repeat < 2; ++repeat) {
    check_terminal_cli_request("--terminal-tabs","move-to",id,"3",true,0,NULL);
    assert(tabs[2].panes[1] == right && tabs[1].panes[0] == third && tabs[0].panes[0] == first);
    assert(active_tab == 0 && terminal_current(false) == first);
  }
  char single[16];
  snprintf(single,sizeof single,"%u",tabs[0].serial);
  check_terminal_cli_output("--terminal-tabs","focus",id,"keep","--json",true,0,"\"outcome\":\"acknowledged\"");
  assert(active_tab==2 && terminal_current(false)==right);
  check_terminal_cli_output("--terminal-tabs","focus",single,"2","--json",true,0,"\"outcome\":\"pane_not_found\"");
  check_terminal_cli_output("--terminal-tabs","focus","4294967295","1","--json",true,0,"\"outcome\":\"tab_not_found\"");
  check_terminal_cli_output("--terminal-tabs","focus",id,"1","--json",false,0,"\"outcome\":\"rejected\"");
  check_terminal_cli_request("--terminal-tabs","focus",id,"3",true,1,NULL);
  assert(active_tab==2 && terminal_current(false)==right);
  assert(!terminal_pane_action(TERMINAL_PANE_ZOOM,0));
  check_terminal_cli_request("--terminal-tabs","focus",id,"1",true,0,NULL);
  assert(terminal_current(false)==left && terminal_pane_zoomed());
  check_terminal_cli_request("--terminal-tabs","focus",id,"2",true,0,NULL);
  assert(terminal_current(false)==right && right->child==pid && terminal_pane_zoomed());
  assert(!terminal_pane_action(TERMINAL_PANE_RESTORE,0));
  control(KEY_1,true);
  assert(active_tab==0 && terminal_current(false)==first);
  control(KEY_8,true);
  assert(active_tab==0);
  control(KEY_TAB,true);
  assert(active_tab==2 && terminal_current(false)==right);
  control(KEY_TAB,false);
  assert(active_tab==0 && terminal_current(false)==first);
  control(KEY_TAB,false);
  assert(active_tab==1 && terminal_current(false)==third);
  control(KEY_9,true);
  assert(active_tab==2 && terminal_current(false)==right);
  check_terminal_cli_output("--terminal-tabs","focus","next","2","--json",true,0,"\"outcome\":\"pane_not_found\"");
  assert(active_tab==2 && terminal_current(false)==right);
  check_terminal_cli_request("--terminal-tabs","focus","next","keep",true,0,NULL);
  assert(active_tab==0 && terminal_current(false)==first);
  check_terminal_cli_request("--terminal-tabs","focus","previous","keep",true,0,NULL);
  assert(active_tab==2 && terminal_current(false)==right && right->child==pid);
  check_terminal_cli_request("--terminal-tabs","focus","first","keep",true,0,NULL);
  assert(active_tab==0);
  check_terminal_cli_output("--terminal-tabs","focus","last","1","--json",true,0,"\"tab_id\":\"last\"");
  assert(active_tab==2 && terminal_current(false)==left);
  check_terminal_cli_request("--terminal-tabs","focus","last","2",true,0,NULL);
  assert(terminal_current(false)==right);
  check_terminal_cli_request("--terminal-tabs","focus","first","keep",true,0,NULL);
  assert(active_tab==0);
  control(KEY_3,true);
  assert(active_tab==2 && terminal_current(false)==right);
  terminal_rename_open();
  check_terminal_cli_output("--terminal-tabs","focus",single,"keep","--json",true,0,"\"outcome\":\"rejected\"");
  assert(terminal_rename_editor() && active_tab==2);
  terminal_rename_cancel();
  control(KEY_1,true);
  assert(active_tab==0 && terminal_current(false)==first);
  char receipt[128];
  snprintf(receipt,sizeof receipt,"{\"tab_id\":%s,\"position\":3,\"outcome\":\"acknowledged\"}",id);
  check_terminal_cli_output("--terminal-tabs","move-to",id,"3","--json",true,0,receipt);
  check_terminal_cli_output("--terminal-tabs","move-to",id,"4","--json",true,0,"\"outcome\":\"position_out_of_range\"");
  check_terminal_cli_output("--terminal-tabs","move-to","4294967295","1","--json",true,0,"\"outcome\":\"tab_not_found\"");
  check_terminal_cli_output("--terminal-tabs","move-to",id,"1","--json",false,0,"\"outcome\":\"rejected\"");
  check_terminal_cli_output("--terminal-tabs","move-to",id,"1","--bad",true,1,NULL);
  check_terminal_cli_request("--terminal-tabs","move-to",id,"4",true,1,NULL);
  check_terminal_cli_request("--terminal-tabs","move-to",id,"0",true,1,NULL);
  check_terminal_cli_request("--terminal-tabs","move-to",id,"1",false,1,NULL);
  assert(tabs[2].panes[1] == right && active_tab == 0);
  select_tab(2);
  check_terminal_cli_request("--terminal-tabs","move-to",id,"1",true,0,NULL);
  assert(active_tab == 0 && terminal_current(false) == right && tabs[1].panes[0] == first);
  assert(tabs[2].panes[0] == third && tabs[0].panes[0] == left);
  retire_pane(tabs[--tab_count].panes[0]);
  terminal_bytes(false,"echo \"$marker\" > /tmp/order-result\r");
  wait_file("/tmp/order-result","preserved\n");
  assert(!unlink("/tmp/order-result"));
  assert(right->child == pid && tab_count == 2 && !recently_closed_count);
  window_close(WIN_TERMINAL);
  puts("四語右鍵選單、鍵盤及 CLI 分頁排序、分割窗格、焦點、未讀狀態與原 Shell 輸入驗證通過。");
}

static void check_tab_names(void) {
  desktop_open_start();
  check_terminal_cli("--terminal-tabs",true,"[]");
  window_open(WIN_TERMINAL);
  terminal_open(false,NULL);
  struct Terminal *first = terminal_current(false);
  wait_cell(first,0,0,'$');
  pid_t original = first->child;
  control(KEY_R,true);
  assert(terminal_rename_editor() && !*terminal_rename_editor());
  render(NULL);
  clipboard_copy("維運 🌊\n第二行");
  const struct Window *window = window_get(WIN_TERMINAL);
  struct ControlRect field = rename_bar(window->w-4).field;
  assert(linux_context_menu(window->x+2+field.x+7,window->y+36+field.y+10,WIDTH,HEIGHT));
  key(KEY_DOWN);
  key(KEY_ENTER);
  assert(!strcmp(terminal_rename_editor(),"維運 🌊"));
  on_key(KEY_ENTER,true);
  on_key(KEY_ENTER,true);
  on_key(KEY_ENTER,false);
  assert(first->child == original && !terminal_rename_editor() && !strcmp(tabs[0].title,"維運 🌊"));
  for (int i = 0; i < 4; ++i) wait_io();
  assert(first->screen.line == 0);
  check_terminal_cli("--terminal-tabs",true,"\"title\":\"維運 🌊\",\"active\":true,\"panes\":1");
  check_terminal_cli("--terminal-tabs",false,NULL);

  control(KEY_R,true);
  memset(terminal_rename_editor(),'x',TAB_TITLE_BYTES);
  terminal_rename_editor()[TAB_TITLE_BYTES] = 0;
  key(KEY_ENTER);
  assert(rename_tab.error == T_terminal_tab_name_limit && terminal_rename_editor());
  key(KEY_ESCAPE);
  assert(!terminal_rename_editor() && !strcmp(tabs[0].title,"維運 🌊"));

  control(KEY_T,true);
  assert(tab_count == 2 && active_tab == 1);
  struct Terminal *second = terminal_current(false);
  wait_cell(second,0,0,'$');
  control(KEY_R,true);
  desktop_set_language(2);
  desktop_select_input(1);
  on_key(KEY_H,true); on_key(KEY_H,false);
  on_key(KEY_A,true); on_key(KEY_A,false);
  key(KEY_ENTER);
  assert(terminal_rename_editor() && !strcmp(terminal_rename_editor(),"は"));
  key(KEY_ENTER);
  assert(!strcmp(tabs[1].title,"は") && second->screen.line == 0);
  desktop_set_language(1);
  desktop_select_input(0);
  split_pane(false);
  assert(tabs[1].panes[1] && tabs[1].focus == 1);
  check_terminal_cli("--terminal-tabs",true,"\"title\":\"は\",\"active\":true,\"panes\":2,\"active_pane\":2");

  struct ControlRect tab = tab_rect(terminal_tabs_layout(window->w-4),0);
  assert(linux_context_menu(window->x+2+tab.x+10,window->y+36+tab.y+10,WIDTH,HEIGHT));
  key(KEY_UP);
  key(KEY_ENTER);
  assert(terminal_rename_editor() && active_tab == 0);
  for (int i = 0; *terminal_rename_editor() && i < TAB_TITLE_BYTES; ++i) {
    on_key(KEY_BACKSPACE,true);
    on_key(KEY_BACKSPACE,false);
  }
  assert(!*terminal_rename_editor());
  key(KEY_ENTER);
  assert(!*tabs[0].title && !strcmp(tabs[1].title,"は"));
  check_terminal_cli("--terminal-tabs",true,"\"title\":null,\"active\":true");
  window_close(WIN_TERMINAL);
  check_terminal_cli("--terminal-tabs",true,"[]");
  puts("終端機分頁重命名、輸入法、預設名稱、PTY 隔離與 CLI 查詢通過。");
}

static void pump_layout(void) {
  struct pollfd events[DESKTOP_OPEN_FDS+TERMINAL_POLL_FDS];
  desktop_open_waiters(events);
  size_t count = terminal_waiters(events+DESKTOP_OPEN_FDS);
  assert(poll(events,DESKTOP_OPEN_FDS+count,20) >= 0 || errno == EINTR);
  desktop_open_poll(events,hal.millis(),true);
  terminal_poll(events+DESKTOP_OPEN_FDS,count,hal.millis());
}

static void wait_layout(void) {
  uint64_t deadline = hal.millis()+4000;
  while (!terminal_layout_available() && hal.millis() < deadline) pump_layout();
  assert(terminal_layout_available());
}

static void wait_directory(const char *expected) {
  char path[PATH_MAX];
  uint64_t deadline = hal.millis()+4000;
  do {
    if (terminal_working_directory(path,sizeof path) && !strcmp(path,expected)) return;
    wait_io();
  } while (hal.millis() < deadline);
  assert(!"工作資料夾未就緒");
}

static void check_reopen_tabs(void) {
  desktop_open_start();
  const struct passwd *user = getpwnam("agenticos");
  assert(user && user->pw_uid);
  const char opaque[] = "/home/agenticos/reopen-\xff";
  const char second[] = "/home/agenticos/reopen-second";
  assert(!mkdir(opaque,0700) && !chown(opaque,user->pw_uid,user->pw_gid));
  assert(!mkdir(second,0700) && !chown(second,user->pw_uid,user->pw_gid));
  terminal_open_directory(user->pw_dir);
  wait_directory("/home/agenticos");
  terminal_open_directory(second);
  wait_directory(second);
  strcpy(tabs[1].title,"紀錄");
  terminal_open_directory(opaque);
  wait_directory(opaque);
  strcpy(tabs[2].title,"分割工作");
  split_pane(true);
  wait_directory(opaque);
  tabs[2].split_at = 645;
  tabs[2].panes[0]->font_step = -1;
  tabs[2].panes[1]->font_step = 2;
  const pid_t original = tabs[2].panes[1]->child;
  feed_text(tabs[2].panes[1],"SUITE-OUTPUT-NOT-RESTORED");
  close_tab(1);
  close_tab(1);
  assert(tab_count == 1 && recently_closed_count == 2);
  check_terminal_cli_args("--terminal-tabs","--status-json",NULL,true,0,"\"recently_closed\":2");
  check_terminal_cli_args("--terminal-tabs","reopen",NULL,false,1,NULL);
  assert(tab_count == 1 && recently_closed_count == 2);
  const struct Window *window = window_get(WIN_TERMINAL);
  struct ControlRect reopen = reopen_tab_button(terminal_tab_right(window->w-4));
  assert(reopen.w);
  render(getenv("AOS_TERMINAL_REOPEN_SCREENSHOT"));
  assert(linux_surface_tap(window->x+2+reopen.x+12,window->y+36+reopen.y+10,WIDTH,HEIGHT));
  assert(tab_count == 2 && active_tab == 1 && recently_closed_count == 1 && !strcmp(tabs[1].title,"分割工作"));
  assert(tabs[1].focus == 1 && tabs[1].below && tabs[1].split_at == 645);
  assert(tabs[1].panes[0]->font_step == -1 && tabs[1].panes[1]->font_step == 2);
  assert(tabs[1].panes[1]->child != original);
  wait_directory(opaque);
  const uint64_t deadline = hal.millis()+4000;
  while (terminal_reap_pending() && hal.millis() < deadline) wait_io();
  assert(!terminal_reap_pending() && kill(original,0) < 0 && errno == ESRCH);
  char contents[COLS*4+2];
  assert(copy_cells(tabs[1].panes[1],0,COLS,contents,sizeof contents,false,true));
  assert(!strstr(contents,"SUITE-OUTPUT-NOT-RESTORED"));
  while (tab_count < TERMINAL_TABS) assert(append_tab());
  check_terminal_cli_args("--terminal-tabs","reopen",NULL,true,1,NULL);
  assert(recently_closed_count == 1);
  while (tab_count > 2) retire_pane(tabs[--tab_count].panes[0]);
  select_tab(1);
  assert(!rmdir(second));
  check_terminal_cli_args("--terminal-tabs","reopen",NULL,true,0,NULL);
  assert(tab_count == 3 && active_tab == 2 && !recently_closed_count && !strcmp(tabs[2].title,"紀錄"));
  wait_directory("/home/agenticos");
  close_tab(2);
  linux_surface_key(KEY_LEFT_CTRL,true);
  linux_surface_key(KEY_LEFT_ALT,true);
  key(KEY_T);
  linux_surface_key(KEY_LEFT_ALT,false);
  linux_surface_key(KEY_LEFT_CTRL,false);
  assert(tab_count == 3 && !recently_closed_count && !strcmp(tabs[2].title,"紀錄"));
  close_tab(2);
  window_close(WIN_TERMINAL);
  check_terminal_cli_args("--terminal-tabs","--status-json",NULL,true,0,"\"recently_closed\":0");
  puts("終端機重新開啟分頁通過滑鼠、鍵盤、CLI、工作資料夾與安全鎖定驗證。");
}

static void check_layout(void) {
  desktop_open_start();
  const struct passwd *user = getpwnam("agenticos");
  assert(user && user->pw_uid);
  const char opaque[] = "/home/agenticos/layout-\xff";
  const char vanished[] = "/home/agenticos/layout-vanished";
  assert(!mkdir(opaque,0700) && !chown(opaque,user->pw_uid,user->pw_gid));
  assert(!mkdir(vanished,0700) && !chown(vanished,user->pw_uid,user->pw_gid));
  check_terminal_cli_args("--terminal-layout","show","--json",true,0,"null");
  check_terminal_cli_args("--terminal-layout","open","--ui",true,0,"m");
  terminal_open_directory(opaque);
  struct Terminal *original = terminal_current(false);
  wait_cell(original,0,0,'$');
  strcpy(tabs[0].title,"維運配置 🌊");
  split_pane(true);
  struct Terminal *bottom = terminal_current(false);
  wait_cell(bottom,0,0,'$');
  tabs[0].split_at = 645;
  original->font_step = -1;
  bottom->font_step = 2;
  terminal_open_directory(vanished);
  wait_cell(terminal_current(false),0,0,'$');
  strcpy(tabs[1].title,"診斷");
  select_tab(0);
  feed_text(bottom,"NOT-A-LAYOUT-FIELD");
  unsigned char data[TERMINAL_LAYOUT_LIMIT];
  size_t size = terminal_layout_snapshot(data,sizeof data);
  assert(size > 6 && !memmem(data,size,"NOT-A-LAYOUT-FIELD",18));
  assert(terminal_layout_restore(data,size-1) == 6 && tab_count == 2);

  const struct Window *window = window_get(WIN_TERMINAL);
  struct ControlRect tab = tab_rect(terminal_tabs_layout(window->w-4),0);
  assert(linux_context_menu(window->x+2+tab.x+12,window->y+36+tab.y+10,WIDTH,HEIGHT));
  key(KEY_UP);              /* 重新命名分頁 */
  key(KEY_UP);              /* 向右移，首個分頁無法向左移 */
  key(KEY_UP);              /* 開啟配置 */
  key(KEY_UP);              /* 儲存配置 */
  key(KEY_ENTER);
  wait_layout();
  assert(bottom->input_notice == T_terminal_layout_saved);
  check_terminal_cli_args("--terminal-layout","show","--json",true,0,"\"path_hex\":\"2f686f6d652f6167656e7469636f732f6c61796f75742dff\"");
  check_terminal_cli_args("--terminal-layout","show","--summary-json",true,0,"\"title\":\"維運配置 🌊\",\"active_pane\":2,\"split\":\"rows\",\"split_ratio\":645");
  check_terminal_cli_args("--terminal-layout","save",NULL,false,1,NULL);
  assert(!rmdir(vanished));
  pid_t original_pid = original->child;
  terminal_layout_action(false);
  wait_layout();
  assert(tab_count == 4 && active_tab == 2 && terminal_current(false)->input_notice == T_terminal_layout_opened);
  assert(tabs[0].panes[0] == original && original->child == original_pid);
  assert(tabs[2].below && tabs[2].split_at == 645 && !strcmp(tabs[2].title,"維運配置 🌊"));
  assert(tabs[2].focus == 1 && tabs[2].panes[0]->font_step == -1 && tabs[2].panes[1]->font_step == 2);
  assert(tabs[2].panes[0]->child != original_pid);
  char path[PATH_MAX] = {0};
  uint64_t deadline = hal.millis()+4000;
  while (!terminal_working_directory(path,sizeof path) && hal.millis() < deadline) wait_io();
  assert(!strcmp(path,opaque));
  select_tab(3);
  path[0] = 0;
  deadline = hal.millis()+4000;
  while (!terminal_working_directory(path,sizeof path) && hal.millis() < deadline) wait_io();
  assert(!strcmp(path,"/home/agenticos"));
  while (tab_count < 7) open_tab();
  check_terminal_cli_args("--terminal-layout","open",NULL,true,1,NULL);
  assert(tab_count == 7 && tabs[0].panes[0] == original);
  window_close(WIN_TERMINAL);
  check_terminal_cli_args("--terminal-layout","open",NULL,true,0,"已開啟終端機配置");
  assert(tab_count == 2 && active_tab == 0 && tabs[0].focus == 1);
  render(getenv("AOS_TERMINAL_LAYOUT_SCREENSHOT"));
  window_close(WIN_TERMINAL);
  puts("終端機配置通過 GUI 與 CLI 儲存開啟、附加分頁、非 UTF-8 路徑、目錄失效回退、焦點、分割比例與字級驗證。");
}

static void pump_transcript(void) {
  struct pollfd waiters[TERMINAL_POLL_FDS+1] = {{.fd=file_picker_fd(),.events=POLLIN}};
  size_t count = terminal_waiters(waiters+1);
  int ready = poll(waiters,count+1,20);
  terminal_poll(ready >= 0 ? waiters+1 : NULL,count,hal.millis());
  file_picker_poll();
}

static void finish_transcript(struct Terminal *tty, const char *path, const char *expected) {
  uint64_t deadline = hal.millis()+4000;
  while (file_picker_fd() >= 0 || file_picker_reap_pending()) {
    assert(hal.millis() < deadline);
    pump_transcript();
  }
  file_picker_submit();
  while (window_get(WIN_FILE_PICKER)->open || transcript.child) {
    assert(hal.millis() < deadline);
    pump_transcript();
  }
  assert(tty->export_notice == T_text_saved && !transcript.text);
  struct stat meta;
  const struct passwd *account = getpwnam("agenticos");
  assert(account && !stat(path,&meta) && meta.st_uid == account->pw_uid);
  assert((meta.st_mode & 0777) == 0600);
  FILE *file = fopen(path,"r");
  assert(file);
  char content[128] = {0};
  assert(fread(content,1,sizeof content-1,file) == strlen(expected));
  assert(!fclose(file) && !strcmp(content,expected));
}

static void check_transcript(void) {
  window_open(WIN_TERMINAL);
  struct Terminal *tty = append_tab();
  assert(tty);
  tty->cols = 12;
  tty->rows = 8;
  tty->screen.cells = calloc(ROWS,sizeof *tty->screen.cells);
  assert(tty->screen.cells);
  int first = ROWS+3;
  tty->screen.first = tty->screen.anchor = tty->screen.line = first;
  feed_text(tty,"abcdefghij中X\r\n\033[8mx\033[28mY\r\nEND");
  assert(tty->ended && terminal_can_export(false));
  control(KEY_S,true);
  assert(window_focus() == WIN_FILE_PICKER);
  feed_text(tty,"\r\nLATE");
  char full[PATH_MAX], selection[PATH_MAX];
  snprintf(full,sizeof full,"/home/agenticos/terminal-%u.txt",tty->serial);
  snprintf(selection,sizeof selection,"/home/agenticos/terminal-%u-selection.txt",tty->serial);
  finish_transcript(tty,full,"abcdefghij中X\n Y\nEND\n");

  tty->screen.selection_start = (int64_t)first*COLS+9;
  tty->screen.selection_end = (int64_t)(first+1)*COLS+1;
  assert(terminal_can_export(true));
  linux_surface_key(KEY_LEFT_SUPER,true);
  linux_surface_key(KEY_LEFT_SHIFT,true);
  key(KEY_S);
  linux_surface_key(KEY_LEFT_SHIFT,false);
  linux_surface_key(KEY_LEFT_SUPER,false);
  assert(window_focus() == WIN_FILE_PICKER && transcript.text);
  window_close(WIN_FILE_PICKER);
  wait_io();
  assert(!transcript.text && access(selection,F_OK) < 0);
  const struct Window *window = window_get(WIN_TERMINAL);
  assert(linux_context_menu(window->x+26,window->y+TERMINAL_CONTENT_TOP+46,WIDTH,HEIGHT));
  key(KEY_UP);
  key(KEY_UP);
  key(KEY_UP);
  key(KEY_ENTER);
  finish_transcript(tty,selection,"j中X");

  struct ControlRect button = export_button(window->w-4);
  assert(linux_surface_tap(window->x+2+button.x+10,window->y+36+button.y+10,WIDTH,HEIGHT));
  assert(window_focus() == WIN_FILE_PICKER);
  export_picked(full,NULL);
  window_close(WIN_FILE_PICKER);
  uint64_t deadline = hal.millis()+4000;
  while (transcript.child) {
    assert(hal.millis() < deadline);
    pump_transcript();
  }
  assert(tty->export_notice == T_files_exists);
  assert(!unlink(full) && !unlink(selection));

  int last = first+ROWS-1;
  tty->screen.line = last;
  tty->screen.anchor = last-tty->rows+1;
  memset(tty->screen.wrapped,0,sizeof tty->screen.wrapped);
  for (int row = 0; row < ROWS; ++row) {
    if (tty->screen.styles) memset(tty->screen.styles[row],0,sizeof tty->screen.styles[row]);
    for (int col = 0; col < COLS; ++col) tty->screen.cells[row][col] = 0x1f30a;
  }
  terminal_export(false);
  assert(transcript.length == ROWS*(COLS*4+1));
  export_picked(full,NULL);
  int socket_buffer = 4096;
  assert(!setsockopt(transcript.stream,SOL_SOCKET,SO_SNDBUF,&socket_buffer,sizeof socket_buffer));
  window_close(WIN_FILE_PICKER);
  poll_transcript(POLLIN | POLLOUT);
  assert(transcript.sent > 0 && transcript.sent < transcript.length);
  deadline = hal.millis()+5000;
  while (transcript.child) {
    assert(hal.millis() < deadline);
    pump_transcript();
  }
  struct stat meta;
  assert(tty->export_notice == T_text_saved && !stat(full,&meta) && meta.st_size == ROWS*(COLS*4+1));
  assert(!unlink(full));
  window_close(WIN_TERMINAL);
  puts("終端機匯出通過，保留折行與 UTF-8、固定當下內容、取消及同名保護均正確。");
}

static void check_split_panes(void) {
  window_open(WIN_TERMINAL);
  terminal_open(false,NULL);
  struct Terminal *left = terminal_current(false);
  assert(left && tab_count == 1);
  wait_cell(left,0,0,'$');
  terminal_bytes(false,"mkdir -p pane-smoke && cd pane-smoke; pane_value=left; pwd > ../pane-left-path\r");
  wait_file("/home/agenticos/pane-left-path","/home/agenticos/pane-smoke\n");
  control(KEY_M,true);
  assert(terminal_mark_is_manual());
  const struct Window *window = window_get(WIN_TERMINAL);
  render(NULL);
  int width = window->w-4, height = window->h-40;
  int x = window->x+2, y = window->y+36;

  alt_key(KEY_EQUAL,true);
  struct Terminal *right = terminal_current(false);
  assert(right && right != left && tab_count == 1 && !tabs[0].below);
  assert(!terminal_mark_is_manual());
  const pid_t left_pid = left->child, right_pid = right->child;
  assert(left_pid > 0 && right_pid > 0 && left_pid != right_pid && left->master != right->master);
  wait_cell(right,0,0,'$');
  terminal_bytes(false,"pwd > ../pane-right-path; test -z \"$pane_value\" && echo independent > ../pane-right-env\r");
  wait_file("/home/agenticos/pane-right-path","/home/agenticos/pane-smoke\n");
  wait_file("/home/agenticos/pane-right-env","independent\n");
  struct pollfd events[TERMINAL_POLL_FDS];
  assert(terminal_waiters(events) == 2);
  assert(events[0].fd == left->master && events[1].fd == right->master);
  control(KEY_T,true);
  assert(tab_count == 2 && terminal_current(false) != right && terminal_waiters(events) == 3);
  control(KEY_W,true);
  assert(tab_count == 1 && terminal_current(false) == right && terminal_waiters(events) == 2);

  terminal_bytes(false,"printf '\\033[2J\\033[H%s\\n' '右側結果'\r");
  wait_cell(right,0,0,0x53f3);
  alt_key(KEY_LEFT,false);
  assert(terminal_current(false) == left);
  terminal_bytes(false,"echo \"$pane_value\" > ../pane-left-env; printf '\\033[2J\\033[H%s\\n' '左側結果'\r");
  wait_file("/home/agenticos/pane-left-env","left\n");
  wait_cell(left,0,0,0x5de6);
  render(getenv("AOS_TERMINAL_PANES_SCREENSHOT"));
  struct PaneLayout layout = pane_layout(&tabs[0],width,height);
  assert(layout.divider.w == DIVIDER_WIDTH && layout.area[1].x > layout.area[0].w);
  struct winsize first, second;
  assert(!ioctl(left->master,TIOCGWINSZ,&first) && !ioctl(right->master,TIOCGWINSZ,&second));
  assert(first.ws_row == second.ws_row && abs((int)first.ws_col-(int)second.ws_col) <= 1);

  int hit_x = x+layout.area[1].x+12, hit_y = y+layout.area[1].y+9;
  control(KEY_EQUAL,true);
  struct winsize zoomed;
  assert(!ioctl(left->master,TIOCGWINSZ,&zoomed));
  assert(left->font_step == 1 && zoomed.ws_col < first.ws_col && zoomed.ws_row < first.ws_row);
  assert(!right->font_step && right->cols == second.ws_col && left->child == left_pid);

  linux_surface_key(KEY_LEFT_CTRL,true);
  linux_window_scroll(hit_x,hit_y,-3);
  linux_surface_key(KEY_LEFT_CTRL,false);
  assert(right->font_step == 1 && right->child == right_pid && terminal_current(false) == left);
  assert(linux_surface_tap(hit_x,hit_y,WIDTH,HEIGHT) && terminal_current(false) == right);
  int selection_end = hit_x+8*terminal_font(right)->width;
  assert(linux_window_motion(selection_end,hit_y,true,WIDTH,HEIGHT));
  assert(linux_window_motion(selection_end,hit_y,false,WIDTH,HEIGHT));
  control(KEY_COPY,false);
  char copied[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(copied) && !strcmp(copied,"右側結果"));
  render(getenv("AOS_TERMINAL_FONT_SCREENSHOT"));

  struct ControlRect size_button = font_button(width);
  assert(size_button.w && linux_surface_tap(x+size_button.x+15,y+size_button.y+10,WIDTH,HEIGHT));
  key(KEY_DOWN);
  key(KEY_DOWN);
  key(KEY_ENTER);
  assert(!right->font_step && left->font_step == 1);
  control(KEY_KP_PLUS,false);
  assert(right->font_step == 1);
  for (int i = 0; i <= MAX_FONT_STEP; ++i) control(KEY_KP_PLUS,false);
  assert(right->font_step == MAX_FONT_STEP && !terminal_font_can(TERMINAL_FONT_LARGER));
  for (int i = MIN_FONT_STEP; i <= MAX_FONT_STEP; ++i) control(KEY_KP_MINUS,false);
  assert(right->font_step == MIN_FONT_STEP && !terminal_font_can(TERMINAL_FONT_SMALLER));
  control(KEY_KP_0,false);
  assert(!right->font_step);

  int left_x = x+layout.area[0].x+32;
  assert(linux_context_menu(left_x,hit_y,WIDTH,HEIGHT));
  assert(terminal_current(false) == left && !terminal_has_selection());
  key(KEY_UP);
  key(KEY_UP);
  key(KEY_UP);
  key(KEY_UP);
  key(KEY_ENTER);
  key(KEY_DOWN);
  key(KEY_ENTER);
  assert(!left->font_step && !right->font_step);

  assert(linux_surface_tap(hit_x,hit_y,WIDTH,HEIGHT) && terminal_current(false) == right);
  assert(linux_window_motion(hit_x+8*CELL_W,hit_y,true,WIDTH,HEIGHT));
  assert(linux_window_motion(hit_x+8*CELL_W,hit_y,false,WIDTH,HEIGHT));
  control(KEY_COPY,false);
  assert(clipboard_paste(copied) && !strcmp(copied,"右側結果"));
  control(KEY_F,true);
  set_query(right,"右側結果");
  assert(right->find->count == 1 && !left->find);
  key(KEY_ESCAPE);

  int divide_x=x+layout.divider.x+DIVIDER_WIDTH/2, divide_y=y+layout.divider.y+20;
  assert(linux_surface_tap(divide_x,divide_y,WIDTH,HEIGHT) && tabs[0].dragging);
  assert(linux_window_motion(divide_x+80,divide_y,true,WIDTH,HEIGHT));
  assert(linux_window_motion(divide_x+80,divide_y,false,WIDTH,HEIGHT));
  render(NULL);
  assert(!tabs[0].dragging && pane_layout(&tabs[0],width,height).divider.x > layout.divider.x);
  struct winsize larger, smaller;
  assert(!ioctl(left->master,TIOCGWINSZ,&larger) && !ioctl(right->master,TIOCGWINSZ,&smaller));
  assert(larger.ws_col > first.ws_col && smaller.ws_col < second.ws_col);

  struct PaneTools tools = pane_tools(width);
  assert(linux_surface_tap(x+tools.rows.x+8,y+tools.rows.y+8,WIDTH,HEIGHT));
  assert(tabs[0].below && left->child == left_pid && right->child == right_pid);
  render(getenv("AOS_TERMINAL_STACKED_SCREENSHOT"));
  assert(pane_layout(&tabs[0],width,height).divider.h == DIVIDER_WIDTH);
  struct winsize top, bottom;
  assert(!ioctl(left->master,TIOCGWINSZ,&top) && !ioctl(right->master,TIOCGWINSZ,&bottom));
  assert(top.ws_col == bottom.ws_col && top.ws_row < first.ws_row && bottom.ws_row < second.ws_row);
  struct PaneLayout compact = pane_layout(&tabs[0],width,TERMINAL_CONTENT_TOP+100);
  assert(!compact.divider.w && !compact.area[0].w && compact.area[1].w == width);
  alt_key(KEY_UP,false);
  assert(terminal_current(false) == left);
  alt_key(KEY_W,true);
  assert(tab_count == 1 && terminal_current(false) == right && !tabs[0].panes[1]);
  render(NULL);
  assert(!ioctl(right->master,TIOCGWINSZ,&larger) && larger.ws_row == second.ws_row);
  terminal_bytes(false,"echo present > ../pane-survivor\r");
  wait_file("/home/agenticos/pane-survivor","present\n");
  window_close(WIN_TERMINAL);
  uint64_t until = hal.millis()+4000;
  while (terminal_reap_pending() && hal.millis() < until) wait_io();
  assert(!terminal_reap_pending() && !terminal_waiters(events));
  assert(kill(left_pid,0) < 0 && errno == ESRCH);
  assert(kill(right_pid,0) < 0 && errno == ESRCH);
  puts("終端機窗格通過獨立 PTY、同目錄、觸控焦點、搜尋、剪貼簿、分隔線調整、方向切換及程序回收。");
}

static void pane_menu_choose(unsigned row) {
  const struct Window *window = window_get(WIN_TERMINAL);
  struct ControlRect more = pane_tools(window->w-4).actions;
  assert(more.w && linux_surface_tap(window->x+2+more.x+8,window->y+36+more.y+8,WIDTH,HEIGHT));
  assert(linux_context_menu_active());
  for (unsigned i=0; i<=row; ++i) key(KEY_DOWN);
  key(KEY_ENTER);
  assert(!linux_context_menu_active());
}

static void check_pane_actions(void) {
  desktop_open_start();
  window_open(WIN_TERMINAL);
  terminal_open(false,NULL);
  struct Terminal *left = terminal_current(false);
  wait_cell(left,0,0,'$');
  alt_key(KEY_EQUAL,true);
  struct Terminal *right = terminal_current(false);
  wait_cell(right,0,0,'$');
  pid_t left_pid = left->child, right_pid = right->child;
  int left_master = left->master, right_master = right->master;
  terminal_bytes(false,"mkdir -p pane-actions; cd pane-actions; pane_state=original; echo ready > ../pane-action-ready\r");
  wait_file("/home/agenticos/pane-action-ready","ready\n");
  tabs[0].split_at = 613;
  render(NULL);
  const struct Window *window = window_get(WIN_TERMINAL);
  int width = window->w-4, height = window->h-40, cols = right->cols;
  pane_menu_choose(0);
  render(NULL);
  struct PaneLayout enlarged = pane_layout(&tabs[0],width,height);
  assert(terminal_pane_zoomed() && enlarged.area[1].w == width && !enlarged.area[0].w && !enlarged.divider.w);
  assert(right->cols > cols && right->child == right_pid && right->master == right_master);
  check_terminal_cli_args("--terminal-panes","swap",NULL,false,1,NULL);
  assert(tabs[0].panes[1] == right);
  check_terminal_cli_args("--terminal-panes","swap",NULL,true,0,NULL);
  assert(tabs[0].panes[0] == right && terminal_current(false) == right && terminal_pane_zoomed());
  alt_key(KEY_Z,true);
  assert(!terminal_pane_zoomed() && tabs[0].split_at == 613 && terminal_current(false) == right);
  render(NULL);
  assert(pane_layout(&tabs[0],width,height).divider.w == DIVIDER_WIDTH);

  open_tab();
  struct Terminal *destination = terminal_current(false);
  wait_cell(destination,0,0,'$');
  const pid_t destination_pid = destination->child;
  char first[16], second[16];
  snprintf(first,sizeof first,"%u",tabs[0].serial);
  snprintf(second,sizeof second,"%u",tabs[1].serial);
  select_tab(0);
  check_terminal_cli_args("--terminal-panes","move",first,true,1,NULL);
  assert(active_tab == 0 && terminal_current(false) == right);
  while (tab_count < TERMINAL_TABS) assert(append_tab());
  select_tab(0);
  check_terminal_cli_args("--terminal-panes","move","new",true,1,NULL);
  assert(tab_count == TERMINAL_TABS && terminal_current(false) == right && right->child == right_pid);
  while (tab_count > 2) close_tab(tab_count-1);
  check_terminal_cli_args("--terminal-panes","move",second,true,0,NULL);
  assert(tab_count == 2 && active_tab == 1 && terminal_current(false) == right && terminal_pane_split());
  assert(tabs[0].panes[0] == left && !tabs[0].panes[1] && left->child == left_pid && left->master == left_master);
  assert(tabs[1].panes[0] == destination && destination->child == destination_pid);
  render(NULL);
  pane_menu_choose(2);
  assert(tab_count == 3 && active_tab == 2 && terminal_current(false) == right && !terminal_pane_split());
  assert(!tabs[1].panes[1] && tabs[1].panes[0] == destination && tabs[2].serial != tabs[0].serial && tabs[2].serial != tabs[1].serial);
  assert(right->child == right_pid && right->master == right_master);
  terminal_bytes(false,"printf '%s:%s\\n' \"$pane_state\" \"$PWD\" > ../pane-action-result\r");
  wait_file("/home/agenticos/pane-action-result","original:/home/agenticos/pane-actions\n");
  window_close(WIN_TERMINAL);
  uint64_t until = hal.millis()+4000;
  while (terminal_reap_pending() && hal.millis() < until) wait_io();
  assert(!terminal_reap_pending());
  puts("終端機窗格放大、還原、交換及跨分頁移動通過，Shell、PTY 與工作目錄均保留。");
}

/* 只使用測試網址，驗證終端程式定位換行及複製授權。 */
static void check_agent_links(void) {
  struct Terminal t={.agent=true,.cols=24,.rows=8,.master=-1};
  t.screen.cells=calloc(ROWS,sizeof t.screen.cells[0]);
  assert(t.screen.cells && !agent_pane);
  agent_pane=&t;
  const char *url="https://example.invalid/?a=1&b=22%2Fc#done";
  char actual[BROWSER_URL_LIMIT+1];
  feed_text(&t,"press c to copy it:\r\n\033[4;36mhttps://example.invalid/\r\n?a=1&b=22%2Fc#done\033[0m\r\n");
  assert(!t.screen.wrapped[1] && visible_link(&t,-1,-1,actual) && !strcmp(actual,url));
  assert(terminal_agent_link_at(12,7+1*CELL_H,false));
  assert(terminal_agent_link_at(12+8*CELL_W,7+2*CELL_H,false));
  assert(!terminal_agent_link_at(12,7+3*CELL_H,false));
  assert(!terminal_agent_link_at(11,7+1*CELL_H,false));
  assert(encoded_link_matches("aHR0cHM6Ly9leGFtcGxlLmludmFsaWQvP2E9MSZiPTIyJTJGYyNkb25l",url) && !encoded_link_matches("AAAA",url));
  assert(clipboard_copy("keep"));
  uint64_t old=clipboard_files.revision,history=clipboard_history_revision();
  feed_text(&t,"\033]52;c;aHR0cHM6Ly9leGFtcGxlLmludmFsaWQvP2E9MSZiPTIyJTJGYyNkb25l\007");
  assert(old==clipboard_files.revision);
  assert(terminal_agent_copy_shortcut());
  char text[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(text) && !strcmp(text,url));
  assert(history==clipboard_history_revision());
  feed_text(&t,"https://two.invalid/\r\n");
  assert(!terminal_agent_copy_shortcut() && !terminal_agent_copy_link(false));
  char path[PATH_MAX];
  feed_text(&t,"\033[2J\033[H\033[4;36m(sandbox:/home/agenticos\033[0m\r\n|    \033[4;36m/Pictures/a%20b.png)\033[0m");
  assert(visible_image(&t,12+3*CELL_W,7,path) && !strcmp(path,"/home/agenticos/Pictures/a b.png"));
  assert(terminal_agent_link_at(12+12*CELL_W,7+CELL_H,false));
  assert(!terminal_agent_link_at(12,7+CELL_H,false));
  assert(!visible_link(&t,-1,-1,actual));
  feed_text(&t,"\033[2J\033[Hfile:///tmp/咖啡.PNG\r\n~/Pictures/abc.webp");
  assert(visible_image(&t,12+13*CELL_W,7,path) && !strcmp(path,"/tmp/咖啡.PNG"));
  assert(visible_image(&t,12,7+CELL_H,path) && !strcmp(path,"~/Pictures/abc.webp"));
  feed_text(&t,"\033[2J\033[Hsandbox:/home/agenticos/a%20b.SVG\r\n~/Pictures/report.PDF");
  assert(visible_image(&t,12+10*CELL_W,7,path) && !strcmp(path,"/home/agenticos/a b.SVG"));
  assert(visible_image(&t,12,7+2*CELL_H,path) && !strcmp(path,"~/Pictures/report.PDF"));
  feed_text(&t,"\033[2J\033[Hsandbox:/a/../b.png\r\nsandbox:/a%00b.png\r\nsandbox:/a.sh\r\nfile://host/a.png");
  for (int row=0;row<4;row++) assert(!terminal_agent_link_at(12+10*CELL_W,7+row*CELL_H,false));
  t.agent=false;
  assert(!terminal_agent_link_at(12,7+2*CELL_H,false));
  agent_pane=NULL;
  free(t.screen.styles);
  free(t.screen.cells);
  clipboard_clear();
}

static void check_agent_unicode(void) {
  struct Terminal t={.agent=true,.cols=24,.rows=8,.master=-1};
  t.screen.cells=calloc(ROWS,sizeof t.screen.cells[0]);
  assert(t.screen.cells);
  feed_text(&t,"A你🙂！⚠️x");
  assert(t.screen.col==9 && t.screen.cells[0][8]=='x');
  assert(t.screen.cells[0][2]==WIDE_TRAIL && t.screen.cells[0][4]==WIDE_TRAIL);
  feed_text(&t,"\033[1;24H好");
  assert(t.screen.line==1 && t.screen.col==2 && t.screen.cells[1][0]==0x597d);
  free(t.screen.cells);
}

int main(int argc, char **argv) {
  assert(argc == 2 && linux_font_load(argv[1]) >= 2);
  for (unsigned locale = 0; locale < 4; ++locale) {
    desktop_set_language(locale);
    assert(text_width(tr(T_terminal_paste_first_line)) <= 84);
    assert(text_width(tr(T_terminal_paste_failed)) <= 84);
    assert(text_width(tr(T_terminal_paste_interrupted)) <= 84);
  }
  desktop_set_language(1);
  windows_size(WIDTH, HEIGHT);
  if (getenv("AOS_OFFICE_INSTALL_TEST")) {
    assert(terminal_open_draft("id\n",3)==4);
    assert(!terminal_open_draft("echo pending",12));
    struct Terminal *first=terminal_current(false);
    wait_cell(first,0,2,'e');
    assert(terminal_install_office());
    assert(tab_count==2 && terminal_current(false)!=first && window_focus()==WIN_TERMINAL);
    uint64_t until=hal.millis()+5000;
    while (access("/tmp/office-test-args",F_OK) && hal.millis()<until) wait_io();
    assert(!access("/tmp/office-test-args",F_OK) && first->screen.line==0);
    terminal_close(false);
    return 0;
  }
  if (getenv("AOS_DRAFT_TEST")) {
    desktop_open_start();
    assert(terminal_open_draft("id\r",3)==4 && terminal_open_draft("id\n",3)==4);
    assert(terminal_open_draft("id\033",3)==4 && terminal_open_draft("id\0",3)==4);
    assert(terminal_open_draft("\342\200\256",3)==4 && !tab_count);
    check_terminal_cli_request("--terminal-open",NULL,NULL,NULL,true,0,"opened");
    struct Terminal *first=terminal_current(false);
    assert(first && tab_count==1);
    wait_cell(first,0,0,'$');
    check_terminal_cli_request("--mcp","terminal_open","{\"draft\":\"echo ready > /tmp/aos-draft-test\"}",NULL,true,0,"\"draft_queued\":true");
    struct Terminal *second=terminal_current(false);
    assert(second!=first && tab_count==2 && window_focus()==WIN_TERMINAL);
    wait_cell(second,0,2,'e');
    wait_cell(second,0,33,'t');
    assert(access("/tmp/aos-draft-test",F_OK)!=0);
    assert(!first->screen.cells[0][2] || first->screen.cells[0][2]==' ');
    for(int width=540;width<=1300;width+=10) {
      struct TerminalBar bar=terminal_bar(width);
      assert(terminal_tabs_layout(width).add.w<=36);
      assert(pane_tools(width).columns.w==32 && pane_tools(width).rows.w==32);
      for(int i=BAR_EXPORT;i<BAR_COUNT;i++) {
        assert(bar.box[i].w==32 && *tr(bar_titles[i]));
      }
      for(int i=1;i<BAR_COUNT;i++) assert(bar.box[i-1].x+bar.box[i-1].w<=bar.box[i].x);
      assert(bar.box[BAR_DOWN].x+bar.box[BAR_DOWN].w<=width);
    }
    render(getenv("AOS_DRAFT_SCREEN"));
    terminal_bytes(false,"\r");
    wait_file("/tmp/aos-draft-test","ready\n");
    check_terminal_cli_request("--mcp","terminal_tabs","{}",NULL,true,0,"active_pane");
    check_terminal_cli_request("--mcp","terminal_focus_tab","{\"tab_id\":\"1\",\"pane\":\"keep\"}",NULL,true,0,"acknowledged");
    assert(terminal_current(false)==first);
    check_terminal_cli_request("--mcp","terminal_place_tab","{\"tab_id\":\"1\",\"position\":\"2\"}",NULL,true,0,"acknowledged");
    assert(active_tab==1 && terminal_current(false)==first);
    check_terminal_cli_request("--terminal-open",NULL,NULL,NULL,false,0,"rejected");
    assert(tab_count==2);
    check_terminal_cli_request("--mcp","terminal_open","{\"draft\":\"\"}",NULL,true,0,"\"opened\":true");
    assert(tab_count==3);
    struct TerminalBar toolbar=terminal_bar(860);
    struct ControlRect plus=toolbar.box[BAR_PLUS], clear=toolbar.box[BAR_CLEAR], close=toolbar.box[BAR_CLOSE];
    assert(terminal_bar_tap(plus.x+5,plus.y+5,860)==BAR_HANDLED);
    assert(terminal_current(false)->font_step==1);
    assert(terminal_bar_tap(clear.x+5,clear.y+5,860)==BAR_HANDLED);
    assert(terminal_bar_tap(close.x+5,close.y+5,860)==BAR_HANDLED && tab_count==2);
    terminal_close(false);
    puts("終端機開啟、分頁、預填、手動送出及鎖定測試通過");
    return 0;
  }
  check_agent_unicode();
  check_agent_links();
  if (getenv("AOS_AGENT_READER_LINKS")) {
    desktop_open_start();
    check_terminal_cli_args("--open-result","preview","/home/agenticos/logo.SVG",true,0,"desktop_acknowledged");
    assert(window_focus()==WIN_IMAGE_VIEWER);
    window_close(WIN_IMAGE_VIEWER);
    check_terminal_cli_args("--mcp","host_file_present","{\"action\":\"preview\",\"path\":\"/home/agenticos/logo.SVG\"}",true,0,"desktop_acknowledged");
    assert(window_focus()==WIN_IMAGE_VIEWER);
    check_terminal_cli_args("--mcp","host_file_present","{\"action\":\"preview\",\"path\":\"/home/agenticos/report.pdf\"}",true,0,"desktop_acknowledged");
    assert(window_focus()==WIN_PDF_READER && window_get(WIN_IMAGE_VIEWER)->open);
    check_terminal_cli_args("--mcp","host_file_present","{\"action\":\"preview\",\"path\":\"/home/agenticos/outside.svg\"}",true,0,"\"isError\":true");
    assert(window_focus()==WIN_PDF_READER);
    window_close(WIN_PDF_READER);
    window_close(WIN_IMAGE_VIEWER);
    puts("CLI、桌面 Agent MCP、SVG 與 PDF 路由及跨目錄連結限制通過");
    return 0;
  }
  if (getenv("AOS_TERMINAL_AGENT_LINKS")) {
    const struct passwd *owner = getpwnam("agenticos");
    assert(owner);
    struct Terminal t={.agent=true,.cols=48,.rows=6,.master=-1,.owner=owner->pw_uid};
    t.screen.cells=calloc(ROWS,sizeof t.screen.cells[0]);
    assert(t.screen.cells);
    agent_pane=&t;
    feed_text(&t,"(sandbox:/home/agenticos/Pictures/咖啡%20店.png)");
    assert(terminal_agent_link_at(12+18*CELL_W,7,true));
    assert(!t.input_notice && window_focus()==WIN_IMAGE_VIEWER);
    agent_pane=NULL;
    free(t.screen.styles);
    free(t.screen.cells);
    puts("桌面圖片預覽、跨行連結、中文、登入連結與拒絕非圖片測試通過。");
    return 0;
  }
  check_pty_events();
  if (getenv("AOS_TERMINAL_ROW_DAMAGE")) {
    check_terminal_row_damage();
    return 0;
  }
  if (getenv("AOS_TERMINAL_PROMPT_PROFILE")) {
    check_shell_prompt_marks();
    return 0;
  }
  if (getenv("AOS_TERMINAL_CLEAR")) {
    check_clear_output();
    return 0;
  }
  if (getenv("AOS_TERMINAL_LAYOUT")) {
    check_layout();
    return 0;
  }
  if (getenv("AOS_TERMINAL_REOPEN")) {
    check_reopen_tabs();
    return 0;
  }
  if (getenv("AOS_TERMINAL_TAB_ORDER")) {
    check_tab_order();
    return 0;
  }
  if (getenv("AOS_TERMINAL_TAB_NAMES")) {
    check_tab_names();
    return 0;
  }
  if (getenv("AOS_TERMINAL_MARKS")) {
    check_marks();
    return 0;
  }
  if (getenv("AOS_TERMINAL_PANES")) {
    check_split_panes();
    return 0;
  }
  if (getenv("AOS_TERMINAL_PANE_ACTIONS")) {
    check_pane_actions();
    return 0;
  }
  if (getenv("AOS_TERMINAL_FIND")) {
    window_open(WIN_TERMINAL);
    check_find();
    return 0;
  }
  check_transcript();
  window_open(WIN_TERMINAL);
  check_find();
  struct Terminal *tty = append_tab();
  assert(tty);
  check_history(tty);
  check_control_stream(tty);
  render(NULL);
  check_raw_keys(tty);
  terminal_open(false, NULL);
  wait_cell(tty, 0, 0, '$');
  pid_t shell_group = tcgetpgrp(tty->master);
  assert(shell_group > 0);

  terminal_bytes(false, "printf '\\033[2J\\033[H%s\\n%s\\n' '輸出甲🌊' '輸出乙'; sleep 60\r");
  wait_cell(tty, 1, 4, 0x4e59);
  const struct Window *window = window_get(WIN_TERMINAL);
  int x = window->x+2+12, y = window->y+36+TERMINAL_CONTENT_TOP+12;
  assert(linux_surface_tap(x, y, WIDTH, HEIGHT));
  assert(linux_window_motion(x + 6 * CELL_W, y + CELL_H, true, WIDTH, HEIGHT));
  assert(linux_window_motion(x + 6 * CELL_W, y + CELL_H, false, WIDTH, HEIGHT));
  render(getenv("AOS_TERMINAL_SCREENSHOT"));
  assert((resolved[(y + LINUX_STATUS_HEIGHT + 12) * WIDTH + x] & 0xffffff) == 0x315c80);

  control(KEY_COPY, false);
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

  assert(linux_surface_tap(x, y, WIDTH, HEIGHT));
  assert(linux_window_motion(x, y, false, WIDTH, HEIGHT) && !terminal_has_selection());
  uint64_t foreground_deadline = hal.millis() + 4000;
  for (;;) {
    pid_t foreground = tcgetpgrp(tty->master);
    if (foreground > 0 && foreground != shell_group) break;
    assert(hal.millis() < foreground_deadline);
    wait_io();
  }
  control(KEY_COPY, false);
  wait_cell(tty, 3, 0, '$');
  clipboard_copy("printf '%s\\n' 貼上完成 > paste-result\n: > extra-result");
  control(KEY_PASTE, false);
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
  if (getenv("AOS_TERMINAL_CHECK_BASH")) check_bash_paste(tty);
  if (getenv("AOS_TERMINAL_CHECK_VIM")) check_vim(tty);

  terminal_bytes(false, "exit\r");
  uint64_t until = hal.millis() + 4000;
  while ((terminal_fd(false) >= 0 || tty->child > 0) && hal.millis() < until) wait_io();
  assert(terminal_fd(false) < 0 && tty->child == 0);
  assert(linux_surface_tap(x, y, WIDTH, HEIGHT) && terminal_fd(false) < 0);
  assert(linux_surface_tap(x,window->y+36+TERMINAL_TOOL_Y+8,WIDTH,HEIGHT));
  wait_cell(tty, 0, 0, '$');
  check_tabs(tty);
  if (getenv("AOS_TERMINAL_DIRECTORY_SMOKE")) check_working_directory();
  puts("終端機互動、剪貼簿、獨立分頁、背景輸出、縮放與 Shell 回收均通過。");
  return 0;
}
