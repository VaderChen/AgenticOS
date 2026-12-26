#define _GNU_SOURCE
#include "process-view.h"
#include "../ui/control-text.h"
#include "../input/clipboard.h"
#include "../files/files-view.h"
#include "../ui/input-text.h"
#include "monitor-view.h"
#include "strings.h"
#include "../ui/surface.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

struct Process {
  unsigned pid, parent, threads, uid, pgid, sid;
  int sample_index;
  uint64_t start, rss, virt, seconds;
  int64_t rss_change;
  int cpu, nice;
  uint64_t minflt, majflt;
  bool has_uid, has_faults, has_job;
  char state, name[80];
};
struct Snapshot { struct Process *rows; int count, capacity; };
static struct Snapshot current, incoming;
static bool committed, incomplete;
static char process_stamp[16];
static unsigned detail_pid;
static uint64_t detail_start;
enum { PROCESS_HISTORY=42 };
struct ProcessSample { uint64_t rss; int cpu; };
static struct {
  struct ProcessSample samples[PROCESS_HISTORY];
  int next,count;
} process_history;
static const struct Process *detail_process(void);
static void remember_process_sample(const struct Process *process) {
  if (!process || !process->state) return;
  process_history.samples[process_history.next]=(struct ProcessSample){process->rss,process->cpu};
  process_history.next=(process_history.next+1)%PROCESS_HISTORY;
  if (process_history.count<PROCESS_HISTORY) ++process_history.count;
}
static double process_point(int index,bool memory) {
  int pos=(process_history.next+PROCESS_HISTORY-process_history.count+index)%PROCESS_HISTORY;
  const struct ProcessSample *sample=&process_history.samples[pos];
  return memory ? (double)sample->rss : (double)sample->cpu;
}
enum Sort {
  BY_PID, BY_NAME, BY_CPU, BY_RSS, BY_RSS_CHANGE, BY_VIRTUAL, BY_THREADS, BY_STATE, BY_UID,
  BY_CPU_TIME, BY_AGE, BY_MINOR, BY_MAJOR
};
static enum Sort order;
static bool descending;
enum ProcessColumnSet { USAGE_COLUMNS, TIME_COLUMNS, FAULT_COLUMNS, COLUMN_SETS };
static enum ProcessColumnSet column_set;
static const unsigned column_titles[COLUMN_SETS]={T_proc_resource_view,T_proc_time_view,T_proc_fault_view};
static const enum Sort metrics[COLUMN_SETS][4]={
  [USAGE_COLUMNS]={BY_CPU,BY_RSS,BY_RSS_CHANGE,BY_VIRTUAL},
  [TIME_COLUMNS]={BY_CPU_TIME,BY_AGE,BY_CPU,BY_RSS},
  [FAULT_COLUMNS]={BY_MINOR,BY_MAJOR,BY_CPU,BY_RSS},
};
static struct { enum Sort order; bool descending; } saved_sort[COLUMN_SETS]={
  [USAGE_COLUMNS]={BY_PID,false}, [TIME_COLUMNS]={BY_AGE,true}, [FAULT_COLUMNS]={BY_MAJOR,true}
};
static bool received_faults;
static int first;
enum { HEAD_Y = 74, LIST_Y = 106, STEP = 34, FOOT = 38 };
enum ProcessStateFilter {
  PROCESS_ALL, PROCESS_RUNNING, PROCESS_STOPPED, PROCESS_WAITING, PROCESS_ZOMBIE,
  PROCESS_SLEEPING, PROCESS_IDLE, PROCESS_UNKNOWN, PROCESS_FILTERS
};
static const unsigned state_filter_labels[]={
  T_proc_filter_all,T_proc_running,T_proc_stopped,T_proc_wait,T_proc_zombie,
  T_proc_sleep,T_proc_idle,T_unknown,T_proc_tree
};
static enum ProcessStateFilter process_state_group(char code) {
  switch (code) {
  case 'R': return PROCESS_RUNNING;
  case 'T': case 't': return PROCESS_STOPPED;
  case 'D': return PROCESS_WAITING;
  case 'Z': return PROCESS_ZOMBIE;
  case 'S': return PROCESS_SLEEPING;
  case 'I': return PROCESS_IDLE;
  default: return PROCESS_UNKNOWN;
  }
}
static unsigned process_state_ink(enum ProcessStateFilter group) {
  switch (group) {
  case PROCESS_RUNNING: return SUCCESS_INK;
  case PROCESS_STOPPED: case PROCESS_WAITING: return WARNING_INK;
  case PROCESS_ZOMBIE: return DANGER_INK;
  default: return DIM;
  }
}
static struct {
  char text[DESKTOP_EDIT_BYTES], applied[DESKTOP_EDIT_BYTES];
  int *indices;
  int count, capacity, examined;
  enum ProcessStateFilter state;
  int menu_focus;
  bool focused, exhausted, menu;
} filter;
struct ProcessIdentity { unsigned pid; uint64_t start; };
static struct ProcessIdentity list_selection;
static uint64_t list_click;
struct ProcessTreeNode { int parent, child, next; unsigned char visit; bool match, included; };
struct ProcessTreePid { unsigned pid; int index; };
struct ProcessTreeRow { int index, depth; };
static struct {
  struct ProcessTreeNode *nodes;
  struct ProcessTreePid *pids;
  struct ProcessTreeRow *rows;
  struct ProcessIdentity *collapsed, selection;
  int capacity, collapsed_count, collapsed_capacity, root, count, matches, match_index;
  bool enabled, topology_dirty, projection_dirty, failed;
} tree;
enum SignalChoice { SIGNAL_CANCEL, SIGNAL_STOP, SIGNAL_CONTINUE, SIGNAL_TERM, SIGNAL_KILL, SIGNAL_CHOICES };
static const struct {
  const char *command;
  unsigned label, receipt;
  enum Icon icon;
} signal_options[SIGNAL_CHOICES] = {
  [SIGNAL_CANCEL]={NULL,T_cancel_action,0,IC_BACK},
  [SIGNAL_STOP]={"stop",T_proc_signal_stop,T_proc_signal_stop_sent,IC_PAUSE},
  [SIGNAL_CONTINUE]={"cont",T_proc_signal_continue,T_proc_signal_continue_sent,IC_PLAY},
  [SIGNAL_TERM]={"term",T_proc_signal_term,T_proc_signal_term_sent,IC_CLOSE},
  [SIGNAL_KILL]={"kill",T_proc_signal_kill,T_proc_signal_kill_sent,IC_POWER},
};
static int signal_choice = -1;
static enum SignalChoice signal_suspend;
static bool actions_available, suspend_available;
static struct {
  unsigned pid, notice;
  uint64_t start, deadline;
  pid_t child;
  int fd;
  enum SignalChoice choice;
  size_t used;
  char reply[64];
} action = {.fd=-1};
enum ResourcePage {
  RESOURCE_NONE, RESOURCE_FILES, RESOURCE_SOCKETS, RESOURCE_LOCATIONS, RESOURCE_THREADS,
  RESOURCE_RUNTIME, RESOURCE_MEMORY, RESOURCE_TREE_MEMORY, RESOURCE_MAPS, RESOURCE_DELETED_FILES, RESOURCE_GPU,
  RESOURCE_ACTIVITY, RESOURCE_IDENTITY, RESOURCE_CGROUPS, RESOURCE_END,
  RESOURCE_FILE_DETAIL, RESOURCE_OVERVIEW
};
enum LocationSlot { LOC_EXE, LOC_CWD, LOC_COUNT };
enum LocationState { LOC_EMPTY, LOC_OK, LOC_UNREACHABLE, LOC_PERMISSION, LOC_UNAVAILABLE, LOC_IO };
enum LocationAction { LOC_COPY, LOC_OPEN, LOC_ACTIONS };
enum { LOCATION_HEIGHT = 84, LOCATION_STEP = 90 };
struct ProcessLocation { char *path; enum LocationState state; bool text_path; };
enum { RESOURCE_ROWS = 256, RESOURCE_TOP = 100, RESOURCE_STEP = 43, RESOURCE_CELL = 400,
       RESOURCE_TAB_TOP = 52, RESOURCE_TAB_STEP = 42, MEMORY_HEADER = 74, MAP_STEP = 70,
       DELETED_FILE_HEADER = 42, DELETED_FILE_STEP = 65, GPU_STEP = 70, GPU_NARROW_STEP = 104 };
enum MemorySource { MEMORY_NONE, MEMORY_ROLLUP, MEMORY_SMAPS };
enum { MEMORY_RESIDENT, MEMORY_PSS, MEMORY_DETAILS, MEMORY_PRIVATE=MEMORY_DETAILS, MEMORY_SHARED, MEMORY_PEAK_RSS, MEMORY_PEAK_VIRTUAL,
       MEMORY_VIRTUAL_SIZE, MEMORY_LOCKED, MEMORY_PAGE_TABLES, MEMORY_PINNED, MEMORY_DATA,
       MEMORY_STACK, MEMORY_CODE, MEMORY_LIBRARY, MEMORY_STATUS_END };
static const struct { const char *key; unsigned label; } memory_fields[] = {
  {"mem",T_proc_memory_resident}, {"pss",T_proc_memory_pss},
  {"private_rss",T_proc_memory_private_rss}, {"shared_rss",T_proc_memory_shared_rss},
  {"peak_rss",T_proc_memory_peak_rss}, {"peak_virtual",T_proc_memory_peak_virtual},
  {"virtual_size",T_proc_memory_virtual_size}, {"locked",T_proc_memory_locked},
  {"page_tables",T_proc_memory_page_tables}, {"pinned",T_proc_memory_pinned},
  {"virtual_data",T_proc_memory_virtual_data}, {"virtual_stack",T_proc_memory_virtual_stack},
  {"virtual_code",T_proc_memory_virtual_code}, {"virtual_library",T_proc_memory_virtual_library},
  {"private_clean",T_proc_memory_private_clean}, {"private_dirty",T_proc_memory_private_dirty},
  {"shared_clean",T_proc_memory_shared_clean}, {"shared_dirty",T_proc_memory_shared_dirty},
  {"anonymous",T_proc_memory_anonymous}, {"pss_anon",T_proc_memory_pss_anon},
  {"pss_file",T_proc_memory_pss_file}, {"pss_shmem",T_proc_memory_pss_shmem},
  {"swap",T_proc_memory_swap}, {"swap_pss",T_proc_memory_swap_pss},
  {"private_hugetlb",T_proc_memory_private_hugetlb}, {"shared_hugetlb",T_proc_memory_shared_hugetlb},
};
enum { MEMORY_FIELDS = sizeof memory_fields / sizeof *memory_fields };
_Static_assert(MEMORY_FIELDS <= 32,"memory field mask");
struct ProcessMemory {
  enum MemorySource source;
  uint32_t present;
  uint64_t kib[MEMORY_FIELDS];
};
static const struct { const char *key; unsigned label; bool bytes; } activity_fields[] = {
  {NULL,T_proc_activity_storage,false},
  {"read_bytes",T_proc_activity_read,true}, {"write_bytes",T_proc_activity_write,true},
  {"cancelled_write_bytes",T_proc_activity_cancelled,true},
  {NULL,T_proc_activity_syscalls,false},
  {"rchar",T_proc_activity_rchar,true}, {"wchar",T_proc_activity_wchar,true},
  {"syscr",T_proc_activity_syscr,false}, {"syscw",T_proc_activity_syscw,false},
  {NULL,T_proc_activity_faults,false},
  {"minflt",T_proc_activity_minor,false}, {"majflt",T_proc_activity_major,false},
  {"cminflt",T_proc_activity_children_minor,false}, {"cmajflt",T_proc_activity_children_major,false},
};
enum { ACTIVITY_FIELDS = sizeof activity_fields / sizeof *activity_fields };
_Static_assert(ACTIVITY_FIELDS <= 32,"activity field mask");
struct ProcessActivity {
  uint64_t values[ACTIVITY_FIELDS];
  uint32_t present;
  unsigned notice;
  bool received_status;
};
enum CgroupResource {
  CGROUP_V1 = 1, CGROUP_V2, CGROUP_CPU_QUOTA, CGROUP_CPU_THROTTLED,
  CGROUP_MEMORY, CGROUP_MEMORY_LIMIT,
};
struct DeletedFile {
  uint64_t inode, size, allocated;
  unsigned major, minor;
  bool has_allocation;
};
struct DeletedSummary { uint64_t allocated; size_t files; bool incomplete; };
static const unsigned gpu_memory_labels[] = {
  T_proc_gpu_resident, T_proc_gpu_requested, T_proc_gpu_shared, T_proc_gpu_active, T_proc_gpu_purgeable,
};
enum { GPU_MEMORY_FIELDS = sizeof gpu_memory_labels/sizeof *gpu_memory_labels };
struct GpuResource {
  union { uint64_t bytes[GPU_MEMORY_FIELDS], busy_ns; };
  unsigned rate, present;
  bool has_rate, device_only;
};
struct SocketResource {
  uint64_t inode, namespace_id, rx, tx;
  unsigned remote;
  char type[16];
  bool decoded, has_rx, has_tx;
};
struct MemoryMapping {
  uint64_t size, offset, inode;
  unsigned major, minor;
  char rights[5];
};
enum { TREE_RANK = 12, TREE_HEADER = 83, TREE_STEP = 49 };
struct TreeUsage { uint64_t pss, rss, private_rss, swap; };
struct TreeMember {
  unsigned pid, parent, depth;
  uint64_t start;
  struct TreeUsage usage;
  char name[104];
};
struct TreeMemory {
  unsigned sampled, visible, unknown, limited, count;
  uint64_t other;
  struct TreeUsage total;
  struct TreeMember top[TREE_RANK];
};
struct ResourceRow {
  unsigned id;
  char title[RESOURCE_CELL], address[RESOURCE_CELL];
  char kind;
  union {
    struct {
      uint64_t thread_start;
      char thread_state, last_cpu[11], cpu_value[32];
      bool stamped;
    };
    struct DeletedFile deleted;
    struct GpuResource gpu;
    struct SocketResource socket;
    struct MemoryMapping map;
  };
};
enum DescriptorField { FD_ID, FD_TARGET, FD_MODE, FD_POSITION, FD_FLAGS, FD_INODE, FD_MOUNT, FD_FIELDS };
static const unsigned descriptor_labels[FD_FIELDS] = {
  T_proc_socket_descriptor,T_proc_fd_target,T_proc_fd_access,T_proc_fd_offset,
  T_proc_fd_flags,T_files_info_inode,T_proc_fd_mount,
};
struct DescriptorSelection {
  unsigned fd, mode;
  char target[RESOURCE_CELL], target_id[65], position[24], flags[24], inode[24], mount[24];
  bool ready, restore;
};
static struct {
  enum ResourcePage page, choice;
  enum ThreadOrder { THREAD_DEFAULT, THREAD_TOTAL, THREAD_LIVE } thread_order;
  bool available, overview, locations, threads, runtime, memory, tree_memory, maps, deleted_files, gpu, activity, identity, cgroups, socket_details, file_details,
       queued, ended;
  int fd, location_focus;
  pid_t child;
  uint64_t deadline;
  unsigned notice;
  size_t used, count, capacity, first, selected;
  unsigned thread;
  uint64_t thread_start;
  size_t return_offset;
  struct ProcessIdentity restore_thread;
  bool socket_open;
  size_t socket_list_first;
  struct { unsigned fd; uint64_t inode; } restore_socket;
  struct DescriptorSelection descriptor;
  char line[2*PATH_MAX+32];
  struct ResourceRow *rows;
  struct ProcessLocation places[LOC_COUNT];
  struct TreeMemory *family;
  struct ProcessMemory breakdown;
  struct ProcessActivity counters;
  struct DeletedSummary deleted;
  struct {
    char executable[RESOURCE_CELL], affinity[RESOURCE_CELL], file[RESOURCE_CELL];
    char faults[24], shared[24], swap[24];
  } summary;
} resources = {.fd=-1};

static bool overview_page(void) { return resources.page==RESOURCE_NONE || resources.page==RESOURCE_OVERVIEW; }

static const struct ResourceRow *socket_selection(void) {
  if (resources.page != RESOURCE_SOCKETS || !resources.socket_open || resources.selected >= resources.count)
    return NULL;
  return &resources.rows[resources.selected];
}

static void open_socket_resource(size_t index) {
  if (index >= resources.count || !resources.rows[index].socket.inode) return;
  resources.socket_open = true;
  resources.selected = index;
  resources.socket_list_first = resources.first;
  resources.first = 0;
  desktop_invalidate();
}

static void close_resource_stream(void) {
  if (resources.fd >= 0) close(resources.fd);
  resources.fd = -1;
}

static void clear_locations(void) {
  for (int i = 0; i < LOC_COUNT; ++i) {
    free(resources.places[i].path);
    resources.places[i] = (struct ProcessLocation){0};
  }
  resources.location_focus = -1;
}

static void stop_resources(void) {
  close_resource_stream();
  if (resources.child > 0) kill(resources.child,SIGKILL);
  free(resources.family);
  resources.family = NULL;
  free(resources.rows);
  clear_locations();
  resources.rows = NULL;
  resources.used = resources.count = resources.capacity = resources.first = 0;
  resources.queued = resources.ended = false;
  resources.breakdown = (struct ProcessMemory){0};
  resources.counters = (struct ProcessActivity){0};
  resources.deleted = (struct DeletedSummary){0};
  resources.notice = 0;
  resources.page = resources.choice = RESOURCE_NONE;
  memset(&resources.summary,0,sizeof resources.summary);
  resources.selected = SIZE_MAX;
  resources.thread = 0;
  resources.thread_start = 0;
  resources.return_offset = 0;
  resources.restore_thread = (struct ProcessIdentity){0};
  resources.socket_open = false;
  resources.socket_list_first = 0;
  resources.restore_socket.inode = 0;
  resources.descriptor = (struct DescriptorSelection){0};
}

void process_view_end_search(void) {
  if (!filter.focused) return;
  filter.focused = false;
  desktop_discard_input();
}

static void reset_filter_index(void) {
  filter.count = filter.examined = 0;
  filter.exhausted = false;
}

static void free_filter_index(void) {
  free(filter.indices);
  filter.indices = NULL;
  filter.capacity = 0;
  reset_filter_index();
}

static void free_tree_projection(void) {
  free(tree.nodes);
  free(tree.pids);
  free(tree.rows);
  tree.nodes = NULL;
  tree.pids = NULL;
  tree.rows = NULL;
  tree.capacity = tree.count = 0;
  tree.topology_dirty = tree.projection_dirty = true;
  tree.failed = false;
}

