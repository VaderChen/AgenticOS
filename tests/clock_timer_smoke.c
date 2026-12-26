/* 操作原生日期與時間面板，並透過正式桌面 socket 驗證 CLI。 */
#include "window_occlusion_raster.c"
#include "../linux/clock/clock-timer.h"
#include "../linux/input/clipboard.h"
#include "../linux/shell/desktop-open.h"
#include <inttypes.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t screen[WIDTH*HEIGHT];

static void render(void) {
  occlusion_begin(screen,WIDTH,HEIGHT);
  occlusion_draw_scene();
}
static void expect(const char *word) {
  char reply[CLOCK_TIMER_REPLY];
  assert(clock_timer_request("list",reply,sizeof reply));
  assert(strstr(reply,word));
}
static void stopwatch_expect(const char *expected) {
  char reply[STOPWATCH_REPLY];
  assert(stopwatch_request("status",reply,sizeof reply));
  assert(!strncmp(reply,expected,strlen(expected)));
}
static void tap_time(const struct Window *w, int x, int y) {
  assert(linux_surface_tap(w->x+2+x,w->y+36+y,WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
}
static void tap_time_icon(unsigned title) {
  render();
  struct ControlRect target = occlusion_hint_box(WIN_TIME,title);
  assert(target.w >= 20 && target.h >= 20);
  const struct Window *w = window_get(WIN_TIME);
  tap_time(w,target.x+target.w/2-w->x-2,target.y+target.h/2-w->y-36);
}
static void key_time(unsigned key) {
  assert(linux_surface_key(key,true));
  linux_surface_key(key,false);
}

static void timer_reply(const char *request,const char *expected) {
  char out[CLOCK_TIMER_REPLY];
  assert(clock_timer_request(request,out,sizeof out)==strlen(expected));
  assert(!strcmp(out,expected));
}
static void test_presets(bool reopen) {
  const char *preset="presets-v1\n1\t60\t0\t0\t\n2\t180\t0\t0\t\n3\t300\t0\t0\t\n"
                     "4\t600\t0\t0\t\n5\t301\t1\t0\t會議準備\n";
  char out[CLOCK_TIMER_REPLY];
  if (reopen) {
    timer_reply("presets",preset);
    expect("1\t301\t");
    expect("\tpaused\t會議準備\n");
    timer_reply("start-preset\t5","presets-v1\n5\t301\t1\t2\t會議準備\n");
    timer_reply("reset-preset\t5","presets-v1\n5\t900\t0\t0\t\n");
    expect("2\t301\t");
    expect("\trunning\t會議準備\n");
    timer_reply("start-preset\t5","presets-v1\n5\t900\t0\t3\t\n");
    for (int i=0;i<5;++i) assert(clock_timer_request("start-preset\t1",out,sizeof out));
    timer_reply("start-preset\t1","E\tfull\n");
    timer_reply("save-preset\t1\t86400\t整天","presets-v1\n1\t86400\t1\t0\t整天\n");
    puts("重開桌面、既有倒數隔離、還原內建值與滿載通過");
    return;
  }
  timer_reply("save-preset\t0\t3\t無效","E\tinvalid\n");
  timer_reply("save-preset\t6\t3\t無效","E\tinvalid\n");
  timer_reply("save-preset\t3\t0\t無效","E\tinvalid\n");
  timer_reply("save-preset\t2\t86401\t無效","E\tinvalid\n");
  timer_reply("save-preset\t5\t180\t換\n行","E\tinvalid\n");
  timer_reply("save-preset\t1\t1\t","presets-v1\n1\t1\t1\t0\t\n");
  assert(!unlink("/tmp/timer-presets.state"));
  assert(!mkdir("/tmp/timer-presets.state",0700));
  timer_reply("save-preset\t1\t180\t不應寫入","E\tio\n");
  assert(clock_timer_request("presets",out,sizeof out) && strstr(out,"1\t1\t1\t0\t\n"));
  assert(!rmdir("/tmp/timer-presets.state"));
  timer_reply("reset-preset\t1","presets-v1\n1\t60\t0\t0\t\n");
  linux_status_tap(WIDTH-32,WIDTH);
  tap_time_icon(T_countdown_timer);
  const struct Window *clock=window_get(WIN_TIME);
  int x=clock->x+clock->w-1, y=clock->y+clock->h/2+LINUX_STATUS_HEIGHT;
  int delta=clock->w-clock->min_w;
  linux_pointer(x,y,true,true);
  linux_pointer(x-delta,y,true,true);
  linux_pointer(x-delta,y,false,true);
  assert(clock->w==clock->min_w);
  for (unsigned lang=0;lang<UI_LANGUAGE_COUNT;++lang) {
    desktop_set_language(lang);
    render();
    struct ControlRect pin=occlusion_hint_box(WIN_TIME,T_timer_save_preset);
    struct ControlRect reset=occlusion_hint_box(WIN_TIME,T_timer_restore_preset);
    assert(pin.w>=24 && pin.h>=24 && reset.x>pin.x+pin.w && reset.x+reset.w<clock->x+clock->w);
    assert(pin.x-clock->x>5*32);
  }
  desktop_set_language(1);
  tap_time_icon(T_timer_add_second);
  tap_time_icon(T_timer_title_hint);
  strcpy(clock_timer_editor(),"會議準備");
  tap_time_icon(T_timer_save_preset);
  struct ControlRect pin=occlusion_hint_box(WIN_TIME,T_timer_save_preset);
  int last_x=pin.x-20-clock->x-2, last_y=pin.y+12-clock->y-36;
  tap_time(clock,last_x,last_y);
  timer_reply("presets",preset);
  timer_reply("list","v1\n");
  tap_time_icon(T_timer_restore_preset);
  key_time(KEY_ESCAPE);
  assert(window_get(WIN_TIME)->open);
  tap_time_icon(T_timer_title_hint);
  strcpy(clock_timer_editor(),"更改草稿");
  tap_time_icon(T_timer_add_minute);
  tap_time(clock,last_x,last_y);
  tap_time_icon(T_timer_start);
  expect("1\t301\t");
  expect("\trunning\t會議準備\n");
  assert(clock_timer_request("pause\t1",out,sizeof out));
  timer_reply("presets",preset);
  puts("四語窄視窗、指標儲存與取回、取消還原、拒絕無效內容及寫入失敗回復通過");
}

int main(int argc, char **argv) {
  assert(argc == 2 && linux_font_load("/fonts") >= 2);
  if (!strcmp(argv[1],"adjust-boundary")) {
    FILE *fixture=fopen("/tmp/timers.state","wx");
    assert(fixture);
    assert(fputs("v1\tprevious\t2\n1\t120\t0\t0\t60000\t整分鐘\n"
                 "2\t120\t0\t0\t60001\t多一毫秒\n",fixture)>=0);
    assert(!fclose(fixture));
    clock_timer_init();
    char out[CLOCK_TIMER_REPLY];
    assert(clock_timer_request("subtract-minute\t1",out,sizeof out) && !strcmp(out,"E\tstate\n"));
    assert(clock_timer_request("subtract-minute\t2",out,sizeof out));
    expect("1\t120\t60000\tpaused\t整分鐘\n");
    expect("2\t60\t1\tpaused\t多一毫秒\n");
    assert(clock_timer_request("duplicate\t2",out,sizeof out));
    expect("3\t60\t");
    puts("整分鐘拒絕、剩餘一毫秒及複製調整後時長通過。");
    return 0;
  }
  if (!strcmp(argv[1],"restart-set") || !strcmp(argv[1],"reset-group")) {
    FILE *fixture=fopen("/tmp/timers.state","wx");
    assert(fixture);
    assert(fputs("v1\tprevious\t3\n1\t120\t0\t0\t0\t煮麵\n"
                 "2\t90\t0\t0\t42123\t休息\n3\t300\t0\t0\t0\t泡茶\n",fixture)>=0);
    assert(!fclose(fixture));
  }
  clock_timer_init();
  desktop_set_language(1);
  render();
  if (window_get(WIN_WIFI)->open) window_close(WIN_WIFI);
  if (!strcmp(argv[1],"presets") || !strcmp(argv[1],"presets-reopen")) {
    test_presets(!strcmp(argv[1],"presets-reopen"));
    return 0;
  }
  if (!strcmp(argv[1],"reset-group") || !strcmp(argv[1],"reset-group-reopen")) {
    if (!strcmp(argv[1],"reset-group")) {
      char out[CLOCK_TIMER_REPLY];
      assert(clock_timer_request("start\t180\t閱讀",out,sizeof out));
      linux_status_tap(WIDTH-32,WIDTH);
      tap_time_icon(T_countdown_timer);
      for (unsigned lang=0;lang<UI_LANGUAGE_COUNT;++lang) {
        desktop_set_language(lang);
        render();
        struct ControlRect resume=occlusion_hint_box(WIN_TIME,T_timer_resume_all);
        struct ControlRect reset=occlusion_hint_box(WIN_TIME,T_timer_reset_paused);
        struct ControlRect restart=occlusion_hint_box(WIN_TIME,T_timer_restart_finished);
        assert(reset.w>=20 && resume.x+resume.w<reset.x && reset.x+reset.w<restart.x);
      }
      tap_time_icon(T_timer_reset_paused);
    }
    expect("1\t120\t0\tfinished\t煮麵\n");
    expect("2\t90\t90000\tpaused\t休息\n");
    expect("3\t300\t0\tfinished\t泡茶\n");
    expect("\trunning\t閱讀\n");
    return 0;
  }
  if (!strcmp(argv[1],"restart-set") || !strcmp(argv[1],"restart-reopen")) {
    if (!strcmp(argv[1],"restart-set")) {
      assert(clock_timer_finished());
      linux_status_tap(WIDTH-32,WIDTH);
      tap_time_icon(T_countdown_timer);
      for (unsigned lang=0;lang<UI_LANGUAGE_COUNT;++lang) {
        desktop_set_language(lang);
        render();
        struct ControlRect restart=occlusion_hint_box(WIN_TIME,T_timer_restart_finished);
        struct ControlRect clear=occlusion_hint_box(WIN_TIME,T_timer_clear_finished);
        assert(restart.w>=20 && restart.x+restart.w<clear.x);
      }
      tap_time_icon(T_timer_restart_finished);
    }
    assert(!clock_timer_finished());
    expect("1\t120\t");
    expect("\trunning\t煮麵\n");
    expect("2\t90\t42123\tpaused\t休息\n");
    expect("3\t300\t");
    expect("\trunning\t泡茶\n");
    return 0;
  }
  if (!strcmp(argv[1],"reset-reopen")) {
    expect("1\t90\t90000\tpaused\t泡茶\n");
    return 0;
  }
  if (!strcmp(argv[1],"reset")) {
    char out[CLOCK_TIMER_REPLY];
    assert(clock_timer_request("start\t90\t泡茶",out,sizeof out));
    linux_status_tap(WIDTH-32,WIDTH);
    tap_time_icon(T_countdown_timer);
    const struct Window *clock=window_get(WIN_TIME);
    int x=clock->x+clock->w-1, y=clock->y+clock->h/2+LINUX_STATUS_HEIGHT;
    int delta=clock->w-clock->min_w;
    linux_pointer(x,y,true,true);
    linux_pointer(x-delta,y,true,true);
    linux_pointer(x-delta,y,false,true);
    assert(clock->w==clock->min_w);
    for (unsigned lang=0;lang<UI_LANGUAGE_COUNT;++lang) {
      desktop_set_language(lang);
      render();
      struct ControlRect name=occlusion_hint_box(WIN_TIME,T_files_rename);
      struct ControlRect reset=occlusion_hint_box(WIN_TIME,T_timer_reset);
      struct ControlRect copy=occlusion_hint_box(WIN_TIME,T_timer_duplicate);
      assert(name.w>=32 && name.h>=18 && name.x+name.w<=reset.x);
      assert(reset.w>=30 && reset.x+reset.w<=copy.x);
    }
    tap_time_icon(T_timer_reset);
    expect("1\t90\t90000\tpaused\t泡茶\n");
    key_time(KEY_SPACE);
    expect("\trunning\t泡茶\n");
    key_time(KEY_R);
    expect("1\t90\t90000\tpaused\t泡茶\n");
    key_time(KEY_R);
    expect("1\t90\t90000\tpaused\t泡茶\n");
    return 0;
  }
  if (!strcmp(argv[1],"rename")) {
    char out[CLOCK_TIMER_REPLY];
    assert(clock_timer_request("start\t90\t泡茶",out,sizeof out));
    assert(clock_timer_request("pause\t1",out,sizeof out));
    char expected[200];
    strcpy(expected,out);
    strcpy(strstr(expected,"泡茶"),"開會提醒\n");
    linux_status_tap(WIDTH-32,WIDTH);
    tap_time_icon(T_countdown_timer);
    tap_time_icon(T_files_rename);
    assert(clock_timer_editor() && !strcmp(clock_timer_editor(),"泡茶"));
    strcpy(clock_timer_editor(),"取消");
    key_time(KEY_ESCAPE);
    assert(!clock_timer_editor());
    key_time(KEY_F2);
    assert(clock_timer_editor() && !strcmp(clock_timer_editor(),"泡茶"));
    strcpy(clock_timer_editor(),"開會提醒");
    key_time(KEY_ENTER);
    assert(!clock_timer_editor());
    assert(clock_timer_request("list",out,sizeof out) && !strcmp(out,expected));
    tap_time_icon(T_files_rename);
    strcpy(clock_timer_editor(),"午餐");
    tap_time_icon(T_monitor_save);
    expect("paused\t午餐\n");
    tap_time_icon(T_files_rename);
    assert(clock_timer_request("cancel\t1",out,sizeof out));
    assert(clock_timer_request("start\t60\t新倒數",out,sizeof out));
    key_time(KEY_ENTER);
    assert(clock_timer_editor());
    expect("running\t新倒數\n");
    puts("倒數改名、取消、保留暫停進度與編輯期間移除通過");
    return 0;
  }
  if (!strcmp(argv[1],"duplicate")) {
    char out[CLOCK_TIMER_REPLY];
    assert(clock_timer_request("start\t90\t泡茶",out,sizeof out));
    assert(clock_timer_request("pause\t1",out,sizeof out));
    char source[160];
    assert(strlen(out)<sizeof source);
    strcpy(source,out);
    linux_status_tap(WIDTH-32,WIDTH);
    tap_time_icon(T_countdown_timer);
    for (unsigned lang=0;lang<UI_LANGUAGE_COUNT;++lang) {
      desktop_set_language(lang);
      render();
      struct ControlRect copy=occlusion_hint_box(WIN_TIME,T_timer_duplicate);
      struct ControlRect plus=occlusion_hint_box(WIN_TIME,T_timer_extend);
      struct ControlRect minus=occlusion_hint_box(WIN_TIME,T_timer_shorten);
      assert(copy.w>=30 && copy.x+copy.w<=minus.x);
      assert(minus.w>=30 && minus.x+minus.w<=plus.x);
    }
    tap_time_icon(T_timer_duplicate);
    expect("\n2\t90\t");
    key_time(KEY_D);
    assert(clock_timer_request("list",out,sizeof out));
    assert(!strncmp(source,out,strlen(source)));
    assert(strstr(out,"\trunning\t泡茶\n3\t90\t"));
    expect("\trunning\t泡茶\n");
    for (int i=4;i<=8;++i) {
      assert(clock_timer_request("duplicate\t1",out,sizeof out));
      assert(!strncmp(source,out,strlen(source)));
    }
    assert(clock_timer_request("duplicate\t1",out,sizeof out) && !strcmp(out,"E\tfull\n"));
    assert(clock_timer_request("duplicate\t99",out,sizeof out) && !strcmp(out,"E\tstate\n"));
    puts("四語倒數複製、鍵盤、原倒數保留、八筆上限與無效編號通過。");
    return 0;
  }
  if (!strcmp(argv[1],"first")) {
    expect("v1\n");
    linux_status_tap(WIDTH-32,WIDTH);
    assert(window_focus() == WIN_TIME);
    // 從狀態列進入時區設定，取消草稿後再前往倒數計時器。
    key_time(KEY_SPACE);
    key_time(KEY_ESCAPE);
    assert(!window_get(WIN_TIME)->open);
    linux_status_tap(WIDTH-32,WIDTH);
    tap_time_icon(T_countdown_timer);
    const struct Window *clock=window_get(WIN_TIME);
    if (clock->w>clock->min_w) {
      int x=clock->x+clock->w-1, y=clock->y+clock->h/2+LINUX_STATUS_HEIGHT;
      int delta=clock->w-clock->min_w;
      linux_pointer(x,y,true,true);
      linux_pointer(x-delta,y,true,true);
      linux_pointer(x-delta,y,false,true);
    }
    assert(clock->w==clock->min_w);
    for (unsigned language=0;language<UI_LANGUAGE_COUNT;++language) {
      desktop_set_language(language);
      render();
      struct ControlRect name=occlusion_hint_box(WIN_TIME,T_timer_title_hint);
      struct ControlRect tab=occlusion_hint_box(WIN_TIME,T_countdown_timer);
      assert(name.y>=tab.y+tab.h+4 && name.y+name.h<=clock->y+36+78);
      assert(name.x>=clock->x+17+text_width_pixels(tr(T_countdown_timer),22));
      assert(name.x+name.w<=clock->x+clock->w-12);
    }
    desktop_set_language(1);
    const unsigned add[] = {T_timer_add_hour,T_timer_add_minute,T_timer_add_second};
    const unsigned subtract[] = {T_timer_subtract_hour,T_timer_subtract_minute,T_timer_subtract_second};
    render();
    int previous_right=0;
    for (unsigned i = 0; i < sizeof add/sizeof *add; ++i) {
      struct ControlRect left=occlusion_hint_box(WIN_TIME,subtract[i]);
      struct ControlRect right=occlusion_hint_box(WIN_TIME,add[i]);
      assert(left.x>=previous_right+8 && right.x>=left.x+left.w+32 && left.y==right.y);
      previous_right=right.x+right.w;
      tap_time_icon(add[i]);
      tap_time_icon(add[i]);
      tap_time_icon(subtract[i]);
    }
    tap_time_icon(T_timer_title_hint);
    assert(clock_timer_editor());
    memset(clock_timer_editor(),'a',81);
    clock_timer_editor()[81]=0;
    tap_time_icon(T_timer_start);
    assert(!clock_timer_editor());
    tap_time_icon(T_timer_title_hint);
    assert(clock_timer_editor() && strlen(clock_timer_editor())==81);
    clock_timer_editor()[0]=0;
    assert(clipboard_copy("會議 提醒"));
    on_key(KEY_LEFT_CTRL,true);
    on_key(KEY_PASTE,true);
    on_key(KEY_PASTE,false);
    on_key(KEY_LEFT_CTRL,false);
    assert(!strcmp(clock_timer_editor(),"會議 提醒"));
    key_time(KEY_F6);
    assert(!clock_timer_editor());
    key_time(KEY_F6);
    tap_time_icon(T_timer_title_hint);
    assert(clock_timer_editor() && !strcmp(clock_timer_editor(),"會議 提醒"));
    key_time(KEY_ENTER);
    expect("\t3961\t");
    expect("\trunning\t會議 提醒\n");
    tap_time_icon(T_timer_title_hint);
    assert(clock_timer_editor() && !*clock_timer_editor());
    key_time(KEY_TAB);
    assert(!clock_timer_editor());
    assert(linux_surface_key(KEY_DOWN,true));
    assert(linux_surface_key(KEY_SPACE,true));
    assert(linux_surface_key(KEY_SPACE,false));
    expect("\tpaused\t");
    char timer_reply[CLOCK_TIMER_REPLY];
    uint64_t left, extended;
    assert(clock_timer_request("list",timer_reply,sizeof timer_reply));
    assert(sscanf(timer_reply,"v1\n1\t3961\t%" SCNu64,&left)==1);
    render();
    struct ControlRect extend_box=occlusion_hint_box(WIN_TIME,T_timer_extend);
    struct ControlRect resume=occlusion_hint_box(WIN_TIME,T_stopwatch_resume);
    assert(extend_box.w>=30 && extend_box.x+extend_box.w<=resume.x);
    tap_time_icon(T_timer_extend);
    expect("\t4021\t");
    key_time(KEY_KP_PLUS);
    assert(clock_timer_request("list",timer_reply,sizeof timer_reply));
    assert(sscanf(timer_reply,"v1\n1\t4081\t%" SCNu64,&extended)==1 && extended==left+120000);
    render();
    struct ControlRect minus=occlusion_hint_box(WIN_TIME,T_timer_shorten);
    assert(minus.w>=30 && minus.x+minus.w<=extend_box.x);
    tap_time_icon(T_timer_shorten);
    key_time(KEY_KP_MINUS);
    assert(clock_timer_request("list",timer_reply,sizeof timer_reply));
    assert(sscanf(timer_reply,"v1\n1\t3961\t%" SCNu64,&extended)==1 && extended==left);
    key_time(KEY_EQUAL);
    key_time(KEY_MINUS);
    expect("\t3961\t");
    key_time(KEY_KP_PLUS);
    key_time(KEY_KP_PLUS);
    expect("\t4081\t");
    expect("\tpaused\t會議 提醒\n");
    tap_time_icon(T_timer_resume_all);
    expect("\trunning\t會議 提醒\n");
    tap_time_icon(T_timer_pause_all);
    expect("\tpaused\t會議 提醒\n");
    for (unsigned language = 0; language < UI_LANGUAGE_COUNT; ++language) {
      desktop_set_language(language);
      render();
    }
    const unsigned tabs[]={T_clock_zone,T_countdown_timer,T_stopwatch,T_alarm,T_world_clock};
    for (unsigned language=0;language<UI_LANGUAGE_COUNT;++language) {
      desktop_set_language(language);
      render();
      int right=0;
      for (size_t i=0;i<sizeof tabs/sizeof *tabs;++i) {
        struct ControlRect tab=occlusion_hint_box(WIN_TIME,tabs[i]);
        assert(tab.w>=20 && (!i || tab.x==right));
        right=tab.x+tab.w;
      }
      tap_time_icon(T_stopwatch);
      render();
      assert(occlusion_hint_box(WIN_TIME,T_stopwatch_start).w);
      tap_time_icon(T_countdown_timer);
    }
    key_time(KEY_F6);
    stopwatch_expect("v1\tidle\t0\n");
    tap_time_icon(T_stopwatch_start);
    stopwatch_expect("v1\trunning\t");
    assert(clock_timer_wait(30000,true) <= 100);
    assert(clock_timer_wait(30000,false) == 30000);
    poll(NULL,0,25);
    tap_time_icon(T_stopwatch_lap);
    key_time(KEY_F6);
    expect("\tpaused\t");
    assert(clock_timer_wait(30000,true) == 30000);
    key_time(KEY_F6);
    key_time(KEY_TAB);
    key_time(KEY_SPACE);
    stopwatch_expect("v1\tpaused\t");
    char before[STOPWATCH_REPLY], after[STOPWATCH_REPLY];
    assert(stopwatch_request("status",before,sizeof before));
    poll(NULL,0,25);
    assert(stopwatch_request("status",after,sizeof after));
    assert(!strcmp(before,after));
    uint64_t elapsed, lap;
    assert(sscanf(after,"v1\tpaused\t%" SCNu64 "\n%" SCNu64,&elapsed,&lap) == 2 &&
           lap >= 25 && elapsed >= lap);
    for (unsigned language = 0; language < UI_LANGUAGE_COUNT; ++language) {
      desktop_set_language(language);
      render();
      struct ControlRect undo=occlusion_hint_box(WIN_TIME,T_stopwatch_undo);
      struct ControlRect copy=occlusion_hint_box(WIN_TIME,T_stopwatch_copy);
      assert(undo.w>=36 && undo.x+undo.w<copy.x);
    }
    tap_time_icon(T_stopwatch_undo);
    snprintf(before,sizeof before,"v1\tpaused\t%" PRIu64 "\n",elapsed);
    assert(stopwatch_request("status",after,sizeof after) && !strcmp(before,after));
    render();
    assert(!occlusion_hint_box(WIN_TIME,T_stopwatch_undo).w);
    assert(!occlusion_hint_box(WIN_TIME,T_stopwatch_copy).w);
    assert(stopwatch_request("undo",after,sizeof after) && !strcmp(after,"E\tstate\n"));
    tap_time_icon(T_stopwatch_reset);
    stopwatch_expect("v1\tidle\t0\n");
    tap_time_icon(T_stopwatch_start);
    for (unsigned lap_number = 0; lap_number < 64; ++lap_number)
      assert(stopwatch_request("lap",after,sizeof after) && !strncmp(after,"v1\trunning\t",11));
    assert(stopwatch_request("lap",after,sizeof after) && !strcmp(after,"E\tfull\n"));
    render();
    assert(!occlusion_hint_box(WIN_TIME,T_stopwatch_lap).w);
    // 最小寬度之外也跑四欄版，涵蓋無前圈的第一筆及最新一筆。
    for (unsigned language=0; language<UI_LANGUAGE_COUNT; ++language) {
      desktop_set_language(language);
      key_time(KEY_HOME);
      clock_timer_draw(800,510);
      key_time(KEY_END);
      clock_timer_draw(800,510);
    }
    render();
    key_time(KEY_END);
    tap_time_icon(T_stopwatch_copy);
    char table[CLIPBOARD_CAPACITY];
    assert(clipboard_paste(table));
    assert(strstr(table,"lap\tsplit_ms\ttotal_ms\n1\t")==table);
    const char *last = strrchr(table,'\n');
    assert(last && !strncmp(last,"\n64\t",4));
    const unsigned modifiers[] = {KEY_LEFT_CTRL,KEY_LEFT_SUPER};
    for (size_t i=0;i<sizeof modifiers/sizeof *modifiers;++i) {
      char copied[CLIPBOARD_CAPACITY];
      assert(clipboard_copy("test"));
      linux_surface_key(modifiers[i],true);
      key_time(KEY_COPY);
      linux_surface_key(modifiers[i],false);
      assert(clipboard_paste(copied) && !strcmp(copied,table));
      linux_surface_key(modifiers[i],true);
      key_time(KEY_Z);
      linux_surface_key(modifiers[i],false);
      assert(stopwatch_request("status",after,sizeof after));
      assert(!strncmp(after,"v1\trunning\t",11));
      int lines=0;
      for (const char *p=after;*p;++p) if (*p=='\n') ++lines;
      assert(lines==64);
      tap_time_icon(T_stopwatch_lap);
      assert(stopwatch_request("lap",after,sizeof after) && !strcmp(after,"E\tfull\n"));
      tap_time_icon(T_stopwatch_copy);
      assert(clipboard_paste(table));
    }
    key_time(KEY_HOME);
    tap_time_icon(T_stopwatch_pause);
    tap_time_icon(T_stopwatch_resume);
    stopwatch_expect("v1\trunning\t");
    tap_time_icon(T_stopwatch_pause);
    key_time(KEY_PAGEDOWN);
    tap_time_icon(T_stopwatch_reset);
    stopwatch_expect("v1\tidle\t0\n");
    linux_surface_key(KEY_ESCAPE,true);
    linux_surface_key(KEY_ESCAPE,false);
    assert(!window_get(WIN_TIME)->open);
  } else {
    expect("\t4081\t");
    expect("\tpaused\t耐心測試\n");
    expect("\tfinished\t到期測試\n");
    assert(clock_timer_finished());
    stopwatch_expect("v1\tidle\t0\n");
  }
  desktop_open_start();
  FILE *ready = fopen("/tmp/clock-timer-ready","w");
  assert(ready && !fclose(ready));
  uint64_t end = hal.millis()+16000;
  while (hal.millis() < end && access("/tmp/clock-timer-done",F_OK)) {
    struct pollfd waiters[DESKTOP_OPEN_FDS];
    desktop_open_waiters(waiters);
    poll(waiters,DESKTOP_OPEN_FDS,clock_timer_wait(20,true));
    desktop_open_poll(waiters,hal.millis(),true);
    clock_timer_poll(true);
    if (clock_timer_finished() && !window_get(WIN_TIME)->open &&
        notification_banner_tap(WIDTH-140,36,WIDTH)) {
      assert(window_focus() == WIN_TIME);
      assert(clock_timer_wait(30000,true) > 100);
      FILE *clicked = fopen("/tmp/clock-timer-banner","w");
      assert(clicked && !fclose(clicked));
    }
  }
  assert(!access("/tmp/clock-timer-done",F_OK));
  puts("日期與時間、倒數、碼表分圈、通知橫幅及原生桌面通道通過。");
}
