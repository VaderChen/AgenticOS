#define _GNU_SOURCE
#include "media-view.h"
#include "../ui/collection.h"
#include "../display/host-display.h"
#include "../ui/controls.h"
#include "../shell/desktop_policy.h"
#include "../files/file-picker.h"
#include "../ui/font.h"
#include "../ui/input-text.h"
#include "../installer/package-task.h"
#include "../media/protocol.h"
#include "../monitor/monitor-view.h"
#include "../shell/power.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../shell/windows.h"
#include "../../kernel/input.h"
#include "../../kernel/kernel.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#define ENGINE "/usr/local/libexec/agenticos-media"
#define INSTALLER "/usr/local/bin/agenticos-media"
#define FRAME_SIZE (MEDIA_WIDTH*MEDIA_HEIGHT*4u)
enum {
  VISUAL_HUES = 6, VISUAL_HUE_STEPS = 256, VISUAL_HUE_STEP_MS = 24,
  VISUAL_FULL_TOOLBAR = 44, VISUAL_OPTION_WIDTH = 40, VISUAL_OPTION_HEIGHT = 36, VISUAL_OPTION_GAP = 6,
  VISUAL_COVER = MEDIA_BOTH+1, VISUAL_COLORS_OPTION, VISUAL_OPTIONS
};
union VisualSignal {
  struct MediaSignal basic;
  struct MediaDetailSignal detail;
};
static struct {
  pid_t worker;
  int fd;
  bool stopping, editing, stream_field, time_field, header_read, visible, colors, have_signal, detail_signal, loaded_preferences;
  unsigned status, position, duration, volume, restore_volume, visual, color_phase, message;
  uint64_t receipt;
  bool reported;
  uint64_t fullscreen_controls_until;
  uint64_t frame_idle_at;
  char url[MEDIA_TEXT_LIMIT], name[320], directory[MEDIA_TEXT_LIMIT];
  struct MediaPacket packet;
  struct MediaAudioInfo audio;
  struct MediaTracks tracks, subtitles, incoming_tracks;
  union VisualSignal signal, next_signal;
  uint32_t *front, *back;
  size_t read, written, queued;
  unsigned char output[sizeof(uint32_t)+MEDIA_TEXT_LIMIT+5*sizeof(struct MediaPacket)];
} player = {.fd=-1,.volume=100,.visual=MEDIA_BOTH};

static struct {
  char *paths[FILE_PICKER_CHOICE_LIMIT];
  size_t count, current, cursor, first;
  bool shuffle;
  uint8_t order[FILE_PICKER_CHOICE_LIMIT];
  enum { REPEAT_OFF, REPEAT_ALL, REPEAT_ONE, REPEAT_COUNT } repeat;
  struct ScrollBarInput scroll;
  bool open;
} queue = {.current=SIZE_MAX,.cursor=SIZE_MAX};
static struct PackageTask installation;
static bool installation_failed;
static void keep_queue_cursor_visible(void);
static void draw_visual_pixels(int x,int y,int w,int h);

static void clear_queue(void) {
  for (size_t i = 0; i < queue.count; ++i) free(queue.paths[i]);
  queue.count = queue.first = 0;
  queue.current = queue.cursor = SIZE_MAX;
  queue.scroll = (struct ScrollBarInput){0};
}
/* 以佇列索引區分重複檔名。只有切換模式或異動清單時才產生順序。 */
static size_t item_at(size_t pos) {
  return queue.shuffle ? queue.order[pos] : pos;
}
static size_t order_position(size_t item,size_t count) {
  if (queue.shuffle) {
    for (size_t i=0;i<count;i++) if (queue.order[i]==item) return i;
    return SIZE_MAX;
  }
  return item;
}
static void shuffle_extend(size_t keep) {
  if (!queue.shuffle || !queue.count) return;
  size_t first=0;
  if (queue.current<keep) first=order_position(queue.current,keep)+1;
  else if (queue.current<queue.count) {
    queue.order[keep]=(uint8_t)queue.current;
    first=keep+1;
  }
  size_t used=first>keep ? first : keep;
  uint32_t seed;
  if (getrandom(&seed,sizeof seed,GRND_NONBLOCK)!=sizeof seed || !seed)
    seed=(uint32_t)hal.millis() | 1u;
  for (size_t item=keep;item<queue.count;item++) {
    if (item==queue.current) continue;
    seed^=seed<<13; seed^=seed>>17; seed^=seed<<5;
    size_t at=first+((uint64_t)seed*(used-first+1)>>32);
    if (at!=used) queue.order[used]=queue.order[at];
    queue.order[at]=(uint8_t)item;
    used++;
  }
}
static void set_shuffle(bool enabled) {
  if (queue.shuffle==enabled) return;
  queue.shuffle=enabled;
  shuffle_extend(0);
  desktop_invalidate();
}
size_t media_shuffle_snapshot(unsigned char *out,size_t capacity) {
  if (capacity<3+queue.count) return 0;
  out[0]=1;
  out[1]=queue.shuffle;
  out[2]=(uint8_t)queue.count;
  for (size_t i=0;i<queue.count;i++) out[3+i]=(uint8_t)(item_at(i)+1);
  return 3+queue.count;
}
/* 自動播畢才套用單曲重複，手動切歌在全部重複時可跨越首尾。 */
static size_t adjacent_item(bool forward,bool automatic) {
  if (!queue.count) return SIZE_MAX;
  if (queue.current>=queue.count) return forward && !automatic ? item_at(0) : SIZE_MAX;
  if (automatic && queue.repeat==REPEAT_ONE) return queue.current;
  size_t pos=order_position(queue.current,queue.count);
  if (pos>=queue.count) return SIZE_MAX;
  if (forward && pos+1<queue.count) return item_at(pos+1);
  if (!forward && pos) return item_at(pos-1);
  if (queue.repeat==REPEAT_ALL && (automatic || queue.count>1))
    return item_at(forward ? 0 : queue.count-1);
  return SIZE_MAX;
}
static bool has_previous(void) { return adjacent_item(false,false)!=SIZE_MAX; }
static bool has_next(void) { return adjacent_item(true,false)!=SIZE_MAX; }

static bool preferences_path(char *path,size_t cap) {
  const char *home = getenv("HOME");
  return home && *home == '/' && snprintf(path,cap,"%s/.agenticos-media-visual",home) < (int)cap;
}
static void load_preferences(void) {
  if (player.loaded_preferences) return;
  player.loaded_preferences = true;
  char path[PATH_MAX];
  if (!preferences_path(path,sizeof path)) return;
  int fd = open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
  if (fd < 0) return;
  char value[4];
  ssize_t count = read(fd,value,sizeof value);
  close(fd);
  if (count != 3 || value[0] < '0' || value[0] > '0'+VISUAL_COVER ||
      (value[1] != '0' && value[1] != '1') || value[2] != '\n') return;
  player.visual = (unsigned)(value[0]-'0');
  player.colors = value[1] == '1';
}
static void save_preferences(void) {
  char path[PATH_MAX], temporary[PATH_MAX];
  if (!preferences_path(path,sizeof path) ||
      snprintf(temporary,sizeof temporary,"%s.XXXXXX",path) >= (int)sizeof temporary) return;
  int fd = mkstemp(temporary);
  if (fd < 0) return;
  const char value[] = {(char)('0'+player.visual),player.colors ? '1' : '0','\n'};
  bool written = write(fd,value,sizeof value) == sizeof value;
  if (close(fd) || !written || rename(temporary,path)) unlink(temporary);
}

int media_view_fd(void) { return player.fd; }
short media_view_events(void) {
  return POLLIN | (player.written < player.queued ? POLLOUT : 0);
}
static struct {
  int fd;
  pid_t worker;
  size_t used;
  bool requested;
  char path[MEDIA_TEXT_LIMIT];
  uint32_t pixels[256*256];
} artwork = {.fd=-1};

static void cancel_artwork(void) {
  if (artwork.fd >= 0) close(artwork.fd);
  artwork.fd = -1;
  if (artwork.worker > 0) kill(artwork.worker,SIGTERM);
  artwork.used = 0;
  artwork.requested = false;
  explicit_bzero(artwork.path,sizeof artwork.path);
}

static void poll_artwork(void) {
  if (artwork.fd >= 0) {
    while (artwork.used < sizeof artwork.pixels) {
      ssize_t n = read(artwork.fd,(char *)artwork.pixels+artwork.used,sizeof artwork.pixels-artwork.used);
      if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
      if (n <= 0) break;
      artwork.used += (size_t)n;
    }
    close(artwork.fd);
    artwork.fd = -1;
    desktop_invalidate();
  }
  if (artwork.worker > 0) {
    pid_t done = waitpid(artwork.worker,NULL,WNOHANG);
    if (!done || (done < 0 && errno == EINTR)) return;
    artwork.worker = 0;
  }
  if (!artwork.path[0] || artwork.requested || player.visual != VISUAL_COVER ||
      !(player.status & MEDIA_AUDIO_ONLY)) return;
  artwork.requested = true;
  char *args[] = {"agenticos","--media-cover",NULL};
  artwork.worker = desktop_start_helper("/opt/agenticos/agenticos",args,&artwork.fd,false);
  if (artwork.worker <= 0) { artwork.fd = -1; return; }
  size_t n = strlen(artwork.path);
  if (fcntl(artwork.fd,F_SETFL,O_NONBLOCK) < 0 ||
      send(artwork.fd,artwork.path,n,MSG_NOSIGNAL) != (ssize_t)n) {
    cancel_artwork();
    return;
  }
  shutdown(artwork.fd,SHUT_WR);
}

bool media_view_reap_pending(void) {
  return artwork.worker > 0 || installation.worker > 0 || (player.fd < 0 && (player.worker > 0 || player.queued));
}

static void release_frame(uint32_t **frame) {
  linux_image_detach(*frame);
  free(*frame);
  *frame = NULL;
}
unsigned media_view_idle_wait(uint64_t now, unsigned wait_ms) {
  if (artwork.worker > 0 && wait_ms > 16) wait_ms = 16;
  if (!player.frame_idle_at) return wait_ms;
  if (now >= player.frame_idle_at) return 0;
  uint64_t left = player.frame_idle_at-now;
  return left < wait_ms ? (unsigned)left : wait_ms;
}
static bool discard_hidden_frames(bool animate) {
  return !animate && (player.status & MEDIA_REFRESH_ON_SHOW);
}
static void trim_frames(bool animate) {
  const bool discard_front = discard_hidden_frames(animate);
  const bool receiving = player.header_read && player.packet.type == MEDIA_FRAME && player.read;
  const bool disposable = (discard_front && player.front) || (!receiving && player.back);
  if (!disposable || (animate && !(player.status & (MEDIA_PAUSED | MEDIA_ENDED)))) {
    player.frame_idle_at = 0;
    return;
  }
  uint64_t now = hal.millis();
  if (!player.frame_idle_at) player.frame_idle_at = now + MEDIA_FRAME_IDLE_MS;
  if (now < player.frame_idle_at) return;
  if (discard_front) release_frame(&player.front);
  if (!receiving) release_frame(&player.back);
  player.frame_idle_at = 0;
}

static void disconnect(void) {
  cancel_artwork();
  if (player.fd >= 0) close(player.fd);
  player.fd = -1;
  player.receipt=0;
  player.stopping = true;
  player.header_read = false;
  player.audio = (struct MediaAudioInfo){0};
  player.tracks = player.subtitles = (struct MediaTracks){0};
  player.have_signal = false;
  player.color_phase = 0;
  player.frame_idle_at = 0;
  player.read = player.written = player.queued = 0;
  explicit_bzero(player.output,sizeof player.output);
  memset(&player.packet,0,sizeof player.packet);
  release_frame(&player.front);
  release_frame(&player.back);
  if (player.worker > 0) kill(player.worker,SIGTERM);
}
static void flush(void) {
  while (player.fd >= 0 && player.written < player.queued) {
    ssize_t n = send(player.fd,player.output+player.written,player.queued-player.written,MSG_NOSIGNAL);
    if (n < 0 && errno == EINTR) continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
    if (n <= 0) { disconnect(); player.message = T_media_failed; return; }
    player.written += (size_t)n;
  }
  explicit_bzero(player.output,player.queued);
  player.written = player.queued = 0;
}
static bool send_command(struct MediaPacket packet) {
  if (player.fd < 0 || player.queued+sizeof(struct MediaPacket) > sizeof player.output) return false;
  if (packet.type==MEDIA_TOGGLE || packet.type==MEDIA_SPEED || packet.type==MEDIA_SET_PAUSED ||
      packet.type==MEDIA_SEEK || packet.type==MEDIA_SKIP)
    player.receipt=0;
  memcpy(player.output+player.queued,&packet,sizeof packet);
  player.queued += sizeof packet;
  flush();
  return player.fd>=0;
}
static void command(unsigned type,unsigned value) {
  send_command((struct MediaPacket){type,value,0,0});
}
static void end_input(void) {
  bool focused = player.editing && window_focus() == WIN_MEDIA;
  player.editing = player.stream_field = player.time_field = false;
  if (focused) desktop_discard_input();
  explicit_bzero(player.url,sizeof player.url);
}
static void stop_playback(void) {
  disconnect();
  player.status = player.position = player.duration = player.message = 0;
  player.name[0] = 0;
}
// 宿主只提供解碼與內容表面，標題列、檔案挑選和可見性由客體管理。
static bool host_enabled, host_playing;
static unsigned host_streaming;
static bool host_clipping, host_queue, host_seek;
static struct {
  bool supported,ready,confirmed;
  unsigned serial;
} host_volume;
static unsigned host_track;
static struct HostTimeline {
  unsigned serial,state,position,duration,kind;
} timeline;

