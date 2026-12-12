#define _GNU_SOURCE
#include "audio-devices-view.h"
#include "audio-control.h"
#include "collection.h"
#include "hotplug.h"
#include "keyboard.h"
#include "monitor-view.h"
#include "shell-menu.h"
#include "strings.h"
#include "surface.h"
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

enum Direction { OUTPUT, INPUT, DIRECTIONS };
enum { MAX_REPLY = 256*1024, LIST_Y = AUDIO_DEVICES_HEADER_HEIGHT+52, ROW_H = 40 };
static const char *const directions[] = {"output","input"};
static const unsigned titles[] = {T_audio_output,T_audio_input};
enum SpatialMode { SPATIAL_OFF, SPATIAL_STANDARD, SPATIAL_LARGE, SPATIAL_MODES };
static const char *const spatial_ids[] = {"off","standard","large"};
static const unsigned spatial_titles[] = {T_audio_spatial_off,T_audio_spatial_standard,T_audio_spatial_large};
static struct Snapshot {
  char *reply;
  struct Device { const char *id,*name; } *items;
  size_t count[DIRECTIONS];
  const char *preferred[DIRECTIONS];
  bool connected[DIRECTIONS];
  bool spatial_supported;
  enum SpatialMode spatial;
} snapshot;
static struct {
  char *reply;
  size_t used,capacity;
  uint64_t deadline;
  pid_t child;
  int fd;
  bool applying,routing,failed;
} query = {.fd=-1};
static int hotplug_fd = -1;
static bool changed;
static enum Direction direction;
static struct ScrollBarInput scrollbar;
static size_t top,cursor;
static int last_rows;
static unsigned notice;

static void snapshot_free(struct Snapshot *current) {
  free(current->reply);
  free(current->items);
  *current = (struct Snapshot){0};
}

