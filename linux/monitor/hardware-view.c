#define _GNU_SOURCE
#include "../ui/collection.h"
#include "../files/files-view.h"
#include "hardware-view.h"
#include "../shell/hotplug.h"
#include "../ui/input-text.h"
#include "monitor-view.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../shell/windows.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { BUS, IDENTIFIER, NAME, REVISION, FIRMWARE, DRIVER, DRIVER_VERSION, FIELDS };
enum { TOP = 78, ROW = 46, FOOT = 46, READ_CHUNK = 8192, HOTPLUG_DELAY_MS = 220 };
struct Device { char *field[FIELDS]; bool seen, graphics_adapter; };
struct BusGroup {
  size_t first, count;
  unsigned rank;
};
struct Snapshot {
  size_t capacity, count;
  struct Device *rows;
  struct BusGroup *groups;
  size_t group_count, group_capacity;
};
static struct Snapshot shown;
static char *partial;
static size_t partial_size, partial_capacity;
static int channel = -1, last_h, detail_offset, detail_height;
static int hotplug_fd = -1;
static uint64_t rescan_at;
static bool watching;
static pid_t child;
static bool visible, discard, failed, detail, sidebar_focus, explicit_choice;
static bool exporting, export_failed;
static char report_path[PATH_MAX];
static size_t report_size;
static size_t selected, active_bus, nav_top, device_top;
static struct HardwareSearch {
  bool open, focused, failed;
  char text[DESKTOP_EDIT_BYTES], phrase[DESKTOP_EDIT_BYTES];
  size_t *matches, count, capacity;
} search;
enum HardwarePane { HW_NONE, HW_CATEGORIES, HW_DEVICES, HW_DETAILS, HW_PANES };
static enum HardwarePane dragging;
static struct ScrollBarInput pane_input[HW_PANES];
static void reveal_category(int h);

/* 依核心回報的分類命名。未登錄的新匯流排仍保有獨立分類。 */
static const struct { const char *bus; unsigned title; } bus_labels[] = {
  {"system",T_hw_board}, {"cpu",T_hw_processors}, {"gpu",T_gpu_devices}, {"memory",T_hw_memory},
  {"soc",T_hw_soc}, {"block",T_hw_storage}, {"scsi",T_hw_scsi}, {"mmc",T_hw_mmc}, {"nvme",T_hw_nvme},
  {"net",T_io_interfaces}, {"drm",T_hw_display}, {"graphics",T_hw_graphics}, {"sound",T_hw_audio},
  {"video4linux",T_hw_video}, {"media",T_hw_media},
  {"input",T_hw_input}, {"hid",T_hw_hid}, {"bluetooth",T_bt_title}, {"rfkill",T_hw_wireless},
  {"usb",T_hw_usb}, {"pci",T_hw_pci}, {"power_supply",T_hw_power}, {"sensors",T_monitor_sensors},
  {"acpi",T_hw_acpi}, {"platform",T_hw_platform}, {"pnp",T_hw_pnp},
  {"serial-base",T_hw_serial}, {"clockevents",T_hw_clockevents}, {"clocksource",T_hw_clocksource},
  {"event_source",T_hw_events}, {"node",T_hw_numa}, {"devfreq",T_hw_devfreq},
  {"edac",T_hw_edac}, {"coresight",T_hw_coresight}, {"gpio",T_hw_gpio},
  {"i2c",T_hw_i2c}, {"spmi",T_hw_spmi}, {"amba",T_hw_amba}, {"virtio",T_hw_virtio},
  {"msm-bus-type",T_hw_interconnect}, {"msm_subsys",T_hw_subsystems}
};
static unsigned bus_rank(const char *bus) {
  unsigned n = sizeof bus_labels / sizeof *bus_labels;
  for (unsigned i = 0; i < n; ++i) if (!strcmp(bus, bus_labels[i].bus)) return i;
  return n;
}

static void release(struct Snapshot *s) {
  for (size_t i = 0; i < s->count; ++i)
    free(s->rows[i].field[0]);
  free(s->rows);
  free(s->groups);
  *s = (struct Snapshot){0};
}

static void close_channel(void) {
  if (channel >= 0)
    close(channel);
  channel = -1;
}
static const char *device_category(const struct Device *device) {
  return device->graphics_adapter ? "gpu" : device->field[BUS];
}

static size_t first_device(void) {
  return active_bus ? shown.groups[active_bus - 1].first : 0;
}
static size_t category_count(void) {
  return active_bus ? shown.groups[active_bus - 1].count : shown.count;
}
static size_t list_count(void) { return *search.phrase ? search.count : category_count(); }
static size_t list_device(size_t position) {
  return *search.phrase ? search.matches[position] : first_device() + position;
}
static size_t list_position(void) {
  if (!*search.phrase) return selected - first_device();
  for (size_t i = 0; i < search.count; ++i)
    if (search.matches[i] == selected) return i;
  return 0;
}
static void set_position(size_t position) {
  if (position < list_count()) selected = list_device(position);
}