static bool host_controllable(void) {
  return host_playing && !host_streaming && timeline.state>=2 && timeline.state<=4 &&
         timeline.serial!=UINT32_MAX && !(player.status & MEDIA_ENDED);
}
static bool host_can_seek(void) {
  return host_controllable() && host_seek && timeline.duration;
}
/* 宿主與桌面共用快照狀態碼。只接受目前曲目和最近一次指令的完整回報。 */
static bool host_fields(const char *text,unsigned *fields,unsigned count) {
  for (unsigned i=0;i<count;i++) {
    if (*text<'0' || *text>'9') return false;
    do {
      unsigned digit=*text++-'0';
      if (fields[i]>(UINT32_MAX-digit)/10) return false;
      fields[i]=fields[i]*10+digit;
    } while (*text>='0' && *text<='9');
    if (i+1<count && *text++!=' ') return false;
  }
  return !*text;
}
static bool host_volume_ready(void) {
  return host_volume.ready && host_controllable() && host_volume.serial!=UINT32_MAX;
}
static void host_volume_report(const char *text) {
  unsigned fields[4]={0};
  if (!host_volume.supported || !host_queue || !host_playing || host_streaming ||
      timeline.state==7 || (player.status & MEDIA_ENDED) || !host_fields(text,fields,4) ||
      fields[0]!=host_track || fields[1]!=host_volume.serial ||
      fields[2]>100 || !fields[3] || fields[3]>100) return;
  host_volume.ready=host_volume.confirmed=true;
  player.volume=fields[2];
  player.restore_volume=fields[3];
}
static void host_timeline(const char *text) {
  unsigned fields[6]={0};
  if (!host_fields(text,fields,6)) return;
  unsigned state=fields[2], kind=fields[5];
  if (fields[0]!=host_track || fields[1]!=timeline.serial || timeline.state==7) return;
  if (state==1 || state==7) {
    if (fields[3] || fields[4] || kind) return;
  } else if (state<2 || state>4 || !kind || kind>2) return;
  // 播放失敗後保留最後一次確認的位置供重新開啟時參考。新曲目會重設時間軸。
  if (state==7) {
    timeline.state=7;
    if (player.time_field) end_input();
    player.receipt=0;
    desktop_invalidate();
    return;
  }
  bool could_seek=host_can_seek();
  timeline=(struct HostTimeline){fields[1],state,fields[3],fields[4],kind};
  player.reported=true;
  if (could_seek!=host_can_seek()) desktop_invalidate();
}
static bool start_item(size_t item);
static bool finish_item(void) {
  size_t next=adjacent_item(true,true);
  return next!=SIZE_MAX && start_item(next);
}
unsigned char media_queue_repeat(void) { return (unsigned char)queue.repeat; }
static bool queue_modes_supported(void) {
  return !host_streaming && (!host_enabled || host_queue) && (!player.name[0] || queue.count);
}
static void set_repeat(unsigned mode) {
  queue.repeat = mode;
  desktop_invalidate();
}
static char last_surface[128+48*WIN_COUNT];
static struct MediaAudioInfo host_audio;
bool media_audio_visible(void) {
  return host_streaming || (player.fd>=0 && (player.status & (MEDIA_READY|MEDIA_ENDED))==MEDIA_READY &&
                            (player.audio.channels || player.audio.rate || player.audio.route));
}
struct MediaAudioInfo media_audio_info(void) {
  if (host_streaming) return host_audio;
  return media_audio_visible() ? player.audio : (struct MediaAudioInfo){0};
}
bool media_host_spotify(void) { return host_streaming == 2; }
bool media_host_streaming(void) { return host_streaming; }
bool media_view_can_open(void) { return host_enabled || media_view_available() || media_view_can_install(); }
static void host_stop(void) {
  if (player.time_field) end_input();
  if (host_playing) send_frame((char)HOST_MEDIA_FRAME,"close");
  host_audio = (struct MediaAudioInfo){0};
  host_playing = host_streaming = false;
  timeline=(struct HostTimeline){0};
  last_surface[0] = 0;
}
void media_host_command(const char *command) {
  if (!linux_host_fullscreen_supported()) return;
  if (!strcmp(command,"ready")) host_enabled = true;
  if (!host_enabled) return;
  if (!strcmp(command,"volume-v1")) { host_volume.supported=true; return; }
  if (!strncmp(command,"volume ",7)) { host_volume_report(command+7); return; }
  if (!strcmp(command,"seek-v1")) { host_seek=true; desktop_invalidate(); return; }
  if (!strcmp(command,"queue-v1")) { host_queue = true; return; }
  if (!strncmp(command,"timeline ",9) && host_queue && host_playing && !host_streaming) {
    if (!(player.status & MEDIA_ENDED)) host_timeline(command+9);
    return;
  }
  if (!strncmp(command,"ended ",6) && host_queue && host_playing && !host_streaming) {
    char expected[32];
    snprintf(expected,sizeof expected,"ended %u",host_track);
    if (!strcmp(command,expected) && timeline.state!=7 && !(player.status & MEDIA_ENDED)) {
      if (player.time_field) end_input();
      player.status |= MEDIA_ENDED;
      player.receipt=0;
      finish_item();
      desktop_invalidate();
    }
    return;
  }
  if (!strcmp(command,"clips")) { host_clipping = true; return; }
  if (!strncmp(command,"audio ",6) && host_streaming && host_playing) {
    unsigned route,channels,rate;
    char extra;
    if (sscanf(command+6,"%u %u %u%c",&route,&channels,&rate,&extra)==3 &&
        route<=3 && channels<=32 && rate<=768000 &&
        (host_audio.route!=route || host_audio.channels!=channels || host_audio.rate!=rate)) {
      host_audio = (struct MediaAudioInfo){route,channels,rate};
      if (window_content_visible(WIN_AUDIO_DEVICES)) desktop_invalidate();
    }
    return;
  }
  if (!strcmp(command,"spotify") || !strcmp(command,"netflix") || !strcmp(command,"player")) {
    unsigned stream = !strcmp(command,"spotify") ? 2 : !strcmp(command,"netflix");
    if (stream != host_streaming) {
      host_stop();
      clear_queue();
      queue.open = false;
      player.name[0] = 0;
    }
    host_streaming = stream;
    media_view_open();
    if (stream && !host_playing) {
      host_playing = true;
      send_frame((char)HOST_MEDIA_FRAME,command);
    }
  }
}
void media_host_present(bool visible,int width,int height,int bar) {
  if (!host_playing) return;
  const struct Window *p = window_get(WIN_MEDIA);
  char next[sizeof last_surface] = "hide";
  int top = host_streaming ? 0 : 52;
  if (visible && !queue.open && (host_clipping || window_focus()==WIN_MEDIA) && window_content_visible(WIN_MEDIA) &&
      !p->minimized && p->w>4 && p->h>40+top)
    snprintf(next,sizeof next,"rect %d %d %d %d %d %d",p->x+2,p->y+36+bar+top,
             p->w-4,p->h-40-top,width,height);
  if (host_clipping && next[0]=='r') {
    const struct Window *front[WIN_COUNT];
    size_t count = windows_above(WIN_MEDIA,front);
    size_t used = strlen(next);
    for (size_t i=0;i<count;i++) {
      const struct Window *f=front[i];
      if (f->x>=p->x+p->w || f->y>=p->y+p->h || f->x+f->w<=p->x || f->y+f->h<=p->y) continue;
      int n=snprintf(next+used,sizeof next-used," %d %d %d %d",f->x,f->y+bar,f->w,f->h);
      if (n<0 || (size_t)n>=sizeof next-used) { strcpy(next,"hide"); break; }
      used+=(size_t)n;
    }
  }
  if (strcmp(last_surface,next)) {
    strcpy(last_surface,next);
    send_frame((char)HOST_MEDIA_FRAME,next);
  }
}
void media_view_close(void) {
  host_stop();
  end_input();
  stop_playback();
  clear_queue();
  queue.open = false;
  queue.repeat = REPEAT_OFF;
  queue.shuffle = false;
  player.fullscreen_controls_until = 0;
}
void media_view_open(void) {
  load_preferences();
  window_open(WIN_MEDIA);
}
bool media_view_available(void) { return access(ENGINE,X_OK) == 0; }
bool media_view_can_install(void) { return geteuid() == 0 && access(INSTALLER,X_OK) == 0; }

static bool show_installation(void) {
  return artwork.worker > 0 || installation.worker > 0 || (player.fd < 0 && !host_enabled && !media_view_available());
}

static void start_installation(void) {
  if (!media_view_can_install() || installation.worker > 0 || media_view_available()) return;
  char *args[] = {"agenticos-media","--install","--progress-fd","3",NULL};
  installation_failed = !package_task_start(&installation,INSTALLER,args);
  desktop_invalidate();
}

static bool can_fullscreen(void) { return player.status & MEDIA_READY; }
bool media_view_keep_screen_awake(void) {
  unsigned mask = MEDIA_READY|MEDIA_PAUSED|MEDIA_ENDED|MEDIA_AUDIO_ONLY;
  return (player.status & mask) == MEDIA_READY && window_content_visible(WIN_MEDIA);
}
static bool visual_idle(void) { return player.status & (MEDIA_PAUSED|MEDIA_ENDED|MEDIA_BUFFERING); }
static bool cycle_visual_colors(void) { return player.colors && player.visual != MEDIA_WAVEFORM; }
bool media_view_fullscreen_controls(uint64_t now) {
  return now < player.fullscreen_controls_until || player.message ||
         ((player.status & (MEDIA_READY|MEDIA_PAUSED|MEDIA_ENDED)) != MEDIA_READY);
}
void media_view_fullscreen_reveal(void) {
  uint64_t now = hal.millis();
  bool shown = media_view_fullscreen_controls(now);
  player.fullscreen_controls_until = now+2500;
  if (!shown) desktop_invalidate();
}
bool media_view_toggle_fullscreen(void) {
  if (window_fullscreen_id() == WIN_MEDIA) return window_fullscreen_set(WIN_MEDIA,false);
  if (!can_fullscreen() || !window_fullscreen_set(WIN_MEDIA,true)) return false;
  end_input();
  media_view_fullscreen_reveal();
  return true;
}