void process_view_reset(void) {
  stop_resources();
  resources.available = false;
  resources.overview = false;
  resources.locations = false;
  resources.threads = false;
  resources.thread_order = THREAD_DEFAULT;
  resources.runtime = false;
  resources.memory = false;
  resources.tree_memory = false;
  resources.maps = false;
  resources.deleted_files = false;
  resources.gpu = false;
  resources.activity = false;
  resources.identity = false;
  resources.cgroups = false;
  resources.socket_details = false;
  resources.file_details = false;
  process_view_end_search();
  free_filter_index();
  free_tree_projection();
  tree.selection=list_selection=(struct ProcessIdentity){0};
  filter.text[0] = filter.applied[0] = 0;
  filter.state=PROCESS_ALL;
  filter.menu=false;
  received_faults=false;
  process_stamp[0]=0;
  free(current.rows);
  free(incoming.rows);
  current = incoming = (struct Snapshot){0};
  committed = incomplete = false;
  actions_available = suspend_available = false;
  signal_choice = -1;
  action.notice = 0;
  detail_pid = first = 0;
  process_history.next=process_history.count=0;
}
void process_view_close(void) {
  process_view_reset();
  free(tree.collapsed);
  memset(&tree,0,sizeof tree);
}
bool process_view_begin(void) {
  incoming.count = 0;
  incomplete = false;
  if (!committed) reset_filter_index();
  return !committed;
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
  if (!strncmp(record,"P\tjob\t",6)) {
    const char *s=record+6;
    unsigned pid,pgid,sid;
    uint64_t start;
    if (incoming.count && unsigned_field(&s,'\t',&pid) &&
        decimal(&s,'\t',UINT64_MAX,&start) && unsigned_field(&s,'\t',&pgid) &&
        unsigned_field(&s,'\0',&sid)) {
      struct Process *p=&incoming.rows[incoming.count-1];
      if (p->state && p->pid==pid && p->start==start) {
        p->pgid=pgid;
        p->sid=sid;
        p->has_job=true;
      }
    }
    return true;
  }
  if (!strncmp(record,"P\tfaults\t",9)) {
    const char *s=record+9;
    unsigned pid;
    uint64_t start,minor,major;
    if (incoming.count && unsigned_field(&s,'\t',&pid) &&
        decimal(&s,'\t',UINT64_MAX,&start) && decimal(&s,'\t',UINT64_MAX,&minor) &&
        decimal(&s,'\0',UINT64_MAX,&major)) {
      struct Process *p=&incoming.rows[incoming.count-1];
      if (p->state && p->pid==pid && p->start==start) {
        p->minflt=minor;
        p->majflt=major;
        p->has_faults=true;
        received_faults=true;
      }
    }
    return true;
  }
  if (!strcmp(record,"P\toverview\t1")) {
    resources.overview=true;
    return true;
  }
  if (!strcmp(record,"P\tfile_details\t1")) {
    resources.file_details = true;
    return true;
  }
  if (!strcmp(record,"P\tsocket_details\t1")) {
    resources.socket_details = true;
    return true;
  }
  if (!strcmp(record,"P\tresources\t1")) {
    resources.available = true;
    return true;
  }
  if (!strcmp(record,"P\tlocations\t1")) {
    resources.locations = true;
    return true;
  }
  if (!strcmp(record,"P\tthreads\t1")) {
    resources.threads = true;
    return true;
  }
  if (!strcmp(record,"P\truntime\t1")) {
    resources.runtime = true;
    return true;
  }
  if (!strcmp(record,"P\ttree_memory\t1")) {
    resources.tree_memory = true;
    return true;
  }
  if (!strcmp(record,"P\tmemory\t1")) {
    resources.memory = true;
    return true;
  }
  if (!strcmp(record,"P\tmaps\t1")) {
    resources.maps = true;
    return true;
  }
  if (!strcmp(record,"P\tdeleted_files\t1")) {
    resources.deleted_files = true;
    return true;
  }
  if (!strcmp(record,"P\tgpu\t1")) {
    resources.gpu = true;
    return true;
  }
  if (!strcmp(record,"P\tactivity_counters\t1")) {
    resources.activity = true;
    return true;
  }
  if (!strcmp(record,"P\tidentity\t1")) {
    resources.identity = true;
    return true;
  }
  if (!strcmp(record,"P\tcgroups\t1")) {
    resources.cgroups = true;
    return true;
  }
  if (!strcmp(record,"P\tactions\t1") || !strcmp(record,"P\tactions\t0")) {
    actions_available = record[10] == '1';
    return true;
  }
  if (!strcmp(record,"P\tsuspend\t1")) {
    suspend_available = true;
    return true;
  }
  struct Process p = {.cpu = -1, .rss_change=INT64_MIN};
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
    const char *owner=strchr(s,'\t');
    size_t length=owner ? (size_t)(owner-s) : strlen(s);
    if (owner) { ++owner; p.has_uid=unsigned_field(&owner,'\0',&p.uid); }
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
  p.sample_index = incoming.count;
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
  if (order == BY_RSS_CHANGE) {
    if ((l->rss_change==INT64_MIN)!=(r->rss_change==INT64_MIN)) return l->rss_change==INT64_MIN ? 1 : -1;
    by=(l->rss_change>r->rss_change)-(l->rss_change<r->rss_change);
  }
  if (order == BY_UID) {
    if (l->has_uid!=r->has_uid) return l->has_uid ? -1 : 1;
    if (l->has_uid) by=(l->uid>r->uid)-(l->uid<r->uid);
  }
  if (order == BY_STATE) {
    int left=process_state_group(l->state),right=process_state_group(r->state);
    if ((left==PROCESS_UNKNOWN)!=(right==PROCESS_UNKNOWN)) return left==PROCESS_UNKNOWN ? 1 : -1;
    by=left-right;
  }
  if (order == BY_NAME) by = strcasecmp(l->name,r->name);
  if (order == BY_CPU_TIME) by=(l->seconds>r->seconds)-(l->seconds<r->seconds);
  // 經過時間愈久，啟動刻度愈小。不需在排序比較中重複查詢時鐘。
  if (order == BY_AGE) by=(l->start<r->start)-(l->start>r->start);
  if (order == BY_MINOR || order == BY_MAJOR) {
    if (l->has_faults!=r->has_faults) return l->has_faults ? -1 : 1;
    uint64_t a_count=order==BY_MINOR ? l->minflt : l->majflt;
    uint64_t b_count=order==BY_MINOR ? r->minflt : r->majflt;
    if (l->has_faults) by=(a_count>b_count)-(a_count<b_count);
  }
  if (order == BY_CPU) by = (l->cpu > r->cpu) - (l->cpu < r->cpu);
  if (order == BY_THREADS) by = (l->threads > r->threads) - (l->threads < r->threads);
  if (order == BY_VIRTUAL) by = (l->virt > r->virt) - (l->virt < r->virt);
  if (order == BY_RSS) by = (l->rss > r->rss) - (l->rss < r->rss);
  if (order == BY_PID || !by) {
    int pid = (l->pid > r->pid) - (l->pid < r->pid);
    if (order != BY_PID) return pid;
    by = pid;
  }
  return descending ? -by : by;
}
static void sort_snapshot(void) {
  reset_filter_index();
  tree.topology_dirty = tree.projection_dirty = true;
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
struct ProcessBounds {
  uint64_t lower, upper;
  bool has_lower, has_upper;
};
static bool within_bounds(struct ProcessBounds bounds,uint64_t value) {
  return (!bounds.has_lower || value>=bounds.lower) &&
         (!bounds.has_upper || value<=bounds.upper);
}
struct ProcessFilter {
  const char *text, *suffix;
  unsigned uid, ids[16], id_count;
  struct ProcessBounds cpu, rss, threads, virt, time, age, nice, minflt, majflt;
  uint64_t boot_ticks, hz;
  bool resources;
  bool by_uid, numeric, parent, group, session, invalid;
};
static bool process_clock(uint64_t *boot_ticks,uint64_t *hz) {
  struct timespec boot;
  long ticks=sysconf(_SC_CLK_TCK);
  if (ticks<=0 || clock_gettime(CLOCK_BOOTTIME,&boot) || boot.tv_sec<0) return false;
  *hz=(uint64_t)ticks;
  *boot_ticks=(uint64_t)boot.tv_sec * *hz + (uint64_t)boot.tv_nsec * *hz / 1000000000;
  return true;
}
// 每次查詢只換算一次。比較時直接使用取樣值的單位。
static bool process_threshold(const char **cursor,const struct ProcessFilter *q,
                              const struct ProcessBounds *field,uint64_t *out) {
  // Nice 的 -20 至 19 平移到 0 至 39，沿用無號上下限。
  if (field==&q->nice) {
    const char *digits=*cursor;
    bool negative=*digits=='-';
    if (negative || *digits=='+') digits++;
    const char *end=digits+strspn(digits,"0123456789");
    uint64_t magnitude;
    if ((*end && *end!=' ') || !decimal(&digits,*end,negative ? 20 : 19,&magnitude)) return false;
    *cursor=end;
    *out=negative ? 20-magnitude : 20+magnitude;
    return true;
  }
  const char *start=*cursor, *unit=start+strspn(start,"0123456789");
  uint64_t value,scale=1;
  bool faults=field==&q->minflt || field==&q->majflt;
  if (!decimal(&start,*unit,faults ? UINT64_MAX : UINT_MAX,&value)) return false;
  size_t n=strcspn(unit," ");
  if (field==&q->cpu) {
    if (n && (n!=1 || *unit!='%')) return false;
    scale=10;
  } else if (field==&q->rss || field==&q->virt) {
    if (!n) scale=1024;
    else if (n!=3) return false;
    else if (!strncasecmp(unit,"KiB",3)) scale=1;
    else if (!strncasecmp(unit,"MiB",3)) scale=1024;
    else if (!strncasecmp(unit,"GiB",3)) scale=1ULL<<20;
    else if (!strncasecmp(unit,"TiB",3)) scale=1ULL<<30;
    else return false;
  } else if (n && (field==&q->time || field==&q->age)) {
    if (n!=1) return false;
    switch (*unit) {
      case 's': case 'S': break;
      case 'm': case 'M': scale=60; break;
      case 'h': case 'H': scale=3600; break;
      case 'd': case 'D': scale=86400; break;
      default: return false;
    }
  } else if (n) return false;
  *cursor=unit+n;
  *out=value*scale;
  return true;
}
static struct ProcessFilter process_filter(void) {
  struct ProcessFilter query = {.text=filter.text};
  const char *text = query.text;
  if (!strncasecmp(text,"uid:",4)) {
    query.by_uid=true;
    text+=4;
    if (!unsigned_field(&text,' ',&query.uid) && !unsigned_field(&text,'\0',&query.uid)) {
      query.invalid=true;
      return query;
    }
    while (*text==' ') ++text;
    query.text=text;
  }
  query.suffix=text;
  for (;;) {
    size_t n=strcspn(text,"<> ");
    if ((text[n]!='<' && text[n]!='>') || text[n+1]!='=') break;
    struct ProcessBounds *bounds;
    if (n==3 && !strncasecmp(text,"cpu",n)) bounds=&query.cpu;
    else if (n==3 && !strncasecmp(text,"age",n)) bounds=&query.age;
    else if (n==3 && !strncasecmp(text,"rss",n)) bounds=&query.rss;
    else if (n==4 && !strncasecmp(text,"nice",n)) bounds=&query.nice;
    else if (n==6 && !strncasecmp(text,"minflt",n)) bounds=&query.minflt;
    else if (n==6 && !strncasecmp(text,"majflt",n)) bounds=&query.majflt;
    else if (n==4 && !strncasecmp(text,"virt",n)) bounds=&query.virt;
    else if (n==4 && !strncasecmp(text,"time",n)) bounds=&query.time;
    else if (n==7 && !strncasecmp(text,"threads",n)) bounds=&query.threads;
    else break;
    bool upper=text[n]=='<';
    uint64_t *value=upper ? &bounds->upper : &bounds->lower;
    bool *seen=upper ? &bounds->has_upper : &bounds->has_lower;
    text+=n+2;
    if (*seen || !process_threshold(&text,&query,bounds,value)) {
      query.invalid=true;
      return query;
    }
    *seen=true;
    query.resources=true;
    if (bounds->has_lower && bounds->has_upper && bounds->lower>bounds->upper) {
      query.invalid=true;
      return query;
    }
    while (*text==' ') ++text;
  }
  if ((query.age.has_lower || query.age.has_upper) && !process_clock(&query.boot_ticks,&query.hz)) {
    query.invalid=true;
    return query;
  }
  query.text=text;
  if (!strncasecmp(text,"name:",5)) {
    query.text=text+5;
    query.invalid=!*query.text;
    return query;
  }
  query.parent=!strncasecmp(text,"ppid:",5);
  query.group=!strncasecmp(text,"pgid:",5);
  query.session=!strncasecmp(text,"sid:",4);
  bool explicit_id=query.parent || query.group || query.session || !strncasecmp(text,"pid:",4);
  if (explicit_id) text+=query.parent || query.group ? 5 : 4;
  if (explicit_id || (*text && !text[strspn(text,"0123456789")])) {
    for (;;) {
      if (query.id_count == sizeof query.ids / sizeof *query.ids) {
        query.invalid=true;
        break;
      }
      unsigned *id=&query.ids[query.id_count++];
      if (unsigned_field(&text,'\0',id)) {
        query.numeric=true;
        break;
      }
      if (!unsigned_field(&text,',',id)) {
        query.invalid=true;
        break;
      }
    }
  }
  return query;
}

static bool matches_search(const struct Process *p,struct ProcessFilter query) {
  if (query.invalid || (query.by_uid && (!p->has_uid || p->uid!=query.uid))) return false;
  if (query.resources) {
    if (!p->state) return false;
    if (query.hz && (p->start>query.boot_ticks ||
        !within_bounds(query.age,(query.boot_ticks-p->start)/query.hz))) return false;
    if ((query.cpu.has_lower || query.cpu.has_upper) &&
        (p->cpu<0 || !within_bounds(query.cpu,(unsigned)p->cpu))) return false;
    if ((query.rss.has_lower || query.rss.has_upper) &&
        (p->rss==UINT64_MAX || !within_bounds(query.rss,p->rss))) return false;
    if ((query.minflt.has_lower || query.minflt.has_upper || query.majflt.has_lower || query.majflt.has_upper) &&
        (!p->has_faults || !within_bounds(query.minflt,p->minflt) || !within_bounds(query.majflt,p->majflt))) return false;
    if ((query.nice.has_lower || query.nice.has_upper) &&
        (p->nice < -20 || p->nice > 19 || !within_bounds(query.nice,(uint64_t)(p->nice+20)))) return false;
    if (!within_bounds(query.virt,p->virt) || !within_bounds(query.time,p->seconds) ||
        !within_bounds(query.threads,p->threads)) return false;
  }
  if (!*query.text) return true;
  if (!query.numeric) return p->state && strcasestr(p->name,query.text);
  if ((query.group || query.session) && !p->has_job) return false;
  if (query.parent && !p->state) return false;
  unsigned id=query.group ? p->pgid : query.session ? p->sid : query.parent ? p->parent : p->pid;
  for (unsigned i=0;i<query.id_count;i++) if (query.ids[i]==id) return true;
  return false;
}
static bool process_matches(const struct Process *p,struct ProcessFilter query) {
  return (filter.state==PROCESS_ALL || process_state_group(p->state)==filter.state) && matches_search(p,query);
}
static bool process_filtered(void) { return *filter.text || filter.state!=PROCESS_ALL; }

static bool refresh_in_same_order(void) {
  if (!committed || current.count != incoming.count ||
      (order == BY_PID && !tree.enabled && !*filter.text && filter.state==PROCESS_ALL)) return false;
  if (current.count > 1) {
    int first_index = current.rows[0].sample_index;
    int last_index = current.rows[current.count-1].sample_index;
    if (compare(&incoming.rows[first_index],&incoming.rows[last_index]) > 0) return false;
  }
  const struct Process *previous = NULL;
  struct ProcessFilter query=process_filter();
  // 即使程序樣本完全相同，經過時間也可能跨越門檻。
  bool membership_changed=query.age.has_lower || query.age.has_upper;
  bool dynamic=query.by_uid || query.resources || filter.state!=PROCESS_ALL;
  for (int i = 0; i < current.count; ++i) {
    const struct Process *row = &current.rows[i];
    const struct Process *next = &incoming.rows[row->sample_index];
    if (next->pid != row->pid || next->start != row->start || next->parent != row->parent ||
        (next->state == 0) != (row->state == 0) || strcmp(next->name,row->name) ||
        (previous && compare(previous,next) > 0)) return false;
    if (dynamic && !membership_changed && process_matches(next,query)!=process_matches(row,query))
      membership_changed=true;
    previous = next;
  }
  /* PID 排列與親子關係未變時，只有跨越篩選條件才重建索引。 */
  if (membership_changed) {
    reset_filter_index();
    tree.projection_dirty=true;
  }
  for (int i = 0; i < current.count; ++i)
    current.rows[i] = incoming.rows[current.rows[i].sample_index];
  return true;
}

static void trim_snapshots(void) {
  if (incoming.capacity > 64 && current.count <= incoming.capacity/4) {
    free(incoming.rows);
    incoming = (struct Snapshot){0};
  }
  if (current.capacity > 64 && current.count <= current.capacity/4) {
    int capacity = current.count > 32 ? current.count*2 : 64;
    struct Process *rows = realloc(current.rows,(size_t)capacity*sizeof *rows);
    if (rows) {
      current.rows = rows;
      current.capacity = capacity;
    }
  }
}

static int process_pid_order(const void *a,const void *b) {
  const struct Process *l=a,*r=b;
  return (l->pid>r->pid)-(l->pid<r->pid);
}

/* 沿用完整樣本，正常更新只需依原始列號配對。程序新增、消失或換位時
   以 PID 在新樣本定位，再比啟動時間。缺少前次讀數時不能顯示零增減。 */
static void process_memory_changes(void) {
  if (!committed || !incoming.count) return;
  struct Process *rows=incoming.rows;
  for (int i=1;i<incoming.count;++i) {
    if (rows[i-1].pid<=rows[i].pid) continue;
    qsort(rows,(size_t)incoming.count,sizeof *rows,process_pid_order);
    for (int j=0;j<incoming.count;++j) rows[j].sample_index=j;
    break;
  }
  for (int i=0;i<current.count;++i) {
    const struct Process *old=&current.rows[i];
    if (!old->state || old->rss>INT64_MAX) continue;
    int pos=old->sample_index;
    struct Process *p=pos>=0 && pos<incoming.count && rows[pos].pid==old->pid
        ? &rows[pos] : bsearch(old,rows,(size_t)incoming.count,sizeof *rows,process_pid_order);
    if (p && p->state && p->start==old->start && p->rss<=INT64_MAX)
      p->rss_change=(int64_t)p->rss-(int64_t)old->rss;
  }
}

void process_view_end(void) {
  if (incomplete) return;
  time_t now=time(NULL);
  struct tm local;
  if (localtime_r(&now,&local)) strftime(process_stamp,sizeof process_stamp,"%H:%M:%S",&local);
  process_memory_changes();
  if (refresh_in_same_order()) {
    remember_process_sample(detail_process());
    trim_snapshots();
    return;
  }
  struct Snapshot old = current;
  current = incoming;
  incoming = old;
  committed = true;
  sort_snapshot();
  remember_process_sample(detail_process());
  trim_snapshots();
}
static const struct Snapshot *snapshot(void) { return committed ? &current : &incoming; }

static int compare_tree_pid(const void *a,const void *b) {
  const struct ProcessTreePid *l = a, *r = b;
  return (l->pid > r->pid) - (l->pid < r->pid);
}

static int tree_pid_index(unsigned pid) {
  struct ProcessTreePid key = {.pid=pid};
  const struct ProcessTreePid *found = bsearch(&key,tree.pids,(size_t)current.count,sizeof *tree.pids,compare_tree_pid);
  return found ? found->index : -1;
}

static int collapse_position(unsigned pid) {
  int left = 0, right = tree.collapsed_count;
  while (left < right) {
    int middle = left+(right-left)/2;
    if (tree.collapsed[middle].pid < pid) left = middle+1;
    else right = middle;
  }
  return left;
}

static bool same_process(struct ProcessIdentity key,const struct Process *p) {
  return key.pid == p->pid && key.start == p->start;
}

static bool tree_collapsed(const struct Process *p) {
  int index = collapse_position(p->pid);
  return index < tree.collapsed_count && same_process(tree.collapsed[index],p);
}

static bool reserve_tree(int n) {
  if (n <= tree.capacity) return true;
  int capacity = tree.capacity && tree.capacity <= INT_MAX/2 ? tree.capacity*2 : 64;
  if (capacity < n) capacity = n;
  struct ProcessTreeNode *nodes = malloc((size_t)capacity*sizeof *nodes);
  struct ProcessTreePid *pids = malloc((size_t)capacity*sizeof *pids);
  struct ProcessTreeRow *rows = malloc((size_t)capacity*sizeof *rows);
  if (!nodes || !pids || !rows) {
    free(nodes);
    free(pids);
    free(rows);
    return false;
  }
  free_tree_projection();
  tree.nodes = nodes;
  tree.pids = pids;
  tree.rows = rows;
  tree.capacity = capacity;
  return true;
}

static bool link_processes(void) {
  int n = current.count;
  if (!reserve_tree(n)) return false;
  tree.root = -1;
  for (int i = 0; i < n; i++) {
    int index = order == BY_PID && descending ? n-1-i : i;
    tree.pids[i] = (struct ProcessTreePid){current.rows[index].pid,index};
  }
  if (order != BY_PID && n > 1) qsort(tree.pids,(size_t)n,sizeof *tree.pids,compare_tree_pid);
  for (int i = 0; i < n; i++) {
    const struct Process *p = &current.rows[i];
    int parent = p->state && p->parent && p->parent != p->pid ? tree_pid_index(p->parent) : -1;
    if (parent >= 0 && (!current.rows[parent].state || current.rows[parent].start > p->start)) parent = -1;
    tree.nodes[i] = (struct ProcessTreeNode){.parent=parent,.child=-1,.next=-1};
  }
  /* 跨程序取樣可能正好遇到重新歸屬。即使觀察到循環，每個 PID 也只顯示一次。 */
  for (int i = 0; i < n; i++) {
    int node = i;
    while (node >= 0 && !tree.nodes[node].visit) {
      tree.nodes[node].visit = 1;
      node = tree.nodes[node].parent;
    }
    int cycle = node >= 0 && tree.nodes[node].visit == 1 ? node : -1;
    for (node = i; node >= 0 && tree.nodes[node].visit == 1; node = tree.nodes[node].parent)
      tree.nodes[node].visit = 2;
    if (cycle >= 0) tree.nodes[cycle].parent = -1;
  }
  for (int i = n-1; i >= 0; i--) {
    int parent = tree.nodes[i].parent;
    int *head = parent >= 0 ? &tree.nodes[parent].child : &tree.root;
    tree.nodes[i].next = *head;
    *head = i;
  }
  int kept = 0;
  for (int i = 0; i < tree.collapsed_count && n > 0; i++) {
    int node = tree_pid_index(tree.collapsed[i].pid);
    if (node >= 0 && same_process(tree.collapsed[i],&current.rows[node]))
      tree.collapsed[kept++] = tree.collapsed[i];
  }
  tree.collapsed_count = kept;
  return true;
}

static void project_tree(void) {
  tree.count = tree.matches = 0;
  bool searching = process_filtered();
  if (searching) {
    struct ProcessFilter query = process_filter();
    for (int i = 0; i < current.count; i++) tree.nodes[i].included = tree.nodes[i].match = false;
    for (int i = 0; i < current.count; i++) {
      if (!process_matches(&current.rows[i],query)) continue;
      tree.nodes[i].match = true;
      tree.match_index = i;
      ++tree.matches;
      for (int node = i; node >= 0 && !tree.nodes[node].included; node = tree.nodes[node].parent)
        tree.nodes[node].included = true;
    }
  }
  for (int node = tree.root, depth = 0; node >= 0;) {
    const struct ProcessTreeNode *link = &tree.nodes[node];
    if (!searching || link->included) {
      tree.rows[tree.count++] = (struct ProcessTreeRow){node,depth};
      if (link->child >= 0 && (searching || !tree_collapsed(&current.rows[node]))) {
        node = link->child;
        ++depth;
        continue;
      }
    }
    while (node >= 0 && tree.nodes[node].next < 0) {
      node = tree.nodes[node].parent;
      --depth;
    }
    if (node >= 0) node = tree.nodes[node].next;
  }
}

static bool tree_ready(void) { return tree.enabled && committed && !tree.failed; }

/* 搜尋只保存符合的列索引。第一次讀取快照時，可隨資料到達追加結果。 */
static int visible_processes(void) {
  const struct Snapshot *s = snapshot();
  if (strcmp(filter.text, filter.applied)) {
    strcpy(filter.applied, filter.text);
    first = 0;
    tree.selection=list_selection=(struct ProcessIdentity){0};
    tree.projection_dirty = true;
    if (process_filtered()) reset_filter_index();
    else free_filter_index();
  }
  if (tree.enabled && committed) {
    if (tree.topology_dirty) {
      tree.failed = !link_processes();
      tree.topology_dirty = false;
    }
    if (tree_ready()) {
      if (tree.projection_dirty) {
        project_tree();
        tree.projection_dirty = false;
      }
      return tree.count;
    }
  }
  if (!process_filtered()) return s->count;
  if (filter.examined >= s->count || filter.exhausted) return filter.count;
  struct ProcessFilter query = process_filter();
  while (filter.examined < s->count && !filter.exhausted) {
    int i = filter.examined++;
    const struct Process *p = &s->rows[i];
    if (!process_matches(p,query)) continue;
    if (filter.count == filter.capacity) {
      int cap = filter.capacity ? (filter.capacity > INT_MAX/2 ? INT_MAX : filter.capacity*2) : 32;
      int *indices = (size_t)cap <= SIZE_MAX/sizeof *indices ?
                      realloc(filter.indices, (size_t)cap*sizeof *indices) : NULL;
      if (!indices) { filter.exhausted = true; break; }
      filter.indices = indices;
      filter.capacity = cap;
    }
    filter.indices[filter.count++] = i;
  }
  return filter.count;
}

static const struct Process *visible_process(int index) {
  if (tree_ready()) return &current.rows[tree.rows[index].index];
  return &snapshot()->rows[process_filtered() ? filter.indices[index] : index];
}

static void toggle_tree_view(void) {
  process_view_end_search();
  tree.enabled = !tree.enabled;
  if (!tree.enabled) free_tree_projection();
  else free_filter_index();
  tree.selection=list_selection=(struct ProcessIdentity){0};
  list_click=0;
  first = 0;
  desktop_invalidate();
}

static void toggle_branch(const struct Process *p) {
  int index = collapse_position(p->pid);
  if (index < tree.collapsed_count && same_process(tree.collapsed[index],p)) {
    --tree.collapsed_count;
    memmove(tree.collapsed+index,tree.collapsed+index+1,(size_t)(tree.collapsed_count-index)*sizeof *tree.collapsed);
  } else {
    if (tree.collapsed_count == tree.collapsed_capacity) {
      if (tree.collapsed_capacity > INT_MAX/2) return;
      int capacity = tree.collapsed_capacity ? 2*tree.collapsed_capacity : 16;
      struct ProcessIdentity *grown = realloc(tree.collapsed,(size_t)capacity*sizeof *grown);
      if (!grown) return;
      tree.collapsed = grown;
      tree.collapsed_capacity = capacity;
    }
    memmove(tree.collapsed+index+1,tree.collapsed+index,(size_t)(tree.collapsed_count-index)*sizeof *tree.collapsed);
    tree.collapsed[index] = (struct ProcessIdentity){p->pid,p->start};
    ++tree.collapsed_count;
  }
  tree.projection_dirty = true;
  desktop_invalidate();
}

char *process_view_search_editor(void) {
  return filter.focused && !detail_pid ? filter.text : NULL;
}

void process_view_find(void) {
  if (detail_pid) return;
  filter.menu=false;
  filter.focused = true;
  input_caret_reset();
  desktop_invalidate();
}

static struct ControlRect search_field(int left, int right) {
  int end=right-125;
  int width=right-left>=560 ? (right-left-250)/2 : right-left-178;
  if (width<60) width=60;
  if (width > 250) width = 250;
  return (struct ControlRect){end-width,23,width,31};
}

static struct ControlRect process_filter_button(int left,int right) {
  struct ControlRect search = search_field(left,right);
  int width=right-left>=560 ? 86 : 38;
  return (struct ControlRect){search.x-width-7,search.y,width,search.h};
}
static struct ControlRect process_end_button(int right) { return (struct ControlRect){right-83,23,83,31}; }
static struct ControlRect process_refresh_button(int right) { return (struct ControlRect){right-119,23,30,31}; }
static struct ControlRect process_filter_popup(int left,int right,int h) {
  struct ControlRect trigger=process_filter_button(left,right);
  int y=trigger.y+trigger.h+4,step=(h-y-16)/(PROCESS_FILTERS+1);
  if (step>32) step=32;
  if (step<1) step=1;
  return (struct ControlRect){trigger.x,y,218,(PROCESS_FILTERS+1)*step+12};
}
static struct ControlRect process_filter_row(struct ControlRect popup,int index) {
  int step=(popup.h-12)/(PROCESS_FILTERS+1);
  return (struct ControlRect){popup.x+4,popup.y+4+step*index+(index==PROCESS_FILTERS ? 4 : 0),popup.w-8,step};
}

static struct ControlRect clear_search_button(struct ControlRect field) {
  return control_search_clear_box(field);
}

bool process_view_focus_search(int x, int y, int left, int right) {
  if (detail_pid || filter.menu || !control_contains(search_field(left,right),x,y)) return false;
  process_view_find();
  return true;
}

static const struct Process *detail_process(void) {
  if (!detail_pid) return NULL;
  const struct Snapshot *s = snapshot();
  for (int i = 0; i < s->count; ++i)
    if (s->rows[i].pid == detail_pid && s->rows[i].start == detail_start) return &s->rows[i];
  return NULL;
}
/* 只從畫面使用的篩選結果找回選取項目，避免操作已收合或被篩掉的程序。 */
static int selected_row_index(int count) {
  struct ProcessIdentity id=tree_ready() ? tree.selection : list_selection;
  if (id.pid) for (int i=0;i<count;++i)
    if (same_process(id,visible_process(i))) return i;
  return -1;
}
static const struct Process *selected_list_process(void) {
  int index=selected_row_index(visible_processes());
  return index<0 ? NULL : visible_process(index);
}
static bool can_inspect(const struct Process *p) {
  return resources.available && p && p->state;
}

static bool has_resource_tab(enum ResourcePage page) {
  return page == RESOURCE_FILES || page == RESOURCE_SOCKETS ||
         (page == RESOURCE_LOCATIONS && resources.locations) ||
         (page == RESOURCE_THREADS && resources.threads) ||
         (page == RESOURCE_RUNTIME && resources.runtime) ||
         (page == RESOURCE_MEMORY && resources.memory) ||
         (page == RESOURCE_TREE_MEMORY && resources.tree_memory) ||
         (page == RESOURCE_MAPS && resources.maps) ||
         (page == RESOURCE_DELETED_FILES && resources.deleted_files) ||
         (page == RESOURCE_GPU && resources.gpu) ||
         (page == RESOURCE_ACTIVITY && resources.activity) ||
         (page == RESOURCE_IDENTITY && resources.identity) ||
         (page == RESOURCE_CGROUPS && resources.cgroups);
}

static const struct { unsigned name, short_name; enum Icon icon; } resource_labels[] = {
  [RESOURCE_FILES] = {T_proc_resource_files,T_proc_resource_files_short,IC_FILE},
  [RESOURCE_SOCKETS] = {T_proc_resource_sockets,0,IC_CABLE},
  [RESOURCE_LOCATIONS] = {T_proc_resource_locations,0,IC_FOLDER},
  [RESOURCE_THREADS] = {T_proc_threads,0,IC_TREE},
  [RESOURCE_RUNTIME] = {T_proc_runtime,T_proc_runtime_short,IC_SETTINGS},
  [RESOURCE_MEMORY] = {T_monitor_memory,0,IC_USAGE},
  [RESOURCE_TREE_MEMORY] = {T_proc_family,T_proc_family_short,IC_TREE},
  [RESOURCE_MAPS] = {T_proc_maps,T_proc_maps_short,IC_TREE},
  [RESOURCE_DELETED_FILES] = {T_proc_deleted_files,T_proc_deleted_short,IC_DELETE},
  [RESOURCE_GPU] = {T_proc_gpu,0,IC_DISPLAY},
  [RESOURCE_ACTIVITY] = {T_proc_activity,T_proc_activity_short,IC_DISK},
  [RESOURCE_IDENTITY] = {T_proc_identity,T_proc_identity_short,IC_LOCK},
  [RESOURCE_CGROUPS] = {T_proc_cgroups,T_proc_cgroups_short,IC_TREE},
};
struct ResourceTabs { int columns, body, width[RESOURCE_END-1]; };

static struct ResourceTabs resource_tabs(int width) {
  int count = 0, captions[RESOURCE_END-1];
  for (enum ResourcePage page = RESOURCE_FILES; page < RESOURCE_END; ++page) {
    if (!has_resource_tab(page)) continue;
    unsigned caption = resource_labels[page].short_name;
    captions[count++] = text_width(tr(caption ? caption : resource_labels[page].name))+10;
  }
  for (int columns = count; columns > 0; --columns) {
    struct ResourceTabs tabs = {.columns=columns,
      .body=RESOURCE_TOP+((count-1)/columns)*RESOURCE_TAB_STEP};
    int spare = width-8*(columns-1);
    for (int i = 0; i < count; ++i) {
      int *column = &tabs.width[i%columns];
      if (captions[i] > *column) {
        spare -= captions[i]-*column;
        *column = captions[i];
      }
    }
    if (spare < 0 && columns > 1) continue;
    for (int i = 0; i < columns; ++i) {
      int target = tabs.width[i]+spare/columns;
      tabs.width[i] = target > 170 ? 170 : target;
    }
    return tabs;
  }
  return (struct ResourceTabs){.columns=1,.body=RESOURCE_TOP};
}

static enum ResourcePage adjacent_resource(enum ResourcePage page,bool reverse) {
  if (page == RESOURCE_FILE_DETAIL) page = RESOURCE_FILES;
  do {
    if (reverse) page = page <= RESOURCE_FILES ? RESOURCE_END-1 : page-1;
    else page = page == RESOURCE_END-1 ? RESOURCE_FILES : page+1;
  } while (!has_resource_tab(page));
  return page;
}

static void start_resources(void) {
  resources.queued = false;
  const struct Process *process=detail_process();
  if (resources.page==RESOURCE_OVERVIEW ? !process || !process->state : !can_inspect(process)) {
    resources.notice = T_proc_gone;
    return;
  }
  char pid[16], start[24], tid[16], ticks[24];
  snprintf(pid,sizeof pid,"%u",detail_pid);
  snprintf(start,sizeof start,"%" PRIu64,detail_start);
  static char *const modes[] = {
    [RESOURCE_FILES]="files", [RESOURCE_SOCKETS]="sockets",
    [RESOURCE_LOCATIONS]="locations", [RESOURCE_THREADS]="threads", [RESOURCE_RUNTIME]="runtime",
    [RESOURCE_MEMORY]="memory", [RESOURCE_TREE_MEMORY]="tree-memory", [RESOURCE_MAPS]="maps", [RESOURCE_DELETED_FILES]="deleted-files", [RESOURCE_GPU]="gpu",
    [RESOURCE_ACTIVITY]="activity-counters",
    [RESOURCE_IDENTITY]="identity",
    [RESOURCE_CGROUPS]="cgroups",
    [RESOURCE_FILE_DETAIL]="file-detail",
    [RESOURCE_OVERVIEW]="overview",
  };
  char *mode = resources.page == RESOURCE_THREADS && resources.runtime ?
               (resources.thread_order == THREAD_LIVE ? "threads-live" :
                resources.thread_order == THREAD_TOTAL ? "threads-cpu" : "threads-stamped") :
               resources.page == RESOURCE_FILES && resources.file_details ? "files-stamped" :
               resources.page == RESOURCE_SOCKETS && resources.socket_details ? "sockets-detail" : modes[resources.page];
  char *args[] = {"agenticos-monitor","process-resources",pid,start,mode,"--ui",NULL,NULL,NULL,NULL,NULL};
  if (resources.thread) {
    snprintf(tid,sizeof tid,"%u",resources.thread);
    snprintf(ticks,sizeof ticks,"%" PRIu64,resources.thread_start);
    args[6] = tid;
    args[7] = ticks;
  } else if (resources.page == RESOURCE_FILE_DETAIL) {
    snprintf(tid,sizeof tid,"%u",resources.descriptor.fd);
    args[6] = tid;
    args[7] = resources.descriptor.target_id;
    args[8] = resources.descriptor.inode;
    args[9] = resources.descriptor.mount;
  }
  pid_t child = monitor_start_cli(args,&resources.fd);
  if (child < 0) {
    resources.notice = T_monitor_unavailable;
    return;
  }
  resources.child = child;
  resources.deadline = hal.millis()+8000;
  shutdown(resources.fd,SHUT_WR);
  if (fcntl(resources.fd,F_SETFL,O_NONBLOCK)<0) close_resource_stream();
}

static void queue_resources(void) {
  if (resources.child > 0) resources.queued = true;
  else start_resources();
  desktop_invalidate();
}
static void open_resource_target(enum ResourcePage page,unsigned tid,uint64_t start) {
  stop_resources();
  resources.page = page;
  resources.thread = tid;
  resources.thread_start = start;
  queue_resources();
}
static void open_resources(enum ResourcePage page) {
  open_resource_target(page,0,0);
}
static void request_descriptor(struct DescriptorSelection selection,size_t offset) {
  stop_resources();
  resources.page = RESOURCE_FILE_DETAIL;
  resources.descriptor = selection;
  resources.descriptor.ready = false;
  resources.return_offset = offset;
  queue_resources();
}

bool process_view_reload_resources(void) {
  if (resources.page == RESOURCE_NONE) return false;
  if (resources.page == RESOURCE_FILE_DETAIL) {
    request_descriptor(resources.descriptor,resources.return_offset);
    return true;
  }
  size_t offset = resources.return_offset;
  const struct ResourceRow *socket = socket_selection();
  unsigned fd = socket ? socket->id : 0;
  uint64_t inode = socket ? socket->socket.inode : 0;
  if (socket) offset = resources.selected >= resources.socket_list_first ?
                       resources.selected-resources.socket_list_first : 0;
  open_resource_target(resources.page,resources.thread,resources.thread_start);
  resources.return_offset = offset;
  resources.restore_socket.fd = fd;
  resources.restore_socket.inode = inode;
  return true;
}

int process_view_resources_fd(void) { return resources.fd; }
bool process_view_resources_pending(void) { return resources.child > 0; }

static unsigned hex_digit(unsigned char c) {
  if (c >= '0' && c <= '9') return c-'0';
  return c >= 'a' && c <= 'f' ? c-'a'+10 : 16;
}

static bool location_record(char *line) {
  char *name = line+2, *state = strchr(name,'\t');
  if (!state) return false;
  *state++ = 0;
  char *encoded = strchr(state,'\t');
  if (!encoded) return false;
  *encoded++ = 0;
  int slot = !strcmp(name,"exe") ? LOC_EXE : !strcmp(name,"cwd") ? LOC_CWD : -1;
  if (slot < 0 || resources.places[slot].state) return false;
  static const char *const states[] = {
    [LOC_OK]="ok", [LOC_UNREACHABLE]="unreachable", [LOC_PERMISSION]="permission",
    [LOC_UNAVAILABLE]="unavailable", [LOC_IO]="io",
  };
  enum LocationState status = LOC_EMPTY;
  for (int i = LOC_OK; i <= LOC_IO; ++i)
    if (!strcmp(state,states[i])) { status = (enum LocationState)i; break; }
  size_t length = strlen(encoded);
  if (!status || length%2 || length/2 >= PATH_MAX ||
      ((status == LOC_OK || status == LOC_UNREACHABLE) != (length != 0))) return false;
  char *path = length ? malloc(length/2+1) : NULL;
  if (length && !path) return false;
  bool text_path = false;
  if (path) {
    bool printable = true;
    for (size_t i = 0; i < length; i+=2) {
      unsigned high = hex_digit(encoded[i]), low = hex_digit(encoded[i+1]);
      unsigned byte = high*16+low;
      if (high >= 16 || low >= 16 || !byte) { free(path); return false; }
      if (byte < 32 || byte == 127) printable = false;
      path[i/2] = (char)byte;
    }
    path[length/2] = 0;
    if (status == LOC_OK && *path != '/') { free(path); return false; }
    char checked[PATH_MAX] = "";
    clipboard_append(checked,sizeof checked,path);
    text_path = printable && !strcmp(checked,path);
  }
  resources.places[slot] = (struct ProcessLocation){path,status,text_path};
  return true;
}

static bool thread_fields(char **text, struct ResourceRow *row) {
  char *state = strsep(text,"\t"), *cpu = strsep(text,"\t"), *seconds = strsep(text,"\t");
  if (!state || strlen(state) != 1 || !cpu || strlen(cpu) >= sizeof row->last_cpu ||
      strspn(cpu,"0123456789") != strlen(cpu) || !seconds || !*seconds ||
      strlen(seconds) >= sizeof row->cpu_value || strspn(seconds,"0123456789.") != strlen(seconds))
    return false;
  row->thread_state = *state;
  strcpy(row->last_cpu,cpu);
  strcpy(row->cpu_value,seconds);
  return *text != NULL;
}

static bool append_resource(const struct ResourceRow *row) {
  if (resources.count == RESOURCE_ROWS) return false;
  if (resources.count == resources.capacity) {
    size_t size = resources.capacity ? resources.capacity*2 : 32;
    struct ResourceRow *rows = realloc(resources.rows,size*sizeof *rows);
    if (!rows) return false;
    resources.rows = rows;
    resources.capacity = size;
  }
  resources.rows[resources.count++] = *row;
  return true;
}

static bool socket_record(char *line) {
  if (strncmp(line,"S\t",2)) return false;
  struct ResourceRow row = {0};
  struct SocketResource *socket = &row.socket;
  const char *input = line+2;
  if (!unsigned_field(&input,'\t',&row.id) || !decimal(&input,'\t',UINT64_MAX,&socket->inode) || !socket->inode)
    return false;
  char *fields = (char *)input;
  uint64_t *numbers[] = {&socket->namespace_id,&socket->rx,&socket->tx};
  for (unsigned i=0; i<sizeof numbers/sizeof *numbers; ++i) {
    const char *field = strsep(&fields,"\t");
    if (!field) return false;
    bool present = *field != 0;
    if (present && !decimal(&field,'\0',UINT64_MAX,numbers[i])) return false;
    if (i == 1) socket->has_rx = present;
    if (i == 2) socket->has_tx = present;
  }
  const char *type = strsep(&fields,"\t"), *summary = strsep(&fields,"\t"), *local = strsep(&fields,"\t");
  if (!type || !summary || !local || !fields || strchr(fields,'\t') ||
      strlen(type) >= sizeof socket->type || strlen(summary) >= sizeof row.title) return false;
  size_t remote = strlen(local)+1;
  if (remote+strlen(fields)+1 > sizeof row.address) return false;
  strcpy(socket->type,type);
  strcpy(row.title,summary);
  strcpy(row.address,local);
  strcpy(row.address+remote,fields);
  socket->remote = (unsigned)remote;
  socket->decoded = *summary != 0;
  return append_resource(&row);
}

static bool map_address(const char *text) {
  if (!text || strncmp(text,"0x",2)) return false;
  size_t length = strlen(text+2);
  return length && length <= 16 && strspn(text+2,"0123456789abcdef") == length;
}

static bool mapping_record(char *line) {
  if (strncmp(line,"V\t",2)) return false;
  struct ResourceRow row = {0};
  struct MemoryMapping *map = &row.map;
  char *fields = line+2;
  const char *start = strsep(&fields,"\t"), *end = strsep(&fields,"\t"), *rights = strsep(&fields,"\t");
  if (!map_address(start) || !map_address(end) || !rights || strlen(rights) != 4 ||
      !strchr("r-",rights[0]) || !strchr("w-",rights[1]) ||
      !strchr("x-",rights[2]) || !strchr("ps",rights[3])) return false;
  const char *input = fields;
  if (!input || !decimal(&input,'\t',UINT64_MAX,&map->size) || !map->size ||
      !decimal(&input,'\t',UINT64_MAX,&map->offset) ||
      !unsigned_field(&input,'\t',&map->major) || !unsigned_field(&input,'\t',&map->minor) ||
      !decimal(&input,'\t',UINT64_MAX,&map->inode) || strchr(input,'\t') ||
      strlen(input) >= sizeof row.title) return false;
  snprintf(row.address,sizeof row.address,"%s–%s",start,end);
  memcpy(map->rights,rights,sizeof map->rights);
  strcpy(row.title,input);
  return append_resource(&row);
}

static const struct ResourceRow *mapping_selection(void) {
  return resources.page == RESOURCE_MAPS && resources.selected < resources.count ?
         &resources.rows[resources.selected] : NULL;
}

static bool descriptor_record(char *line) {
  if (strncmp(line,"F\t",2) || resources.descriptor.ready) return false;
  struct DescriptorSelection next = resources.descriptor;
  const char *input = line+2;
  unsigned fd;
  if (!unsigned_field(&input,'\t',&fd) || fd != next.fd) return false;
  char *fields = (char *)input;
  const char *mode = strsep(&fields,"\t");
  if (!mode) return false;
  static const struct { const char *key; unsigned label; } modes[] = {
    {"",0},{"read_only",T_io_ro},{"write_only",T_proc_fd_write_only},
    {"read_write",T_io_rw},{"path",T_proc_fd_path},{"special",T_proc_fd_special},
  };
  size_t selected = 0;
  while (selected < sizeof modes/sizeof *modes && strcmp(mode,modes[selected].key)) ++selected;
  if (selected == sizeof modes/sizeof *modes) return false;
  next.mode = modes[selected].label;
  char *const values[] = {next.position,next.flags,next.inode,next.mount};
  for (size_t i = 0; i < sizeof values/sizeof *values; ++i) {
    const char *value = strsep(&fields,"\t");
    if (!value || strlen(value) >= sizeof next.position) return false;
    const char *digits = value+(i == 0 && *value == '-');
    if ((*value && !*digits) || digits[strspn(digits,i == 1 ? "01234567" : "0123456789")]) return false;
    strcpy(values[i],value);
  }
  if (fields) return false;
  next.ready = true;
  resources.descriptor = next;
  return true;
}

static bool deleted_file_record(const char *line) {
  if (strncmp(line,"D\t",2)) return false;
  struct ResourceRow row = {0};
  struct DeletedFile *file = &row.deleted;
  const char *field = line+2;
  if (!unsigned_field(&field,'\t',&row.id) || !unsigned_field(&field,':',&file->major) ||
      !unsigned_field(&field,'\t',&file->minor) || !decimal(&field,'\t',UINT64_MAX,&file->inode) ||
      !decimal(&field,'\t',UINT64_MAX,&file->size)) return false;
  if (*field == '\t') ++field;
  else {
    if (!decimal(&field,'\t',UINT64_MAX,&file->allocated)) return false;
    file->has_allocation = true;
  }
  if (!*field || strlen(field) >= sizeof row.title || strchr(field,'\t')) return false;
  strcpy(row.title,field);
  size_t index = resources.count;
  if (!append_resource(&row)) return false;
  for (size_t i = 0; i < index; ++i) {
    const struct DeletedFile *prior = &resources.rows[i].deleted;
    if (prior->major == file->major && prior->minor == file->minor && prior->inode == file->inode)
      return true;
  }
  ++resources.deleted.files;
  if (file->has_allocation && file->allocated <= UINT64_MAX-resources.deleted.allocated)
    resources.deleted.allocated += file->allocated;
  else resources.deleted.incomplete = true;
  return true;
}

static bool valid_limit(const char *text) {
  uint64_t value;
  return !strcmp(text,"unlimited") || decimal(&text,'\0',UINT64_MAX,&value);
}
static bool runtime_record(char *line) {
  if (!line[0] || line[1] != '\t') return false;
  struct ResourceRow row = {.kind=line[0]};
  char *fields = line+2;
  const char *title = strsep(&fields,"\t");
  if (!*title || strlen(title) >= RESOURCE_CELL) return false;
  if (row.kind == 'G') {
    if (fields || (strcmp(title,"scheduling") && strcmp(title,"limits"))) return false;
  } else {
    if (!fields || strlen(fields) >= RESOURCE_CELL) return false;
    strcpy(row.address,fields);
    if (row.kind == 'K') {
      if (strchr(fields,'\t')) return false;
    } else if (row.kind == 'Q' && !resources.thread) {
      const char *soft = strsep(&fields,"\t"), *hard = strsep(&fields,"\t");
      if (!hard || !fields || strchr(fields,'\t') || !valid_limit(soft) || !valid_limit(hard)) return false;
    } else return false;
  }
  strcpy(row.title,title);
  return append_resource(&row);
}

static bool identity_record(char *line) {
  static const struct { char kind; const char *key; unsigned caption; } labels[] = {
    {'G',"ids",T_proc_identity_ids}, {'G',"sandbox",T_proc_identity_sandbox},
    {'G',"capabilities",T_proc_identity_caps}, {'G',"namespaces",T_proc_identity_namespaces},
    {'K',"effective",T_proc_identity_effective}, {'K',"real",T_proc_identity_real},
    {'K',"saved",T_proc_identity_saved}, {'K',"filesystem",T_proc_identity_filesystem},
    {'K',"groups",T_proc_identity_groups}, {'K',"no_new_privs",T_proc_identity_no_new_privs},
    {'K',"seccomp",T_proc_identity_seccomp}, {'K',"filters",T_proc_identity_filters},
    {'K',"cap_eff",T_proc_identity_cap_eff}, {'K',"cap_prm",T_proc_identity_cap_prm},
    {'K',"cap_inh",T_proc_identity_cap_inh}, {'K',"cap_bnd",T_proc_identity_cap_bnd},
    {'K',"cap_amb",T_proc_identity_cap_amb}, {'K',"namespace_status",T_proc_identity_namespaces},
  };
  if (!line[0] || line[1] != '\t') return false;
  struct ResourceRow row = {.kind=line[0]};
  char *value = line+2;
  const char *key = strsep(&value,"\t");
  if (!*key || strlen(key) >= RESOURCE_CELL || (row.kind == 'G') != !value ||
      (value && (strlen(value) >= RESOURCE_CELL || strchr(value,'\t')))) return false;
  if (row.kind == 'N') {
    if (key[strspn(key,"abcdefghijklmnopqrstuvwxyz0123456789_")]) return false;
    strcpy(row.title,key);
  } else {
    for (size_t i = 0; i < sizeof labels/sizeof *labels; ++i) {
      if (row.kind != labels[i].kind || strcmp(key,labels[i].key)) continue;
      row.id = labels[i].caption;
      break;
    }
    if (!row.id) return false;
  }
  if (value) strcpy(row.address,value);
  return append_resource(&row);
}

static bool tree_amount(const char **s,char end,uint64_t *value) {
  if (**s == '-' && (*s)[1] == end) {
    *value = UINT64_MAX;
    *s += end ? 2 : 1;
    return true;
  }
  return decimal(s,end,UINT64_MAX-1,value);
}

static bool tree_usage(const char **s,struct TreeUsage *value) {
  return tree_amount(s,'\t',&value->pss) && tree_amount(s,'\t',&value->rss) &&
         tree_amount(s,'\t',&value->private_rss) && tree_amount(s,'\t',&value->swap);
}

static bool tree_memory_record(const char *line) {
  struct TreeMemory *m = resources.family;
  if (!line[0] || line[1] != '\t') return false;
  const char *s = line+2;
  if (!m) {
    if (*line != 'B') return false;
    resources.family = m = calloc(1,sizeof *m);
    if (!m || !unsigned_field(&s,'\t',&m->sampled) || !unsigned_field(&s,'\t',&m->visible) ||
        !unsigned_field(&s,'\t',&m->unknown) || !unsigned_field(&s,'\t',&m->limited) ||
        !tree_usage(&s,&m->total) || !tree_amount(&s,'\0',&m->other)) return false;
    if (!m->visible || m->sampled > m->visible || m->limited > m->visible-m->sampled) return false;
    if (!m->sampled)
      return m->total.pss==UINT64_MAX && m->total.rss==UINT64_MAX && m->other==UINT64_MAX &&
             m->total.private_rss==UINT64_MAX && m->total.swap==UINT64_MAX;
    return m->total.pss!=UINT64_MAX && m->total.rss!=UINT64_MAX && m->other<=m->total.pss;
  }
  if (*line != 'J' || m->count >= TREE_RANK || m->count >= m->sampled) return false;
  struct TreeMember *row = &m->top[m->count];
  if (!unsigned_field(&s,'\t',&row->pid) || !row->pid || !unsigned_field(&s,'\t',&row->parent) ||
      !unsigned_field(&s,'\t',&row->depth) || !decimal(&s,'\t',UINT64_MAX,&row->start) ||
      !tree_usage(&s,&row->usage) || row->usage.pss>m->total.pss || row->usage.rss>m->total.rss ||
      strlen(s)>=sizeof row->name || strchr(s,'\t')) return false;
  if (m->count && m->top[m->count-1].usage.pss < row->usage.pss) return false;
  for (unsigned i=0;i<m->count;++i) if (m->top[i].pid==row->pid) return false;
  strcpy(row->name,s);
  ++m->count;
  return true;
}

static bool tree_memory_complete(void) {
  const struct TreeMemory *m = resources.family;
  if (!m || m->count!=(m->sampled<TREE_RANK ? m->sampled : TREE_RANK)) return false;
  if (!m->sampled) return true;
  uint64_t remaining = m->total.pss;
  for (unsigned i=0;i<m->count;++i) {
    if (m->top[i].usage.pss>remaining) return false;
    remaining -= m->top[i].usage.pss;
  }
  return remaining==m->other && (m->sampled>m->count || remaining==0);
}

static bool tree_memory_visible(void) {
  return resources.page==RESOURCE_TREE_MEMORY && resources.family && resources.ended &&
         !resources.child && !resources.queued && !resources.notice;
}

static bool memory_record(char *line) {
  struct ProcessMemory *memory = &resources.breakdown;
  if (!memory->source) {
    if (!strcmp(line,"S\tsmaps_rollup")) memory->source = MEMORY_ROLLUP;
    else if (!strcmp(line,"S\tsmaps")) memory->source = MEMORY_SMAPS;
    return memory->source != MEMORY_NONE;
  }
  if (strncmp(line,"M\t",2)) return false;
  char *name = line+2, *fields = strchr(name,'\t');
  if (!fields) return false;
  *fields++ = 0;
  const char *value = fields;
  for (unsigned i = 0; i < MEMORY_FIELDS; ++i) {
    if (strcmp(memory_fields[i].key,name)) continue;
    uint32_t bit = UINT32_C(1)<<i;
    if ((memory->present & bit) || !decimal(&value,'\0',UINT64_MAX,&memory->kib[i])) return false;
    memory->present |= bit;
    return true;
  }
  return false;
}

static bool gpu_record(char *line) {
  if (!line[0] || line[1] != '\t') return false;
  struct ResourceRow row = {.kind=line[0]};
  if (row.kind == 'V') {
    const char *value = line+2;
    if (!decimal(&value,'\0',UINT64_MAX,&row.gpu.bytes[0])) return false;
    return append_resource(&row);
  }
  char *rest = line+2;
  const char *name = strsep(&rest,"\t");
  const char *field = strsep(&rest,"\t");
  if (!field || !rest || !*name || strlen(name)>48 || strlen(field)>48) return false;
  struct GpuResource *gpu = &row.gpu;
  if (row.kind == 'G') {
    const char *device = strsep(&rest,"\t");
    const char *numbers = rest;
    unsigned copies;
    if ((strcmp(name,"DRM") && strcmp(name,"KGSL") && strcmp(name,"NVIDIA")) || !*device || strlen(device)>48 ||
        !numbers || !unsigned_field(&numbers,'\t',&row.id) ||
        !unsigned_field(&numbers,'\t',&copies) || !copies ||
        (strcmp(numbers,"0") && strcmp(numbers,"1"))) return false;
    snprintf(row.title,sizeof row.title,"%s%s%s",name,*field ? " · " : "",field);
    snprintf(row.address,sizeof row.address,"%s · FD %u × %u",device,row.id,copies);
    gpu->device_only = *numbers == '0';
  } else {
    strcpy(row.title,name);
    const char *amount = rest;
    if (row.kind == 'M') {
      for (unsigned i=0; i<GPU_MEMORY_FIELDS; ++i) {
        if (!field) return false;
        if (*field) {
          if (!decimal(&field,'\0',UINT64_MAX,&gpu->bytes[i])) return false;
          gpu->present |= 1u<<i;
        }
        field = strsep(&rest,"\t");
      }
      if (field || !gpu->present) return false;
    } else if (row.kind == 'N') {
      if (*field) {
        uint64_t rate;
        if (!decimal(&field,'\0',1000,&rate)) return false;
        gpu->rate = (unsigned)rate;
        gpu->has_rate = true;
      }
      if (*amount) {
        if (!decimal(&amount,'\0',UINT64_MAX,&gpu->busy_ns)) return false;
        gpu->present = 1;
      }
    } else return false;
  }
  return append_resource(&row);
}

static bool activity_counter_record(const char *line) {
  struct ProcessActivity *counters = &resources.counters;
  if (!strncmp(line,"O\t",2)) {
    if (counters->received_status) return false;
    const char *status = line+2;
    if (!strcmp(status,"permission_denied")) counters->notice = T_proc_activity_denied;
    else if (!strcmp(status,"unavailable") || !strcmp(status,"read_error"))
      counters->notice = T_proc_activity_unavailable;
    else if (strcmp(status,"available")) return false;
    counters->received_status = true;
    return true;
  }
  if (!counters->received_status || strncmp(line,"C\t",2)) return false;
  const char *key = line+2, *separator = strchr(key,'\t');
  if (!separator || separator == key) return false;
  size_t length = (size_t)(separator-key);
  const char *value = separator+1;
  for (unsigned i = 0; i < ACTIVITY_FIELDS; ++i) {
    const char *known = activity_fields[i].key;
    if (!known || strlen(known) != length || memcmp(key,known,length)) continue;
    uint32_t flag = UINT32_C(1)<<i;
    if ((counters->present & flag) || !decimal(&value,'\0',UINT64_MAX,&counters->values[i])) return false;
    counters->present |= flag;
    return true;
  }
  return false;
}

static bool resource_record(char *line) {
  if (resources.ended) return false;
  if (!strncmp(line,"END\t",4)) {
    const char *state = line+4;
    if (resources.page == RESOURCE_LOCATIONS &&
        (strcmp(state,"ok") || !resources.places[LOC_EXE].state || !resources.places[LOC_CWD].state))
      return false;
    if (resources.page == RESOURCE_TREE_MEMORY && (strcmp(state,"ok") || !tree_memory_complete())) return false;
    if (resources.page == RESOURCE_MEMORY &&
        (strcmp(state,"ok") || !resources.breakdown.source ||
         !(resources.breakdown.present & (UINT32_C(1)<<MEMORY_RESIDENT))))
      return false;
    if (resources.page == RESOURCE_ACTIVITY && (strcmp(state,"ok") || !resources.counters.received_status))
      return false;
    if (resources.page == RESOURCE_IDENTITY &&
        (strcmp(state,"ok") || !resources.count || resources.rows[0].id != T_proc_identity_ids)) return false;
    if (resources.page == RESOURCE_FILE_DETAIL && (strcmp(state,"ok") || !resources.descriptor.ready))
      return false;
    if (!strcmp(state,"partial")) resources.notice = resources.page == RESOURCE_RUNTIME ? T_proc_runtime_partial :
        resources.page == RESOURCE_CGROUPS ? T_proc_cgroup_partial :
        resources.page == RESOURCE_DELETED_FILES || resources.page == RESOURCE_GPU ?
        T_proc_deleted_partial : T_proc_resource_partial;
    else if (!strcmp(state,"limit"))
      resources.notice = resources.page == RESOURCE_GPU ? T_proc_gpu_limit : T_proc_resource_limit;
    else if (strcmp(state,"ok")) return false;
    if (resources.page == RESOURCE_THREADS && resources.restore_thread.pid) {
      for (size_t i = 0; i < resources.count; ++i) {
        const struct ResourceRow *entry = &resources.rows[i];
        if (!entry->stamped || entry->id != resources.restore_thread.pid ||
            entry->thread_start != resources.restore_thread.start) continue;
        resources.selected = i;
        resources.first = i > resources.return_offset ? i-resources.return_offset : 0;
        break;
      }
      resources.restore_thread = (struct ProcessIdentity){0};
    }
    if (resources.page == RESOURCE_SOCKETS && resources.restore_socket.inode) {
      for (size_t i = 0; i < resources.count; ++i) {
        const struct ResourceRow *entry = &resources.rows[i];
        if (entry->id != resources.restore_socket.fd ||
            entry->socket.inode != resources.restore_socket.inode) continue;
        resources.first = i > resources.return_offset ? i-resources.return_offset : 0;
        open_socket_resource(i);
        break;
      }
      if (!resources.socket_open && !resources.notice) resources.notice = T_proc_socket_updated_missing;
      resources.restore_socket.inode = 0;
    }
    if (resources.page == RESOURCE_FILES && resources.descriptor.restore) {
      for (size_t i = 0; i < resources.count; ++i) {
        const struct ResourceRow *entry = &resources.rows[i];
        if (entry->id != resources.descriptor.fd || strcmp(entry->address,resources.descriptor.target_id)) continue;
        resources.selected = i;
        resources.first = i > resources.return_offset ? i-resources.return_offset : 0;
        break;
      }
      resources.descriptor.restore = false;
    }
    resources.ended = true;
    return true;
  }
  if (!strncmp(line,"E\t",2)) {
    clear_locations();
    resources.breakdown = (struct ProcessMemory){0};
    resources.counters = (struct ProcessActivity){0};
    resources.descriptor.ready = false;
    if (resources.page == RESOURCE_IDENTITY) resources.count = resources.first = 0;
    if (!strcmp(line+2,"changed") || !strcmp(line+2,"gone")) {
      resources.count = resources.first = 0;
      resources.socket_open = false;
      resources.deleted = (struct DeletedSummary){0};
      bool changed = !strcmp(line+2,"changed");
      resources.notice = resources.page == RESOURCE_FILE_DETAIL ? T_proc_fd_changed :
                         resources.thread ? (changed ? T_proc_thread_changed : T_proc_thread_gone) :
                         (changed ? T_proc_signal_changed : T_proc_gone);
    } else resources.notice = !strcmp(line+2,"permission") ? T_files_permission : T_monitor_unavailable;
    resources.ended = true;
    return true;
  }
  if (resources.page == RESOURCE_LOCATIONS) return !strncmp(line,"L\t",2) && location_record(line);
  if (resources.page == RESOURCE_RUNTIME) return runtime_record(line);
  if (resources.page == RESOURCE_TREE_MEMORY) return tree_memory_record(line);
  if (resources.page == RESOURCE_MEMORY) return memory_record(line);
  if (resources.page == RESOURCE_MAPS) return mapping_record(line);
  if (resources.page == RESOURCE_DELETED_FILES) return deleted_file_record(line);
  if (resources.page == RESOURCE_GPU) return gpu_record(line);
  if (resources.page == RESOURCE_ACTIVITY) return activity_counter_record(line);
  if (resources.page == RESOURCE_IDENTITY) return identity_record(line);
  if (resources.page == RESOURCE_FILE_DETAIL) return descriptor_record(line);
  if (resources.page == RESOURCE_SOCKETS && resources.socket_details) return socket_record(line);
  if (resources.page==RESOURCE_OVERVIEW && !strncmp(line,"V\t",2)) {
    char *name=line+2, *value=strchr(name,'\t');
    if (!value || strchr(value+1,'\t')) return false;
    *value++=0;
    const struct { const char *key; char *target; size_t size; } fields[]={
      {"exe",resources.summary.executable,sizeof resources.summary.executable},
      {"affinity",resources.summary.affinity,sizeof resources.summary.affinity},
      {"faults",resources.summary.faults,sizeof resources.summary.faults},
      {"shared",resources.summary.shared,sizeof resources.summary.shared},
      {"swap",resources.summary.swap,sizeof resources.summary.swap},
      {"file",resources.summary.file,sizeof resources.summary.file},
    };
    for (size_t i=0;i<sizeof fields/sizeof *fields;++i) if (!strcmp(name,fields[i].key)) {
      snprintf(fields[i].target,fields[i].size,"%s",value);
      return true;
    }
    return false;
  }
  bool thread = resources.page == RESOURCE_THREADS || resources.page == RESOURCE_OVERVIEW;
  if (strncmp(line,thread ? "T\t" : "R\t",2) || resources.count >= RESOURCE_ROWS) return false;
  struct ResourceRow row = {0};
  const char *fields = line+2;
  if (!unsigned_field(&fields,'\t',&row.id)) return false;
  if (resources.page == RESOURCE_CGROUPS && (row.id < CGROUP_V1 || row.id > CGROUP_MEMORY_LIMIT)) return false;
  char *title = (char *)fields;
  if (thread && !thread_fields(&title,&row)) return false;
  char *separator = strchr(title,'\t');
  if (!separator || separator == title || separator-title >= RESOURCE_CELL) return false;
  *separator++ = 0;
  if (resources.page==RESOURCE_THREADS && resources.runtime) {
    char *stamp = strchr(separator,'\t');
    if (!stamp) return false;
    *stamp++ = 0;
    const char *ticks = stamp;
    if (!decimal(&ticks,'\0',UINT64_MAX,&row.thread_start)) return false;
    row.stamped = true;
  }
  if (strlen(separator) >= RESOURCE_CELL || strchr(separator,'\t')) return false;
  if (resources.page == RESOURCE_FILES && resources.file_details && *separator &&
      (strlen(separator) != sizeof resources.descriptor.target_id-1 ||
       strspn(separator,"0123456789abcdef") != sizeof resources.descriptor.target_id-1)) return false;
  strcpy(row.title,title);
  strcpy(row.address,separator);
  return append_resource(&row);
}

static bool resource_bytes(const char *bytes, size_t length) {
  for (size_t i = 0; i < length; ++i) {
    if (bytes[i] == '\n') {
      resources.line[resources.used] = 0;
      bool ok = resource_record(resources.line);
      resources.used = 0;
      if (!ok) return false;
    } else {
      if (!bytes[i] || resources.used == sizeof resources.line-1) return false;
      resources.line[resources.used++] = bytes[i];
    }
  }
  return true;
}

void process_view_poll_resources(void) {
  if (resources.child <= 0) return;
  if (resources.fd >= 0) {
    char bytes[4096];
    for (int attempt = 0; attempt < 4; ++attempt) {
      ssize_t got = read(resources.fd,bytes,sizeof bytes);
      if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) break;
      if (got <= 0 || !resource_bytes(bytes,(size_t)got)) {
        if (got != 0 || resources.used) resources.ended = false;
        close_resource_stream();
        break;
      }
      desktop_invalidate();
    }
  }
  if (hal.millis() >= resources.deadline) {
    kill(resources.child,SIGKILL);
    close_resource_stream();
    resources.ended = false;
  }
  if (resources.fd >= 0) return;
  int status;
  pid_t reaped = waitpid(resources.child,&status,WNOHANG);
  if (!reaped || (reaped < 0 && errno == EINTR)) return;
  resources.child = 0;
  if (resources.queued) start_resources();
  else if (resources.page != RESOURCE_NONE &&
           (!resources.ended || reaped < 0 || !WIFEXITED(status) || WEXITSTATUS(status))) {
    clear_locations();
    resources.breakdown = (struct ProcessMemory){0};
    resources.counters = (struct ProcessActivity){0};
    resources.descriptor.ready = false;
    if (resources.page == RESOURCE_IDENTITY) resources.count = resources.first = 0;
    resources.notice = T_monitor_unavailable;
  } else if (tree_memory_visible()) {
    resources.count = resources.family->count;
  } else if (resources.page == RESOURCE_MEMORY && resources.breakdown.source) {
    resources.count = MEMORY_FIELDS-MEMORY_DETAILS;
  } else if (resources.page == RESOURCE_ACTIVITY && resources.counters.received_status) {
    resources.count = ACTIVITY_FIELDS;
    resources.notice = resources.counters.notice;
  }
  desktop_invalidate();
}
static bool can_signal(const struct Process *p) {
  return actions_available && !action.child && p && p->pid > 1 && p->state && p->state != 'Z';
}
static enum SignalChoice suspend_choice(const struct Process *p) {
  if (!suspend_available || !can_signal(p) || p->state == 't') return SIGNAL_CANCEL;
  return p->state == 'T' ? SIGNAL_CONTINUE : SIGNAL_STOP;
}
static bool signal_enabled(enum SignalChoice choice,const struct Process *p) {
  if (choice == SIGNAL_CANCEL) return true;
  if (choice == SIGNAL_STOP || choice == SIGNAL_CONTINUE)
    return signal_suspend == choice && suspend_choice(p) == choice;
  return can_signal(p);
}
int process_view_action_fd(void) { return action.fd; }
bool process_view_action_pending(void) { return action.child > 0; }
bool process_view_confirming(void) { return signal_choice >= 0; }