static bool device_matches(const struct Device *device) {
  for (int field = 0; field < FIELDS; ++field)
    if (strcasestr(device->field[field],search.phrase)) return true;
  return false;
}

/* 索引指向既有裝置列。串流每批增補後重建，保留仍可見的選取。 */
static void rebuild_matches(void) {
  search.count = 0;
  search.failed = false;
  if (!*search.phrase) return;
  if (shown.count > search.capacity) {
    size_t *matches = realloc(search.matches,shown.count * sizeof *matches);
    if (!matches) { search.failed = true; detail = false; return; }
    search.matches = matches;
    search.capacity = shown.count;
  }
  bool found = false;
  size_t first = first_device(), end = first + category_count();
  for (size_t i = first; i < end; ++i) {
    if (!device_matches(&shown.rows[i])) continue;
    search.matches[search.count++] = i;
    if (i == selected) found = true;
  }
  if (!found) {
    set_position(0);
    detail = false;
    detail_offset = detail_height = 0;
    device_top = 0;
  }
}

static void update_search(void) {
  const char *space = " \t\r\n\v\f";
  const char *text = search.text + strspn(search.text,space);
  size_t len = strlen(text);
  while (len && strchr(space,text[len-1])) --len;
  if (strlen(search.phrase) == len && !memcmp(search.phrase,text,len)) return;
  memcpy(search.phrase,text,len);
  search.phrase[len] = 0;
  device_top = 0;
  rebuild_matches();
  set_position(0);
  scroll_bar_show(&pane_input[HW_DEVICES],hal.millis());
  desktop_invalidate();
}

char *hardware_search_editor(void) { return search.focused ? search.text : NULL; }

void hardware_find(void) {
  if (!search.open) {
    active_bus = 0;
    device_top = 0;
    explicit_choice = true;
    reveal_category(last_h);
  }
  search.open = search.focused = true;
  sidebar_focus = detail = false;
  input_caret_reset();
  desktop_invalidate();
}

void hardware_accept_search(void) {
  update_search();
  if (search.focused && window_focus() == WIN_HARDWARE) desktop_discard_input();
  search.focused = false;
  desktop_invalidate();
}

static void close_search(void) {
  if (!search.open) return;
  search.open = false;
  search.text[0] = 0;
  hardware_accept_search();
  free(search.matches);
  search.matches = NULL;
  search.capacity = 0;
}

/* 每列擁有自己的字串，後續增補驅動、韌體時不會使其他列的指標失效。 */
static bool device_event(char *line) {
  struct Device d = {.seen = true};
  d.field[0] = line;
  for (int f = 1; f < FIELDS; ++f) {
    char *tab = strchr(d.field[f - 1], '\t');
    if (!tab)
      return false;
    *tab = 0;
    d.field[f] = tab + 1;
  }
  if (!*line || !*d.field[IDENTIFIER])
    return false;
  char *category = strchr(d.field[DRIVER_VERSION], '\t');
  if (category) {
    *category++ = 0;
    if (strcmp(category, "gpu")) return false;
    d.graphics_adapter = true;
  }
  if (!strcmp(line, "bus") && !strcmp(d.field[IDENTIFIER], "id") &&
      !strcmp(d.field[NAME], "name")) {
    free(line);
    return true;
  }
  const char *group = device_category(&d);
  unsigned rank = bus_rank(group);
  size_t g = 0;
  for (; g < shown.group_count; ++g) {
    const char *bus = device_category(&shown.rows[shown.groups[g].first]);
    if (!strcmp(group, bus))
      break;
    unsigned other = shown.groups[g].rank;
    if (rank < other || (rank == other && strcmp(group, bus) < 0))
      break;
  }
  bool existing = g < shown.group_count &&
                  !strcmp(group, device_category(&shown.rows[shown.groups[g].first]));
  size_t pos = g < shown.group_count ? shown.groups[g].first : shown.count;
  if (existing) {
    size_t end = pos + shown.groups[g].count;
    for (; pos < end; ++pos)
      if (!strcmp(d.field[BUS], shown.rows[pos].field[BUS]) &&
          !strcmp(d.field[IDENTIFIER], shown.rows[pos].field[IDENTIFIER])) {
        free(shown.rows[pos].field[0]);
        shown.rows[pos] = d;
        return true;
      }
  }
  if (shown.count == shown.capacity) {
    size_t cap = shown.capacity ? 2 * shown.capacity : 32;
    if (cap < shown.capacity || cap > SIZE_MAX / sizeof *shown.rows)
      return false;
    struct Device *rows = realloc(shown.rows, cap * sizeof *rows);
    if (!rows)
      return false;
    shown.rows = rows;
    shown.capacity = cap;
  }
  if (!existing) {
    if (shown.group_capacity == shown.group_count) {
      size_t cap = shown.group_capacity ? 2 * shown.group_capacity : 8;
      if (cap <= shown.group_count || cap > SIZE_MAX / sizeof *shown.groups) return false;
      struct BusGroup *groups = realloc(shown.groups, cap * sizeof *groups);
      if (!groups) return false;
      shown.groups = groups;
      shown.group_capacity = cap;
    }
    memmove(shown.groups + g + 1, shown.groups + g,
            (shown.group_count - g) * sizeof *shown.groups);
    shown.groups[g] = (struct BusGroup){.first = pos, .rank = rank};
    ++shown.group_count;
    if (active_bus > g) ++active_bus;
    if (g < nav_top) ++nav_top;
  }
  ++shown.groups[g].count;
  for (size_t j = g + 1; j < shown.group_count; ++j)
    ++shown.groups[j].first;
  if (pos <= selected && shown.count)
    ++selected;
  memmove(shown.rows + pos + 1, shown.rows + pos,
          (shown.count - pos) * sizeof *shown.rows);
  shown.rows[pos] = d;
  ++shown.count;
  if (!explicit_choice && active_bus != 1) {
    active_bus = 1;
    selected = nav_top = device_top = 0;
  }
  return true;
}