static bool launch(const char *source,bool stream) {
  size_t length = strnlen(source,MEDIA_TEXT_LIMIT);
  const char *host = stream ? media_url_host(source) : NULL;
  if (!length || length >= MEDIA_TEXT_LIMIT || (stream ? host == NULL : source[0] != '/')) {
    player.message = T_media_invalid;
    desktop_invalidate();
    return false;
  }
  if (host_enabled && !stream) {
    if (player.time_field) end_input();
    host_streaming = false;
    host_playing = true;
    snprintf(player.name,sizeof player.name,"%s",strrchr(source,'/')+1);
    last_surface[0] = 0;
    player.status = 0;
    host_audio = (struct MediaAudioInfo){0};
    timeline=(struct HostTimeline){0};
    player.receipt=0;
    host_volume.ready=host_volume.confirmed=false;
    host_volume.serial=0;
    if (host_queue) {
      char file[MEDIA_TEXT_LIMIT+32];
      snprintf(file,sizeof file,"file %u %s",++host_track,source);
      send_frame((char)HOST_MEDIA_FRAME,file);
    } else send_frame((char)HOST_MEDIA_FRAME,source);
    desktop_invalidate();
    return true;
  }
  if (!media_view_available()) {
    player.message = T_media_engine;
    desktop_invalidate();
    return false;
  }
  /* 候選路徑與串流網址只透過私有通道傳給播放器。 */
  char selected[MEDIA_TEXT_LIMIT];
  memcpy(selected,source,length+1);
  const char *slash = strrchr(selected,'/');
  if (stream) {
    host = media_url_host(selected);
    snprintf(player.name,sizeof player.name,"%.*s",(int)strcspn(host,"/?#"),host);
  } else {
    snprintf(player.name,sizeof player.name,"%s",slash+1);
    snprintf(player.directory,sizeof player.directory,"%.*s",(int)(slash > selected ? slash-selected : 1),selected);
  }
  disconnect();
  if (!stream) memcpy(artwork.path,selected,length+1);
  const uint32_t len = (uint32_t)length;
  memcpy(player.output,&len,sizeof len);
  memcpy(player.output+sizeof len,selected,length);
  explicit_bzero(selected,sizeof selected);
  player.queued = sizeof len+length;
  player.position = player.duration = player.status = 0;
  player.message = T_media_loading;
  desktop_invalidate();
  return true;
}
bool media_view_open_file(const char *path) {
  media_view_open();
  if (*path != '/' || strnlen(path,MEDIA_TEXT_LIMIT) >= MEDIA_TEXT_LIMIT) {
    player.message = T_media_invalid;
    desktop_invalidate();
    return false;
  }
  char *copy = strdup(path);
  if (!copy) {
    player.message = T_media_queue_error;
    desktop_invalidate();
    return false;
  }
  if (show_installation()) stop_playback();
  else if (!launch(copy,false)) { free(copy); return false; }
  end_input();
  clear_queue();
  /* 沿用播放佇列保存待開啟的檔案，關閉視窗時與其他佇列項目一同清除。 */
  queue.paths[0] = copy;
  queue.count = 1;
  queue.current = queue.cursor = 0;
  shuffle_extend(0);
  desktop_invalidate();
  return true;
}
static bool start_item(size_t item) {
  if (item >= queue.count || !launch(queue.paths[item],false)) return false;
  queue.current = queue.cursor = item;
  if (queue.open) keep_queue_cursor_visible();
  return true;
}
static void poll_installation(void) {
  if (installation.worker <= 0) return;
  int before = installation.percent, exit_code;
  bool finished = package_task_poll(&installation,&exit_code);
  if (finished) {
    installation_failed = exit_code != 0 || !media_view_available();
    if (!installation_failed && window_get(WIN_MEDIA)->open && queue.current < queue.count)
      start_item(queue.current);
  }
  if (window_content_visible(WIN_MEDIA) && (finished || before != installation.percent))
    desktop_invalidate();
}
static void next_item(void) {
  start_item(adjacent_item(true,false));
}
static void previous_item(void) {
  start_item(adjacent_item(false,false));
}
static bool commit_items(char **paths,size_t count,bool append) {
  const size_t keep=append ? queue.count : 0;
  const bool play = !append || !player.name[0] || (player.status & MEDIA_ENDED);
  if (play && !launch(paths[0],false)) return false;
  if (!append) clear_queue();
  memcpy(queue.paths+keep,paths,count*sizeof *paths);
  queue.count = keep+count;
  if (play) queue.current = queue.cursor = keep;
  shuffle_extend(keep);
  desktop_invalidate();
  return true;
}
static void accept_items(const char *directory,const char *const *names,size_t count,void *context) {
  const bool append = context != NULL;
  const size_t keep = append ? queue.count : 0;
  if (!count || count > FILE_PICKER_CHOICE_LIMIT-keep) return;
  char *paths[FILE_PICKER_CHOICE_LIMIT] = {0};
  size_t length = strlen(directory);
  const char *separator = length == 1 && directory[0] == '/' ? "" : "/";
  for (size_t i = 0; i < count; ++i) {
    size_t bytes = length+strlen(separator)+strlen(names[i])+1;
    if (bytes > MEDIA_TEXT_LIMIT || !(paths[i] = malloc(bytes))) {
      player.message = T_media_queue_error;
      desktop_invalidate();
      goto discard;
    }
    snprintf(paths[i],bytes,"%s%s%s",directory,separator,names[i]);
  }
  if (commit_items(paths,count,append)) return;
discard:
  for (size_t i = 0; i < count; ++i) free(paths[i]);
}
static void pick_files(bool append) {
  const size_t room = FILE_PICKER_CHOICE_LIMIT-(append ? queue.count : 0);
  if (!room) return;
  end_input();
  file_picker_open_many(WIN_MEDIA,player.directory[0] ? player.directory : ".","*",host_enabled && !host_queue ? 1 : room,
                        accept_items,append ? &queue : NULL);
}
static unsigned char transport(unsigned type,unsigned value);
bool media_view_time_field(void) { return player.time_field; }
static bool can_seek_time(void) {
  if (host_enabled) return host_can_seek();
  return player.fd >= 0 && (player.status & MEDIA_READY) &&
         (player.status & MEDIA_SEEKABLE) && player.duration;
}
static unsigned char seek_percent(unsigned percent);
static unsigned char skip_ms(unsigned ms,bool back);
static const char jump_hint[]="M:SS / H:MM:SS.fff / +2:00 / -0:30 / 75%";

/* 繪製提示和送出共用同一套檢查。相對位移留給引擎依實際播放時鐘處理。 */
static bool time_jump(bool submit) {
  if (!can_seek_time()) return false;
  const char *text=player.url;
  size_t n=strlen(text);
  if (!n) return false;
  if (text[n-1]=='%') {
    if (n<2 || n>4) return false;
    unsigned percent=0;
    for (size_t i=0;i<n-1;i++) {
      if (text[i]<'0' || text[i]>'9') return false;
      percent=percent*10+(text[i]-'0');
    }
    return percent<=100 && (!submit || !seek_percent(percent));
  }
  bool relative=*text=='+' || *text=='-';
  int64_t ms=desktop_parse_timecode(text+relative,n-relative);
  unsigned duration=host_playing ? timeline.duration : player.duration;
  if (ms<0 || ms>duration || (relative && !ms)) return false;
  if (!submit) return true;
  return relative ? !skip_ms((unsigned)ms,*text=='-') : !transport(MEDIA_SEEK,(unsigned)ms);
}
static void open_time_field(void) {
  if (!can_seek_time() || player.stream_field) return;
  queue.open = false;
  player.time_field = player.stream_field = player.editing = true;
  input_caret_reset();
  desktop_invalidate();
}
char *media_view_editor(void) { return player.editing ? player.url : NULL; }
bool media_view_submit(void) {
  if (!player.editing || desktop_commit_input()) return false;
  if (player.time_field) {
    if (!time_jump(true)) return false;
    end_input();
    desktop_invalidate();
    return true;
  }
  if (!launch(player.url,true)) return false;
  end_input();
  clear_queue();
  return true;
}

static bool read_part(void *buffer,size_t size) {
  ssize_t n;
  do n = read(player.fd,(unsigned char *)buffer+player.read,size-player.read); while (n < 0 && errno == EINTR);
  if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return false;
  if (n <= 0) { disconnect(); player.message = T_media_failed; desktop_invalidate(); return false; }
  player.read += (size_t)n;
  return player.read == size;
}
void media_view_poll(void) {
  poll_installation();
  poll_artwork();
  if (player.stopping && player.worker > 0) {
    pid_t exited = waitpid(player.worker,NULL,WNOHANG);
    if (!exited || (exited < 0 && errno == EINTR)) return;
    player.worker = 0;
  }
  if (player.stopping && player.queued) {
    char *args[] = {"agenticos-media",NULL};
    player.worker = desktop_start_helper(ENGINE,args,&player.fd,false);
    player.stopping = false;
    player.visible = true;
    if (player.worker <= 0 || fcntl(player.fd,F_SETFL,O_NONBLOCK) < 0) {
      disconnect(); player.message = T_media_engine; desktop_invalidate(); return;
    }
    send_command((struct MediaPacket){MEDIA_ANALYSIS,sizeof(struct MediaSignal),sizeof(struct MediaDetailSignal),MEDIA_AUDIO_INFO});
    send_command((struct MediaPacket){MEDIA_WATCH_TRACKS,sizeof player.tracks,MEDIA_SUBTITLES,0});
    command(MEDIA_VOLUME,player.volume);
    command(MEDIA_VISUAL,(player.visual == VISUAL_COVER ? MEDIA_BOTH : player.visual) | (player.colors ? MEDIA_COLORS : 0));
  }
  if (player.fd < 0) return;
  const bool visible = linux_screen_awake() && !screen_guard_active() && window_content_visible(WIN_MEDIA);
  const bool fullscreen = window_fullscreen_id() == WIN_MEDIA;
  const bool animate = visible && (!queue.open || fullscreen);
  if (animate != player.visible) {
    player.visible = animate;
    if (animate) player.frame_idle_at = 0;
    command(MEDIA_VISIBLE,animate);
  }
  flush();
  const bool had_signal = player.have_signal, had_detail = player.detail_signal;
  bool received_signal = false;
  union VisualSignal prior_signal;
  for (unsigned i = 0; player.fd >= 0 && i < 4; ++i) {
    if (!player.header_read) {
      if (!read_part(&player.packet,sizeof player.packet)) break;
      player.read = 0;
      player.header_read = true;
    }
    struct MediaPacket packet = player.packet;
    bool changed = true;
    if (packet.type == MEDIA_FRAME && packet.first == MEDIA_WIDTH && packet.second == MEDIA_HEIGHT) {
      if (!player.back) player.back = malloc(FRAME_SIZE);
      if (!player.back) { disconnect(); player.message = T_media_failed; desktop_invalidate(); return; }
      if (!read_part(player.back,FRAME_SIZE)) break;
      if (discard_hidden_frames(animate)) {
        /* 舊畫格仍須收齊，讓後續播放狀態維持在正確的封包邊界。 */
        release_frame(&player.back);
        changed = false;
      } else {
        uint32_t *old = player.front;
        player.front = player.back;
        player.back = old;
        if (animate) player.frame_idle_at = 0;
        if (animate && linux_refresh_image_layer(old,player.front,MEDIA_WIDTH*MEDIA_HEIGHT)) changed = false;
      }
    } else if (packet.type == MEDIA_SIGNAL &&
               (packet.first == sizeof(struct MediaSignal) || packet.first == sizeof(struct MediaDetailSignal))) {
      if (!read_part(&player.next_signal,packet.first)) break;
      if (!received_signal) prior_signal = player.signal;
      received_signal = true;
      player.signal = player.next_signal;
      player.have_signal = true;
      player.detail_signal = packet.first == sizeof(struct MediaDetailSignal);
      changed = false;
    } else if ((packet.type==MEDIA_TRACKS || packet.type==MEDIA_SUBTITLES) && packet.first==sizeof player.tracks) {
      if (!read_part(&player.incoming_tracks,sizeof player.incoming_tracks)) break;
      struct MediaTracks *list=&player.incoming_tracks;
      bool valid=list->count<=MEDIA_TRACK_LIMIT && list->selected<=list->count;
      for (unsigned j=0;valid && j<list->count;++j) {
        struct MediaTrack *t=&list->items[j];
        valid=t->id && t->channels<=32 && !t->language[sizeof t->language-1];
        for (size_t k=0;valid && t->language[k];++k) valid=media_language_char(t->language[k]);
      }
      struct MediaTracks *target=packet.type==MEDIA_SUBTITLES ? &player.subtitles : &player.tracks;
      *target=valid ? *list : (struct MediaTracks){0};
    } else if (packet.type == MEDIA_AUDIO_INFO) {
      if (packet.first<=32 && packet.second<=768000 &&
          (packet.third==MEDIA_ROUTE_NONE || packet.third==MEDIA_ROUTE_DIRECT ||
           packet.third==MEDIA_ROUTE_SPATIAL_DEVICE)) {
        player.audio = (struct MediaAudioInfo){packet.third,packet.first,packet.second};
        if (window_content_visible(WIN_AUDIO_DEVICES)) desktop_invalidate();
      }
      changed = false;
    } else if (packet.type == MEDIA_STATUS) {
      bool had_audio = media_audio_visible();
      const bool finished = (packet.first & (MEDIA_READY|MEDIA_ENDED)) == (MEDIA_READY|MEDIA_ENDED) &&
                            !(player.status & MEDIA_ENDED);
      changed = player.status != packet.first || ((!fullscreen || media_view_fullscreen_controls(hal.millis())) &&
                (player.position != packet.second || player.duration != packet.third));
      player.status = packet.first;
      if (player.status & MEDIA_ENDED) player.receipt=0;
      if (!player.queued && player.receipt) player.reported=true;
      if (had_audio!=media_audio_visible() && window_content_visible(WIN_AUDIO_DEVICES)) desktop_invalidate();
      player.position = packet.second;
      player.duration = packet.third;
      player.message = !(player.status & MEDIA_READY) ? T_media_loading :
                       (player.status & MEDIA_BUFFERING) ? T_media_buffering : 0;
      if (finished && finish_item()) {
        player.header_read = false;
        if (visible) desktop_invalidate();
        return;
      }
    } else {
      disconnect(); player.message = T_media_failed; desktop_invalidate(); return;
    }
    player.header_read = false;
    player.read = 0;
    if (visible && changed) desktop_invalidate();
  }
  trim_frames(animate);
  if (player.visual == VISUAL_COVER || !animate || !received_signal || !player.have_signal) return;
  /* 中途收到的訊號不會畫到螢幕，只比較這輪最後一幀。 */
  bool visual_changed = !had_signal;
  if (!visual_idle()) {
    static const uint8_t silence[MEDIA_BARS];
    if (cycle_visual_colors() && memcmp(player.signal.basic.bars,silence,sizeof silence)) {
      unsigned phase = (unsigned)(hal.millis()/VISUAL_HUE_STEP_MS % (VISUAL_HUES*VISUAL_HUE_STEPS));
      visual_changed |= player.color_phase != phase;
      player.color_phase = phase;
    }
    if (player.visual != MEDIA_WAVEFORM)
      visual_changed |= memcmp(prior_signal.basic.bars,player.signal.basic.bars,sizeof player.signal.basic.bars) != 0;
    if (player.visual != MEDIA_SPECTRUM) {
      visual_changed |= (had_detail != player.detail_signal) ||
        (player.detail_signal ? memcmp(prior_signal.detail.wave,player.signal.detail.wave,sizeof player.signal.detail.wave)
                              : memcmp(prior_signal.basic.wave,player.signal.basic.wave,sizeof player.signal.basic.wave)) != 0;
    }
  }
  if (visual_changed && (window_focus() != WIN_MEDIA || !linux_refresh_opaque_region(draw_visual_pixels)))
    desktop_invalidate();
}