static unsigned signal_receipt(void) {
  static const struct { const char *code; unsigned notice; } replies[] = {
    {"changed",T_proc_signal_changed}, {"gone",T_proc_gone}, {"permission",T_proc_signal_denied},
    {"unsupported",T_proc_signal_unsupported}, {"io",T_proc_signal_failed}, {"invalid",T_proc_signal_failed}
  };
  if (!strcmp(action.reply,"SIGNAL\tsent\n")) return signal_options[action.choice].receipt;
  if (strncmp(action.reply,"SIGNAL\t",7)) return T_proc_signal_unknown;
  for (size_t i = 0; i < sizeof replies/sizeof *replies; ++i) {
    size_t length = strlen(replies[i].code);
    if (action.used == 8+length && !strncmp(action.reply+7,replies[i].code,length) && action.reply[7+length] == '\n')
      return replies[i].notice;
  }
  return T_proc_signal_unknown;
}

static void end_signal_reply(void) {
  if (action.fd >= 0) close(action.fd);
  action.fd = -1;
}
void process_view_poll_action(void) {
  if (action.child <= 0) return;
  if (action.fd >= 0) {
    ssize_t bytes = read(action.fd,action.reply+action.used,sizeof action.reply-action.used-1);
    if (bytes > 0) {
      action.used += (size_t)bytes;
      action.reply[action.used] = 0;
    } else if (!bytes || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
      end_signal_reply();
    }
  }
  if (action.deadline && hal.millis() >= action.deadline) {
    kill(action.child,SIGKILL);
    action.deadline = 0;
    end_signal_reply();
  }
  if (action.fd >= 0) return;
  int status;
  pid_t reaped = waitpid(action.child,&status,WNOHANG);
  if (!reaped || (reaped < 0 && errno == EINTR)) return;
  action.notice = reaped > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0 ? signal_receipt() : T_proc_signal_unknown;
  action.child = 0;
  desktop_invalidate();
}
static bool open_signal_dialog(bool manage) {
  const struct Process *p = detail_process();
  if (!can_signal(p)) return false;
  signal_suspend = manage ? suspend_choice(p) : SIGNAL_CANCEL;
  signal_choice = SIGNAL_CANCEL;
  desktop_invalidate();
  return true;
}
static void choose_signal(enum SignalChoice choice) {
  if (!signal_enabled(choice,detail_process())) {
    signal_choice = SIGNAL_CANCEL;
    desktop_invalidate();
    return;
  }
  signal_choice = -1;
  if (choice != SIGNAL_CANCEL) {
    char pid[16], start[24];
    snprintf(pid,sizeof pid,"%u",detail_pid);
    snprintf(start,sizeof start,"%" PRIu64,detail_start);
    action.pid = detail_pid;
    action.start = detail_start;
    action.used = 0;
    action.reply[0] = 0;
    action.choice = choice;
    action.notice = 0;
    char *args[] = {"agenticos-monitor","process-signal",pid,start,(char *)signal_options[choice].command,"--ui",NULL};
    pid_t child = monitor_start_cli(args,&action.fd);
    if (child > 0) {
      action.child = child;
      action.deadline = hal.millis()+5000;
      shutdown(action.fd,SHUT_WR);
      if (fcntl(action.fd,F_SETFL,O_NONBLOCK)<0) end_signal_reply();
    } else {
      action.notice = T_proc_signal_failed;
    }
  }
  desktop_invalidate();
}
static void memory_text(char *buf, size_t cap, uint64_t kib) {
  if (kib==UINT64_MAX) { snprintf(buf,cap,"—"); return; }
  if (kib >= 1024 * 1024) snprintf(buf, cap, "%.2f GiB", (double)kib / (1024 * 1024));
  else if (kib >= 1024) snprintf(buf, cap, "%.1f MiB", (double)kib / 1024);
  else snprintf(buf, cap, "%" PRIu64 " KiB", kib);
}
static void memory_change_text(char *buf,size_t cap,int64_t change) {
  if (change==INT64_MIN) { snprintf(buf,cap,"—"); return; }
  if (!change) { snprintf(buf,cap,"0"); return; }
  char amount[40];
  memory_text(amount,sizeof amount,(uint64_t)(change<0 ? -change : change));
  snprintf(buf,cap,"%c%s",change<0 ? '-' : '+',amount);
}
static void cpu_text(char *buf, size_t cap, int cpu) {
  if (cpu < 0) snprintf(buf, cap, "—");
  else snprintf(buf, cap, "%d.%d%%", cpu / 10, cpu % 10);
}
static const char *state_text(char code) {
  return tr(state_filter_labels[process_state_group(code)]);
}
static struct ListView process_rows(int left, int right, int h) {
  return list_view((struct ControlRect){left,LIST_Y,right-left-24,h-LIST_Y-FOOT},STEP);
}
static int gpu_columns(int row_width) { return row_width >= 500 ? GPU_MEMORY_FIELDS : 3; }

