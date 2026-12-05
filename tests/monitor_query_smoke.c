#ifndef AGENTICOS_LINUX
#define AGENTICOS_LINUX
#endif
#include "../linux/monitor-view.c"
#include "../linux/process-view.c"
#undef NDEBUG
#include <assert.h>

static unsigned redraws;
static uint64_t tick;
static uint64_t test_clock(void) { return tick; }
const Hardware hal = {.millis=test_clock};

void desktop_invalidate(void) { ++redraws; }
void desktop_discard_input(void) {}
void input_caret_reset(void) {}
const char *tr(unsigned id) { return id == T_proc_tree ? "Process tree" : ""; }
int text_width(const char *text) { return (int)strlen(text)*8; }

static char mount_request[32];
static bool mount_analyze;
void files_open_directory(const char *path) { (void)path; }
void files_open_mount(const char *id, bool analyze) {
  snprintf(mount_request,sizeof mount_request,"%s",id);
  mount_analyze = analyze;
}

static void deliver(const char *record) {
  char line[160];
  assert(strlen(record) < sizeof line);
  strcpy(line, record);
  receive_line(line);
}

static void verify_resource_stream(void) {
  const char first[] = "R\t7\t/tmp/";
  const char second[] = "report\t\nR\t8\tTCP  LISTEN\t127.0.0.1:1234\n";
  assert(resource_bytes(first,sizeof first-1) && !resources.count);
  assert(resource_bytes(second,sizeof second-1) && resources.count == 2);
  assert(resources.rows[0].fd == 7 && !strcmp(resources.rows[0].title,"/tmp/report"));
  assert(!strcmp(resources.rows[1].address,"127.0.0.1:1234"));
  const char invalid[] = "R\t9\tbad\tvalue\textra\n";
  assert(!resource_bytes(invalid,sizeof invalid-1) && resources.count == 2);
  const char changed[] = "E\tchanged\n";
  assert(resource_bytes(changed,sizeof changed-1) && resources.ended);
  assert(resources.notice == T_proc_signal_changed && !resources.count);
  assert(!resource_bytes(second,sizeof second-1));
  stop_resources();
  assert(!resources.rows && !resources.ended);
}

static void verify_location_stream(void) {
  resources.page = RESOURCE_LOCATIONS;
  const char first[] = "L\texe\tok\t2f6269";
  const char second[] = "6e2f7368\nL\tcwd\tpermission\t\nEND\tok\n";
  assert(resource_bytes(first,sizeof first-1) && !resources.places[LOC_EXE].state);
  assert(resource_bytes(second,sizeof second-1) && resources.ended);
  assert(!strcmp(resources.places[LOC_EXE].path,"/bin/sh") && location_enabled(LOC_COPY));
  assert(resources.places[LOC_CWD].state == LOC_PERMISSION && !location_enabled(LOC_ACTIONS+LOC_OPEN));
  stop_resources();
  resources.page = RESOURCE_LOCATIONS;
  char invalid[] = "L\texe\tok\t2f00";
  assert(!resource_record(invalid) && !resources.places[LOC_EXE].state);
  char deleted[] = "L\texe\tunreachable\t2f61";
  char nontext[] = "L\tcwd\tok\t2fff";
  char end[] = "END\tok";
  assert(resource_record(deleted) && resource_record(nontext) && resource_record(end));
  assert(location_enabled(LOC_COPY) && !location_enabled(LOC_OPEN));
  assert(!location_enabled(LOC_ACTIONS+LOC_COPY));
  stop_resources();
}

