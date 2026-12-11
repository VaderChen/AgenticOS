/* 用正式桌面輸入、剪貼簿、終端機開啟指令及 Rust 運算程序驗證原生計算機。 */
#undef NDEBUG
#include "../linux/calculator-view.c"
#include "../linux/desktop-open.h"
#include "../linux/font.h"
#include "../linux/keyboard.h"
#include "../linux/quick-launch.h"
#include <assert.h>
#include <poll.h>
#include <stdlib.h>
#include <time.h>

enum { W = 960, H = 600 };
static uint32_t pixels[W*H];
void occlusion_begin(uint32_t *,int,int);
void occlusion_draw_scene(void);

static void key(unsigned scan) {
  on_key(scan,true);
  on_key(scan,false);
}

static void ctrl(unsigned scan) {
  on_key(KEY_LEFT_CTRL,true);
  key(scan);
  on_key(KEY_LEFT_CTRL,false);
}

static void tap(struct ControlRect box) {
  const struct Window *w = window_get(WIN_CALCULATOR);
  int x = w->x+2+box.x+box.w/2, y = w->y+36+LINUX_STATUS_HEIGHT+box.y+box.h/2;
  linux_pointer(x,y,true,false);
  linux_pointer(x,y,false,false);
}

static void settle(void) {
  uint64_t until = hal.millis()+5000;
  while (worker.child > 0 || calculator.queued) {
    assert(hal.millis()<until);
    calculator_tick(hal.millis());
    nanosleep(&(struct timespec){0,5000000},NULL);
  }
}

static void verify_open_command(void) {
  desktop_open_start();
  char *args[] = {"agenticos","--calculate","--open",NULL};
  int fd = -1,status;
  pid_t child = desktop_start_helper("/opt/agenticos/agenticos",args,&fd,true);
  assert(child>0 && !shutdown(fd,SHUT_WR));
  uint64_t until = hal.millis()+4000;
  pid_t done;
  while ((done=waitpid(child,&status,WNOHANG))==0) {
    assert(hal.millis()<until);
    struct pollfd waiters[DESKTOP_OPEN_FDS];
    desktop_open_waiters(waiters);
    assert(poll(waiters,DESKTOP_OPEN_FDS,15)>=0);
    desktop_open_poll(waiters,hal.millis(),true);
  }
  char error[256] = {0};
  if (read(fd,error,sizeof error-1)>0) fputs(error,stderr);
  assert(!close(fd));
  assert(done==child && WIFEXITED(status) && WEXITSTATUS(status)==0 && window_focus()==WIN_CALCULATOR);
}

static void preview(const char *path) {
  if (!path) return;
  FILE *out = fopen(path,"wb");
  assert(out);
  fprintf(out,"P6\n%d %d\n255\n",W,H);
  for (unsigned y=0; y<H; ++y)
    for (unsigned x=0; x<W; ++x) {
      uint32_t value = linux_display_pixel(x,y);
      const unsigned char rgb[] = {value>>16,value>>8,value};
      assert(fwrite(rgb,1,sizeof rgb,out)==sizeof rgb);
    }
  assert(!fclose(out));
}

int main(void) {
  assert(getuid() && linux_font_load("/fonts")>=2);
  desktop_set_language(1);
  occlusion_begin(pixels,W,H);
  occlusion_draw_scene();
  verify_open_command();
  assert(!keyboard_visible());
  const struct Window *window = window_get(WIN_CALCULATOR);
  int w = window->w-4, h = window->h-40;
  tap(key_box(13,w,h));
  tap(key_box(15,w,h));
  key(KEY_KP_3);
  key(KEY_KP_MULTIPLY);
  key(KEY_4);
  assert(!strcmp(calculator.expression,"2+3*4"));
  tap(key_box(KEY_EQUALS,w,h));
  assert(calculating());
  settle();
  assert(!strcmp(calculator.answer,"14") && !calculator.notice);
  tap(copy_button(w));
  char pasted[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(pasted) && !strcmp(pasted,"14"));

  key(KEY_KP_PLUS);
  key(KEY_KP_6);
  key(KEY_ENTER);
  settle();
  assert(!strcmp(calculator.expression,"14+6") && !strcmp(calculator.answer,"20"));
  key(KEY_ESCAPE);
  clipboard_copy("√(81)÷3 + 2^3");
  ctrl(KEY_PASTE);
  key(KEY_KP_ENTER);
  settle();
  assert(!strcmp(calculator.answer,"11") && !calculator.notice);
  ctrl(KEY_COPY);
  assert(clipboard_paste(pasted) && !strcmp(pasted,"11"));
  tap(cell(4,5,w,134,24,6));
  key(KEY_ESCAPE);
  tap(cell(1,5,w,134,24,6));
  assert(!strcmp(calculator.expression,"11"));
  tap(cell(SCIENTIFIC,4,w,10,28,2));
  key(KEY_ESCAPE);
  tap(cell(3,5,w,134,24,6));
  assert(!strcmp(calculator.expression,"pi"));
  tap(cell(CONVERT,4,w,10,28,2));
  key(KEY_ESCAPE);
  calculator_paste("68");
  tap(cell(3,4,w,134,24,6));
  settle();
  assert(!strcmp(calculator.answer,"20"));
  tap(cell(HISTORY,4,w,10,28,2));
  tap(cell(0,1,w,50,48,0));
  assert(page==STANDARD && !strcmp(calculator.answer,"20"));
  key(KEY_ESCAPE);
  calculator_paste("1248*12.5");
  key(KEY_ENTER);
  settle();
  assert(!strcmp(calculator.answer,"15600"));
  occlusion_draw_scene();
  preview(getenv("AOS_CALCULATOR_PREVIEW"));

  key(KEY_ESCAPE);
  calculator_paste("1/0");
  key(KEY_ENTER);
  settle();
  assert(calculator.notice==T_calculator_zero && !*calculator.answer);
  key(KEY_BACKSPACE);
  key(KEY_2);
  key(KEY_HOME);
  key(KEY_2);
  key(KEY_ENTER);
  settle();
  assert(!strcmp(calculator.expression,"21/2") && !strcmp(calculator.answer,"10.5"));

  key(KEY_ESCAPE);
  calculator_paste("10+8");
  key(KEY_ENTER);
  calculator_tick(hal.millis());
  assert(worker.child>0);
  key(KEY_ESCAPE);
  key(KEY_3);
  settle();
  assert(!strcmp(calculator.expression,"3") && !*calculator.answer && !calculator.notice);
  window_close(WIN_CALCULATOR);
  assert(!window_get(WIN_CALCULATOR)->open && !keyboard_visible());

  quick_launch_open();
  clipboard_copy("計算機");
  ctrl(KEY_PASTE);
  key(KEY_ENTER);
  assert(window_focus()==WIN_CALCULATOR && !window_get(WIN_QUICK_LAUNCH)->open);
  puts("原生計算機通過終端機開啟、快速搜尋、觸控、數字鍵盤、剪貼簿、數值錯誤與取消舊算式。");
  return 0;
}
