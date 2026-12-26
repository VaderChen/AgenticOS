#define _POSIX_C_SOURCE 200809L
#ifndef AGENTICOS_LINUX
#define AGENTICOS_LINUX
#endif
#include "../linux/monitor/hardware-view.c"
#undef NDEBUG
#include <assert.h>
#include <time.h>

static size_t devices = 731;
static int started, closed;
static bool bad;
static bool many_groups;
static bool graphics_groups;
static unsigned exported, folder_opens;
static bool bad_report;
static int gate[2];
static const int width = 720, height = 310;
static uint64_t tick;
static uint64_t test_clock(void) { return tick; }
const Hardware hal = {.millis=test_clock};
unsigned desktop_locale(void) { return 1; }

void files_open_directory(const char *path) {
  assert(!strcmp(path,"/home/test/Documents/AgenticOS Reports"));
  ++folder_opens;
}

pid_t monitor_start_cli(char *const args[], int *out) {
  assert(!strcmp(args[1], "hardware"));
  bool save = !strcmp(args[2],"--save-report");
  if (save) assert(!strcmp(args[3],"zh-TW") && !args[4]);
  else assert(!strcmp(args[2], "--ui-categories") && !args[3]);
  int pair[2];
  assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
  pid_t pid = fork();
  assert(pid >= 0);
  if (pid == 0) {
    close(pair[0]);
    FILE *stream = fdopen(pair[1], "w");
    if (!stream) _exit(2);
    if (save) {
      fputs(bad_report ? "/home/test/incomplete.md" : "/home/test/Documents/AgenticOS Reports/Hardware_test.md\n",stream);
      _exit(fclose(stream) ? 1 : 0);
    }
    fputs("bus\tid\tname\thardware_version\tfirmware_version\tdriver\tdriver_version\n", stream);
    if (graphics_groups) {
      fputs("pci\t0000:c5:00.0\tRadeon\t\t\tamdgpu\t\tgpu\n"
            "memory\tdimm0\tMemory\t\t\t\t\n"
            "cpu\tcpu0\tProcessor\t\t\t\t\n"
            "kgsl\tkgsl-3d0\tAdreno\t\t\tkgsl\t\tgpu\n"
            "pci\t0000:c5:00.1\tAudio\t\t\tsnd_hda_intel\t\n",stream);
    }
    for (size_t i = 0; i < devices; ++i) {
      char bus[40];
      if (many_groups) snprintf(bus, sizeof bus, "test-bus-%02zu", i);
      else snprintf(bus, sizeof bus, "%s", i < 512 ? "pci" : "usb");
      fprintf(stream, "%s\tdevice-%zu\t裝置 %zu\tv1\t\tgraphics\tv2\n", bus, i, i);
      if (!started && !i) { char ack; fflush(stream); if(read(gate[0],&ack,1)!=1) _exit(3); }
    }
    if (bad) fputs("bad row\n", stream);
    _exit(fclose(stream) ? 1 : 0);
  }
  close(pair[1]);
  *out = pair[0];
  if (save) ++exported;
  else ++started;
  return pid;
}
const char *tr(unsigned id) {
  if (id == T_hw_pci) return "PCI";
  if (id == T_hw_usb) return "USB";
  if (id == T_gpu_devices) return "顯示卡";
  if (id == T_hardware_search_empty) return "找不到符合的裝置";
  return "標籤";
}
static unsigned lower, upper, rows_drawn;
static bool check_rows;
static unsigned field_draws;
static bool empty_drawn;
void label(int x,int y,const char *s,uint32_t c,int scale,int right) {
  (void)x;(void)y;(void)c;(void)scale;(void)right; assert(s);
  if (!strcmp(s,"找不到符合的裝置")) empty_drawn = true;
}
void button(int x,int y,int w,const char *s,bool p) { (void)x;(void)y;(void)w;(void)p; assert(s); }
void row_label(int x,int y,int w,int h,const char *s,uint32_t color,int scale,bool centered) {
  (void)centered; assert(w>0 && h>0); label(x,y,s,color,scale,x+w);
  unsigned id;
  if (check_rows && sscanf(s,"裝置 %u",&id)==1) {
    assert(x > sidebar_width(width) && id >= lower && id < upper);
    ++rows_drawn;
  }
}
void rect(int x,int y,int w,int h,uint32_t c) { assert(w>0 && h>0); (void)x;(void)y;(void)c; }
void linux_icon(enum Icon icon,int x,int y,int size,uint32_t color,int value) {
  (void)icon;(void)x;(void)y;(void)size;(void)color;(void)value;
}
void control_hint(struct ControlRect target,unsigned title) {
  assert(target.w > 0 && target.h > 0);
  if (title == T_hardware_refresh) assert(target.x+target.w == width-12);
}
int text_width(const char *s) { return (int)strlen(s)*8; }
void rounded(int x,int y,int w,int h,int r,unsigned c) { (void)x;(void)y;(void)w;(void)h;(void)r;(void)c; }
void desktop_invalidate(void) {}
void desktop_discard_input(void) {}
void input_caret_reset(void) {}
enum WinId window_focus(void) { return WIN_HARDWARE; }
void input_draw_line(int x,int y,int right,const char *value,const char *placeholder,bool focused) {
  (void)y;(void)focused;
  assert(right>x && value && placeholder);
  ++field_draws;
}
static unsigned animations;
void linux_activity(int x,int y,unsigned tint) { (void)x; (void)y; assert(tint == ACCENT); ++animations; }
int wrap(int x,int y,int r,const char *s,int lo,int hi,uint32_t c) {
  (void)x;(void)r;(void)lo;(void)hi;(void)c; assert(s); return y+20;
}
void window_close(enum WinId id) { assert(id == WIN_HARDWARE); ++closed; hardware_close(); }