static void verify_process_search(void) {
  page = PROCESSES;
  order = BY_PID;
  descending = false;
  process_view_find();
  strcpy(process_view_search_editor(),"woRK");
  deliver("BEGIN");
  deliver("P\t14\t10\t1\tS\t1\t0\t-1\t0\t0\t0\tWorker");
  assert(visible_processes() == 1 && visible_process(0)->pid == 14);
  deliver("P\t17\t11\t1\tS\t1\t0\t-1\t0\t0\t0\tbackground-worker");
  deliver("U\t170");
  assert(visible_processes() == 2 && visible_process(1)->pid == 17);
  deliver("END");
  descending = true;
  sort_snapshot();
  assert(visible_processes() == 2 && visible_process(0)->pid == 17);
  deliver("BEGIN");
  deliver("P\t25\t12\t1\tS\t1\t0\t-1\t0\t0\t0\t新Worker");
  deliver("U\t170");
  assert(visible_processes() == 2 && visible_process(0)->pid == 17);
  deliver("END");
  assert(visible_processes() == 1 && visible_process(0)->pid == 25);
  strcpy(process_view_search_editor(),"新");
  assert(visible_processes() == 1 && visible_process(0)->pid == 25);
  strcpy(process_view_search_editor(),"170");
  assert(visible_processes() == 1 && visible_process(0)->pid == 170);
  strcpy(process_view_search_editor(),"17");
  assert(!visible_processes());
  assert(process_view_back());
  assert(visible_processes() == 2 && !filter.indices && !process_view_search_editor());
  monitor_close();
}

