#define _GNU_SOURCE
#include "desktop-folder.h"
#include "../files/file-wire.h"
#include "../files/files-view.h"
#include "../monitor/monitor-view.h"
#include "../ui/surface.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

enum { MAX_ITEMS = 96, UPDATE_MS = 120, FALLBACK_MS = 650, WORKER_TIMEOUT_MS = 15000 };
enum SnapshotState { EMPTY, MISSING, DIRECTORY, DISABLED };
struct Snapshot {
  enum SnapshotState state;
  char path[PATH_MAX], watch[PATH_MAX];
  int count;
  struct DesktopItem items[MAX_ITEMS];
};
struct FolderStamp { dev_t device; ino_t inode; struct timespec changed, modified; };

static struct {
  struct Snapshot *current, *reading;
  pid_t worker;
  int stream, monitor, watch;
  size_t used;
  uint64_t refresh_at, deadline, fallback_at;
  struct FolderStamp stamp;
  unsigned revision;
  bool active, refresh, finished, invalid, error, open_after, creating;
  char line[4*PATH_MAX+8];
} folder = {.stream=-1,.monitor=-1,.watch=-1};

int desktop_folder_count(void) { return folder.current ? folder.current->count : 0; }
const struct DesktopItem *desktop_folder_item(int index) {
  return index >= 0 && index < desktop_folder_count() ? &folder.current->items[index] : NULL;
}
unsigned desktop_folder_revision(void) { return folder.revision; }
bool desktop_folder_waiting(void) { return folder.worker > 0 && (!folder.current || folder.creating); }
bool desktop_folder_failed(void) { return folder.error; }
bool desktop_folder_available(void) {
  return folder.current && folder.current->state != DISABLED;
}

static void close_stream(void) {
  if (folder.stream >= 0) close(folder.stream);
  folder.stream = -1;
}
static void stop_worker(void) {
  close_stream();
  if (folder.worker > 0) kill(folder.worker,SIGTERM);
  folder.invalid = true;
  free(folder.reading);
  folder.reading = NULL;
}

static bool start(bool create,uint64_t now) {
  folder.reading = calloc(1,sizeof *folder.reading);
  if (!folder.reading) return false;
  char *args[] = {"agenticos","--files","--ui","desktop-directory",create ? "--create" : NULL,NULL};
  folder.worker = desktop_start_helper("/opt/agenticos/agenticos",args,&folder.stream,false);
  folder.creating = create;
  folder.finished = folder.invalid = false;
  folder.deadline = now+WORKER_TIMEOUT_MS;
  folder.used = 0;
  if (folder.worker <= 0) {
    free(folder.reading);
    folder.reading = NULL;
    return false;
  }
  shutdown(folder.stream,SHUT_WR);
  if (fcntl(folder.stream,F_SETFL,O_NONBLOCK) < 0) stop_worker();
  return folder.stream >= 0;
}

static void queue_refresh(uint64_t due) {
  if (!folder.refresh || due < folder.refresh_at) folder.refresh_at = due;
  folder.refresh = true;
}
void desktop_folder_refresh(void) { if (folder.active) queue_refresh(0); }
bool desktop_folder_open(void) {
  if (!desktop_folder_available()) return false;
  if (folder.current->state == DIRECTORY) return files_open_target(folder.current->path,true);
  folder.open_after = true;
  desktop_folder_refresh();
  return true;
}
bool desktop_folder_path(int index,char *path,size_t capacity) {
  const struct DesktopItem *item = desktop_folder_item(index);
  if (!item) return false;
  int bytes=snprintf(path,capacity,"%s/%s",folder.current->path,item->name);
  return bytes>0 && (size_t)bytes<capacity;
}
bool desktop_folder_open_item(int index) {
  const struct DesktopItem *item=desktop_folder_item(index);
  char path[PATH_MAX];
  return item && desktop_folder_path(index,path,sizeof path) && files_open_target(path,item->kind=='d');
}