static bool consume(const char *p, size_t n) {
  if (memchr(p, 0, n) || n >= SIZE_MAX - partial_size)
    return false;
  size_t need = partial_size + n + 1;
  if (need > partial_capacity) {
    size_t cap = need > 2 * partial_capacity ? need : 2 * partial_capacity;
    char *next = realloc(partial, cap);
    if (!next)
      return false;
    partial = next;
    partial_capacity = cap;
  }
  memcpy(partial + partial_size, p, n);
  partial_size += n;
  size_t pos = 0;
  while (pos < partial_size) {
    const char *end = memchr(partial + pos, '\n', partial_size - pos);
    if (!end)
      break;
    size_t len = (size_t)(end - (partial + pos));
    if (len) {
      char *row = strndup(partial + pos, len);
      if (!row || !device_event(row)) {
        free(row);
        return false;
      }
    }
    pos += len + 1;
  }
  if (pos) {
    partial_size -= pos;
    memmove(partial, partial + pos, partial_size);
    rebuild_matches();
    desktop_invalidate();
  }
  return true;
}

/* 只有成功完成的查詢才移除本次沒有出現的舊裝置。 */
static void finish_devices(void) {
  size_t count = 0, groups = 0, keep = 0, filter = 0;
  bool found = false;
  for (size_t g = 0; g < shown.group_count; ++g) {
    struct BusGroup old = shown.groups[g];
    size_t first = count;
    for (size_t i = old.first; i < old.first + old.count; ++i) {
      if (!shown.rows[i].seen) {
        free(shown.rows[i].field[0]);
        continue;
      }
      if (i == selected) {
        keep = count;
        found = true;
      }
      shown.rows[count++] = shown.rows[i];
    }
    if (count > first) {
      shown.groups[groups++] = (struct BusGroup){first, count - first, old.rank};
      if (g + 1 == active_bus)
        filter = groups;
    }
  }
  shown.count = count;
  shown.group_count = groups;
  if (active_bus && !filter) {
    explicit_choice = false;
    filter = groups ? 1 : 0;
    nav_top = device_top = 0;
  }
  active_bus = filter;
  selected = found ? keep : filter ? shown.groups[filter - 1].first : 0;
  if (!found) {
    detail = false;
    detail_offset = 0;
  }
  rebuild_matches();
}
static bool start_query(char *const args[]) {
  child = monitor_start_cli(args, &channel);
  if (child <= 0) return false;
  int flags = fcntl(channel, F_GETFL);
  if (flags < 0 || fcntl(channel, F_SETFL, flags | O_NONBLOCK) < 0 ||
      shutdown(channel, SHUT_WR)) {
    close_channel();
    kill(child, SIGKILL);
    return false;
  }
  return true;
}

static void refresh(void) {
  if (child > 0) return;
  rescan_at = 0;
  exporting = false;
  partial_size = 0;
  for (size_t i=0; i<shown.count; ++i) shown.rows[i].seen=false;
  char *args[] = {"agenticos-monitor", "hardware", "--ui-categories", NULL};
  failed = !start_query(args);
  desktop_invalidate();
}

static bool inventory_event(const char *message,size_t bytes) {
  static const char devices[] = "/devices/";
  const char *end = memchr(message,0,bytes);
  if (!end) return false;
  const char *at = memchr(message,'@',(size_t)(end-message));
  if (!at || strncmp(at+1,devices,sizeof devices-1)) return false;
  const char *path = at + sizeof devices;
  // 多數虛擬裝置，例如暫時的網路介面，沒有硬體清單項目。
  if (!strncmp(path,"virtual/",8) && strncmp(path+8,"power_supply/",13) &&
      strncmp(path+8,"soc/",4) && strncmp(path+8,"kgsl/",5)) return false;
  static const char *const actions[] = {"add","remove","bind","unbind","move","online","offline"};
  for (size_t i = 0; i < sizeof actions / sizeof *actions; ++i)
    if ((size_t)(at-message) == strlen(actions[i]) && !memcmp(message,actions[i],(size_t)(at-message)))
      return true;
  return false;
}

