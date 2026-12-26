#ifndef AGENTICOS_LINUX
#define AGENTICOS_LINUX
#endif
#include "../linux/monitor/monitor-view.c"
#include "../linux/monitor/process-view.c"
#undef NDEBUG
#include <assert.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/statvfs.h>

static unsigned redraws;
static uint64_t tick;
static bool monitor_visible = true;
static FilePickerChoice log_picker;
static char log_name[32];
static uint64_t test_clock(void) { return tick; }
const Hardware hal = {.millis=test_clock};

void desktop_invalidate(void) { ++redraws; }
void desktop_discard_input(void) {}
void input_caret_reset(void) {}
void linux_open_network_diagnostics(void) {}
const char *linux_connected_wifi_name(const char *name) { (void)name; return ""; }
bool network_wifi_radio(const char *name,uint64_t now,struct WifiRadio *out) {
  (void)name;
  (void)now;
  (void)out;
  return false;
}
void window_open(enum WinId id) { assert(id == WIN_MONITOR); }
void window_close(enum WinId id) {
  if (id == WIN_FILE_PICKER) { log_picker = NULL; return; }
  assert(id == WIN_MONITOR);
  monitor_close();
}
bool file_picker_belongs_to(enum WinId owner) { return owner == WIN_MONITOR && log_picker; }
void file_picker_save(enum WinId owner,const char *directory,const char *suggested,unsigned title,
                      FilePickerChoice chosen,void *context) {
  unsigned expected = log_view.dependencies ? T_services_dependencies_export : T_monitor_log_export;
  assert(owner == WIN_MONITOR && !strcmp(directory,".") && title == expected && !context);
  assert(!log_picker && chosen);
  snprintf(log_name,sizeof log_name,"%s",suggested);
  log_picker = chosen;
}
static void (*approval)(void);
static unsigned approval_action;
const struct Window *window_get(enum WinId id) {
  static const struct Window w = {.open=true};
  assert(id == WIN_MONITOR);
  return &w;
}
bool window_content_visible(enum WinId id) { return window_get(id)->open && monitor_visible; }
static const char *test_graphics_name;
static enum GraphicsDeviceKind test_graphics_kind;
const char *graphics_device(void) { return test_graphics_name; }
enum GraphicsDeviceKind graphics_device_kind(void) { return test_graphics_kind; }
bool screen_guard_active(void) { return approval != NULL; }
bool linux_screen_awake(void) { return true; }
bool screen_guard_authorize(unsigned action,const char *target,void (*run)(void)) {
  assert(!approval && !strcmp(target,action == T_kernel_log_admin ? "Kernel logs" : "sshd"));
  approval_action = action;
  approval = run;
  return true;
}
const char *tr(unsigned id) {
  if (id == T_scheduled_estimate) return "Estimated next run (local)";
  if (id == T_proc_tree) return "Process tree";
  if (id == T_proc_signal_changed) return "Process identity changed";
  if (id == T_unknown) return "Unknown";
  if (id == T_io_ro) return "Read only";
  if (id == T_io_rw) return "Read / write";
  if (id == T_io_mount_shared_slave) return "Shared and receives upstream changes";
  if (id == T_battery_cold) return "Too cold";
  if (id == T_battery_time_to_empty) return "Estimated runtime left";
  if (id == T_battery_time_to_full) return "Estimated time to full";
  if (id == T_thermal_fan) return "Fan";
  if (id == T_thermal_flag_on) return "Yes";
  if (id == T_gpu_suspended) return "Suspended";
  if (id == T_gpu_vram_free) return "Free VRAM";
  if (id == T_hardware_unreported) return "Unreported";
  if (id == T_cpu_offline) return "Offline";
  if (id == T_monitor_unavailable) return "Unavailable";
  if (id == T_monitor_bmc_disabled) return "Controller protocol is disabled";
  if (id == T_kernel_log_permission) return "Permission denied";
  if (id == T_system_logs_permission) return "System log permission denied";
  if (id == T_kernel_logs) return "Kernel logs";
  if (id == T_dependency_requires) return "Requires";
  if (id == T_dependency_after) return "Starts after";
  if (id == T_services_dependencies_error) return "Could not read service dependencies";
  if (id == T_boot_first) return "Boot to first desktop frame";
  if (id == T_dispatch_thermal) return "Thermal limit";
  if (id == T_dispatch_low_power) return "Low Power Mode";
  if (id == T_agent_ram) return "Dispatch RAM";
  if (id == T_dispatch_slots) return "Agent slots";
  if (id == T_dispatch_memory) return "RAM pressure";
  if (id == T_dispatch_cgroup_memory) return "Group RAM limit";
  if (id == T_dispatch_cpu_affinity) return "CPU affinity";
  if (id == T_dispatch_cgroup_cpu) return "Group CPU quota";
  if (id == T_dispatch_process_as) return "Process address space limit";
  if (id == T_agent_as) return "Sampler address space left";
  if (id == T_dispatch_process_fds) return "Process descriptor limit";
  if (id == T_dispatch_cgroup_pids) return "Group task limit";
  if (id == T_dispatch_contention) return "Busy";
  if (id == T_dispatch_capacity) return "Normal";
  if (id == T_dispatch_cpu) return "CPU busy";
  if (id == T_dispatch_io) return "I/O busy";
  if (id == T_boot_latest_first) return "Boot to current desktop frame";
  return "";
}
int text_width(const char *text) { return (int)strlen(text)*8; }
int wrap(int x,int y,int right,const char *text,int lo,int hi,uint32_t ink) {
  (void)x; (void)right; (void)lo; (void)hi; (void)ink;
  int lines = 1;
  for (; *text; ++text) if (*text == '\n') ++lines;
  return y+20*lines;
}

static char mount_request[32];
static bool mount_analyze;
void files_open_directory(const char *path) { (void)path; }
bool files_can_unmount(const char *path) { return !strncmp(path,"/mnt",4); }
void files_confirm_unmount(const char *id,const char *path) { (void)id; (void)path; }
void files_open_mount(const char *id, bool analyze) {
  snprintf(mount_request,sizeof mount_request,"%s",id);
  mount_analyze = analyze;
}

static struct IoPageLayout io_layout(int h) {
  return io_layout_for(885,h);
}

static void deliver(const char *record) {
  char line[160];
  assert(strlen(record) < sizeof line);
  strcpy(line, record);
  receive_line(line);
}

static void verify_io_overview_layout(void) {
  struct Row sample={.key="space_bytes",.value="100",.limits={"65","30"}};
  struct DiskReading disk=disk_reading(&sample,0,1);
  assert(disk.measured && disk.total==100 && disk.occupied==65 && disk.free==30);
  assert(disk_restricted(disk)==5);
  assert(io_metric_ink(T_io_inode_available,"0")==DANGER_INK);
  assert(io_metric_ink(T_io_inode_available,"—")==INK);
  assert(io_metric_ink(T_io_avail,"0 B")==DANGER_INK);
  assert(io_metric_ink(T_io_read,"0 B/s")==INK);
  strcpy(sample.limits[1],"35");
  assert(!disk_restricted(disk_reading(&sample,0,1)));
  strcpy(sample.limits[1],"36");
  assert(!disk_reading(&sample,0,1).measured);
  strcpy(sample.limits[1],"3x");
  assert(!disk_reading(&sample,0,1).measured);
  strcpy(sample.limits[1],"");
  assert(!disk_reading(&sample,0,1).measured);
  strcpy(io_detail,"21");
  for (int width=470;width<=1152;++width) {
    int right=width-15;
    struct ControlRect back=control_detail_back(CONTENT_X);
    struct ControlRect unmount=disk_toolbar(right,0);
    struct ControlRect check=disk_toolbar(right,1);
    struct ControlRect refresh=disk_toolbar(right,2);
    assert(unmount.x>=back.x+back.w && unmount.x+unmount.w<check.x);
    assert(check.x+check.w<refresh.x && refresh.x+refresh.w<=right);
    assert(refresh.y+refresh.h<=storage_button(right).y);
    assert(monitor_net_toolbar(right,true).x>=back.x+back.w);
  }
  io_detail[0]=0;
  page=NETWORK;
  deliver("BEGIN");
  deliver("M\titem\ten0\t\t21");
  deliver("M\tlink_info\t\twireless\t");
  deliver("M\tipv4\t\t192.168.1.50\t");
  deliver("M\tipv6\t\tfe80::1\t");
  deliver("M\tipv6\t\tfe80::2\t");
  deliver("M\tnet_packets\t\t12345\t555\t\t0\t73");
  deliver("END");
  tap_io(275,105,485,410);
  struct IoPageLayout narrow=io_layout_for(485,410);
  assert(narrow.group && narrow.stacked && narrow.count==9+NET_STATISTICS);
  struct NetMonitorReading net=net_reading(narrow.records,narrow.begin,narrow.end);
  char pps[32];
  net_packet_rate(net.packets,0,pps,sizeof pps);
  assert(!strcmp(pps,"0 pps"));
  net_packet_rate(net.packets,1,pps,sizeof pps);
  assert(!strcmp(pps,"73 pps"));
  net_packet_rate(&(struct Row){.value="100"},0,pps,sizeof pps);
  assert(!strcmp(pps,"—"));
  assert(monitor_key(KEY_END,true,false,500,410));
  assert(io_top==narrow.count-narrow.visible);
  struct IoPageLayout wide=io_layout_for(945,410);
  assert(!wide.stacked && wide.count==NET_STATISTICS && io_top==wide.count-wide.visible);
  assert(wide.address_rows==9);
  assert(io_table_first(false,io_top,wide.address_rows,wide.visible)==wide.address_rows-wide.visible);
  assert(io_table_first(false,io_top,4,wide.visible)==0);
  assert(io_table_first(true,io_top,4,wide.visible)==io_top);
  assert(monitor_key(KEY_HOME,true,false,960,410) && !io_top);
  assert(io_back());
  monitor_close();
  page=DISKS;
  deliver("BEGIN");
  deliver("M\titem\t/\t\t32\tmount_path");
  deliver("M\titem\t/mnt\t\t44\tmount_path");
  deliver("END");
  assert(monitor_key(KEY_DOWN,true,false,500,410) && health_query.cursor==1);
  assert(monitor_key(KEY_ENTER,true,false,500,410) && !strcmp(io_detail,"44"));
  assert(monitor_key(KEY_ESCAPE,true,false,500,410) && !*io_detail && health_query.cursor==1);
  assert(monitor_key(KEY_UP,true,false,500,410) && health_query.cursor==0);
  assert(monitor_key(KEY_KP_ENTER,true,false,500,410) && !strcmp(io_detail,"32"));
  monitor_close();
}

