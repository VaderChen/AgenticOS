#include "process-view.h"
#include "strings.h"
#include "surface.h"
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Process {
  unsigned pid, parent, threads;
  uint64_t start, rss, virt, seconds;
  int cpu, nice;
  char state, name[80];
};
struct Snapshot { struct Process *rows; int count, capacity; };
static struct Snapshot current, incoming;
static bool committed, incomplete;
static unsigned detail_pid;
static uint64_t detail_start;
enum Sort { BY_PID, BY_CPU, BY_RSS };
static enum Sort order;
static bool descending;
static int first;
enum { HEAD_Y = 54, LIST_Y = 92, STEP = 34, FOOT = 42 };

void process_view_reset(void) {
  free(current.rows);
  free(incoming.rows);
  current = incoming = (struct Snapshot){0};
  committed = incomplete = false;
  detail_pid = first = 0;
}
void process_view_begin(void) {
  incoming.count = 0;
  incomplete = false;
}

static bool decimal(const char **cursor, char delimiter, uint64_t limit, uint64_t *out) {
  const char *s = *cursor;
  if (*s < '0' || *s > '9') return false;
  uint64_t value = 0;
  do {
    unsigned digit = (unsigned)(*s++ - '0');
    if (value > limit / 10 || (value == limit / 10 && digit > limit % 10)) return false;
    value = value * 10 + digit;
  } while (*s >= '0' && *s <= '9');
  if (*s != delimiter) return false;
  *out = value;
  *cursor = s + (delimiter != '\0');
  return true;
}

static bool unsigned_field(const char **s, char delimiter, unsigned *out) {
  uint64_t value;
  if (!decimal(s, delimiter, UINT_MAX, &value)) return false;
  *out = (unsigned)value;
  return true;
}

static bool signed_field(const char **s, int *out) {
  bool negative = **s == '-';
  if (negative || **s == '+') ++*s;
  uint64_t value;
  if (!decimal(s, '\t', (uint64_t)INT_MAX + negative, &value)) return false;
  *out = negative ? (int)-(int64_t)value : (int)value;
  return true;
}

