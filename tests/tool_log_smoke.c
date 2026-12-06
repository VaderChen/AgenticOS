/* 正式桌面視窗和畫布以模擬的 UART 封包驗證工具紀錄。 */
#undef NDEBUG
#include "../linux/tool-log.c"
#include "../linux/font.h"
#include "../linux/keyboard.h"
#include <assert.h>
#include <stdlib.h>

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t canvas[WIDTH*HEIGHT], pixels[WIDTH*HEIGHT];
void occlusion_begin(uint32_t *, int, int);
void occlusion_finish(uint32_t *);
void occlusion_draw_scene(void);
struct ControlRect occlusion_hint_box(enum WinId owner,unsigned title);

static void paint(void) {
  occlusion_begin(canvas,WIDTH,HEIGHT);
  occlusion_draw_scene();
  occlusion_finish(pixels);
}

static void page_wire(unsigned nonce, size_t first, size_t total, bool timed, bool refs, const char *prefix) {
  char frame[4096];
  int used = snprintf(frame,sizeof frame,"%s%u\t%zu\t%zu\n",prefix,nonce,first,total);
  const char status[] = "rfnuv";
  size_t last = total < first+ROWS ? total : first+ROWS;
  for (size_t row = first; row < last; ++row) {
    const char *duration = !timed ? "" : row == 0 ? "\t0" :
                           row == 1 ? "\t1350" : row == 4 ? "\t68000" : "\t";
    int size = snprintf(frame+used,sizeof frame-(size_t)used,
                        "%c\tcli\ttool_%zu%s",status[row%5],row,duration);
    assert(size > 0 && (size_t)(used+size) < sizeof frame);
    used += size;
    if (refs) {
      size = snprintf(frame+used,sizeof frame-(size_t)used,"\t%zu:%032zx",row,row);
      assert(size > 0 && (size_t)(used+size+1) < sizeof frame);
      used += size;
    }
    frame[used++] = '\n';
    frame[used] = 0;
  }
  on_frame(TOOL_LOG_FRAME,frame);
}
static void page(unsigned nonce, size_t first, size_t total, bool timed, bool refs) {
  page_wire(nonce,first,total,timed,refs,"f\t");
}

static void result(unsigned nonce,size_t page,size_t pages,const char *ref,char status,const char *body) {
  char frame[RESULT_BYTES+128];
  int used = snprintf(frame,sizeof frame,"d\t%u\t%zu\t%zu\t%s\t%c\n%s",nonce,page,pages,ref,status,body);
  assert(used > 0 && (size_t)used < sizeof frame);
  on_frame(TOOL_LOG_FRAME,frame);
}

