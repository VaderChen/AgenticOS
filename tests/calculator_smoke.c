/* 用正式桌面輸入、剪貼簿、終端機開啟指令及 Rust 運算程序驗證原生計算機。 */
#undef NDEBUG
#include "../linux/apps/calculator-view.c"
#include "../linux/shell/desktop-open.h"
#include "../linux/ui/font.h"
#include "../linux/input/keyboard.h"
#include "../linux/shell/quick-launch.h"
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

static void tap_mode(enum CalcPage mode,int w) {
  struct ControlRect modes[CALC_PAGES];
  mode_boxes(modes,w);
  tap(modes[mode]);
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
  tap_mode(SCIENTIFIC,w);
  key(KEY_ESCAPE);
  tap(auxiliary_box(3,w));
  assert(!strcmp(calculator.expression,"pi"));
  key(KEY_ESCAPE);
  tap(auxiliary_arrow(w,true));
  assert(science_page==TRIG && !strcmp(auxiliary_label(3),"DEG"));
  tap(auxiliary_box(0,w));
  calculator_paste("30)");
  key(KEY_ENTER);
  settle();
  assert(!strcmp(calculator.expression,"sind(30)") && !strcmp(calculator.answer,"0.5"));
  occlusion_draw_scene();
  preview(getenv("AOS_SCIENCE_PREVIEW"));
  key(KEY_PAGEDOWN);
  tap(auxiliary_box(0,w));
  settle();
  assert(!strcmp(calculator.expression,"asind(0.5)") && !strcmp(calculator.answer,"30"));
  tap(auxiliary_box(3,w));
  assert(!strcmp(auxiliary_label(3),"RAD") && !strcmp(calculator.answer,"30"));
  tap_mode(HISTORY,w);
  tap(cell(0,1,w,50,48,0));
  assert(page==STANDARD && !strcmp(calculator.expression,"asind(0.5)"));
  key(KEY_ENTER);
  settle();
  assert(!strcmp(calculator.answer,"30"));
  tap_mode(SCIENTIFIC,w);
  assert(!strcmp(auxiliary_label(3),"RAD"));
  key(KEY_ESCAPE);
  key(KEY_PAGEUP);
  tap(auxiliary_box(1,w));
  calculator_paste("pi)");
  key(KEY_ENTER);
  settle();
  assert(!strcmp(calculator.expression,"cos(pi)") && !strcmp(calculator.answer,"-1"));
  key(KEY_ESCAPE);
  key(KEY_PAGEDOWN);
  key(KEY_PAGEDOWN);
  tap(auxiliary_box(2,w));
  calculator_paste("1024)");
  key(KEY_ENTER);
  settle();
  assert(!strcmp(calculator.answer,"10"));
  key(KEY_PAGEDOWN);
  assert(science_page==BASIC_FUNCTIONS && conversion_page==0);
  for (int group=0;group<SCIENCE_GROUPS;++group) {
    int width=window->min_w-4;
    struct ControlRect prev=auxiliary_arrow(width,false);
    for (int i=0;i<auxiliary_count();++i) {
      struct ControlRect r=auxiliary_box(i,width);
      assert(r.x>prev.x+prev.w && text_width_pixels(auxiliary_label(i),10)<=r.w-4);
      prev=r;
    }
    assert(prev.x+prev.w<auxiliary_arrow(width,true).x);
    key(KEY_PAGEDOWN);
  }
  key(KEY_ESCAPE);
  calculator_paste("tand(-270)");
  key(KEY_ENTER);
  settle();
  assert(calculator.notice==T_calculator_domain && !*calculator.answer);
  puts("科學計算通過角度、弧度、歷史重算、函數續算、定義域及最小視窗按鍵排列。");
  tap_mode(CONVERT,w);
  struct ControlRect field=calculator_field(w);
  assert(field.x+field.w+8<=back_button(w).x && field.x+field.w+8<=copy_button(w).x);
  key(KEY_ESCAPE);
  calculator_paste("2+3");
  tap(auxiliary_arrow(w,true));
  assert(conversion_page==1 && !strcmp(calculator.expression,"2+3"));
  tap(auxiliary_box(1,w));
  settle();
  assert(!strcmp(calculator.answer,"12.7"));
  key(KEY_PAGEUP);
  assert(conversion_page==0);
  tap(auxiliary_arrow(w,false));
  assert(conversion_page==sizeof conversions/sizeof conversions[0]-1);
  key(KEY_PAGEDOWN);
  assert(conversion_page==0);
  key(KEY_ESCAPE);
  calculator_paste("convert(2,GiB,MiB)");
  key(KEY_ENTER);
  settle();
  assert(!strcmp(calculator.answer,"2048"));
  for (int i=0;i<5;++i) key(KEY_PAGEDOWN);
  occlusion_draw_scene();
  preview(getenv("AOS_CONVERSION_PREVIEW"));
  for (int i=0;i<5;++i) key(KEY_PAGEUP);
  assert(conversion_page==0 && !strcmp(calculator.answer,"2048"));
  const char *results[]={"0.125","8.388608","1000","1000","3.6","1013.25","100","100","0.1"};
  for (unsigned i=0;i<sizeof conversions/sizeof conversions[0];++i) {
    for (int j=0;j<auxiliary_count();++j) {
      struct ControlRect r=auxiliary_box(j,window->min_w-4);
      assert(text_width_pixels(auxiliary_label(j),10)<=r.w-4);
    }
    key(KEY_PAGEDOWN);
  }
  for (unsigned i=0;i<sizeof results/sizeof results[0];++i) key(KEY_PAGEUP);
  for (unsigned i=0;i<sizeof results/sizeof results[0];++i) {
    key(KEY_ESCAPE);
    calculator_paste("1");
    tap(auxiliary_box(0,w));
    settle();
    assert(!strcmp(calculator.answer,results[i]));
    tap(auxiliary_box(1,w));
    settle();
    assert(!strcmp(calculator.answer,"1"));
    key(KEY_PAGEDOWN);
  }
  assert(conversion_page==0);
  key(KEY_ESCAPE);
  calculator_paste("68");
  tap(auxiliary_box(3,w));
  settle();
  assert(!strcmp(calculator.answer,"20"));
  tap_mode(HISTORY,w);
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

  tap_mode(PROGRAMMER,w);
  assert(page==PROGRAMMER && !*calculator.expression);
  tap(word_option(0,w));
  key(KEY_F3);
  calculator_paste("~0");
  key(KEY_ENTER);
  settle();
  assert(!strcmp(calculator.answer,"-1") && !strcmp(representations[1],"FF"));
  assert(!strcmp(representations[2],"377") && !strcmp(representations[3],"11111111"));
  tap(radix_copy(1,w));
  assert(clipboard_paste(pasted) && !strcmp(pasted,"0xFF"));
  struct ControlRect hex=radix_row(1,w);
  tap(hex);
  assert(radix==1 && !strcmp(calculator.answer,"0xFF") && !strcmp(calculator.expression,"0xFF"));
  key(KEY_F8);
  assert(radix==3 && !strcmp(calculator.answer,"0b11111111"));
  key(KEY_F6);
  assert(radix==1 && !strcmp(calculator.answer,"0xFF"));
  tap(bit_box(21,w,h));
  tap(bit_box(18,w,h));
  key(KEY_ENTER);
  settle();
  assert(!calculator.notice && !strcmp(calculator.answer,"0xFE"));
  tap(word_option(PROGRAMMER_WIDTHS,w));
  settle();
  assert(!strcmp(representations[0],"254"));
  tap(programmer_clear(w));
  assert(!*calculator.expression && !*calculator.answer);
  key(KEY_F2);
  key(KEY_F2);
  key(KEY_F2);
  assert(word_size==PROGRAMMER_WIDTHS-1);
  clipboard_copy("0xFFFFFFFFFFFFFFFE + 1");
  ctrl(KEY_PASTE);
  key(KEY_ENTER);
  settle();
  assert(!strcmp(calculator.answer,"0xFFFFFFFFFFFFFFFF"));
  assert(!strcmp(representations[0],"18446744073709551615") && strlen(representations[3])==64);
  for (unsigned i=0;i<UI_LANGUAGE_COUNT;++i) {
    desktop_set_language(i);
    occlusion_draw_scene();
    int min_w=window->min_w-4, min_h=window->min_h-40;
    struct ControlRect last=bit_box(29,min_w,min_h);
    assert(last.y+last.h <= min_h && last.h>=24);
    struct ControlRect modes[CALC_PAGES];
    mode_boxes(modes,min_w);
    for (unsigned j=0;j<CALC_PAGES;++j) assert(text_width_pixels(tr(tabs[j]),10)<=modes[j].w-4);
    assert(modes[CALC_PAGES-1].x+modes[CALC_PAGES-1].w==min_w-12);
  }
  desktop_set_language(1);
  occlusion_draw_scene();
  preview(getenv("AOS_PROGRAMMER_CALCULATOR_PREVIEW"));
  key(KEY_TAB);
  assert(!strcmp(calculator.expression,"3") && !*calculator.answer);
  on_key(KEY_LEFT_SHIFT,true);
  key(KEY_TAB);
  on_key(KEY_LEFT_SHIFT,false);
  assert(!strcmp(calculator.answer,"0xFFFFFFFFFFFFFFFF"));
  key(KEY_ESCAPE);
  calculator_paste("1/0");
  key(KEY_ENTER);
  settle();
  assert(calculator.notice==T_calculator_zero && !*calculator.answer);

  window_close(WIN_CALCULATOR);
  assert(!window_get(WIN_CALCULATOR)->open && !keyboard_visible());

  quick_launch_open();
  clipboard_copy("計算機");
  ctrl(KEY_PASTE);
  key(KEY_ENTER);
  assert(window_focus()==WIN_CALCULATOR && !window_get(WIN_QUICK_LAUNCH)->open);
  puts("原生計算機通過終端機開啟、快速搜尋、觸控、數字鍵盤、剪貼簿、數值錯誤與取消舊算式。");
  puts("程式設計模式通過四種進位、有號與無號切換、64 位元精確度、位移、剪貼簿及保留標準算式。");
  return 0;
}