enum SocketField { SOCKET_FD, SOCKET_INODE, SOCKET_NAMESPACE, SOCKET_PROTOCOL, SOCKET_TYPE,
                   SOCKET_PATH, SOCKET_LOCAL, SOCKET_REMOTE, SOCKET_RX, SOCKET_TX };
static const unsigned socket_caption[] = {
  [SOCKET_FD]=T_proc_socket_descriptor, [SOCKET_INODE]=T_connection_inode,
  [SOCKET_NAMESPACE]=T_proc_socket_namespace, [SOCKET_PROTOCOL]=T_proc_socket_protocol,
  [SOCKET_TYPE]=T_proc_socket_type, [SOCKET_PATH]=T_files_info_location,
  [SOCKET_LOCAL]=T_connection_local,[SOCKET_REMOTE]=T_connection_remote,
  [SOCKET_RX]=T_connection_rx,[SOCKET_TX]=T_connection_tx,
};
struct SocketFields { enum SocketField fields[8]; unsigned count; };
enum { SOCKET_WIDE_ROW = 34, SOCKET_STACKED_ROW = 50, SOCKET_WIDE_WIDTH = 480 };

static struct SocketFields socket_fields(const struct ResourceRow *row) {
  struct SocketFields view = {{SOCKET_FD,SOCKET_INODE,SOCKET_NAMESPACE,SOCKET_PROTOCOL},4};
  if (*row->socket.type) {
    view.fields[view.count++] = SOCKET_TYPE;
    if (*row->address) view.fields[view.count++] = SOCKET_PATH;
  } else if (row->socket.decoded) {
    view.fields[view.count++] = SOCKET_LOCAL;
    view.fields[view.count++] = SOCKET_REMOTE;
    view.fields[view.count++] = SOCKET_RX;
    view.fields[view.count++] = SOCKET_TX;
  }
  return view;
}

static size_t visible_resource_count(void) {
  if (resources.page == RESOURCE_FILE_DETAIL) return resources.descriptor.ready ? FD_FIELDS : 0;
  const struct ResourceRow *socket = socket_selection();
  return socket ? socket_fields(socket).count : resources.count;
}

static struct ListView resource_rows(int left,int right,int h) {
  int top = resource_tabs(right-left).body;
  int step = RESOURCE_STEP;
  if (resources.page == RESOURCE_MEMORY) top += MEMORY_HEADER;
  if (resources.page == RESOURCE_TREE_MEMORY) { top += TREE_HEADER; step = TREE_STEP; }
  if (resources.page == RESOURCE_MAPS) step = MAP_STEP;
  if (resources.page == RESOURCE_DELETED_FILES) {
    top += DELETED_FILE_HEADER;
    step = DELETED_FILE_STEP;
  }
  if (resources.page == RESOURCE_GPU)
    step = gpu_columns(right-left-24) == GPU_MEMORY_FIELDS ? GPU_STEP : GPU_NARROW_STEP;
  if (socket_selection() || resources.page == RESOURCE_FILE_DETAIL || resources.page == RESOURCE_IDENTITY)
    step = right-left-24 >= SOCKET_WIDE_WIDTH ? SOCKET_WIDE_ROW : SOCKET_STACKED_ROW;
  return list_view((struct ControlRect){left,top,right-left-24,h-top-FOOT},step);
}
static void clamp_first(int n, int h) {
  first = (int)scroll_step((size_t)first,scroll_last((size_t)n,(size_t)process_rows(0,0,h).rows),0);
}
struct ScrollBar process_view_bar(int x, int right, int h) {
  if (!overview_page()) {
    struct ListView list = resource_rows(x,right,h);
    return scroll_bar((struct ControlRect){right-22,list.area.y,22,list.area.h},
                      visible_resource_count(),(size_t)list.rows,resources.first);
  }
  struct ListView list = process_rows(x,right,h);
  size_t count = detail_pid ? 0 : (size_t)visible_processes();
  return scroll_bar((struct ControlRect){right-22,LIST_Y,22,list.area.h},
                    count,(size_t)list.rows,(size_t)first);
}
size_t process_view_position(void) { return !overview_page() ? resources.first : (size_t)first; }
void process_view_scroll_to(size_t position, int width, int h) {
  if (!overview_page()) {
    size_t last = scroll_last(visible_resource_count(),(size_t)resource_rows(0,width,h).rows);
    resources.first = position < last ? position : last;
  } else if (!detail_pid) {
    size_t last = scroll_last((size_t)visible_processes(),(size_t)process_rows(0,0,h).rows);
    first = (int)(position > last ? last : position);
  }
}
bool process_view_back(void) {
  if (signal_choice >= 0) {
    signal_choice = -1;
    return true;
  }
  if (!overview_page()) {
    if (resources.page == RESOURCE_FILE_DETAIL) {
      struct DescriptorSelection origin = resources.descriptor;
      size_t offset = resources.return_offset;
      open_resources(RESOURCE_FILES);
      resources.descriptor = origin;
      resources.descriptor.restore = true;
      resources.return_offset = offset;
      return true;
    }
    if (resources.socket_open) {
      resources.socket_open = false;
      resources.first = resources.socket_list_first;
      desktop_invalidate();
      return true;
    }
    if (resources.thread) {
      struct ProcessIdentity origin = {resources.thread,resources.thread_start};
      size_t offset = resources.return_offset;
      open_resources(RESOURCE_THREADS);
      resources.restore_thread = origin;
      resources.return_offset = offset;
      return true;
    }
    if (resources.overview && detail_process()) open_resources(RESOURCE_OVERVIEW);
    else stop_resources();
    return true;
  }
  if (!detail_pid) {
    if (filter.menu) { filter.menu=false; return true; }
    if (!*filter.text && !filter.focused) {
      if (filter.state==PROCESS_ALL) return false;
      filter.state=PROCESS_ALL;
      first=0;
      tree.projection_dirty=true;
      free_filter_index();
      return true;
    }
    process_view_end_search();
    filter.text[0] = 0;
    visible_processes();
    return true;
  }
  detail_pid = 0;
  stop_resources();
  return true;
}

static void select_process(const struct Process *process) {
  process_view_end_search();
  process_history.next=process_history.count=0;
  filter.menu=false;
  detail_pid = process->pid;
  detail_start = process->start;
  remember_process_sample(process);
  list_click=0;
  if (resources.overview && process->state) open_resources(RESOURCE_OVERVIEW);
  desktop_invalidate();
}

void process_view_clear_detail(void) {
  stop_resources();
  signal_choice = -1;
  detail_pid = 0;
}