static void stop_watching(void) {
  if (hotplug_fd >= 0) close(hotplug_fd);
  hotplug_fd = -1;
  rescan_at = 0;
  watching = false;
}

int hardware_event_fd(bool exposed,uint64_t now) {
  if (visible && exposed && !watching) {
    hotplug_fd = linux_hotplug_open();
    watching = true;
    rescan_at = now + HOTPLUG_DELAY_MS;
  } else if (watching && !exposed) stop_watching();
  return hotplug_fd;
}

unsigned hardware_event_wait(uint64_t now,unsigned limit) {
  if (!rescan_at || child > 0) return limit;
  if (rescan_at <= now) return 0;
  return rescan_at-now < limit ? (unsigned)(rescan_at-now) : limit;
}

void hardware_event_poll(uint64_t now,short events) {
  if (hotplug_fd >= 0 && (events & (POLLIN|POLLERR)) &&
      linux_hotplug_changed(hotplug_fd,inventory_event) && !rescan_at)
    rescan_at = now + HOTPLUG_DELAY_MS;
  if (hotplug_fd >= 0 && (events & (POLLHUP|POLLNVAL))) {
    close(hotplug_fd);
    hotplug_fd = -1;
  }
  if (rescan_at && now >= rescan_at) refresh();
}

int hardware_query_fd(void) { return channel; }

static void export_report(void) {
  if (child > 0) return;
  static const char *const locales[] = {"en", "zh-TW", "ja", "ko"};
  unsigned lang = desktop_locale();
  const char *tag = lang < UI_LANGUAGE_COUNT ? locales[lang] : locales[0];
  report_path[0] = 0;
  report_size = 0;
  exporting = true;
  char *args[] = {"agenticos-monitor", "hardware", "--save-report", (char *)tag, NULL};
  export_failed = !start_query(args);
  if (child <= 0) exporting = false;
  desktop_invalidate();
}

void hardware_open(void) {
  if (visible) return;
  visible = true;
  uint64_t now = hal.millis();
  hardware_event_fd(true,now);
  scroll_bar_show(&pane_input[HW_CATEGORIES],now);
  scroll_bar_show(&pane_input[HW_DEVICES],now);
  refresh();
}

void hardware_close(void) {
  visible = false;
  stop_watching();
  close_search();
  close_channel();
  if (child > 0) {
    discard = true;
    kill(child, SIGKILL);
  }
  release(&shown);
  free(partial); partial=NULL; partial_size=partial_capacity=0;
  selected = active_bus = nav_top = device_top = 0;
  dragging = HW_NONE;
  memset(pane_input,0,sizeof pane_input);
  detail = sidebar_focus = explicit_choice = failed = false;
  detail_offset = detail_height = 0;
  report_path[0] = 0;
  report_size = 0;
  export_failed = false;
}

static bool consume_report(const char *bytes,size_t count) {
  if (count >= sizeof report_path-report_size || memchr(bytes,0,count)) return false;
  memcpy(report_path+report_size,bytes,count);
  report_size += count;
  return true;
}

static bool finish_report(void) {
  if (report_size < 6 || report_path[0] != '/' ||
      memcmp(report_path+report_size-4,".md\n",4)) return false;
  for (size_t i=0; i+1<report_size; ++i)
    if ((unsigned char)report_path[i] < 32 || report_path[i] == 127) return false;
  report_path[report_size-1] = 0;
  return true;
}

static void open_report_folder(void) {
  if (exporting || !report_path[0]) return;
  char *name = strrchr(report_path,'/');
  if (!name || name == report_path) return;
  *name = 0;
  files_open_directory(report_path);
  *name = '/';
}

void hardware_poll(void) {
  if (search.open) update_search();
  if (child <= 0) return;
  /* 每次更新至多讀 64 KiB，裝置數量多時仍可操作其他視窗。 */
  for (int i = 0; channel >= 0 && i < 8; ++i) {
    char bytes[READ_CHUNK];
    ssize_t n = read(channel, bytes, sizeof bytes);
    if (n < 0 && errno == EINTR) continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
    if (n == 0) { close_channel(); break; }
    if (n < 0 || !(exporting ? consume_report(bytes,(size_t)n) : consume(bytes,(size_t)n))) {
      if (exporting) export_failed = true;
      else failed = true;
      close_channel();
      kill(child, SIGKILL);
      break;
    }
  }
  if (channel >= 0) return;
  int status;
  pid_t done = waitpid(child, &status, WNOHANG);
  if (done == 0 || (done < 0 && errno == EINTR)) return;
  child = 0;
  if (discard) {
    exporting = false;
    discard = false;
    if (visible) refresh();
    return;
  }
  bool error = done < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0;
  if (exporting) {
    export_failed = export_failed || error || !finish_report();
    if (export_failed) report_path[0] = 0;
    exporting = false;
    desktop_invalidate();
    return;
  }
  failed = failed || error || partial_size != 0;
  if (!failed) finish_devices();
  free(partial); partial=NULL; partial_size=partial_capacity=0;
  desktop_invalidate();
}