static void finish(void) {
  for (int n = 0; n < 2000 && child > 0; ++n) {
    hardware_poll();
    nanosleep(&(struct timespec){0, 1000000}, NULL);
  }
  assert(child == 0 && channel == -1);
}

static size_t category(const char *bus) {
  for (size_t i=0; i<shown.group_count; ++i)
    if (!strcmp(device_category(&shown.rows[shown.groups[i].first]),bus)) return i;
  assert(0 && "找不到測試所需的分類");
  return 0;
}
static void tap_category(size_t index) {
  assert(index>=nav_top && index-nav_top<nav_visible(height));
  hardware_tap(30,NAV_TOP+(int)(index-nav_top)*NAV_ROW+8,width,height);
}
static void check_list(unsigned start,unsigned end) {
  lower=start; upper=end; rows_drawn=0; check_rows=true;
  hardware_draw(width,height);
  check_rows=false;
  assert(rows_drawn>0);
}

static void check_hotplug_filter(void) {
  static const char attach[] = "add@/devices/pci0000:00/0000:00:01.0/usb1/1-1\0SUBSYSTEM=usb";
  static const char unbind[] = "unbind@/devices/platform/soc/soc:gpu\0SUBSYSTEM=platform";
  static const char virtual_device[] = "add@/devices/virtual/net/veth0\0SUBSYSTEM=net";
  static const char power[] = "add@/devices/virtual/power_supply/battery\0SUBSYSTEM=power_supply";
  static const char change[] = "change@/devices/platform/battery\0SUBSYSTEM=power_supply";
  assert(inventory_event(attach,sizeof attach) && inventory_event(unbind,sizeof unbind));
  assert(inventory_event(power,sizeof power) && !inventory_event(virtual_device,sizeof virtual_device));
  assert(!inventory_event(change,sizeof change) && !inventory_event(attach,5));
}