enum ProcessDetailResult process_view_open_detail(unsigned pid,uint64_t start,enum ProcessDetail view) {
  if (!committed || incomplete) return PROCESS_DETAIL_MISSING;
  struct ProcessIdentity identity = {pid,start};
  enum ResourcePage resource = view == PROCESS_DETAIL_GPU ? RESOURCE_GPU :
                               view == PROCESS_DETAIL_SOCKETS ? RESOURCE_SOCKETS : RESOURCE_ACTIVITY;
  for (int i = 0; i < current.count; ++i) {
    const struct Process *process = &current.rows[i];
    if (!process->state || !same_process(identity,process)) continue;
    select_process(process);
    if (can_inspect(process) && has_resource_tab(resource)) {
      open_resources(resource);
      return PROCESS_DETAIL_OPENED;
    }
    return view == PROCESS_DETAIL_GPU ? PROCESS_DETAIL_GPU_UNAVAILABLE : PROCESS_DETAIL_OPENED;
  }
  return PROCESS_DETAIL_MISSING;
}

static void select_process_row(int index,int h) {
  const struct Process *p = visible_process(index);
  struct ProcessIdentity id={p->pid,p->start};
  if (tree_ready()) tree.selection=id;
  else list_selection=id;
  int rows = process_rows(0,0,h).rows;
  if (index < first) first = index;
  else if (rows > 0 && index-first >= rows) first = index-rows+1;
  desktop_invalidate();
}

static bool process_list_key(unsigned key,int h) {
  bool enter=key==KEY_ENTER || key==KEY_KP_ENTER;
  bool branch=key==KEY_LEFT || key==KEY_RIGHT;
  if (!enter && !branch && key!=KEY_UP && key!=KEY_DOWN && key!=KEY_HOME &&
      key!=KEY_END && key!=KEY_PAGEUP && key!=KEY_PAGEDOWN) return false;
  int count=visible_processes();
  if (!count || (branch && !tree_ready())) return false;
  clamp_first(count,h);
  int index=selected_row_index(count);
  list_click=0;
  if (enter) {
    if (index>=0) select_process(visible_process(index));
    else if (tree_ready() && process_filtered() && tree.matches==1)
      select_process(&current.rows[tree.match_index]);
    else if (tree_ready() || (process_filtered() && count==1)) select_process(visible_process(first));
    return true;
  }
  if (!branch || index<0) {
    int step=process_rows(0,0,h).rows;
    if (step<1) step=1;
    int delta=key==KEY_PAGEUP ? -step : key==KEY_PAGEDOWN ? step : key==KEY_UP ? -1 : 1;
    int next=key==KEY_HOME ? 0 : key==KEY_END ? count-1 :
             index<0 ? first : (int)scroll_step((size_t)index,(size_t)count-1,delta);
    select_process_row(next,h);
    return true;
  }
  const struct ProcessTreeRow row = tree.rows[index];
  const struct Process *p = &current.rows[row.index];
  const struct ProcessTreeNode *node = &tree.nodes[row.index];
  bool searching = process_filtered();
  bool collapsed = !searching && tree_collapsed(p);
  if (key == KEY_RIGHT) {
    if (node->child >= 0 && collapsed) toggle_branch(p);
    else if (index+1 < count && tree.rows[index+1].depth > row.depth) select_process_row(index+1,h);
  } else if (!searching && node->child >= 0 && !collapsed) {
    toggle_branch(p);
  } else if (node->parent >= 0) {
    int parent = index-1;
    while (parent >= 0 && tree.rows[parent].depth >= row.depth) --parent;
    if (parent >= 0) select_process_row(parent,h);
  }
  return true;
}

static bool location_enabled(int focus) {
  const struct ProcessLocation *p = &resources.places[focus/LOC_ACTIONS];
  return resources.child <= 0 && resources.ended && p->text_path &&
         (focus%LOC_ACTIONS == LOC_COPY || p->state == LOC_OK);
}

static void location_action(int focus) {
  if (!location_enabled(focus) || !can_inspect(detail_process())) return;
  int slot = focus/LOC_ACTIONS;
  const char *path = resources.places[slot].path;
  if (focus%LOC_ACTIONS == LOC_COPY) {
    clipboard_copy(path);
    resources.notice = T_proc_location_copied;
  } else if (slot == LOC_CWD) {
    files_open_directory(path);
  } else {
    char parent[PATH_MAX];
    const char *last = strrchr(path,'/');
    size_t length = last == path ? 1 : (size_t)(last-path);
    memcpy(parent,path,length);
    parent[length] = 0;
    files_open_directory(parent);
  }
  desktop_invalidate();
}

static bool location_key(unsigned key) {
  if (key == KEY_ENTER || key == KEY_KP_ENTER) {
    if (resources.location_focus >= 0) location_action(resources.location_focus);
    return true;
  }
  if (key != KEY_UP && key != KEY_DOWN) return false;
  enum { count = LOC_COUNT*LOC_ACTIONS };
  int step = key == KEY_UP ? count-1 : 1;
  int next = resources.location_focus;
  if (next < 0) next = key == KEY_UP ? 0 : count-1;
  for (int i = 0; i < count; ++i) {
    next = (next+step)%count;
    if (location_enabled(next)) {
      resources.location_focus = next;
      desktop_invalidate();
      break;
    }
  }
  return true;
}

struct GpuText { char title[RESOURCE_CELL], detail[RESOURCE_CELL], value[64]; };

static struct GpuText gpu_text(const struct ResourceRow *row) {
  struct GpuText text = {0};
  const struct GpuResource *gpu = &row->gpu;
  if (row->kind == 'G') {
    snprintf(text.title,sizeof text.title,"%s",row->title);
    snprintf(text.detail,sizeof text.detail,"%s",row->address);
    return text;
  }
  if (row->kind == 'V') {
    snprintf(text.title,sizeof text.title,"%s",tr(T_proc_gpu_nvidia_memory));
    snprintf(text.detail,sizeof text.detail,"nvidia-smi");
    monitor_format_bytes(text.value,sizeof text.value,gpu->bytes[0]);
    return text;
  }
  snprintf(text.title,sizeof text.title,"%.48s · %s",row->title,tr(T_proc_gpu_engine));
  if (gpu->has_rate)
    snprintf(text.value,sizeof text.value,"%u.%u %%",gpu->rate/10,gpu->rate%10);
  else snprintf(text.value,sizeof text.value,"—");
  if (gpu->present) {
    char duration[46];
    snprintf(duration,sizeof duration,"%.3f s",(double)gpu->busy_ns/1e9);
    snprintf(text.detail,sizeof text.detail,tr(T_proc_gpu_busy_time),duration);
  }
  return text;
}

static void activity_counter_text(unsigned field,char *value,size_t capacity) {
  if (resources.counters.present & (UINT32_C(1)<<field))
    snprintf(value,capacity,"%" PRIu64 "%s",resources.counters.values[field],activity_fields[field].bytes ? " B" : "");
  else snprintf(value,capacity,"—");
}

static struct ControlRect thread_rank_button(int right) {
  int w = text_width(tr(T_proc_threads_top_cpu))+40;
  return (struct ControlRect){right-44-w,9,w,36};
}
static struct ControlRect thread_live_button(int right) {
  int w = text_width("CPU %")+40;
  return (struct ControlRect){thread_rank_button(right).x-6-w,9,w,36};
}
static bool thread_rank_available(void) {
  return resources.page == RESOURCE_THREADS && resources.runtime && can_inspect(detail_process());
}

static struct ControlRect resource_copy_button(int right) {
  return (struct ControlRect){right-88,10,34,34};
}

static const char *socket_value(const struct ResourceRow *row,enum SocketField field,char number[24]) {
  const struct SocketResource *socket = &row->socket;
  uint64_t value;
  switch (field) {
  case SOCKET_FD: value = row->id; break;
  case SOCKET_INODE: value = socket->inode; break;
  case SOCKET_NAMESPACE: if (!socket->namespace_id) return "—"; value = socket->namespace_id; break;
  case SOCKET_PROTOCOL: return socket->decoded ? row->title : tr(T_proc_socket_unresolved);
  case SOCKET_TYPE: return socket->type;
  case SOCKET_PATH: case SOCKET_LOCAL: return *row->address ? row->address : "—";
  case SOCKET_REMOTE: return row->address[socket->remote] ? row->address+socket->remote : "—";
  case SOCKET_RX: if (!socket->has_rx) return "—"; value = socket->rx; break;
  case SOCKET_TX: if (!socket->has_tx) return "—"; value = socket->tx; break;
  default: return "—";
  }
  snprintf(number,24,"%" PRIu64,value);
  return number;
}

static bool descriptor_visible(void) {
  return resources.page == RESOURCE_FILE_DETAIL && resources.descriptor.ready;
}
static const char *descriptor_value(enum DescriptorField field,char number[24]) {
  const struct DescriptorSelection *file = &resources.descriptor;
  const char *value = "";
  switch (field) {
  case FD_ID: snprintf(number,24,"%u",file->fd); return number;
  case FD_TARGET: value = file->target; break;
  case FD_MODE: return file->mode ? tr(file->mode) : "—";
  case FD_POSITION: value = file->position; break;
  case FD_FLAGS: value = file->flags; break;
  case FD_INODE: value = file->inode; break;
  case FD_MOUNT: value = file->mount; break;
  default: break;
  }
  return *value ? value : "—";
}

static void cgroup_caption(const struct ResourceRow *row,char *text,size_t size) {
  static const unsigned labels[] = {
    T_proc_cgroup_cpu_quota, T_proc_cgroup_cpu_throttled, T_proc_cgroup_memory,
    T_proc_cgroup_memory_limit,
  };
  if (row->id <= CGROUP_V2)
    snprintf(text,size,"cgroup v%u%s%s",row->id,*row->address ? " · " : "",row->address);
  else
    snprintf(text,size,"%s",tr(labels[row->id-CGROUP_CPU_QUOTA]));
}

static const char *identity_value(const struct ResourceRow *row) {
  const char *value = row->address;
  if (!*value || !strcmp(value,"not_available")) return "—";
  if (!strcmp(value,"permission_denied")) return tr(T_files_permission);
  if (row->id == T_proc_identity_groups && !strcmp(value,"none")) return tr(T_proc_identity_no_groups);
  if (row->id == T_proc_identity_no_new_privs) {
    if (!strcmp(value,"1")) return tr(T_settings_switch_on);
    if (!strcmp(value,"0")) return tr(T_settings_switch_off);
  }
  if (row->id == T_proc_identity_seccomp) {
    if (!strcmp(value,"0")) return tr(T_proc_identity_seccomp_off);
    if (!strcmp(value,"1")) return tr(T_proc_identity_seccomp_strict);
    if (!strcmp(value,"2")) return tr(T_proc_identity_seccomp_filter);
  }
  return value;
}

static bool identity_visible(void) {
  return resources.page == RESOURCE_IDENTITY && resources.ended && resources.count;
}

static const char *tree_kib(uint64_t amount,char value[24]) {
  if (amount==UINT64_MAX) return "—";
  snprintf(value,24,"%" PRIu64,amount);
  return value;
}

static const char *tree_memory_copy(void) {
  const struct TreeMemory *m = resources.family;
  static char report[4608];
  const struct TreeUsage *total = &m->total;
  bool partial = m->sampled<m->visible || m->unknown;
  size_t used = (size_t)snprintf(report,sizeof report,
      "PID %u · %s · START_TICKS %" PRIu64 "\n%s %u/%u · %s %u · %s %u\n",
      detail_pid,tr(T_proc_family),detail_start,tr(T_proc_family_sampled),m->sampled,m->visible,
      tr(T_proc_family_unknown),m->unknown,tr(T_proc_family_limited),m->limited);
  if (m->sampled && used<sizeof report) {
    char priv[24], swap[24];
    used += (size_t)snprintf(report+used,sizeof report-used,
        "%s (KiB) · PSS %" PRIu64 " · RSS %" PRIu64 " · %s %s · SwapPss %s\n%s %u · PSS %" PRIu64 " KiB\n"
        "PID\tPPID\t%s\tPSS (KiB)\tRSS (KiB)\t%s (KiB)\tSwapPss (KiB)\tSTART_TICKS\t%s\n",
        tr(partial ? T_proc_family_partial : T_proc_family),total->pss,total->rss,
        tr(T_proc_family_private),tree_kib(total->private_rss,priv),tree_kib(total->swap,swap),
        tr(T_proc_family_other),m->sampled-m->count,m->other,
        tr(T_proc_family_depth),tr(T_proc_family_private),tr(T_monitor_name));
    for (unsigned i=0;i<m->count && used<sizeof report;++i) {
      const struct TreeMember *r = &m->top[i];
      used += (size_t)snprintf(report+used,sizeof report-used,
          "%u\t%u\t%u\t%" PRIu64 "\t%" PRIu64 "\t%s\t%s\t%" PRIu64 "\t%s\n",
          r->pid,r->parent,r->depth,r->usage.pss,r->usage.rss,tree_kib(r->usage.private_rss,priv),
          tree_kib(r->usage.swap,swap),r->start,r->name);
    }
  }
  return report;
}

const char *process_view_copy_text(void) {
  if (!can_inspect(detail_process())) return NULL;
  if (tree_memory_visible()) return tree_memory_copy();
  if (descriptor_visible()) {
    static char report[2048];
    size_t used = (size_t)snprintf(report,sizeof report,"PID %u · %s",detail_pid,tr(T_proc_resource_files));
    for (enum DescriptorField field = FD_ID; field < FD_FIELDS && used < sizeof report; ++field) {
      char number[24];
      used += (size_t)snprintf(report+used,sizeof report-used,"\n%s\t%s",tr(descriptor_labels[field]),
                               descriptor_value(field,number));
    }
    return report;
  }
  const struct ResourceRow *socket = socket_selection();
  if (socket) {
    static char report[2048];
    struct SocketFields view = socket_fields(socket);
    size_t used = (size_t)snprintf(report,sizeof report,"PID %u · %s",detail_pid,tr(T_proc_resource_sockets));
    for (unsigned i=0; i<view.count && used<sizeof report; ++i) {
      enum SocketField field = view.fields[i];
      char number[24];
      used += (size_t)snprintf(report+used,sizeof report-used,"\n%s\t%s",tr(socket_caption[field]),
                               socket_value(socket,field,number));
    }
    return report;
  }
  const struct ResourceRow *mapping = mapping_selection();
  if (mapping) {
    static char report[RESOURCE_CELL+380];
    const struct MemoryMapping *map = &mapping->map;
    snprintf(report,sizeof report,"PID %u · %s\n%s\n%s · %s · %" PRIu64 " B\n%s %" PRIu64
             "\n%s %u:%u · %s %" PRIu64,
             detail_pid,tr(T_proc_maps),*mapping->title ? mapping->title : tr(T_proc_maps_anonymous),
             mapping->address,map->rights,map->size,tr(T_proc_fd_offset),map->offset,
             tr(T_io_device),map->major,map->minor,tr(T_files_info_inode),map->inode);
    return report;
  }
  if (resources.page == RESOURCE_ACTIVITY && resources.count) {
    static char report[2048];
    size_t used = (size_t)snprintf(report,sizeof report,"PID %u · %s",detail_pid,tr(T_proc_activity));
    for (unsigned i = 0; i < ACTIVITY_FIELDS && used < sizeof report; ++i) {
      const char *name = tr(activity_fields[i].label);
      if (!activity_fields[i].key) {
        used += (size_t)snprintf(report+used,sizeof report-used,"\n\n%s",name);
      } else {
        char value[32];
        activity_counter_text(i,value,sizeof value);
        used += (size_t)snprintf(report+used,sizeof report-used,"\n%s\t%s",name,value);
      }
    }
    if (resources.notice && used < sizeof report)
      snprintf(report+used,sizeof report-used,"\n\n%s",tr(resources.notice));
    return report;
  }
  if (identity_visible()) {
    static char report[CLIPBOARD_CAPACITY];
    size_t used = (size_t)snprintf(report,sizeof report,"PID %u · %s",detail_pid,tr(T_proc_identity));
    for (size_t i = 0; i < resources.count && used < sizeof report; ++i) {
      const struct ResourceRow *row = &resources.rows[i];
      if (row->kind == 'G') used += (size_t)snprintf(report+used,sizeof report-used,"\n\n%s",tr(row->id));
      else used += (size_t)snprintf(report+used,sizeof report-used,"\n%s\t%s",
                                   row->id ? tr(row->id) : row->title,identity_value(row));
    }
    return report;
  }
  if (resources.page == RESOURCE_CGROUPS && resources.count) {
    static char report[CLIPBOARD_CAPACITY];
    size_t used = (size_t)snprintf(report,sizeof report,"PID %u · %s",detail_pid,tr(T_proc_cgroups));
    for (size_t i = 0; i < resources.count; ++i) {
      const struct ResourceRow *row = &resources.rows[i];
      char caption[RESOURCE_CELL+24];
      cgroup_caption(row,caption,sizeof caption);
      int written = snprintf(report+used,sizeof report-used,"\n%s\t%s",caption,row->title);
      if (written < 0 || (size_t)written >= sizeof report-used) {
        report[used] = 0;
        break;
      }
      used += (size_t)written;
    }
    if (resources.notice)
      snprintf(report+used,sizeof report-used,"\n\n%s",tr(resources.notice));
    return report;
  }
  if (resources.page == RESOURCE_DELETED_FILES && resources.selected < resources.count) {
    static char text[RESOURCE_CELL+320];
    const struct ResourceRow *row = &resources.rows[resources.selected];
    const struct DeletedFile *file = &row->deleted;
    char allocated[32] = "—";
    if (file->has_allocation) snprintf(allocated,sizeof allocated,"%" PRIu64 " B",file->allocated);
    snprintf(text,sizeof text,
             "FD %u\n%s\n%s %u:%u · %s %" PRIu64 "\n%s %" PRIu64 " B\n%s %s",
             row->id,row->title,tr(T_io_device),file->major,file->minor,tr(T_files_info_inode),file->inode,
             tr(T_files_info_size),file->size,tr(T_files_info_allocated),allocated);
    return text;
  }
  if (resources.page == RESOURCE_GPU && resources.selected < resources.count) {
    static char copied[2*RESOURCE_CELL+140];
    const struct ResourceRow *row = &resources.rows[resources.selected];
    if (row->kind == 'M') {
      size_t used = (size_t)snprintf(copied,sizeof copied,"%s",row->title);
      for (unsigned i=0; i<GPU_MEMORY_FIELDS && used<sizeof copied; ++i)
        if (row->gpu.present & (1u<<i))
          used += (size_t)snprintf(copied+used,sizeof copied-used,"\n%s %" PRIu64 " B",
                                   tr(gpu_memory_labels[i]),row->gpu.bytes[i]);
      return copied;
    }
    struct GpuText text = gpu_text(row);
    if (row->kind == 'G')
      snprintf(copied,sizeof copied,"%s\n%s%s%s",text.title,text.detail,
               row->gpu.device_only ? "\n" : "",row->gpu.device_only ? tr(T_proc_gpu_device_only) : "");
    else snprintf(copied,sizeof copied,"%s\n%s%s%s",text.title,text.value,
                  *text.detail ? "\n" : "",text.detail);
    return copied;
  }
  if (resources.page != RESOURCE_LOCATIONS || resources.location_focus < 0) return NULL;
  int slot = resources.location_focus/LOC_ACTIONS;
  return location_enabled(slot*LOC_ACTIONS+LOC_COPY) ? resources.places[slot].path : NULL;
}

static void open_thread_resource(size_t index) {
  if (index >= resources.count || !resources.rows[index].stamped || !can_inspect(detail_process())) return;
  unsigned tid = resources.rows[index].id;
  uint64_t ticks = resources.rows[index].thread_start;
  size_t offset = index >= resources.first ? index-resources.first : 0;
  open_resource_target(RESOURCE_RUNTIME,tid,ticks);
  resources.return_offset = offset;
}

static void open_descriptor_resource(size_t index) {
  if (index >= resources.count || !can_inspect(detail_process())) return;
  const struct ResourceRow *entry = &resources.rows[index];
  if (!*entry->address) return;
  struct DescriptorSelection selection = {.fd=entry->id};
  memcpy(selection.target,entry->title,sizeof selection.target);
  memcpy(selection.target_id,entry->address,sizeof selection.target_id);
  request_descriptor(selection,index >= resources.first ? index-resources.first : 0);
}

static bool resource_selection_key(unsigned key,int width,int h) {
  if (!resources.count) return false;
  size_t chosen = resources.selected < resources.count ? resources.selected : resources.first;
  if (resources.page == RESOURCE_THREADS && (key == KEY_ENTER || key == KEY_KP_ENTER)) {
    open_thread_resource(chosen);
    return true;
  }
  if (resources.page == RESOURCE_SOCKETS && (key == KEY_ENTER || key == KEY_KP_ENTER)) {
    open_socket_resource(chosen);
    return true;
  }
  if (resources.page == RESOURCE_FILES && (key == KEY_ENTER || key == KEY_KP_ENTER)) {
    open_descriptor_resource(chosen);
    return true;
  }
  int visible = resource_rows(0,width,h).rows;
  int step = visible > 0 ? visible : 1;
  size_t last = resources.count-1;
  if (chosen > last) chosen = last;
  switch (key) {
  case KEY_HOME: chosen = 0; break;
  case KEY_END: chosen = last; break;
  case KEY_PAGEUP: case KEY_PAGEDOWN:
    chosen = scroll_step(chosen,last,key == KEY_PAGEUP ? -step : step);
    break;
  case KEY_UP: case KEY_DOWN:
    if (resources.selected < resources.count)
      chosen = scroll_step(chosen,last,key == KEY_UP ? -1 : 1);
    break;
  default: return false;
  }
  resources.selected = chosen;
  if (chosen < resources.first) resources.first = chosen;
  else if (visible > 0 && chosen-resources.first >= (size_t)visible)
    resources.first = chosen-(size_t)visible+1;
  desktop_invalidate();
  return true;
}

static bool selectable_resource_rows(void) {
  return resources.page == RESOURCE_DELETED_FILES || resources.page == RESOURCE_GPU || resources.page == RESOURCE_MAPS ||
         (resources.page == RESOURCE_SOCKETS && resources.socket_details && !resources.socket_open) ||
         (resources.page == RESOURCE_FILES && resources.file_details) ||
         (resources.page == RESOURCE_THREADS && resources.runtime);
}

bool process_view_menu_open(void) { return filter.menu && !detail_pid; }

static void open_filter_menu(void) {
  process_view_end_search();
  list_click=0;
  filter.menu=true;
  filter.menu_focus=filter.state;
  desktop_invalidate();
}

static void apply_filter_item(int item) {
  filter.menu=false;
  if (item==PROCESS_FILTERS) toggle_tree_view();
  else if (item!=(int)filter.state) {
    filter.state=(enum ProcessStateFilter)item;
    first=0;
    list_selection=tree.selection=(struct ProcessIdentity){0};
    reset_filter_index();
    tree.projection_dirty=true;
  }
  desktop_invalidate();
}

static void filter_menu_key(unsigned key,bool reverse) {
  int count=PROCESS_FILTERS+1;
  if (key==KEY_ENTER || key==KEY_KP_ENTER || key==KEY_SPACE) {
    apply_filter_item(filter.menu_focus);
    return;
  }
  if (key==KEY_ESCAPE || key==KEY_BACKSPACE) filter.menu=false;
  else if (key==KEY_HOME) filter.menu_focus=0;
  else if (key==KEY_END) filter.menu_focus=PROCESS_FILTERS;
  else if (key==KEY_UP || key==KEY_DOWN || key==KEY_TAB) {
    bool back=key==KEY_UP || (key==KEY_TAB && reverse);
    filter.menu_focus=(filter.menu_focus+(back ? count-1 : 1))%count;
  }
  desktop_invalidate();
}

static struct ControlRect process_column_bar(int left,int right,int h) {
  int width=right-left;
  int span=width>=560 ? 264 : width>=350 ? 222 : 171;
  return (struct ControlRect){left,h-FOOT+4,span<width ? span : width,FOOT-8};
}

static void change_columns(enum ProcessColumnSet next,int h) {
  if (next==column_set) return;
  saved_sort[column_set].order=order;
  saved_sort[column_set].descending=descending;
  column_set=next;
  order=saved_sort[next].order;
  descending=saved_sort[next].descending;
  list_click=0;
  sort_snapshot();
  first=0;
  int row=selected_row_index(visible_processes());
  if (row>=0) select_process_row(row,h);
  desktop_invalidate();
}