static struct ControlRect url_rect(int w) { return (struct ControlRect){12,52,w-72,36}; }
static struct ControlRect play_url_button(int w) { return (struct ControlRect){w-52,52,40,36}; }
static bool hit(int x,int y,struct ControlRect r) {
  return x >= r.x && y >= r.y && x < r.x+r.w && y < r.y+r.h;
}
static struct ControlRect source_button(bool stream) {
  return (struct ControlRect){stream ? 60 : 12,10,40,36};
}
static struct ControlRect queue_toggle(int w) { return (struct ControlRect){w-52,10,40,36}; }
static struct ControlRect queue_add(void) { return (struct ControlRect){18,58,40,36}; }
static struct ListView queue_rows(int w,int h) {
  return list_view((struct ControlRect){18,100,w-55,h-(host_enabled ? 110 : 210)},34);
}
static struct ScrollBar queue_bar(int w,int h) {
  struct ListView list = queue_rows(w,h);
  return scroll_bar((struct ControlRect){w-34,list.area.y,18,list.area.h},queue.count,
                    (size_t)list.rows,queue.first);
}
static void keep_queue_cursor_visible(void) {
  const struct Window *win = window_get(WIN_MEDIA);
  size_t rows = (size_t)queue_rows(win->w-4,win->h-40).rows;
  if (!rows || queue.cursor >= queue.count) return;
  if (queue.cursor < queue.first) queue.first = queue.cursor;
  else if (queue.cursor-queue.first >= rows) queue.first = queue.cursor-rows+1;
}
static void toggle_queue(void) {
  end_input();
  queue.open = !queue.open;
  queue.scroll = (struct ScrollBarInput){0};
  if (queue.open) keep_queue_cursor_visible();
  desktop_invalidate();
}
/* 重排只調整索引，不送出播放命令。重複的檔名也能保留正確的播放位置。 */
static size_t moved_index(size_t item,size_t from,size_t to) {
  if (item==from) return to;
  if (from<item && item<=to) return item-1;
  if (to<=item && item<from) return item+1;
  return item;
}
static bool queue_move(size_t from,size_t to) {
  if (from>=queue.count || to>=queue.count) return false;
  char *entry=queue.paths[from];
  if (from<to)
    memmove(queue.paths+from,queue.paths+from+1,(to-from)*sizeof entry);
  else if (from>to)
    memmove(queue.paths+to+1,queue.paths+to,(from-to)*sizeof entry);
  queue.paths[to]=entry;
  queue.current=moved_index(queue.current,from,to);
  if (queue.shuffle)
    for (size_t i=0;i<queue.count;i++) queue.order[i]=(uint8_t)moved_index(queue.order[i],from,to);
  queue.cursor=to;
  if (queue.open) keep_queue_cursor_visible();
  desktop_invalidate();
  return true;
}
static struct ControlRect queue_move_button(bool down) {
  return (struct ControlRect){down ? 110 : 64,58,40,36};
}
static struct ControlRect queue_repeat_button(int w) {
  int width=w-220;
  if (width>168) width=168;
  return (struct ControlRect){w-18-width,58,width,36};
}
static struct ControlRect queue_shuffle_button(int w) {
  return (struct ControlRect){queue_repeat_button(w).x-46,58,40,36};
}
static struct ControlRect queue_keep_button(int w) {
  int room=queue_shuffle_button(w).x-162;
  int width=room>=180 ? 180 : room>=40 ? 40 : 0;
  return (struct ControlRect){156,58,width,36};
}
static bool can_keep_current(void) {
  return queue.count>1 && queue.current<queue.count && !host_streaming && installation.worker<=0;
}
static void keep_current(void) {
  if (!can_keep_current()) return;
  /* 只搬移目前項目的所有權，保留播放程序、進度和宿主的音軌識別碼。 */
  char *current=queue.paths[queue.current];
  queue.paths[queue.current]=NULL;
  clear_queue();
  queue.paths[0]=current;
  queue.count=1;
  queue.current=queue.cursor=queue.order[0]=0;
  desktop_invalidate();
}
static bool can_shift(bool down) {
  return queue.cursor<queue.count && (down ? queue.cursor+1<queue.count : queue.cursor>0);
}
static void queue_shift(bool down) {
  if (can_shift(down)) queue_move(queue.cursor,down ? queue.cursor+1 : queue.cursor-1);
}
static void draw_queue(int w,int h) {
  control_card(12,52,w-24,h-(host_enabled ? 60 : 156));
  struct ControlRect add = queue_add();
  if (queue.count < FILE_PICKER_CHOICE_LIMIT)
    control_icon_action(add,IC_ADD,T_media_add_files,true);
  if (queue.count>1) {
    for (int down=0;down<2;++down) {
      struct ControlRect box=queue_move_button(down);
      control_draw_icon(box,down ? IC_DOWN : IC_UP,false,can_shift(down));
      control_hint(box,down ? T_media_move_down : T_media_move_up);
    }
  }
  struct ControlRect keep=queue_keep_button(w);
  if (keep.w && can_keep_current()) {
    if (keep.w>40)
      control_action(keep.x,keep.y,keep.w,IC_PIN,tr(T_media_keep_current),false);
    else control_draw_icon(keep,IC_PIN,false,true);
    control_hint(keep,T_media_keep_hint);
  }
  struct ControlRect repeat=queue_repeat_button(w);
  if (queue_modes_supported() && repeat.w>=40) {
    control_icon_action(queue_shuffle_button(w),IC_SHUFFLE,
                        queue.shuffle ? T_media_shuffle_on : T_media_shuffle_off,queue.shuffle);
    const unsigned titles[]={T_media_repeat_off,T_media_repeat_all,T_media_repeat_one};
    if (repeat.w>=104)
      control_action(repeat.x,repeat.y,repeat.w,IC_RELOAD,tr(titles[queue.repeat]),queue.repeat!=REPEAT_OFF);
    else control_draw_icon(repeat,IC_RELOAD,queue.repeat!=REPEAT_OFF,true);
    control_hint(repeat,repeat.w>=104 ? T_media_repeat_hint : titles[queue.repeat]);
  }
  if (!queue.count) {
    label(24,104,tr(T_media_queue_empty),DIM,1,w-24);
    return;
  }
  struct ListView list = queue_rows(w,h);
  if (queue.first > scroll_last(queue.count,(size_t)list.rows))
    queue.first = scroll_last(queue.count,(size_t)list.rows);
  for (int i = 0; i < list.rows && queue.first+(size_t)i < queue.count; ++i) {
    size_t entry = queue.first+(size_t)i;
    struct ControlRect row = list_view_row(list,i);
    list_view_row_draw(row,entry == queue.cursor || entry == queue.current,(i&1) != 0);
    linux_icon(entry == queue.current ? IC_PLAY : IC_FILE,row.x+6,row.y+7,20,ACCENT,0);
    const char *name = strrchr(queue.paths[entry],'/')+1;
    row_label(row.x+34,row.y,row.w-72,row.h,name,INK,1,false);
    linux_icon(IC_CLOSE,row.x+row.w-29,row.y+8,18,DIM,0);
    control_hint((struct ControlRect){row.x+row.w-34,row.y,34,row.h},T_hint_remove_item);
  }
  scroll_bar_draw(queue_bar(w,h),&queue.scroll);
}
static void remove_item(size_t item) {
  if (item >= queue.count) return;
  const bool active = item == queue.current;
  size_t pos=order_position(item,queue.count);
  if (queue.shuffle) {
    size_t out=0;
    for (size_t i=0;i<queue.count;i++) {
      unsigned index=queue.order[i];
      if (index!=item) queue.order[out++]=(uint8_t)(index-(index>item));
    }
  }
  free(queue.paths[item]);
  --queue.count;
  memmove(queue.paths+item,queue.paths+item+1,(queue.count-item)*sizeof queue.paths[0]);
  queue.cursor = queue.count ? (item < queue.count ? item : queue.count-1) : SIZE_MAX;
  if (active) {
    queue.current = SIZE_MAX;
    host_stop();
    stop_playback();
    if (queue.count) start_item(item_at(pos<queue.count ? pos :
      (queue.repeat==REPEAT_ALL ? 0 : queue.count-1)));
  } else if (queue.current != SIZE_MAX && item < queue.current) --queue.current;
  desktop_invalidate();
}
/* 版本、總數、目前編號（0 表示未選取），接著是以 NUL 分隔的檔名。 */
size_t media_queue_snapshot(unsigned char *out,size_t capacity) {
  if (capacity<3) return 0;
  out[0]=1;
  out[1]=(unsigned char)queue.count;
  out[2]=queue.current<queue.count ? (unsigned char)(queue.current+1) : 0;
  size_t used=3;
  for (size_t i=0;i<queue.count;++i) {
    const char *name=strrchr(queue.paths[i],'/')+1;
    size_t bytes=strlen(name)+1;
    if (bytes>capacity-used) return 0;
    memcpy(out+used,name,bytes);
    used+=bytes;
  }
  return used;
}
/* 唯讀快照不帶檔名或網址。宿主未提供時間軸時不推斷其進度。 */
void media_playback_snapshot(unsigned char out[12]) {
  enum { IDLE, LOADING, PLAYING, PAUSED, BUFFERING, ENDED, EXTERNAL, FAILED };
  memset(out,0,12);
  out[0]=1;
  if (host_playing) {
    out[1]=EXTERNAL;
    if (!host_streaming) {
      if (player.status & MEDIA_ENDED) out[1]=ENDED;
      else if (timeline.state) {
        out[1]=timeline.state;
        out[2]=host_can_seek();
        out[3]=timeline.kind;
        for (unsigned i=0;i<4;++i) {
          out[4+i]=(unsigned char)(timeline.position>>(8*i));
          out[8+i]=(unsigned char)(timeline.duration>>(8*i));
        }
      }
    }
    return;
  }
  if (player.fd<0) {
    bool failed=player.message==T_media_failed || player.message==T_media_engine || player.message==T_media_invalid;
    out[1]=player.queued ? LOADING : failed ? FAILED : IDLE;
    return;
  }
  if (!(player.status & MEDIA_READY)) { out[1]=LOADING; return; }
  out[1]=(player.status & MEDIA_ENDED) ? ENDED : (player.status & MEDIA_PAUSED) ? PAUSED :
         (player.status & MEDIA_BUFFERING) ? BUFFERING : PLAYING;
  out[2]=(player.status & MEDIA_SEEKABLE) && player.duration;
  out[3]=(player.status & MEDIA_AUDIO_ONLY) ? 1 : 2;
  for (unsigned i=0;i<4;++i) {
    out[4+i]=(unsigned char)(player.position>>(8*i));
    out[8+i]=(unsigned char)(player.duration>>(8*i));
  }
}
/* 只傳音軌順序、聲道與語言，不傳來源路徑、標題或解碼器內部編號。 */
size_t media_tracks_snapshot(unsigned char *out,size_t capacity,bool subtitles) {
  const struct MediaTracks *list=subtitles ? &player.subtitles : &player.tracks;
  size_t bytes=3+17*list->count;
  if (capacity<bytes) return 0;
  out[0]=1;
  out[1]=list->count;
  out[2]=list->selected;
  for (unsigned i=0;i<list->count;++i) {
    const struct MediaTrack *track=&list->items[i];
    out[3+17*i]=track->channels;
    memset(out+4+17*i,0,16);
    memcpy(out+4+17*i,track->language,strlen(track->language));
  }
  return bytes;
}
static unsigned char select_track(unsigned index,bool subtitles) {
  if (host_playing || player.fd<0 || !(player.status & MEDIA_READY)) return 8;
  const struct MediaTracks *list=subtitles ? &player.subtitles : &player.tracks;
  if (!list->count || (!index && !subtitles) || index>list->count) return subtitles ? 11 : 10;
  unsigned id=index ? list->items[index-1].id : 0;
  return send_command((struct MediaPacket){subtitles ? MEDIA_SELECT_SUBTITLE : MEDIA_SELECT_TRACK,index,id,0}) ? 0 : 8;
}
static void next_track(void) {
  if (player.tracks.count>1) select_track(player.tracks.selected%player.tracks.count+1,false);
}
static void next_subtitle(void) {
  if (player.subtitles.count) select_track((player.subtitles.selected+1)%(player.subtitles.count+1),true);
}
static unsigned char host_control(const char *action,unsigned ms,bool timed) {
  if (!host_controllable()) return 8;
  if (timed && (!host_seek || !timeline.duration)) return 9;
  char message[64];
  snprintf(message,sizeof message,timed ? "control %u %u %s %u" : "control %u %u %s",
           host_track,++timeline.serial,action,ms);
  player.receipt=0;
  send_frame((char)HOST_MEDIA_FRAME,message);
  return 0;
}
static unsigned char transport(unsigned type,unsigned value) {
  if (host_playing) {
    if (type==MEDIA_SET_PAUSED) return host_control(value ? "pause" : "resume",0,false);
    if (type==MEDIA_SEEK) return value>timeline.duration ? 9 : host_control("seek",value,true);
    return 8;
  }
  if (player.fd<0 || !(player.status & MEDIA_READY)) return 8;
  if (type==MEDIA_SEEK && (!(player.status & MEDIA_SEEKABLE) || !player.duration || value>player.duration)) return 9;
  return send_command((struct MediaPacket){type,value,0,0}) ? 0 : 8;
}
/* 0 查詢，1 到 101 指定音量，102 恢復上次非零音量。 */
static bool set_player_volume(unsigned value) {
  if (value>100) return false;
  if (host_enabled) {
    if (!host_volume_ready()) return false;
    char message[64];
    snprintf(message,sizeof message,"volume %u %u %u",host_track,++host_volume.serial,value);
    host_volume.confirmed=false;
    send_frame((char)HOST_MEDIA_FRAME,message);
  } else if (value==player.volume) return true;
  else if (player.fd>=0 && !send_command((struct MediaPacket){MEDIA_VOLUME,value,0,0})) return false;
  if (player.volume) player.restore_volume=player.volume;
  player.volume=value;
  desktop_invalidate();
  return true;
}
static bool unmute_player(void) {
  return player.volume || set_player_volume(player.restore_volume ? player.restore_volume : 100);
}
unsigned char media_playback_volume(unsigned code,unsigned char *level) {
  if (code>102) return 4;
  if (host_enabled) {
    if (!host_volume_ready() || (!code && !host_volume.confirmed)) return 8;
  } else if (player.fd<0 || !(player.status & MEDIA_READY) || player.stopping) return 8;
  if (code && !(code==102 ? unmute_player() : set_player_volume(code-1))) return 8;
  *level=player.volume;
  return 0;
}
static void toggle_player_mute(void) {
  if (player.volume) set_player_volume(0);
  else unmute_player();
}
unsigned char media_playback_speed(void) {
  unsigned speed=(player.status>>MEDIA_SPEED_SHIFT)&255;
  if (host_playing || player.fd<0 || !(player.status & MEDIA_READY) || !media_speed_valid(speed)) return 0;
  return speed;
}
static unsigned char seek_percent(unsigned percent) {
  if (percent>100) return 9;
  unsigned duration=host_playing ? timeline.duration : player.duration;
  return transport(MEDIA_SEEK,(unsigned)((uint64_t)duration*percent/100));
}
static unsigned char skip_ms(unsigned ms,bool back) {
  if (host_playing) return ms ? host_control(back ? "back" : "forward",ms,true) : 9;
  if (player.fd<0 || !(player.status & MEDIA_READY)) return 8;
  if (!ms || !(player.status & MEDIA_SEEKABLE) || !player.duration) return 9;
  if (player.status & MEDIA_CAN_SKIP)
    return send_command((struct MediaPacket){MEDIA_SKIP,ms,back,0}) ? 0 : 8;
  /* 舊版引擎只認得絕對時間。 */
  int64_t target=(int64_t)player.position+(back ? -(int64_t)ms : (int64_t)ms);
  return transport(MEDIA_SEEK,target<0 ? 0 : target>player.duration ? player.duration : (unsigned)target);
}
void media_visual_snapshot(unsigned char out[3]) {
  load_preferences();
  out[0]=1;
  out[1]=player.visual;
  out[2]=player.colors;
}
static void set_visual(unsigned mode,bool colors) {
  if (mode==player.visual && colors==player.colors) return;
  player.visual=mode;
  player.colors=colors;
  /* 新引擎共用分析資料，舊引擎則依設定產生畫面。 */
  command(MEDIA_VISUAL,(mode==VISUAL_COVER ? MEDIA_BOTH : mode) | (colors ? MEDIA_COLORS : 0));
  save_preferences();
  desktop_invalidate();
}
// 桌面只保留最近一次要求。重新開啟檔案、播畢或另一筆控制指令均取消確認。
unsigned char media_playback_request(const char *op,size_t length,unsigned char id[8]) {
  if (!((length==1 && (*op=='h' || *op=='g')) || (length==2 && *op=='R') ||
        (length>=2 && length<=11 && *op=='j') || (length>=2 && length<=4 && *op=='P'))) return 4;
  if (player.status & MEDIA_ENDED) return 8;
  uint64_t nonce;
  if (getrandom(&nonce,sizeof nonce,GRND_NONBLOCK)!=sizeof nonce || !nonce) return 8;
  unsigned char error=media_queue_control(op,length);
  if (error) return error;
  player.receipt=nonce;
  player.reported=false;
  memcpy(id,&nonce,sizeof nonce);
  return 0;
}
bool media_playback_observe(const char id[8],unsigned char out[2]) {
  if (!player.receipt || memcmp(id,&player.receipt,8) || (host_playing ? host_streaming : player.fd<0)) return false;
  unsigned char snapshot[12];
  media_playback_snapshot(snapshot);
  // 僅採用送出指令之後的播放中或已暫停回報，緩衝期間繼續等候。
  out[0]=player.reported && (snapshot[1]==2 || snapshot[1]==3) ? snapshot[1] : 0;
  out[1]=media_playback_speed();
  return true;
}
unsigned char media_queue_set_modes(char shuffle,char repeat,unsigned char state[2]) {
  /* 一次驗證兩欄，再套用到同一個播放清單。保留的欄位只讀取桌面當下狀態。 */
  if ((shuffle=='=' && repeat=='=') ||
      (shuffle!='=' && shuffle!='0' && shuffle!='1') ||
      (repeat!='=' && (repeat<'0' || repeat>='0'+REPEAT_COUNT))) return 4;
  if (host_streaming || installation.worker>0 || (player.name[0] && !queue.count)) return 6;
  if (!queue_modes_supported()) return 8;
  if (shuffle!='=') set_shuffle(shuffle=='1');
  if (repeat!='=' && queue.repeat!=(unsigned)(repeat-'0')) set_repeat(repeat-'0');
  if (state) {
    state[0]=queue.shuffle;
    state[1]=media_queue_repeat();
  }
  return 0;
}
unsigned char media_queue_control(const char *op,size_t length) {
  if (!length || memchr(op,0,length)) return 4;
  if (length==3 && *op=='W') {
    /* 先驗證兩個欄位，再依桌面當下的偏好合併，避免查詢和設定之間的競態。 */
    if ((op[1]!='=' && (op[1]<'0' || op[1]>'0'+VISUAL_COVER)) ||
        (op[2]!='=' && op[2]!='+' && op[2]!='-') || (op[1]=='=' && op[2]=='=')) return 4;
    load_preferences();
    set_visual(op[1]=='=' ? player.visual : (unsigned)(op[1]-'0'),
               op[2]=='=' ? player.colors : op[2]=='+');
    return 0;
  }
  if (length==2 && *op=='V') {
    load_preferences();
    if (op[1]>='0' && op[1]<='0'+VISUAL_COVER) set_visual(op[1]-'0',player.colors);
    else if (op[1]=='+' || op[1]=='-') set_visual(player.visual,op[1]=='+');
    else return 4;
    return 0;
  }
  if (length==2 && *op=='u') return select_track((unsigned char)op[1],false);
  if (length==2 && *op=='v') return select_track((unsigned char)op[1],true);
  if (length==1 && *op=='x') return select_track(0,true);
  if (length==1 && (*op=='h' || *op=='g')) {
    /* 舊版引擎無法保證重送安全，不能根據上次回報猜測是否要切換。 */
    if ((!host_playing && !(player.status & MEDIA_CAN_SET_PAUSED)) || (player.status & MEDIA_ENDED)) return 8;
    return transport(MEDIA_SET_PAUSED,*op=='h');
  }
  if (length==2 && *op=='R') {
    unsigned speed=(unsigned char)op[1];
    if (!media_speed_valid(speed)) return 4;
    return media_playback_speed() ? transport(MEDIA_SPEED,speed) : 8;
  }
  if (length==1 && *op=='t') return transport(MEDIA_TOGGLE,0);
  if (*op=='j' || *op=='J' || *op=='P') {
    size_t start=*op=='J' ? 2 : 1;
    if (length<=start || length>start+10) return 4;
    if (*op=='J' && op[1]!='+' && op[1]!='-') return 4;
    uint64_t value=0;
    for (size_t i=start;i<length;++i) {
      if (op[i]<'0' || op[i]>'9') return 4;
      value=value*10+(op[i]-'0');
    }
    if (value>UINT32_MAX) return 9;
    if (*op=='J') return skip_ms((unsigned)value,op[1]=='-');
    if (*op=='P') return seek_percent((unsigned)value);
    return transport(MEDIA_SEEK,(unsigned)value);
  }
  if (host_streaming || installation.worker>0 || (player.name[0] && !queue.count)) return 6;
  if (length==1 && *op=='s') {
    media_view_open();
    if (window_fullscreen_id()==WIN_MEDIA) window_fullscreen_set(WIN_MEDIA,false);
    if (!queue.open) toggle_queue();
    return 0;
  }
  if (length==1 && *op=='K') {
    if (queue.current>=queue.count) return 5;
    keep_current();
    return 0;
  }
  if (length==1 && *op=='c') {
    if (queue.count) {
      host_stop();
      stop_playback();
      clear_queue();
      desktop_invalidate();
    }
    return 0;
  }
  if (length==2 && *op=='f' && op[1]!='=') return media_queue_set_modes(op[1],'=',NULL);
  if (length==2 && *op=='d' && op[1]!='=') return media_queue_set_modes('=',op[1],NULL);
  if (length==1 && (*op=='n' || *op=='b')) {
    size_t next=adjacent_item(*op=='n',false);
    if (next==SIZE_MAX) return 5;
    return start_item(next) ? 0 : 4;
  }
  if (length==2 && (*op=='p' || *op=='r')) {
    size_t index=(unsigned char)op[1]-1;
    if (index>=queue.count) return 5;
    if (*op=='p') return start_item(index) ? 0 : 4;
    remove_item(index);
    return 0;
  }
  if (length==3 && *op=='m')
    return queue_move((unsigned char)op[1]-1,(unsigned char)op[2]-1) ? 0 : 5;
  if (length>2 && *op=='a' && op[1]=='/' && length<=MEDIA_TEXT_LIMIT) {
    if (queue.count>=FILE_PICKER_CHOICE_LIMIT) return 7;
    if (!media_view_can_open()) return 3;
    char *path=strndup(op+1,length-1);
    if (!path) return 4;
    const char *name=strrchr(path,'/')+1;
    if (!*name || strlen(name)>NAME_MAX) { free(path); return 4; }
    char *items[]={path};
    if (!commit_items(items,1,true)) { free(path); return 4; }
    if (!window_get(WIN_MEDIA)->open) media_view_open();
    return 0;
  }
  return 4;
}
void media_view_scroll(int x,int y,int w,int h,int lines) {
  if (!queue.open || !hit(x,y,(struct ControlRect){12,100,w-24,h-(host_enabled ? 104 : 204)})) return;
  struct ScrollBar bar = queue_bar(w,h);
  if (!bar.last) return;
  queue.first = scroll_step(queue.first,bar.last,lines);
  scroll_bar_show(&queue.scroll,hal.millis());
  desktop_invalidate();
}
void media_view_hover(int x,int y,int w,int h) {
  if (queue.open && scroll_bar_hover(queue_bar(w,h),&queue.scroll,x,y,hal.millis())) desktop_invalidate();
}
bool media_view_motion(int y,bool down,int w,int h) {
  if (!queue.open || !queue.scroll.dragging) return false;
  if (scroll_bar_motion(queue_bar(w,h),&queue.scroll,y,down,hal.millis(),&queue.first)) desktop_invalidate();
  return true;
}
void media_view_tick(uint64_t now) {
  if (queue.open && scroll_bar_tick(&queue.scroll,now) && window_content_visible(WIN_MEDIA)) desktop_invalidate();
  if (player.fullscreen_controls_until && now >= player.fullscreen_controls_until) {
    player.fullscreen_controls_until = 0;
    if (window_fullscreen_id() == WIN_MEDIA && !media_view_fullscreen_controls(now)) desktop_invalidate();
  }
}
bool media_view_focus_input(int x,int y,int w) {
  if (show_installation() || !player.stream_field || !hit(x,y,url_rect(w))) return false;
  player.editing = true;
  input_caret_reset();
  return true;
}
static void time_label(char *text,size_t capacity,unsigned time) {
  unsigned seconds = time/1000;
  if (seconds >= 3600) snprintf(text,capacity,"%u:%02u:%02u",seconds/3600,seconds/60%60,seconds%60);
  else snprintf(text,capacity,"%u:%02u",seconds/60,seconds%60);
}
static struct ControlRect fullscreen_panel(int w,int h) {
  const int width = w < 676 ? w-36 : 640;
  return (struct ControlRect){(w-width)/2,h-118,width,100};
}
static struct ControlRect fullscreen_seek(struct ControlRect panel) {
  return (struct ControlRect){panel.x+20,panel.y+16,panel.w-40,24};
}
static struct ControlRect fullscreen_exit(struct ControlRect panel) {
  return (struct ControlRect){panel.x+panel.w-58,panel.y+53,40,36};
}
static struct ControlRect speed_button(int w,int h,bool full) {
  struct ControlRect panel=fullscreen_panel(w,h);
  int x=full ? fullscreen_exit(panel).x-76 : w-196;
  int y=full ? panel.y+54 : h-37;
  if (!media_playback_speed() || x<(full ? panel.x+172 : 194)) return (struct ControlRect){0};
  return (struct ControlRect){x,y,68,34};
}
static void draw_speed(struct ControlRect box,bool full) {
  if (!box.w) return;
  unsigned rate=media_playback_speed();
  char text[16];
  if (rate%100) snprintf(text,sizeof text,"%u.%02u×",rate/100,rate%100);
  else snprintf(text,sizeof text,"%u×",rate/100);
  rounded(box.x,box.y,box.w,box.h,8,full ? 0x34465e : TINT);
  control_fit_caption(box,text,full ? 0xffffff : ACCENT,linux_font_pixels(14),true);
  control_hint(box,T_media_speed);
}
static struct ControlRect fullscreen_visual_toolbar(struct ControlRect panel) {
  const int limit = VISUAL_OPTIONS*VISUAL_OPTION_WIDTH+(VISUAL_OPTIONS-1)*VISUAL_OPTION_GAP;
  const int width = panel.w < limit ? panel.w : limit;
  return (struct ControlRect){panel.x+(panel.w-width)/2,panel.y-VISUAL_FULL_TOOLBAR,width,VISUAL_FULL_TOOLBAR-6};
}
enum PlaybackControl { PLAYBACK_TOGGLE, PLAYBACK_PREVIOUS, PLAYBACK_NEXT, PLAYBACK_FULLSCREEN };
static struct ControlRect playback_button(enum PlaybackControl action,int h) {
  return (struct ControlRect){12+46*action,h-36,38,36};
}
static struct ControlRect fullscreen_playback_button(struct ControlRect panel,enum PlaybackControl action) {
  return (struct ControlRect){panel.x+18+48*action,panel.y+53,40,36};
}
static bool show_visual(void) {
  return (player.status & MEDIA_AUDIO_ONLY) && (player.visual == VISUAL_COVER || player.have_signal || !player.front);
}
static struct ControlRect visual_toolbar(int w) {
  return (struct ControlRect){12,player.stream_field ? 94 : 52,w-24,VISUAL_OPTION_HEIGHT};
}
static struct ControlRect visual_option(struct ControlRect toolbar,unsigned index) {
  int width = (toolbar.w-(VISUAL_OPTIONS-1)*VISUAL_OPTION_GAP)/VISUAL_OPTIONS;
  if (width > VISUAL_OPTION_WIDTH) width = VISUAL_OPTION_WIDTH;
  return (struct ControlRect){toolbar.x+(int)index*(width+VISUAL_OPTION_GAP),
                              toolbar.y+(toolbar.h-VISUAL_OPTION_HEIGHT)/2,width,VISUAL_OPTION_HEIGHT};
}
static void draw_visual_toolbar(struct ControlRect toolbar) {
  static const struct { enum Icon icon; unsigned title; } options[VISUAL_OPTIONS] = {
    [MEDIA_SPECTRUM] = {IC_USAGE,T_media_spectrum},
    [MEDIA_WAVEFORM] = {IC_WAVEFORM,T_media_waveform},
    [MEDIA_BOTH] = {IC_SPECTRUM_WAVEFORM,T_media_both},
    [VISUAL_COVER] = {IC_IMAGE,T_media_cover},
    [VISUAL_COLORS_OPTION] = {IC_COLORS,T_media_colors},
  };
  for (unsigned i = 0; i < VISUAL_OPTIONS; ++i) {
    control_icon_action(visual_option(toolbar,i),options[i].icon,options[i].title,
                        i == VISUAL_COLORS_OPTION ? player.colors : i == player.visual);
  }
}
static bool tap_visual_toolbar(int x,int y,struct ControlRect toolbar) {
  for (unsigned i = 0; i < VISUAL_OPTIONS; ++i) {
    if (!hit(x,y,visual_option(toolbar,i))) continue;
    set_visual(i == VISUAL_COLORS_OPTION ? player.visual : i,
               i == VISUAL_COLORS_OPTION ? !player.colors : player.colors);
    return true;
  }
  return false;
}
static void draw_visual(int x,int y,int w,int h);
/* 兩種軌道共用同一套版面計算，縮窄時先讓出檔名空間。 */
static struct ControlRect track_box(int left,int right,int y,bool sub) {
  bool audio=player.tracks.count>1;
  bool captions=player.subtitles.count>0;
  int width=audio && captions ? (right-left-8)/2 : right-left;
  if (width>156) width=156;
  if (width<40 || !(sub ? captions : audio)) return (struct ControlRect){0};
  return (struct ControlRect){right-width-(sub && audio ? width+8 : 0),y,width,36};
}
static struct ControlRect track_button(int w,bool sub) {
  struct ControlRect stream=source_button(true);
  return track_box(stream.x+stream.w+8,queue_toggle(w).x-8,10,sub);
}
static struct ControlRect fullscreen_track(struct ControlRect panel,bool sub) {
  return track_box(panel.x,panel.x+panel.w,panel.y-44,sub);
}
static void draw_subtitle(struct ControlRect box) {
  unsigned index=player.subtitles.selected;
  char caption[48];
  if (index) {
    const char *lang=player.subtitles.items[index-1].language;
    snprintf(caption,sizeof caption,"CC %u/%u · %s",index,player.subtitles.count,lang[0] ? lang : "–");
  } else snprintf(caption,sizeof caption,"%s",tr(T_media_subtitle_off));
  control_face(box.x,box.y,box.w,box.h,false);
  control_fit_caption((struct ControlRect){box.x+4,box.y,box.w-8,box.h},caption,INK,linux_font_pixels(14),true);
  control_hint(box,T_media_next_subtitle);
}
static void draw_track(struct ControlRect box) {
  unsigned index=player.tracks.selected;
  const struct MediaTrack *track=index ? &player.tracks.items[index-1] : NULL;
  char caption[64],channels[16]="";
  if (track && track->channels) snprintf(channels,sizeof channels," · %u ch",track->channels);
  snprintf(caption,sizeof caption,"%u/%u · %s%s",index,player.tracks.count,
           track && track->language[0] ? track->language : "–",channels);
  control_face(box.x,box.y,box.w,box.h,false);
  control_fit_caption((struct ControlRect){box.x+4,box.y,box.w-8,box.h},caption,INK,linux_font_pixels(14),true);
  control_hint(box,T_media_next_audio_track);
}
static void draw_fullscreen(int w,int h) {
  const bool controls = media_view_fullscreen_controls(hal.millis());
  const bool audio = player.status & MEDIA_AUDIO_ONLY;
  rect(0,0,w,h,0);
  if (show_visual()) {
    draw_visual(12,12,w-24,h-24-(controls ? 118+VISUAL_FULL_TOOLBAR : 0));
  } else if (player.front) {
    int width = w, height = width*MEDIA_HEIGHT/MEDIA_WIDTH;
    if (height > h) { height = h; width = height*MEDIA_WIDTH/MEDIA_HEIGHT; }
    linux_image_blit_scaled((w-width)/2,(h-height)/2,width,height,player.front,MEDIA_WIDTH,MEDIA_HEIGHT);
  }
  if (!controls) return;
  struct ControlRect panel = fullscreen_panel(w,h), seek = fullscreen_seek(panel), exit = fullscreen_exit(panel);
  if (audio) draw_visual_toolbar(fullscreen_visual_toolbar(panel));
  else {
    struct ControlRect sound=fullscreen_track(panel,false),sub=fullscreen_track(panel,true);
    if (sound.w) draw_track(sound);
    if (sub.w) draw_subtitle(sub);
  }
  rounded(panel.x,panel.y,panel.w,panel.h,13,0x17202c);
  rounded(seek.x,seek.y+9,seek.w,6,3,0x536278);
  if (player.duration) {
    unsigned position = player.position < player.duration ? player.position : player.duration;
    int progress = (int)((uint64_t)seek.w*position/player.duration);
    if (progress) rounded(seek.x,seek.y+9,progress,6,3,0x85baff);
  }
  char at[20], end[20], time[48];
  time_label(at,sizeof at,player.position);
  time_label(end,sizeof end,player.duration);
  snprintf(time,sizeof time,"%s / %s",at,player.duration ? end : "–");
  bool paused = (player.status & (MEDIA_PAUSED|MEDIA_ENDED)) || !(player.status & MEDIA_READY);
  control_icon_action(fullscreen_playback_button(panel,PLAYBACK_TOGGLE),paused ? IC_PLAY : IC_PAUSE,
                      paused ? T_media_play : T_plan_pause,false);
  if (has_previous())
    control_icon_action(fullscreen_playback_button(panel,PLAYBACK_PREVIOUS),IC_BACK,T_media_previous,false);
  if (has_next())
    control_icon_action(fullscreen_playback_button(panel,PLAYBACK_NEXT),IC_FORWARD,T_media_next,false);
  struct ControlRect speed=speed_button(w,h,true);
  label(panel.x+164,panel.y+62,time,0xe7eef9,1,(speed.w ? speed.x : exit.x)-12);
  draw_speed(speed,true);
  control_icon_action(exit,IC_EXIT_FULLSCREEN,T_media_fullscreen_exit,false);
  if (player.message) {
    bool waiting = player.message == T_media_loading || player.message == T_media_buffering;
    if (waiting) linux_activity(seek.x,panel.y+31,0x85baff);
    label(seek.x+(waiting ? 26 : 0),panel.y+36,tr(player.message),0xbacbe2,1,seek.x+seek.w);
  }
}
static void fullscreen_tap(int x,int y,int w,int h) {
  bool shown = media_view_fullscreen_controls(hal.millis());
  media_view_fullscreen_reveal();
  if (!shown) return;
  struct ControlRect panel = fullscreen_panel(w,h), seek = fullscreen_seek(panel);
  if ((player.status & MEDIA_AUDIO_ONLY) && tap_visual_toolbar(x,y,fullscreen_visual_toolbar(panel))) return;
  if (hit(x,y,fullscreen_track(panel,true))) { next_subtitle(); return; }
  if (hit(x,y,fullscreen_track(panel,false))) { next_track(); return; }
  if (hit(x,y,speed_button(w,h,true))) command(MEDIA_SPEED,MEDIA_SPEED_CYCLE);
  else if (hit(x,y,fullscreen_exit(panel))) media_view_toggle_fullscreen();
  else if (hit(x,y,seek) && (player.status & MEDIA_SEEKABLE) && player.duration)
    command(MEDIA_SEEK,(unsigned)((uint64_t)(x-seek.x)*player.duration/seek.w));
  else if (hit(x,y,fullscreen_playback_button(panel,PLAYBACK_TOGGLE))) command(MEDIA_TOGGLE,0);
  else if (has_previous() && hit(x,y,fullscreen_playback_button(panel,PLAYBACK_PREVIOUS))) previous_item();
  else if (has_next() && hit(x,y,fullscreen_playback_button(panel,PLAYBACK_NEXT))) next_item();
}
static unsigned mix_rgb(unsigned from,unsigned to,unsigned amount) {
  unsigned out = 0;
  for (unsigned shift = 0; shift < 24; shift += 8) {
    unsigned a = (from >> shift) & 255, b = (to >> shift) & 255;
    out |= ((a*(256-amount)+b*amount)>>8)<<shift;
  }
  return out;
}
static void visual_bar_colors(unsigned *gradient,bool idle) {
  /* 綠、青、藍、紫、橘、黃平滑循環。每幀共用同一組漸層色階。 */
  static const struct { unsigned base, middle, tip; } hues[VISUAL_HUES] = {
    {0x37be7b,0x69dab4,0xcbf6df}, {0x26bbad,0x70e3da,0xccfaf5},
    {0x428fde,0x81b5f3,0xd4e7ff}, {0x7865dc,0xb69df7,0xeadcff},
    {0xde8244,0xf5b474,0xffe4c8}, {0xceb541,0xe9d56f,0xfaf2c6},
  };
  const unsigned phase = player.colors ? player.color_phase : 0;
  const unsigned from = phase/VISUAL_HUE_STEPS, to = (from+1)%VISUAL_HUES;
  const unsigned blend = phase%VISUAL_HUE_STEPS;
  const unsigned base = mix_rgb(0x142c25,mix_rgb(hues[from].base,hues[to].base,blend),idle ? 114 : 230);
  const unsigned middle = mix_rgb(hues[from].middle,hues[to].middle,blend);
  const unsigned tip = mix_rgb(hues[from].tip,hues[to].tip,blend);
  for (unsigned i = 0; i < 12; ++i)
    gradient[i] = i < 6 ? mix_rgb(base,middle,i*256/6) : mix_rgb(middle,tip,(i-6)*256/5);
}
struct WaveColumn { int top, bottom, midpoint; };
static unsigned detail_sample(int i) {
  const unsigned value = player.signal.detail.wave[i];
  return value < MEDIA_LEVELS ? value : MEDIA_LEVELS/2;
}
static struct WaveColumn wave_column(int x,int width) {
  if (player.detail_signal && width < MEDIA_DETAIL_POINTS) {
    /* 取樣密度高於畫素時保留峰值，並用平均振幅畫出中心曲線。 */
    const int first = x*MEDIA_DETAIL_POINTS/width, end = (x+1)*MEDIA_DETAIL_POINTS/width;
    unsigned low = MEDIA_LEVELS, high = 0, total = 0;
    for (int i = first; i < end; ++i) {
      const unsigned level = detail_sample(i);
      if (level < low) low = level;
      if (level > high) high = level;
      total += level;
    }
    return (struct WaveColumn){(int)low*256,(int)high*256,(int)(total*256)/(end-first)};
  }
  const int points = player.detail_signal ? MEDIA_DETAIL_POINTS : MEDIA_WAVE_POINTS;
  const int point = (int)((int64_t)x*(points-1)*256/(width-1));
  const int a = point/256, b = a < points-1 ? a+1 : a, fraction = point%256;
  if (player.detail_signal) {
    const int level = (int)((256-fraction)*detail_sample(a)+fraction*detail_sample(b));
    return (struct WaveColumn){level,level,level};
  }
  const struct MediaSignal *signal = &player.signal.basic;
  int top = (256-fraction)*signal->wave[a].top+fraction*signal->wave[b].top;
  int bottom = (256-fraction)*signal->wave[a].bottom+fraction*signal->wave[b].bottom;
  if (top > bottom || bottom >= MEDIA_LEVELS*256) top = bottom = MEDIA_LEVELS*128;
  return (struct WaveColumn){top,bottom,(top+bottom)/2};
}
static void draw_visual_pixels(int x,int y,int w,int h) {
  if (w <= 13 || h <= 16) return;
  const bool idle = visual_idle();
  const bool active = player.have_signal && !idle;
  const unsigned wave = 0xcdfae2, glow = 0x4ed097;
  const int middle = h/2;
  for (int i = 0; i < h; ++i) {
    unsigned color = i < middle ? mix_rgb(0x10251e,0x163a2f,(unsigned)(i*256/middle)) :
                     mix_rgb(0x163a2f,0x0b1210,(unsigned)((i-middle)*256/(h-middle)));
    rect(x,y+i,w,1,color);
  }
  x += 6; y += 4; w -= 12; h -= 8;
  if (player.visual != MEDIA_WAVEFORM) {
    unsigned colors[12];
    visual_bar_colors(colors,idle);
    const int reach = h*4/5;
    const int column = w/MEDIA_BARS;
    const int gap = column > 12 ? 3 : column > 2 ? 2 : column > 1 ? 1 : 0;
    static const uint8_t baseline[] = {3,4,5,5,4,3};
    for (unsigned i = 0; i < MEDIA_BARS; ++i) {
      unsigned level = active ? player.signal.basic.bars[i] : idle ? baseline[i%sizeof baseline] : 0;
      int height = (int)(level > MEDIA_LEVELS ? MEDIA_LEVELS : level)*reach/MEDIA_LEVELS;
      if (level && !height) height = 1;
      int left = (int)i*w/MEDIA_BARS, right = (int)(i+1)*w/MEDIA_BARS-gap;
      for (int stop = 0; stop < 12 && height; ++stop) {
        int from = stop*reach/12, to = (stop+1)*reach/12;
        if (from >= height) break;
        if (to > height) to = height;
        rect(x+left,y+h-to,right-left,to-from,colors[stop]);
      }
    }
  }
  if (player.visual != MEDIA_SPECTRUM) {
    /* 在視窗像素之間插值，再依波形覆蓋的比例混色。 */
    const int center = y*256+h*45*256/100;
    const unsigned strength = active ? 234 : 77;
    int previous = center;
    for (int i = 0; i < w; ++i) {
      int top = center, bottom = center, mid = center;
      if (active) {
        const struct WaveColumn range = wave_column(i,w);
        top += (range.top-MEDIA_LEVELS*128)*(h/2)/MEDIA_LEVELS;
        bottom += (range.bottom-MEDIA_LEVELS*128)*(h/2)/MEDIA_LEVELS;
        mid += (range.midpoint-MEDIA_LEVELS*128)*(h/2)/MEDIA_LEVELS;
      }
      /* 保留同欄內的峰值，避免密集訊號畫成實心帶。 */
      if (bottom-top > 512) {
        linux_blend(x+i,top/256,glow,105);
        linux_blend(x+i,bottom/256,glow,105);
      }
      top = i && previous < mid ? previous : mid;
      bottom = i && previous > mid ? previous : mid;
      previous = mid;
      top -= 192;
      bottom += 192;
      const int first_row = top/256, last_row = bottom/256;
      if (active) {
        /* 有限範圍的柔光，和線條覆蓋率共用同一個畫素欄。 */
        for (int distance = 1; distance <= 3; ++distance) {
          const uint8_t alpha = (uint8_t)((4-distance)*(4-distance)*7);
          linux_blend(x+i,first_row-distance,glow,alpha);
          linux_blend(x+i,last_row+distance,glow,alpha);
        }
      }
      for (int row = first_row; row <= last_row; ++row) {
        const int first = top > row*256 ? top : row*256;
        const int last = bottom < (row+1)*256 ? bottom : (row+1)*256;
        linux_blend(x+i,row,wave,(uint8_t)(strength*(unsigned)(last-first)/256));
      }
    }
  }
}
static void draw_visual(int x,int y,int w,int h) {
  rounded(x,y,w,h,8,0x142c25);
  x += 6; y += 6; w -= 12; h -= 12;
  if (player.visual == VISUAL_COVER) {
    int side = w < h ? w : h;
    if (side > 0 && artwork.used == sizeof artwork.pixels)
      linux_blit_rgb(x+(w-side)/2,y+(h-side)/2,side,side,artwork.pixels,256,256);
    else label(x+14,y+h/2,player.name,0xffffff,1,x+w-14);
    return;
  }
  draw_visual_pixels(x,y,w,h);
  if (window_focus() == WIN_MEDIA)
    linux_retain_opaque_region(x,y,w,h,draw_visual_pixels);
}
static struct ControlRect install_button(int w,int h) {
  return (struct ControlRect){w-180,h-48,168,36};
}

