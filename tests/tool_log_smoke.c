/* 正式桌面視窗和畫布以模擬的 UART 封包驗證工具紀錄。 */
#undef NDEBUG
#include "../linux/agent/tool-log.c"
#include "../linux/ui/font.h"
#include "../linux/input/keyboard.h"
#include <assert.h>
#include <stdlib.h>

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t canvas[WIDTH*HEIGHT], pixels[WIDTH*HEIGHT];
void occlusion_begin(uint32_t *, int, int);
void occlusion_finish(uint32_t *);
void occlusion_draw_scene(void);
void occlusion_deliver_messages(void);
struct ControlRect occlusion_hint_box(enum WinId owner,unsigned title);

static void paint(void) {
  occlusion_begin(canvas,WIDTH,HEIGHT);
  occlusion_draw_scene();
  occlusion_finish(pixels);
}

static void page_wire(unsigned nonce, size_t first, size_t total, bool timed, bool refs, const char *prefix) {
  char frame[4096];
  int used = snprintf(frame,sizeof frame,"%s%u\t%zu\t%zu\n",prefix,nonce,first,total);
  if (nonce & TOOL_LOG_HISTORY_SUMMARY && timed)
    used += snprintf(frame+used,sizeof frame-(size_t)used,"k\t12\t12\t12\t12\t12\t60\t3\t69350\t68000\n");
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
      const char *timestamp = !(nonce & TOOL_LOG_RECORDED_AT) ? "" :
                              row == 0 ? "\t1700000000125" : "\t";
      size = snprintf(frame+used,sizeof frame-(size_t)used,"\t%zu:%032zx%s",row,row,timestamp);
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

static void resize_log(int w,int h) {
  const struct Window *log = window_get(WIN_TOOL_LOG);
  int x=log->x+log->w-1, y=log->y+log->h-1+LINUX_STATUS_HEIGHT;
  int right=x+w-log->w, bottom=y+h-log->h;
  linux_pointer(x,y,false,true);
  linux_pointer(x,y,true,true);
  linux_pointer(right,bottom,true,true);
  linux_pointer(right,bottom,false,true);
  assert(log->w==w && log->h==h);
}

static void check_output_filter(void) {
  int w = window_get(WIN_TOOL_LOG)->w-4;
  reset_list();
  request(0);
  assert(log_view.nonce & TOOL_LOG_OUTPUT_FILTER);
  page_wire(log_view.nonce,0,60,true,true,"v\ty\tq\t");
  assert(filter.can_search_outputs && !filter.by_output);
  struct ControlRect button = output_filter_button(w);
  paint();
  assert(occlusion_hint_box(WIN_TOOL_LOG,T_tool_log_filter_output).w);
  tap_body(button.x+8,button.y+8);
  assert(filter.by_output && log_view.waiting);
  page_wire(log_view.nonce,0,60,true,true,"v\ty\tq\t");
  assert(tool_log_find());
  memset(filter.draft,'a',SEARCH_BYTES+1);
  filter.draft[SEARCH_BYTES+1] = 0;
  tool_log_end_search();
  assert(!log_view.waiting && !watch_available());
  assert(tool_log_find());
  strcpy(filter.draft,"關鍵字");
  tool_log_end_search();
  assert(log_view.waiting && !strcmp(filter.query,"關鍵字"));
  page_wire(log_view.nonce,0,1,true,true,"v\ty\tq\t");
  tap_body(35,list_top()+8);
  assert(detail.waiting && search.open && search.due);
  assert(!strcmp(search.query,"關鍵字"));
  result(detail.nonce,0,2,detail.row.reference,'r',"第一頁");
  assert(search.waiting && !detail.waiting);
  char response[256];
  snprintf(response,sizeof response,"s\t%u\t%s\tr\t1\t2\t4096\t4105\t0\t9\n關鍵字",search.nonce,detail.row.reference);
  on_frame(TOOL_LOG_FRAME,response);
  assert(detail.page == 1 && search.mark_end == 9 && !strcmp(detail.body,"關鍵字"));
  tool_log_hide_result();
  copy_watch_command();
  char command[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(command) && strstr(command," --contains '關鍵字'"));
  filter.query[0] = filter.draft[0] = 0;
  reset_list();
  request(0);
  page(log_view.nonce,0,60,true,true);
  assert(!filter.can_search_outputs && !filter.by_output);
}

static void check_json_filter(void) {
  const struct Window *window = window_get(WIN_TOOL_LOG);
  int w = window->w-4, h = window->h-40;
  reset_list();
  request(0);
  assert(log_view.nonce & TOOL_LOG_HISTORY_FIELD);
  page_wire(log_view.nonce,0,60,true,true,"y\ti\tq\t");
  assert(filter.can_filter_json && !json_filter.open);
  paint();
  struct ControlRect toggle = json_filter_button(w);
  assert(occlusion_hint_box(WIN_TOOL_LOG,T_tool_log_filter_json).w);
  tap_body(toggle.x+8,toggle.y+8);
  assert(json_filter.open && tool_log_editor()==json_filter.path && !json_filter.active);
  assert(layout(456,230).rows >= 1);
  strcpy(tool_log_editor(),"/網路/連線");
  assert(tool_log_key(KEY_TAB,true,false,w,h) && tool_log_editor()==json_filter.value);
  strcpy(tool_log_editor(),"false");
  struct ControlRect source = json_source_button(w);
  tap_body(source.x+8,source.y+8);
  assert(json_filter.stdout_source && !json_filter.active && !tool_log_editor());
  struct ControlRect apply = json_apply_button(w);
  tap_body(apply.x+8,apply.y+8);
  assert(log_view.waiting && !log_view.loaded && json_filter.active);
  char frame[JSON_QUERY_BYTES];
  json_query_prefix(frame,sizeof frame);
  assert(!strcmp(frame,"i\tstdout\t14\t5\t/網路/連線false"));
  snprintf(frame,sizeof frame,"i\t%u\t0\te",log_view.nonce+1);
  on_frame(TOOL_LOG_FRAME,frame);
  assert(!json_filter.invalid && log_view.waiting);
  snprintf(frame,sizeof frame,"i\t%u\t0\te",log_view.nonce);
  on_frame(TOOL_LOG_FRAME,frame);
  assert(json_filter.invalid && !log_view.waiting && !watch_available());
  struct ControlRect value = json_input_box(w,JSON_VALUE);
  tap_body(value.x+8,value.y+8);
  strcpy(tool_log_editor(),"\"a'b\"");
  assert(tool_log_key(KEY_ENTER,true,false,w,h));
  assert(log_view.waiting && !json_filter.invalid);
  page_wire(log_view.nonce,0,1,true,true,"y\ti\tq\t");
  assert(log_view.loaded && log_view.total == 1);
  copy_watch_command();
  char command[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(command));
  assert(strstr(command," --pointer '/網路/連線' --source 'stdout' --equals '\"a'\\''b\"'"));
  save_picture(getenv("AOS_TOOL_LOG_JSON_SCREENSHOT"));
  assert(tool_log_key(KEY_ESCAPE,true,false,w,h));
  assert(!json_filter.open && !json_filter.active && log_view.waiting);
  page(log_view.nonce,0,60,true,true);
  assert(!filter.can_filter_json && log_view.loaded);
}

static void check_live_activity(void) {
  on_frame(TOOL_ACTIVITY_FRAME,"get_weather · nproc");
  paint();
  assert(*desktop_running_tools() && !active_tools.count);
  assert(!occlusion_hint_box(WIN_TOOL_LOG,T_tool_activity_title).w);
  on_frame(TOOL_ACTIVITY_FRAME,"v1\tstart\ncli\tmemory_status\ncli\tcpu_activity\nsystem\tstat\ndesktop\tlist_apps\n");
  assert(active_tools.count==4 && !strcmp(active_tools.rows[2].scope,"system"));
  assert(!strcmp(desktop_running_tools(),"memory_status · cpu_activity · stat · list_apps"));
  paint();
  struct ControlRect hint = occlusion_hint_box(WIN_TOOL_LOG,T_tool_activity_title);
  const struct Window *window = window_get(WIN_TOOL_LOG);
  struct ControlRect button = activity_button(window->w-4);
  assert(hint.w==button.w && hint.h==button.h && hint.x==window->x+2+button.x);
  tap_body(button.x+12,button.y+12);
  assert(active_tools.open && !tool_log_find());
  paint();
  assert(occlusion_hint_box(WIN_TOOL_LOG,T_back).w);
  save_picture(getenv("AOS_TOOL_ACTIVITY_SCREENSHOT"));
  active_tools.started = 1;
  on_frame(TOOL_ACTIVITY_FRAME,"v1\tupdate\ncli\tcpu_activity\nsystem\tstat\n");
  assert(active_tools.count==2 && active_tools.started==1 &&
         !strcmp(active_tools.rows[0].name,"cpu_activity"));
  tool_log_tick(1501);
  assert(active_tools.next_redraw==2001);
  tool_log_tick(1800);
  assert(active_tools.next_redraw==2001);
  on_frame(TOOL_ACTIVITY_FRAME,"");
  assert(active_tools.open && !active_tools.count && !*desktop_running_tools());
  paint();
  assert(linux_surface_key(KEY_ESCAPE,true) && linux_surface_key(KEY_ESCAPE,false));
  assert(!active_tools.open && log_view.loaded);

  on_frame(TOOL_ACTIVITY_FRAME,"v1\tstart\ncli\tmemory_status\n");
  assert(linux_surface_key(KEY_F7,true) && linux_surface_key(KEY_F7,false));
  assert(active_tools.open);
  on_frame('P',"0");
  assert(!active_tools.count && !*desktop_running_tools());
  assert(linux_surface_key(KEY_F7,true) && linux_surface_key(KEY_F7,false));
  assert(!active_tools.open);
  on_frame(TOOL_ACTIVITY_FRAME,"v1\tstart\ncli\tbad\tname\n");
  assert(!active_tools.count && !*desktop_running_tools());
  on_frame(TOOL_ACTIVITY_FRAME,"v2\tstart\t0\t2\napple\tcalculate\napple\ttext_stats\n");
  assert(active_tools.total==4 && active_tools.queued==2 && active_tools.count==2);
  assert(!strncmp(desktop_running_tools(),"0/4",3) && strstr(desktop_running_tools()," · calculate · text_stats"));
  assert(linux_surface_key(KEY_F7,true) && linux_surface_key(KEY_F7,false));
  const uint64_t started = active_tools.started;
  on_frame(TOOL_ACTIVITY_FRAME,"v2\tupdate\t2\t2\n");
  assert(active_tools.open && !active_tools.count && active_tools.queued==2);
  assert(!strncmp(desktop_running_tools(),"2/4",3) && strlen(desktop_running_tools())>3);
  paint();
  on_frame(TOOL_ACTIVITY_FRAME,"v2\tupdate\t2\t1\napple\tcalculate\n");
  assert(active_tools.started==started && active_tools.completed==2 && active_tools.total==4);
  assert(!strncmp(desktop_running_tools(),"2/4",3) && strstr(desktop_running_tools()," · calculate"));
  paint();
  save_picture(getenv("AOS_TOOL_BATCH_SCREENSHOT"));
  assert(linux_surface_key(KEY_ESCAPE,true) && linux_surface_key(KEY_ESCAPE,false));
  const char *invalid[]={"v2\tupdate\t", "v2\tstart\t0\t0\n", "v2\tstart\t0\t1\nbad\n",
                        "v2\tstart\t8\t1\n", "v2\tupdate\t1\t22\n", "v2\tstart\t0\t0\ncli\tx\targ\n"};
  for (unsigned i=0;i<sizeof invalid/sizeof *invalid;i++) {
    on_frame(TOOL_ACTIVITY_FRAME,invalid[i]);
    assert(!active_tools.count && !active_tools.total && !*desktop_running_tools());
  }
  puts("批次完成數、排隊中、補位、計時及格式檢查通過。");
  puts("舊版狀態、平行工具清單、批次計時、鍵盤與滑鼠開啟、結束及異常封包通過。");
}

static void check_result_field(int w) {
  assert(!field_available());
  tool_log_sync();
  assert(log_view.nonce & TOOL_LOG_RESULT_FIELD);
  page_wire(log_view.nonce,0,60,true,true,"h\tf\t");
  assert(field_available());
  paint();
  assert(occlusion_hint_box(WIN_TOOL_LOG,T_tool_log_field).w==40);
  size_t raw_page = detail.page, raw_top = detail.top;
  tap_body(field_button(w).x+12,20);
  assert(field.open && tool_log_editor() && !keyboard_visible());
  desktop_clipboard_paste("/items/0/名稱");
  assert(linux_surface_key(KEY_ENTER,true) && field.status=='w' && !tool_log_editor());
  assert(!strcmp(field.query,"/items/0/名稱"));
  unsigned old_nonce = field.nonce;
  struct ControlRect source = result_field_source(w);
  tap_body(source.x+10,source.y+10);
  assert(field.stdout_source && field.status=='w' && field.nonce!=old_nonce);
  char frame[256];
  snprintf(frame,sizeof frame,"j\t%u\t%s\tr\nstale",old_nonce,detail.row.reference);
  on_frame(TOOL_LOG_FRAME,frame);
  assert(field.status=='w' && !field.body);
  snprintf(frame,sizeof frame,"j\t%u\t%s\tr\nnull",field.nonce,detail.row.reference);
  on_frame(TOOL_LOG_FRAME,frame);
  paint();
  assert(field.status=='r' && !strcmp(field.body,"null"));
  assert(occlusion_hint_box(WIN_TOOL_LOG,T_tool_log_field_copy).w==40);
  save_picture(getenv("AOS_TOOL_FIELD_SCREENSHOT"));
  shortcut(KEY_COPY);
  char copied[DESKTOP_EDIT_BYTES];
  assert(field.copied && clipboard_paste(copied) && !strcmp(copied,"null"));
  assert(linux_surface_key(KEY_F5,true) && field.status=='w');
  snprintf(frame,sizeof frame,"j\t%u\t%s\tn\n",field.nonce,detail.row.reference);
  on_frame(TOOL_LOG_FRAME,frame);
  assert(field.status=='n' && !copy_available());
  assert(linux_surface_key(KEY_ESCAPE,true) && !field.open && !field.body);
  on_frame(TOOL_LOG_FRAME,frame);
  assert(!field.status && detail.open && detail.page==raw_page && detail.top==raw_top);
  tool_log_sync();
  assert(log_view.nonce & TOOL_LOG_FIELD_PAGES);
  page_wire(log_view.nonce,0,60,true,true,"h\tJ\tf\t");
  assert(filter.field_pages);
  assert(linux_surface_key(KEY_F8,true) && field.open && tool_log_editor());
  desktop_clipboard_paste("/long");
  assert(linux_surface_key(KEY_ENTER,true) && field.status=='w');
  snprintf(frame,sizeof frame,"J\t0\t2\t%u\t%s\tr\n第一頁",field.nonce,detail.row.reference);
  on_frame(TOOL_LOG_FRAME,frame);
  paint();
  assert(field.pages==2 && field.next==1 && !strcmp(field.body,"第一頁"));
  assert(occlusion_hint_box(WIN_TOOL_LOG,T_tool_log_result_copy).w==40);
  assert(linux_surface_key(KEY_RIGHT,true) && field.status=='w' && field.offset==1);
  on_frame(TOOL_LOG_FRAME,frame);
  assert(field.status=='w' && !field.body);
  snprintf(frame,sizeof frame,"J\t1\t2\t%u\t%s\tr\n第二頁",field.nonce,detail.row.reference);
  on_frame(TOOL_LOG_FRAME,frame);
  paint();
  assert(!field.next && field.pages==2 && !strcmp(field.body,"第二頁"));
  shortcut(KEY_COPY);
  assert(clipboard_paste(copied) && !strcmp(copied,"第二頁"));
  struct ControlRect back=compare_page_button(w,window_get(WIN_TOOL_LOG)->h-36,false);
  tap_body(back.x+10,back.y+10);
  assert(field.offset==0 && field.status=='w');
  assert(linux_surface_key(KEY_ESCAPE,true) && !field.open);
  assert(linux_surface_key(KEY_F8,true) && field.open && tool_log_editor());
  assert(linux_surface_key(KEY_F8,true) && !field.open);
  shortcut(KEY_COPY);
  assert(detail.copied && clipboard_paste(copied) && !strcmp(copied,detail.body));
  puts("JSON 欄位查詢通過來源切換、過期封包、null、欄位缺少、複製與原頁復原。");
}

static void check_comparison(void) {
  tool_log_clear();
  tool_log_open();
  tool_log_sync();
  assert(log_view.nonce & TOOL_LOG_RESULT_COMPARE);
  page_wire(log_view.nonce,0,2,true,true,"h\tg\tf\t");
  const struct Window *window = window_get(WIN_TOOL_LOG);
  int w = window->w-4, h = window->h-40;
  open_detail(0);
  result(detail.nonce,0,1,detail.row.reference,'r',"{\"value\":0}");
  paint();
  assert(occlusion_hint_box(WIN_TOOL_LOG,T_tool_log_compare_pin).w==40);
  struct ControlRect pin = compare_base_button(w,h);
  tap_body(pin.x+12,pin.y+12);
  assert(current_is_base());
  paint();
  assert(occlusion_hint_box(WIN_TOOL_LOG,T_tool_log_compare_clear).w==40);
  tool_log_hide_result();
  open_detail(1);
  result(detail.nonce,0,1,detail.row.reference,'r',"{\"value\":1}");
  assert(comparison_available());
  paint();
  struct ControlRect start = compare_open_button(w,h);
  tap_body(start.x+12,start.y+12);
  assert(field.open && field.comparing && field.status=='w' && field.offset==0);
  char reply[256];
  unsigned nonce = field.nonce;
  snprintf(reply,sizeof reply,"G\t%s\t0\t0\t4\t%u\t%s\tr\nwrong base",
           detail.row.reference,nonce,detail.row.reference);
  on_frame(TOOL_LOG_FRAME,reply);
  assert(field.status=='w' && !field.body);
  snprintf(reply,sizeof reply,"G\t%s\t0\t0\t4\t%u\t%s\tr\n@ \"/value\"\n  - 0\n  + 1\n",
           comparison_base.reference,nonce,detail.row.reference);
  on_frame(TOOL_LOG_FRAME,reply);
  assert(field.status=='r' && field.next==4);
  paint();
  assert(occlusion_hint_box(WIN_TOOL_LOG,T_next).w==40);
  save_picture(getenv("AOS_TOOL_COMPARE_SCREENSHOT"));
  char copy[DESKTOP_EDIT_BYTES];
  shortcut(KEY_COPY);
  assert(clipboard_paste(copy) && !strcmp(copy,field.body));
  assert(linux_surface_key(KEY_RIGHT,true) && field.status=='w' && field.offset==4);
  on_frame(TOOL_LOG_FRAME,reply);
  assert(field.status=='w' && !field.body);
  snprintf(reply,sizeof reply,"G\t%s\t4\t0\t0\t%u\t%s\tr\n@ \"/next\"\n  + null\n",
           comparison_base.reference,field.nonce,detail.row.reference);
  on_frame(TOOL_LOG_FRAME,reply);
  assert(field_can_page(false) && !field_can_page(true));
  assert(linux_surface_key(KEY_LEFT,true) && field.status=='w' && field.offset==0);
  assert(linux_surface_key(KEY_ESCAPE,true) && !field.open && !field.body && detail.open);
  assert(linux_surface_key(KEY_F12,true) && field.open && field.comparing);
  struct ControlRect input=result_field_input(w);
  tap_body(input.x+10,input.y+10);
  assert(tool_log_editor());
  desktop_clipboard_paste("[\"/items\",\"/id\"]");
  assert(linux_surface_key(KEY_ENTER,true) && field.status=='w');
  assert(!strcmp(field.query,"[\"/items\",\"/id\"]"));
  snprintf(reply,sizeof reply,"G\t%s\t0\t0\t0\t%u\t%s\tk\n",
           comparison_base.reference,field.nonce,detail.row.reference);
  on_frame(TOOL_LOG_FRAME,reply);
  assert(field.status=='k' && !field.body);
  paint();
  on_frame('C',"comparison-closed");
  assert(!field.open && !field.body && !*comparison_base.reference);
  puts("工具結果比對通過基準選取、封包配對、分頁、複製與對話範圍隔離。");
}

static void check_result_search(int w,int h,const char *body) {
  assert(!filter.result_search);
  shortcut(KEY_F);
  assert(!search.open && !tool_log_editor());
  tool_log_sync();
  assert(log_view.nonce & TOOL_LOG_RESULT_SEARCH);
  page_wire(log_view.nonce,0,60,true,true,"e\tv\tf\t");
  assert(filter.result_search && filter.result_export);
  paint();
  struct ControlRect save = occlusion_hint_box(WIN_TOOL_LOG,T_tool_log_export);
  assert(save.w==40);
  tap_body(export_button(w).x+12,20);
  assert(detail.export_state=='w' && detail.export_nonce);
  unsigned export_nonce = detail.export_nonce;
  shortcut(KEY_S);
  assert(detail.export_state=='w' && detail.export_nonce==export_nonce);
  char exported[128];
  snprintf(exported,sizeof exported,"x\t%u\ts\t/tmp/Tool Result.json",export_nonce+1);
  on_frame(TOOL_LOG_FRAME,exported);
  assert(detail.export_state=='w' && !*detail.export_path);
  snprintf(exported,sizeof exported,"x\t%u\ts\t/tmp/Tool Result.json",export_nonce);
  on_frame(TOOL_LOG_FRAME,exported);
  assert(detail.export_state=='s' && !strcmp(detail.export_path,"/tmp/Tool Result.json"));
  paint();
  assert(occlusion_hint_box(WIN_TOOL_LOG,T_plan_report_folder).w==40);
  shortcut(KEY_S);
  assert(detail.export_state=='w' && detail.export_nonce!=export_nonce);
  snprintf(exported,sizeof exported,"x\t%u\te",detail.export_nonce);
  on_frame(TOOL_LOG_FRAME,exported);
  assert(detail.export_state=='e' && !*detail.export_path);
  paint();
  assert(occlusion_hint_box(WIN_TOOL_LOG,T_tool_log_export_failed).w==40);
  struct ControlRect shortcut_box = occlusion_hint_box(WIN_TOOL_LOG,T_terminal_find);
  assert(shortcut_box.w == 40);
  tap_body(result_find_button(w).x+12,20);
  assert(search.open && tool_log_editor() && !keyboard_visible());
  desktop_clipboard_paste("原始");
  tool_log_tick(hal.millis());
  assert(search.due && !search.waiting);
  tool_log_tick(search.due-1);
  assert(!search.waiting);
  tool_log_tick(search.due);
  assert(search.waiting && !strcmp(search.query,"原始"));
  unsigned old = search.nonce;
  snprintf(tool_log_editor(),DESKTOP_EDIT_BYTES,"查找🤝");
  char response[RESULT_BYTES+140];
  snprintf(response,sizeof response,"s\t%u\t%s\tn\n",old,detail.row.reference);
  on_frame(TOOL_LOG_FRAME,response);
  assert(search.waiting && !search.status);
  assert(linux_surface_key(KEY_ENTER,true) && !tool_log_editor() && search.waiting && search.nonce != old);
  on_frame(TOOL_LOG_FRAME,response);
  assert(search.waiting);
  snprintf(response,sizeof response,"s\t%u\t%s\tr\t0\t2\t8\t18\t1\t2\n查找🤝",
           search.nonce,detail.row.reference);
  on_frame(TOOL_LOG_FRAME,response);
  assert(search.waiting && !search.mark_end);
  size_t from = strlen(body), to = from+strlen("查找🤝");
  snprintf(response,sizeof response,"s\t%u\t%s\tr\t1\t2\t%zu\t%zu\t%zu\t%zu\n%s查找🤝",
           search.nonce,detail.row.reference,4096+from,4096+to,from,to,body);
  on_frame(TOOL_LOG_FRAME,response);
  assert(!search.waiting && detail.page==1 && search.mark_start==from && search.mark_end==to);
  paint();
  assert(detail.top > 0 && !search.reveal);
  int row = 0;
  wrap_highlight(22,0,w-40,detail.body,1,0,INK,from,to,&row);
  const struct Window *log = window_get(WIN_TOOL_LOG);
  int x = log->x+2+22, y = log->y+36+LINUX_STATUS_HEIGHT+result_top()+row-(int)detail.top;
  int ink_width = text_width("查找🤝");
  assert(x >= 0 && x+ink_width < WIDTH && y >= 0 && y+16 < HEIGHT);
  uint32_t highlight_color=theme_resolve(TINT);
  unsigned highlights = 0;
  for (int yy=y; yy<y+16; ++yy)
    for (int xx=x; xx<x+ink_width; ++xx)
      if ((pixels[(size_t)yy*WIDTH+xx]&0xffffffu)==highlight_color) ++highlights;
  assert(highlights > 20);
  save_picture(getenv("AOS_TOOL_LOG_FIND_SCREENSHOT"));
  resize_log(log->min_w,log->min_h);
  for (unsigned locale=0; locale<UI_LANGUAGE_COUNT; ++locale) {
    desktop_set_language(locale);
    paint();
    assert(!search.reveal && detail.top > 0);
    const unsigned titles[] = {T_terminal_find,T_hint_previous_match,T_hint_next_match,T_hint_close_search};
    for (unsigned i=0; i<sizeof titles/sizeof *titles; ++i) {
      struct ControlRect hint = occlusion_hint_box(WIN_TOOL_LOG,titles[i]);
      assert(hint.w>0 && hint.x>=log->x && hint.y>=log->y &&
             hint.x+hint.w<=log->x+log->w && hint.y+hint.h<=log->y+log->h && *tr(titles[i]));
    }
  }
  desktop_set_language(1);
  resize_log(w+4,h+40);

  unsigned current = search.nonce;
  assert(tool_log_key(KEY_F3,true,true,w,h) && search.waiting && search.nonce!=current);
  snprintf(response,sizeof response,"s\t%u\t%s\tn\n",search.nonce,detail.row.reference);
  on_frame(TOOL_LOG_FRAME,response);
  assert(!search.waiting && search.status=='n' && search.mark_end==to);
  assert(linux_surface_key(KEY_ESCAPE,true) && detail.open && !search.open && !search.mark_end);
}

static void check_file_output(int w) {
  assert(!detail.file_available && !tool_log_export_file(false));
  request_detail(0);
  assert(detail.nonce & TOOL_LOG_FILE_EXPORT);
  result(detail.nonce,0,1,detail.row.reference,'a',"已確認的寫入");
  assert(detail.status=='r' && detail.file_available);
  paint();
  assert(occlusion_hint_box(WIN_TOOL_LOG,T_tool_log_file_export).w==40);
  tap_body(file_button(w).x+12,20);
  assert(detail.export_state=='w' && detail.export_file);
  char reply[160];
  snprintf(reply,sizeof reply,"x\t%u\ts\t/tmp/其他工具.json",detail.export_nonce);
  on_frame(TOOL_LOG_FRAME,reply);
  assert(detail.export_state=='w');
  snprintf(reply,sizeof reply,"a\t%u\te",detail.export_nonce);
  on_frame(TOOL_LOG_FRAME,reply);
  assert(detail.export_state=='e');
  on_key(KEY_LEFT_SHIFT,true);
  shortcut(KEY_S);
  on_key(KEY_LEFT_SHIFT,false);
  assert(detail.export_state=='w' && detail.export_file);
  snprintf(reply,sizeof reply,"a\t%u\ts\t/tmp/Output_測試.md",detail.export_nonce);
  on_frame(TOOL_LOG_FRAME,reply);
  assert(detail.export_state=='s' && !strcmp(detail.export_path,"/tmp/Output_測試.md"));
  paint();
  assert(occlusion_hint_box(WIN_TOOL_LOG,T_plan_report_folder).w==40);
  assert(occlusion_hint_box(WIN_TOOL_LOG,T_tool_log_export).w==40);
}

int main(int argc, char **argv) {
  assert(argc == 2 && linux_font_load(argv[1]) >= 2);
  assert(!setenv("TZ","UTC0",1));
  tzset();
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
  assert(first & TOOL_LOG_RECORDED_AT);
  page(first+1,0,60,true,true);
  assert(log_view.waiting && !log_view.loaded);
  char malformed[96];
  snprintf(malformed,sizeof malformed,"f\t%u\t0\t1\nr\tcli\tnproc\t4294967296\n",first);
  on_frame(TOOL_LOG_FRAME,malformed);
  assert(log_view.waiting && !log_view.loaded);
  page(first,0,60,true,true);
  assert(log_view.loaded && !log_view.waiting && log_view.total == 60 && log_view.count == ROWS);
  assert(filter.protocol == FILTERABLE);
  paint();
  const struct ControlRect stats_button = summary_button(window_get(WIN_TOOL_LOG)->w-4);
  assert(occlusion_hint_box(WIN_TOOL_LOG,T_tool_log_summary).w);
  int normal_top = list_top();
  tap_body(stats_button.x+6,stats_button.y+6);
  unsigned stats_nonce = log_view.nonce;
  assert(filter.summary && (stats_nonce & TOOL_LOG_HISTORY_SUMMARY));
  assert(list_top()==normal_top+SUMMARY_HEIGHT-36);
  const char *stats_prefix = "f\t";
  page_wire(stats_nonce+1,0,60,true,true,stats_prefix);
  assert(!log_view.stats.valid && log_view.waiting);
  page_wire(stats_nonce,0,59,true,true,stats_prefix);
  assert(!log_view.stats.valid && log_view.waiting);
  page_wire(stats_nonce,0,60,true,true,stats_prefix);
  assert(log_view.stats.valid && log_view.stats.tools==60 && log_view.stats.timed==3);
  assert(log_view.stats.maximum==68000 && log_view.stats.sum==69350);
  paint();
  const struct Window *summary_log = window_get(WIN_TOOL_LOG);
  int original_w = summary_log->w, original_h = summary_log->h;
  resize_log(summary_log->min_w,summary_log->min_h);
  for (unsigned locale=0; locale<UI_LANGUAGE_COUNT; ++locale) {
    desktop_set_language(locale);
    paint();
    assert(occlusion_hint_box(WIN_TOOL_LOG,T_tool_log_summary).w);
    assert(layout(summary_log->w-4,summary_log->h-40).rows>0);
  }
  desktop_set_language(1);
  filter.can_filter_json = true;
  json_filter.open = true;
  paint();
  assert(filter.compact_summary && layout(summary_log->w-4,summary_log->h-40).rows>0);
  struct ControlRect compact_box = summary_area(summary_log->w-4);
  tap_body(compact_box.x+10,compact_box.y+12);
  assert(filter.summary_row==1);
  json_filter.open = filter.can_filter_json = false;
  resize_log(original_w,original_h);
  assert(linux_surface_key(KEY_F11,true));
  linux_surface_key(KEY_F11,false);
  assert(!filter.summary && list_top()==normal_top);
  page(log_view.nonce,0,60,true,true);
  assert(!audit_available());
  on_frame(TOOL_LOG_FRAME,"z\tcapability");
  paint();
  assert(audit_available() && occlusion_hint_box(WIN_TOOL_LOG,T_tool_log_audit_export).w);
  const struct ControlRect audit_action = audit_button(window_get(WIN_TOOL_LOG)->w-4);
  tap_body(audit_action.x+6,audit_action.y+6);
  assert(output_folder.state=='w');
  const unsigned audit_nonce = output_folder.nonce;
  char audit_reply[96];
  snprintf(audit_reply,sizeof audit_reply,"z\t%u\ts\t/tmp/audit.json",audit_nonce+1);
  on_frame(TOOL_LOG_FRAME,audit_reply);
  assert(output_folder.state=='w');
  snprintf(audit_reply,sizeof audit_reply,"z\t%u\ts\t/tmp/audit.json",audit_nonce);
  on_frame(TOOL_LOG_FRAME,audit_reply);
  assert(output_folder.state=='s' && !strcmp(output_folder.path,"/tmp/audit.json"));
  output_folder.state = 0;
  assert(!strcmp(log_view.rows[0].name,"tool_0") && log_view.rows[3].state == 'u');
  char recorded_at[32];
  assert(format_recorded_at(&log_view.rows[0],recorded_at,false) && !strcmp(recorded_at,"11-14 22:13:20"));
  assert(!format_recorded_at(&log_view.rows[1],recorded_at,false));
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
  check_output_filter();
  check_json_filter();
  check_live_activity();
  paint();
  assert(window_focus() == WIN_TOOL_LOG && *log_view.rows[0].reference);
  struct ControlRect watch = watch_button(window_get(WIN_TOOL_LOG)->w-4);
  struct ControlRect watch_hint = occlusion_hint_box(WIN_TOOL_LOG,T_tool_log_watch_command);
  assert(watch_hint.w==watch.w && watch_hint.h==watch.h);
  tap_body(watch.x+8,watch.y+8);
  char watch_command[CLIPBOARD_CAPACITY];
  const char *watch_expected =
    "sudo /opt/agenticos/agenticos --tool-log --watch --data-dir /var/lib/agenticos-dev/home/.local/share/agenticos"
    " --thread first-conversation";
  assert(filter.watch_copied && clipboard_paste(watch_command) && !strcmp(watch_command,watch_expected));
  filter.latest = true;
  filter.mode = 1;
  strcpy(filter.query,"a'b$(literal)");
  assert(linux_surface_key(KEY_F8,true));
  assert(clipboard_paste(watch_command) && !strncmp(watch_command,watch_expected,strlen(watch_expected)));
  assert(!strcmp(watch_command+strlen(watch_expected)," --latest-question --state failed --name 'a'\\''b$(literal)'"));
  filter.latest = false;
  filter.mode = 0;
  filter.query[0] = 0;
  tap_body(35,list_top()+7);
  assert(detail.open && detail.waiting && !strcmp(detail.row.name,"tool_0"));
  assert(format_recorded_at(&detail.row,recorded_at,true) &&
         !strcmp(recorded_at,"2023-11-14 22:13:20") && result_top()==RESULT_TOP);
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
  struct ControlRect copy = copy_button(client_w);
  struct ControlRect copy_hint = occlusion_hint_box(WIN_TOOL_LOG,T_tool_log_result_copy);
  assert(copy_hint.w == copy.w && copy_hint.h == copy.h);
  tap_body(copy.x+8,copy.y+8);
  assert(detail.copied && clipboard_paste(copied) && !strcmp(copied,initial));
  struct ControlRect next = detail_arrow(client_w,true);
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
  check_result_field(client_w);
  check_result_search(client_w,client_h,initial);
  check_file_output(client_w);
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
  tool_log_tick(log_view.sent+WAIT_MS);
  assert(log_view.failed && !log_view.waiting);
  paint();
  assert(occlusion_hint_box(WIN_TOOL_LOG,T_hardware_refresh).w == 40);
  struct ControlRect retry = list_retry();
  tap_body(retry.x+retry.w/2,retry.y+retry.h/2);
  assert(!log_view.failed && log_view.waiting && filter.mode == 1);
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
  assert(linux_surface_key(KEY_F11,true));
  linux_surface_key(KEY_F11,false);
  assert(filter.summary);
  page_wire(log_view.nonce,0,60,false,false,"q\t");
  assert(!filter.summary && !summary_available() && log_view.total==60 && !log_view.waiting);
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
  tool_log_open_outputs(8);
  assert(filter.outputs && filter.message==8 && log_view.waiting);
  char files_frame[256];
  snprintf(files_frame,sizeof files_frame,"o\t%u\t0\t2\n1:%032u\t/已完成.md\n2:%032u\t/資料.csv\n",
           log_view.nonce+1,1u,2u);
  on_frame(TOOL_LOG_FRAME,files_frame);
  assert(log_view.waiting);
  snprintf(files_frame,sizeof files_frame,"o\t%u\t0\t2\n1:%032u\t/已完成.md\n2:%032u\t/資料.csv\n",
           log_view.nonce,1u,2u);
  on_frame(TOOL_LOG_FRAME,files_frame);
  assert(log_view.loaded && log_view.total==2 && !strcmp(log_view.rows[1].path,"/資料.csv"));
  struct ControlRect save_all = catalog_button(window_get(WIN_TOOL_LOG)->w);
  tap_body(save_all.x+4,save_all.y+4);
  assert(output_folder.state=='w' && !detail.open);
  unsigned previous_folder = output_folder.nonce;
  tool_log_tick(output_folder.sent+WAIT_MS);
  assert(output_folder.state=='e');
  shortcut(KEY_S);
  assert(output_folder.state=='w' && output_folder.nonce!=previous_folder);
  snprintf(files_frame,sizeof files_frame,"b\t%u\ts\t/tmp/Old_Folder",previous_folder);
  on_frame(TOOL_LOG_FRAME,files_frame);
  assert(output_folder.state=='w' && !*output_folder.path);
  snprintf(files_frame,sizeof files_frame,"b\t%u\ts\t/tmp/Output_Files_test",output_folder.nonce);
  on_frame(TOOL_LOG_FRAME,files_frame);
  assert(output_folder.state=='s' && !strcmp(output_folder.path,"/tmp/Output_Files_test"));
  assert(linux_surface_key(KEY_HOME,true) && linux_surface_key(KEY_DOWN,true));
  assert(linux_surface_key(KEY_ENTER,true));
  assert(detail.waiting && detail.save_on_load && !strcmp(detail.row.path,"/資料.csv"));
  result(detail.nonce,0,1,detail.row.reference,'a',"已確認寫入");
  assert(!detail.save_on_load && detail.export_file && detail.export_state=='w');
  snprintf(files_frame,sizeof files_frame,"a\t%u\ts\t/tmp/Output_資料.csv",detail.export_nonce);
  on_frame(TOOL_LOG_FRAME,files_frame);
  assert(detail.export_state=='s' && !strcmp(detail.export_path,"/tmp/Output_資料.csv"));
  assert(linux_surface_key(KEY_ESCAPE,true) && !detail.open && filter.outputs);
  tap_body(save_all.x+4,save_all.y+4);
  assert(window_get(WIN_FILES)->open);
  window_close(WIN_FILES);
  on_frame('@',"simple");
  occlusion_deliver_messages();
  assert(!window_get(WIN_TOOL_LOG)->open && !log_view.loaded && !output_folder.state);
  on_frame('@',"advanced");
  check_comparison();
  puts("整組成果可由滑鼠或快捷鍵儲存，並在檔案管理員開啟。");
  puts("工具紀錄的名稱、狀態與訊息範圍、當頁複製、舊版及私密結果驗證通過。");
  puts("最近提問可用觸控與鍵盤切換，重新載入同一對話時保留範圍，切換對話時重設。");
  puts("跨頁搜尋、命中高亮、過期回覆隔離與四語系最小尺寸驗證通過。");
}
