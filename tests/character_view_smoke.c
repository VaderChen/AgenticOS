/* 透過實際桌面事件、查詢程序及剪貼簿驗證字元工具。 */
#undef NDEBUG
#include "../linux/input/character-view.c"
#include "../linux/shell/desktop-open.h"
#include "../linux/ui/font.h"
#include <assert.h>
#include <poll.h>
#include <time.h>

enum { W=960,H=600,BODY=H-LINUX_STATUS_HEIGHT };
static uint32_t pixels[W*H];
void occlusion_begin(uint32_t *,int,int);
void occlusion_draw_scene(void);

static void pause_tick(void) {
  nanosleep(&(struct timespec){0,10000000},NULL);
}
static void settle(void) {
  uint64_t until = hal.millis()+5000;
  do {
    character_view_tick(hal.millis());
    if (!worker.child && !view.due) break;
    pause_tick();
  } while (hal.millis()<until);
  assert(!worker.child && !view.due && !view.failed);
}
static void tap(struct ControlRect box) {
  const struct Window *w = window_get(WIN_CHARACTERS);
  int x = w->x+2+box.x+box.w/2, y = w->y+36+LINUX_STATUS_HEIGHT+box.y+box.h/2;
  linux_pointer(x,y,true,false);
  linux_pointer(x,y,false,false);
}
static void key(unsigned scan) {
  on_key(scan,true);
  on_key(scan,false);
}
static void shortcut(void) {
  on_key(KEY_LEFT_CTRL,true);
  on_key(KEY_LEFT_SUPER,true);
  key(KEY_SPACE);
  on_key(KEY_LEFT_SUPER,false);
  on_key(KEY_LEFT_CTRL,false);
}
static void preview(const char *path) {
  if (!path) return;
  FILE *out = fopen(path,"wb");
  assert(out);
  fprintf(out,"P6\n%d %d\n255\n",W,H);
  for (unsigned y=0;y<H;++y)
    for (unsigned x=0;x<W;++x) {
      uint32_t value = linux_display_pixel(x,y);
      unsigned char rgb[] = {value>>16,value>>8,value};
      assert(fwrite(rgb,1,sizeof rgb,out)==sizeof rgb);
    }
  assert(!fclose(out));
}
static void check_open_command(void) {
  desktop_open_start();
  char *args[] = {"agenticos","--characters","--open",NULL};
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
  ssize_t n = read(fd,error,sizeof error-1);
  close(fd);
  if (n>0) fputs(error,stderr);
  assert(done==child && WIFEXITED(status) && WEXITSTATUS(status)==0 && window_focus()==WIN_CHARACTERS);
}

int main(void) {
  assert(linux_font_load("/usr/share/fonts/agenticos")>=2);
  desktop_set_language(1);
  occlusion_begin(pixels,W,H);
  occlusion_draw_scene();
  check_open_command();
  settle();
  assert(view.count>=25 && view.field==SEARCH);
  occlusion_draw_scene();
  const struct Window *w = window_get(WIN_CHARACTERS);
  struct ControlRect boxes[GROUPS];
  for (unsigned locale=0;locale<UI_LANGUAGE_COUNT;++locale) {
    desktop_set_language(locale);
    group_boxes(w->min_w-4,boxes);
    for (unsigned group=0;group<GROUPS;++group)
      assert(text_width(tr(groups[group].title))+6 <= boxes[group].w);
  }
  desktop_set_language(1);
  group_boxes(w->w-4,boxes);
  tap(boxes[1]);
  settle();
  assert(view.group==1 && view.count>35);
  occlusion_draw_scene();
  preview(getenv("AOS_CHARACTERS_PREVIEW"));
  tap(input_box(w->w-4));
  desktop_clipboard_paste("根號");
  settle();
  assert(view.count>=1 && !strcmp(view.rows[0].glyph,"√"));
  occlusion_draw_scene();
  tap(cell(0,0));
  tap(copy_box(w->w-4));
  char pasted[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(pasted) && !strcmp(pasted,"√"));
  assert(view.copied);

  tap(input_box(w->w-4));
  snprintf(character_view_query(),DESKTOP_EDIT_BYTES,"U+1F600");
  character_view_tick(hal.millis());
  key(KEY_ENTER);
  assert(clipboard_paste(pasted) && !strcmp(pasted,"√"));
  settle();
  assert(view.count==1 && !strcmp(view.rows[0].glyph,"😀"));
  key(KEY_ENTER);
  assert(clipboard_paste(pasted) && !strcmp(pasted,"😀"));
  snprintf(character_view_query(),DESKTOP_EDIT_BYTES,"U+D800");
  settle();
  assert(!view.count);
  tap(control_search_clear_box(input_box(w->w-4)));
  settle();
  assert(!*view.query && view.group==1 && view.count>35 && view.field==SEARCH);
  view.count=0;
  view.failed=true;
  occlusion_draw_scene();
  tap(copy_box(w->w-4));
  settle();
  assert(view.count>35 && !view.failed);
  key(KEY_F5);
  settle();
  assert(view.count>35 && !view.failed);

  shortcut();
  assert(!window_get(WIN_CHARACTERS)->open);
  shortcut();
  assert(window_focus()==WIN_CHARACTERS);
  snprintf(character_view_query(),DESKTOP_EDIT_BYTES,"U+2260");
  character_view_tick(hal.millis());
  character_view_tick(view.due);
  assert(worker.child>0);
  key(KEY_ESCAPE);
  settle();
  assert(!window_get(WIN_CHARACTERS)->open && !view.count);
  puts("字元工具的命令列開啟、桌面捷徑、分類、繁中搜尋、Unicode 碼位與剪貼簿均通過。");
}
