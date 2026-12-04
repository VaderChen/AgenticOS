/* 正式桌面視窗和畫布以模擬的 UART 封包驗證工具紀錄。 */
#undef NDEBUG
#include "../linux/tool-log.c"
#include "../linux/font.h"
#include <assert.h>
#include <stdlib.h>

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t canvas[WIDTH*HEIGHT], pixels[WIDTH*HEIGHT];
void occlusion_begin(uint32_t *, int, int);
void occlusion_finish(uint32_t *);

static void paint(void) {
  occlusion_begin(canvas,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  occlusion_finish(pixels);
}

static void page(unsigned nonce, size_t first, size_t total) {
  char frame[4096];
  int used = snprintf(frame,sizeof frame,"%u\t%zu\t%zu\n",nonce,first,total);
  const char status[] = "rfnuv";
  size_t last = total < first+ROWS ? total : first+ROWS;
  for (size_t row = first; row < last; ++row) {
    int size = snprintf(frame+used,sizeof frame-(size_t)used,"%c\tcli\ttool_%zu\n",status[row%5],row);
    assert(size > 0 && (size_t)(used+size) < sizeof frame);
    used += size;
  }
  on_frame(TOOL_LOG_FRAME,frame);
}

int main(int argc, char **argv) {
  assert(argc == 2 && linux_font_load(argv[1]) >= 2);
  int height = HEIGHT-LINUX_STATUS_HEIGHT;
  desktop_set_language(1);
  on_frame('C',"first-conversation");
  assert(!linux_surface_tap(LOG_BUTTON_X+10,LOG_BUTTON_Y+10,WIDTH,height));
  on_frame('@',"advanced");
  assert(linux_surface_tap(LOG_BUTTON_X+10,LOG_BUTTON_Y+10,WIDTH,height));
  assert(window_focus() == WIN_TOOL_LOG && log_view.waiting && !log_view.total);
  unsigned first = log_view.nonce;
  page(first+1,0,60);
  assert(log_view.waiting && !log_view.loaded);
  page(first,0,60);
  assert(log_view.loaded && !log_view.waiting && log_view.total == 60 && log_view.count == ROWS);
  assert(!strcmp(log_view.rows[0].name,"tool_0") && log_view.rows[3].state == 'u');
  on_frame(0x1c,"get_weather · nproc");
  paint();
  const char *screenshot = getenv("AOS_TOOL_LOG_SCREENSHOT");
  if (screenshot) {
    FILE *image = fopen(screenshot,"wb");
    assert(image);
    fprintf(image,"P6\n%d %d\n255\n",WIDTH,HEIGHT);
    for (size_t i = 0; i < WIDTH*HEIGHT; ++i) {
      fputc(pixels[i]>>16&255,image);
      fputc(pixels[i]>>8&255,image);
      fputc(pixels[i]&255,image);
    }
    assert(!fclose(image));
  }
  assert(linux_surface_key(KEY_END,true));
  paint();
  assert(log_view.waiting && log_view.requested > 0);
  unsigned older = log_view.nonce;
  size_t start = log_view.requested;
  page(older,start,60);
  assert(!log_view.waiting && in_cache(59) && log_view.first == start);
  assert(linux_surface_key(KEY_HOME,true));
  paint();
  assert(log_view.waiting && !log_view.requested);
  unsigned stale = log_view.nonce;
  on_frame('C',"second-conversation");
  assert(log_view.waiting && !log_view.count && !log_view.total);
  page(stale,0,60);
  assert(!log_view.loaded);
  page(log_view.nonce,0,0);
  assert(log_view.loaded && !log_view.total && !log_view.waiting);
  on_frame('@',"simple");
  assert(!window_get(WIN_TOOL_LOG)->open && !log_view.loaded);
  puts("工具執行紀錄的視窗、分段載入、過期封包與模式切換驗證通過。");
}