static bool record(char *line) {
  struct Snapshot *snapshot = folder.reading;
  if (folder.finished) return false;
  if (snapshot->state == EMPTY) {
    if (!strcmp(line,"X")) {
      snapshot->state = DISABLED;
      return folder.finished = true;
    }
    char *data = line;
    char *tag = strsep(&data,"\t"), *path = strsep(&data,"\t"), *watch = strsep(&data,"\t");
    if (strcmp(tag,"D") || !path || !watch || !data || (strcmp(data,"0") && strcmp(data,"1")) ||
        !file_wire_decode_path(path,snapshot->path,sizeof snapshot->path) || *snapshot->path != '/' ||
        !file_wire_decode_path(watch,snapshot->watch,sizeof snapshot->watch) || *snapshot->watch != '/') return false;
    snapshot->state = *data == '1' ? DIRECTORY : MISSING;
    return true;
  }
  if (!strcmp(line,"Z")) return folder.finished = true;
  if (snapshot->state != DIRECTORY || snapshot->count == MAX_ITEMS) return false;
  char *data = line;
  char *tag = strsep(&data,"\t"), *kind = strsep(&data,"\t"), *name = strsep(&data,"\t");
  struct DesktopItem *item = &snapshot->items[snapshot->count];
  if (strcmp(tag,"F") || !kind || strlen(kind) != 1 || !strchr("dfl",*kind) || !name ||
      !data || !*data || strlen(data) >= sizeof item->label || strchr(data,'\t') ||
      !file_wire_decode_path(name,item->name,sizeof item->name) || *item->name == '.' ||
      strchr(item->name,'/')) return false;
  item->kind = *kind;
  strcpy(item->label,data);
  ++snapshot->count;
  return true;
}

static void read_worker(void) {
  char buffer[8192];
  ssize_t count = read(folder.stream,buffer,sizeof buffer);
  if (count < 0 && (errno == EAGAIN || errno == EINTR)) return;
  if (count <= 0) {
    if (count < 0 || folder.used || !folder.finished) stop_worker();
    else close_stream();
    return;
  }
  for (size_t i=0; i<(size_t)count; ++i) {
    unsigned char value = (unsigned char)buffer[i];
    if (value == '\n') {
      folder.line[folder.used] = 0;
      folder.used = 0;
      if (record(folder.line)) continue;
    } else if (value && folder.used < sizeof folder.line-1) {
      folder.line[folder.used++] = (char)value;
      continue;
    }
    stop_worker();
    return;
  }
}

static void close_watch(void) {
  if (folder.monitor >= 0) close(folder.monitor);
  folder.monitor = folder.watch = -1;
  folder.fallback_at = 0;
}
static struct FolderStamp folder_stamp(const char *path) {
  struct stat info;
  if (stat(path,&info)) return (struct FolderStamp){0};
  return (struct FolderStamp){info.st_dev,info.st_ino,info.st_ctim,info.st_mtim};
}
static bool same_stamp(struct FolderStamp a,struct FolderStamp b) {
  return a.device == b.device && a.inode == b.inode && a.changed.tv_sec == b.changed.tv_sec &&
         a.changed.tv_nsec == b.changed.tv_nsec && a.modified.tv_sec == b.modified.tv_sec &&
         a.modified.tv_nsec == b.modified.tv_nsec;
}
static void sync_watch(const struct Snapshot *old,const struct Snapshot *next,uint64_t now) {
  if ((folder.watch >= 0 || folder.fallback_at) && old && !strcmp(old->watch,next->watch)) return;
  close_watch();
  if (!*next->watch) return;
  folder.monitor = inotify_init1(IN_NONBLOCK|IN_CLOEXEC);
  if (folder.monitor >= 0) {
    folder.watch = inotify_add_watch(folder.monitor,next->watch,IN_ONLYDIR|IN_DONT_FOLLOW|IN_CREATE|
      IN_DELETE|IN_MOVED_FROM|IN_MOVED_TO|IN_ATTRIB|IN_DELETE_SELF|IN_MOVE_SELF|IN_UNMOUNT);
  }
  if (folder.watch < 0) {
    close_watch();
    // 相容層沒有 inotify 時只讀目錄時間與識別資料，變化後才重掃。
    folder.stamp = folder_stamp(next->watch);
    folder.fallback_at = now+FALLBACK_MS;
  }
  // 確認監聽建立前後沒有漏掉變更。
  queue_refresh(now+UPDATE_MS);
}