bool process_view_append(char *record) {
  struct Process p = {.cpu = -1};
  if ((record[0] != 'P' && record[0] != 'U') || record[1] != '\t') return true;
  const char *s = record + 2;
  if (record[0] == 'U') {
    if (!unsigned_field(&s, '\0', &p.pid)) return true;
  } else {
    if (!unsigned_field(&s, '\t', &p.pid) || !decimal(&s, '\t', UINT64_MAX, &p.start) ||
        !unsigned_field(&s, '\t', &p.parent) || !*s || s[1] != '\t') return true;
    p.state = *s;
    s += 2;
    if (!unsigned_field(&s, '\t', &p.threads) || !signed_field(&s, &p.nice) ||
        !signed_field(&s, &p.cpu) || !decimal(&s, '\t', UINT64_MAX, &p.rss) ||
        !decimal(&s, '\t', UINT64_MAX, &p.virt) || !decimal(&s, '\t', UINT64_MAX, &p.seconds)) return true;
    size_t length = strlen(s);
    if (length >= sizeof p.name) length = sizeof p.name - 1;
    memcpy(p.name, s, length);
  }
  if (incomplete) return false;
  if (incoming.count == incoming.capacity) {
    size_t size = incoming.capacity ? (size_t)incoming.capacity * 2 : 64;
    struct Process *rows = size > INT_MAX || size > SIZE_MAX / sizeof p ? NULL :
                            realloc(incoming.rows, size * sizeof p);
    if (!rows) { incomplete = true; return false; }
    incoming.rows = rows;
    incoming.capacity = (int)size;
  }
  incoming.rows[incoming.count++] = p;
  return true;
}
static int compare(const void *a, const void *b) {
  const struct Process *l = a, *r = b;
  int by = 0;
  if (order != BY_PID && (!l->state || !r->state))
    by = (l->state == 0) - (r->state == 0);
  if (by) return by;
  if (order == BY_CPU && (l->cpu < 0 || r->cpu < 0))
    by = (l->cpu < 0) - (r->cpu < 0);
  if (by) return by;
  if (order == BY_CPU) by = (l->cpu > r->cpu) - (l->cpu < r->cpu);
  if (order == BY_RSS) by = (l->rss > r->rss) - (l->rss < r->rss);
  if (order == BY_PID || !by) {
    int pid = (l->pid > r->pid) - (l->pid < r->pid);
    if (order != BY_PID) return pid;
    by = pid;
  }
  return descending ? -by : by;
}
static void sort_snapshot(void) {
  int n = current.count;
  if (n < 2) return;
  struct Process *rows = current.rows;
  if (order == BY_PID) {
    /* 本機採樣器依 PID 遞增送達。也接受反向與未排序的資料來源。 */
    bool reverse = rows[0].pid > rows[n - 1].pid;
    int i = 1;
    for (; i < n; ++i)
      if (reverse ? rows[i - 1].pid < rows[i].pid : rows[i - 1].pid > rows[i].pid) break;
    if (i == n) {
      if (reverse != descending) {
        for (int left = 0, right = n - 1; left < right; ++left, --right) {
          struct Process tmp = rows[left];
          rows[left] = rows[right];
          rows[right] = tmp;
        }
      }
      return;
    }
  }
  qsort(rows, (size_t)n, sizeof *rows, compare);
}
void process_view_end(void) {
  if (incomplete) return;
  struct Snapshot old = current;
  current = incoming;
  incoming = old;
  committed = true;
  sort_snapshot();
}
static const struct Snapshot *snapshot(void) { return committed ? &current : &incoming; }
static void memory_text(char *buf, size_t cap, uint64_t kib) {
  if (kib >= 1024 * 1024) snprintf(buf, cap, "%.2f GiB", (double)kib / (1024 * 1024));
  else if (kib >= 1024) snprintf(buf, cap, "%.1f MiB", (double)kib / 1024);
  else snprintf(buf, cap, "%" PRIu64 " KiB", kib);
}
static void cpu_text(char *buf, size_t cap, int cpu) {
  if (cpu < 0) snprintf(buf, cap, "—");
  else snprintf(buf, cap, "%d.%d%%", cpu / 10, cpu % 10);
}
static const char *state_text(char code) {
  switch (code) {
  case 'R': return tr(T_proc_running);
  case 'S': return tr(T_proc_sleep);
  case 'D': return tr(T_proc_wait);
  case 'T': case 't': return tr(T_proc_stopped);
  case 'Z': return tr(T_proc_zombie);
  case 'I': return tr(T_proc_idle);
  default: return tr(T_unknown);
  }
}
static struct ListView process_rows(int left, int right, int h) {
  return list_view((struct ControlRect){left,LIST_Y,right-left-24,h-LIST_Y-FOOT},STEP);
}
static void clamp_first(int n, int h) {
  first = (int)scroll_step((size_t)first,scroll_last((size_t)n,(size_t)process_rows(0,0,h).rows),0);
}
struct ScrollBar process_view_bar(int x, int right, int h) {
  struct ListView list = process_rows(x,right,h);
  return scroll_bar((struct ControlRect){right-22,LIST_Y,22,list.area.h},
                    detail_pid ? 0 : (size_t)snapshot()->count,(size_t)list.rows,(size_t)first);
}
size_t process_view_position(void) { return (size_t)first; }
void process_view_scroll_to(size_t position, int h) {
  if (!detail_pid) {
    const struct Snapshot *s = snapshot();
    size_t last = scroll_last((size_t)s->count,(size_t)process_rows(0,0,h).rows);
    first = (int)(position > last ? last : position);
  }
}
bool process_view_back(void) {
  if (!detail_pid) return false;
  detail_pid = 0;
  return true;
}
struct Columns { int name, cpu, rss, state; bool wide; };
static struct Columns columns(int x, int right) {
  int width = right - x;
  bool wide = width >= 650;
  int end = wide ? right - 120 : right;
  return (struct Columns){x + 75, end - 190, end - 111, end, wide};
}
static void detail_cell(int x, int y, int right, const char *key, const char *value) {
  label(x, y, key, DIM, 1, right);
  label(x, y + 23, value, INK, 1, right);
}
static void draw_process_detail(int x, int right, int h, const struct Process *p) {
  char title[144];
  snprintf(title, sizeof title, "PID %u  %s", detail_pid, p ? p->name : "");
  control_detail_title(x, right - 36, title, true);
  if (!p || !p->state) {
    label(x, 75, tr(p ? T_proc_private : T_proc_gone), DIM, 1, right);
    return;
  }
  int step = (h - 74) / 4;
  if (step > 65) step = 65;
  if (step < 44) step = 44;
  control_card(x, 56, right - x, 4 * step + 12);
  int left = x + 14, mid = x + (right - x) / 2;
  char a[48], b[48];
  snprintf(a, sizeof a, "%u", p->parent);
  detail_cell(left, 67, mid - 5, tr(T_proc_parent), a);
  detail_cell(mid, 67, right - 7, tr(T_proc_state), state_text(p->state));
  cpu_text(a, sizeof a, p->cpu);
  snprintf(b, sizeof b, "%" PRIu64 ":%02" PRIu64 ":%02" PRIu64, p->seconds / 3600, p->seconds / 60 % 60, p->seconds % 60);
  detail_cell(left, 67 + step, mid - 5, "CPU", a);
  detail_cell(mid, 67 + step, right - 7, tr(T_proc_time), b);
  memory_text(a, sizeof a, p->rss);
  memory_text(b, sizeof b, p->virt);
  detail_cell(left, 67 + 2 * step, mid - 5, tr(T_proc_rss), a);
  detail_cell(mid, 67 + 2 * step, right - 7, tr(T_proc_virtual), b);
  snprintf(a, sizeof a, "%u", p->threads);
  snprintf(b, sizeof b, "%d", p->nice);
  detail_cell(left, 67 + 3 * step, mid - 5, tr(T_proc_threads), a);
  detail_cell(mid, 67 + 3 * step, right - 7, "Nice", b);
}
static void heading(int x, int right, const char *name, enum Sort by) {
  label(x, HEAD_Y + 8, name, order == by ? ACCENT : DIM, 1, right - 14);
  if (order == by) linux_icon(descending ? IC_DOWN : IC_UP, right - 19, HEAD_Y + 12, 12, ACCENT, 0);
}
void process_view_draw(int x, int right, int h, bool waiting, const char *error,
                       const struct ScrollBarInput *input) {
  const struct Snapshot *s = snapshot();
  if (detail_pid) {
    const struct Process *p = NULL;
    for (int i = 0; i < s->count; i++)
      if (s->rows[i].pid == detail_pid && s->rows[i].start == detail_start) { p = &s->rows[i]; break; }
    draw_process_detail(x, right, h, p);
  } else {
    label(x, 14, tr(T_monitor_processes), INK, 2, right - 36);
    struct ListView list = process_rows(x,right,h);
    int row_right = x+list.area.w;
    struct Columns c = columns(x,row_right);
    control_row(x,HEAD_Y,list.area.w,32,false);
    heading(x + 8, c.name - 3, "PID", BY_PID);
    label(c.name, HEAD_Y + 8, tr(T_monitor_name), DIM, 1, c.cpu - 4);
    heading(c.cpu, c.rss - 3, "CPU", BY_CPU);
    heading(c.rss, c.state - 3, "MEM", BY_RSS);
    if (c.wide) label(c.state,HEAD_Y+8,tr(T_proc_state),DIM,1,row_right-5);
    clamp_first(s->count, h);
    for (int j = 0; j < list.rows && first + j < s->count; ++j) {
      const struct Process *p = &s->rows[first + j];
      struct ControlRect row = list_view_row(list,j);
      int y = row.y;
      list_view_row_draw(row,false,(first+j)%2!=0);
      char value[42];
      snprintf(value, sizeof value, "%u", p->pid);
      label(x + 8, y + 7, value, INK, 1, c.name - 4);
      label(c.name, y + 7, p->state ? p->name : tr(T_proc_private), INK, 1, c.cpu - 4);
      cpu_text(value, sizeof value, p->cpu);
      label(c.cpu, y + 7, value, INK, 1, c.rss - 4);
      memory_text(value, sizeof value, p->rss);
      label(c.rss, y + 7, p->state ? value : "—", INK, 1, c.state - 4);
      if (c.wide) label(c.state,y+7,state_text(p->state),DIM,1,row_right-5);
    }
    scroll_bar_draw(process_view_bar(x,right,h),input);
    if (!s->count && !*error && !incomplete)
      label(x + 8, LIST_Y + 7, tr(waiting ? T_monitor_loading : T_monitor_no_reading), DIM, 1, right);
    if (s->count) {
      char range[80];
      int end = s->count - first > list.rows ? first+list.rows : s->count;
      snprintf(range, sizeof range, "%d–%d / %d", first + 1, end, s->count);
      label(x, h - 30, range, DIM, 1, x + 165);
    }
  }
  if (*error || incomplete) label(detail_pid ? x : x + 166, h - 30, tr(T_monitor_unavailable), 0xb14a43, 1, right);
  if (waiting) linux_activity(right - 26, 17, ACCENT);
  else linux_icon(IC_RELOAD, right - 26, 17, 21, ACCENT, 0);
}
void process_view_tap(int x, int y, int left, int right, int h) {
  if (detail_pid) {
    if (y < 48 && x < left + 46) process_view_back();
    return;
  }
  const struct Snapshot *s = snapshot();
  struct ListView list = process_rows(left,right,h);
  if (y >= HEAD_Y && y < LIST_Y && x >= left && x < left+list.area.w) {
    struct Columns c = columns(left,left+list.area.w);
    enum Sort next;
    if (x < c.name) next = BY_PID;
    else if (x >= c.cpu && x < c.rss) next = BY_CPU;
    else if (x >= c.rss && x < c.state) next = BY_RSS;
    else return;
    descending = order == next ? !descending : next != BY_PID;
    order = next;
    sort_snapshot();
    first = 0;
  } else {
    clamp_first(s->count,h);
    int line = list_view_hit(list,x,y), i = first+line;
    if (line >= 0 && i < s->count) {
      detail_pid = s->rows[i].pid;
      detail_start = s->rows[i].start;
    }
  }
}