static bool device_id(const char *id) {
  size_t length = strspn(id,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_");
  if (!length || length > 15 || id[length] != ':') return false;
  const char *number = id+length+1;
  size_t digits = strspn(number,"0123456789");
  return digits && digits <= 5 && !number[digits];
}

static bool parse(void) {
  if (!query.used || memchr(query.reply,0,query.used) || query.reply[query.used-1] != '\n') return false;
  size_t lines = 0;
  for (size_t i = 0; i < query.used; ++i) lines += query.reply[i] == '\n';
  char *read = query.reply;
  char *version = strsep(&read,"\t"), *output = strsep(&read,"\t");
  if (!version || (strcmp(version,"v1") && strcmp(version,"v2"))) return false;
  const bool spatial_supported = !strcmp(version,"v2");
  char *input = strsep(&read,spatial_supported ? "\t" : "\n");
  if (!output || !input ||
      (strcmp(output,"auto") && !device_id(output)) ||
      (strcmp(input,"auto") && !device_id(input))) return false;
  struct Snapshot next = {.preferred={output,input},.spatial_supported=spatial_supported};
  if (spatial_supported) {
    const char *mode = strsep(&read,"\n");
    if (!mode) return false;
    while (next.spatial < SPATIAL_MODES && strcmp(mode,spatial_ids[next.spatial])) ++next.spatial;
    if (next.spatial == SPATIAL_MODES) return false;
  }
  if (lines > 1 && !(next.items = calloc(lines-1,sizeof *next.items))) return false;
  size_t count = 0;
  while (read && *read) {
    char *line = strsep(&read,"\n");
    char *kind = strsep(&line,"\t"), *id = strsep(&line,"\t");
    enum Direction d;
    if (!strcmp(kind,"output") && !next.count[INPUT]) d = OUTPUT;
    else if (!strcmp(kind,"input")) d = INPUT;
    else goto invalid;
    if (!id || !device_id(id) || !line || strlen(line)>120 || strchr(line,'\t') || count>=lines-1)
      goto invalid;
    next.items[count++] = (struct Device){id,line};
    next.count[d]++;
    if (!strcmp(id,next.preferred[d])) next.connected[d] = true;
  }
  next.reply = query.reply;
  query.reply = NULL;
  if (!snapshot.reply || strcmp(snapshot.preferred[direction],next.preferred[direction])) {
    last_rows = 0;
    cursor = 0;
    size_t first = direction == INPUT ? next.count[OUTPUT] : 0;
    for (size_t i = 0; i < next.count[direction]; ++i) {
      if (!strcmp(next.preferred[direction],next.items[first+i].id)) { cursor = i+1; break; }
    }
  }
  snapshot_free(&snapshot);
  snapshot = next;
  if (cursor > snapshot.count[direction]) cursor = snapshot.count[direction];
  return true;
invalid:
  free(next.items);
  return false;
}

int audio_devices_fd(void) { return query.fd; }
int audio_devices_hotplug_fd(void) { return hotplug_fd; }
bool audio_devices_reap_pending(void) { return query.child > 0; }

static void close_output(void) {
  if (query.fd >= 0) close(query.fd);
  query.fd = -1;
}

static void start(const char *kind,const char *id) {
  if (query.child > 0) return;
  query.applying = id != NULL;
  query.routing = query.applying && strcmp(kind,"spatial");
  query.failed = false;
  query.used = query.capacity = 0;
  query.deadline = hal.millis()+4000;
  notice = 0;
  char *args[] = {"agenticos-monitor","audio-devices","--ui",NULL};
  query.child = id ? desktop_set_audio_device(kind,id,&query.fd) :
                  desktop_start_helper(MONITOR_CLI_PATH,args,&query.fd,false);
  if (query.child > 0 && fcntl(query.fd,F_SETFL,O_NONBLOCK) == 0) shutdown(query.fd,SHUT_WR);
  else {
    if (query.child > 0 && !query.applying) kill(query.child,SIGKILL);
    close_output();
    query.failed = true;
    notice = id ? T_audio_apply_failed : T_audio_read_failed;
  }
  if (window_content_visible(WIN_AUDIO_DEVICES)) desktop_invalidate();
}

static bool sound_event(const char *message,size_t bytes) {
  for (size_t i = 0; i < bytes;) {
    size_t length = strnlen(message+i,bytes-i);
    if (length == 15 && !memcmp(message+i,"SUBSYSTEM=sound",length)) return true;
    i += length+1;
  }
  return false;
}

void audio_devices_poll(uint64_t now,short events,short hotplug) {
  if (query.child <= 0 && !hotplug && !changed && !scrollbar.expires) return;
  bool visible = window_content_visible(WIN_AUDIO_DEVICES);
  if (scroll_bar_tick(&scrollbar,now) && visible) desktop_invalidate();
  if (hotplug && hotplug_fd >= 0 && linux_hotplug_changed(hotplug_fd,sound_event)) changed = true;
  if (query.child > 0 && query.fd >= 0 && events) {
    char bytes[4096];
    ssize_t size = read(query.fd,bytes,sizeof bytes);
    if (size > 0) {
      size_t required = query.used+(size_t)size+1;
      if (required > query.capacity) {
        size_t capacity = query.capacity ? query.capacity*2 : 8192;
        char *reply = capacity >= required && capacity <= MAX_REPLY ? realloc(query.reply,capacity) : NULL;
        if (reply) { query.reply = reply; query.capacity = capacity; }
        else { query.failed = true; close_output(); }
      }
      if (!query.failed) {
        memcpy(query.reply+query.used,bytes,(size_t)size);
        query.used += (size_t)size;
        query.reply[query.used] = 0;
      }
    } else if (!size || (errno != EAGAIN && errno != EINTR)) {
      query.failed |= size < 0;
      close_output();
    }
  }
  if (query.child > 0 && !query.applying && now >= query.deadline && query.fd >= 0) {
    kill(query.child,SIGKILL);
    query.failed = true;
    close_output();
  }
  if (query.child > 0 && query.fd < 0) {
    int status = 0;
    pid_t child = waitpid(query.child,&status,WNOHANG);
    if (!child || (child < 0 && errno == EINTR)) return;
    query.child = 0;
    bool success = child > 0 && !query.failed && WIFEXITED(status) && !WEXITSTATUS(status);
    if (query.routing) linux_volume_refresh_route();
    if (window_get(WIN_AUDIO_DEVICES)->open) {
      if (!success || !parse()) notice = query.applying ? T_audio_apply_failed : T_audio_read_failed;
      if (visible) desktop_invalidate();
    }
    free(query.reply);
    query.reply = NULL;
  }
  if (changed && window_get(WIN_AUDIO_DEVICES)->open && query.child <= 0) {
    changed = false;
    start(NULL,NULL);
  }
}

void audio_devices_open(void) {
  hotplug_fd = linux_hotplug_open();
  direction = OUTPUT;
  last_rows = 0;
  top = cursor = 0;
  scrollbar = (struct ScrollBarInput){0};
  changed = query.child > 0;
  if (!changed) start(NULL,NULL);
}

void audio_devices_close(void) {
  if (hotplug_fd >= 0) close(hotplug_fd);
  hotplug_fd = -1;
  changed = false;
  if (query.child > 0 && !query.applying) {
    kill(query.child,SIGKILL);
    query.failed = true;
    close_output();
  }
  snapshot_free(&snapshot);
}

static struct ControlRect refresh_button(int w) { return control_quick_button(w-52,AUDIO_DEVICES_HEADER_HEIGHT+8); }
static struct ControlRect spatial_button(int w) { return control_quick_button(w-94,AUDIO_DEVICES_HEADER_HEIGHT+8); }
static struct ControlRect direction_bar(int w) {
  return (struct ControlRect){12,AUDIO_DEVICES_HEADER_HEIGHT+8,w-114,36};
}
static struct ControlRect tab(enum Direction d,int w) {
  return control_segment(direction_bar(w),d,DIRECTIONS);
}
static bool spatial_visible(void) { return direction == OUTPUT && snapshot.spatial_supported; }
static struct ControlRect mode_bar(int w) {
  return (struct ControlRect){12,LIST_Y+27,w-24,32};
}
static struct ControlRect spatial_option(enum SpatialMode mode,int w) {
  return control_segment(mode_bar(w),mode,SPATIAL_MODES);
}
static size_t entries(void) { return snapshot.reply ? snapshot.count[direction]+1 : 0; }
static struct ListView list(int w,int h) {
  const int y = LIST_Y+(spatial_visible() ? 66 : 0);
  int available=h-y-36;
  int height=available>=3*52 ? 52 : ROW_H;
  return list_view((struct ControlRect){12,y,w-40,available},height);
}
static struct ScrollBar bar(int w,int h) {
  struct ListView view = list(w,h);
  return scroll_bar((struct ControlRect){w-25,view.area.y,20,view.area.h},entries(),view.rows,top);
}
static struct Device device_at(size_t row) {
  if (!row) return (struct Device){"auto",tr(T_audio_auto)};
  size_t first = direction == INPUT ? snapshot.count[OUTPUT] : 0;
  return snapshot.items[first+row-1];
}

void audio_devices_draw(int w,int h) {
  control_segments(direction_bar(w),titles,DIRECTIONS,direction);
  struct ControlRect reload = refresh_button(w);
  control_icon_action(spatial_button(w),IC_WAVEFORM,T_audio_spatial_lab,false);
  bool busy = query.child > 0;
  if (busy) linux_activity(reload.x+8,reload.y+7,ACCENT);
  else control_icon_action(reload,IC_RELOAD,T_hardware_refresh,false);
  if (!snapshot.reply) {
    row_label(16,LIST_Y,w-32,36,tr(busy ? T_monitor_loading : T_audio_read_failed),DIM,1,false);
    return;
  }
  if (spatial_visible()) {
    unsigned title = snapshot.spatial == SPATIAL_OFF ? T_audio_spatial_modes : T_audio_spatial_default;
    row_label(12,LIST_Y,w-24,25,tr(title),DIM,1,false);
    control_segments(mode_bar(w),spatial_titles,SPATIAL_MODES,snapshot.spatial);
  }
  bool disconnected = strcmp(snapshot.preferred[direction],"auto") && !snapshot.connected[direction];
  const char *active = disconnected ? "auto" : snapshot.preferred[direction];
  struct ListView view = list(w,h);
  if (view.rows!=last_rows && view.rows>0) {
    last_rows=view.rows;
    if (cursor<top) top=cursor;
    else if (cursor>=top+(size_t)view.rows) top=cursor-(size_t)view.rows+1;
  }
  top = scroll_step(top,scroll_last(entries(),view.rows),0);
  struct ScrollBar track = bar(w,h);
  for (int i = 0; i < view.rows && top+(size_t)i < entries(); ++i) {
    size_t slot = top+(size_t)i;
    struct ControlRect row = list_view_row(view,i);
    struct Device device = device_at(slot);
    list_view_row_draw(row,slot == cursor,i%2 != 0);
    int mid=row.y+row.h/2;
    bool checked=!strcmp(active,device.id);
    linux_icon(direction==INPUT ? IC_MIC : IC_VOLUME,row.x+10,mid-10,20,checked ? ACCENT : DIM,direction==OUTPUT ? 50 : 0);
    int width=row.w-74;
    if (width>0 && slot) {
      int line=row.h>=50 ? 22 : 18;
      control_fit_caption((struct ControlRect){row.x+38,mid-line,width,line},device.name,INK,15,false);
      row_label_pixels(row.x+38,mid,width,line,device.id,DIM,12,false);
    } else if (width>0) {
      control_fit_caption((struct ControlRect){row.x+38,row.y,width,row.h},device.name,INK,linux_font_pixels(15),false);
    }
    if (checked)
      linux_icon(IC_CHECK,row.x+row.w-27,row.y+(row.h-18)/2,18,ACCENT,0);
  }
  scroll_bar_draw(track,&scrollbar);
  unsigned message = busy ? (query.applying ? T_audio_applying : T_monitor_loading) : notice;
  if (!message && disconnected) message = T_audio_disconnected;
  if (!message && !snapshot.count[direction]) message = T_audio_no_devices;
  if (!message && spatial_visible()) message = T_audio_spatial_restart;
  if (message) row_label(16,h-34,w-32,32,tr(message),notice && !busy ? DANGER_INK : DIM,1,false);
}

static void select_direction(enum Direction value) {
  if (direction == value) return;
  direction = value;
  last_rows = 0;
  top = cursor = 0;
  if (snapshot.reply) {
    for (size_t i = 1; i < entries(); ++i) {
      if (!strcmp(snapshot.preferred[direction],device_at(i).id)) { cursor = i; break; }
    }
  }
  scrollbar = (struct ScrollBarInput){0};
  desktop_invalidate();
}

static void apply_selected(void) {
  if (!entries() || cursor >= entries() || query.child > 0) return;
  const char *id = device_at(cursor).id;
  if (strcmp(id,snapshot.preferred[direction])) start(directions[direction],id);
}

static void apply_spatial(enum SpatialMode mode) {
  if (spatial_visible() && mode != snapshot.spatial) start("spatial",spatial_ids[mode]);
}

void audio_devices_tap(int x,int y,int w,int h) {
  if (spatial_visible()) {
    for (enum SpatialMode mode = SPATIAL_OFF; mode < SPATIAL_MODES; ++mode) {
      if (control_contains(spatial_option(mode,w),x,y)) { apply_spatial(mode); return; }
    }
  }
  if (control_contains(refresh_button(w),x,y)) start(NULL,NULL);
  else if (control_contains(spatial_button(w),x,y)) shell_launch_app("utilities.spatial-audio");
  else if (control_contains(tab(OUTPUT,w),x,y)) select_direction(OUTPUT);
  else if (control_contains(tab(INPUT,w),x,y)) select_direction(INPUT);
  else if (scroll_bar_press(bar(w,h),&scrollbar,x,y,hal.millis(),&top)) desktop_invalidate();
  else {
    int row = list_view_hit(list(w,h),x,y);
    if (row < 0 || top+(size_t)row >= entries()) return;
    cursor = top+(size_t)row;
    apply_selected();
    desktop_invalidate();
  }
}

bool audio_devices_key(unsigned key,bool down,int h) {
  switch (key) {
  case KEY_ESCAPE: if (down) window_close(WIN_AUDIO_DEVICES); return true;
  case KEY_F5: if (down) start(NULL,NULL); return true;
  case KEY_F6: if (down) shell_launch_app("utilities.spatial-audio"); return true;
  case KEY_F7: if (down) apply_spatial((snapshot.spatial+1)%SPATIAL_MODES); return true;
  case KEY_LEFT: if (down) select_direction(OUTPUT); return true;
  case KEY_RIGHT: if (down) select_direction(INPUT); return true;
  case KEY_TAB: if (down) select_direction(direction == INPUT ? OUTPUT : INPUT); return true;
  case KEY_ENTER: case KEY_KP_ENTER: case KEY_SPACE: if (down) apply_selected(); return true;
  case KEY_HOME: case KEY_END: case KEY_UP: case KEY_DOWN:
    if (down && entries()) {
      size_t visible = (size_t)list(0,h).rows;
      if (key == KEY_HOME) cursor = 0;
      else if (key == KEY_END) cursor = entries()-1;
      else cursor = scroll_step(cursor,entries()-1,key == KEY_UP ? -1 : 1);
      if (cursor < top) top = cursor;
      else if (visible && cursor >= top+visible) top = cursor-visible+1;
      if (entries() > visible) scroll_bar_show(&scrollbar,hal.millis());
      desktop_invalidate();
    }
    return true;
  default: return false;
  }
}

void audio_devices_scroll(int x,int y,int lines,int w,int h) {
  struct ScrollBar track = bar(w,h);
  if (!track.last || (!control_contains(list(w,h).area,x,y) && !control_contains(track.track,x,y))) return;
  top = scroll_step(top,track.last,lines);
  scroll_bar_show(&scrollbar,hal.millis());
  desktop_invalidate();
}

void audio_devices_hover(int x,int y,int w,int h) {
  if (scroll_bar_hover(bar(w,h),&scrollbar,x,y,hal.millis())) desktop_invalidate();
}

bool audio_devices_motion(int y,bool down,int w,int h) {
  if (!scrollbar.dragging) return false;
  if (scroll_bar_motion(bar(w,h),&scrollbar,y,down,hal.millis(),&top)) desktop_invalidate();
  return true;
}