static void verify_resource_stream(void) {
  const char first[] = "R\t7\t/tmp/";
  const char second[] = "report\t\nR\t8\tTCP  LISTEN\t127.0.0.1:1234\n";
  assert(resource_bytes(first,sizeof first-1) && !resources.count);
  assert(resource_bytes(second,sizeof second-1) && resources.count == 2);
  assert(resources.rows[0].id == 7 && !strcmp(resources.rows[0].title,"/tmp/report"));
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

static void verify_process_overview(void) {
  const int left=186;
  for (int w=268;w<=1040;++w) {
    int right=left+w;
    for (int h=300;h<=520;h+=5) {
      struct OverviewLayout layout=overview_layout(left,right,h);
      struct ControlRect previous=control_detail_back(left);
      for (int i=0;i<4;++i) {
        struct ControlRect r=layout.buttons[i];
        assert(r.x>=previous.x+previous.w+5 && r.w>=36 && r.x+r.w<=right);
        assert(process_view_refresh_hit(r.x,r.y,right)==(i==3));
        previous=r;
      }
      assert(layout.metrics+5*layout.row+7<=layout.related);
      previous=overview_link(left,right,layout.related,0);
      assert(previous.x>=left && previous.y+previous.h<=h-12);
      for (int i=1;i<3;++i) {
        struct ControlRect link=overview_link(left,right,layout.related,i);
        assert(link.x>previous.x+previous.w && link.x+link.w<=right);
        previous=link;
      }
    }
  }
  const enum SignalChoice choices[]={SIGNAL_KILL,SIGNAL_TERM,SIGNAL_STOP};
  for (int w=268;w<=800;w+=133) {
    int right=left+w;
    struct OverviewLayout layout=overview_layout(left,right,342);
    for (int i=0;i<3;++i) {
      struct ControlRect r=layout.buttons[i];
      process_view_tap(r.x+r.w/2,r.y+r.h/2,left,right,342);
      assert(signal_choice==(int)choices[i] && !process_view_action_pending());
      assert(!process_view_refresh_hit(right-20,20,right));
      struct ControlRect cancel=choice_button(left,right,SIGNAL_CANCEL);
      process_view_tap(cancel.x+4,cancel.y+4,left,right,342);
      assert(!process_view_confirming() && detail_pid==3 && !process_view_action_pending());
    }
  }
}

static void verify_process_columns(void) {
  page=PROCESSES;
  order=BY_PID;
  descending=false;
  deliver("BEGIN");
  deliver("P\t30\t10\t1\tS\t7\t0\t0\t0\t901\t0\talpha");
  deliver("P\t10\t11\t1\tR\t1\t0\t0\t0\t0\t0\tBeta");
  deliver("P\t20\t12\t1\tS\t7\t0\t0\t0\t0\t0\tALPHA");
  deliver("U\t5");
  deliver("END");
  for (int width=268;width<=1040;++width) {
    struct Columns c=columns(186,186+width);
    assert(c.name-186>=62 && c.cpu-c.name>=58 && c.rss-c.cpu>=65);
    assert(c.state-c.threads==(width>=656 ? 88 : 0));
    assert(c.threads-c.virt==(width>=784 ? 124 : 0));
    assert(c.virt-c.change==(width>=888 ? 104 : 0));
    assert(c.change-c.rss>=83 && c.user>=c.state && c.user<=186+width);
  }
  struct Columns large=columns(186,1016);
  process_view_tap(large.virt+8,HEAD_Y+10,186,1040,620);
  assert(order==BY_VIRTUAL && descending && current.rows[0].pid==30 && current.rows[3].pid==5);
  process_view_tap(large.virt+8,HEAD_Y+10,186,1040,620);
  assert(!descending && current.rows[0].pid==10 && current.rows[2].pid==30 && current.rows[3].pid==5);
  struct Columns c=columns(186,856);
  process_view_tap(c.threads+8,HEAD_Y+10,186,880,620);
  assert(order==BY_THREADS && descending && current.rows[0].pid==20 &&
         current.rows[1].pid==30 && current.rows[2].pid==10 && current.rows[3].pid==5);
  process_view_tap(c.threads+8,HEAD_Y+10,186,880,620);
  assert(!descending && current.rows[0].pid==10 && current.rows[1].pid==20 &&
         current.rows[2].pid==30 && current.rows[3].pid==5);
  process_view_tap(c.name,HEAD_Y+10,186,880,620);
  assert(order==BY_NAME && !descending && current.rows[0].pid==20 &&
         current.rows[1].pid==30 && current.rows[2].pid==10 && current.rows[3].pid==5);
  process_view_tap(c.cpu-1,HEAD_Y+10,186,880,620);
  assert(descending && current.rows[0].pid==10 && current.rows[1].pid==20 &&
         current.rows[2].pid==30 && current.rows[3].pid==5);
  deliver("BEGIN");
  deliver("P\t30\t10\t1\tS\t1\t0\t0\t0\t0\t0\tzeta");
  deliver("P\t10\t11\t1\tR\t1\t0\t0\t0\t0\t0\tBeta");
  deliver("END");
  assert(current.rows[0].pid==30 && current.rows[1].pid==10);
  monitor_close();
}

static void verify_memory_changes(void) {
  page=PROCESSES;
  order=BY_NAME;
  descending=false;
  deliver("BEGIN");
  deliver("P\t20\t10\t1\tS\t1\t0\t0\t1000\t0\t0\tBeta");
  deliver("P\t30\t11\t1\tR\t1\t0\t0\t900\t0\t0\tAlpha");
  deliver("P\t40\t12\t1\tR\t1\t0\t0\t333\t0\t0\tOther");
  deliver("P\t50\t13\t1\tR\t1\t0\t0\t18446744073709551615\t0\t0\tUnknown");
  deliver("END");
  for (int i=0;i<current.count;++i) assert(current.rows[i].rss_change==INT64_MIN);
  deliver("BEGIN");
  deliver("P\t10\t80\t1\tS\t1\t0\t0\t9999\t0\t0\tNew");
  deliver("P\t30\t11\t1\tR\t1\t0\t0\t800\t0\t0\tAlpha");
  deliver("P\t20\t10\t1\tS\t1\t0\t0\t2024\t0\t0\tBeta");
  deliver("P\t40\t92\t1\tR\t1\t0\t0\t9000\t0\t0\tReused");
  deliver("P\t50\t13\t1\tR\t1\t0\t0\t1024\t0\t0\tUnknown");
  deliver("END");
  struct Columns c=columns(186,1230);
  process_view_tap(c.change+30,HEAD_Y+10,186,1240,620);
  assert(order==BY_RSS_CHANGE && descending);
  assert(current.rows[0].pid==20 && current.rows[0].rss_change==1024);
  assert(current.rows[1].pid==30 && current.rows[1].rss_change==-100);
  for (int i=2;i<5;++i) assert(current.rows[i].rss_change==INT64_MIN);
  process_view_tap(c.change+30,HEAD_Y+10,186,1240,620);
  assert(!descending && current.rows[0].pid==30 && current.rows[1].pid==20);
  deliver("BEGIN");
  deliver("P\t20\t10\t1\tS\t1\t0\t0\t2024\t0\t0\tBeta");
  deliver("END");
  assert(current.count==1 && current.rows[0].rss_change==0);
  char value[42];
  memory_change_text(value,sizeof value,1024);
  assert(!strcmp(value,"+1.0 MiB"));
  memory_change_text(value,sizeof value,-100);
  assert(!strcmp(value,"-100 KiB"));
  memory_change_text(value,sizeof value,INT64_MIN);
  assert(!strcmp(value,"—"));
  monitor_close();
  puts("常駐記憶體增減、程序換位、PID 重用、未知讀數及雙向排序通過。");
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

static void verify_process_refresh(void) {
  page = PROCESSES;
  order = BY_RSS;
  descending = true;
  tree.enabled = true;
  strcpy(filter.text,"worker");
  deliver("BEGIN");
  unsigned redraw_on_begin = redraws;
  deliver("P\t14\t10\t0\tS\t1\t0\t0\t512\t1024\t0\tworker");
  assert(redraws == redraw_on_begin+1);
  deliver("P\t17\t11\t14\tS\t1\t0\t0\t256\t1024\t0\tworker2");
  deliver("END");
  assert(visible_processes() == 2 && tree.nodes[tree_pid_index(17)].parent == tree_pid_index(14));
  struct Process *shown = current.rows;
  deliver("BEGIN");
  redraw_on_begin = redraws;
  deliver("P\t14\t10\t0\tR\t1\t0\t2\t513\t1024\t1\tworker");
  deliver("P\t17\t11\t14\tS\t1\t0\t0\t257\t1024\t0\tworker2");
  assert(redraws == redraw_on_begin && current.rows[0].rss == 512);
  deliver("END");
  assert(redraws == redraw_on_begin+1 && current.rows == shown && current.rows[0].rss == 513);
  assert(!tree.topology_dirty && visible_process(0)->state == 'R');
  deliver("BEGIN");
  deliver("P\t14\t10\t0\tS\t1\t0\t0\t513\t1024\t1\tworker");
  deliver("P\t17\t11\t0\tS\t1\t0\t0\t257\t1024\t0\tworker2");
  deliver("END");
  assert(visible_processes() == 2 && tree.nodes[tree_pid_index(17)].parent == -1);
  deliver("BEGIN");
  deliver("P\t14\t10\t0\tS\t1\t0\t0\t512\t1024\t1\tworker");
  deliver("P\t17\t22\t0\tS\t1\t0\t0\t1024\t1024\t0\tother");
  deliver("END");
  assert(current.rows[0].pid == 17 && current.rows[0].start == 22);
  assert(visible_processes() == 1 && visible_process(0)->pid == 14);
  assert(tree.nodes[tree_pid_index(17)].parent == -1);
  for (int round = 0; round < 2; ++round) {
    deliver("BEGIN");
    for (int i = 1; i <= 1024; ++i) {
      char row[96];
      snprintf(row,sizeof row,"P\t%d\t100\t0\tS\t1\t0\t0\t512\t1024\t0\tworker",i);
      deliver(row);
    }
    deliver("END");
  }
  assert(current.capacity >= 1024 && incoming.capacity >= 1024);
  deliver("BEGIN");
  deliver("P\t14\t10\t0\tS\t1\t0\t0\t512\t1024\t1\tworker");
  deliver("END");
  assert(current.capacity == 64 && incoming.capacity == 0);
  assert(visible_processes() == 1 && visible_process(0)->pid == 14);
  monitor_close();
}

static void verify_top_io_stream(void) {
  assert(!strcmp(top_io_metrics[top_io_sort],"total"));
  for(int right = 535; right <= 1250; right += 55) {
    struct ListView list = top_io_list(right,480);
    for (int i=0;i<3;i++) {
      struct ControlRect r = top_io_heading(list,i);
      assert(r.w > 0 && r.y+r.h <= list.area.y && r.x+r.w < right);
      if(i) assert(top_io_heading(list,i-1).x+r.w < r.x);
    }
  }
  monitor_close();
  page = TOP_IO;
  deliver("BEGIN\ttop-io");
  deliver("M\ttop_io_coverage\t-\t4\t-\t-\t1\t7\t2\t1");
  deliver("M\ttop_io_process\tWriter\t32\tB/s\t-\t41\t200\t1024\t1056");
  assert(querying && !count);
  deliver("END");
  assert(!querying && health_query.done && !*error && top_io_count() == 1);
  struct ProcessTarget target;
  assert(top_io_identity(&rows[1],&target) && target.pid == 41 && target.start == 200);
  char rate[32];
  top_io_rate(rate,sizeof rate,rows[1].limits[2]);
  assert(!strcmp(rate,"1.00 KiB/s"));

  deliver("BEGIN\ttop-io");
  deliver("M\ttop_io_coverage\t-\t5\t-\t-\t2\t7\t2\t0");
  deliver("M\ttop_io_process\tPartial\t0\tB/s\t-\t42\t0\t1\t1");
  deliver("END");
  assert(top_io_count() == 1 && !strcmp(rows[1].label,"Writer") && *error);

  struct ControlRect read_button = top_io_heading(top_io_list(665,450),0);
  monitor_tap(read_button.x+5,read_button.y+5,680,450);
  assert(!strcmp(top_io_metrics[top_io_sort],"read") && !count);
  monitor_close();
  page = TOP_IO;
  assert(monitor_key(KEY_RIGHT,true,false,680,450));
  assert(!strcmp(top_io_metrics[top_io_sort],"write"));
  monitor_close();
  page = TOP_IO;
  assert(monitor_key(KEY_RIGHT,true,false,680,450));
  assert(!strcmp(top_io_metrics[top_io_sort],"total"));
  monitor_close();
  page = TOP_IO;
  struct ControlRect mode = top_io_mode(665);
  monitor_tap(mode.x+5,mode.y+5,680,450);
  assert(!strcmp(top_io_metrics[top_io_sort],"calls"));
  monitor_close();
  page = TOP_IO;
  deliver("BEGIN\ttop-io");
  deliver("M\ttop_io_coverage\t-\t4\t-\t-\t1\t7\t2\t1");
  deliver("M\ttop_io_process\tReader\t2048\tcalls/s\t-\t41\t200\t0\t2048");
  deliver("END");
  assert(!*error && top_io_count() == 1);
  top_io_rate(rate,sizeof rate,rows[1].value);
  assert(!strcmp(rate,"2048/s"));
  assert(monitor_key(KEY_RIGHT,true,false,680,450));
  assert(!strcmp(top_io_metrics[top_io_sort],"read_calls"));
  monitor_close();
  page = TOP_IO;
  assert(monitor_key(KEY_TAB,true,false,680,450));
  assert(!strcmp(top_io_metrics[top_io_sort],"logical_read") && !count);
  monitor_close();
  page = TOP_IO;
  deliver("BEGIN\ttop-io");
  deliver("M\ttop_io_coverage\t-\t4\t-\t-\t1\t7\t2\t1");
  deliver("M\ttop_io_process\tReader\t2048\tB/s\t-\t41\t200\t0\t2048");
  deliver("END");
  assert(!*error && top_io_count()==1);
  top_io_rate(rate,sizeof rate,rows[1].value);
  assert(strstr(rate,"/s") && strcmp(rate,"2048/s"));
  struct ControlRect write_button = top_io_heading(top_io_list(665,450),1);
  monitor_tap(write_button.x+5,write_button.y+5,680,450);
  assert(!strcmp(top_io_metrics[top_io_sort],"logical_write"));
  monitor_close();
  page = TOP_IO;
  assert(monitor_key(KEY_RIGHT,true,false,680,450));
  assert(!strcmp(top_io_metrics[top_io_sort],"logical_total"));
  monitor_close();
  page = TOP_IO;
  assert(monitor_key(KEY_RIGHT,true,false,680,450));
  assert(!strcmp(top_io_metrics[top_io_sort],"logical_read"));
  monitor_close();
  page = TOP_IO;
  assert(monitor_key(KEY_TAB,true,false,680,450));
  assert(!strcmp(top_io_metrics[top_io_sort],"read"));
  monitor_close();
  top_io_sort = 2;
  page = PROCESSES;
  process_target = target;
  deliver("BEGIN");
  deliver("P\t41\t201\t1\tS\t1\t0\t-1\t0\t0\t0\tReused");
  deliver("END");
  assert(!detail_pid && !process_target.pid && process_target_notice == T_proc_signal_changed);
  process_target = (struct ProcessTarget){.pid=41,.start=201};
  deliver("BEGIN");
  deliver("P\t41\t201\t1\tS\t1\t0\t-1\t0\t0\t0\tReused");
  deliver("END");
  assert(detail_pid == 41 && detail_start == 201 && !process_target.pid && !*error);
  monitor_close();
}

static void verify_interrupts(void) {
  enum { W = 680, H = 450 };
  page = sampled_page = INTERRUPTS;
  deliver("BEGIN\tirq-load");
  deliver("M\tirq_summary\t2\t2.004\t3\t0");
  deliver("M\titem\tIRQ 42\t0.0\t42");
  deliver("M\tirq_events\t\t400\t");
  deliver("M\tirq_cpu_delta\tCPU 6\t0\t");
  deliver("M\titem\tERR\t\tERR");
  deliver("M\tirq_events\t\t5\t");
  deliver("M\tirq_rate\t\t\t");
  deliver("END");
  struct IoPageLayout layout = io_layout(H);
  assert(!querying && !*error && layout.count == 2);
  assert(!strcmp(layout.irq_summary->value,"2.004"));
  assert(!strcmp(io_value(&rows[1]),"0.0") && !strcmp(io_value(&rows[6]),"Unknown"));

  deliver("BEGIN\tirq-load");
  deliver("M\tirq_summary\t1\t2.001\t3\t0");
  deliver("M\titem\tIRQ 54\t1.0\t54");
  deliver("END");
  assert(!querying && *error && io_layout(H).count == 2 && !strcmp(rows[1].unit,"42"));

  irq_sample = false;
  layout = io_layout(H);
  io_pick(&layout,0);
  layout = io_layout(H);
  assert(layout.group && !strcmp(layout.group->unit,"42") && layout.count == 2);
  assert(!strcmp(layout.records[layout.begin+1].label,"CPU 6"));
  assert(monitor_key(KEY_ESCAPE,true,false,W,H) && !*io_detail);
  irq_sample = true;
  monitor_close();
  puts("中斷活動的零速率、未知值、不完整快照及來源明細通過。");
}

static void verify_inference_gpu_target(void) {
  page = PROCESSES;
  process_target = (struct ProcessTarget){.pid=41,.start=200,.view=PROCESS_DETAIL_GPU};
  deliver("BEGIN");
  deliver("P\tresources\t1");
  deliver("P\t41\t200\t1\tS\t1\t0\t-1\t0\t0\t0\tInference");
  deliver("END");
  assert(detail_pid == 41 && detail_start == 200);
  assert(resources.page == RESOURCE_NONE && process_target_notice == T_proc_gpu_unavailable);

  process_view_clear_detail();
  process_target = (struct ProcessTarget){.pid=41,.start=200,.view=PROCESS_DETAIL_GPU};
  deliver("BEGIN");
  deliver("P\tgpu\t1");
  deliver("P\t41\t201\t1\tS\t1\t0\t-1\t0\t0\t0\tReused");
  deliver("END");
  assert(!detail_pid && resources.page == RESOURCE_NONE && process_target_notice == T_proc_signal_changed);
  deliver("BEGIN");
  deliver("P\t41\t200\t1\tS\t1\t0\t-1\t0\t0\t0\tInference");
  deliver("END");
  assert(!detail_pid && process_target_notice == T_proc_signal_changed);

  process_target_notice = 0;
  process_target = (struct ProcessTarget){.pid=41,.start=200,.view=PROCESS_DETAIL_GPU};
  deliver("BEGIN");
  deliver("P\t41\t200\t1\tS\t1\t0\t-1\t0\t0\t0\tInference");
  deliver("END");
  assert(detail_pid == 41 && detail_start == 200 && resources.page == RESOURCE_GPU);
  assert(!process_target.pid && !process_target_notice);
  monitor_close();
}

static void verify_connections(void) {
  monitor_close();
  page = CONNECTIONS;
  deliver("M\tconnection\tstale\t—\ttcp\tLISTEN\t15\t1000\t0\t0\t42\tOld");
  assert(!connection_count());
  deliver("BEGIN\tconnections");
  deliver("M\tconnection\t127.0.0.1:443\t127.0.0.1:8192\ttcp\tESTABLISHED\t27\t1000\t1\t2\t42\tLocal\t4294967300");
  deliver("M\tconnection\t[::1]:5000\t—\tudp6\tUNCONN\t28\t1000\t0\t0\t\t");
  deliver("M\tconnection\t127.0.0.1:2080\t—\ttcp\tLISTEN\t29\t1000\t0\t0\t41\tLegacy");
  assert(querying && !count && connection_count() == 3);
  deliver("LIMIT");
  deliver("END");
  assert(!querying && health_query.done && health_query.limited && count == 3);
  assert(monitor_key(KEY_ENTER,true,false,590,358) && showing_detail);
  assert(!strcmp(detail.state,"ESTABLISHED") && !strcmp(detail.limits[5],"Local"));
  assert(connection_owner_pid(&detail) == 42 && detail.owner_start_ticks == UINT64_C(4294967300));
  assert(!strcmp(monitor_copy_text(),"127.0.0.1:443\n127.0.0.1:8192"));
  struct ControlRect copy = connection_copy(575);
  tap_connections(copy.x+4,copy.y+5,575,358);
  char copied_endpoints[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(copied_endpoints));
  assert(!strcmp(copied_endpoints,"127.0.0.1:443\n127.0.0.1:8192"));
  assert(monitor_key(KEY_ESCAPE,true,false,590,358) && !showing_detail && page == CONNECTIONS);
  assert(monitor_key(KEY_DOWN,true,false,590,358) && health_query.cursor == 1);
  assert(monitor_key(KEY_ENTER,true,false,590,358) && showing_detail);
  assert(!strcmp(detail.label,"[::1]:5000") && !*detail.limits[4]);
  assert(monitor_key(KEY_ENTER,true,false,590,358) && page == CONNECTIONS);
  show_connection(2);
  assert(*detail.limits[4] && !connection_owner_pid(&detail));
  assert(monitor_key(KEY_ENTER,true,false,590,358) && page == CONNECTIONS);
  monitor_close();
  page = DEVICE;
}

static void verify_neighbors(void) {
  page = NEIGHBORS;
  health_query.cursor = 0;
  deliver("BEGIN\tneighbors");
  deliver("M\tconnection\told\t—\ttcp\tLISTEN");
  assert(!connection_count());
  deliver("M\tneighbor\tfe80::4\t—\tIPv6\tINCOMPLETE\twlan0");
  assert(querying && !count && connection_count() == 1);
  assert(monitor_key(KEY_ENTER,true,false,590,358) && showing_detail);
  assert(!strcmp(monitor_copy_text(),"fe80::4\twlan0\t—\tINCOMPLETE"));
  deliver("M\tneighbor\t192.0.2.5\t02:00:00:00:00:05\tIPv4\tSTALE\teth0");
  deliver("END");
  assert(!querying && health_query.done && count == 2);
  assert(monitor_key(KEY_ESCAPE,true,false,590,358) && !showing_detail && page == NEIGHBORS);
  assert(monitor_key(KEY_DOWN,true,false,590,358) && health_query.cursor == 1);
  assert(monitor_key(KEY_ENTER,true,false,590,358) && showing_detail);
  assert(!strcmp(detail.label,"192.0.2.5") && !strcmp(detail.limits[0],"eth0"));
  assert(monitor_key(KEY_ENTER,true,false,590,358) && page == NEIGHBORS);
  monitor_close();
  page = DEVICE;
}

static void verify_live_connections(void) {
  struct sockaddr_in address = {.sin_family=AF_INET,.sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
  const int listener = socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0);
  assert(listener >= 0 && !bind(listener,(struct sockaddr *)&address,sizeof address) && !listen(listener,1));
  socklen_t length = sizeof address;
  assert(!getsockname(listener,(struct sockaddr *)&address,&length));
  char endpoint[32];
  snprintf(endpoint,sizeof endpoint,"127.0.0.1:%u",(unsigned)ntohs(address.sin_port));
  page = NETWORK;
  struct ControlRect entrance = connections_button(575);
  monitor_tap(entrance.x+10,entrance.y+5,590,358);
  assert(page == CONNECTIONS && querying);
  for (int i = 0; i < 300 && !health_query.done; ++i) {
    struct pollfd event = {monitor_fd(),POLLIN,0};
    poll(&event,1,20);
    monitor_poll();
  }
  assert(health_query.done && !*error);
  int index = 0;
  while (index < count && strcmp(rows[index].label,endpoint)) ++index;
  assert(index < count && !strcmp(rows[index].state,"LISTEN"));
  char owner[32];
  snprintf(owner,sizeof owner,"%u",(unsigned)getpid());
  assert(!strcmp(rows[index].limits[4],owner));
  show_connection(index);
  assert(connection_owner_pid(&detail) == (unsigned)getpid());
  uint64_t owner_start = detail.owner_start_ticks;
  assert(monitor_key(KEY_ESCAPE,true,false,590,358) && !showing_detail);
  show_connection(index);
  struct ControlRect process = connection_process_button(575);
  monitor_tap(process.x+5,process.y+5,590,358);
  assert(page == PROCESSES && querying);
  for (int i = 0; i < 300 && !resources.ended; ++i) {
    struct pollfd events[] = {{monitor_fd(),POLLIN,0},{process_view_resources_fd(),POLLIN,0}};
    poll(events,2,20);
    monitor_poll();
    process_view_poll_resources();
  }
  assert(detail_pid == (unsigned)getpid() && detail_start == owner_start);
  assert(resources.page == RESOURCE_SOCKETS && resources.ended);
  size_t socket_index = 0;
  while (socket_index < resources.count && !strstr(resources.rows[socket_index].address,endpoint)) ++socket_index;
  assert(socket_index < resources.count);
  monitor_close();
  close(listener);
}

static void verify_live_neighbors(void) {
  page = NETWORK;
  struct ControlRect entrance = neighbors_button(575);
  monitor_tap(entrance.x+10,entrance.y+5,590,358);
  assert(page == NEIGHBORS && querying);
  for (int i = 0; i < 300 && !health_query.done; ++i) {
    struct pollfd event = {monitor_fd(),POLLIN,0};
    poll(&event,1,20);
    monitor_poll();
  }
  assert(health_query.done && !*error && count == 2);
  assert(monitor_key(KEY_LEFT,true,false,590,358) && connection_filter == 2);
  for (int i = 0; i < 300 && !health_query.done; ++i) {
    monitor_poll_health_reap();
    struct pollfd event = {monitor_fd(),POLLIN,0};
    poll(&event,1,20);
    monitor_poll();
  }
  assert(health_query.done && !*error && count == 1);
  show_connection(0);
  assert(showing_detail && !strcmp(detail.label,"2001:db8::5") && !strcmp(detail.limits[0],"lo"));
  assert(monitor_key(KEY_ESCAPE,true,false,590,358) && !showing_detail);
  assert(monitor_key(KEY_ESCAPE,true,false,590,358) && page == NETWORK);
  monitor_close();
  page = DEVICE;
}

static void wait_for_monitor_reply(void) {
  for (int i = 0; i < 300 && (querying || monitor_fd() >= 0); ++i) {
    struct pollfd event = {monitor_fd(),POLLIN,0};
    poll(&event,1,20);
    monitor_poll_health_reap();
    monitor_poll();
  }
  assert(!querying && health_query.done);
}

static void wait_for_account_query(void) {
  wait_for_monitor_reply();
  assert(!*error);
}

static void verify_live_accounts(void) {
  monitor_open_local_accounts();
  assert(page == LOCAL_ACCOUNTS && querying && !account_groups);
  wait_for_account_query();
  int index = 0;
  while (index < count && strcmp(rows[index].label,"agenticos")) ++index;
  assert(index < count && !strcmp(rows[index].value,"1000"));
  health_query.cursor = index;
  assert(!strcmp(monitor_copy_text(),"agenticos"));
  assert(monitor_key(KEY_ENTER,true,false,590,358) && !strcmp(account_name,"agenticos"));
  wait_for_account_query();
  assert(count == 6 && !strcmp(rows[0].label,"uid") && !strcmp(rows[0].value,"1000"));
  assert(!strcmp(rows[3].label,"shell") && !strcmp(rows[3].value,"/bin/sh"));
  assert(!strcmp(rows[4].label,"primary_group") && !strcmp(rows[4].value,"agenticos (1000)"));
  assert(!strcmp(rows[5].label,"supplementary_group") && !strcmp(rows[5].value,"lab (2200)"));
  assert(monitor_key(KEY_ESCAPE,true,false,590,358) && !*account_name);
  wait_for_account_query();
  assert(health_query.cursor == index);
  struct ControlRect tab = account_kind(575,true);
  monitor_tap(tab.x+8,tab.y+8,590,358);
  assert(account_groups && querying);
  wait_for_account_query();
  index = 0;
  while (index < count && strcmp(rows[index].label,"lab")) ++index;
  assert(index < count && !strcmp(rows[index].value,"2200"));
  open_account(index);
  wait_for_account_query();
  assert(count==4 && !strcmp(rows[1].label,"primary_member") && !strcmp(rows[1].value,"developer"));
  assert(!strcmp(rows[2].label,"supplementary_member") && !strcmp(rows[2].value,"agenticos"));
  assert(!strcmp(rows[3].label,"supplementary_member") && !strcmp(rows[3].value,"stale"));
  assert(monitor_key(KEY_F5,true,false,590,358));
  wait_for_account_query();
  assert(!strcmp(account_name,"lab"));
  monitor_close();
  assert(!rows && !batch);
  puts("本機使用者與群組的背景查詢、主要及附加成員、鍵盤、重新整理和返回通過。");
}

static void verify_live_schedules(void) {
  enum { W = 900, H = 600 };
  struct ListView navigation = source_list(H);
  top_source = SCHEDULED_TASKS - navigation.rows + 1;
  struct ControlRect entry = list_view_row(navigation,SCHEDULED_TASKS-top_source);
  monitor_tap(entry.x+12,entry.y+10,W,H);
  assert(page == SCHEDULED_TASKS && querying);
  wait_for_account_query();
  assert(health_query.limited);
  struct IoPageLayout layout = io_layout(H);
  int number = 0;
  for (int i = 0; i < layout.end; ++i) {
    if (strcmp(layout.records[i].key,"item")) continue;
    if (!strcmp(layout.records[i].label,"agenticos-packages")) break;
    ++number;
  }
  assert(number < layout.count);
  health_query.cursor = number;
  assert(monitor_key(KEY_ENTER,true,false,W,H));
  layout = io_layout(H);
  assert(layout.group && !strcmp(layout.group->label,"agenticos-packages"));
  bool schedule = false, source = false, target = false, estimate = false;
  for (int i = layout.begin; i < layout.end; ++i) {
    const struct Row *r = &layout.records[i];
    estimate |= !strcmp(r->key,"job_estimate") && strstr(r->value,"T02:00") && !strcmp(io_label(r->key),tr(T_scheduled_estimate));
    schedule |= !strcmp(r->key,"job_schedule") && !strcmp(r->value,"0 2 * * *");
    source |= !strcmp(r->key,"job_source") && !strcmp(r->value,"/etc/crontab:1");
    target |= !strcmp(r->key,"job_target") && !strcmp(r->value,"/etc/periodic/daily/agenticos-packages");
  }
  assert(schedule && source && target && estimate);
  assert(monitor_key(KEY_ESCAPE,true,false,W,H) && !*io_detail);
  struct ControlRect box = schedule_search_box(W-15);
  struct ControlRect search = schedule_search_submit(W-15);
  assert(monitor_tap(box.x+10,box.y+10,W,H));
  assert(monitor_search_editor());
  strcpy(monitor_search_editor(),"NO-MATCH-AOS-FIXTURE");
  monitor_tap(search.x+10,search.y+10,W,H);
  assert(querying && !monitor_search_editor() && !io_layout(H).count);
  monitor_find();
  strcpy(monitor_search_editor(),"/etc/periodic/daily/agenticos-packages");
  monitor_accept_search();
  wait_for_account_query();
  layout = io_layout(H);
  assert(layout.count == 1 && !strcmp(layout.records[0].label,"agenticos-packages"));
  assert(monitor_key(KEY_ENTER,true,false,W,H) && *io_detail);
  monitor_find();
  assert(!*io_detail && !strcmp(monitor_search_editor(),"/etc/periodic/daily/agenticos-packages"));
  strcpy(monitor_search_editor(),"cancel this edit");
  assert(monitor_key(KEY_ESCAPE,true,false,W,H));
  assert(!monitor_search_editor() && !strcmp(schedule_search.draft,schedule_search.applied));
  assert(monitor_key(KEY_F5,true,false,W,H) && querying);
  wait_for_account_query();
  assert(io_layout(H).count == 1);
  monitor_find();
  strcpy(monitor_search_editor(),"NO-MATCH-AOS-FIXTURE");
  monitor_accept_search();
  wait_for_account_query();
  assert(!io_layout(H).count && health_query.limited);
  monitor_find();
  memset(monitor_search_editor(),'a',257);
  monitor_search_editor()[257] = 0;
  monitor_accept_search();
  wait_for_monitor_reply();
  assert(!strcmp(error,"invalid_filter"));
  struct ControlRect clear = schedule_search_clear(box);
  monitor_tap(clear.x+10,clear.y+10,W,H);
  wait_for_account_query();
  assert(!*schedule_search.applied && !*schedule_search.draft && io_layout(H).count > 1);
  monitor_close();
  assert(!rows && !batch && stream < 0);
  puts("排程工作側欄、鍵盤詳情、搜尋取代、重新整理、無結果、輸入驗證與清除均通過。");
}

static void verify_live_disk_capacity(void) {
  page = DISKS;
  start(false);
  assert(querying);
  for (int i = 0; i < 300 && querying; ++i) {
    struct pollfd event = {monitor_fd(),POLLIN,0};
    poll(&event,1,20);
    monitor_poll();
  }
  assert(!querying && !*error);
  struct IoPageLayout list = io_layout(360);
  int index = 0;
  for (int i = 0; i < list.end; ++i) {
    if (strcmp(list.records[i].key,"item")) continue;
    if (!strcmp(list.records[i].label,"/")) break;
    ++index;
  }
  assert(index < list.count);
  io_pick(&list,index);
  struct IoPageLayout root = io_layout(360);
  assert(root.group && root.capacity && root.mount_mode && !strcmp(root.group->label,"/"));
  struct statvfs stats;
  assert(!statvfs("/",&stats));
  char total[32];
  uint64_t inodes = (uint64_t)stats.f_files;
  if (inodes && inodes != UINT64_MAX) snprintf(total,sizeof total,"%" PRIu64,inodes);
  else snprintf(total,sizeof total,"—");
  assert(!strcmp(root.capacity->limits[2],total));
  const char *mode = stats.f_flag & ST_RDONLY ? "ro" : "rw";
  assert(!strcmp(root.mount_mode->value,mode));
  assert(root.count == 11+root.disk_fields+(root.stacked ? DISK_PROPERTIES : 0)+
         (root.disk_fields && root.read_request && root.write_request ? 2 : 0));
  monitor_close();
  puts("磁碟詳情已由實際掛載點載入 inode 與空間讀值。");
}

static void verify_services(void) {
  page = SERVICES;
  deliver("M\tservice\tlate\tdefault\tlate\trunning\tOpenRC\tstarted");
  assert(service_count() == 0);
  deliver("BEGIN");
  deliver("M\tservice\tsshd\tdefault\tid-ssh\trunning\tOpenRC\tstarted");
  assert(querying && service_count() == 1);
  deliver("M\tservice\tcron\t\tid-cron\tstopped\tOpenRC\tstopped");
  deliver("END");
  assert(!querying && service_count() == 2);
  monitor_find();
  assert(monitor_search_editor() == service_filter);
  strcpy(service_filter,"SSH");
  assert(service_count() == 1);
  tap_services(CONTENT_X+20,110,900,600);
  assert(!monitor_search_editor() && selected_service());
  assert(!strcmp(monitor_copy_text(),"sshd"));
  assert(!strcmp(selected_service()->value,"default"));
  log_view.body = calloc(CLIPBOARD_CAPACITY,1);
  assert(log_view.body);
  log_view.open = true;
  querying = true;
  deliver("L\tERR\t內容只是日誌");
  deliver("N");
  deliver("L\t後半段");
  assert(!monitor_copy_text());
  deliver("N");
  deliver("END\t1");
  assert(log_view.done && log_view.limited && !querying);
  assert(!strcmp(monitor_copy_text(),"ERR\t內容只是日誌\n後半段\n"));
  deliver("L\t忽略完成後的資料");
  assert(!strstr(monitor_copy_text(),"忽略"));
  struct ControlRect follow = log_live_button(900);
  tap_services(follow.x+4,follow.y+4,900,600);
  assert(service_log_open() && log_view.live && querying && monitor_copy_text());
  deliver("READY");
  assert(log_view.live && !querying);
  deliver("A\tsshd 的新事件");
  assert(strstr(monitor_copy_text(),"sshd 的新事件\n"));
  assert(monitor_key(KEY_F6,true,false,900,600));
  assert(!log_view.live && log_view.done && monitor_fd() < 0 && monitor_copy_text());
  assert(monitor_key(KEY_F6,true,false,900,600));
  assert(log_view.live && querying);
  deliver("ERR\tpermission");
  assert(!log_view.live && log_view.done && strstr(monitor_copy_text(),"sshd 的新事件"));
  stop_reader();
  close_log_view();
  assert(!log_view.body && !log_view.open && selected_service());
  deliver("BEGIN");
  deliver("M\tservice\tsshd\tdefault\tid-ssh\tfailed\tOpenRC\tcrashed");
  assert(service_state(selected_service()->state) == T_services_running);
  deliver("END");
  assert(service_state(selected_service()->state) == T_services_failed);
  deliver("BEGIN");
  deliver("ERR\tservice_manager_unavailable");
  assert(!receiving && !querying && selected_service());
  struct ControlRect button = service_action_button(CONTENT_X,600,0);
  tap_services(button.x+8,button.y+8,900,600);
  assert(!approval); /* 舊版或僅供查詢的資料不會提供寫入操作。 */
  deliver("BEGIN");
  deliver("M\tservice\tsshd\tdefault\tid-ssh\tfailed\tOpenRC\tcrashed\tmanage");
  deliver("END");
  assert(monitor_key(KEY_TAB,true,true,900,600));
  assert(monitor_key(KEY_ENTER,true,false,900,600));
  assert(approval && approval_action == T_services_restart && !monitor_service_action_pending());
  tap_services(button.x+8,button.y+8,900,600);
  assert(service_control.choice == SERVICE_ACTIONS-1);
  snprintf(service_detail,sizeof service_detail,"%s","another-entry");
  approval();
  approval = NULL;
  assert(!monitor_service_action_pending() && service_control.notice == T_services_gone);
  snprintf(service_detail,sizeof service_detail,"%s","id-ssh");
  struct ControlRect startup = service_startup_button(CONTENT_X,900,600);
  tap_services(startup.x+8,startup.y+8,900,600);
  assert(!approval && service_startup_state(selected_service()) < 0);
  deliver("BEGIN");
  deliver("M\tservice\tsshd\tdefault, boot\tid-ssh\trunning\tOpenRC\tstarted\tmanage\ton");
  deliver("END");
  tap_services(startup.x+8,startup.y+8,900,600);
  assert(approval && approval_action == T_services_disable_startup && !service_control.startup_enable);
  assert(!monitor_service_action_pending());
  deliver("BEGIN");
  deliver("M\tservice\tsshd\tboot\tid-ssh\trunning\tOpenRC\tstarted\tmanage");
  deliver("END");
  approval();
  approval = NULL;
  assert(!monitor_service_action_pending() && service_control.notice == T_services_gone);
  deliver("BEGIN");
  deliver("M\tservice\tsshd\tboot\tid-ssh\trunning\tOpenRC\tstarted\tmanage\toff");
  deliver("END");
  service_control.focus = -1;
  assert(monitor_key(KEY_TAB,true,true,900,600) && service_control.focus == SERVICE_STARTUP);
  assert(monitor_key(KEY_SPACE,true,false,900,600));
  assert(approval && approval_action == T_services_enable_startup && service_control.startup_enable);
  assert(!monitor_service_action_pending());
  approval = NULL;
  assert(service_has_dependencies(selected_service()));
  assert(monitor_key(KEY_F6,true,false,900,600));
  assert(log_view.open && log_view.dependencies && !log_view.follow_latest);
  tap_services(follow.x+4,follow.y+4,900,600);
  assert(log_view.dependencies && !log_view.live);
  deliver("G\trequires");
  deliver("L\t  network");
  deliver("N");
  deliver("G\tafter");
  deliver("L\t  entropy");
  deliver("N");
  deliver("END\t1");
  assert(!querying && log_view.done && log_view.limited);
  const char expected[] = "Requires\n  network\n\nStarts after\n  entropy\n";
  assert(!strcmp(monitor_copy_text(),expected));
  assert(monitor_export_log(true));
  assert(log_picker && !strcmp(log_name,"service-dependencies.txt") && log_export.length == sizeof expected-1);
  char saved[sizeof expected] = {0};
  assert(read(log_export.input,saved,sizeof saved) == (ssize_t)sizeof expected-1);
  assert(!strcmp(saved,expected));
  stop_reader();
  close_log_view();
  assert(!log_picker && log_export.input < 0);
  tap_services(CONTENT_X+5,12,900,600);
  assert(!selected_service() && service_count() == 1);
  assert(monitor_key(KEY_ESCAPE,true,false,900,600) && !*service_filter && !offset);
  monitor_close();
}

static void verify_storage_health(void) {
  int previous_samples = samples;
  page = STORAGE;
  io_detail[0] = 0;
  io_top = offset = 0;
  health_query.cursor = 0;
  deliver("BEGIN");
  deliver("M\titem\tnvme0\tNVMe\tnvme0\tquiet");
  deliver("M\twear\t\t6%\t");
  assert(io_layout(600).count == 1 && querying);
  deliver("M\titem\tmmcblk0\teMMC\tmmcblk0\tworn");
  deliver("M\twear_a\t\texceeded\t");
  deliver("M\treserve_state\t\tok\t");
  assert(io_layout(600).count == 2);
  assert(monitor_key(KEY_DOWN,true,false,900,600));
  assert(monitor_key(KEY_ENTER,true,false,900,600));
  struct IoPageLayout selected = io_layout(600);
  assert(selected.group && !strcmp(io_detail,"mmcblk0") && selected.count == 2);
  assert(storage_label(selected.group->state) == T_storage_worn && !selected.actions);
  deliver("LIMIT");
  deliver("END");
  assert(health_query.done && health_query.limited && !querying && samples == previous_samples);
  assert(monitor_key(KEY_ESCAPE,true,false,900,600) && !*io_detail);

  deliver("BEGIN");
  deliver("M\titem\tnvme3\tNVMe\tnvme3\tpermission");
  deliver("M\thealth_query\t\tpermission\t");
  assert(io_layout(600).count == 1 && querying);
  assert(monitor_key(KEY_ENTER,true,false,900,600));
  selected = io_layout(600);
  assert(selected.group && !strcmp(selected.group->state,"permission"));
  assert(storage_label(selected.group->state) == T_storage_permission);
  deliver("END");
  assert(monitor_key(KEY_ESCAPE,true,false,900,600) && !*io_detail);
  deliver("BEGIN");
  deliver("M\titem\tsda\tATA\tsda\twarning");
  deliver("M\tpending_sectors\t\t2\t");
  deliver("M\titem\tsdb\tSMART\tsdb\tstandby");
  deliver("M\thealth_query\t\tstandby\t");
  assert(io_layout(600).count == 2 && querying);
  assert(monitor_key(KEY_DOWN,true,false,900,600));
  assert(monitor_key(KEY_ENTER,true,false,900,600));
  selected = io_layout(600);
  assert(selected.group && !strcmp(selected.group->unit,"sdb") &&
         storage_label(selected.group->state) == T_storage_standby);
  assert(!strcmp(io_label("pending_sectors"),tr(T_storage_pending_sectors)));
  assert(storage_label("partial") == T_storage_partial);
  assert(storage_label("smart_unsupported") == T_storage_smart_unsupported);
  deliver("END");
  int fds[2];
  assert(!pipe(fds) && !close(fds[1]));
  stream = fds[0];
  health_query.reader = true;
  monitor_poll();
  assert(stream < 0 && !*error && health_query.done && !health_query.reader);
  monitor_close();
}

static void verify_live_block_devices(void) {
  strcpy(selected,"local");
  page = DISKS;
  assert(monitor_key(KEY_F8,true,false,900,600) && page == BLOCK_DEVICES && querying);
  for (int i = 0; i < 300 && querying; ++i) {
    struct pollfd event = {monitor_fd(),POLLIN,0};
    poll(&event,1,20);
    monitor_poll();
  }
  assert(!querying && health_query.done && !*error);
  struct IoPageLayout layout = io_layout(600);
  int device = 0;
  bool found = false;
  for (int i = 0; i < layout.end; ++i) {
    const struct Row *row = &layout.records[i];
    if (strcmp(row->key,"item")) continue;
    if (!strcmp(row->label,"vda2")) {
      assert(!strcmp(row->state,"partition") && !strcmp(row->limits[0],"vda"));
      found = true;
      break;
    }
    ++device;
  }
  assert(found);
  io_pick(&layout,device);
  layout = io_layout(600);
  assert(layout.group && !layout.actions && !strcmp(layout.group->label,"vda2"));
  found = false;
  for (int i = layout.begin; i < layout.end; ++i)
    if (!strcmp(layout.records[i].key,"block_mount_count") && !strcmp(layout.records[i].value,"0"))
      found = true;
  assert(found);
  struct ControlRect map = block_layout_button(885);
  monitor_tap(map.x+8,map.y+8,900,600);
  assert(page==BLOCK_LAYOUT && !strcmp(block_layout.device,"vda2"));
  for (int i=0; i<300 && querying; ++i) {
    struct pollfd event = {monitor_fd(),POLLIN,0};
    poll(&event,1,20);
    monitor_poll();
  }
  assert(!querying && !*error && block_layout_count()==2 && block_layout_capacity()==67108864);
  assert(health_query.cursor==1 && !strcmp(rows[0].label,"vda"));
  assert(strstr(monitor_copy_text(),"vda2") && strstr(monitor_copy_text(),"10485760 B") &&
         strstr(monitor_copy_text(),"16777216 B"));
  struct ControlRect track = block_layout_track(885);
  struct ControlRect first = block_layout_span(track,67108864,1048576,8388608);
  monitor_tap(first.x+first.w/2,first.y+4,900,600);
  assert(health_query.cursor==0 && strstr(monitor_copy_text(),"vda1"));
  assert(monitor_key(KEY_END,true,false,900,600) && health_query.cursor==1);
  assert(monitor_key(KEY_ESCAPE,true,false,900,600) && page==BLOCK_DEVICES && *io_detail);
  assert(monitor_key(KEY_ESCAPE,true,false,900,600) && !*io_detail);
  assert(monitor_key(KEY_ESCAPE,true,false,900,600) && page == DISKS);
  monitor_close();
  puts("磁碟裝置入口、未掛載分割區詳情、配置圖比例、滑鼠與鍵盤選取、精確位元組及返回通過。");
}

static void verify_block_layout_stream(void) {
  page = BLOCK_LAYOUT;
  count = 0;
  deliver("BEGIN\tblock-layout");
  deliver("M\tlayout\tnvme0n1\t4096\t259:0\t0");
  deliver("M\tpartition_range\tnvme0n1p1\t3072\t2048\t259:1");
  deliver("END");
  assert(!querying && *error && !block_layout_copy());
  deliver("BEGIN\tblock-layout");
  deliver("M\tlayout\tnvme0n1\t9007199254740992\t259:0\t0");
  deliver("M\tpartition_range\tnvme0n1p1\t4503599627370496\t2251799813685248\t259:1");
  deliver("END");
  assert(!querying && !*error && block_layout_count()==1);
  struct ControlRect range = block_layout_span((struct ControlRect){8,8,700,26},block_layout_capacity(),
                                               UINT64_C(4503599627370496),UINT64_C(2251799813685248));
  assert(range.x==358 && range.w==175);
  monitor_close();
}

static void verify_kernel_logs(void) {
  page = KERNEL_LOGS;
  start(false);
  assert(log_view.open && log_view.body && kernel_level == 1);
  monitor_find();
  assert(monitor_search_editor() == kernel_filter);
  strcpy(kernel_filter,"firmware");
  monitor_accept_search();
  assert(!monitor_search_editor() && !strcmp(applied_kernel_filter,"firmware"));
  struct ControlRect severity = kernel_level_button(560,2);
  tap_searchable_log(severity.x+4,severity.y+4,560);
  assert(kernel_level == 2);
  assert(monitor_focus_input(CONTENT_X+10,60,575));
  strcpy(kernel_filter,"draft");
  assert(monitor_key(KEY_ESCAPE,true,false,575,375));
  assert(!monitor_search_editor() && !strcmp(kernel_filter,"firmware"));
  deliver("L\t4.200001 error firmware missing");
  deliver("N");
  assert(!monitor_copy_text() && querying);
  deliver("END\t0");
  assert(!querying && !strcmp(monitor_copy_text(),"4.200001 error firmware missing\n"));
  monitor_key(KEY_F5,true,false,575,375);
  assert(!monitor_copy_text() && log_view.open);
  deliver("L\tUnexpected partial result");
  deliver("ERR\tpermission");
  assert(!monitor_copy_text() && log_view.permission && !strcmp(log_view.error,"Permission denied") && !querying);
  assert(monitor_key(KEY_ENTER,true,false,575,375));
  assert(approval && approval_action == T_kernel_log_admin && !kernel_admin);
  void (*approved)(void) = approval;
  approval = NULL;
  page = DEVICE;
  approved();
  assert(!kernel_admin);
  page = KERNEL_LOGS;
  assert(monitor_key(KEY_ENTER,true,false,575,375) && approval);
  approved = approval;
  approval = NULL;
  approved();
  assert(kernel_admin && !log_view.permission);
  monitor_session_locked();
  assert(!kernel_admin && !log_view.body && !log_view.open && !*kernel_filter && kernel_level == 1);
}

static void verify_system_logs(void) {
  page = SYSTEM_LOGS;
  start(false);
  assert(log_view.open && log_view.body && !kernel_admin);
  assert(monitor_focus_input(CONTENT_X+10,60,575));
  assert(monitor_search_editor() == system_filter);
  strcpy(system_filter,"Wi-Fi");
  tap_searchable_log(kernel_search_button(560).x+4,60,560);
  assert(!monitor_search_editor() && !strcmp(applied_system_filter,"Wi-Fi") && !*applied_kernel_filter);
  deliver("L\t12:00 host Network: Wi-Fi connected");
  deliver("N");
  deliver("L\t12:01 host wpa_supplicant: Wi-Fi authenticated");
  deliver("N");
  deliver("END\t1");
  assert(log_view.done && log_view.limited && !querying &&
         !strcmp(monitor_copy_text(),"12:00 host Network: Wi-Fi connected\n12:01 host wpa_supplicant: Wi-Fi authenticated\n"));
  struct ControlRect live = log_live_button(560);
  tap_searchable_log(live.x+4,live.y+4,560);
  assert(log_view.live && querying && monitor_copy_text());
  deliver("READY");
  assert(!querying && log_view.live);
  deliver("A\t12:02 host Network: Wi-Fi roaming");
  assert(strstr(monitor_copy_text(),"Wi-Fi roaming\n"));
  for (unsigned i = 0; i < CLIPBOARD_CAPACITY/60; ++i) {
    char record[145];
    snprintf(record,sizeof record,"A\t%04u 12:03 host Network: Wi-Fi sample overflow to verify line boundary and eviction of older records",i);
    deliver(record);
  }
  assert(log_view.used < CLIPBOARD_CAPACITY && log_view.limited && !strstr(monitor_copy_text(),"connected"));
  assert(log_view.body[4] == ' ' && log_view.body[log_view.used-1] == '\n');
  assert(monitor_key(KEY_F6,true,false,575,375));
  assert(!log_view.live && log_view.done && monitor_fd() < 0 && monitor_copy_text());
  monitor_key(KEY_F5,true,false,575,375);
  assert(log_view.open && !monitor_copy_text());
  deliver("ERR\tpermission");
  assert(log_view.done && !strcmp(log_view.error,"System log permission denied") && !log_view.permission && !kernel_admin);
  monitor_close();
  assert(!log_view.body && !*system_filter && !*applied_system_filter);

  const char *sample = getenv("AOS_SYSTEM_LOG_SMOKE_FILTER");
  if (sample) {
    assert(strlen(sample) < sizeof system_filter);
    assert(monitor_focus_input(CONTENT_X+10,60,575));
    strcpy(system_filter,sample);
    monitor_accept_search();
    assert(log_view.open && querying);
    for (unsigned i = 0; i < 300 && !log_view.done; ++i) {
      struct pollfd event = {monitor_fd(),POLLIN,0};
      poll(&event,1,20);
      monitor_poll();
    }
    const char *body = monitor_copy_text();
    assert(body && strstr(body,sample) && strstr(body,"wpa_supplicant:") && strstr(body,"dhcpcd:"));
    tap_searchable_log(live.x+4,live.y+4,560);
    for (unsigned i = 0; i < 300 && querying; ++i) {
      struct pollfd event = {monitor_fd(),POLLIN,0};
      poll(&event,1,20);
      monitor_poll();
    }
    assert(log_view.live && !querying);
    FILE *messages = fopen("/run/agenticos-messages","a");
    assert(messages && fprintf(messages,"12:05 host network: %s live GUI marker\n",sample) > 0 && !fclose(messages));
    for (unsigned i = 0; i < 300 && !strstr(log_view.body,"live GUI marker"); ++i) {
      struct pollfd event = {monitor_fd(),POLLIN,0};
      poll(&event,1,20);
      monitor_poll();
    }
    assert(strstr(monitor_copy_text(),"live GUI marker"));
    monitor_visible = false;
    monitor_poll();
    assert(log_view.live && page_paused && monitor_fd() < 0);
    monitor_open();
    assert(page_paused && monitor_fd() < 0);
    monitor_visible = true;
    monitor_poll();
    assert(!page_paused && log_view.live && monitor_fd() >= 0 && strstr(monitor_copy_text(),"live GUI marker"));
    monitor_session_locked();
    assert(!log_view.open && !log_view.body && monitor_fd() < 0);
  }
}

static void verify_live_service_log(const char *id) {
  page = SERVICES;
  start(false);
  snprintf(service_detail,sizeof service_detail,"%s",id);
  request_log();
  for (unsigned i = 0; i < 300 && !log_view.done; ++i) {
    struct pollfd event = {monitor_fd(),POLLIN,0};
    poll(&event,1,20);
    monitor_poll();
  }
  const char *snapshot = monitor_copy_text();
  assert(snapshot && strstr(snapshot,"保留的服務快照") && !strstr(snapshot,"無關服務快照"));
  assert(monitor_key(KEY_F6,true,false,575,375));
  for (unsigned i = 0; i < 300 && querying; ++i) {
    struct pollfd event = {monitor_fd(),POLLIN,0};
    poll(&event,1,20);
    monitor_poll();
  }
  assert(log_view.live && !querying);
  FILE *messages = fopen("/run/agenticos-messages","a");
  assert(messages && fprintf(messages,
    "Dec  9 12:06:00 localhost sshd-helper[5]: 無關服務的即時事件\n"
    "Dec  9 12:06:01 localhost sshd[7]: 此服務的即時事件\n") > 0 && !fclose(messages));
  for (unsigned i = 0; i < 300 && !strstr(log_view.body,"此服務的即時事件"); ++i) {
    struct pollfd event = {monitor_fd(),POLLIN,0};
    poll(&event,1,20);
    monitor_poll();
  }
  const char *body = monitor_copy_text();
  assert(body && strstr(body,"保留的服務快照") && strstr(body,"此服務的即時事件") &&
         !strstr(body,"無關服務的即時事件"));
  monitor_visible = false;
  monitor_poll();
  assert(page_paused && log_view.live && monitor_fd() < 0);
  monitor_visible = true;
  monitor_poll();
  assert(!page_paused && log_view.live && monitor_fd() >= 0);
  monitor_session_locked();
  assert(!log_view.open && !log_view.body && monitor_fd() < 0);
  puts("服務日誌的實際快照、即時追蹤、服務篩選與視窗生命週期已驗證。");
}

static void verify_log_export(void) {
  const enum LocalPage pages[] = {KERNEL_LOGS,SERVICES,SYSTEM_LOGS};
  const char *const names[] = {"kernel.log","service.log","system.log"};
  const char snapshot[] = "12:00 網路已連線\n";
  const char *directory = getenv("AOS_LOG_EXPORT_SMOKE_DIR");
  for (unsigned i = 0; i < sizeof pages/sizeof *pages; ++i) {
    page = pages[i];
    log_view.body = calloc(CLIPBOARD_CAPACITY,1);
    assert(log_view.body);
    log_view.open = true;
    assert(!monitor_export_log(true) && !log_picker);
    if (page == SYSTEM_LOGS) {
      log_view.live = true;
      deliver("A\t12:00 網路已連線");
    } else {
      deliver("L\t12:00 網路已連線");
      assert(!monitor_export_log(true) && !log_picker);
      deliver("N");
      deliver("END\t0");
    }
    struct ControlRect save = log_export_button(560);
    if (page == SERVICES) tap_services(save.x+4,save.y+4,560,375);
    else tap_searchable_log(save.x+4,save.y+4,560);
    assert(log_picker && !strcmp(log_name,names[i]));
    assert(!monitor_export_log(true));
    if (log_view.live) deliver("A\t12:01 稍後收到的日誌");
    assert(log_export.length == sizeof snapshot-1);
    char copy[sizeof snapshot] = "";
    assert(pread(log_export.input,copy,sizeof copy,0) == sizeof snapshot-1);
    assert(!strcmp(copy,snapshot));
    if (directory && page == SYSTEM_LOGS) {
      char path[PATH_MAX];
      int length = snprintf(path,sizeof path,"%s/%s",directory,log_name);
      assert(length > 0 && (size_t)length < sizeof path);
      for (unsigned attempt = 0; attempt < 2; ++attempt) {
        FilePickerChoice choose = log_picker;
        window_close(WIN_FILE_PICKER);
        choose(path,NULL);
        assert(log_export.input < 0 && log_export.notice == T_text_saving);
        for (unsigned poll_count = 0; log_export.child > 0 && poll_count < 100; ++poll_count) {
          struct pollfd waiter = {monitor_log_export_fd(),POLLIN,0};
          assert(poll(&waiter,1,50) >= 0);
          monitor_poll_log_export();
          // EOF 可能略早於子程序退出。
          if (waiter.revents & POLLHUP) usleep(1000);
        }
        assert(monitor_log_export_fd() < 0);
        assert(log_export.notice == (attempt ? T_files_exists : T_text_saved));
        int fd = open(path,O_RDONLY);
        assert(fd >= 0);
        assert(read(fd,copy,sizeof copy) == sizeof snapshot-1 && !close(fd));
        assert(!strcmp(copy,snapshot));
        if (!attempt) assert(monitor_export_log(true) && log_picker);
      }
      assert(!unlink(path));
    } else if (page == KERNEL_LOGS) {
      monitor_session_locked();
      assert(!log_picker && log_export.input < 0);
    } else {
      window_close(WIN_FILE_PICKER);
      monitor_poll_log_export();
      assert(log_export.input < 0);
    }
    monitor_close();
  }
}

static void verify_battery_health(void) {
  page = BATTERY;
  io_detail[0] = 0;
  io_top = offset = 0;
  health_query.cursor = 0;
  deliver("BEGIN");
  deliver("M\titem\tBAT0\t42%\t170\tok");
  deliver("M\tbattery_level\t\t42%\t");
  deliver("M\tbattery_maximum\t\t90.0%\t");
  deliver("M\tbattery_time_to_empty\t\t1:30:00\t");
  assert(io_layout(600).count == 1 && querying);
  deliver("M\titem\tBAT1\t\t171\twarning");
  deliver("M\tbattery_maximum\t\t\t");
  deliver("M\tbattery_condition\t\tCold\t");
  deliver("M\tbattery_time_to_full\t\t0:15:00\t");
  assert(monitor_key(KEY_DOWN,true,false,900,600));
  assert(monitor_key(KEY_ENTER,true,false,900,600));
  struct IoPageLayout layout = io_layout(600);
  assert(layout.group && !strcmp(io_detail,"171") && layout.count == 3 && !layout.actions);
  assert(!strcmp(io_value(&layout.records[layout.begin]),"Unknown"));
  assert(!strcmp(io_value(&layout.records[layout.begin+1]),"Too cold"));
  assert(!strcmp(io_label(layout.records[layout.begin+2].key),"Estimated time to full"));
  assert(!strcmp(io_value(&layout.records[layout.begin+2]),"0:15:00"));
  assert(monitor_battery_status_label("Discharging") == T_discharging);
  deliver("END");
  assert(!querying && health_query.done);
  assert(monitor_key(KEY_ESCAPE,true,false,900,600));
  assert(monitor_key(KEY_UP,true,false,900,600));
  assert(monitor_key(KEY_ENTER,true,false,900,600));
  layout = io_layout(600);
  assert(layout.group && !strcmp(io_detail,"170") && layout.count == 3);
  assert(!strcmp(io_value(&layout.records[layout.begin]),"42%"));
  assert(!strcmp(io_value(&layout.records[layout.begin+1]),"90.0%"));
  assert(!strcmp(io_label(layout.records[layout.begin+2].key),"Estimated runtime left"));
  assert(!strcmp(io_value(&layout.records[layout.begin+2]),"1:30:00"));
  monitor_close();
}

static void verify_thermal_page(void) {
  page = THERMALS;
  io_detail[0] = 0;
  io_top = offset = health_query.cursor = 0;
  deliver("BEGIN");
  deliver("M\titem\tcpu\t42 °C\tthermal_zone4\t\tzone");
  deliver("M\tthermal_trip\t#5 · passive\t75 °C\t");
  assert(querying && io_layout(600).count == 1);
  deliver("M\titem\tSystem fan\t0 RPM\thwmon2/fan2\twarning\tfan");
  deliver("M\tthermal_kind\t\tfan\t");
  deliver("M\tthermal_rpm\t\t0 RPM\t");
  deliver("M\tthermal_target_rpm\t\t1400 RPM\t");
  deliver("M\tthermal_alarm\t\t1\t");
  deliver("M\tthermal_fault\t\t\t");
  assert(monitor_key(KEY_DOWN,true,false,900,600));
  assert(monitor_key(KEY_ENTER,true,false,900,600));
  struct IoPageLayout v = io_layout(600);
  assert(v.group && !strcmp(io_detail,"hwmon2/fan2") && querying && v.count == 5);
  assert(thermal_kind(v.group->limits[0]) == T_thermal_fan);
  assert(!strcmp(io_value(&v.records[v.begin]),"Fan"));
  assert(!strcmp(io_value(&v.records[v.begin+1]),"0 RPM"));
  assert(!strcmp(io_value(&v.records[v.begin+2]),"1400 RPM"));
  assert(!strcmp(io_value(&v.records[v.begin+3]),"Yes"));
  assert(!strcmp(io_value(&v.records[v.begin+4]),"Unknown"));
  deliver("END");
  assert(health_query.done && !querying);
  deliver("BEGIN");
  deliver("M\titem\tcpu\t44 °C\tthermal_zone4\t\tzone");
  assert(io_layout(600).group && !strcmp(io_layout(600).group->value,"0 RPM"));
  deliver("END");
  assert(!io_layout(600).group && monitor_key(KEY_ESCAPE,true,false,900,600));
  assert(!*io_detail && io_layout(600).count == 1);
  monitor_close();
}

static void verify_gpu_devices(void) {
  page = GPU_DEVICES;
  deliver("BEGIN");
  deliver("M\titem\tAMD\t0%\t0000:01:00.0\tactive");
  deliver("M\tgpu_utilization\t\t0%\t");
  deliver("M\tgpu_vram\t\t1.00 GiB / 8.00 GiB\t");
  deliver("M\tgpu_vram_free\t\t≈ 7.00 GiB\t");
  assert(!strcmp(io_label("gpu_vram_free"),"Free VRAM"));
  assert(querying && io_layout(600).count == 1);
  deliver("M\titem\tNVIDIA\t\t0000:02:00.0\tsuspended");
  deliver("M\tgpu_runtime\t\tsuspended\t");
  assert(querying && io_layout(600).count == 2);
  deliver("END");
  assert(health_query.done && !querying);
  assert(monitor_key(KEY_DOWN,true,false,900,600));
  assert(monitor_key(KEY_ENTER,true,false,900,600));
  struct IoPageLayout layout = io_layout(600);
  assert(layout.group && !strcmp(io_detail,"0000:02:00.0") && layout.count == 1);
  assert(!strcmp(io_value(&layout.records[layout.begin]),"Suspended"));
  deliver("BEGIN");
  deliver("M\titem\tAMD\t66%\t0000:01:00.0\tactive");
  assert(io_layout(600).group);
  deliver("END");
  assert(!io_layout(600).group);
  assert(monitor_key(KEY_ESCAPE,true,false,900,600));
  assert(!*io_detail && io_layout(600).count == 1);
  monitor_close();
  page = DEVICE;
}

static void verify_device_summary(void) {
  for (int w=470;w<=1280;++w) {
    int right=w-15, next=CONTENT_X;
    for (int i=0;i<3;++i) {
      struct ControlRect card=device_card(right,i);
      assert(card.x==next && card.w>=80 && card.y+card.h<=202);
      assert(control_contains(card,card.x+1,card.y+50));
      assert(!control_contains(card,card.x+card.w+3,card.y+50));
      next=card.x+card.w+8;
    }
    assert(next-8==right);
  }
  uint64_t used,total_bytes;
  assert(device_memory("0","2048",&used,&total_bytes) && !used && total_bytes==2147483648ULL);
  assert(device_memory("0.5","1",&used,&total_bytes) && used==524288 && total_bytes==1048576);
  assert(!device_memory("invalid","1",&used,&total_bytes));
  assert(!device_memory("1","12 MiB",&used,&total_bytes));
  assert(!device_memory("2","1",&used,&total_bytes));
  assert(!device_memory("0","0",&used,&total_bytes));
  assert(!device_memory(NULL,"1",&used,&total_bytes));
  assert(!device_memory("1","1e999",&used,&total_bytes));
  assert(chart_percent("")<0 && chart_percent("nan")<0 && chart_percent("100.01")<0);
  assert(chart_percent("0")==0 && chart_percent("100")==100);
  page=DEVICE;
  samples=0;
  deliver("BEGIN");
  deliver("M\tcpu\tCPU\t32\t%");
  assert(device_value(0)==32 && device_value(1)<0);
  deliver("M\tmemory_used\tRAM\t200\tMiB");
  deliver("END");
  deliver("BEGIN");
  deliver("M\tcpu\tCPU\t12\t%");
  assert(device_value(0)==32 && !strcmp(device_reading("memory_used"),"200"));
  deliver("ERR\tinterrupted");
  deliver("M\tcpu\tCPU\t50\t%");
  deliver("END");
  assert(!receiving && *error && samples==1 && device_value(0)==32 && view_count()==2);
  deliver("BEGIN");
  deliver("M\tcpu\tCPU\toffline\t%");
  deliver("END");
  assert(!*error && device_value(0)<0 && samples==2 && view_count()==1);
  monitor_close();
  samples=0;
}

static void verify_graphics_overview(void) {
  page = DEVICE;
  snprintf(selected,sizeof selected,"local");
  deliver("BEGIN");
  deliver("M\tcpu\tCPU\t18\t%");
  deliver("M\tmemory\tRAM\t33\t%");
  assert(graphics_overview_index() == 1 && reading_count() == 3);
  deliver("END");
  test_graphics_name = "Radeon 8060S";
  test_graphics_kind = GFX_DEVICE_INTEGRATED;
  assert(!strcmp(graphics_overview_value(),"Radeon 8060S"));
  deliver("BEGIN");
  deliver("M\tgpu\tamdgpu\t24.5\t%");
  assert(!strcmp(graphics_overview_value(),"Radeon 8060S"));
  deliver("END");
  assert(!strcmp(graphics_overview_value(),"amdgpu") && device_value(1)==24.5f);
  deliver("BEGIN");
  deliver("M\tgpu\tNVIDIA GeForce RTX 4060 Ti\t95\t%");
  deliver("M\tgpu_1_4\tamdgpu\t1\t%");
  deliver("END");
  assert(!strcmp(graphics_overview_value(),"NVIDIA GeForce RTX 4060 Ti"));
  assert(!strcmp(gpu_traces[0].name,"amdgpu") && gpu_traces[0].history[HISTORY-1]==1);
  assert(gpu_traces[1].history[HISTORY-1]==95 && gpu_traces[1].history[HISTORY-2]<0);
  deliver("BEGIN");
  deliver("M\tgpu\tamdgpu\t82\t%");
  deliver("M\tgpu_1_4\tNVIDIA GeForce RTX 4060 Ti\t0\t%");
  deliver("END");
  assert(device_value(1)==82 && gpu_traces[0].history[HISTORY-1]==82);
  assert(gpu_traces[1].history[HISTORY-2]==95 && gpu_traces[1].history[HISTORY-1]==0);
  deliver("BEGIN");
  deliver("M\tcpu\tCPU\t18\t%");
  deliver("M\tmemory\tRAM\t33\t%");
  deliver("END");
  assert(gpu_traces[0].history[HISTORY-1]<0 && gpu_traces[1].history[HISTORY-1]<0);
  test_graphics_name = "llvmpipe";
  test_graphics_kind = GFX_DEVICE_CPU;
  assert(!strcmp(graphics_overview_value(),"Unreported"));
  test_graphics_name = NULL;
  snprintf(selected,sizeof selected,"bmc");
  assert(graphics_overview_index() == -1 && reading_count() == 2);
  snprintf(selected,sizeof selected,"local");
  monitor_close();
  samples = 0;
}

static void verify_cpu_cores(void) {
  page = CPU_CORES;
  deliver("BEGIN");
  deliver("CPU\t32.5");
  deliver("M\titem\tCPU 0\t0.0%\t0\tonline\t98.0%\t2.0%\t0.0%\tpolicy0");
  assert(querying && io_layout(600).count == 1);
  deliver("M\titem\tCPU 7\t\t7\toffline\t\t\t\tpolicy0");
  deliver("M\tcpu_policy\tpolicy0\tdriver\tschedutil\t\t1250.0 MHz\t\t800.0 MHz\t1600.0 MHz\t600.0 MHz\t1800.0 MHz");
  deliver("END");
  assert(health_query.done && !querying && io_layout(600).count == 2);
  assert(health_query.cpu_busy == 32.5f);
  assert(monitor_key(KEY_DOWN,true,false,900,600));
  assert(monitor_key(KEY_ENTER,true,false,900,600));
  struct IoPageLayout layout = io_layout(600);
  assert(layout.group && layout.policy && !strcmp(io_detail,"7") && layout.count == CPU_DETAIL_FIELDS);
  struct CpuField fields[CPU_DETAIL_FIELDS];
  assert(cpu_fields(layout.group,layout.policy,fields) == CPU_DETAIL_FIELDS);
  assert(!strcmp(fields[0].value,"Offline") && !*fields[1].value);
  assert(fields[7].title == T_cpu_governor && !strcmp(fields[7].value,"schedutil"));
  assert(fields[8].title == T_cpu_scaling_clock && !strcmp(fields[8].value,"1250.0 MHz"));
  assert(fields[9].title == T_cpu_hardware_clock && !*fields[9].value);
  deliver("BEGIN");
  deliver("M\titem\tCPU 0\t55.0%\t0\tonline\t45.0%\t0.0%\t0.0%\t");
  assert(io_layout(600).group && io_layout(600).policy);
  assert(health_query.cpu_busy == 32.5f);
  deliver("END");
  assert(health_query.cpu_busy < 0);
  assert(!io_layout(600).group);
  assert(monitor_key(KEY_ESCAPE,true,false,900,600));
  assert(!*io_detail && io_layout(600).count == 1);
  assert(monitor_key(KEY_ENTER,true,false,900,600));
  layout = io_layout(600);
  assert(layout.group && !layout.policy && layout.count == 6);
  assert(cpu_fields(layout.group,NULL,fields) == 6 && !strcmp(fields[1].value,"55.0%"));
  int channel[2];
  assert(!socketpair(AF_UNIX,SOCK_STREAM,0,channel));
  stream = channel[0];
  health_query.reader = true;
  close(channel[1]);
  monitor_poll();
  assert(stream < 0 && !strcmp(error,"Unavailable") && io_layout(600).group);
  assert(monitor_key(KEY_ESCAPE,true,false,900,600));
  monitor_close();
  page = DEVICE;
  error[0] = 0;
}

static void verify_memory_metrics(void) {
  page = MEMORY;
  samples = count = 0;
  deliver("BEGIN\tmemory");
  deliver("R\t0\tmemory\t\t18.00\t%");
  deliver("R\t1\tmemory_some\t\t2.05\t%");
  deliver("R\t2\tmemory_full\t\t—\t");
  deliver("R\t3\tmemory_total\t\t4294967296\tB");
  assert(querying && view_count() == 1 && !strcmp(view_rows()[0].key,"memory_total"));
  deliver("R\t4\tmemory_available\t\t3221225472\tB");
  deliver("END");
  assert(!querying && samples == 1 && view_count() == 2);
  assert(charts[0][HISTORY-1] == 18 && charts[1][HISTORY-1] > 2 && charts[2][HISTORY-1] < 0);
  assert(pressure_scale() == 5);
  char size[40];
  monitor_format_bytes(size,sizeof size,strtoull(view_rows()[0].value,NULL,10));
  assert(!strcmp(size,"4.00 GiB"));

  deliver("BEGIN\tmemory");
  deliver("R\t0\tmemory\t\t22.30\t%");
  deliver("END");
  assert(samples == 1 && view_count() == 2 && !receiving);
  deliver("BEGIN");
  deliver("R\t0\tcpu\t\t10.00\t%");
  deliver("END");
  assert(samples == 1 && !querying && view_count() == 2 && *error);
  assert(memory_detail_count() == 12);
  struct ListView list = memory_details_list(805,490);
  assert(list.rows > 0 && list.rows < 12);
  monitor_scroll(500,420,820,490,100);
  assert(offset == 12-list.rows);
  monitor_scroll(500,420,820,490,-100);
  assert(offset == 0);
  memory_amount("memory_dirty",size,sizeof size);
  assert(!strcmp(size,"—"));
  deliver("BEGIN\tmemory");
  deliver("R\t0\tmemory\t\t18.00\t%");
  deliver("R\t1\tmemory_some\t\t2.05\t%");
  deliver("R\t2\tmemory_full\t\t0.00\t%");
  deliver("R\t3\tmemory_total\t\t4294967296\tB");
  deliver("R\t4\tmemory_dirty\t\t1048576\tB");
  deliver("R\t5\tmemory_writeback\t\t0\tB");
  deliver("R\t6\tmemory_swap_cached\t\t1024\tB");
  deliver("R\t7\tmemory_inactive_file\t\t2097152\tB");
  deliver("R\t8\tmemory_anon_huge\t\t4194304\tB");
  deliver("R\t9\tmemory_shared_huge\t\t0\tB");
  deliver("R\t10\tmemory_hugetlb\t\t8388608\tB");
  deliver("END");
  memory_amount("memory_dirty",size,sizeof size);
  assert(!strcmp(size,"1.00 MiB"));
  assert(memory_reading("memory_writeback") && memory_reading("memory_swap_cached"));
  memory_amount(memory_right[2].key,size,sizeof size);
  assert(!strcmp(size,"2.00 MiB"));
  assert(memory_detail_count() == 14);
  monitor_scroll(500,420,820,490,100);
  assert(offset == 14-list.rows);
  memory_amount(memory_left[12].key,size,sizeof size);
  assert(!strcmp(size,"4.00 MiB"));
  memory_amount(memory_right[12].key,size,sizeof size);
  assert(strcmp(size,"—") && size[0]=='0');
  memory_amount(memory_left[13].key,size,sizeof size);
  assert(!strcmp(size,"—"));
  memory_amount(memory_right[13].key,size,sizeof size);
  assert(!strcmp(size,"8.00 MiB"));
  strcpy(rows[0].key,"memory_wired");
  assert(memory_detail_count() == 5);
  assert(!strcmp(memory_host_left[0].key,"memory_active"));
  assert(!strcmp(memory_host_right[0].key,"memory_inactive"));
  monitor_close();
}

static void verify_swap_metrics(void) {
  enum { W = 820, H = 320 };
  const int right = W-15;
  page = MEMORY;
  struct ControlRect button = memory_swap_button(right);
  monitor_tap(button.x+5,button.y+5,W,H);
  assert(page == SWAP && !showing_detail);
  stop_reader();
  deliver("R\t0\tswap_capacity\t0\t0\t0");
  deliver("END");
  assert(!count);
  deliver("BEGIN\tswap");
  deliver("R\t0\tswap_capacity\t2\t32768\t65536");
  deliver("R\t1\tswap_paging\t\t8192\t0\t\t17\t20");
  deliver("R\t2\tswap_device\t/dev/zram0\t32768\t49152\tzram\t50\tlz4\t32768\t4096\t8192\t4.00");
  char long_path[144], record[192];
  memset(long_path,'a',118);
  long_path[0] = '/';
  strcpy(long_path+118,"測試 swap");
  snprintf(record,sizeof record,"R\t3\tswap_device\t%s\t0\t16384\tfile\t-2",long_path);
  receive_line(record);
  assert(querying && !swap_devices());
  deliver("END");
  assert(!querying && swap_devices() == 2);
  char amount[32];
  swap_amount(amount,rows[1].value,true);
  assert(!strcmp(amount,"8.00 KiB/s"));
  swap_amount(amount,rows[1].unit,true);
  assert(!strcmp(amount,"0 B/s"));
  swap_amount(amount,"",true);
  assert(!strcmp(amount,"—"));
  struct ListView list = swap_list(right,H);
  struct ControlRect item = list_view_row(list,0);
  monitor_tap(item.x+item.w-23,item.y+14,W,H);
  assert(showing_detail && swap_detail_rows() == 9 && !strcmp(detail.limits[4],"8192"));
  struct ScrollBar bar = swap_bar(right,H);
  assert(bar.last > 0);
  assert(monitor_key(KEY_END,true,false,W,H) && (size_t)io_top == bar.last);
  assert(monitor_key(KEY_ESCAPE,true,false,W,H) && page == SWAP && !showing_detail);
  open_swap_detail(1);
  assert(showing_detail && swap_detail_rows() == 4 && !strcmp(detail.limits[0],"-2"));
  assert(strlen(detail.label) == 118);
  struct ControlRect back = control_detail_back(CONTENT_X);
  monitor_tap(back.x+4,back.y+4,W,H);
  assert(!showing_detail);
  deliver("BEGIN\tswap");
  deliver("R\t0\tswap_capacity\t1\t1\t2");
  deliver("END");
  assert(!querying && swap_devices() == 2 && *error);
  deliver("BEGIN\tswap");
  deliver("R\t0\tswap_capacity\t0\t0\t0");
  deliver("R\t1\tswap_paging\t\t\t");
  deliver("END");
  assert(!*error && count == 2 && !swap_devices());
  assert(monitor_key(KEY_ESCAPE,true,false,W,H) && page == MEMORY);
  monitor_close();
  puts("交換空間的頁面切換、快照保留、zram 詳情、速率與空狀態通過。");
}

static int meter_start, meter_end, meter_bars, meter_filled;
void label(int x,int y,const char *text,uint32_t color,int scale,int right) {
  (void)y; (void)color; (void)scale;
  assert(!strcmp(text,"2 / 4 · Busy"));
  meter_start=x+text_width(text);
  meter_end=right;
  meter_bars=meter_filled=0;
}
void rect(int x,int y,int w,int h,uint32_t color) {
  (void)y;
  assert(x>meter_start && w>0 && x+w<=meter_end && h==7);
  meter_start=x+w;
  ++meter_bars;
  if (color==ACCENT) ++meter_filled;
}

static void verify_pressure_metrics(void) {
  page = PRESSURE;
  samples = count = 0;
  deliver("R\t0\tpressure_cpu\tCPU\t99\t%");
  assert(!pending);
  deliver("BEGIN\tpressure");
  deliver("R\t0\tpressure_cpu\tCPU\t3.20\t%");
  deliver("R\t1\tpressure_memory\tRAM\t—\t");
  deliver("R\t2\tpressure_io\tI/O\t0.00\t%");
  deliver("R\t3\tpressure_cpu_some\tCPU\t3.20 / 1.20 / 0.70\t");
  deliver("R\t4\tpressure_load\tLoad\t2.55 / 1.55 / 0.74\t");
  deliver("R\t5\tagent_dispatch\tAgent\t2 / 4\tcontention");
  assert(querying && view_count() == 3);
  deliver("END");
  assert(!querying && !*error && samples == 1);
  assert(!strcmp(reading_label(&view_rows()[2]),"Agent slots"));
  assert(!strcmp(dispatch_reason(view_rows()[2].unit),"Busy"));
  dispatch_reading(&view_rows()[2],16,0,300);
  assert(meter_bars==4 && meter_filled==2);
  dispatch_reading(&view_rows()[2],16,0,142);
  assert(!meter_bars);
  assert(!strcmp(dispatch_reason("thermal"),"Thermal limit"));
  assert(!strcmp(dispatch_reason("low_power"),"Low Power Mode"));
  assert(!strcmp(dispatch_reason("unknown"),"Unknown"));
  assert(!strcmp(dispatch_reason("cgroup_memory"),"Group RAM limit"));
  assert(!strcmp(dispatch_reason("cpu_affinity"),"CPU affinity"));
  assert(!strcmp(dispatch_reason("cgroup_cpu"),"Group CPU quota"));
  assert(!strcmp(dispatch_reason("process_as"),"Process address space limit"));
  assert(!strcmp(dispatch_reason("process_fds"),"Process descriptor limit"));
  assert(!strcmp(dispatch_reason("cgroup_pids"),"Group task limit"));
  assert(!strcmp(dispatch_reason("memory"),"RAM pressure"));
  assert(charts[0][HISTORY-1] > 3 && charts[1][HISTORY-1] < 0 && charts[2][HISTORY-1] == 0);
  assert(pressure_scale() == 5 && !strcmp(view_rows()[1].value,"2.55 / 1.55 / 0.74"));

  deliver("BEGIN\tpressure");
  deliver("R\t0\tpressure_cpu\tCPU\t22.10\t%");
  deliver("END");
  assert(!querying && !receiving && *error && samples == 1 && view_count() == 3);
  assert(!strcmp(view_rows()[2].value,"2 / 4"));
  monitor_close();
}

static void verify_live_pressure(void) {
  page = DEVICE;
  top_source = PRESSURE;
  struct ControlRect entrance = list_view_row(source_list(358),0);
  monitor_tap(entrance.x+4,entrance.y+4,590,358);
  assert(page == PRESSURE && querying);
  for (int i = 0; i < 300 && !samples; ++i) {
    struct pollfd event = {monitor_fd(),POLLIN,0};
    poll(&event,1,20);
    monitor_poll();
  }
  if (!samples || view_count()!=19 || *error) fprintf(stderr,"壓力快照 %d 筆，顯示 %d 列，錯誤 %s\n", samples, view_count(), error);
  assert(samples && view_count() == 19 && !*error);
  assert(!strcmp(view_rows()[0].key,"agent_dispatch"));
  assert(strcmp(dispatch_reason(view_rows()[0].unit),"Unknown"));
  assert(!strcmp(reading_label(&view_rows()[1]),"Dispatch RAM"));
  assert(!strcmp(view_rows()[1].unit,"MiB") && !strcmp(view_rows()[2].unit,"MiB"));
  assert(!strcmp(view_rows()[3].key,"agent_group_ram"));
  assert(!strcmp(view_rows()[4].key,"agent_cpu_quota"));
  assert(!strcmp(view_rows()[5].key,"agent_affinity"));
  assert(!strcmp(view_rows()[6].key,"agent_tasks"));
  assert(!strcmp(view_rows()[7].key,"agent_threads"));
  assert(!strcmp(view_rows()[7].value,"auto") || atoi(view_rows()[7].value)>0);
  assert(!strcmp(view_rows()[8].key,"agent_cache") && !strcmp(view_rows()[8].unit,"MiB"));
  assert(!strcmp(view_rows()[9].key,"agent_fds"));
  assert(!strcmp(view_rows()[10].key,"agent_as"));
  assert(!strcmp(reading_label(&view_rows()[10]),"Sampler address space left"));
  if (getenv("AOS_PRESSURE_LOW_POWER")) {
    int used=0,capacity=0;
    assert(sscanf(view_rows()[0].value,"%d / %d",&used,&capacity)==2);
    assert(used>0 && used<=(capacity+1)/2 && atoi(view_rows()[7].value)>0);
    if (used>1) assert(!strcmp(dispatch_reason(view_rows()[0].unit),"Low Power Mode"));
  }
  if (getenv("AOS_PRESSURE_LIMITS")) {
    assert(!strcmp(view_rows()[3].unit,"MiB"));
    assert(atoi(view_rows()[3].value)<=512);
    assert(atoi(view_rows()[1].value)<=atoi(view_rows()[3].value));
    assert(!strcmp(view_rows()[4].value,"2"));
    assert(atoi(view_rows()[6].value)>0 && atoi(view_rows()[6].value)<48);
    assert(atoi(view_rows()[7].value)>0 && atoi(view_rows()[7].value)<=2);
    assert(!strcmp(view_rows()[8].value,"128"));
  }
  const char *cap = getenv("AGENTICOS_MAX_PARALLEL_SAMPLES");
  if (cap && !strcmp(cap,"1")) assert(!strcmp(view_rows()[0].value,"1 / 1"));
  assert(!strcmp(view_rows()[16].key,"pressure_load") && strcmp(view_rows()[16].value,"— / — / —"));
  monitor_visible = false;
  monitor_poll();
  assert(page_paused && monitor_fd() < 0 && view_count() == 19);
  monitor_visible = true;
  monitor_poll();
  assert(!page_paused && monitor_fd() >= 0);
  monitor_close();
}

static void verify_boot_timing(void) {
  page = BOOT;
  deliver("BEGIN\tboot");
  deliver("R\t0\tboot_uptime\tUptime\t00:02:05\t");
  deliver("R\t1\tboot_first\tFirst frame\t12.134\ts");
  deliver("R\t2\tboot_renderer\tRenderer\tsoftware\t");
  deliver("END");
  assert(!querying && view_count() == 3 && reading_list(850,360).area.y == 55);
  assert(!strcmp(reading_label(&view_rows()[1]),"Boot to first desktop frame"));
  assert(!strcmp(view_rows()[2].value,"software"));
  deliver("BEGIN\tboot");
  deliver("B\t900\t1440\t320\t320");
  deliver("R\t0\tboot_uptime\tUptime\t00:02:08\t");
  deliver("R\t1\tboot_first\tFirst frame\t132.320\ts");
  assert(!boot_runs.latest.measured);
  deliver("END");
  assert(boot_runs.earliest.first==900 && boot_runs.earliest.vulkan==1440);
  assert(boot_runs.latest.first==320 && boot_runs.latest.accelerated);
  assert(!strcmp(reading_label(&view_rows()[1]),"Boot to current desktop frame"));
  assert(reading_list(850,360).area.y==181 && reading_list(CONTENT_X+150,360).area.y==55);
  deliver("BEGIN");
  deliver("R\t0\tcpu\tCPU\t25.0\t%");
  deliver("END");
  assert(!receiving && !querying && *error && view_count() == 2 && boot_runs.earliest.measured);
  deliver("BEGIN\tboot");
  deliver("B\t900\t800\t320\t320");
  deliver("R\t0\tboot_uptime\tUptime\t00:02:09\t");
  deliver("END");
  assert(!boot_runs.latest.measured && !*error && list_y(850)==55);
  deliver("BEGIN\tboot");
  deliver("B\t-\t-\t0\t-");
  deliver("R\t0\tboot_uptime\tUptime\t00:02:09\t");
  deliver("END");
  assert(boot_runs.latest.measured && !boot_runs.latest.accelerated && !boot_runs.earliest.measured);
  assert(list_y(850)==147);
  deliver("BEGIN\tboot");
  deliver("R\t0\tboot_uptime\tUptime\t00:02:10\t");
  deliver("END");
  assert(!*error && view_count() == 1 && !strcmp(view_rows()[0].value,"00:02:10"));
  assert(!boot_runs.latest.measured && list_y(850)==55);
  monitor_close();
  page = DEVICE;
}

static void verify_remote_snapshots(void) {
  enum { W = 590, H = 358 };
  monitor_close();
  nsrc = 0;
  monitor_visible = true;
  page = DEVICE;
  remote_page = REMOTE_EVENTS;
  strcpy(selected,"qa-bmc");
  for (int width = 350; width <= W; width += 40)
    for (enum RemotePage view = 0; view < REMOTE_PAGES; ++view) {
      struct ControlRect button = remote_view_button(view,width-15);
      assert(button.x >= CONTENT_X && button.x+button.w <= width-15);
      assert(button.y+button.h < reading_list(width-15,H).area.y);
    }

  int pair[2];
  assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
  stream = pair[0];
  assert(!fcntl(stream,F_SETFL,O_NONBLOCK));
  const char first[] = "S\tqa-bmc\nBEGIN\tbmc\nR\t0\tbmc_record\t2026-12-07 Warning\tTemperature";
  assert(write(pair[1],first,sizeof first-1) == (ssize_t)(sizeof first-1));
  monitor_poll();
  assert(querying && receiving && view_count() == 0 && nsrc == 1);
  const char tail[] = " exceeded limit\t\nR\t1\tbmc_record\t2026-12-07 OK\tSensor recovered\t\n";
  assert(write(pair[1],tail,sizeof tail-1) == (ssize_t)(sizeof tail-1));
  monitor_poll();
  assert(querying && receiving && view_count() == 2 && !remote_done);
  assert(!strcmp(view_rows()[0].value,"Temperature exceeded limit"));
  assert(write(pair[1],"END\n",4) == 4 && !close(pair[1]));
  monitor_poll();
  assert(!querying && !receiving && remote_done && stream < 0 && !*error && count == 2);
  monitor_open();
  assert(stream < 0);

  assert(monitor_key(KEY_HOME,true,false,W,H));
  assert(monitor_key(KEY_ENTER,true,false,W,H) && showing_detail);
  assert(!strcmp(monitor_copy_text(),"Temperature exceeded limit"));
  assert(monitor_key(KEY_ESCAPE,true,false,W,H) && !showing_detail);
  struct ListView list = reading_list(W-15,H);
  monitor_tap(list.area.x+6,list.area.y+list.row_height+4,W,H);
  assert(showing_detail && !strcmp(monitor_copy_text(),"Sensor recovered"));
  assert(monitor_key(KEY_ESCAPE,true,false,W,H) && !showing_detail);
  struct ControlRect power = remote_view_button(REMOTE_POWER,W-15);
  monitor_tap(power.x+4,power.y+4,W,H);
  assert(remote_page == REMOTE_POWER && !view_count());
  stop_reader();
  deliver("ERR\tbmc_disabled");
  assert(!strcmp(error,"Controller protocol is disabled") && !querying);
  assert(monitor_key(KEY_RIGHT,true,false,W,H) && remote_page == REMOTE_BOOT);
  monitor_close();
  assert(!remote_done && stream < 0);
  strcpy(selected,"local");
  remote_page = REMOTE_SENSORS;
}

int main(void) {
  if (getenv("AOS_SCHEDULED_TASKS_LIVE")) {
    verify_live_schedules();
    return 0;
  }
  if (getenv("AOS_BLOCK_DEVICES_LIVE")) {
    verify_live_block_devices();
    return 0;
  }
  verify_resource_stream();
  verify_location_stream();
  verify_gpu_devices();
  verify_graphics_overview();
  verify_device_summary();
  verify_cpu_cores();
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
  assert(!detail_pid && selected_list_process()->pid == 3);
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
  verify_process_overview();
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
  // 選單獨占操作。點擊背景只關閉選單，不能選取底下的程序。
  assert(monitor_key(KEY_TAB,true,false,895,620) && process_view_menu_open());
  monitor_scroll(250,150,895,620,3);
  assert(!first && !selected_list_process());
  assert(monitor_key(KEY_DOWN,true,false,895,620) && filter.menu_focus==PROCESS_RUNNING);
  assert(monitor_key(KEY_DELETE,true,false,895,620) && !detail_pid && !process_view_confirming());
  monitor_tap(250,LIST_Y+5,895,620);
  assert(!process_view_menu_open() && !selected_list_process() && filter.state==PROCESS_ALL);
  assert(monitor_key(KEY_TAB,true,false,895,620));
  assert(monitor_key(KEY_DOWN,true,false,895,620));
  assert(monitor_key(KEY_ENTER,true,false,895,620) && !visible_processes());
  assert(monitor_key(KEY_ESCAPE,true,false,895,620) && visible_processes()==5000);
  assert(monitor_key(KEY_END,true,false,895,620) && selected_list_process()->pid==1);
  assert(monitor_key(KEY_HOME,true,false,895,620) && selected_list_process()->pid==5000);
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
  assert(!strcmp(io_detail, "32") && io_layout(600).count == 11);
  assert(!io_layout(600).actions && !io_layout(600).capacity && !io_layout(600).mount_mode);
  deliver("BEGIN");
  deliver("M\titem\t/mnt\t8 GiB / 16 GiB\t44\tmount_path\t75.00%\t5.00 ms\t12.00 ms\t2.50\t1\t3.00");
  deliver("M\taccess\t\tro\t\tmount_policy\tro\trw\tshared+slave");
  deliver("M\tsize\t\t16 GiB\t\tcapacity\t9 GiB\t1 GiB\t42\t42\t0");
  deliver("M\tavail\t\t8 GiB\t");
  assert(io_layout(600).group);
  deliver("END");
  assert(!io_layout(600).group);
  tap_io(189, 21, 900, 600);
  assert(!*io_detail);
  tap_io(350, 105, 900, 600);
  assert(!strcmp(io_detail,"44") && io_layout(600).actions);
  struct IoPageLayout disk = io_layout(360);
  assert(disk.disk_fields == 6 && disk.count == 17 && disk.visible < disk.count);
  assert(disk.mount_mode && !strcmp(io_value(disk.mount_mode),"Read only"));
  assert(!strcmp(disk_access_mode(disk.mount_mode->limits[0]),"Read only"));
  assert(!strcmp(disk_access_mode(disk.mount_mode->limits[1]),"Read / write"));
  assert(!strcmp(disk_mount_propagation(disk.mount_mode->limits[2]),"Shared and receives upstream changes"));
  assert(disk.capacity && !strcmp(disk.capacity->value,"16 GiB") &&
         !strcmp(disk.capacity->limits[1],"1 GiB") && !strcmp(disk.capacity->limits[4],"0"));
  assert(!strcmp(disk.group->limits[0],"75.00%") && !strcmp(disk.group->limits[3],"2.50"));
  assert(!strcmp(disk.group->limits[5],"3.00"));
  assert(!disk.read_request && !disk.write_request);
  deliver("BEGIN");
  deliver("M\titem\t/mnt\t8 GiB / 16 GiB\t44\tmount_path\t75.00%\t5.00 ms\t12.00 ms\t2.50\t1\t3.00");
  deliver("M\tread\t\t5 KiB/s\t\trequest_size\t2.50 KiB");
  deliver("M\twrite\t\t10 KiB/s\t\trequest_size\t10.00 KiB");
  deliver("END");
  disk=io_layout(360);
  assert(disk.count==19 && !strcmp(disk.read_request,"2.50 KiB") && !strcmp(disk.write_request,"10.00 KiB"));
  struct DiskReading rates=disk_reading(disk.records,disk.begin,disk.end);
  assert(!strcmp(rates.read,"5 KiB/s") && !strcmp(rates.write,"10 KiB/s"));
  monitor_scroll(250,150,590,360,50);
  struct IoPageLayout narrow_disk=io_layout_for(575,360);
  assert(narrow_disk.stacked && narrow_disk.count==disk.count+DISK_PROPERTIES);
  assert(io_top==narrow_disk.count-narrow_disk.visible);
  assert(!io_layout(360).stacked && io_top==disk.count-disk.visible);
  struct ControlRect open = disk_files_action(900,false), analyze = disk_files_action(900,true);
  tap_io(open.x+10,open.y+10,900,600);
  assert(!strcmp(mount_request,"44") && !mount_analyze);
  tap_io(analyze.x+10,analyze.y+10,900,600);
  assert(!strcmp(mount_request,"44") && mount_analyze);
  monitor_close();
  assert(!current.rows && !incoming.rows);
  verify_io_overview_layout();
  verify_process_columns();
  verify_memory_changes();
  verify_process_search();
  verify_process_refresh();
  verify_services();
  verify_kernel_logs();
  verify_system_logs();
  const char *service_log_id = getenv("AOS_SERVICE_LOG_SMOKE_ID");
  if (service_log_id) verify_live_service_log(service_log_id);
  verify_log_export();
  verify_storage_health();
  verify_block_layout_stream();
  verify_battery_health();
  verify_thermal_page();
  verify_memory_metrics();
  verify_swap_metrics();
  verify_pressure_metrics();
  verify_boot_timing();
  verify_top_io_stream();
  verify_interrupts();
  verify_inference_gpu_target();
  verify_connections();
  verify_neighbors();
  verify_remote_snapshots();
  if (getenv("AOS_CONNECTIONS_LIVE")) verify_live_connections();
  if (getenv("AOS_NEIGHBORS_LIVE")) verify_live_neighbors();
  if (getenv("AOS_DISK_CAPACITY_LIVE")) verify_live_disk_capacity();
  if (getenv("AOS_PRESSURE_LIVE")) verify_live_pressure();
  if (getenv("AOS_ACCOUNTS_LIVE")) verify_live_accounts();
  puts("活動監視器已逐筆顯示數值、合併更新，並完成錯誤與快照相容性測試。");
}