static void read_watch(uint64_t now) {
  _Alignas(struct inotify_event) char buffer[4096];
  ssize_t bytes = read(folder.monitor,buffer,sizeof buffer);
  if (bytes <= 0) return;
  for (size_t offset=0; offset<(size_t)bytes;) {
    const struct inotify_event *event = (const void *)(buffer+offset);
    if (event->mask & (IN_IGNORED|IN_DELETE_SELF|IN_MOVE_SELF|IN_UNMOUNT)) {
      close_watch();
      queue_refresh(now+UPDATE_MS);
      return;
    }
    if (!event->len || event->name[0] != '.' || folder.current->state == MISSING)
      queue_refresh(now+UPDATE_MS);
    offset += sizeof *event+event->len;
  }
}

static void reap(uint64_t now) {
  if (folder.worker <= 0 || folder.stream >= 0) return;
  int status;
  pid_t child = waitpid(folder.worker,&status,WNOHANG);
  if (!child || (child < 0 && errno == EINTR)) return;
  folder.worker = 0;
  if (folder.active) {
    folder.error = folder.invalid || !folder.finished || child < 0 || !WIFEXITED(status) || WEXITSTATUS(status);
    if (!folder.error) {
      struct Snapshot *next = folder.reading;
      sync_watch(folder.current,next,now);
      if (!folder.current || memcmp(folder.current,next,sizeof *next)) {
        free(folder.current);
        folder.current = next;
        folder.reading = NULL;
        ++folder.revision;
      }
      if (folder.open_after && folder.current->state == DIRECTORY) {
        folder.open_after = false;
        folder.error = !desktop_folder_open();
      }
    }
    desktop_invalidate();
  }
  if (folder.creating) folder.open_after = false;
  free(folder.reading);
  folder.reading = NULL;
}

void desktop_folder_prepare(bool active,uint64_t now,struct pollfd waiters[DESKTOP_FOLDER_WAITERS]) {
  if (folder.active != active) {
    folder.active = active;
    if (active) queue_refresh(0);
    else {
      stop_worker();
      close_watch();
      free(folder.current);
      folder.current = NULL;
      folder.refresh = folder.open_after = folder.error = false;
      ++folder.revision;
    }
  }
  if (folder.active && folder.refresh && folder.worker <= 0 && folder.refresh_at <= now) {
    folder.refresh = false;
    folder.error = !start(folder.open_after,now);
    if (folder.error) folder.open_after = false;
    desktop_invalidate();
  }
  waiters[0] = (struct pollfd){folder.stream,POLLIN,0};
  waiters[1] = (struct pollfd){folder.monitor,POLLIN,0};
}

unsigned desktop_folder_wait(uint64_t now,unsigned wait_ms) {
  uint64_t due = now+wait_ms;
  if (folder.worker > 0 && folder.stream < 0 && due > now+12) due = now+12;
  if (folder.worker > 0 && folder.stream >= 0 && folder.deadline < due) due = folder.deadline;
  if (folder.refresh && folder.worker <= 0 && folder.refresh_at < due) due = folder.refresh_at;
  if (folder.fallback_at && folder.fallback_at < due) due = folder.fallback_at;
  return due > now ? (unsigned)(due-now) : 0;
}

void desktop_folder_poll(const struct pollfd waiters[DESKTOP_FOLDER_WAITERS],uint64_t now) {
  if (folder.stream >= 0 && now >= folder.deadline) stop_worker();
  if (folder.stream >= 0 && waiters && waiters[0].revents) read_worker();
  if (folder.monitor >= 0 && waiters && waiters[1].revents) read_watch(now);
  if (folder.fallback_at && folder.fallback_at <= now) {
    struct FolderStamp stamp = folder_stamp(folder.current->watch);
    if (!same_stamp(stamp,folder.stamp)) queue_refresh(now);
    folder.stamp = stamp;
    folder.fallback_at = now+FALLBACK_MS;
  }
  reap(now);
}
