/* 用正式視窗、畫布與輸入事件驗證目錄，服務端回覆由測試送入。 */
#undef NDEBUG
#include "../linux/agent/tool-catalog.c"
#include "../linux/ui/font.h"
#include "../linux/input/keyboard.h"
#include <assert.h>

enum { WIDTH = 960, HEIGHT = 600, DESKTOP_HEIGHT = HEIGHT-LINUX_STATUS_HEIGHT };
static uint32_t canvas[WIDTH*HEIGHT];
static char outgoing[DESKTOP_EDIT_BYTES+256];
void occlusion_begin(uint32_t *,int,int);
void occlusion_draw_scene(void);
struct ControlRect occlusion_hint_box(enum WinId owner,unsigned title);

void serial_poll(void) {}
void send_frame(char kind,const char *text) {
  if (kind == TOOL_LOG_FRAME) snprintf(outgoing,sizeof outgoing,"%s",text);
}
static void key(unsigned code) {
  on_key(code,true);
  on_key(code,false);
}
static void shortcut(unsigned code) {
  on_key(KEY_LEFT_CTRL,true);
  key(code);
  on_key(KEY_LEFT_CTRL,false);
}
static void draw(void) { occlusion_draw_scene(); }
static void tap_hint(unsigned title) {
  draw();
  struct ControlRect box = occlusion_hint_box(WIN_TOOL_LOG,title);
  assert(box.w>0 && box.h>0);
  assert(linux_surface_tap(box.x+box.w/2,box.y+box.h/2,WIDTH,DESKTOP_HEIGHT));
}
static void screenshot(const char *path) {
  if (!path) return;
  draw();
  FILE *out = fopen(path,"wb");
  assert(out && fprintf(out,"P6\n%d %d\n255\n",WIDTH,HEIGHT)>0);
  for (unsigned y = 0; y < HEIGHT; ++y)
    for (unsigned x = 0; x < WIDTH; ++x) {
      uint32_t rgb = linux_display_pixel(x,y);
      unsigned char pixel[] = {rgb>>16,rgb>>8,rgb};
      assert(fwrite(pixel,1,3,out)==3);
    }
  assert(!fclose(out));
}
static void list_page(char action,unsigned nonce,unsigned first,bool more) {
  char text[2048];
  size_t n = (size_t)snprintf(text,sizeof text,"%c\t%u\t36\t%d\n",action,nonce,more);
  for (unsigned i = first; i < first+36; ++i) {
    int wrote = snprintf(text+n,sizeof text-n,"cli.fixture_%02u\n",i);
    assert(wrote>0 && (size_t)wrote<sizeof text-n);
    n += (size_t)wrote;
  }
  on_frame(TOOL_LOG_FRAME,text);
}
static void list_response(unsigned nonce) { list_page('c',nonce,0,false); }
static void title(unsigned locale) {
  desktop_set_language(locale);
  draw();
  assert(!strcmp(window_title(WIN_TOOL_LOG),tr(T_tool_catalog_title)));
  assert(occlusion_hint_box(WIN_TOOL_LOG,T_back).w==36);
}