static int detail_page(int h) { return h > TOP + FOOT ? h - TOP - FOOT : 20; }
static const char *field_value(const struct Device *d, int field) {
  return *d->field[field] ? d->field[field] : tr(T_hardware_unreported);
}
static const char *bus_name(size_t n) {
  if (!n) return tr(T_hardware_all);
  const char *bus = device_category(&shown.rows[shown.groups[n - 1].first]);
  unsigned i = shown.groups[n - 1].rank;
  return i < sizeof bus_labels / sizeof *bus_labels ? tr(bus_labels[i].title) : bus;
}
static int sidebar_width(int w) {
  int n = w / 4;
  return n < 144 ? 144 : n > 220 ? 220 : n;
}
enum { NAV_TOP = 47, NAV_ROW = 35 };
static struct ListView categories(int side, int h) {
  return list_view((struct ControlRect){6,NAV_TOP,side-30,h-NAV_TOP-FOOT},NAV_ROW);
}
static struct ListView device_list(int w, int h) {
  int left = sidebar_width(w)+14;
  return list_view((struct ControlRect){left,TOP,w-36-left,h-TOP-FOOT},ROW);
}
static size_t nav_visible(int h) { return (size_t)categories(144,h).rows; }
static size_t device_visible(int h) { return (size_t)device_list(600,h).rows; }

static size_t pane_first(enum HardwarePane pane) {
  switch (pane) {
  case HW_CATEGORIES: return nav_top;
  case HW_DEVICES: return device_top;
  case HW_DETAILS: return (size_t)detail_offset;
  default: return 0;
  }
}
static void pane_position(enum HardwarePane pane, size_t first) {
  switch (pane) {
  case HW_CATEGORIES: nav_top = first; break;
  case HW_DEVICES: device_top = first; break;
  case HW_DETAILS: detail_offset = (int)first; break;
  default: break;
  }
}
static struct ScrollBar pane_bar(enum HardwarePane pane, int w, int h) {
  int side = sidebar_width(w);
  if (pane == HW_CATEGORIES) {
    struct ListView list = categories(side,h);
    return scroll_bar((struct ControlRect){side-22,NAV_TOP,20,list.area.h},
                      shown.group_count+1,(size_t)list.rows,nav_top);
  }
  if (pane == HW_DETAILS)
    return scroll_bar((struct ControlRect){w-34,TOP,22,detail_page(h)},
                      (size_t)detail_height,(size_t)detail_page(h),(size_t)detail_offset);
  struct ListView list = device_list(w,h);
  return scroll_bar((struct ControlRect){w-34,TOP,22,list.area.h},
                    list_count(),(size_t)list.rows,device_top);
}
static enum HardwarePane pane_at(int x, int w) {
  return x < sidebar_width(w) ? HW_CATEGORIES : detail ? HW_DETAILS : HW_DEVICES;
}