int main(void) {
  verify_resource_stream();
  verify_location_stream();
  deliver("BEGIN");
  deliver("R\t0\tmemory\tRAM\t21\t%\tok");
  assert(receiving && querying && samples == 0 && redraws > 0);
  assert(view_count() == 1 && !strcmp(view_rows()[0].value, "21"));

  deliver("R\t0\tmemory\tRAM\t22\t%\tok");
  assert(view_total() == 1 && !strcmp(view_rows()[0].value, "22"));
  deliver("R\t1\tcpu\tCPU\t15\t%\tok");
  assert(receiving && view_count() == 2 && !strcmp(view_rows()[1].key, "cpu"));
  deliver("END");
  assert(!receiving && !querying && samples == 1 && charts[0][HISTORY - 1] == 15);

  deliver("BEGIN");
  assert(view_count() == 2);
  deliver("ERR\t連線中斷");
  assert(!querying && !strcmp(error, "連線中斷") && view_count() == 2 && samples == 1);
  deliver("BEGIN");
  deliver("M\tcpu\tCPU\t8\t%");
  deliver("END");
  assert(samples == 2 && view_count() == 1 && !strcmp(view_rows()[0].value, "8"));
  page = PROCESSES;
  deliver("BEGIN");
  deliver("P\t4294967296\t1\t1\tS\t1\t0\t-1\t0\t0\t0\toverflow");
  deliver("P\t1\t18446744073709551616\t1\tS\t1\t0\t-1\t0\t0\t0\toverflow");
  deliver("P\t1\t1\t1\tS\t1\t-2147483649\t-1\t0\t0\t0\toverflow");
  deliver("P\t1\t1\t1\tS\t1\t0\t-1\t0\t0\tbad");
  deliver("U\t1garbage");
  assert(snapshot()->count == 0);
  deliver("P\t3\t123\t1\tS\t2\t0\t120\t99\t250\t500\tworker (a)");
  assert(snapshot()->count == 1 && snapshot()->rows[0].cpu == 120);
  assert(!resources.available);
  deliver("P\tresources\t1");
  assert(resources.available && snapshot()->count == 1);
  deliver("U\t1");
  deliver("END");
  assert(current.count == 2 && current.rows[0].pid == 1);
  process_view_tap(250, LIST_Y + STEP + 1, 186, 880, 620);
  assert(detail_pid == 3 && detail_start == 123);
  assert(!open_signal_dialog(true));
  deliver("BEGIN");
  deliver("P\tactions\t0");
  assert(!open_signal_dialog(true));
  deliver("P\tactions\t1");
  assert(open_signal_dialog(true) && signal_choice == SIGNAL_CANCEL && signal_suspend == SIGNAL_CANCEL);
  assert(process_view_back());
  deliver("P\tsuspend\t1");
  assert(open_signal_dialog(true) && signal_choice == SIGNAL_CANCEL && signal_suspend == SIGNAL_STOP);
  assert(process_view_back());
  assert(!process_view_confirming() && detail_pid == 3);
  for (int i = 1; i <= 5000; ++i) {
    char line[150];
    snprintf(line, sizeof line, "P\t%d\t444\t1\tS\t1\t0\t%d\t512\t1024\t1\ttest", i, i);
    deliver(line);
  }
  assert(snapshot()->count == 2);
  deliver("END");
  assert(current.count == 5000 && current.rows[2].start != detail_start);
  assert(!open_signal_dialog(true));
  process_view_tap(190, 19, 186, 880, 620);
  process_view_tap(190, HEAD_Y + 10, 186, 880, 620);
  for (int j = 0; j < 5000; ++j) assert(current.rows[j].pid == (unsigned)(5000 - j));
  process_view_tap(190, HEAD_Y + 10, 186, 880, 620);
  for (int j = 0; j < 5000; ++j) assert(current.rows[j].pid == (unsigned)(j + 1));
  struct Columns c = columns(186, 856);
  process_view_tap(c.cpu, HEAD_Y + 10, 186, 880, 620);
  assert(!detail_pid && current.rows[0].pid == 5000);
  process_view_tap(850,600,186,880,620);
  assert(!first);
  monitor_scroll(250,150,895,620,3);
  assert(first == 3 && scroll_bar_visible(&monitor_scroll_input[MONITOR_DATA_PANE]));
  monitor_scroll_tick(tick=SCROLLBAR_IDLE_MS);
  assert(!scroll_bar_visible(&monitor_scroll_input[MONITOR_DATA_PANE]));
  struct ScrollBar bar = monitor_bar(MONITOR_DATA_PANE,895,620);
  monitor_scroll_hover(bar.track.x+4,bar.thumb.y+4,895,620);
  assert(scroll_bar_visible(&monitor_scroll_input[MONITOR_DATA_PANE]));
  monitor_scroll(250,150,895,620,10000);
  assert((size_t)first == bar.last);
  deliver("BEGIN");
  deliver("U\t42");
  deliver("END");
  clamp_first(current.count, 620);
  assert(!first && current.rows[0].pid == 42 && !current.rows[0].state);
  process_view_tap(190, HEAD_Y + 10, 186, 880, 620);
  deliver("BEGIN");
  deliver("U\t20");
  deliver("U\t90");
  deliver("U\t10");
  deliver("U\t60");
  deliver("END");
  assert(current.count == 4 && current.rows[0].pid == 10 && current.rows[1].pid == 20 &&
         current.rows[2].pid == 60 && current.rows[3].pid == 90);
  page = DISKS;
  count = 0;
  deliver("BEGIN");
  deliver("M\titem\t/\t2 GiB / 8 GiB\t32");
  deliver("M\tavail\t\t6 GiB\t");
  assert(io_layout(600).count == 1);
  deliver("END");
  tap_io(350, 105, 900, 600);
  assert(!strcmp(io_detail, "32") && io_layout(600).count == 1);
  assert(!io_layout(600).actions);
  deliver("BEGIN");
  deliver("M\titem\t/mnt\t8 GiB / 16 GiB\t44\tmount_path");
  deliver("M\tavail\t\t8 GiB\t");
  assert(io_layout(600).group);
  deliver("END");
  assert(!io_layout(600).group);
  tap_io(189, 21, 900, 600);
  assert(!*io_detail);
  tap_io(350, 105, 900, 600);
  assert(!strcmp(io_detail,"44") && io_layout(600).actions);
  struct ControlRect open = io_mount_button(900,false), analyze = io_mount_button(900,true);
  tap_io(open.x+10,open.y+10,900,600);
  assert(!strcmp(mount_request,"44") && !mount_analyze);
  tap_io(analyze.x+10,analyze.y+10,900,600);
  assert(!strcmp(mount_request,"44") && mount_analyze);
  monitor_close();
  assert(!current.rows && !incoming.rows);
  verify_process_search();
  puts("活動監視器已逐筆顯示數值、合併更新，並完成錯誤與快照相容性測試。");
}