int main(void) {
  check_hotplug_filter();
  assert(!pipe(gate)); hardware_open(); hardware_open();
  for(int n=0;n<2000&&!shown.count;++n){hardware_poll(); nanosleep(&(struct timespec){0,1000000},NULL);}
  assert(shown.count==1 && child>0); hardware_draw(width,height); assert(animations == 1);
  assert(active_bus && !strcmp(bus_name(active_bus),"PCI"));
  struct ControlRect find = search_button(width-12);
  hardware_tap(find.x+10,find.y+10,width,height);
  assert(search.open && hardware_search_editor() && !active_bus);
  strcpy(hardware_search_editor()," Device-730 ");
  hardware_poll();
  assert(list_count()==0 && child>0 && started==1);
  assert(write(gate[1],"1",1)==1); close(gate[1]); close(gate[0]); finish();
  assert(started == 1 && !failed && shown.count == devices);
  assert(list_count()==1 && !strcmp(shown.rows[selected].field[IDENTIFIER],"device-730"));
  hardware_draw(width,height);
  assert(field_draws==1);
  hardware_accept_search();
  hardware_key(KEY_ENTER,true);
  assert(detail && !hardware_search_editor());
  hardware_key(KEY_ESCAPE,true);
  hardware_key(KEY_ESCAPE,true);
  assert(!search.open && !search.matches && list_count()==devices);
  tap_category(category("pci"));
  assert(shown.group_count==2 && nav_index()==category("pci") && list_count()==512);
  check_list(0,512);
  tap_category(category("usb"));
  assert(list_count()==devices-512 && selected==first_device());
  check_list(512,731);
  struct ControlRect export_button = report_button(width-12);
  hardware_tap(export_button.x+10,export_button.y+10,width,height);
  assert(exporting && exported == 1);
  hardware_key(KEY_F5,true);
  assert(started == 1);
  hardware_draw(width,height);
  assert(animations == 2);
  finish();
  assert(!exporting && !export_failed && shown.count == devices && list_count() == devices-512);
  assert(!strcmp(report_path,"/home/test/Documents/AgenticOS Reports/Hardware_test.md"));
  struct ControlRect folder = report_folder_button(width-12);
  assert(folder.y == search_button(width-12).y);
  hardware_tap(folder.x+8,folder.y+8,width,height);
  assert(folder_opens == 1);
  hardware_key(KEY_F7,true);
  assert(folder_opens == 2);
  bad_report = true;
  hardware_key(KEY_F6,true);
  finish();
  assert(exported == 2 && export_failed && !report_path[0] && shown.count == devices);
  bad_report = false;
  hardware_key(KEY_DOWN,true); hardware_key(KEY_ENTER,true);
  assert(detail && !strcmp(shown.rows[selected].field[IDENTIFIER],"device-513"));
  hardware_key(KEY_F5,true); finish();
  assert(detail && nav_index()==category("usb") && !strcmp(shown.rows[selected].field[IDENTIFIER],"device-513"));
  int previous = started;
  assert(hardware_event_fd(false,tick) == -1 && hardware_event_wait(tick,1000) == 1000);
  hardware_event_poll(tick += 1000,0);
  assert(started == previous);
  hardware_event_fd(true,tick);
  assert(hardware_event_wait(tick,1000) == HOTPLUG_DELAY_MS);
  hardware_event_poll(tick += HOTPLUG_DELAY_MS-1,0);
  assert(started == previous);
  hardware_event_poll(++tick,0);
  finish();
  assert(started == previous+1 && !rescan_at && detail && nav_index()==category("usb") &&
         !strcmp(shown.rows[selected].field[IDENTIFIER],"device-513"));
  hardware_tap(sidebar_width(width)+25,22,width,height);
  assert(!detail && list_position()==1);
  tap_category(shown.group_count);
  assert(!active_bus && list_count()==devices && selected==0);
  tap_category(category("usb"));
  hardware_tap(width-24,height-18,width,height);
  assert(device_top == 0);
  hardware_key(KEY_PAGEDOWN,true);
  assert(device_top == device_visible(height));
  hardware_scroll_tick(tick+=SCROLLBAR_IDLE_MS);
  assert(!scroll_bar_visible(&pane_input[HW_DEVICES]));
  struct ScrollBar bar = pane_bar(HW_DEVICES,width,height);
  hardware_scroll_hover(bar.track.x+5,bar.thumb.y+4,width,height);
  assert(scroll_bar_visible(&pane_input[HW_DEVICES]));
  hardware_tap(bar.track.x+5,bar.thumb.y+4,width,height);
  hardware_scroll_tick(tick+=SCROLLBAR_IDLE_MS+1);
  assert(pane_input[HW_DEVICES].dragging && scroll_bar_visible(&pane_input[HW_DEVICES]));
  assert(hardware_scroll_motion(bar.track.y+bar.track.h,false,true,width,height));
  assert(device_top == bar.last);
  hardware_tap(width-65,TOP+(int)(list_count()-1-device_top)*ROW+5,width,height);
  assert(detail && list_position() == list_count() - 1);
  assert(!strcmp(shown.rows[selected].field[IDENTIFIER],"device-730"));
  assert(!strcmp(shown.rows[selected].field[DRIVER],"graphics"));
  assert(!strcmp(field_value(&shown.rows[selected],FIRMWARE),tr(T_hardware_unreported)));
  hardware_draw(width,height); hardware_key(KEY_RIGHT,true); assert(detail_offset>0);
  hardware_key(KEY_LEFT,true); assert(detail_offset==0);
  hardware_key(KEY_ESCAPE,true); assert(!detail);
  hardware_key(KEY_ENTER,true); assert(detail);
  bad=true; hardware_key(KEY_F5,true); finish(); assert(failed && shown.count==devices);
  bad=false; devices=12; hardware_tap(width-40,25,width,height); finish();
  assert(!failed && !detail && nav_index()==category("pci") && list_count()==12 && selected==0);
  hardware_key(KEY_F5,true); hardware_close();
  assert(!shown.rows && !partial);
  hardware_open(); finish(); assert(shown.count==12);
  hardware_close(); hardware_open(); finish();
  assert(shown.count==12 && !detail);
  many_groups=true; devices=19; hardware_key(KEY_F5,true); finish();
  assert(shown.group_count==19 && active_bus==1 && list_count()==1);
  hardware_draw(width,height);
  hardware_scroll(40,NAV_TOP+8,width,height,5);
  assert(nav_top==5 && nav_index()==0);
  tap_category(nav_top+1);
  assert(!strcmp(bus_name(active_bus),shown.rows[selected].field[BUS]));
  hardware_key(KEY_TAB,true); assert(sidebar_focus);
  hardware_key(KEY_PAGEDOWN,true); assert(nav_index()>=nav_top);
  hardware_key(KEY_DOWN,true); hardware_key(KEY_UP,true);
  hardware_key(KEY_PAGEUP,true); hardware_key(KEY_ENTER,true);
  assert(!sidebar_focus && list_count()==1);
  hardware_key(KEY_ENTER,true); assert(detail);
  tap_category(nav_top); assert(!detail);
  devices=0; hardware_key(KEY_F5,true); finish(); hardware_draw(width,height);
  assert(!failed && shown.count==0);
  graphics_groups=true; hardware_key(KEY_F5,true); finish();
  assert(!failed && shown.count==5 && category("gpu")==category("cpu")+1);
  assert(category("memory")==category("gpu")+1);
  tap_category(category("gpu"));
  assert(!strcmp(bus_name(active_bus),"顯示卡") && list_count()==2);
  assert(!strcmp(shown.rows[selected].field[BUS],"pci") &&
         !strcmp(shown.rows[selected].field[DRIVER],"amdgpu"));
  hardware_key(KEY_DOWN,true); hardware_key(KEY_ENTER,true);
  assert(detail && !strcmp(shown.rows[selected].field[BUS],"kgsl"));
  hardware_key(KEY_F5,true); finish();
  assert(detail && list_count()==2 && !strcmp(shown.rows[selected].field[BUS],"kgsl"));
  hardware_key(KEY_ESCAPE,true); assert(!detail);
  hardware_find();
  strcpy(hardware_search_editor(),"SND_HDA");
  hardware_poll();
  assert(!active_bus && list_count()==1 && !strcmp(shown.rows[selected].field[NAME],"Audio"));
  tap_category(category("gpu"));
  assert(list_count()==0 && !detail);
  hardware_key(KEY_ENTER,true);
  hardware_key(KEY_PAGEDOWN,true);
  hardware_draw(width,height);
  assert(!detail && empty_drawn);
  struct ControlRect field = search_field(width);
  assert(hardware_focus_input(field.x+4,field.y+4,width));
  strcpy(hardware_search_editor(),"ADRENO");
  hardware_accept_search();
  assert(list_count()==1 && !strcmp(shown.rows[selected].field[BUS],"kgsl"));
  hardware_key(KEY_ENTER,true);
  hardware_key(KEY_F5,true); finish();
  assert(detail && list_count()==1 && !strcmp(shown.rows[selected].field[BUS],"kgsl"));
  hardware_key(KEY_ESCAPE,true); assert(!detail);
  hardware_tap(find.x+10,find.y+10,width,height);
  assert(!search.open && !hardware_search_editor() && list_count()==2);
  hardware_key(KEY_ESCAPE,true); assert(closed && !visible);
  puts("硬體資訊通過 731 筆裝置、分類、搜尋、詳細內容、捲軸、鍵盤、串流更新和拔除測試。");
}
