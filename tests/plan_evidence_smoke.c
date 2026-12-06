/* 透過正式桌面事件與畫布驗證計畫的工具證據。 */
#undef NDEBUG
#include "../linux/plan-view.c"
#include "../linux/font.h"
#include <assert.h>

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t canvas[WIDTH*HEIGHT], pixels[WIDTH*HEIGHT];
void occlusion_begin(uint32_t *,int,int);
void occlusion_finish(uint32_t *);

static void draw(const char *path) {
  occlusion_begin(canvas,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  occlusion_finish(pixels);
  if (!path) return;
  FILE *file = fopen(path,"wb");
  assert(file);
  fprintf(file,"P6\n%d %d\n255\n",WIDTH,HEIGHT);
  for (size_t i = 0; i < WIDTH*HEIGHT; ++i) {
    fputc(pixels[i]>>16&255,file);
    fputc(pixels[i]>>8&255,file);
    fputc(pixels[i]&255,file);
  }
  assert(!fclose(file));
}

static void tap(int x,int y) {
  const struct Window *p = window_get(WIN_PLANS);
  assert(linux_surface_tap(p->x+2+x,p->y+36+y,WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
}

static void reply(unsigned nonce,const char *text) {
  char frame[16385];
  int bytes = snprintf(frame,sizeof frame,"%u\t%s",nonce,text);
  assert(bytes > 0 && (size_t)bytes < sizeof frame);
  on_frame(PLAN_EVIDENCE_FRAME,frame);
}

static void compare_reply(unsigned nonce,const char *text) {
  char frame[4096];
  int bytes = snprintf(frame,sizeof frame,"%u\t%s",nonce,text);
  assert(bytes > 0 && (size_t)bytes < sizeof frame);
  on_frame(PLAN_COMPARE_FRAME,frame);
}

static void plan_range_reply(unsigned nonce,size_t first,size_t total,bool completed) {
  char frame[16385];
  int bytes = snprintf(frame,sizeof frame,"r\t%u\t%zu\t%zu\n",nonce,first,total);
  for (size_t i=first; i<total && i-first<PLAN_LIST_ROWS; ++i) {
    bool done = completed && i+1 == total;
    int size = snprintf(frame+bytes,sizeof frame-(size_t)bytes,
        "f638c53a-4ed4-4d21-9108-%012zu\t%s\t%d\t2\t%s\t\t測試計畫 %zu\n",
        i,done ? "done" : i%2 ? "running" : "paused",done ? 2 : 1,i%2 ? "10:30:23" : "",i);
    assert(size > 0 && (size_t)(bytes+size) < sizeof frame);
    bytes += size;
  }
  on_frame('[',frame);
}

static void verify_plan_list(void) {
  plan_view_open();
  on_frame('[',"1\t22\t1\t127");
  draw(NULL);
  assert(view == LIST && plan_list.supported && plan_list.waiting && !plan_list.loaded);
  unsigned request = plan_list.nonce;
  plan_range_reply(request+1,0,127,false);
  assert(plan_list.waiting && !plan_list.loaded);
  plan_range_reply(request,0,127,false);
  assert(!plan_list.waiting && plan_list.count == PLAN_LIST_ROWS && plan_list.total == 127 && plan_active());

  const struct Window *p = window_get(WIN_PLANS);
  int w = p->w-4, h = p->h-40;
  struct ListView list = plan_list_rows(w,h);
  assert(list.rows > 6);
  linux_window_scroll(p->x+45,p->y+36+PLAN_LIST_TOP+28,5);
  assert(plan_list.top == 5 && scroll_bar_visible(&plan_list.scroll));
  plan_evidence_tick(plan_list.scroll.expires);
  assert(!scroll_bar_visible(&plan_list.scroll));
  assert(linux_surface_key(KEY_PAGEDOWN,true) && plan_list.top == 5+(size_t)list.rows);

  struct ScrollBar bar = plan_list_bar(w,h);
  tap(bar.track.x+8,bar.thumb.y+5);
  assert(plan_list.scroll.dragging);
  assert(plan_evidence_motion(bar.track.y+bar.track.h,false,w,h));
  assert(!plan_list.scroll.dragging && plan_list.top == bar.last);
  assert(linux_surface_key(KEY_END,true) && plan_list.cursor == 126);
  draw(NULL);
  assert(plan_list.waiting && plan_list.nonce != request);
  plan_range_reply(plan_list.nonce,79,127,false);
  assert(!plan_list.waiting && plan_list_row(126) && !strcmp(plan_list_row(126)->goal,"測試計畫 126"));
  on_frame('[',"1\t22\t0\t127");
  draw(NULL);
  assert(plan_list.waiting && plan_list.cursor == 126 && plan_list_row(126)->done == 1);
  plan_range_reply(plan_list.nonce,79,127,true);
  assert(!plan_list.waiting && plan_list.top == bar.last && plan_list.cursor == 126 && plan_list_row(126)->done == 2);
  draw(getenv("AOS_PLAN_LIST_SCREENSHOT"));
  assert(linux_surface_key(KEY_ENTER,true) && view == DETAIL);
  on_frame('=',"f638c53a-4ed4-4d21-9108-000000000126\tdone\t2\t2\t測試計畫 126");
  tap(23,18);
  assert(view == LIST && plan_list.top == bar.last && plan_list.cursor == 126);
  assert(linux_surface_key(KEY_HOME,true) && !plan_list.top && !plan_list.cursor);
  draw(NULL);
  plan_evidence_tick(plan_list.sent+EVIDENCE_WAIT_MS);
  assert(!plan_list.waiting && plan_list.failed);
  assert(linux_surface_key(KEY_F5,true));
  draw(NULL);
  assert(plan_list.waiting && !plan_list.failed);
  plan_range_reply(plan_list.nonce,0,127,false);
  assert(plan_list_row(0) && !strcmp(plan_list_row(0)->goal,"測試計畫 0"));
  on_frame('[',"1\t2\t0");
  on_frame(']',"f638c53a-4ed4-4d21-9108-000000000126\tready\t0\t2\t早期服務的計畫");
  assert(!plan_list.supported && !plan_list.rows && count == 1 && !strcmp(rows[0].goal,"早期服務的計畫"));
  draw(NULL);
  window_close(WIN_PLANS);
  assert(!plan_list.rows && !plan_list.waiting);
  puts("計畫清單通過長列表、即時狀態、滑鼠捲輪、捲軸、鍵盤、返回位置與讀取重試。");
}

int main(int argc,char **argv) {
  assert(argc == 2 && linux_font_load(argv[1]) >= 2);
  desktop_set_language(1);
  draw(NULL);
  window_close(WIN_WIFI);
  on_frame('{',"open");
  on_frame('=',"f638c53a-4ed4-4d21-9108-b75d2bd682d5\tpaused\t0\t4\t盤點本機硬體");
  on_frame('+',"0\t核對根目錄的磁碟容量");
  on_frame(PLAN_BATCH_PROGRESS_FRAME,"f638c53a-4ed4-4d21-9108-b75d2bd682d5\t1\t4");
  assert(batch_done == 1 && batch_total == 4 && !plan_active());
  draw(getenv("AOS_PLAN_PAUSED_BATCH_SCREENSHOT"));
  const struct Window *window = window_get(WIN_PLANS);
  int w = window->w-4, h = window->h-40;
  tap(80,113);
  on_frame('%',"已保存 CPU、磁碟容量與程序讀值。");
  tap(w-92,22);
  assert(view == READINGS && evidence.waiting);
  unsigned list = evidence.nonce;
  reply(list+1,"e\n");
  assert(evidence.waiting);
  reply(list,"l\nr\tcli.cpu_activity\nv\tcli.disk_usage\nf\tcli.process_identity\n");
  assert(evidence.count == 3 && evidence.rows[1].state == 'v' &&
         evidence.rows[2].state == 'f' && !evidence.waiting);
  draw(getenv("AOS_PLAN_EVIDENCE_SCREENSHOT"));
  tap(65,EVIDENCE_TOP+EVIDENCE_ROW+12);
  assert(view == READING && evidence.waiting && evidence.reading == 2);
  char body[4096] = "p\t0\t2\ncli.disk_usage\n{\"path\":\"/\"}\n根目錄磁碟容量\n";
  for (int i = 0; i < 40; ++i) strcat(body,"磁碟空間與用量的實際取樣\n");
  reply(evidence.nonce,body);
  assert(!evidence.waiting && evidence.pages == 2);
  draw(NULL);
  linux_window_scroll(window->x+30,window->y+125,3);
  assert(evidence.line > 0 && scroll_bar_visible(&evidence.scroll));
  plan_evidence_tick(evidence.scroll.expires);
  assert(!scroll_bar_visible(&evidence.scroll));
  tap(80,h-31);
  char copied[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(copied) && !strncmp(copied,"根目錄磁碟容量\n",sizeof "根目錄磁碟容量\n"-1));
  assert(!strstr(copied,"{\"path\""));
  struct ControlRect forward = reading_arrow(w,h,true);
  tap(forward.x+forward.w/2,forward.y+forward.h/2);
  assert(evidence.waiting && evidence.requested == 1);
  reply(evidence.nonce,"p\t1\t2\ncli.disk_usage\n\n最後一頁");
  assert(evidence.page == 1 && evidence.line == 0 && !evidence.waiting);
  struct ControlRect back = reading_arrow(w,h,false);
  tap(back.x+back.w/2,back.y+back.h/2);
  assert(evidence.waiting && evidence.requested == 0);
  unsigned pending = evidence.nonce;
  assert(linux_surface_key(KEY_ESCAPE,true) && view == READINGS && !evidence.waiting);
  reply(pending,"p\t1\t2\ncli.disk_usage\n\n不應顯示");
  assert(view == READINGS && evidence.count == 3);
  assert(linux_surface_key(KEY_DOWN,true) && evidence.selected == 2);
  assert(linux_surface_key(KEY_ENTER,true) && view == READING && evidence.reading == 3);
  plan_evidence_tick(evidence.sent+EVIDENCE_WAIT_MS);
  assert(evidence.failed && !evidence.waiting);
  tap(83,118);
  assert(evidence.waiting && evidence.reading == 3);
  reply(evidence.nonce,"p\t0\t1\ncli.process_identity\n{\"pid\":\"123\"}\n{\"error\":\"程序已結束\"}");
  assert(!evidence.failed && !evidence.waiting && strstr(evidence.body,"程序已結束"));
  on_frame('{',"open");
  on_frame('[',"1\t1\t0");
  on_frame(']',"f638c53a-4ed4-4d21-9108-b75d2bd682d5\trunning\t0\t1\t盤點本機硬體");
  on_frame('=',"f638c53a-4ed4-4d21-9108-b75d2bd682d5\trunning\t0\t4\t盤點本機硬體");
  on_frame('+',"v\t核對根目錄的磁碟容量");
  assert(markers[0] == 'v');
  on_frame(PLAN_BATCH_PROGRESS_FRAME,"f638c53a-4ed4-4d21-9108-b75d2bd682d5\t2\t4");
  assert(batch_done == 2 && batch_total == 4);
  on_frame(PLAN_BATCH_PROGRESS_FRAME,"b4e03b32-985d-4e3b-9e15-d3e2da189726\t3\t4");
  on_frame(PLAN_BATCH_PROGRESS_FRAME,"f638c53a-4ed4-4d21-9108-b75d2bd682d5\t5\t4");
  assert(batch_done == 2 && batch_total == 4);
  draw(getenv("AOS_PLAN_BATCH_PROGRESS_SCREENSHOT"));
  on_frame('~',"verification_check_failed");
  assert(!strcmp(note,"verification_check_failed") &&
         !strcmp(tr(T_plan_verification_check_failed),"最新讀值必須符合所有驗收條件。"));
  draw(getenv("AOS_PLAN_CHECK_FAILED_SCREENSHOT"));
  on_frame('~',"");
  on_frame(PLAN_RETRY_FRAME,"f638c53a-4ed4-4d21-9108-b75d2bd682d5\t14:12:30");
  assert(!plan_active() && !strcmp(rows[0].retry_at,"14:12:30") && !strcmp(current.retry_at,"14:12:30"));
  draw(getenv("AOS_PLAN_RETRY_SCREENSHOT"));
  on_frame('[',"1\t1\t1");
  on_frame(']',"f638c53a-4ed4-4d21-9108-b75d2bd682d5\trunning\t0\t1\t盤點本機硬體");
  on_frame('=',"f638c53a-4ed4-4d21-9108-b75d2bd682d5\trunning\t0\t4\t盤點本機硬體");
  assert(plan_active() && !*rows[0].retry_at && !*current.retry_at);
  assert(!batch_done && !batch_total);
  on_frame('+',"e\t核對根目錄的磁碟容量");
  assert(markers[0] == 'e');
  on_frame('=',"f638c53a-4ed4-4d21-9108-b75d2bd682d5\tdone\t1\t4\t盤點本機硬體");
  on_frame('+',"e\t核對根目錄的磁碟容量");
  on_frame(PLAN_BATCH_PROGRESS_FRAME,"f638c53a-4ed4-4d21-9108-b75d2bd682d5\t4\t4");
  assert(!batch_done && !batch_total);
  struct ControlRect button = report_button(w);
  tap(button.x+12,button.y+12);
  assert(report.waiting && report_selected() && !report_saved());
  char exported[256];
  snprintf(exported,sizeof exported,"%us\t/home/agenticos/report.md",report.nonce);
  on_frame(PLAN_REPORT_FRAME,exported);
  assert(report.waiting);
  snprintf(exported,sizeof exported,"%u\ts\t/home/agenticos/report.md",report.nonce+1);
  on_frame(PLAN_REPORT_FRAME,exported);
  assert(report.waiting);
  plan_evidence_tick(report.sent+EVIDENCE_WAIT_MS);
  assert(report.failed && !report.waiting);
  tap(button.x+12,button.y+12);
  snprintf(exported,sizeof exported,"%u\ts\t/home/agenticos/Documents/AgenticOS Reports/Plan_驗收.md",report.nonce);
  on_frame(PLAN_REPORT_FRAME,exported);
  assert(report_saved() && !report.failed && !report.waiting);
  draw(getenv("AOS_PLAN_REPORT_SCREENSHOT"));
  button = report_folder_button(w);
  tap(button.x+12,button.y+12);
  assert(window_focus() == WIN_FILES && files_fd() >= 0);
  window_close(WIN_FILES);
  puts("計畫報告的儲存等待、過期回覆、失敗重試與開啟資料夾均通過。");

  on_frame(PLAN_ORIGIN_FRAME,"f638c53a-4ed4-4d21-9108-b75d2bd682d5\t\t");
  assert(outline_available() && !*current.source);
  button = plan_copy_button(w,h-48);
  tap(button.x+12,button.y+12);
  assert(!strcmp(plan_copy.pending,"f638c53a-4ed4-4d21-9108-b75d2bd682d5"));
  on_frame(PLAN_ORIGIN_FRAME,"e\tb4e03b32-985d-4e3b-9e15-d3e2da189726");
  assert(*plan_copy.pending && !plan_copy.failed);
  on_frame(PLAN_ORIGIN_FRAME,"e\tf638c53a-4ed4-4d21-9108-b75d2bd682d5");
  assert(!*plan_copy.pending && plan_copy.failed);
  tap(button.x+12,button.y+12);
  plan_evidence_tick(plan_copy.sent+EVIDENCE_WAIT_MS);
  assert(!*plan_copy.pending && plan_copy.failed);
  tap(button.x+12,button.y+12);
  on_frame('{',"open");
  on_frame('[',"1\t1\t0");
  on_frame(']',"b4e03b32-985d-4e3b-9e15-d3e2da189726\tready\t0\t1\t盤點本機硬體");
  on_frame('=',"b4e03b32-985d-4e3b-9e15-d3e2da189726\tready\t0\t0\t盤點本機硬體");
  on_frame('+',"0\t核對根目錄的磁碟容量");
  on_frame(PLAN_ORIGIN_FRAME,"b4e03b32-985d-4e3b-9e15-d3e2da189726\tf638c53a-4ed4-4d21-9108-b75d2bd682d5\t2026-12-05 06:36");
  assert(!*plan_copy.pending && !plan_copy.failed && !plan_active());
  assert(steps == 1 && !current.done && !round_num && markers[0] == '0');
  assert(!strcmp(current.source,"f638c53a-4ed4-4d21-9108-b75d2bd682d5"));
  assert(!strcmp(rows[0].copied_at,"2026-12-05 06:36"));
  draw(getenv("AOS_PLAN_COPY_SCREENSHOT"));
  on_frame(PLAN_COMPARE_FRAME,"a\tb4e03b32-985d-4e3b-9e15-d3e2da189726");
  assert(current.comparison_available);
  button = plan_compare_button(w,h-48);
  tap(button.x+12,button.y+12);
  assert(view == COMPARE && comparison.waiting && !comparison.count);
  unsigned compare = comparison.nonce;
  compare_reply(compare+1,"d\n");
  assert(comparison.waiting);
  compare_reply(compare,"s\nh\t1. 核對磁碟容量\t已完成 · 已取得讀值\t已完成 · 已重新取樣\n"
                        "r\t/bytes/available ≥ 1073741824\t符合 · 讀值 #1 · 2147483648\t符合 · 讀值 #1 · 3221225472\n"
                        "r\t/inodes/available ≥ 1\t符合 · 讀值 #1 · 604110\t符合 · 讀值 #1 · 732228\n");
  assert(comparison.count == 3 && comparison.sections == 1 && comparison.waiting);
  assert(strstr(comparison.rows[1].source,"2147483648") && strstr(comparison.rows[1].current,"3221225472"));
  compare_reply(compare,"s\nh\t2. 核對活動核心\t已完成\t驗證中\n"
                        "r\t/cpus/0/online = true\t符合 · 讀值 #1 · true\t尚待取樣\n"
                        "r\t/cpus/0/usage/busy_percent ≤ 80\t符合 · 讀值 #1 · 25\t尚待取樣\n");
  compare_reply(compare,"d\n");
  assert(!comparison.waiting && !comparison.failed && comparison.count == 6);
  draw(getenv("AOS_PLAN_COMPARE_SCREENSHOT"));
  linux_window_scroll(window->x+30,window->y+145,1);
  assert(comparison.top > 0 && scroll_bar_visible(&comparison.scroll));
  plan_evidence_tick(comparison.scroll.expires);
  assert(!scroll_bar_visible(&comparison.scroll));
  struct ControlRect reload = compare_refresh(w);
  tap(reload.x+12,reload.y+12);
  assert(comparison.waiting && comparison.nonce != compare && !comparison.count);
  compare_reply(compare,"d\n");
  assert(comparison.waiting);
  compare_reply(comparison.nonce,"s\nr\t缺少步驟首列\t左\t右\n");
  assert(comparison.failed && !comparison.waiting && !comparison.count);
  tap(reload.x+12,reload.y+12);
  compare_reply(comparison.nonce,"s\nh\t重新讀取\t已完成\t尚待取樣\n");
  assert(comparison.waiting && comparison.sections == 1);
  assert(linux_surface_key(KEY_ESCAPE,true) && view == DETAIL && !comparison.sections);
  puts("前後驗收比較的逐步載入、捲動、過期回覆、重新整理及離開清理通過。");

  button = plan_source_button(w,h-48);
  tap(button.x+12,button.y+12);
  assert(!*current.id && view == DETAIL);
  on_frame('=',"f638c53a-4ed4-4d21-9108-b75d2bd682d5\tdone\t1\t4\t盤點本機硬體");
  on_frame('+',"e\t核對根目錄的磁碟容量");
  assert(current.done == 1 && markers[0] == 'e' && !*current.source && report_saved());
  puts("計畫副本的待執行狀態、複製重試及原計畫導覽通過。");

  const char *plan_id = "f638c53a-4ed4-4d21-9108-b75d2bd682d5";
  on_frame('=',"f638c53a-4ed4-4d21-9108-b75d2bd682d5\tpaused\t0\t20\t盤點本機硬體");
  on_frame('+',"0\t核對實測讀值");
  on_frame('~',"round_limit");
  on_frame(PLAN_BUDGET_FRAME,"b4e03b32-985d-4e3b-9e15-d3e2da189726\t20\t21\t100\t0");
  assert(!budget.limit);
  on_frame(PLAN_BUDGET_FRAME,"f638c53a-4ed4-4d21-9108-b75d2bd682d5\t20\t21\t100\t0");
  assert(budget_editable() && !budget.can_run);
  draw(getenv("AOS_PLAN_BUDGET_SCREENSHOT"));
  button = budget_button(w);
  tap(button.x+12,button.y+12);
  assert(view == BUDGET && !strcmp(plan_editor(),"21"));
  strcpy(plan_editor(),"20");
  tap(42,188);
  assert(budget.invalid && !budget.pending);
  strcpy(plan_editor(),"25");
  tap(42,188);
  unsigned desired = budget.pending;
  assert(desired && !budget.invalid && !plan_editor());
  char saved[96];
  snprintf(saved,sizeof saved,"s\t%s\t%u",plan_id,desired+1);
  on_frame(PLAN_BUDGET_FRAME,saved);
  assert(budget.pending == desired && view == BUDGET);
  snprintf(saved,sizeof saved,"e\t%s\t%u",plan_id,desired);
  on_frame(PLAN_BUDGET_FRAME,saved);
  assert(!budget.pending && budget.failed && view == BUDGET && !strcmp(plan_editor(),"25"));
  tap(42,188);
  plan_evidence_tick(budget.sent+EVIDENCE_WAIT_MS);
  assert(!budget.pending && budget.failed);
  tap(42,188);
  on_frame('=',"f638c53a-4ed4-4d21-9108-b75d2bd682d5\tpaused\t0\t20\t盤點本機硬體");
  on_frame('+',"0\t核對實測讀值");
  on_frame('~',"");
  on_frame(PLAN_BUDGET_FRAME,"f638c53a-4ed4-4d21-9108-b75d2bd682d5\t25\t21\t100\t1");
  snprintf(saved,sizeof saved,"s\t%s\t%u",plan_id,budget.pending);
  on_frame(PLAN_BUDGET_FRAME,saved);
  assert(view == DETAIL && !budget.pending && budget.can_run && budget.limit == 25 && round_num == 20 && !*note);
  draw(getenv("AOS_PLAN_BUDGET_UPDATED_SCREENSHOT"));
  puts("回合上限的輸入範圍、過期回覆、重試及用量保留均通過。");

  on_frame('=',"f638c53a-4ed4-4d21-9108-b75d2bd682d5\trunning\t0\t21\t即時診斷");
  on_frame('+',"v\t核對實測讀值");
  tap(80,113);
  on_frame('%',"正在取樣。");
  tap(w-92,22);
  reply(evidence.nonce,"L\np\t-\tcli.cpu_activity\np\t-\tcli.disk_usage\n");
  assert(view == READINGS && evidence.rows[0].state == 'p' && evidence.rows[1].state == 'p');
  unsigned live_list = evidence.nonce;
  tap(65,EVIDENCE_TOP+12);
  assert(view == READINGS && evidence.nonce == live_list);
  on_frame(PLAN_BATCH_PROGRESS_FRAME,"f638c53a-4ed4-4d21-9108-b75d2bd682d5\t1\t2");
  assert(evidence.dirty);
  plan_evidence_tick(hal.millis());
  assert(evidence.waiting && !evidence_loading() && evidence.count == 2 && evidence.nonce != live_list);
  const char *reference = "r"
    "0123456789abcdef" "0123456789abcdef" "0123456789abcdef" "0123456789abcdef";
  char live_rows[256];
  snprintf(live_rows,sizeof live_rows,"L\np\t-\tcli.cpu_activity\nr\t%s\tcli.disk_usage\n",reference);
  reply(evidence.nonce,live_rows);
  assert(!evidence.waiting && evidence.rows[1].state == 'r');
  draw(getenv("AOS_PLAN_LIVE_EVIDENCE_SCREENSHOT"));
  tap(65,EVIDENCE_TOP+EVIDENCE_ROW+12);
  assert(view == READING && !strcmp(reference,evidence.reference));
  reply(evidence.nonce,"p\t0\t2\ncli.disk_usage\n\n前半段");
  on_frame(PLAN_BATCH_PROGRESS_FRAME,"f638c53a-4ed4-4d21-9108-b75d2bd682d5\t2\t2");
  plan_evidence_tick(hal.millis());
  assert(view == READING && !evidence.waiting && evidence.dirty);
  assert(linux_surface_key(KEY_RIGHT,true) && evidence.waiting && !strcmp(reference,evidence.reference));
  reply(evidence.nonce,"p\t1\t2\ncli.disk_usage\n\n後半段");
  assert(!strcmp(evidence.body,"後半段"));
  assert(linux_surface_key(KEY_ESCAPE,true) && view == READINGS);
  plan_evidence_tick(hal.millis());
  assert(evidence.waiting && !evidence_loading());
  reply(evidence.nonce,"L\nr\t1\tcli.cpu_activity\nv\t2\tcli.disk_usage\n");
  assert(evidence.count == 2 && evidence.rows[1].state == 'v' && !evidence.waiting);
  puts("工具證據即時列表能顯示等待項目、先開已回傳的讀值，並在整批完成後續讀。");

  puts("計畫證據的清單、原文捲動、複製、分頁、過期回覆及重試均通過。");
  verify_plan_list();
}
