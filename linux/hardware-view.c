#define _POSIX_C_SOURCE 200809L
#include "collection.h"
#include "hardware-view.h"
#include "monitor-view.h"
#include "strings.h"
#include "surface.h"
#include "windows.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { BUS, IDENTIFIER, NAME, REVISION, FIRMWARE, DRIVER, DRIVER_VERSION, FIELDS };
enum { TOP = 78, ROW = 46, FOOT = 46, NAV_WIDTH = 86, READ_CHUNK = 8192 };
struct Device { char *field[FIELDS]; bool seen; };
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
static pid_t child;
static bool visible, discard, failed, detail, sidebar_focus, explicit_choice;
static size_t selected, active_bus, nav_top, device_top;
enum HardwarePane { HW_NONE, HW_CATEGORIES, HW_DEVICES, HW_DETAILS, HW_PANES };
static enum HardwarePane dragging;
static struct ScrollBarInput pane_input[HW_PANES];

/* 依核心回報的分類命名。未登錄的新匯流排仍保有獨立分類。 */
static const struct { const char *bus; unsigned title; } bus_labels[] = {
  {"system",T_hw_board}, {"cpu",T_hw_processors}, {"memory",T_hw_memory},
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
  if (!*line || !*d.field[IDENTIFIER] || strchr(d.field[DRIVER_VERSION], '\t'))
    return false;
  if (!strcmp(line, "bus") && !strcmp(d.field[IDENTIFIER], "id") &&
      !strcmp(d.field[NAME], "name")) {
    free(line);
    return true;
  }
  unsigned rank = bus_rank(line);
  size_t g = 0;
  for (; g < shown.group_count; ++g) {
    const char *bus = shown.rows[shown.groups[g].first].field[BUS];
    if (!strcmp(line, bus))
      break;
    unsigned other = shown.groups[g].rank;
    if (rank < other || (rank == other && strcmp(line, bus) < 0))
      break;
  }
  bool existing = g < shown.group_count &&
                  !strcmp(line, shown.rows[shown.groups[g].first].field[BUS]);
  size_t pos = g < shown.group_count ? shown.groups[g].first : shown.count;
  if (existing) {
    size_t end = pos + shown.groups[g].count;
    for (; pos < end; ++pos)
      if (!strcmp(d.field[IDENTIFIER], shown.rows[pos].field[IDENTIFIER])) {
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
}
static void refresh(void) {
  if (child > 0) return;
  failed = false;
  partial_size = 0;
  for (size_t i=0; i<shown.count; ++i) shown.rows[i].seen=false;
  char *args[] = {"agenticos-monitor", "hardware", "--ui-events", NULL};
  child = monitor_start_cli(args, &channel);
  if (child > 0) {
    int flags = fcntl(channel, F_GETFL);
    if (flags < 0 || fcntl(channel, F_SETFL, flags | O_NONBLOCK) < 0) {
      failed = true;
      close_channel();
      kill(child, SIGKILL);
    } else shutdown(channel, SHUT_WR);
  } else failed = true;
  desktop_invalidate();
}

void hardware_open(void) {
  if (visible) return;
  visible = true;
  uint64_t now = hal.millis();
  scroll_bar_show(&pane_input[HW_CATEGORIES],now);
  scroll_bar_show(&pane_input[HW_DEVICES],now);
  refresh();
}

void hardware_close(void) {
  visible = false;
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
}

void hardware_poll(void) {
  if (child <= 0) return;
  /* 每次更新至多讀 64 KiB，裝置數量多時仍可操作其他視窗。 */
  for (int i = 0; channel >= 0 && i < 8; ++i) {
    char bytes[READ_CHUNK];
    ssize_t n = read(channel, bytes, sizeof bytes);
    if (n < 0 && errno == EINTR) continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
    if (n == 0) { close_channel(); break; }
    if (n < 0 || !consume(bytes, (size_t)n)) {
      failed = true;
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
    discard = false;
    if (visible) refresh();
    return;
  }
  failed = failed || done < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0 || partial_size != 0;
  if (!failed) finish_devices();
  free(partial); partial=NULL; partial_size=partial_capacity=0;
  desktop_invalidate();
}

static int detail_page(int h) { return h > TOP + FOOT ? h - TOP - FOOT : 20; }
static const char *field_value(const struct Device *d, int field) {
  return *d->field[field] ? d->field[field] : tr(T_hardware_unreported);
}
static size_t first_device(void) {
  return active_bus ? shown.groups[active_bus - 1].first : 0;
}
static size_t list_count(void) {
  return active_bus ? shown.groups[active_bus - 1].count : shown.count;
}
static size_t list_position(void) { return selected - first_device(); }
static void set_position(size_t position) { selected = first_device() + position; }
static const char *bus_name(size_t n) {
  if (!n) return tr(T_hardware_all);
  const char *bus = shown.rows[shown.groups[n - 1].first].field[BUS];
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
  if (!shown.count) return;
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
void hardware_draw(int w, int h) {
  last_h = h;
  int side = sidebar_width(w), left = side + 14, right = w - 12;
  draw_sidebar(w,h);
  const char *state = child > 0 ? tr(T_monitor_loading) :
      failed ? tr(shown.count ? T_monitor_stale : T_monitor_unavailable) : NULL;
  int refresh_x = right - NAV_WIDTH;
  if (detail) {
    control_detail_title(left, refresh_x - 34, shown.rows[selected].field[IDENTIFIER], true);
  } else if (shown.count) {
    char title[192];
    snprintf(title, sizeof title, "%s · %zu", bus_name(active_bus), list_count());
    row_label(left, 4, refresh_x - left - 34, 42, title, INK, 2, false);
  }
  button(refresh_x, 10, NAV_WIDTH, tr(T_hardware_refresh), false);
  if (child > 0) linux_activity(refresh_x - 29, 16, ACCENT);
  if (!shown.count) {
    label(left, TOP + 12, state ? state : tr(T_hardware_empty), DIM, 1, right);
    return;
  }
  if (detail) {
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
      const struct Device *d = &shown.rows[first_device() + i];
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
  if (state) label(left,h-FOOT+14,state,DIM,1,right);
}
static void open_detail(void) {
  detail = true;
  detail_offset = detail_height = 0;
  scroll_bar_show(&pane_input[HW_DETAILS],hal.millis());
}
void hardware_tap(int x, int y, int w, int h) {
  int side = sidebar_width(w), left = side + 14, right = w - 12;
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
  } else if (x >= left && x < right) {
    if (y >= 5 && y < 48) {
      if (x >= right - NAV_WIDTH) refresh();
      else if (detail && x < left + 40) detail = false;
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
    else if (sidebar_focus) sidebar_focus = false;
    else window_close(WIN_HARDWARE);
  } else if (key == KEY_F5) refresh();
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
  else if (!detail && shown.count) {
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
