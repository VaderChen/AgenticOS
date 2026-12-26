/* 透過正式桌面事件與畫布驗證計畫的工具證據。 */
#undef NDEBUG
#include "../linux/agent/plan-view.c"
#include "../linux/ui/font.h"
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
  assert(list.rows >= 6);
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

static void verify_plan_toolbar(void) {
  assert(plan_list.search_supported && plan_list.waiting);
  for (int w=320;w<=1280;++w) {
    struct ControlRect retry=plan_list_retry(w), search=plan_search_button(w), add=add_plan_button(w);
    assert(retry.x>14 && retry.x+retry.w<=search.x && search.x+search.w<=add.x && add.x+add.w<=w);
    struct ListView list=plan_list_rows(w,520);
    struct ControlRect card=list_view_row(list,0);
    card.h-=3;
    struct ControlRect action=plan_card_action(card);
    if (action.w) {
      assert(action.x>=card.x && action.x+action.w<=card.x+card.w);
      assert(action.y>=card.y && action.y+action.h<=card.y+card.h);
      assert(list_view_hit(list,action.x+action.w-1,action.y+action.h-1)==0);
    }
  }
  for (int w=375;w<=815;w+=440) {
    plan_evidence_tick(plan_list.sent+EVIDENCE_WAIT_MS);
    assert(plan_list.failed && !plan_list.waiting);
    struct ControlRect retry=plan_list_retry(w);
    plan_view_tap(retry.x+retry.w/2,retry.y+retry.h/2,w,520);
    assert(view==LIST && !plan_filter.open && !plan_list.failed && plan_list.dirty);
    draw(NULL);
    assert(plan_list.waiting);
  }
}

static void verify_plan_search(void) {
  window_open(WIN_PLANS);
  plan_view_open();
  on_frame('[',"1\t22\t1\t127\t1");
  draw(NULL);
  assert(plan_list.search_supported && plan_list.waiting);
  verify_plan_toolbar();
  unsigned original = plan_list.nonce;
  const struct Window *window = window_get(WIN_PLANS);
  int w = window->w-4, h = window->h-40;
  linux_surface_key(KEY_LEFT_CTRL,true);
  assert(linux_surface_key(KEY_F,true));
  linux_surface_key(KEY_F,false);
  linux_surface_key(KEY_LEFT_CTRL,false);
  assert(plan_filter.open && plan_editor() == plan_filter.draft);
  assert(plan_list_rows(w,h).area.y > PLAN_LIST_TOP);
  memset(plan_filter.draft,'x',PLAN_QUERY_BYTES+1);
  plan_filter.draft[PLAN_QUERY_BYTES+1] = 0;
  assert(linux_surface_key(KEY_ENTER,true));
  linux_surface_key(KEY_ENTER,false);
  assert(plan_filter.too_long && plan_editor());
  strcpy(plan_editor(),"磁碟 計畫");
  assert(linux_surface_key(KEY_ENTER,true));
  linux_surface_key(KEY_ENTER,false);
  assert(!plan_editor() && !plan_filter.too_long && !plan_list.waiting);
  draw(NULL);
  assert(plan_list.waiting && original != plan_list.nonce);
  plan_range_reply(original,0,127,false);
  assert(plan_list.waiting && !plan_list.loaded);
  plan_range_reply(plan_list.nonce,0,3,false);
  assert(plan_list.loaded && plan_list.total == 3 && plan_list_row(2));
  on_frame('[',"1\t22\t0\t127\t1");
  assert(plan_list.total == 3);
  struct ControlRect status = plan_state_button(w);
  tap(status.x+status.w/2,status.y+status.h/2);
  assert(plan_filter.menu && !plan_filter.state);
  draw(NULL);
  struct ControlRect menu=state_menu(w,h);
  struct ControlRect item=state_item(menu,1);
  tap(item.x+12,item.y+12);
  assert(!plan_filter.menu && plan_filter.state == 1 && !strcmp(plan_filter.query,"磁碟 計畫"));
  for (unsigned i=0;i<FILTER_COUNT;++i) {
    struct ControlRect small=state_item(state_menu(400,270),i);
    assert(small.x>=0 && small.y>=0 && small.x+small.w<=400 && small.y+small.h<=270);
  }
  tap(status.x+12,status.y+12);
  assert(plan_filter.menu);
  const char *extra[]={"failures","unresolved","repeated","regressed","recovered","retrying"};
  for (unsigned n=0;n<sizeof extra/sizeof *extra;++n) {
    unsigned i=0;
    while (i<FILTER_COUNT && strcmp(plan_filters[i].wire,extra[n])) ++i;
    assert(i<FILTER_COUNT);
    struct ControlRect entry=state_item(menu,i);
    tap(entry.x+8,entry.y+8);
    assert(!plan_filter.menu && plan_filter.state==i);
    draw(NULL);
    tap(status.x+12,status.y+12);
    assert(plan_filter.menu);
  }
  assert(plan_list_key(KEY_END,true,w,h) && plan_list_key(KEY_UP,true,w,h));
  assert(plan_list_key(KEY_ENTER,true,w,h));
  assert(!plan_filter.menu && !strcmp(plan_filters[plan_filter.state].wire,"limited"));

  tap(status.x+12,status.y+12);
  assert(plan_filter.menu && plan_list_key(KEY_ESCAPE,true,w,h));
  assert(!plan_filter.menu && plan_filter.open && !strcmp(plan_filter.query,"磁碟 計畫"));
  draw(NULL);
  plan_range_reply(plan_list.nonce,0,0,false);
  assert(plan_list.loaded && !plan_list.total);
  assert(linux_surface_key(KEY_ESCAPE,true));
  linux_surface_key(KEY_ESCAPE,false);
  assert(!plan_filter.open && !plan_is_filtered() && !plan_list.loaded);
  draw(NULL);
  plan_range_reply(plan_list.nonce,0,127,false);
  assert(plan_list.total == 127 && plan_list_row(0));
  window_close(WIN_PLANS);
  puts("計畫搜尋通過快捷鍵、查詢長度、過期回覆、狀態篩選、空結果及清除。");
}