int main(int argc,char **argv) {
  assert(argc == 2 && linux_font_load(argv[1]) >= 2);
  occlusion_begin(canvas,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,DESKTOP_HEIGHT);
  if (window_get(WIN_WIFI)->open) window_close(WIN_WIFI);
  on_frame('@',"advanced");
  on_frame('C',"fixture");
  desktop_set_language(1);
  tool_log_open();
  unsigned log_nonce = 0;
  assert(sscanf(outgoing,"%u",&log_nonce)==1);
  char response[512];
  snprintf(response,sizeof response,"f\t%u\t0\t1\nr\tcli\tcurrent_identity\t17\n",log_nonce);
  on_frame(TOOL_LOG_FRAME,response);
  tap_hint(T_tool_catalog_title);
  assert(tool_catalog_active() && catalog.pending && tool_log_editor() && !keyboard_visible());
  unsigned initial = catalog.nonce;
  char expected[128];
  snprintf(expected,sizeof expected,"c\t%u\t",initial);
  assert(!strcmp(outgoing,expected));

  tap_hint(T_tool_catalog_checkable);
  snprintf(expected,sizeof expected,"c\t%u\tis:checkable ",catalog.nonce);
  assert(!strcmp(outgoing,expected));
  tap_hint(T_hint_clear_search);
  tap_hint(T_tool_catalog_transformable);
  snprintf(expected,sizeof expected,"c\t%u\tis:transformable ",catalog.nonce);
  assert(!strcmp(outgoing,expected));
  clipboard_copy("param:text");
  shortcut(KEY_PASTE);
  assert(!strcmp(tool_log_editor(),"is:transformable param:text"));
  tap_hint(T_hint_clear_search);
  initial = catalog.nonce;
  assert(!*tool_log_editor() && !*catalog.query && catalog.pending);

  clipboard_copy("multi:cli.json_tools|cli.fake|cli.json_tools|cli.calculate");
  shortcut(KEY_PASTE);
  tool_catalog_tick(hal.millis());
  tool_catalog_tick(catalog.due);
  assert(outgoing[0]=='m' && catalog.requesting_ranks);
  assert(!read_list("1\t0\t2\ncli.a\n",false));
  assert(!read_list("1\t0\t1111111\ncli.a\n",false));
  snprintf(response,sizeof response,"c\t%u\t2\t1\t1012\ncli.json_tools\ncli.calculate\n",catalog.nonce);
  on_frame(TOOL_LOG_FRAME,response);
  TaskLabel label;
  assert(task_label(1,label)>0 && !strcmp(label,"1,3"));
  assert(task_label(0,label)>0 && !strcmp(label,"2"));
  assert(list(WIDTH,HEIGHT).area.y==TOP+ROW);
  draw();
  assert(read_list("1\t0\ncli.extra\n",true) && !strcmp(catalog.ranks,"1012"));
  tap_hint(T_hint_clear_search);
  assert(!*catalog.ranks && list(WIDTH,HEIGHT).area.y==TOP);
  initial = catalog.nonce;
  clipboard_copy("語言");
  shortcut(KEY_PASTE);
  assert(!strcmp(tool_log_editor(),"語言"));
  tool_catalog_tick(hal.millis());
  assert(catalog.due && !catalog.pending);
  list_response(initial);
  assert(!catalog.count);
  tool_catalog_tick(catalog.due);
  unsigned search = catalog.nonce;
  snprintf(expected,sizeof expected,"c\t%u\t語言",search);
  assert(search != initial && catalog.pending && !strcmp(outgoing,expected));
  list_response(initial);
  assert(!catalog.count && catalog.pending);
  list_response(search);
  assert(catalog.count == 36 && !catalog.pending);
  tap_hint(T_hint_clear_search);
  clipboard_copy("ＦＩＸＴＵＲＥ＿");
  shortcut(KEY_PASTE);
  tool_catalog_tick(hal.millis());
  tool_catalog_tick(catalog.due);
  list_response(catalog.nonce);
  key(KEY_DOWN);
  assert(catalog.selected==1 && tool_log_editor());
  screenshot(getenv("AOS_TOOL_CATALOG_TAB_SCREENSHOT"));
  key(KEY_TAB);
  assert(tool_log_editor() && !strcmp(catalog.draft,"cli.fixture_01") && catalog.pending);
  assert(!strcmp(catalog.query,catalog.draft) && !catalog.detail);
  list_response(catalog.nonce);
  key(KEY_DOWN);
  assert(!can_complete(list(600,400)));
  tap_hint(T_hint_clear_search);
  clipboard_copy("cli.fixture_");
  shortcut(KEY_PASTE);
  tool_catalog_tick(hal.millis());
  tool_catalog_tick(catalog.due);
  list_response(catalog.nonce);
  key(KEY_DOWN);
  key(KEY_UP);
  const struct Window *panel = window_get(WIN_TOOL_LOG);
  struct ListView layout = list(panel->w-4,panel->h-40);
  assert(can_complete(layout) && !catalog.selected);
  strcat(catalog.draft,"x");
  assert(!can_complete(layout));
  catalog.draft[strlen(catalog.draft)-1]=0;
  struct ControlRect tab = completion_box(list_view_row(layout,0));
  draw();
  assert(linux_surface_tap(panel->x+2+tab.x+tab.w/2,panel->y+36+tab.y+tab.h/2,WIDTH,DESKTOP_HEIGHT));
  assert(catalog.pending && tool_log_editor() && !strcmp(tool_log_editor(),"cli.fixture_00"));
  tap_hint(T_hint_clear_search);
  clipboard_copy("app:development.table");
  shortcut(KEY_PASTE);
  tool_catalog_tick(hal.millis());
  assert(catalog.due);
  tool_catalog_tick(catalog.due);
  snprintf(expected,sizeof expected,"c\t%u\tapp:development.table",catalog.nonce);
  assert(!strcmp(outgoing,expected));
  list_response(catalog.nonce);
  assert(!can_complete(list(600,400)));
  int w = window_get(WIN_TOOL_LOG)->w-4;
  struct ControlRect field = field_box(w);
  assert(field.x+field.w < action_box(w).x);
  for (unsigned locale = 0; locale < UI_LANGUAGE_COUNT; ++locale) title(locale);
  desktop_set_language(1);
  screenshot(getenv("AOS_TOOL_CATALOG_LIST_SCREENSHOT"));

  key(KEY_ENTER);
  assert(!tool_log_editor());
  key(KEY_END);
  assert(catalog.selected == 35 && catalog.top>0);
  key(KEY_ENTER);
  assert(catalog.detail && catalog.pending && !strcmp(catalog.item,"cli.fixture_35"));
  snprintf(expected,sizeof expected,"k\t%u\tcli.fixture_35",catalog.nonce);
  assert(!strcmp(outgoing,expected));
  snprintf(response,sizeof response,"k\t%u\tcli.fixture_35\n讀取測試工具的狀態。\nlevel [all | warning]\n",catalog.nonce);
  on_frame(TOOL_LOG_FRAME,response);
  assert(!catalog.pending && !catalog.failed);
  assert(!strcmp(catalog.params,"level [all | warning]\n"));
  screenshot(getenv("AOS_TOOL_CATALOG_DETAIL_SCREENSHOT"));
  tap_hint(T_tool_log_command_copy);
  char copied[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(copied) && !strcmp(copied,"agenticos --find-tools cli.fixture_35 --json"));
  clipboard_clear();
  shortcut(KEY_COPY);
  assert(clipboard_paste(copied) && !strcmp(copied,"agenticos --find-tools cli.fixture_35 --json"));

  key(KEY_ESCAPE);
  assert(tool_catalog_active() && !catalog.detail && catalog.selected == 35 && catalog.top>0);
  key(KEY_ESCAPE);
  assert(!tool_catalog_active() && window_get(WIN_TOOL_LOG)->open);
  assert(!strcmp(window_title(WIN_TOOL_LOG),tr(T_tool_log_title)));
  assert(!catalog.rows && !catalog.body);
  key(KEY_F6);
  assert(tool_catalog_active() && catalog.pending);
  tool_catalog_tick(catalog.sent+WAIT_MS);
  assert(catalog.failed);
  tap_hint(T_hardware_refresh);
  assert(catalog.pending && !catalog.failed);
  list_page('c',catalog.nonce,0,true);
  assert(catalog.more && catalog.count == 36);
  key(KEY_ENTER);
  key(KEY_END);
  assert(catalog.appending && catalog.pending && catalog.count == 36 && catalog.selected == 35);
  snprintf(expected,sizeof expected,"p\t%u\t36\tcli.fixture_35\t",catalog.nonce);
  assert(!strcmp(outgoing,expected));
  unsigned append = catalog.nonce;
  tool_catalog_tick(catalog.sent+WAIT_MS);
  assert(!catalog.pending && catalog.failed && catalog.count == 36);
  tap_hint(T_hardware_refresh);
  assert(catalog.appending && catalog.pending && catalog.nonce != append);
  list_page('p',append,36,false);
  assert(catalog.count == 36 && catalog.pending);
  size_t previous_top = catalog.top;
  list_page('p',catalog.nonce,36,true);
  assert(catalog.count == 72 && catalog.top == previous_top && catalog.selected == 35);
  key(KEY_END);
  assert(catalog.pending && catalog.appending && catalog.selected == 71);
  snprintf(response,sizeof response,"p\t%u\t!\n",catalog.nonce);
  on_frame(TOOL_LOG_FRAME,response);
  assert(catalog.changed && catalog.failed && catalog.count == 72);
  tap_hint(T_hardware_refresh);
  assert(catalog.pending && !catalog.appending && !catalog.changed);
  list_response(catalog.nonce);
  assert(catalog.count == 36 && !catalog.pending && catalog.top == 0);
  window_close(WIN_TOOL_LOG);
  assert(!tool_catalog_active() && !catalog.rows && !catalog.body);
  puts("工具目錄的全形前綴、鍵盤與點擊補全、四語提示、過期查詢、捲動續載、重新整理、詳細內容、複製與返回均通過。");
  return 0;
}
