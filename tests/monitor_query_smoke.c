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
void window_close(enum WinId id) { assert(id == WIN_MONITOR); monitor_close(); }
static void (*approval)(void);
static unsigned approval_action;
const struct Window *window_get(enum WinId id) {
  static const struct Window w = {.open=true};
  assert(id == WIN_MONITOR);
  return &w;
}
bool window_content_visible(enum WinId id) { return window_get(id)->open; }
bool screen_guard_active(void) { return approval != NULL; }
bool linux_screen_awake(void) { return true; }
bool screen_guard_authorize(unsigned action,const char *target,void (*run)(void)) {
  assert(!approval && !strcmp(target,action == T_kernel_log_admin ? "Kernel logs" : "sshd"));
  approval_action = action;
  approval = run;
  return true;
}
const char *tr(unsigned id) {
  if (id == T_proc_tree) return "Process tree";
  if (id == T_unknown) return "Unknown";
  if (id == T_battery_cold) return "Too cold";
  if (id == T_thermal_fan) return "Fan";
  if (id == T_thermal_flag_on) return "Yes";
  if (id == T_gpu_suspended) return "Suspended";
  if (id == T_cpu_offline) return "Offline";
  if (id == T_monitor_unavailable) return "Unavailable";
  if (id == T_kernel_log_permission) return "Permission denied";
  if (id == T_kernel_logs) return "Kernel logs";
  if (id == T_boot_first) return "Boot to first desktop frame";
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
  struct ControlRect button = service_action_button(CONTENT_X,900,600,0);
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
  int fds[2];
  assert(!pipe(fds) && !close(fds[1]));
  stream = fds[0];
  health_query.reader = true;
  monitor_poll();
  assert(stream < 0 && !*error && health_query.done && !health_query.reader);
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
  tap_kernel_logs(severity.x+4,severity.y+4,560);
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

static void verify_battery_health(void) {
  page = BATTERY;
  io_detail[0] = 0;
  io_top = offset = 0;
  health_query.cursor = 0;
  deliver("BEGIN");
  deliver("M\titem\tBAT0\t42%\t170\tok");
  deliver("M\tbattery_level\t\t42%\t");
  deliver("M\tbattery_maximum\t\t90.0%\t");
  assert(io_layout(600).count == 1 && querying);
  deliver("M\titem\tBAT1\t\t171\twarning");
  deliver("M\tbattery_maximum\t\t\t");
  deliver("M\tbattery_condition\t\tCold\t");
  assert(monitor_key(KEY_DOWN,true,false,900,600));
  assert(monitor_key(KEY_ENTER,true,false,900,600));
  struct IoPageLayout layout = io_layout(600);
  assert(layout.group && !strcmp(io_detail,"171") && layout.count == 2 && !layout.actions);
  assert(!strcmp(io_value(&layout.records[layout.begin]),"Unknown"));
  assert(!strcmp(io_value(&layout.records[layout.begin+1]),"Too cold"));
  assert(monitor_battery_status_label("Discharging") == T_discharging);
  deliver("END");
  assert(!querying && health_query.done);
  assert(monitor_key(KEY_ESCAPE,true,false,900,600));
  assert(monitor_key(KEY_UP,true,false,900,600));
  assert(monitor_key(KEY_ENTER,true,false,900,600));
  layout = io_layout(600);
  assert(layout.group && !strcmp(io_detail,"170") && layout.count == 2);
  assert(!strcmp(io_value(&layout.records[layout.begin]),"42%"));
  assert(!strcmp(io_value(&layout.records[layout.begin+1]),"90.0%"));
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

static void verify_cpu_cores(void) {
  page = CPU_CORES;
  deliver("BEGIN");
  deliver("M\titem\tCPU 0\t0.0%\t0\tonline\t98.0%\t2.0%\t0.0%\tpolicy0");
  assert(querying && io_layout(600).count == 1);
  deliver("M\titem\tCPU 7\t\t7\toffline\t\t\t\tpolicy0");
  deliver("M\tcpu_policy\tpolicy0\tdriver\tschedutil\t\t1250.0 MHz\t\t800.0 MHz\t1600.0 MHz\t600.0 MHz\t1800.0 MHz");
  deliver("END");
  assert(health_query.done && !querying && io_layout(600).count == 2);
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
  deliver("END");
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
  assert(memory_pressure_scale() == 5);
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
  deliver("BEGIN");
  deliver("R\t0\tcpu\tCPU\t25.0\t%");
  deliver("END");
  assert(!receiving && !querying && *error && view_count() == 3);
  deliver("BEGIN\tboot");
  deliver("R\t0\tboot_uptime\tUptime\t00:02:10\t");
  deliver("END");
  assert(!*error && view_count() == 1 && !strcmp(view_rows()[0].value,"00:02:10"));
  monitor_close();
  page = DEVICE;
}

int main(void) {
  verify_resource_stream();
  verify_location_stream();
  verify_gpu_devices();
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
  verify_services();
  verify_kernel_logs();
  verify_storage_health();
  verify_battery_health();
  verify_thermal_page();
  verify_memory_metrics();
  verify_boot_timing();
  puts("活動監視器已逐筆顯示數值、合併更新，並完成錯誤與快照相容性測試。");
}
