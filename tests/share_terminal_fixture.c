// 與 share_pointer_smoke.c 連結，直接提供選取範圍，不啟動 shell。
#undef NDEBUG
#include "../linux/terminal/terminal.c"
#include <assert.h>

void share_terminal_fixture(void) {
  struct Terminal *tty=append_tab();
  assert(tty);
  tty->screen.cells=calloc(ROWS,sizeof *tty->screen.cells);
  tty->screen.styles=calloc(ROWS,sizeof *tty->screen.styles);
  assert(tty->screen.cells && tty->screen.styles);
  tty->screen.cells[0][0]='A';
  tty->screen.cells[0][1]='B';
  tty->screen.styles[0][1].flags=INVISIBLE;
  tty->screen.cells[0][2]=0x4e2d;
  tty->screen.cells[0][3]=WIDE_TRAIL;
  tty->screen.selection_end=4;
  char out[10];
  assert(!terminal_share_selection(out,9));
  assert(terminal_share_selection(out,sizeof out) && !strcmp(out,"A 中"));
}