static void verify_plan_body_scroll(void) {
  on_frame('{',"open");
  on_frame('=',"f638c53a-4ed4-4d21-9108-b75d2bd682d5\tpaused\t0\t4\t檢查最小視窗版面");
  for (unsigned i = 1; i <= 12; ++i) {
    char row[96];
    snprintf(row,sizeof row,"0\t要在最小視窗查看的第 %u 個步驟",i);
    on_frame('+',row);
  }
  draw(NULL);
  const struct Window *panel = window_get(WIN_PLANS);
  int x = panel->x+panel->w-1, y = panel->y+panel->h-1+LINUX_STATUS_HEIGHT;
  int dx = panel->w-panel->min_w, dy = panel->h-panel->min_h;
  linux_pointer(x,y,true,true);
  linux_pointer(x-dx,y-dy,true,true);
  linux_pointer(x-dx,y-dy,false,true);
  assert(panel->w == panel->min_w && panel->h == panel->min_h);
  int w = panel->w-4, h = panel->h-40;
  draw(NULL);
  struct ListView list = plan_step_rows(w,h);
  struct ScrollBar bar = plan_body_bar(w,h);
  assert(list.rows > 0 && bar.last > 1 && !scroll_bar_visible(&body_scroll));
  linux_window_scroll(panel->x+52,panel->y+36+PLAN_STEP_TOP+12,2);
  assert(step_top == 2 && scroll_bar_visible(&body_scroll));
  plan_evidence_tick(body_scroll.expires);
  assert(!scroll_bar_visible(&body_scroll));
  assert(linux_surface_key(KEY_PAGEDOWN,true) && step_top == 2+(size_t)list.rows);
  assert(linux_surface_key(KEY_HOME,true) && !step_top);
  bar = plan_body_bar(w,h);
  tap(bar.thumb.x+bar.thumb.w/2,bar.thumb.y+5);
  assert(body_scroll.dragging);
  assert(linux_window_motion(panel->x+2+bar.thumb.x,panel->y+36+bar.track.y+bar.track.h,
                             false,WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
  assert(step_top == bar.last && !body_scroll.dragging);
  draw(getenv("AOS_PLAN_STEPS_SCREENSHOT"));
  struct ControlRect feedback = plan_control(PLAN_FEEDBACK);
  tap(feedback.x+feedback.w/2,feedback.y+feedback.h/2);
  assert(view == EDIT && editing_feedback);
  tap(plan_back_button.x+12,plan_back_button.y+13);
  assert(view == LIST);

  on_frame('{',"open");
  on_frame('=',"f638c53a-4ed4-4d21-9108-b75d2bd682d5\tdone\t12\t4\t檢查長篇結果");
  for (int i = 0; i < 12; ++i) on_frame('+',"0\t檢查長篇結果");
  draw(NULL);
  assert(linux_surface_key(KEY_END,true) && step_top == plan_body_bar(w,h).last);
  tap(65,PLAN_STEP_TOP+PLAN_STEP_ROW*(list.rows-1)+12);
  assert(result_step == 11);
  char result_text[8192] = "";
  for (int i = 0; i < 100; ++i) strcat(result_text,"驗證視窗可以捲動到下一行。\n");
  strcat(result_text,"結果末行");
  on_frame('%',result_text);
  draw(NULL);
  bar = plan_body_bar(w,h);
  assert(view == RESULT && bar.last > bar.visible && !text_scroll);
  linux_window_scroll(panel->x+52,panel->y+36+PLAN_RESULT_TOP+12,3);
  assert(text_scroll == 69);
  assert(linux_surface_key(KEY_END,true) && text_scroll == bar.last);
  draw(getenv("AOS_PLAN_RESULT_SCREENSHOT"));
  tap(plan_back_button.x+12,plan_back_button.y+13);
  assert(view == DETAIL && step_top == plan_body_bar(w,h).last);
  tap(plan_back_button.x+12,plan_back_button.y+13);
  assert(view == LIST);
  on_frame('[',"1\t2\t0");
  for (unsigned i = 0; i < 6; ++i) {
    char row[128];
    snprintf(row,sizeof row,"f638c53a-4ed4-4d21-9108-%012u\tready\t0\t1\t舊版服務的計畫 %u",i,i);
    on_frame(']',row);
  }
  draw(NULL);
  assert(count == 6);
  struct ControlRect next = legacy_page_button(w,true);
  tap(next.x+20,next.y+18);
  assert(view == LIST);
  tap(54,61+5*48+18);
  assert(view == DETAIL);
  window_close(WIN_PLANS);
  puts("最小計畫視窗通過回饋、滑鼠滾輪、拖曳捲軸、鍵盤瀏覽及舊版服務分頁。");
}

static void verify_plan_model_usage(void) {
  on_frame('{',"open");
  on_frame('=',"first\tpaused\t0\t4\t第一份計畫");
  int w=window_get(WIN_PLANS)->w-4;
  struct ControlRect button=plan_usage_button(w);
  assert(button.x+button.w < report_button(w).x);
  tap(button.x+button.w/2,button.y+button.h/2);
  assert(view==MODEL_USAGE && !plan_usage.valid);
  draw(NULL);
  on_frame(PLAN_BUDGET_FRAME,"usage-v1\tfirst\t5\t3\t700\t1\t200\t50");
  assert(plan_usage.valid && plan_usage.cached==50 && plan_usage.cache_input==200);
  on_frame(PLAN_BUDGET_FRAME,"output-v1\tsecond\t5\t3\t500\t2\t200\t100");
  assert(!plan_usage.output_reported);
  on_frame(PLAN_BUDGET_FRAME,"output-v1\tfirst\t5\t3\t500\t2\t200\t100");
  assert(plan_usage.output_reported==3 && plan_usage.output==500 && plan_usage.reasoning==100);
  on_frame(PLAN_BUDGET_FRAME,"output-v1\tfirst\t5\t3\t500\t2\t200\t201");
  on_frame(PLAN_BUDGET_FRAME,"output-v1\tfirst\t6\t3\t500\t2\t200\t1");
  assert(plan_usage.reasoning==100);
  draw(getenv("AOS_PLAN_USAGE_SCREENSHOT"));
  on_frame('=',"first\trunning\t1\t5\t第一份計畫");
  assert(view==MODEL_USAGE);
  on_frame(PLAN_BUDGET_FRAME,"usage-v1\tfirst\t6\t4\t800\t2\t300\t50");
  on_frame(PLAN_BUDGET_FRAME,"usage-v1\tfirst\t6\t4\t800\t2\t300\t301");
  assert(plan_usage.cached==50 && plan_usage.cache_input==300 && !plan_usage.output_reported);
  assert(linux_surface_key(KEY_ESCAPE,true) && view==DETAIL);
  tap(button.x+button.w/2,button.y+button.h/2);
  on_frame('=',"second\tdone\t1\t2\t第二份計畫");
  assert(view==DETAIL && !plan_usage.valid);
  tap(button.x+button.w/2,button.y+button.h/2);
  on_frame(PLAN_BUDGET_FRAME,"usage-v1\tfirst\t6\t4\t800\t2\t300\t50");
  assert(!plan_usage.valid);
  on_frame(PLAN_BUDGET_FRAME,"usage-v1\tsecond\t1\t1\t100\t1\t100\t0");
  assert(plan_usage.valid && plan_usage.cache_reported && !plan_usage.cached);
  on_frame(PLAN_BUDGET_FRAME,"usage-v1\tsecond\t-");
  assert(!plan_usage.valid);
  tap(plan_back_button.x+12,plan_back_button.y+12);
  assert(view==DETAIL);
}

static void verify_planner_dashboard(void) {
  window_open(WIN_PLANS);
  plan_view_open();
  on_frame('[',"1\t1\t1\t1\t1");
  on_frame(']',"f638c53a-4ed4-4d21-9108-b75d2bd682d5\trunning\t1\t2\t驗證計畫版面");
  assert(view==LIST);
  draw(NULL);
  plan_range_reply(plan_list.nonce,0,1,false);
  struct ListView cards=plan_list_rows(window_get(WIN_PLANS)->w-4,window_get(WIN_PLANS)->h-40);
  tap(cards.area.x+50,cards.area.y+18);
  assert(view==DETAIL);
  on_frame('=',"f638c53a-4ed4-4d21-9108-b75d2bd682d5\trunning\t1\t3\t驗證計畫版面");
  on_frame('+',"1\t讀取設定");
  on_frame('+',"v\t核對結果");
  draw(NULL);
  const struct Window *win=window_get(WIN_PLANS);
  int w=win->w-4,h=win->h-40;
  assert(planner_wide(w,h));
  struct ControlRect step=list_view_row(plan_step_rows(w,h),1);
  tap(step.x+32,step.y+12);
  assert(result_step==1);
  tap(planner_history().x+12,20);
  assert(view==LIST);
  on_frame('[',"1\t1\t1\t1\t1");
  on_frame(']',"f638c53a-4ed4-4d21-9108-b75d2bd682d5\trunning\t1\t2\t驗證計畫版面");
  assert(view==LIST);
  struct ControlRect add=add_plan_button(w);
  tap(add.x+12,add.y+12);
  assert(view==EDIT && !editing_feedback);
  tap(plan_back_button.x+12,plan_back_button.y+12);
}

int main(int argc,char **argv) {
  assert(argc == 2 && linux_font_load(argv[1]) >= 2);
  desktop_set_language(1);
  draw(NULL);
  window_close(WIN_WIFI);
  on_frame('{',"open");
  verify_plan_model_usage();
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
  tap(result_evidence_button(w).x+20,22);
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
  struct ControlRect copy = reading_copy(h);
  tap(copy.x+copy.w/2,copy.y+copy.h/2);
  char copied[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(copied) && !strncmp(copied,"根目錄磁碟容量\n",sizeof "根目錄磁碟容量\n"-1));
  assert(!strstr(copied,"{\"path\""));
  struct ControlRect reference_button = reading_copy_reference(h);
  tap(reference_button.x+reference_button.w/2,reference_button.y+reference_button.h/2);
  char expected_reference[128];
  snprintf(expected_reference,sizeof expected_reference,"%s:1:2",current.id);
  assert(clipboard_paste(copied) && !strcmp(copied,expected_reference));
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
  tap(reading_retry.x+reading_retry.w/2,reading_retry.y+reading_retry.h/2);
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
  struct ControlRect brief = handoff_button(w);
  assert(brief.x >= plan_usage_button(w).x+40 && brief.x+brief.w <= report_button(w).x);
  tap(brief.x+12,brief.y+12);
  assert(report.waiting && report.handoff && report_selected());
  draw(NULL);
  plan_evidence_tick(report.sent+EVIDENCE_WAIT_MS);
  assert(!report.waiting);
  struct ControlRect button = report_button(w);
  tap(button.x+12,button.y+12);
  assert(report.waiting && !report.handoff && report_selected() && !report_saved());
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
  button = plan_copy_button(w);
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
  button = plan_compare_button(w);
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

  button = plan_source_button(w);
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
  tap(result_evidence_button(w).x+20,22);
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
  tap(reference_button.x+reference_button.w/2,reference_button.y+reference_button.h/2);
  snprintf(expected_reference,sizeof expected_reference,"%s:1:%s",current.id,reference);
  assert(clipboard_paste(copied) && !strcmp(copied,expected_reference));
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
  verify_plan_search();
  verify_planner_dashboard();
  verify_plan_body_scroll();
}