static void tap_body(int x,int y) {
  const struct Window *p = window_get(WIN_TOOL_LOG);
  assert(linux_surface_tap(p->x+2+x,p->y+36+y,WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
}

static void shortcut(unsigned key) {
  on_key(KEY_LEFT_CTRL,true);
  on_key(key,true);
  on_key(key,false);
  on_key(KEY_LEFT_CTRL,false);
}

static void save_picture(const char *screenshot) {
  if (!screenshot) return;
  paint();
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

int main(int argc, char **argv) {
  assert(argc == 2 && linux_font_load(argv[1]) >= 2);
  int height = HEIGHT-LINUX_STATUS_HEIGHT;
  desktop_set_language(1);
  paint();
  if (window_get(WIN_WIFI)->open) window_close(WIN_WIFI);
  on_frame('C',"first-conversation");
  paint();
  assert(!occlusion_hint_box(WIN_NONE,T_tool_log_title).w);
  on_frame('@',"advanced");
  paint();
  struct ControlRect log_button = occlusion_hint_box(WIN_NONE,T_tool_log_title);
  assert(log_button.w && linux_surface_tap(log_button.x+log_button.w/2,log_button.y+log_button.h/2,WIDTH,height));
  assert(window_focus() == WIN_TOOL_LOG && log_view.waiting && !log_view.total);
  unsigned first = log_view.nonce;
  assert((first & (TOOL_LOG_TIMING|TOOL_LOG_REFERENCES)) == (TOOL_LOG_TIMING|TOOL_LOG_REFERENCES));
  page(first+1,0,60,true,true);
  assert(log_view.waiting && !log_view.loaded);
  char malformed[96];
  snprintf(malformed,sizeof malformed,"f\t%u\t0\t1\nr\tcli\tnproc\t4294967296\n",first);
  on_frame(TOOL_LOG_FRAME,malformed);
  assert(log_view.waiting && !log_view.loaded);
  page(first,0,60,true,true);
  assert(log_view.loaded && !log_view.waiting && log_view.total == 60 && log_view.count == ROWS);
  assert(filter.protocol == FILTERABLE);
  assert(!strcmp(log_view.rows[0].name,"tool_0") && log_view.rows[3].state == 'u');
  char duration[24];
  assert(log_view.rows[0].has_duration);
  format_duration(&log_view.rows[0],duration);
  assert(!strcmp(duration,"0 ms"));
  format_duration(&log_view.rows[1],duration);
  assert(!strcmp(duration,"1.3 s"));
  format_duration(&log_view.rows[2],duration);
  assert(!log_view.rows[2].has_duration && !strcmp(duration,"—"));
  format_duration(&log_view.rows[4],duration);
  assert(!strcmp(duration,"1:08"));
  on_frame(0x1c,"get_weather · nproc");
  paint();
  assert(window_focus() == WIN_TOOL_LOG && *log_view.rows[0].reference);
  tap_body(35,list_top()+7);
  assert(detail.open && detail.waiting && !strcmp(detail.row.name,"tool_0"));
  char selected[sizeof detail.row.reference];
  memcpy(selected,detail.row.reference,sizeof selected);
  unsigned nonce = detail.nonce;
  result(nonce+1,0,2,selected,'r',"過期結果");
  result(nonce,0,2,log_view.rows[1].reference,'r',"其他筆結果");
  assert(detail.waiting && !*detail.body);
  char initial[4096] = "";
  for (int i = 0; i < 45; ++i) strcat(initial,"原始結果與換行\n");
  result(nonce,0,2,selected,'r',initial);
  assert(!detail.waiting && detail.pages == 2 && !strcmp(detail.body,initial));
  paint();
  assert(linux_surface_key(KEY_END,true) && detail.top > 0);
  assert(linux_surface_key(KEY_HOME,true) && !detail.top);
  int client_w = window_get(WIN_TOOL_LOG)->w-4;
  int client_h = window_get(WIN_TOOL_LOG)->h-40;
  char copied[CLIPBOARD_CAPACITY];
  char command[256];
  snprintf(command,sizeof command,
      "sudo /opt/agenticos/agenticos --tool-log --data-dir /var/lib/agenticos-dev/home/.local/share/agenticos"
      " --thread first-conversation --result %s",selected);
  struct ControlRect command_area = command_button(client_w);
  struct ControlRect command_hint = occlusion_hint_box(WIN_TOOL_LOG,T_tool_log_command_copy);
  assert(command_hint.w == command_area.w && command_hint.h == command_area.h);
  tap_body(command_area.x+8,command_area.y+8);
  assert(detail.command_copied && clipboard_paste(copied) && !strcmp(copied,command));
  save_picture(getenv("AOS_TOOL_LOG_COMMAND_SCREENSHOT"));
  struct ControlRect copy = copy_button(client_h);
  struct ControlRect copy_hint = occlusion_hint_box(WIN_TOOL_LOG,T_tool_log_result_copy);
  assert(copy_hint.w == copy.w && copy_hint.h == copy.h);
  tap_body(copy.x+8,copy.y+8);
  assert(detail.copied && clipboard_paste(copied) && !strcmp(copied,initial));
  struct ControlRect next = detail_arrow(client_w,client_h,true);
  struct ControlRect next_hint = occlusion_hint_box(WIN_TOOL_LOG,T_next);
  const struct Window *log = window_get(WIN_TOOL_LOG);
  assert(next_hint.x == log->x+2+next.x && next_hint.y == log->y+36+next.y);
  assert(occlusion_hint_box(WIN_TOOL_LOG,T_back).w);
  assert(linux_surface_tap(next_hint.x+3,next_hint.y+3,WIDTH,height));
  assert(detail.waiting && detail.requested == 1 && !*detail.body && !detail.copied);
  result(nonce,0,2,selected,'r',initial);
  assert(detail.waiting && !*detail.body);
  result(detail.nonce,1,2,selected,'r',"最後一頁");
  assert(detail.page == 1 && !strcmp(detail.body,"最後一頁"));
  shortcut(KEY_COPY);
  assert(detail.copied && clipboard_paste(copied) && !strcmp(copied,"最後一頁"));
  assert(linux_surface_key(KEY_ESCAPE,true) && !detail.open && !*detail.body);
  assert(linux_surface_key(KEY_DOWN,true) && linux_surface_key(KEY_ENTER,true));
  assert(detail.open && detail.waiting && !strcmp(detail.row.name,"tool_1"));
  result(detail.nonce,0,0,detail.row.reference,'p',"");
  assert(detail.status == 'p' && !*detail.body && !detail.waiting);
  tap_body(command_area.x+8,command_area.y+8);
  assert(!detail.command_copied);
  shortcut(KEY_COPY);
  tap_body(copy.x+8,copy.y+8);
  assert(!detail.copied && clipboard_paste(copied) && !strcmp(copied,"最後一頁"));
  tap_body(25,20);
  assert(!detail.open && log_view.loaded);
  tap_body(35,list_top()+7);
  tool_log_tick(detail.sent+WAIT_MS);
  assert(detail.status == 't' && !detail.waiting);
  assert(linux_surface_key(KEY_ENTER,true) && detail.waiting);
  keyboard_reset();
  assert(!detail.open && !*detail.body && log_view.loaded);
  assert(linux_surface_key(KEY_END,true));
  paint();
  assert(log_view.waiting && log_view.requested > 0);
  unsigned older = log_view.nonce;
  size_t start = log_view.requested;
  page(older,start,60,false,false);
  assert(!log_view.waiting && in_cache(59) && log_view.first == start);
  assert(!log_view.rows[0].has_duration);
  assert(linux_surface_key(KEY_ENTER,true) && !detail.open);
  assert(linux_surface_key(KEY_HOME,true));
  paint();
  assert(log_view.waiting && !log_view.requested);
  unsigned before_filter = log_view.nonce;
  shortcut(KEY_F);
  assert(tool_log_editor());
  desktop_select_input(0);
  on_key(KEY_COPY,true);
  on_key(KEY_COPY,false);
  assert(!strcmp(tool_log_editor(),"c"));
  on_key(KEY_BACKSPACE,true);
  on_key(KEY_BACKSPACE,false);
  assert(!*tool_log_editor());
  clipboard_copy("CLI.\tTOOL\n");
  shortcut(KEY_PASTE);
  assert(!strcmp(tool_log_editor(),"CLI. TOOL "));
  snprintf(tool_log_editor(),DESKTOP_EDIT_BYTES,"cli.tool_");
  uint64_t lookup = hal.millis();
  tool_log_tick(lookup);
  assert(!log_view.loaded && !log_view.waiting && filter.due == lookup+FILTER_MS);
  page(before_filter,0,60,true,true);
  tool_log_tick(lookup+FILTER_MS-1);
  assert(!log_view.loaded && !log_view.waiting);
  tool_log_tick(lookup+FILTER_MS);
  assert(!log_view.loaded && log_view.waiting && !filter.due);
  tool_log_tick(log_view.sent-1);
  assert(log_view.waiting && !log_view.failed);
  unsigned older_filter = log_view.nonce;
  snprintf(tool_log_editor(),DESKTOP_EDIT_BYTES,"cli.tool_1");
  struct ControlRect failed = filter_button(client_w,1);
  unsigned request_serial = last_nonce;
  tap_body(failed.x+4,failed.y+4);
  assert(!tool_log_editor() && filter.mode == 1 && log_view.waiting && last_nonce == request_serial+1);
  page(older_filter,0,60,true,true);
  assert(!log_view.loaded && log_view.waiting);
  char response_frame[256];
  snprintf(response_frame,sizeof response_frame,"f\t%u\t0\t1\nf\tcli\ttool_1\t1350\t1:%032u\n",log_view.nonce,1u);
  on_frame(TOOL_LOG_FRAME,response_frame);
  assert(!log_view.waiting && log_view.total == 1 && log_view.rows[0].state == 'f');
  save_picture(getenv("AOS_TOOL_LOG_SCREENSHOT"));
  assert(linux_surface_key(KEY_F5,true) && log_view.waiting && filter.mode == 1);
  assert(!strcmp(filter.query,"cli.tool_1"));
  struct ControlRect clear = query_clear(client_w);
  tap_body(clear.x+8,clear.y+8);
  assert(log_view.waiting && !*filter.draft && !*filter.query && filter.mode == 1);
  assert(!filter.question_scope && (log_view.nonce & TOOL_LOG_QUESTION_SCOPE));
  page_wire(log_view.nonce,0,60,true,true,"q\t");
  assert(filter.question_scope && !filter.latest && log_view.loaded);
  struct ControlRect latest = latest_button(client_w);
  assert(!control_contains(query_field(client_w),latest.x+4,latest.y+4));
  tap_body(latest.x+4,latest.y+4);
  assert(filter.latest && (log_view.nonce & TOOL_LOG_LATEST_QUESTION) && log_view.waiting);
  unsigned latest_nonce = log_view.nonce;
  page_wire(latest_nonce,0,2,true,true,"q\t");
  assert(log_view.loaded && log_view.total == 2 && filter.mode == 1);
  save_picture(getenv("AOS_TOOL_LOG_LATEST_SCREENSHOT"));
  on_frame('C',"first-conversation");
  assert(log_view.waiting && log_view.nonce != latest_nonce && filter.latest && filter.mode == 1);
  page_wire(latest_nonce,0,2,true,true,"q\t");
  assert(log_view.waiting && !log_view.loaded);
  page_wire(log_view.nonce,0,3,true,true,"q\t");
  assert(log_view.loaded && log_view.total == 3);
  assert(tool_log_key(KEY_TAB,true,true,client_w,client_h) && filter.focused == FILTER_COUNT);
  assert(tool_log_key(KEY_ENTER,true,false,client_w,client_h));
  assert(!filter.latest && !(log_view.nonce & TOOL_LOG_LATEST_QUESTION));
  page_wire(log_view.nonce,0,60,true,true,"q\t");
  tool_log_open_message(7);
  unsigned message_nonce = log_view.nonce;
  assert(filter.message == 7 && !filter.latest && log_view.waiting);
  page_wire(message_nonce,0,60,true,true,"q\t");
  page_wire(message_nonce+1,0,60,true,true,"m\t");
  assert(log_view.waiting && !log_view.loaded);
  page_wire(message_nonce,0,2,true,true,"m\t");
  assert(filter.question_scope && log_view.total == 2 && log_view.loaded);
  save_picture(getenv("AOS_TOOL_LOG_MESSAGE_SCREENSHOT"));
  tap_body(latest.x+4,latest.y+4);
  assert(!filter.message && !filter.latest && log_view.waiting);
  page_wire(log_view.nonce,0,60,true,true,"q\t");
  assert(log_view.total == 60);
  tap_body(latest.x+4,latest.y+4);
  assert(filter.latest);
  unsigned stale = log_view.nonce;
  on_frame('C',"second-conversation");
  assert(log_view.waiting && !log_view.count && !log_view.total && !*filter.query && !filter.mode && !filter.latest);
  page(stale,0,60,true,true);
  assert(!log_view.loaded);
  unsigned probe = log_view.nonce;
  page_wire(probe,0,0,false,false,"");
  assert(log_view.waiting && filter.protocol == LEGACY && log_view.nonce != probe && list_top() == LIST_TOP);
  page_wire(log_view.nonce,0,0,false,false,"");
  assert(log_view.loaded && !log_view.total && !log_view.waiting);
  shortcut(KEY_F);
  assert(!tool_log_editor());
  on_frame('@',"simple");
  assert(!window_get(WIN_TOOL_LOG)->open && !log_view.loaded);
  puts("工具紀錄的名稱、狀態與訊息範圍、當頁複製、舊版及私密結果驗證通過。");
  puts("最近提問可用觸控與鍵盤切換，重新載入同一對話時保留範圍，切換對話時重設。");
}