bool process_view_key(unsigned key,bool reverse,int width,int h) {
  if (signal_choice < 0) {
    if (!overview_page()) {
      if (key == KEY_TAB || key == KEY_LEFT || key == KEY_RIGHT) {
        if (can_inspect(detail_process()))
          open_resources(adjacent_resource(resources.page,key == KEY_LEFT || (key == KEY_TAB && reverse)));
        return true;
      }
      if (selectable_resource_rows()) return resource_selection_key(key,width,h);
      return resources.page == RESOURCE_LOCATIONS && location_key(key);
    }
    if (process_view_menu_open()) {
      filter_menu_key(key,reverse);
      return true;
    }
    if (!detail_pid && !filter.focused && key==KEY_TAB) {
      open_filter_menu();
      return true;
    }
    if (!detail_pid && key == KEY_F6) {
      if (reverse) change_columns((column_set+1)%COLUMN_SETS,h);
      else toggle_tree_view();
      return true;
    }
    if (!detail_pid && !filter.focused && process_list_key(key,h)) return true;
    if (key == KEY_DELETE || key == KEY_F7) {
      const struct Process *p=selected_list_process();
      if (!detail_pid && can_signal(p)) select_process(p);
      return open_signal_dialog(key == KEY_F7);
    }
    if (!can_inspect(detail_process())) return false;
    if (key == KEY_TAB || key == KEY_LEFT || key == KEY_RIGHT) {
      resources.choice = adjacent_resource(resources.choice,key == KEY_LEFT || (key == KEY_TAB && reverse));
      desktop_invalidate();
      return true;
    }
    if ((key == KEY_ENTER || key == KEY_KP_ENTER) && resources.choice != RESOURCE_NONE) {
      open_resources(resources.choice);
      return true;
    }
    return false;
  }
  if (key == KEY_ESCAPE || key == KEY_BACKSPACE) choose_signal(SIGNAL_CANCEL);
  else if (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE)
    choose_signal((enum SignalChoice)signal_choice);
  else if (key == KEY_TAB || key == KEY_LEFT || key == KEY_RIGHT) {
    const struct Process *p = detail_process();
    int step = key == KEY_LEFT || (key == KEY_TAB && reverse) ? SIGNAL_CHOICES-1 : 1;
    do {
      signal_choice = (signal_choice+step)%SIGNAL_CHOICES;
    } while (!signal_enabled((enum SignalChoice)signal_choice,p));
    desktop_invalidate();
  }
  return true;
}
struct Columns { int name, cpu, rss, change, virt, threads, state, user; bool wide; };
static struct Columns columns(int x, int right) {
  int width=right-x;
  bool wide=width>=552;
  int user=wide ? right-86 : right;
  int state=width>=426 ? user-110 : right;
  int threads=width>=656 ? state-88 : state;
  int virt=width>=784 ? threads-124 : threads;
  int change=width>=888 ? virt-104 : virt;
  int rss=change-(width>=426 ? 98 : width>=300 ? 87 : 83);
  int cpu=rss-(width>=426 ? 82 : width>=300 ? 68 : 65);
  return (struct Columns){x+(width>=300 ? 68 : 62),cpu,rss,change,virt,threads,state,user,wide};
}
static void detail_cell(int x, int y, int right, const char *key, const char *value) {
  int pixels=linux_font_pixels(15);
  control_fit_caption((struct ControlRect){x,y-3,right-x,21},key,DIM,pixels,false);
  control_fit_caption((struct ControlRect){x,y+19,right-x,22},value,INK,pixels,false);
}
static bool stacked_choices(int x,int right) {
  return signal_suspend!=SIGNAL_CANCEL || right-x<425;
}
static struct ControlRect choice_button(int x,int right,enum SignalChoice choice) {
  bool stacked=stacked_choices(x,right);
  int stride=(right-x-18)/(stacked ? 2 : 3);
  int column=choice==SIGNAL_CANCEL ? 0 : choice==SIGNAL_KILL ? 2 : 1;
  int y=154;
  if (stacked && (choice==SIGNAL_TERM || choice==SIGNAL_KILL)) {
    --column;
    y+=44;
  }
  int width=stacked && choice==SIGNAL_CANCEL && signal_suspend==SIGNAL_CANCEL ? right-x-24 : stride-6;
  return (struct ControlRect){x+12+column*stride,y,width,36};
}
static void draw_signal_dialog(int x,int right,const struct Process *p) {
  bool available=can_signal(p);
  control_card(x,56,right-x,stacked_choices(x,right) ? 192 : 148);
  unsigned title=signal_suspend!=SIGNAL_CANCEL ? T_proc_signal_manage : T_proc_signal_dialog;
  control_fit_caption((struct ControlRect){x+14,63,right-x-28,30},tr(title),INK,20,false);
  control_wrapped_hint((struct ControlRect){x+14,98,right-x-28,54},tr(available ? T_proc_signal_warning : T_proc_gone));
  for (enum SignalChoice choice = SIGNAL_CANCEL; choice < SIGNAL_CHOICES; ++choice) {
    if (!signal_enabled(choice,p)) continue;
    struct ControlRect r = choice_button(x,right,choice);
    bool primary=!available || signal_choice==(int)choice;
    const char *caption=tr(signal_options[choice].label);
    if (text_width_pixels(caption,12)>r.w-36) {
      control_face(r.x,r.y,r.w,r.h,primary);
      control_fit_caption((struct ControlRect){r.x+3,r.y,r.w-6,r.h},caption,primary ? ON_ACCENT : INK,13,true);
    } else control_action(r.x,r.y,r.w,signal_options[choice].icon,caption,primary);
  }
}
static void draw_signal_status(int x,int right,int h,const struct Process *p) {
  bool same = action.pid == detail_pid && action.start == detail_start;
  if (same && action.child > 0) {
    linux_activity(x,h-36,ACCENT);
    label(x+24,h-31,tr(T_proc_signal_sending),DIM,1,right);
  } else if (same && action.notice && (action.notice != T_proc_gone || p)) {
    label(x,h-31,tr(action.notice),DIM,1,right);
  }
}
static struct ControlRect resource_button(int left,struct ResourceTabs tabs,enum ResourcePage page) {
  int index = 0;
  for (enum ResourcePage before = RESOURCE_FILES; before < page; ++before)
    if (has_resource_tab(before)) ++index;
  int column = index%tabs.columns;
  for (int i = 0; i < column; ++i) left += tabs.width[i]+8;
  return (struct ControlRect){left,RESOURCE_TAB_TOP+(index/tabs.columns)*RESOURCE_TAB_STEP,tabs.width[column],36};
}

static void draw_resource_buttons(int x,struct ResourceTabs tabs) {
  enum ResourcePage focused = resources.page == RESOURCE_FILE_DETAIL ? RESOURCE_FILES :
                              resources.page != RESOURCE_NONE ? resources.page : resources.choice;
  for (enum ResourcePage page = RESOURCE_FILES; page < RESOURCE_END; ++page) {
    if (!has_resource_tab(page)) continue;
    struct ControlRect r = resource_button(x,tabs,page);
    const char *name = tr(resource_labels[page].name);
    int width = text_width(name);
    if (width+36 <= r.w) control_action(r.x,r.y,r.w,resource_labels[page].icon,name,focused == page);
    else {
      unsigned short_name = resource_labels[page].short_name;
      if (short_name && width+10 > r.w) {
        name = tr(short_name);
        width = text_width(name);
      }
      if (width+10 > r.w)
        control_icon_action(r,resource_labels[page].icon,resource_labels[page].name,focused == page);
      else {
        control_face(r.x,r.y,r.w,r.h,focused == page);
        row_label(r.x+5,r.y,r.w-10,r.h,name,focused == page ? PAPER : INK,1,true);
        control_hint(r,resource_labels[page].name);
      }
    }
  }
}

static struct ControlRect location_button(int x,int right,int focus) {
  int col = focus%LOC_ACTIONS == LOC_COPY ? 1 : 0;
  int y = resource_tabs(right-x).body+focus/LOC_ACTIONS*LOCATION_STEP+45;
  return (struct ControlRect){right-50-(1-col)*48,y,40,36};
}

static void draw_locations(int x,int right,bool busy) {
  static const unsigned states[] = {
    [LOC_UNREACHABLE]=T_proc_location_unreachable, [LOC_PERMISSION]=T_files_permission,
    [LOC_UNAVAILABLE]=T_monitor_no_reading, [LOC_IO]=T_monitor_unavailable,
  };
  int body = resource_tabs(right-x).body;
  for (int i = 0; i < LOC_COUNT; ++i) {
    const struct ProcessLocation *place = &resources.places[i];
    int top = body+i*LOCATION_STEP;
    control_card(x,top,right-x,LOCATION_HEIGHT);
    label(x+12,top+9,tr(i == LOC_EXE ? T_proc_location_exe : T_proc_location_cwd),INK,1,right-12);
    unsigned status = place->state == LOC_EMPTY ? (busy ? T_monitor_loading : T_monitor_no_reading) :
                      place->state == LOC_OK ? 0 : states[place->state];
    if (place->path && !place->text_path) status = T_proc_location_nontext;
    if (place->path) {
      char line[PATH_MAX];
      size_t n = strlen(place->path);
      for (size_t j = 0; j < n; ++j) {
        unsigned char c = (unsigned char)place->path[j];
        line[j] = c < 32 || c == 127 ? ' ' : (char)c;
      }
      line[n] = 0;
      row_label(x+12,top+26,right-x-24,23,line,INK,1,false);
    }
    if (status)
      label(x+12,top+(place->path ? 52 : 34),tr(status),DIM,1,
            place->text_path ? location_button(x,right,i*LOC_ACTIONS).x-8 : right-12);
    for (int action = 0; action < LOC_ACTIONS; ++action) {
      int focus = i*LOC_ACTIONS+action;
      if (!location_enabled(focus)) continue;
      struct ControlRect r = location_button(x,right,focus);
      unsigned caption = action == LOC_COPY ? T_files_copy_path :
                         i == LOC_EXE ? T_files_open_parent : T_proc_location_open;
      control_icon_action(r,action == LOC_COPY ? IC_COPY : IC_FOLDER,caption,
                          focus == resources.location_focus);
    }
  }
}

static void draw_process_title(int x,int right,const struct Process *p) {
  char title[144];
  if (resources.thread)
    snprintf(title,sizeof title,"PID %u · TID %u",detail_pid,resources.thread);
  else
    snprintf(title, sizeof title, "PID %u  %s", detail_pid, p ? p->name : "");
  control_detail_title(x, right - 36, title, T_back);
}

static void draw_thread(const struct ResourceRow *entry,int x,int y,int w) {
  char cpu[60], activity[RESOURCE_CELL+80];
  const char *unit = resources.thread_order == THREAD_LIVE ? "%" : " s";
  if (*entry->last_cpu)
    snprintf(cpu,sizeof cpu,"%s%s · CPU %s",entry->cpu_value,unit,entry->last_cpu);
  else snprintf(cpu,sizeof cpu,"%s%s",entry->cpu_value,unit);
  const char *state = state_text(entry->thread_state);
  if (*entry->address) snprintf(activity,sizeof activity,"%s · %s",state,entry->address);
  else snprintf(activity,sizeof activity,"%s",state);
  int width = text_width(cpu)+3;
  if (width > w*2/3) width = w*2/3;
  row_label(x,y,w-width-8,21,entry->title,INK,1,false);
  row_label(x+w-width,y,width,21,cpu,INK,1,false);
  row_label(x,y+21,w,21,activity,DIM,1,false);
}

static const char *runtime_caption(const char *name) {
  static const struct { const char *key; unsigned title; } labels[] = {
    {"runtime",T_proc_sched_runtime}, {"runqueue_wait",T_proc_sched_wait},
    {"timeslices",T_proc_sched_slices}, {"voluntary",T_proc_sched_voluntary},
    {"involuntary",T_proc_sched_involuntary},
    {"policy",T_proc_sched_policy}, {"last_cpu",T_proc_sched_last_cpu},
    {"cpuset",T_proc_sched_cpus}, {"cpu_mask",T_proc_sched_mask},
    {"rt_priority",T_proc_sched_rt}, {"io_class",T_proc_sched_io}, {"io_level",T_proc_sched_io_level},
    {"Max cpu time",T_proc_limit_cpu}, {"Max file size",T_proc_limit_file_size},
    {"Max data size",T_proc_limit_data}, {"Max stack size",T_proc_limit_stack},
    {"Max core file size",T_proc_limit_core}, {"Max resident set",T_proc_rss},
    {"Max processes",T_proc_limit_processes}, {"Max open files",T_proc_resource_files},
    {"Max locked memory",T_proc_limit_locked}, {"Max address space",T_proc_limit_address},
    {"Max file locks",T_proc_limit_locks}, {"Max pending signals",T_proc_limit_signals},
    {"Max msgqueue size",T_proc_limit_queue}, {"Max nice priority",T_proc_limit_nice},
    {"Max realtime priority",T_proc_sched_rt}, {"Max realtime timeout",T_proc_limit_rt_timeout},
  };
  for (size_t i = 0; i < sizeof labels/sizeof *labels; ++i)
    if (!strcmp(labels[i].key,name)) return tr(labels[i].title);
  return !strcmp(name,"nice") ? "Nice" : name;
}
static const char *runtime_value(const char *key,const char *value) {
  if (!*value) return "—";
  if (!strcmp(value,"unlimited")) return tr(T_proc_limit_unlimited);
  if (strcmp(key,"io_class")) return value;
  if (!strcmp(value,"none")) return tr(T_proc_sched_io_default);
  if (!strcmp(value,"realtime")) return tr(T_proc_sched_io_rt);
  if (!strcmp(value,"best-effort")) return tr(T_proc_sched_io_be);
  if (!strcmp(value,"idle")) return tr(T_proc_idle);
  if (!strcmp(value,"permission_denied")) return tr(T_files_permission);
  return tr(T_unknown);
}
static void draw_runtime(const struct ResourceRow *entry,struct ControlRect row,size_t index) {
  int left = row.x+9, values = row.x+row.w*44/100, column = (row.x+row.w-values)/2;
  if (entry->kind == 'G') {
    control_face(row.x,row.y+2,row.w,row.h-4,false);
    bool limits = !strcmp(entry->title,"limits");
    row_label(left,row.y,values-left-4,row.h,tr(limits ? T_proc_limit_group : T_proc_sched_group),INK,1,false);
    if (limits) {
      row_label(values,row.y,column-8,row.h,tr(T_proc_limit_soft),DIM,1,false);
      row_label(values+column,row.y,column-8,row.h,tr(T_proc_limit_hard),DIM,1,false);
    }
    return;
  }
  list_view_row_draw(row,false,index%2 != 0);
  if (entry->kind == 'K') {
    row_label(left,row.y,values-left-4,row.h,runtime_caption(entry->title),DIM,1,false);
    row_label(values,row.y,row.x+row.w-values-8,row.h,runtime_value(entry->title,entry->address),INK,1,false);
    return;
  }
  char fields[RESOURCE_CELL];
  strcpy(fields,entry->address);
  char *unit = fields;
  const char *soft = strsep(&unit,"\t"), *hard = strsep(&unit,"\t");
  if (!hard || !unit) return;
  if (!strcmp(unit,"bytes")) unit = "B";
  else if (!strcmp(unit,"seconds")) unit = "s";
  else if (!strcmp(unit,"us")) unit = "µs";
  else if (!strcmp(unit,"files") || !strcmp(unit,"processes") ||
           !strcmp(unit,"locks") || !strcmp(unit,"signals")) unit = "";
  row_label(left,row.y,values-left-4,*unit ? 22 : row.h,runtime_caption(entry->title),INK,1,false);
  if (*unit) row_label(left,row.y+21,values-left-4,21,unit,DIM,1,false);
  row_label(values,row.y,column-8,row.h,runtime_value("",soft),INK,1,false);
  row_label(values+column,row.y,column-8,row.h,runtime_value("",hard),INK,1,false);
}

static void memory_value(unsigned field,char *value,size_t size) {
  if (resources.breakdown.present & (UINT32_C(1)<<field))
    memory_text(value,size,resources.breakdown.kib[field]);
  else snprintf(value,size,"—");
}

static void draw_memory_summary(int x,int right,int top) {
  int width = (right-x-8)/2;
  for (unsigned field = MEMORY_RESIDENT; field < MEMORY_DETAILS; ++field) {
    int left = x+(int)field*(width+8);
    char value[48];
    memory_value(field,value,sizeof value);
    control_card(left,top,width,51);
    const char *title=tr(memory_fields[field].label);
    if (text_width_pixels(title,12)>width-18) title=field==MEMORY_RESIDENT ? "MEM" : "PSS";
    detail_cell(left+10,top+7,left+width-8,title,value);
  }
  unsigned source = resources.breakdown.source == MEMORY_ROLLUP ?
                    T_proc_memory_rollup : T_proc_memory_maps;
  char sources[128];
  snprintf(sources,sizeof sources,"%s%s",tr(source),
           resources.breakdown.present & ((1u<<MEMORY_STATUS_END)-(1u<<MEMORY_PEAK_RSS)) ? " · status" : "");
  control_fit_caption((struct ControlRect){x+8,top+52,right-x-16,21},sources,DIM,14,false);
}

static void draw_tree_summary(int x,int right,int top) {
  const struct TreeMemory *m = resources.family;
  const uint64_t totals[] = {m->total.pss,m->total.rss,m->total.private_rss,m->total.swap};
  const char *names[] = {"PSS","RSS",tr(T_proc_family_private),"SwapPss"};
  int cell = (right-x+6)/4;
  for (int i=0;i<4;++i) {
    int left = x+i*cell;
    char amount[48];
    memory_text(amount,sizeof amount,totals[i]);
    control_card(left,top,cell-6,51);
    control_fit_caption((struct ControlRect){left+7,top+3,cell-20,20},names[i],DIM,13,false);
    control_fit_caption((struct ControlRect){left+7,top+23,cell-20,23},amount,i==0 ? ACCENT : INK,15,false);
  }
  bool partial = m->sampled<m->visible || m->unknown;
  char text[384];
  int used = snprintf(text,sizeof text,"%s · %s %u/%u",tr(partial ? T_proc_family_partial : T_proc_family),
                      tr(T_proc_family_sampled),m->sampled,m->visible);
  if (partial && used>0 && (size_t)used<sizeof text)
    snprintf(text+used,sizeof text-used," · %s %u · %s %u",tr(T_proc_family_unknown),m->unknown,
             tr(T_proc_family_limited),m->limited);
  control_fit_caption((struct ControlRect){x+5,top+53,right-x-10,26},text,partial ? WARNING_INK : DIM,14,false);
}

static void draw_tree_member(struct ControlRect row,size_t index) {
  const struct TreeMemory *m = resources.family;
  const struct TreeMember *r = &m->top[index];
  char text[160], amount[48];
  list_view_row_draw(row,false,index%2 != 0);
  int left = row.x+8, right = row.x+row.w-8;
  int mid = left+(right-left)*55/100;
  control_ellipsis((struct ControlRect){left,row.y+2,mid-left-6,21},*r->name ? r->name : "—",INK,15);
  snprintf(text,sizeof text,"PID %u  ·  %s %u",r->pid,tr(T_proc_family_depth),r->depth);
  control_fit_caption((struct ControlRect){left,row.y+23,mid-left-6,20},text,DIM,12,false);
  double share = m->total.pss ? (double)r->usage.pss/m->total.pss : 0;
  memory_text(amount,sizeof amount,r->usage.pss);
  snprintf(text,sizeof text,"PSS  %s  ·  %.1f%%",amount,share*100);
  control_fit_caption((struct ControlRect){mid,row.y+2,right-mid,21},text,ACCENT,14,false);
  memory_text(amount,sizeof amount,r->usage.rss);
  snprintf(text,sizeof text,"RSS  %s",amount);
  control_fit_caption((struct ControlRect){mid,row.y+23,right-mid,20},text,DIM,12,false);
  rect(mid,row.y+43,right-mid,3,LINE);
  if (share>0) rect(mid,row.y+43,1+(int)((right-mid-1)*share),3,ACCENT);
}

static void draw_memory_metric(struct ControlRect row,size_t index) {
  unsigned field = (unsigned)index+MEMORY_DETAILS;
  char value[48];
  memory_value(field,value,sizeof value);
  int left = row.x+9, values = row.x+row.w*64/100;
  list_view_row_draw(row,false,index%2 != 0);
  int pixels=linux_font_pixels(15);
  const char *name=tr(memory_fields[field].label);
  while (pixels>12 && text_width_pixels(name,pixels)>values-left-6) --pixels;
  control_ellipsis((struct ControlRect){left,row.y,values-left-6,row.h},name,DIM,pixels);
  control_fit_caption((struct ControlRect){values,row.y,row.x+row.w-values-8,row.h},value,INK,linux_font_pixels(15),false);
}

static void draw_activity_counter(struct ControlRect row,unsigned field) {
  const char *caption = tr(activity_fields[field].label);
  if (!activity_fields[field].key) {
    control_card(row.x,row.y+4,row.w,row.h-8);
    row_label(row.x+10,row.y,row.w-20,row.h,caption,ACCENT,1,false);
    return;
  }
  char value[32];
  activity_counter_text(field,value,sizeof value);
  int right = row.x+row.w-10;
  int column = right-text_width(value)-4;
  list_view_row_draw(row,false,field%2 != 0);
  row_label(row.x+10,row.y,column-row.x-18,row.h,caption,DIM,1,false);
  row_label(column,row.y,right-column,row.h,value,INK,1,false);
}

static void draw_deleted_summary(int x,int right,int top) {
  char allocated[32] = "—", summary[160];
  if (!resources.deleted.incomplete)
    monitor_format_bytes(allocated,sizeof allocated,resources.deleted.allocated);
  snprintf(summary,sizeof summary,tr(T_proc_deleted_summary),resources.deleted.files,allocated);
  control_card(x,top,right-x,DELETED_FILE_HEADER-8);
  row_label(x+10,top,right-x-20,DELETED_FILE_HEADER-8,summary,INK,1,false);
}

static void draw_deleted_file(const struct ResourceRow *entry,struct ControlRect row) {
  const struct DeletedFile *file = &entry->deleted;
  char size[32], allocated[32] = "—", metadata[176];
  monitor_format_bytes(size,sizeof size,file->size);
  if (file->has_allocation) monitor_format_bytes(allocated,sizeof allocated,file->allocated);
  int left = row.x+93, width = row.w-103;
  row_label(left,row.y,width,21,entry->title,INK,1,false);
  snprintf(metadata,sizeof metadata,"%s %s · %s %s",tr(T_files_info_allocated),allocated,tr(T_files_info_size),size);
  row_label(left,row.y+21,width,21,metadata,DIM,1,false);
  snprintf(metadata,sizeof metadata,"%s %u:%u · %s %" PRIu64,tr(T_io_device),file->major,file->minor,
           tr(T_files_info_inode),file->inode);
  row_label(left,row.y+42,width,21,metadata,DIM,1,false);
}

static void draw_gpu_resource(const struct ResourceRow *entry,struct ControlRect row) {
  int left = row.x+10, width = row.w-20;
  if (entry->kind == 'M') {
    int columns = gpu_columns(row.w), column = width/columns;
    row_label(left,row.y,width,22,entry->title,INK,1,false);
    for (int i=0; i<GPU_MEMORY_FIELDS; ++i) {
      char amount[32] = "—";
      if (entry->gpu.present & (1u<<i)) monitor_format_bytes(amount,sizeof amount,entry->gpu.bytes[i]);
      int x = left+(i%columns)*column, y = row.y+21+(i/columns)*38;
      row_label(x,y,column-6,18,tr(gpu_memory_labels[i]),DIM,1,false);
      row_label(x,y+18,column-6,20,amount,INK,1,false);
    }
    return;
  }
  struct GpuText text = gpu_text(entry);
  if (entry->kind == 'G') {
    row_label(left,row.y,width,19,text.title,ACCENT,1,false);
    row_label(left,row.y+19,width,19,text.detail,DIM,1,false);
    if (entry->gpu.device_only)
      row_label(left,row.y+38,width,19,tr(T_proc_gpu_device_only),DIM,1,false);
    return;
  }
  int value_width = text_width(text.value)+14;
  row_label(left,row.y+3,width-value_width,24,text.title,INK,1,false);
  row_label(left+width-value_width,row.y+3,value_width,24,text.value,INK,1,true);
  int track = entry->kind == 'N' && entry->gpu.has_rate ? width/4 : 0;
  if (*text.detail)
    row_label(left,row.y+31,width-(track ? track+8 : 0),23,text.detail,DIM,1,false);
  if (track) {
    int fill = track*(int)entry->gpu.rate/1000;
    rounded(left+width-track,row.y+39,track,6,3,LINE);
    if (fill) rounded(left+width-track,row.y+39,fill,6,fill < 6 ? fill/2 : 3,ACCENT);
  }
}

static void draw_resource_field(struct ControlRect row,size_t index,const char *caption,const char *value) {
  list_view_row_draw(row,false,index%2 != 0);
  if (row.h == SOCKET_STACKED_ROW) {
    row_label(row.x+9,row.y+2,row.w-18,20,caption,DIM,1,false);
    row_label(row.x+9,row.y+21,row.w-18,26,value,INK,1,false);
  } else {
    int split = row.w*2/5;
    row_label(row.x+9,row.y,split-15,row.h,caption,DIM,1,false);
    row_label(row.x+split,row.y,row.w-split-10,row.h,value,INK,1,false);
  }
}