void hardware_scroll(int x, int y, int w, int h, int lines) {
  if (!shown.count || x < 0 || x >= w || y < 0 || y >= h) return;
  enum HardwarePane pane = pane_at(x,w);
  struct ScrollBar bar = pane_bar(pane,w,h);
  if (!bar.last) return;
  pane_position(pane,scroll_step(pane_first(pane),bar.last,pane == HW_DETAILS ? lines*22 : lines));
  scroll_bar_show(&pane_input[pane],hal.millis());
  desktop_invalidate();
}
void hardware_scroll_hover(int x, int y, int w, int h) {
  if (!shown.count) return;
  enum HardwarePane pane = pane_at(x,w);
  if (scroll_bar_hover(pane_bar(pane,w,h),&pane_input[pane],x,y,hal.millis())) desktop_invalidate();
}
bool hardware_scroll_motion(int y, bool down, bool focused, int w, int h) {
  if (dragging == HW_NONE) return false;
  struct ScrollBarInput *input = &pane_input[dragging];
  if (!focused || !shown.count) {
    input->dragging = false;
    dragging = HW_NONE;
    return false;
  }
  size_t goal = pane_first(dragging);
  if (scroll_bar_motion(pane_bar(dragging,w,h),input,y,down,hal.millis(),&goal))
    pane_position(dragging,goal);
  if (!down) dragging = HW_NONE;
  return true;
}
void hardware_scroll_tick(uint64_t now) {
  bool changed = false;
  for (int i = HW_CATEGORIES; i < HW_PANES; ++i)
    changed |= scroll_bar_tick(&pane_input[i],now);
  if (visible && changed) desktop_invalidate();
}
static size_t nav_index(void) { return active_bus ? active_bus - 1 : shown.group_count; }
static void reveal_category(int h) {
  size_t index = nav_index(), rows = nav_visible(h);
  if (!rows) return;
  if (index < nav_top) nav_top = index;
  if (index >= nav_top + rows) nav_top = index - rows + 1;
}
static void select_category(size_t index) {
  active_bus = index < shown.group_count ? index + 1 : 0;
  selected = first_device();
  detail = false;
  detail_offset = detail_height = 0;
  device_top = 0;
  explicit_choice = true;
  rebuild_matches();
  scroll_bar_show(&pane_input[HW_DEVICES],hal.millis());
}
static void draw_sidebar(int w, int h) {
  int side = sidebar_width(w);
  rect(0,0,side,h,NAV);
  rect(side-1,0,1,h,LINE);
  row_label(12,3,side-20,39,tr(T_hw_categories),DIM,1,false);
  if (!shown.count) return;
  struct ListView list = categories(side,h);
  size_t total = shown.group_count+1, visible_rows = (size_t)list.rows;
  size_t last = scroll_last(total,visible_rows);
  if (nav_top > last) nav_top = last;
  for (size_t i = nav_top; i < total && i - nav_top < visible_rows; ++i) {
    struct ControlRect r = list_view_row(list,(int)(i-nav_top));
    size_t group = i < shown.group_count ? i + 1 : 0;
    bool active = group == active_bus;
    list_view_row_draw(r,active,false);
    if (active && sidebar_focus) rect(6,r.y+8,3,NAV_ROW-19,ACCENT);
    char count[32];
    snprintf(count, sizeof count, "%zu", group ? shown.groups[group - 1].count : shown.count);
    int end = r.x+r.w-8, split = end-text_width(count);
    row_label(14,r.y,split-19,r.h,bus_name(group),active ? ACCENT : INK,1,false);
    row_label(split,r.y,end-split,r.h,count,DIM,1,false);
  }
  scroll_bar_draw(pane_bar(HW_CATEGORIES,w,h),&pane_input[HW_CATEGORIES]);
}
static void draw_detail(int left, int w, int h) {
  static const unsigned labels[] = {T_monitor_name, T_hardware_bus, T_hardware_id, T_hardware_revision,
                                    T_hardware_firmware, T_hardware_driver, T_hardware_driver_version};
  static const int fields[] = {NAME, BUS, IDENTIFIER, REVISION, FIRMWARE, DRIVER, DRIVER_VERSION};
  int y = TOP - detail_offset, bottom = h - FOOT;
  const struct Device *d = &shown.rows[selected];
  for (int i = 0; i < FIELDS; ++i) {
    if (y >= TOP && y + 16 <= bottom)
      label(left, y, tr(labels[i]), DIM, 1, w - 36);
    y = wrap(left, y + 22, w - 36, field_value(d, fields[i]), TOP, bottom, INK) + 14;
  }
  detail_height = y + detail_offset - TOP;
}
static void navigate(int direction, int h) {
  if (!list_count()) return;
  if (detail) {
    int step = detail_page(h);
    detail_offset = (int)scroll_step((size_t)detail_offset,
        scroll_last((size_t)detail_height,(size_t)step),direction*step);
    scroll_bar_show(&pane_input[HW_DETAILS],hal.millis());
  } else {
    size_t step = device_visible(h);
    device_top = scroll_step(device_top,scroll_last(list_count(),step),direction*(int)step);
    set_position(device_top);
    scroll_bar_show(&pane_input[HW_DEVICES],hal.millis());
  }
  desktop_invalidate();
}
static struct ControlRect report_button(int right) {
  return control_quick_button(right-2*CONTROL_QUICK_WIDTH-CONTROL_QUICK_GAP,10);
}
static struct ControlRect search_button(int right) {
  return control_quick_button(right-3*CONTROL_QUICK_WIDTH-2*CONTROL_QUICK_GAP,10);
}
static struct ControlRect report_folder_button(int right) {
  return control_quick_button(search_button(right).x-CONTROL_QUICK_WIDTH-CONTROL_QUICK_GAP,10);
}
static int toolbar_left(int right) {
  return (report_path[0] && !exporting ? report_folder_button(right) : search_button(right)).x;
}
static struct ControlRect search_field(int w) {
  int left = sidebar_width(w)+14, right = toolbar_left(w-12)-8;
  return (struct ControlRect){left,10,right-left,CONTROL_QUICK_HEIGHT};
}
bool hardware_focus_input(int x,int y,int w) {
  if (!search.open || detail || !control_contains(search_field(w),x,y)) return false;
  hardware_find();
  return true;
}
static struct ControlRect refresh_button(int right) {
  return control_quick_button(right-CONTROL_QUICK_WIDTH,10);
}
void hardware_draw(int w, int h) {
  last_h = h;
  if (h < 48) return;
  int side = sidebar_width(w), left = side + 14, right = w - 12;
  draw_sidebar(w,h);
  const char *state = child > 0 && !exporting ? tr(T_monitor_loading) :
      failed ? tr(shown.count ? T_monitor_stale : T_monitor_unavailable) : NULL;
  struct ControlRect report = report_button(right), find = search_button(right);
  int title_end = toolbar_left(right)-8;
  if (detail) {
    control_detail_title(left,title_end,shown.rows[selected].field[IDENTIFIER],T_back);
  } else if (search.open) {
    struct ControlRect field = search_field(w);
    bool focused = search.focused && window_focus() == WIN_HARDWARE;
    control_field(field.x,field.y,field.w,field.h,focused);
    input_draw_line(field.x+9,field.y+9,field.x+field.w-9,
                    search.text,tr(T_hardware_search),focused);
  } else if (shown.count) {
    char title[192];
    snprintf(title, sizeof title, "%s · %zu", bus_name(active_bus), list_count());
    row_label(left,4,title_end-left,42,title,INK,2,false);
  }
  bool searching = search.open && !detail;
  control_icon_action(find,searching ? IC_CLOSE : IC_SEARCH,
                      searching ? T_hardware_search_close : T_hardware_search,false);
  if (report_path[0] && !exporting)
    control_icon_action(report_folder_button(right),IC_FOLDER,T_plan_report_folder,false);
  if (child <= 0) {
    control_icon_action(report,IC_UPLOAD,T_hardware_export_all,false);
    control_icon_action(refresh_button(right),IC_RELOAD,T_hardware_refresh,false);
  }
  if (child > 0 && !exporting) linux_activity(right-26,16,ACCENT);
  if (h < TOP+FOOT) return;
  if (!list_count()) {
    unsigned empty = search.failed ? T_monitor_unavailable :
                     *search.phrase ? T_hardware_search_empty : T_hardware_empty;
    label(left, TOP + 12, state ? state : tr(empty), DIM, 1, right);
  } else if (detail) {
    draw_detail(left, w, h);
    int limit = detail_height - detail_page(h);
    if (limit < 0) limit = 0;
    if (detail_offset > limit) { detail_offset = limit; desktop_invalidate(); }
    scroll_bar_draw(pane_bar(HW_DETAILS,w,h),&pane_input[HW_DETAILS]);
  } else {
    struct ListView list = device_list(w,h);
    size_t rows = (size_t)list.rows, pos = list_position();
    device_top = scroll_step(device_top,scroll_last(list_count(),rows),0);
    struct ControlRect card = list_view_row(list,0);
    card.h -= 2;
    int end = card_details_rect(card).x - 8;
    int available = end - left;
    bool id_column = available >= 300, extra = available >= 600;
    int id_x = id_column ? left + available * (extra ? 51 : 65) / 100 : end;
    int extra_x = extra ? left + available * 76 / 100 : end;
    label(left + 9, TOP - 24, tr(T_monitor_name), DIM, 1, id_x - 5);
    if (id_column) label(id_x, TOP - 24, tr(T_hardware_id), DIM, 1, extra_x - 5);
    if (extra) label(extra_x, TOP - 24, tr(active_bus ? T_hardware_driver : T_hardware_bus), DIM, 1, end);
    for (size_t i = device_top; i < list_count() && i - device_top < rows; ++i) {
      struct ControlRect row = list_view_row(list,(int)(i-device_top));
      int y = row.y;
      card.y = row.y;
      list_view_row_draw(row,i==pos,i%2!=0);
      const struct Device *d = &shown.rows[list_device(i)];
      const char *name = *d->field[NAME] ? d->field[NAME] : d->field[IDENTIFIER];
      bool stacked = !id_column && strcmp(name, d->field[IDENTIFIER]);
      row_label(left + 9, y, id_x - left - 14, stacked ? card.h / 2 : card.h, name, INK, 1, false);
      if (id_column) row_label(id_x, y, extra_x - id_x - 5, card.h, d->field[IDENTIFIER], DIM, 1, false);
      if (stacked) row_label(left + 9, y + card.h / 2, end - left - 14, card.h / 2, d->field[IDENTIFIER], DIM, 1, false);
      if (extra) row_label(extra_x, y, end - extra_x, card.h,
                           active_bus ? field_value(d, DRIVER) : d->field[BUS], DIM, 1, false);
      control_details(card, tr(T_card_details));
    }
    scroll_bar_draw(pane_bar(HW_DEVICES,w,h),&pane_input[HW_DEVICES]);
  }
  int y = h-FOOT+14;
  if (exporting) {
    linux_activity(left,y-3,ACCENT);
    label(left+26,y,tr(T_plan_report_saving),DIM,1,right);
  } else if (export_failed) label(left,y,tr(T_plan_report_failed),DIM,1,right);
  else if (report_path[0])
    label(left,y,failed && shown.count ? tr(T_monitor_stale) : tr(T_conversation_export_saved),DIM,1,right);
  else if (state && list_count()) label(left,y,state,DIM,1,right);
  else if (*search.phrase && list_count() && !detail) {
    char count[192];
    snprintf(count,sizeof count,"%s · %zu",tr(T_hardware_search_matches),list_count());
    row_label(left,h-FOOT,right-left,FOOT,count,DIM,1,false);
  }
}
static void open_detail(void) {
  hardware_accept_search();
  detail = true;
  detail_offset = detail_height = 0;
  scroll_bar_show(&pane_input[HW_DETAILS],hal.millis());
}
void hardware_tap(int x, int y, int w, int h) {
  int side = sidebar_width(w), left = side + 14, right = w - 12;
  if (hardware_focus_input(x,y,w)) return;
  if (search.focused) hardware_accept_search();
  if (shown.count) {
    enum HardwarePane pane = pane_at(x,w);
    size_t goal = pane_first(pane);
    if (scroll_bar_press(pane_bar(pane,w,h),&pane_input[pane],x,y,hal.millis(),&goal)) {
      dragging = pane;
      pane_position(pane,goal);
      desktop_invalidate();
      return;
    }
  }
  if (x < side && shown.count) {
    int row = list_view_hit(categories(side,h),x,y);
    if (row >= 0 && nav_top+(size_t)row <= shown.group_count) {
      select_category(nav_top+(size_t)row);
      sidebar_focus = false;
    }
  } else if (detail && control_contains(control_detail_back(left),x,y)) {
    detail = false;
  } else if (x >= left && x < right) {
    if (y >= 5 && y < 48) {
      if (child <= 0 && control_contains(refresh_button(right),x,y)) refresh();
      else if (child <= 0 && control_contains(report_button(right),x,y)) export_report();
      else if (control_contains(search_button(right),x,y)) {
        if (search.open && !detail) close_search();
        else hardware_find();
      } else if (!exporting && report_path[0] && control_contains(report_folder_button(right),x,y))
        open_report_folder();
    } else if (!detail && shown.count) {
      int row = list_view_hit(device_list(w,h),x,y);
      if (row >= 0 && device_top+(size_t)row < list_count()) {
        set_position(device_top+(size_t)row);
        explicit_choice = true;
        sidebar_focus = false;
        open_detail();
      }
    }
  }
  desktop_invalidate();
}
bool hardware_key(unsigned key, bool down) {
  if (!down) return true;
  if (key == KEY_ESCAPE || key == KEY_BACKSPACE) {
    if (detail) detail = false;
    else if (search.open) close_search();
    else if (sidebar_focus) sidebar_focus = false;
    else window_close(WIN_HARDWARE);
  } else if (key == KEY_F5) refresh();
  else if (key == KEY_F6) export_report();
  else if (key == KEY_F7) open_report_folder();
  else if (shown.count && key == KEY_TAB) {
    sidebar_focus = !sidebar_focus;
    if (sidebar_focus) reveal_category(last_h);
  } else if (shown.count && sidebar_focus) {
    size_t index = nav_index(), step = nav_visible(last_h);
    if (key == KEY_DOWN && index < shown.group_count) select_category(index + 1);
    if (key == KEY_UP && index > 0) select_category(index - 1);
    if (key == KEY_PAGEDOWN) select_category(index + step < shown.group_count ? index + step : shown.group_count);
    if (key == KEY_PAGEUP) select_category(index > step ? index - step : 0);
    if (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_RIGHT) sidebar_focus = false;
    reveal_category(last_h);
    scroll_bar_show(&pane_input[HW_CATEGORIES],hal.millis());
  } else if (key == KEY_PAGEDOWN || key == KEY_RIGHT) navigate(1,last_h);
  else if (key == KEY_PAGEUP || key == KEY_LEFT) navigate(-1,last_h);
  else if (detail && (key == KEY_DOWN || key == KEY_UP)) navigate(key == KEY_DOWN ? 1 : -1,last_h);
  else if (!detail && list_count()) {
    size_t pos = list_position(), rows = device_visible(last_h);
    if (key == KEY_UP || key == KEY_DOWN) {
      if (pos < device_top || pos >= device_top+rows) pos = device_top;
      else pos = scroll_step(pos,list_count()-1,key == KEY_DOWN ? 1 : -1);
      set_position(pos);
      if (rows && pos < device_top) device_top = pos;
      else if (rows && pos >= device_top+rows) device_top = pos-rows+1;
      scroll_bar_show(&pane_input[HW_DEVICES],hal.millis());
    }
    if (key == KEY_ENTER || key == KEY_KP_ENTER) open_detail();
    explicit_choice = true;
  }
  desktop_invalidate();
  return true;
}