static void draw_installation(int w,int h) {
  const bool busy = installation.worker > 0;
  control_card(8,8,w-16,h-64);
  label(24,24,tr(T_media_engine_title),INK,1,w-54);
  unsigned message = busy ? T_media_install_busy : installation_failed ? T_media_install_failed :
                     media_view_can_install() ? T_media_install_description : T_media_engine;
  wrap(24,54,w-24,tr(message),54,h-62,DIM);
  if (busy) {
    linux_activity(w-52,20,ACCENT);
    if (installation.percent >= 0) {
      char value[12];
      snprintf(value,sizeof value,"%d%%",installation.percent);
      label(24,115,value,INK,1,w-24);
      int width = w-48, fill = width*installation.percent/100;
      rounded(24,140,width,8,4,LINE);
      if (fill > 0) rounded(24,140,fill,8,fill < 8 ? fill/2 : 4,ACCENT);
    }
  } else if (media_view_can_install()) {
    struct ControlRect button = install_button(w,h);
    control_action(button.x,button.y,button.w,IC_INSTALL,tr(installation_failed ? T_ota_retry : T_install),true);
  }
}

static struct ControlRect host_step(int w,bool next) {
  return (struct ControlRect){w-(next ? 100 : 148),10,40,36};
}
/* 宿主影片覆蓋標頭下方區域，定位欄和操作鈕都留在標頭內。 */
static void draw_host_time(int w) {
  struct ControlRect cancel=source_button(false), submit=queue_toggle(w);
  int left=cancel.x+cancel.w+8, right=submit.x-8;
  bool invalid=*player.url && !time_jump(false);
  control_icon_action(cancel,IC_CLOSE,T_cancel_action,false);
  control_row(left,cancel.y,right-left,cancel.h,true);
  input_draw_line(left+8,cancel.y+8,right-8,player.url,jump_hint,true);
  if (invalid) rounded(left+4,cancel.y+cancel.h-3,right-left-8,2,1,DANGER_INK);
  control_icon_action(submit,IC_CHECK,invalid ? T_media_bad_time : T_media_go_time,!invalid);
}
void media_view_draw(int w,int h) {
  if (host_enabled) {
    if (!host_streaming) {
      if (player.time_field) { draw_host_time(w); return; }
      struct ControlRect file = source_button(false);
      if (host_can_seek()) {
        file=source_button(true);
        control_icon_action(file,IC_TIME,T_media_go_time,false);
      }
      control_icon_action(source_button(false),IC_FOLDER,T_media_open_file,false);
      struct ControlRect tab = queue_toggle(w);
      control_icon_action(tab,IC_PLAN,T_media_queue,queue.open);
      if (has_previous()) control_icon_action(host_step(w,false),IC_BACK,T_media_previous,false);
      if (has_next()) control_icon_action(host_step(w,true),IC_FORWARD,T_media_next,false);
      label(file.x+file.w+10,19,*player.name ? player.name : tr(T_media_open_file),DIM,1,
            has_previous() || has_next() ? w-156 : tab.x-8);
      if (queue.open) draw_queue(w,h);
    }
    return;
  }
  if (window_fullscreen_id() == WIN_MEDIA) { draw_fullscreen(w,h); return; }
  if (show_installation()) { draw_installation(w,h); return; }
  const bool audio = player.status & MEDIA_AUDIO_ONLY;
  int top = 52 + (player.stream_field ? 42 : 0) + (audio && !queue.open ? 42 : 0);
  int view_h = h-top-104;
  if (view_h < 36) return;
  struct ControlRect file = source_button(false), stream = source_button(true);
  control_icon_action(file,IC_FOLDER,T_media_open_file,false);
  control_icon_action(stream,player.time_field ? IC_CLOSE : IC_LINK,player.time_field ? T_media_go_time : T_media_open_stream,player.stream_field);
  struct ControlRect tab = queue_toggle(w);
  control_icon_action(tab,IC_PLAN,T_media_queue,queue.open);
  int end_x=tab.x;
  struct ControlRect sound=track_button(w,false),sub=track_button(w,true);
  if (sound.w) { draw_track(sound); end_x=sound.x; }
  if (sub.w) { draw_subtitle(sub); end_x=sub.x; }
  if (player.time_field) {
    bool invalid=*player.url && !time_jump(false);
    label(stream.x+stream.w+10,19,tr(invalid ? T_media_bad_time : T_media_go_time),
          invalid ? DANGER_INK : DIM,1,end_x-8);
  } else if (*player.name && stream.x+stream.w+18 < end_x)
    label(stream.x+stream.w+10,19,player.name,DIM,1,end_x-8);
  if (audio && !queue.open) draw_visual_toolbar(visual_toolbar(w));
  if (player.stream_field) {
    struct ControlRect field = url_rect(w);
    control_row(field.x,field.y,field.w,field.h,player.editing);
    /* 輸入中的串流網址不會放進視窗標題或最近播放清單。 */
    input_draw_line(field.x+8,field.y+8,field.x+field.w-8,player.url,player.time_field ? jump_hint : "https://",player.editing);
    control_icon_action(play_url_button(w),player.time_field ? IC_CHECK : IC_PLAY,player.time_field ? T_media_go_time : T_media_play,true);
  }
  if (queue.open) draw_queue(w,h);
  else if (show_visual()) draw_visual(12,top,w-24,view_h);
  else rounded(12,top,w-24,view_h,8,0x0c111b);
  if (!queue.open && player.front && !(audio && player.have_signal)) {
    int width = w-28, height = width*MEDIA_HEIGHT/MEDIA_WIDTH;
    if (height > view_h-4) { height = view_h-4; width = height*MEDIA_WIDTH/MEDIA_HEIGHT; }
    int x = (w-width)/2, y = top+(view_h-height)/2;
    if (window_focus() == WIN_MEDIA)
      linux_image_blit_scaled(x,y,width,height,player.front,MEDIA_WIDTH,MEDIA_HEIGHT);
    else linux_blit_rgb(x,y,width,height,player.front,MEDIA_WIDTH,MEDIA_HEIGHT);
  } else if (!queue.open && !audio && (!player.message || player.message == T_media_loading)) {
    linux_icon(IC_PLAY,w/2-14,top+view_h/2-14,28,0x8297ad,0);
  }
  if (player.message == T_media_loading || player.message == T_media_buffering) {
    /* 有新狀態就重繪進度，下方留出控制項。 */
    linux_activity(17,top+view_h+4,ACCENT);
    label(43,top+view_h+8,tr(player.message),DIM,1,w-12);
  } else if (player.message) label(18,top+view_h+8,tr(player.message),INK,1,w-12);
  int bar_y = h-72;
  rounded(14,bar_y,w-28,6,3,LINE);
  int progress = player.duration ? (int)((uint64_t)(w-28)*player.position/player.duration) : 0;
  if (progress > 0 && progress <= w-28) rounded(14,bar_y,progress,6,3,ACCENT);
  char position[20],duration[20],time[48];
  time_label(position,sizeof position,player.position);
  time_label(duration,sizeof duration,player.duration);
  snprintf(time,sizeof time,"%s / %s",position,player.duration ? duration : "–");
  label(14,h-60,time,can_seek_time() ? ACCENT : DIM,1,w-12);
  if (can_seek_time() && w >= 390) label(202,h-60,tr(T_media_go_time),DIM,1,w-12);
  bool paused = (player.status & (MEDIA_PAUSED|MEDIA_ENDED)) || !(player.status & MEDIA_READY);
  control_icon_action(playback_button(PLAYBACK_TOGGLE,h),paused ? IC_PLAY : IC_PAUSE,
                      paused ? T_media_play : T_plan_pause,false);
  if (has_previous()) control_icon_action(playback_button(PLAYBACK_PREVIOUS,h),IC_BACK,T_media_previous,false);
  if (has_next()) control_icon_action(playback_button(PLAYBACK_NEXT,h),IC_FORWARD,T_media_next,false);
  if (can_fullscreen()) control_icon_action(playback_button(PLAYBACK_FULLSCREEN,h),IC_FULLSCREEN,T_hint_fullscreen,false);
  draw_speed(speed_button(w,h,false),false);
  int volume = w-96;
  linux_icon(IC_VOLUME,volume-23,h-29,16,player.volume ? DIM : ACCENT,0);
  if (!player.volume) linux_icon(IC_CLOSE,volume-13,h-31,10,ACCENT,0);
  control_hint((struct ControlRect){volume-30,h-36,30,32},player.volume ? T_volume_mute : T_volume_unmute);
  rounded(volume,h-22,76,5,2,LINE);
  if (player.volume) rounded(volume,h-22,76*(int)player.volume/100,5,2,ACCENT);
}
void media_view_tap(int x,int y,int w,int h) {
  if (host_enabled) {
    if (host_streaming) return;
    if (player.time_field) {
      if (hit(x,y,source_button(false))) { end_input(); desktop_invalidate(); }
      else if (hit(x,y,queue_toggle(w))) media_view_submit();
      return;
    }
    if (host_can_seek() && hit(x,y,source_button(true))) { open_time_field(); return; }
    if (hit(x,y,source_button(false))) { pick_files(false); return; }
    if (hit(x,y,host_step(w,false))) { previous_item(); return; }
    if (hit(x,y,host_step(w,true))) { next_item(); return; }
    if (!hit(x,y,queue_toggle(w)) && !(queue.open && y>=52 && y<h-4)) return;
  }
  if (window_fullscreen_id() == WIN_MEDIA) { fullscreen_tap(x,y,w,h); return; }
  if (show_installation()) {
    if (hit(x,y,install_button(w,h))) start_installation();
    return;
  }
  if (can_fullscreen() && hit(x,y,playback_button(PLAYBACK_FULLSCREEN,h))) {
    media_view_toggle_fullscreen();
    return;
  }
  if (hit(x,y,queue_toggle(w))) { toggle_queue(); return; }
  if (hit(x,y,track_button(w,true))) { next_subtitle(); return; }
  if (hit(x,y,track_button(w,false))) { next_track(); return; }
  if (queue.open && y >= 52 && y < h-(host_enabled ? 4 : 104)) {
    if (queue.count < FILE_PICKER_CHOICE_LIMIT && hit(x,y,queue_add())) pick_files(true);
    else if (queue_modes_supported() && queue_repeat_button(w).w>=40 && hit(x,y,queue_shuffle_button(w)))
      set_shuffle(!queue.shuffle);
    else if (queue_modes_supported() && queue_repeat_button(w).w>=40 && hit(x,y,queue_repeat_button(w)))
      set_repeat((queue.repeat+1)%REPEAT_COUNT);
    else if (can_keep_current() && hit(x,y,queue_keep_button(w))) keep_current();
    else if (hit(x,y,queue_move_button(false))) queue_shift(false);
    else if (hit(x,y,queue_move_button(true))) queue_shift(true);
    else if (!scroll_bar_press(queue_bar(w,h),&queue.scroll,x,y,hal.millis(),&queue.first)) {
      struct ListView list = queue_rows(w,h);
      int row = list_view_hit(list,x,y);
      if (row >= 0 && queue.first+(size_t)row < queue.count) {
        size_t entry = queue.first+(size_t)row;
        if (x >= list.area.x+list.area.w-34) remove_item(entry);
        else start_item(entry);
      }
    }
    desktop_invalidate();
    return;
  }
  if (!queue.open && (player.status & MEDIA_AUDIO_ONLY) &&
      tap_visual_toolbar(x,y,visual_toolbar(w))) return;
  if (hit(x,y,source_button(false))) {
    pick_files(false);
  } else if (hit(x,y,source_button(true))) {
    if (player.stream_field) end_input();
    else { queue.open = false; player.stream_field = true; }
  } else if (media_view_focus_input(x,y,w)) {
    return;
  } else if (player.stream_field && hit(x,y,play_url_button(w))) {
    media_view_submit();
  } else if (y >= h-60 && y < h-40 && x >= 14 && x < w-12 && can_seek_time()) {
    open_time_field();
  } else if (y >= h-80 && y < h-61 && x >= 14 && x < w-14 && (player.status & MEDIA_SEEKABLE)) {
    command(MEDIA_SEEK,(unsigned)((uint64_t)(x-14)*player.duration/(w-28)));
  } else if (hit(x,y,playback_button(PLAYBACK_TOGGLE,h))) {
    command(MEDIA_TOGGLE,0);
  } else if (has_previous() && hit(x,y,playback_button(PLAYBACK_PREVIOUS,h))) {
    previous_item();
  } else if (has_next() && hit(x,y,playback_button(PLAYBACK_NEXT,h))) {
    next_item();
  } else if (hit(x,y,speed_button(w,h,false))) {
    command(MEDIA_SPEED,MEDIA_SPEED_CYCLE);
  } else if (y >= h-36 && x >= w-96 && x < w-20) {
    set_player_volume((unsigned)(x-(w-96))*100/75);
  } else if (y >= h-36 && x >= w-126 && x < w-96) {
    toggle_player_mute();
  }
  desktop_invalidate();
}
bool media_view_key(unsigned key,bool down,bool control) {
  if (!control && !player.time_field && !player.editing &&
      (key==KEY_M || (!queue.open && (key==KEY_UP || key==KEY_DOWN))) &&
      (host_enabled ? host_volume_ready() : !show_installation())) {
    if (down) {
      if (key==KEY_M) toggle_player_mute();
      else if (key==KEY_UP) set_player_volume(player.volume>95 ? 100 : player.volume+5);
      else set_player_volume(player.volume<5 ? 0 : player.volume-5);
      if (window_fullscreen_id()==WIN_MEDIA) media_view_fullscreen_reveal();
    }
    return true;
  }
  if (host_enabled && !player.time_field && (host_streaming || !(control || queue.open))) {
    if (down && key == KEY_ESCAPE) window_close(WIN_MEDIA);
    else if (down && key == KEY_ENTER && !host_streaming) pick_files(false);
    else if (down && !host_streaming && host_seek) {
      if (key>=KEY_1 && key<=KEY_0) seek_percent(key==KEY_0 ? 0 : (key-KEY_1+1)*10);
      else if (key==KEY_LEFT || key==KEY_RIGHT || key==KEY_J || key==KEY_L)
        skip_ms(key==KEY_J || key==KEY_L ? 10000 : 5000,key==KEY_LEFT || key==KEY_J);
    }
    return true;
  }
  if (host_enabled && queue.open && key==KEY_ESCAPE) {
    if (down) toggle_queue();
    return true;
  }
  bool fullscreen = window_fullscreen_id() == WIN_MEDIA;
  if (fullscreen && key == KEY_ESCAPE) {
    if (down) media_view_toggle_fullscreen();
    return true;
  }
  if (!fullscreen && show_installation()) {
    if (down && (key == KEY_ENTER || key == KEY_KP_ENTER)) start_installation();
    else if (down && key == KEY_ESCAPE) window_close(WIN_MEDIA);
    return true;
  }
  if (player.editing) {
    if (key == KEY_ENTER || key == KEY_KP_ENTER) { if (down) media_view_submit(); return true; }
    if (key == KEY_ESCAPE) { if (down) { end_input(); desktop_invalidate(); } return true; }
    return false;
  }
  if (control && key == KEY_G && can_seek_time() && !player.stream_field) {
    if (down && (!fullscreen || media_view_toggle_fullscreen())) open_time_field();
    return true;
  }
  if (control && key == KEY_O) {
    if (down) pick_files(false);
    return true;
  }
  if (control && key==KEY_S && queue_modes_supported()) {
    if (down) set_shuffle(!queue.shuffle);
    return true;
  }
  if (control && key==KEY_R && queue_modes_supported()) {
    if (down) set_repeat((queue.repeat+1)%REPEAT_COUNT);
    return true;
  }
  if (control && key == KEY_L) {
    if (down) {
      if (fullscreen) window_fullscreen_set(WIN_MEDIA,false);
      toggle_queue();
    }
    return true;
  }
  if (!fullscreen && queue.open && control && (key==KEY_UP || key==KEY_DOWN)) {
    if (down) queue_shift(key==KEY_DOWN);
    return true;
  }
  if (control && (key == KEY_LEFT || key == KEY_RIGHT)) {
    if (down) {
      if (key == KEY_LEFT) previous_item();
      else next_item();
    }
    return true;
  }
  if (!fullscreen && queue.open && !control && (key == KEY_UP || key == KEY_DOWN || key == KEY_DELETE ||
                                 key == KEY_ENTER || key == KEY_KP_ENTER)) {
    if (!down || !queue.count) return true;
    if (key == KEY_DELETE) remove_item(queue.cursor);
    else if (key == KEY_ENTER || key == KEY_KP_ENTER) start_item(queue.cursor);
    else {
      queue.cursor = queue.cursor < queue.count ? scroll_step(queue.cursor,queue.count-1,key == KEY_UP ? -1 : 1) : 0;
      keep_queue_cursor_visible();
      scroll_bar_show(&queue.scroll,hal.millis());
      desktop_invalidate();
    }
    return true;
  }
  if (host_enabled) return true;
  if (!control && media_playback_speed() && (key==KEY_LEFTBRACE || key==KEY_RIGHTBRACE || key==KEY_EQUAL)) {
    if (down) {
      command(MEDIA_SPEED,key==KEY_EQUAL ? 100 : key==KEY_LEFTBRACE ? MEDIA_SPEED_DOWN : MEDIA_SPEED_UP);
      if (fullscreen) media_view_fullscreen_reveal();
    }
    return true;
  }
  if (!control && key==KEY_S && player.subtitles.count) {
    if (down) { next_subtitle(); if (fullscreen) media_view_fullscreen_reveal(); }
    return true;
  }
  if (!control && key==KEY_A && player.tracks.count>1) {
    if (down) { next_track(); if (fullscreen) media_view_fullscreen_reveal(); }
    return true;
  }
  if (!control && key>=KEY_1 && key<=KEY_0 && (player.status & MEDIA_SEEKABLE) && player.duration) {
    unsigned tenth=key==KEY_0 ? 0 : key-KEY_1+1;
    if (down && !seek_percent(tenth*10) && fullscreen) media_view_fullscreen_reveal();
    return true;
  }
  if (!control && (key == KEY_SPACE || key == KEY_K)) {
    if (down) {
      command(MEDIA_TOGGLE,0);
      if (fullscreen) media_view_fullscreen_reveal();
    }
    return true;
  }
  if (!control && (key == KEY_LEFT || key == KEY_RIGHT || key == KEY_J || key == KEY_L)) {
    unsigned step = key == KEY_J || key == KEY_L ? 10000 : 5000;
    if (down && !skip_ms(step,key == KEY_LEFT || key == KEY_J) && fullscreen)
      media_view_fullscreen_reveal();
    return true;
  }
  return text_key(key,false) != 0 || key == KEY_BACKSPACE || key == KEY_KP_ENTER;
}