static void draw_socket_details(const struct ResourceRow *entry,struct ListView list) {
  struct SocketFields view = socket_fields(entry);
  for (int i = 0; i < list.rows && resources.first+(size_t)i < view.count; ++i) {
    size_t index = resources.first+(size_t)i;
    enum SocketField field = view.fields[index];
    char number[24];
    draw_resource_field(list_view_row(list,i),index,tr(socket_caption[field]),socket_value(entry,field,number));
  }
}

static void draw_socket_row(const struct ResourceRow *entry,struct ControlRect row) {
  int x = row.x+93, width = row.w-126;
  const char *description = entry->socket.decoded ? entry->title : tr(T_proc_socket_unresolved);
  if (*entry->address) {
    const char *remote = entry->address+entry->socket.remote;
    char endpoints[RESOURCE_CELL+8];
    snprintf(endpoints,sizeof endpoints,"%s%s%s",entry->address,*remote ? " → " : "",remote);
    row_label(x,row.y,width,21,description,INK,1,false);
    row_label(x,row.y+21,width,21,endpoints,DIM,1,false);
  } else row_label(x,row.y,width,row.h,description,INK,1,false);
  linux_icon(IC_FORWARD,row.x+row.w-21,row.y+14,14,ACCENT,0);
}

static void draw_mapping_row(const struct ResourceRow *entry,struct ControlRect row) {
  const struct MemoryMapping *map = &entry->map;
  int left = row.x+9, width = row.w-18;
  char amount[56], metadata[240];
  snprintf(amount,sizeof amount,"%s · %" PRIu64 " KiB",map->rights,map->size/1024);
  int amount_width = text_width(amount)+6;
  row_label(left,row.y+2,width-amount_width,21,
            *entry->title ? entry->title : tr(T_proc_maps_anonymous),INK,1,false);
  row_label(left+width-amount_width,row.y+2,amount_width,21,amount,ACCENT,1,true);
  row_label(left,row.y+23,width,20,entry->address,DIM,1,false);
  snprintf(metadata,sizeof metadata,"%s %" PRIu64 " · %s %u:%u · %s %" PRIu64,
           tr(T_proc_fd_offset),map->offset,tr(T_io_device),map->major,map->minor,
           tr(T_files_info_inode),map->inode);
  row_label(left,row.y+43,width,20,metadata,DIM,1,false);
}

static void draw_resources(int x,int right,int h,const struct Process *p,const struct ScrollBarInput *input) {
  const struct ResourceRow *socket = socket_selection();
  bool descriptor = descriptor_visible();
  bool copy = can_inspect(p) && (tree_memory_visible() || socket || descriptor || mapping_selection() || identity_visible() ||
      ((resources.page == RESOURCE_ACTIVITY || resources.page == RESOURCE_CGROUPS) && resources.count));
  if (thread_rank_available()) {
    struct ControlRect r = thread_rank_button(right);
    struct ControlRect live = thread_live_button(right);
    draw_process_title(x,live.x+30,p);
    control_action(live.x,live.y,live.w,IC_DOWN,"CPU %",resources.thread_order == THREAD_LIVE);
    control_action(r.x,r.y,r.w,IC_DOWN,tr(T_proc_threads_top_cpu),resources.thread_order == THREAD_TOTAL);
  } else draw_process_title(x,copy ? right-54 : right,p);
  if (copy) control_icon_action(resource_copy_button(right),IC_COPY,T_clipboard_copy,false);
  struct ResourceTabs tabs = resource_tabs(right-x);
  draw_resource_buttons(x,tabs);
  bool busy = resources.child > 0 || resources.queued;
  if (busy) linux_activity(right-26,17,ACCENT);
  else control_icon_action((struct ControlRect){right-34,10,34,34},IC_RELOAD,T_hardware_refresh,false);
  if (!p || !p->state) {
    label(x,tabs.body+7,tr(p ? T_proc_private : T_proc_gone),DIM,1,right);
    return;
  }
  if (resources.page == RESOURCE_LOCATIONS) {
    draw_locations(x,right,busy);
    if (resources.notice) label(x,h-29,tr(resources.notice),DIM,1,right);
    return;
  }
  if (tree_memory_visible()) draw_tree_summary(x,right,tabs.body);
  if (resources.page == RESOURCE_MEMORY && resources.count)
    draw_memory_summary(x,right,tabs.body);
  if (resources.page == RESOURCE_DELETED_FILES && resources.count)
    draw_deleted_summary(x,right,tabs.body);
  struct ListView list = resource_rows(x,right,h);
  process_view_scroll_to(resources.first,right-x,h);
  if (socket || descriptor) {
    if (socket) draw_socket_details(socket,list);
    else for (int i = 0; i < list.rows && resources.first+(size_t)i < FD_FIELDS; ++i) {
      size_t field = resources.first+(size_t)i;
      char number[24];
      draw_resource_field(list_view_row(list,i),field,tr(descriptor_labels[field]),descriptor_value(field,number));
    }
    scroll_bar_draw(process_view_bar(x,right,h),input);
    if (resources.notice) label(x,h-29,tr(resources.notice),DIM,1,right);
    return;
  }
  for (int i = 0; i < list.rows && resources.first+(size_t)i < resources.count; ++i) {
    size_t index = resources.first+(size_t)i;
    struct ControlRect row = list_view_row(list,i);
    if (resources.page == RESOURCE_TREE_MEMORY) {
      draw_tree_member(row,index);
      continue;
    }
    if (resources.page == RESOURCE_MEMORY) {
      draw_memory_metric(row,index);
      continue;
    }
    if (resources.page == RESOURCE_ACTIVITY) {
      draw_activity_counter(row,(unsigned)index);
      continue;
    }
    const struct ResourceRow *entry = &resources.rows[index];
    if (resources.page == RESOURCE_IDENTITY) {
      if (entry->kind == 'G') {
        control_face(row.x,row.y+2,row.w,row.h-4,false);
        row_label(row.x+9,row.y,row.w-18,row.h,tr(entry->id),INK,1,false);
      } else draw_resource_field(row,index,entry->id ? tr(entry->id) : entry->title,identity_value(entry));
      continue;
    }
    if (resources.page == RESOURCE_RUNTIME) {
      draw_runtime(entry,row,index);
      continue;
    }
    list_view_row_draw(row,resources.selected == index,index%2 != 0);
    if (resources.page == RESOURCE_GPU) {
      draw_gpu_resource(entry,row);
      continue;
    }
    if (resources.page == RESOURCE_MAPS) {
      draw_mapping_row(entry,row);
      continue;
    }
    if (resources.page == RESOURCE_CGROUPS) {
      char caption[RESOURCE_CELL+24], amount[32];
      const char *value = entry->title;
      if (entry->id == CGROUP_MEMORY || entry->id == CGROUP_MEMORY_LIMIT) {
        const char *tail = value;
        uint64_t bytes;
        if (decimal(&tail,' ',UINT64_MAX,&bytes) && !strcmp(tail,"B")) {
          monitor_format_bytes(amount,sizeof amount,bytes);
          value = amount;
        }
      }
      cgroup_caption(entry,caption,sizeof caption);
      row_label(row.x+9,row.y,row.w-18,21,caption,DIM,1,false);
      row_label(row.x+9,row.y+21,row.w-18,21,value,INK,1,false);
      continue;
    }
    bool thread = resources.page == RESOURCE_THREADS;
    char id[24];
    snprintf(id,sizeof id,"%s %u",thread ? "TID" : "FD",entry->id);
    row_label(x+9,row.y,78,row.h,id,DIM,1,false);
    if (resources.page == RESOURCE_DELETED_FILES) draw_deleted_file(entry,row);
    else if (resources.page == RESOURCE_SOCKETS && resources.socket_details) draw_socket_row(entry,row);
    else if (resources.page == RESOURCE_FILES && resources.file_details) {
      row_label(x+93,row.y,row.w-125,row.h,entry->title,INK,1,false);
      if (*entry->address) linux_icon(IC_FORWARD,row.x+row.w-21,row.y+14,14,ACCENT,0);
    }
    else if (thread) {
      int arrow = entry->stamped ? 23 : 0;
      draw_thread(entry,x+93,row.y,row.w-103-arrow);
      if (arrow) linux_icon(IC_FORWARD,row.x+row.w-21,row.y+14,14,ACCENT,0);
    }
    else if (*entry->address) {
      row_label(x+93,row.y,row.w-103,21,entry->title,INK,1,false);
      row_label(x+93,row.y+21,row.w-103,21,entry->address,DIM,1,false);
    } else row_label(x+93,row.y,row.w-103,row.h,entry->title,INK,1,false);
  }
  scroll_bar_draw(process_view_bar(x,right,h),input);
  if (!resources.count && !resources.notice) {
    unsigned empty = resources.page == RESOURCE_DELETED_FILES ? T_proc_deleted_empty :
                     resources.page == RESOURCE_GPU ? T_proc_gpu_empty : T_monitor_no_reading;
    label(x,(tree_memory_visible() ? list.area.y : tabs.body)+7,tr(busy ? T_monitor_loading : empty),DIM,1,right);
  }
  if (resources.notice)
    label(x,h-29,tr(resources.notice),DIM,1,right);
  else if (resources.count && resources.page != RESOURCE_ACTIVITY && resources.page != RESOURCE_CGROUPS &&
           resources.page != RESOURCE_IDENTITY) {
    char count[192];
    size_t end = resources.first+(size_t)list.rows;
    if (end > resources.count) end = resources.count;
    snprintf(count,sizeof count,"%zu–%zu / %zu",resources.first+1,end,resources.count);
    if (tree_memory_visible() && resources.family->sampled>resources.count) {
      char other[48];
      memory_text(other,sizeof other,resources.family->other);
      size_t used = strlen(count);
      snprintf(count+used,sizeof count-used," · %s %u · PSS %s",tr(T_proc_family_other),
               resources.family->sampled-resources.family->count,other);
    }
    label(x,h-29,count,DIM,1,right);
  }
}

static const char *metric_title(enum Sort field) {
  switch (field) {
  case BY_CPU: return "CPU";
  case BY_RSS: return tr(T_monitor_memory);
  case BY_RSS_CHANGE: return tr(T_proc_rss_change);
  case BY_VIRTUAL: return tr(T_proc_virtual);
  case BY_AGE: return tr(T_proc_elapsed);
  case BY_CPU_TIME: return tr(T_proc_limit_cpu);
  case BY_MINOR: return tr(T_proc_minor_short);
  case BY_MAJOR: return tr(T_proc_major_short);
  default: return "";
  }
}

static const char *metric_text(char *buf,size_t cap,enum Sort field,const struct Process *p,
                               uint64_t now,uint64_t hz) {
  if (!p->state) return "—";
  switch (field) {
  case BY_CPU: cpu_text(buf,cap,p->cpu); break;
  case BY_RSS: memory_text(buf,cap,p->rss); break;
  case BY_RSS_CHANGE: memory_change_text(buf,cap,p->rss_change); break;
  case BY_VIRTUAL: memory_text(buf,cap,p->virt); break;
  case BY_MINOR: case BY_MAJOR:
    if (!p->has_faults) return "—";
    snprintf(buf,cap,"%" PRIu64,field==BY_MINOR ? p->minflt : p->majflt);
    break;
  case BY_CPU_TIME: case BY_AGE: {
    if (field==BY_AGE && (!hz || now<p->start)) return "—";
    uint64_t t=field==BY_AGE ? (now-p->start)/hz : p->seconds;
    snprintf(buf,cap,"%" PRIu64 ":%02" PRIu64 ":%02" PRIu64,t/3600,t/60%60,t%60);
    break;
  }
  default: return "—";
  }
  return buf;
}

static const char *process_owner(const struct Process *p);
static const enum ResourcePage overview_links[]={RESOURCE_THREADS,RESOURCE_FILES,RESOURCE_SOCKETS};
struct OverviewLayout {
  struct ControlRect buttons[4];
  int base,row,metrics,related;
  bool stacked;
};
static struct ControlRect overview_refresh(int right) {
  return (struct ControlRect){right-86,12,86,33};
}
static struct OverviewLayout overview_layout(int x,int right,int h) {
  struct OverviewLayout layout={0};
  struct ControlRect back=control_detail_back(x);
  layout.buttons[3]=overview_refresh(right);
  int stride=(layout.buttons[3].x-back.x-back.w-6)/3;
  if (stride>91) stride=91;
  for (int i=0;i<3;++i)
    layout.buttons[i]=(struct ControlRect){layout.buttons[3].x-(3-i)*stride,12,stride-5,33};
  if (stride<72) {
    // 將結束按鈕多出的空間讓給較長的強制結束標籤。
    int extra=layout.buttons[1].w-36;
    if (extra>0) {
      layout.buttons[0].w+=extra;
      layout.buttons[1].x+=extra;
      layout.buttons[1].w-=extra;
    }
  }
  layout.stacked=layout.buttons[0].x-x<306;
  layout.base=layout.stacked ? 98 : 68;
  if (h<330 && layout.stacked) layout.base=78;
  layout.row=(h-layout.base-72)/10;
  if (layout.row<14) layout.row=14;
  if (layout.row>23) layout.row=23;
  layout.metrics=layout.base+5*layout.row+12;
  layout.related=layout.metrics+5*layout.row+14;
  return layout;
}
static struct ControlRect overview_link(int x,int right,int y,int slot) {
  int left=right-x<365 ? x+(right-x-208)/2 : right-221;
  return (struct ControlRect){left+slot*71,y+7,66,26};
}
static void overview_field(int x,int y,int w,int h,unsigned title,const char *value) {
  if (!*value) value="—";
  int split=w*42/100;
  int label=text_width_pixels(tr(title),12)+7, amount=text_width_pixels(value,12)+2;
  if (label>split) split=label;
  if (split>w-amount) {
    bool number=(*value>='0' && *value<='9') || *value=='-';
    split=number || label+amount<=w ? w-amount : label;
  }
  if (split<w/3) split=w/3;
  if (split>w*2/3) split=w*2/3;
  control_ellipsis((struct ControlRect){x,y,split-5,h},tr(title),DIM,12);
  int pixels=13;
  while (pixels>11 && text_width_pixels(value,pixels)>w-split) --pixels;
  control_ellipsis((struct ControlRect){x+split,y,w-split,h},value,INK,pixels);
}
static void process_trend(int x,int y,int w,int h,bool memory) {
  int count=process_history.count;
  if (w<30 || h<5 || count<2) return;
  unsigned ink=memory ? SUCCESS_INK : ACCENT;
  double maximum=memory ? 1 : 1000;
  for (int i=0;i<count;++i) {
    double value=process_point(i,memory);
    if (value>maximum) maximum=value;
  }
  rect(x,y+h,w,1,LINE);
  int previous=-1;
  for (int col=0;col<w;++col) {
    double at=(double)col*(count-1)/(w-1);
    int i=(int)at;
    double point=process_point(i,memory);
    if (point<0) { previous=-1; continue; }
    if (at>i) {
      double next=process_point(i+1,memory);
      if (next<0) { previous=-1; continue; }
      point+=(next-point)*(at-i);
    }
    int py=y+h-2-(int)(point*(h-3)/maximum);
    if (previous<0) previous=py;
    int top=py<previous ? py : previous;
    int bottom=py>previous ? py : previous;
    rect(x+col,py+1,1,y+h-py-1,memory ? SUCCESS_SURFACE : TINT);
    rect(x+col,top,1,bottom-top+2,ink);
    previous=py;
  }
}
static void process_action_label(struct ControlRect r,enum Icon icon,unsigned label,bool enabled,unsigned ink) {
  control_face(r.x,r.y,r.w,r.h,false);
  int text=text_width_pixels(tr(label),12);
  bool fits=text+26<=r.w && r.w>=67;
  if (!fits && text_width_pixels(tr(label),10)<=r.w-4) {
    int pixels=12;
    while (pixels>10 && text_width_pixels(tr(label),pixels)>r.w-4) --pixels;
    row_label_pixels(r.x,r.y,r.w,r.h,tr(label),enabled ? ink : DIM,pixels,true);
    control_hint(r,label);
    return;
  }
  int left=r.x+(r.w-(fits ? text+20 : 15))/2;
  linux_icon(icon,left,r.y+9,15,enabled ? ink : DIM,0);
  if (fits) row_label_pixels(left+20,r.y,text,r.h,tr(label),enabled ? ink : DIM,12,false);
  control_hint(r,label);
}
static void draw_process_detail(int x,int right,int h,const struct Process *p,bool waiting) {
  char title[128];
  snprintf(title,sizeof title,"PID %u — %s",detail_pid,p ? p->name : "");
  struct ControlRect back=control_detail_back(x);
  control_icon_action(back,IC_BACK,T_back,false);
  if (process_view_confirming()) {
    control_ellipsis((struct ControlRect){x+42,4,right-x-44,42},title,INK,16);
    draw_signal_dialog(x,right,p);
    return;
  }
  struct OverviewLayout layout=overview_layout(x,right,h);
  bool compact=layout.stacked;
  int top=compact ? 44 : 7;
  int end=compact ? right : layout.buttons[0].x-8;
  int start=x+(compact ? 0 : 49);
  const char *state=p ? state_text(p->state) : tr(T_proc_gone);
  int pill=text_width_pixels(state,12)+25, heading=end-start;
  int title_pixels=22;
  if (heading>=160) {
    while (title_pixels>16 && text_width_pixels(title,title_pixels)+12>heading-pill-6) --title_pixels;
    int title_width=text_width_pixels(title,title_pixels)+8;
    if (title_width>heading-pill-6) title_width=heading-pill-6;
    unsigned state_color=p && p->state=='R' ? SUCCESS_INK : p && (p->state=='T' || p->state=='t') ? WARNING_INK : DIM;
    rounded(start+title_width,top+5,pill,23,11,TINT);
    rounded(start+title_width+7,top+13,7,7,3,state_color);
    row_label_pixels(start+title_width+17,top+5,pill-19,23,state,state_color,12,false);
    heading=title_width-4;
  }
  control_ellipsis((struct ControlRect){start,top,heading,34},title,INK,title_pixels);
  bool actions=can_signal(p);
  enum SignalChoice suspend=suspend_choice(p);
  process_action_label(layout.buttons[0],IC_STOP,T_proc_signal_kill,actions,DANGER_INK);
  process_action_label(layout.buttons[1],IC_CLOSE,T_proc_end_short,actions,INK);
  process_action_label(layout.buttons[2],suspend==SIGNAL_CONTINUE ? IC_PLAY : IC_PAUSE,
                       suspend==SIGNAL_CONTINUE ? T_proc_resume_short : T_proc_pause_short,
                       suspend!=SIGNAL_CANCEL,INK);
  process_action_label(layout.buttons[3],IC_RELOAD,T_monitor_refresh,(!waiting || p),INK);
  if (!p || !p->state) {
    label(x,87,tr(p ? T_proc_private : T_proc_gone),DIM,1,right);
    return;
  }
  uint64_t boot_ticks,hz;
  char duration[70]="";
  if (process_clock(&boot_ticks,&hz) && boot_ticks>=p->start) {
    uint64_t minutes=(boot_ticks-p->start)/hz/60;
    snprintf(duration,sizeof duration,tr(T_monitor_uptime_value),(unsigned long long)(minutes/1440),
             (unsigned long long)(minutes/60%24),(unsigned long long)(minutes%60));
  }
  int base=layout.base, row=layout.row, metrics=layout.metrics;
  int pad=right-x<480 ? 8 : 13, middle=x+(right-x)/2, column=middle-x-2*pad-5;
  if (!compact || base>=98) {
    int y=compact ? 76 : 42;
    int width=text_width_pixels(duration,12);
    if (*duration) row_label_pixels(end-width,y,width,19,duration,DIM,12,false);
    control_ellipsis((struct ControlRect){start,y,end-start-width-10,19},resources.summary.executable,DIM,12);
  }
  control_card(x,base,right-x,5*row+5);
  const char *basic_heading=tr(T_proc_overview_basic);
  row_label_pixels(x+pad,base+3,right-x-2*pad,row,basic_heading,INK,16,false);
  if (p->has_job) {
    char job[64];
    snprintf(job,sizeof job,"PGID %u  ·  SID %u",p->pgid,p->sid);
    int width=text_width_pixels(job,12);
    if (width+text_width_pixels(basic_heading,16)+12<=right-x-2*pad)
      row_label_pixels(right-pad-width,base+3,width,row,job,DIM,12,false);
  }
  char parent[108], cpu_time[64], threads[20], nice[20], rss[40], virt[40], cpu[26];
  const char *parent_name=NULL;
  const struct Snapshot *data=snapshot();
  for (int i=0;i<data->count;++i) if (data->rows[i].pid==p->parent && data->rows[i].start<=p->start) {
    parent_name=data->rows[i].name;
    break;
  }
  snprintf(parent,sizeof parent,parent_name ? "%u · %s" : "%u",p->parent,parent_name);
  snprintf(cpu_time,sizeof cpu_time,"%" PRIu64 ":%02" PRIu64 ":%02" PRIu64,p->seconds/3600,p->seconds/60%60,p->seconds%60);
  snprintf(threads,sizeof threads,"%u",p->threads);
  snprintf(nice,sizeof nice,"%d",p->nice);
  memory_text(rss,sizeof rss,p->rss);
  memory_text(virt,sizeof virt,p->virt);
  cpu_text(cpu,sizeof cpu,p->cpu);
  const unsigned titles[][4]={{T_proc_parent,T_proc_location_exe,T_proc_owner,T_proc_limit_nice},
                              {T_proc_state,T_proc_threads,T_proc_overview_faults,T_proc_time}};
  const char *values[][4]={{parent,resources.summary.executable,process_owner(p),nice},
                            {state,threads,resources.summary.faults,cpu_time}};
  if (right-x<410) {
    // 窄版將路徑與狀態留在標題區，避免重複占用欄寬。
    overview_field(x+pad,base+4+row,right-x-2*pad,row,T_proc_parent,parent);
    overview_field(x+pad,base+4+2*row,column,row,T_proc_owner,process_owner(p));
    overview_field(middle+4,base+4+2*row,column,row,T_proc_threads,threads);
    overview_field(x+pad,base+4+3*row,column,row,T_proc_limit_nice,nice);
    overview_field(middle+4,base+4+3*row,column,row,T_proc_overview_faults,resources.summary.faults);
    overview_field(x+pad,base+4+4*row,right-x-2*pad,row,T_proc_time,cpu_time);
  } else {
    for (int lane=0;lane<2;++lane) for (int field=0;field<4;++field)
      overview_field(lane ? middle+4 : x+pad,base+4+(field+1)*row,column,row,titles[lane][field],values[lane][field]);
  }

  control_card(x,metrics,middle-x-5,5*row+7);
  control_card(middle+5,metrics,right-middle-5,5*row+7);
  int mx=middle+5+pad;
  control_fit_caption((struct ControlRect){x+pad,metrics+3,column,row},tr(T_proc_overview_cpu),INK,15,false);
  const char *memory_caption=tr(T_proc_overview_memory);
  control_fit_caption((struct ControlRect){mx,metrics+3,column,row},memory_caption,INK,15,false);
  if (p->rss_change!=INT64_MIN) {
    char change[42];
    memory_change_text(change,sizeof change,p->rss_change);
    int width=text_width_pixels(change,13);
    if (width+text_width_pixels(memory_caption,15)+12<=column)
      row_label_pixels(mx+column-width,metrics+3,width,row,change,p->rss_change ? ACCENT : DIM,13,false);
  }
  int pixels=row>=20 ? 26 : 22;
  while (pixels>12 && (text_width_pixels(cpu,pixels)>column || text_width_pixels(rss,pixels)>column)) --pixels;
  row_label_pixels(x+pad,metrics+row,column,2*row,cpu,INK,pixels,false);
  row_label_pixels(mx,metrics+row,column,2*row,rss,INK,pixels,false);
  int cpu_width=text_width_pixels(cpu,pixels)+12, rss_width=text_width_pixels(rss,pixels)+12;
  // 空間足夠時兩張圖等寬，窄視窗優先保留完整數值。
  int widest=cpu_width>rss_width ? cpu_width : rss_width;
  if (column-widest>=54) cpu_width=rss_width=widest;
  process_trend(x+pad+cpu_width,metrics+row+6,column-cpu_width,2*row-10,false);
  process_trend(mx+rss_width,metrics+row+6,column-rss_width,2*row-10,true);
  char cores[32]="—", shared[32]="—", swap[32]="—";
  if (p->cpu>=0) snprintf(cores,sizeof cores,"%.2f",p->cpu/1000.0);
  if (*resources.summary.shared) memory_text(shared,sizeof shared,strtoull(resources.summary.shared,NULL,10));
  if (*resources.summary.swap) memory_text(swap,sizeof swap,strtoull(resources.summary.swap,NULL,10));
  overview_field(x+pad,metrics+3*row,column,row,T_proc_overview_cores,cores);
  overview_field(x+pad,metrics+4*row,column,row,T_proc_sched_cpus,resources.summary.affinity);
  overview_field(mx,metrics+3*row,column,row,T_proc_virtual,virt);
  if (column>=230) {
    overview_field(mx,metrics+4*row,column/2,row,T_monitor_ram_shared,shared);
    overview_field(mx+column/2,metrics+4*row,column/2,row,T_monitor_swap,swap);
  } else overview_field(mx,metrics+4*row,column,row,T_monitor_swap,swap);

  int related=layout.related;
  control_card(x,related,right-x,h-related-12);
  bool links=can_inspect(p);
  int right_title=links ? overview_link(x,right,related,0).x-8 : right-pad;
  if (right_title-x-pad>=110)
    control_ellipsis((struct ControlRect){x+pad,related+5,right_title-x-pad,27},tr(T_proc_overview_resources),INK,15);
  if (links) for (int i=0;i<3;++i) {
    enum ResourcePage page=overview_links[i];
    if (!has_resource_tab(page)) continue;
    struct ControlRect link=overview_link(x,right,related,i);
    control_face(link.x,link.y,link.w,link.h,resources.choice==page);
    unsigned caption=resource_labels[page].name;
    if (resource_labels[page].short_name && text_width_pixels(tr(caption),12)>link.w-8)
      caption=resource_labels[page].short_name;
    row_label_pixels(link.x+4,link.y,link.w-8,link.h,tr(caption),
                     resources.choice==page ? ON_ACCENT : INK,12,true);
    control_hint(link,resource_labels[page].name);
  }
  int bottom=related+36;
  for (size_t i=0;i<resources.count && i<3 && bottom+row<=h-14;++i,bottom+=row) {
    const struct ResourceRow *thread=&resources.rows[i];
    char line[512];
    snprintf(line,sizeof line,"%u · %.275s",thread->id,thread->title);
    control_ellipsis((struct ControlRect){x+pad,bottom,column,row},line,INK,13);
    snprintf(line,sizeof line,"%s · %s s CPU",state_text(thread->thread_state),thread->cpu_value);
    control_ellipsis((struct ControlRect){middle,bottom,column,row},line,DIM,12);
  }
  if (bottom+row<=h-14) {
    if (*resources.summary.file) overview_field(x+pad,bottom,right-x-2*pad,row,T_proc_resource_files,resources.summary.file);
    else if (!resources.count) row_label_pixels(x+pad,bottom,right-x-2*pad,row,
      tr(resources.child>0 ? T_monitor_loading : T_monitor_no_reading),DIM,12,false);
  }
  draw_signal_status(x,right,h,p);
}
static bool numeric_column(enum Sort by) {
  return by!=BY_PID && by!=BY_NAME && by!=BY_UID && by!=BY_STATE;
}