struct MediaWidget media_widget_state(void) {
  if (host_playing && !host_streaming && timeline.state==7)
    return (struct MediaWidget){player.name,timeline.position,timeline.duration,true,has_next(),queue.current<queue.count};
  if (host_playing && !host_streaming && timeline.kind)
    return (struct MediaWidget){player.name,timeline.position,timeline.duration,
      timeline.state==3 || (player.status & MEDIA_ENDED),has_next(),false};
  return (struct MediaWidget){player.name,player.position,player.duration,
    !(player.status & MEDIA_READY) || (player.status & (MEDIA_PAUSED | MEDIA_ENDED)),has_next(),false};
}
void media_widget_action(bool advance) {
  if (advance && has_next()) next_item();
  else if (!advance && host_playing && !host_streaming && timeline.state==7) {
    if (!start_item(queue.current)) media_view_open();
  }
  else if (!advance && host_playing && timeline.kind && !(player.status & MEDIA_ENDED))
    transport(MEDIA_SET_PAUSED,timeline.state!=3);
  else if (!advance && (player.status & MEDIA_READY)) command(MEDIA_TOGGLE,0);
  else if (!advance) media_view_open();
}

const char *media_share_source(void) {
  return queue.current<queue.count ? queue.paths[queue.current] : NULL;
}

bool media_share_receive(const char *const *paths,size_t count,bool drop) {
  if (!count || count>FILE_PICKER_CHOICE_LIMIT-queue.count || !media_view_can_open()) return false;
  char *items[FILE_PICKER_CHOICE_LIMIT]={0};
  for (size_t i=0;i<count;i++) {
    if (strlen(paths[i])>=MEDIA_TEXT_LIMIT || (drop && !(items[i]=strdup(paths[i])))) goto failed;
  }
  if (!drop || commit_items(items,count,true)) return true;
failed:
  for (size_t i=0;i<count;i++) free(items[i]);
  return false;
}