static void heading(int x, int right, const char *name, enum Sort by) {
  bool sorted=order==by;
  int end=right-(sorted ? 17 : 5), pixels=14;
  while (pixels>10 && text_width_pixels(name,pixels)>end-x) --pixels;
  if (numeric_column(by) && end-text_width_pixels(name,pixels)>x) x=end-text_width_pixels(name,pixels);
  control_ellipsis((struct ControlRect){x,HEAD_Y,end-x,32},name,sorted ? ACCENT : DIM,pixels);
  if (sorted) linux_icon(descending ? IC_DOWN : IC_UP,right-16,HEAD_Y+10,12,ACCENT,0);
}

static void process_number(int left,int right,int y,const char *text) {
  int pixels=14, available=right-left-8;
  while (pixels>10 && text_width_pixels(text,pixels)>available) --pixels;
  int width=text_width_pixels(text,pixels);
  if (width>available) {
    text="—";
    width=text_width_pixels(text,pixels);
  }
  row_label_pixels(right-8-width,y,width,STEP,text,INK,pixels,false);
}

static const char *process_owner(const struct Process *p) {
  static struct { unsigned uid; bool set; char name[32]; } cache[16];
  if (!p->has_uid) return "—";
  unsigned slot=p->uid%16;
  if (!cache[slot].set || cache[slot].uid!=p->uid) {
    char data[1024];
    struct passwd entry,*result=NULL;
    cache[slot].uid=p->uid;
    cache[slot].set=true;
    if (!getpwuid_r((uid_t)p->uid,&entry,data,sizeof data,&result) && result)
      snprintf(cache[slot].name,sizeof cache[slot].name,"%s",result->pw_name);
    else snprintf(cache[slot].name,sizeof cache[slot].name,"%u",p->uid);
  }
  return cache[slot].name;
}

bool process_view_refresh_hit(int x,int y,int right) {
  if (process_view_confirming()) return false;
  struct ControlRect r=detail_pid ? (!overview_page() ? (struct ControlRect){right-34,10,34,34} : overview_refresh(right)) : process_refresh_button(right);
  return control_contains(r,x,y);
}

static void draw_search(struct ControlRect field) {
  bool focused = filter.focused && window_focus() == WIN_MONITOR;
  control_field(field.x,field.y,field.w,field.h,focused);
  linux_icon(IC_SEARCH,field.x+9,field.y+9,16,DIM,0);
  int right=control_search_end(field,*filter.text,T_hint_clear_search);
  const char *hint=tr(T_proc_search);
  if (!*filter.text) control_hint(field,T_proc_threshold_hint);
  if (text_width(hint)>field.w-41) {
    hint=tr(T_files_search);
  }
  input_draw_line(field.x+33,field.y+9,right,filter.text,hint,focused);
}

void process_view_draw(int x, int right, int h, bool waiting, const char *error,
                       const struct ScrollBarInput *input) {
  if (!overview_page()) {
    draw_resources(x,right,h,detail_process(),input);
    return;
  }
  if (detail_pid) {
    draw_process_detail(x,right,h,detail_process(),waiting);
    if (*error) label(x,h-14,error,DANGER_INK,1,right);
    return;
  } else {
    struct ControlRect field = search_field(x,right);
    struct ControlRect trigger=process_filter_button(x,right);
    int title_width=trigger.x-x-8;
    bool stacked=title_width<120;
    row_label_pixels(x,stacked ? 0 : 7,stacked ? right-x : title_width,23,tr(T_monitor_processes),INK,stacked ? 18 : 22,false);
    const struct Snapshot *data=snapshot();
    int matches=visible_processes();
    char summary[104];
    int hits=tree_ready() && process_filtered() ? tree.matches : matches;
    snprintf(summary,sizeof summary,tr(T_proc_list_subtitle),hits,data->count);
    control_ellipsis((struct ControlRect){x,stacked ? 54 : 35,stacked ? right-x : title_width,18},summary,DIM,12);
    bool filter_active=filter.menu || filter.state!=PROCESS_ALL || tree.enabled;
    control_face(trigger.x,trigger.y,trigger.w,trigger.h,filter_active);
    unsigned filter_ink=filter_active ? ON_ACCENT : INK;
    linux_icon(IC_SETTINGS,trigger.x+9,trigger.y+7,17,filter_ink,0);
    unsigned caption=filter.state==PROCESS_ALL ? T_proc_filter : state_filter_labels[filter.state];
    if (trigger.w>40) {
      unsigned title=text_width_pixels(tr(caption),13)<=trigger.w-36 ? caption : T_proc_filter;
      control_fit_caption((struct ControlRect){trigger.x+31,trigger.y,trigger.w-36,trigger.h},tr(title),filter_ink,13,false);
      if (title!=caption) control_hint(trigger,caption);
    } else control_hint(trigger,caption);
    draw_search(field);
    struct ControlRect refresh=process_refresh_button(right),terminate=process_end_button(right);
    if (waiting) linux_activity(refresh.x+5,refresh.y+4,ACCENT);
    else control_icon_action(refresh,IC_RELOAD,T_hardware_refresh,false);
    bool enabled=can_signal(selected_list_process());
    control_face(terminate.x,terminate.y,terminate.w,terminate.h,false);
    const char *end_title=tr(T_proc_end);
    if (text_width_pixels(end_title,13)>terminate.w-8) {
      end_title=tr(T_proc_end_short);
      control_hint(terminate,T_proc_end);
    }
    row_label_pixels(terminate.x+4,terminate.y,terminate.w-8,terminate.h,end_title,enabled ? DANGER_INK : DIM,13,true);
    struct ListView list = process_rows(x,right,h);
    int row_right = x+list.area.w;
    struct Columns c = columns(x,row_right);
    control_card(x,HEAD_Y,list.area.w,list.rows*STEP+32);
    control_row(x+1,HEAD_Y+1,list.area.w-2,31,false);
    heading(x + 8, c.name - 3, "PID", BY_PID);
    heading(c.name,c.cpu-3,tr(T_monitor_name),BY_NAME);
    const int edges[]={c.cpu,c.rss,c.change,c.virt,c.threads};
    const enum Sort *fields=metrics[column_set];
    uint64_t now=0,hz=0;
    if (column_set==TIME_COLUMNS && !process_clock(&now,&hz)) hz=0;
    for (int k=0;k<4;++k) if (edges[k]<edges[k+1]) {
      enum Sort field=fields[k];
      heading(edges[k],edges[k+1]-3,metric_title(field),field);
      if (field==BY_MINOR || field==BY_MAJOR || field==BY_CPU_TIME)
        control_hint((struct ControlRect){edges[k],HEAD_Y,edges[k+1]-edges[k],32},
                     field==BY_MINOR ? T_proc_activity_minor : field==BY_MAJOR ? T_proc_activity_major : T_proc_time);
    }
    if (c.threads<c.state) heading(c.threads,c.state-3,tr(T_proc_threads),BY_THREADS);
    if (c.state<c.user) heading(c.state,c.user-3,tr(T_proc_state),BY_STATE);
    if (c.wide) heading(c.user,row_right,tr(T_proc_owner),BY_UID);
    const int divides[]={c.name,c.cpu,c.rss,c.change,c.virt,c.threads,c.state,c.user};
    for (unsigned i=0;i<sizeof divides/sizeof *divides;++i)
      if (divides[i]<row_right && (!i || divides[i]!=divides[i-1])) rect(divides[i]-5,HEAD_Y+7,1,18,LINE);
    clamp_first(matches, h);
    for (int j = 0; j < list.rows && first + j < matches; ++j) {
      int index = first+j;
      const struct Process *p = visible_process(index);
      struct ControlRect row = list_view_row(list,j);
      int y = row.y;
      bool branch_view = tree_ready();
      bool selected=same_process(branch_view ? tree.selection : list_selection,p);
      ++row.x; row.w-=2;
      list_view_row_draw(row,selected,index%2!=0);
      rect(row.x,y+row.h-1,row.w,1,LINE);
      char value[42];
      snprintf(value, sizeof value, "%u", p->pid);
      int pid_width=c.name-x-10, pid_pixels=14;
      while (pid_pixels>10 && text_width_pixels(value,pid_pixels)>pid_width) --pid_pixels;
      row_label_pixels(x+6,y,pid_width,row.h,value,INK,pid_pixels,false);
      int name = c.name;
      unsigned color = INK;
      if (branch_view) {
        struct ProcessTreeRow branch = tree.rows[index];
        const struct ProcessTreeNode *node = &tree.nodes[branch.index];
        struct ControlRect name_column = {c.name,y,c.cpu-c.name,row.h};
        struct ControlRect disclosure = tree_view_disclosure_box(name_column,branch.depth);
        name = disclosure.x;
        if (node->child >= 0 && !process_filtered()) {
          bool collapsed = tree_collapsed(p);
          linux_icon(collapsed ? IC_FORWARD : IC_DOWN,name+5,y+8,16,ACCENT,0);
          control_hint(disclosure,collapsed ? T_proc_expand : T_proc_collapse);
        }
        if (process_filtered() && !node->match) color = DIM;
        name += 28;
      } else if (c.state==c.user && c.cpu-name>=52) {
        rounded(name,y+(row.h-7)/2,7,7,3,process_state_ink(process_state_group(p->state)));
        control_hint((struct ControlRect){name,y,12,row.h},state_filter_labels[process_state_group(p->state)]);
        name+=12;
      } else if (p->state && c.cpu-name>=118) {
        linux_icon(IC_CONSOLE,name,y+8,15,DIM,0);
        name+=22;
      }
      control_ellipsis((struct ControlRect){name,y,c.cpu-name-8,row.h},p->state ? p->name : tr(T_proc_private),color,14);
      for (int k=0;k<4;++k) if (edges[k]<edges[k+1])
        process_number(edges[k],edges[k+1],y,metric_text(value,sizeof value,fields[k],p,now,hz));
      if (c.threads<c.state) {
        snprintf(value,sizeof value,"%u",p->threads);
        process_number(c.threads,c.state,y,p->state ? value : "—");
      }
      if (c.state<c.user) {
        unsigned state_ink=process_state_ink(process_state_group(p->state));
        rounded(c.state,y+13,7,7,3,state_ink);
        struct ControlRect cell={c.state+12,y,c.user-c.state-18,row.h};
        if (text_width_pixels(state_text(p->state),12)>cell.w)
          control_hint(cell,state_filter_labels[process_state_group(p->state)]);
        control_ellipsis(cell,state_text(p->state),INK,12);
      }
      if (c.wide) {
        struct ControlRect owner={c.user,y,row_right-c.user-6,row.h};
        if (p->has_uid) control_hint(owner,T_proc_owner_filter);
        control_ellipsis(owner,process_owner(p),p->has_uid ? ACCENT : DIM,12);
      }
    }
    scroll_bar_draw(process_view_bar(x,right,h),input);
    if (!matches && !*error && !incomplete && !filter.exhausted) {
      unsigned message = waiting && !committed ? T_monitor_loading :
                         process_filtered() ? T_proc_search_empty : T_monitor_no_reading;
      label(x + 8, LIST_Y + 7, tr(message), DIM, 1, right);
    }
    rect(x,h-FOOT,right-x,1,LINE);
    struct ControlRect modes=process_column_bar(x,right,h);
    control_segments(modes,column_titles,COLUMN_SETS,column_set);
    control_hint(modes,T_proc_columns);
    int footer_start=modes.x+modes.w+12;
    if (data->count && !*error && !incomplete && !filter.exhausted && !tree.failed) {
      if (filter.state!=PROCESS_ALL) {
        snprintf(summary,sizeof summary,"%s · %d",tr(state_filter_labels[filter.state]),hits);
      } else {
        int running=0,paused=0;
        bool filtered=process_filtered();
        int count=filtered ? matches : data->count;
        for (int j=0;j<count;++j) {
          if (filtered && tree_ready() && !tree.nodes[tree.rows[j].index].match) continue;
          char state=filtered ? visible_process(j)->state : data->rows[j].state;
          running+=state=='R';
          paused+=state=='T' || state=='t';
        }
        snprintf(summary,sizeof summary,tr(T_proc_list_footer),running,paused);
      }
      if (column_set==FAULT_COLUMNS && !received_faults)
        snprintf(summary,sizeof summary,"%s",tr(T_proc_faults_unavailable));
      int footer_end=right;
      if (*process_stamp && right-footer_start>=text_width_pixels(summary,12)+text_width_pixels(process_stamp,12)+12) {
        char updated[80];
        snprintf(updated,sizeof updated,"%s %s",tr(T_monitor_updated),process_stamp);
        const char *stamp=text_width_pixels(summary,12)+text_width_pixels(updated,12)+12<=right-footer_start ?
                          updated : process_stamp;
        int width=text_width_pixels(stamp,12);
        row_label_pixels(right-width,h-FOOT,width,FOOT,stamp,DIM,12,false);
        footer_end-=width+12;
      }
      if (footer_end>footer_start) control_ellipsis((struct ControlRect){footer_start,h-FOOT,footer_end-footer_start,FOOT},summary,DIM,12);
    }
    if (filter.exhausted || tree.failed)
      label(footer_start,h-30,tr(T_out_of_memory),DANGER_INK,1,right);
    if (filter.menu) {
      struct ControlRect popup=process_filter_popup(x,right,h);
      int counts[PROCESS_FILTERS]={0};
      struct ProcessFilter query=process_filter();
      for (int j=0;j<data->count;++j) {
        const struct Process *p=&data->rows[j];
        if (!matches_search(p,query)) continue;
        ++counts[PROCESS_ALL];
        ++counts[process_state_group(p->state)];
      }
      control_card(popup.x,popup.y,popup.w,popup.h);
      for (int i=0;i<=PROCESS_FILTERS;++i) {
        struct ControlRect row=process_filter_row(popup,i);
        bool toggle=i==PROCESS_FILTERS;
        bool checked=toggle ? tree.enabled : (int)filter.state==i;
        if (toggle) rect(row.x+6,row.y-3,row.w-12,1,LINE);
        bool focused=filter.menu_focus==i;
        if (focused) rounded(row.x,row.y+1,row.w,row.h-2,5,ACCENT);
        if (focused || checked) rounded(row.x+1,row.y+2,row.w-2,row.h-4,4,NAV);
        if (checked) {
          linux_icon(IC_CHECK,row.x+5,row.y+(row.h-14)/2,14,ACCENT,0);
        }
        int end=row.x+row.w-8;
        if (!toggle) {
          char number[16];
          snprintf(number,sizeof number,"%d",counts[i]);
          int width=text_width_pixels(number,12);
          row_label_pixels(end-width,row.y,width,row.h,number,DIM,12,false);
          end-=width+10;
          if (i!=PROCESS_ALL) rounded(row.x+25,row.y+(row.h-7)/2,7,7,3,process_state_ink(i));
        }
        control_ellipsis((struct ControlRect){row.x+39,row.y,end-row.x-39,row.h},
                         tr(state_filter_labels[i]),checked ? ACCENT : INK,13);
      }
    }
  }
  if (*error || incomplete)
    label(detail_pid ? x : x+process_column_bar(x,right,h).w+12, h-(detail_pid ? 62 : 30),
          *error ? error : tr(T_monitor_unavailable), DANGER_INK, 1, right);
}
void process_view_tap(int x, int y, int left, int right, int h) {
  if (detail_pid) {
    if (control_contains(control_detail_back(left),x,y)) {
      process_view_back();
      return;
    }
    if (thread_rank_available()) {
      enum ThreadOrder order = control_contains(thread_live_button(right),x,y) ? THREAD_LIVE :
                               control_contains(thread_rank_button(right),x,y) ? THREAD_TOTAL : THREAD_DEFAULT;
      if (order != THREAD_DEFAULT) {
        resources.thread_order = order == resources.thread_order ? THREAD_DEFAULT : order;
        open_resources(RESOURCE_THREADS);
        return;
      }
    }
    if ((tree_memory_visible() || resources.page == RESOURCE_ACTIVITY || resources.page == RESOURCE_CGROUPS || identity_visible() ||
         socket_selection() || descriptor_visible() || mapping_selection()) &&
        control_contains(resource_copy_button(right),x,y)) {
      const char *report = process_view_copy_text();
      if (report) clipboard_copy(report);
      return;
    }
    if (process_view_confirming()) {
      const struct Process *p = detail_process();
      for (enum SignalChoice choice = SIGNAL_CANCEL; choice < SIGNAL_CHOICES; ++choice) {
        if (signal_enabled(choice,p) && control_contains(choice_button(left,right,choice),x,y)) {
          choose_signal(choice);
          break;
        }
      }
      return;
    } else if (overview_page()) {
      const struct Process *p=detail_process();
      struct OverviewLayout layout=overview_layout(left,right,h);
      enum SignalChoice choices[]={SIGNAL_KILL,SIGNAL_TERM,suspend_choice(p)};
      for (int i=0;i<3;++i) if (choices[i]!=SIGNAL_CANCEL && control_contains(layout.buttons[i],x,y)) {
        if (open_signal_dialog(i==2)) signal_choice=choices[i];
        return;
      }
      int related=layout.related;
      if (can_inspect(p)) for (int i=0;i<3;++i)
        if (has_resource_tab(overview_links[i]) && control_contains(overview_link(left,right,related,i),x,y)) {
          open_resources(overview_links[i]);
          return;
        }
      return;
    } else if (can_inspect(detail_process())) {
      struct ResourceTabs tabs = resource_tabs(right-left);
      for (enum ResourcePage page = RESOURCE_FILES; page < RESOURCE_END; ++page) {
        if (!has_resource_tab(page) || !control_contains(resource_button(left,tabs,page),x,y)) continue;
        if (resources.page == RESOURCE_FILE_DETAIL && page == RESOURCE_FILES) process_view_back();
        else if (resources.page != page || resources.thread) open_resources(page);
        else if (resources.socket_open) process_view_back();
        return;
      }
    }
    if (resources.page == RESOURCE_LOCATIONS) {
      for (int i = 0; i < LOC_COUNT*LOC_ACTIONS; ++i) {
        if (!location_enabled(i) || !control_contains(location_button(left,right,i),x,y)) continue;
        resources.location_focus = i;
        location_action(i);
        break;
      }
    } else if (selectable_resource_rows()) {
      int row = list_view_hit(resource_rows(left,right,h),x,y);
      if (row < 0) return;
      size_t index = resources.first+(size_t)row;
      if (index < resources.count) {
        if (resources.page == RESOURCE_THREADS) open_thread_resource(index);
        else if (resources.page == RESOURCE_SOCKETS) open_socket_resource(index);
        else if (resources.page == RESOURCE_FILES) open_descriptor_resource(index);
        else {
          resources.selected = index;
          desktop_invalidate();
        }
      }
    }
    return;
  }
  if (control_contains(process_filter_button(left,right),x,y)) {
    if (filter.menu) filter.menu=false;
    else open_filter_menu();
    return;
  }
  if (filter.menu) {
    struct ControlRect popup=process_filter_popup(left,right,h);
    filter.menu=false;
    for (int i=0;i<=PROCESS_FILTERS;++i) if (control_contains(process_filter_row(popup,i),x,y)) {
      apply_filter_item(i);
      break;
    }
    return;
  }
  if (control_contains(process_end_button(right),x,y)) {
    const struct Process *p=selected_list_process();
    if (can_signal(p)) { select_process(p); open_signal_dialog(false); }
    return;
  }
  if (process_view_focus_search(x,y,left,right)) {
    if (*filter.text && control_contains(clear_search_button(search_field(left,right)),x,y)) {
      filter.text[0] = 0;
      desktop_discard_input();
      visible_processes();
    }
    return;
  }
  process_view_end_search();
  struct ControlRect modes=process_column_bar(left,right,h);
  if (control_contains(modes,x,y)) {
    for (int i=0;i<COLUMN_SETS;++i)
      if (control_contains(control_segment(modes,i,COLUMN_SETS),x,y)) change_columns(i,h);
    return;
  }
  struct ListView list = process_rows(left,right,h);
  if (y >= HEAD_Y && y < LIST_Y && x >= left && x < left+list.area.w) {
    struct Columns c = columns(left,left+list.area.w);
    enum Sort next;
    if (x < c.name) next = BY_PID;
    else if (x < c.cpu) next = BY_NAME;
    else if (x < c.rss) next = metrics[column_set][0];
    else if (x < c.change) next = metrics[column_set][1];
    else if (x < c.virt) next = metrics[column_set][2];
    else if (x < c.threads) next = metrics[column_set][3];
    else if (x < c.state) next = BY_THREADS;
    else if (x < c.user) next = BY_STATE;
    else if (c.wide) next = BY_UID;
    else return;
    descending = order == next ? !descending : numeric_column(next);
    order = next;
    sort_snapshot();
    first = 0;
  } else {
    int matches = visible_processes();
    clamp_first(matches,h);
    int line = list_view_hit(list,x,y), i = first+line;
    if (line >= 0 && i < matches) {
      const struct Process *p = visible_process(i);
      struct Columns c = columns(left,left+list.area.w);
      if (c.wide && p->has_uid && x>=c.user && x<left+list.area.w-6) {
        struct ProcessFilter query=process_filter();
        const char *suffix=query.invalid ? "" : query.suffix;
        char prefix[24];
        int n=snprintf(prefix,sizeof prefix,"uid:%u%s",p->uid,*suffix ? " " : "");
        if ((size_t)n+strlen(suffix)>=sizeof filter.text) return;
        memmove(filter.text+n,suffix,strlen(suffix)+1);
        memcpy(filter.text,prefix,(size_t)n);
        list_click=0;
        visible_processes();
        return;
      }
      if (tree_ready()) {
        struct ProcessTreeRow branch = tree.rows[i];
        struct ControlRect name = {c.name,list_view_row(list,line).y,c.cpu-c.name,STEP};
        select_process_row(i,h);
        if (!process_filtered() && tree.nodes[branch.index].child >= 0 &&
            control_contains(tree_view_disclosure_box(name,branch.depth),x,y)) {
          toggle_branch(p);
          return;
        }
      }
      uint64_t now=hal.millis()+1;
      bool double_click=list_click && same_process(list_selection,p) && now-list_click<=420;
      list_selection=(struct ProcessIdentity){p->pid,p->start};
      list_click=now;
      if (double_click) select_process(p);
    }
  }
}
