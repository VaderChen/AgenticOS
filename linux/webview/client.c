#define _GNU_SOURCE
#include "client.h"
#include "../../kernel/system.h"
#include "../graphics/pixels.h"
#include "../graphics/damage.h"
#include "../graphics/idle-canvas.h"
#include "../ui/surface.h"
#include "protocol.h"
#include "dma-frame.h"
#include "../theme.h"
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>
#include "../shell/windows.h"
enum { RETIRE_LIMIT = 8, RETIRE_GRACE_MS = 750 };
enum { OUTPUT_LIMIT = 80 * 1024, PAGE_LIMIT = WEB_MAX_DOCUMENT + WEB_MAX_SCRIPT + 1024, WEB_RETAIN_BYTES = 64 * 1024, WEB_SCRATCH_IDLE_MS = 2000 };
static bool reduced_motion;
static unsigned web_theme = THEME_CLASSIC;
static bool prewarm_enabled, defer_prewarm;
void webview_desktop_ready(void) {
  prewarm_enabled = access("/etc/agenticos/webview-prewarm", F_OK) == 0;
}
static struct WebClient {
  int channel;
  pid_t child;
  /* 每次啟動前預留回收位置，快速切換時也不必在桌面執行緒等待子程序。 */
  struct RetiringWorker { pid_t pid; uint64_t deadline; } retiring[RETIRE_LIMIT];
  unsigned retiring_count;
  uint8_t *output;
  size_t output_start, output_end, output_capacity;
  bool queued_hover;
  uint32_t *front, *back;
  struct WebPixelSpan frame_damage;
  struct WebPixelSpan damage_spans[GFX_LAYER_PATCH_LIMIT];
  unsigned damage_span_count;
  uint16_t damage_rows[GFX_LAYER_PATCH_LIMIT];
  bool strided_damage;
  size_t back_bytes; /* 實際配置容量，壓縮畫格與差分的有效長度以 header.bytes 為準。 */
  uint64_t back_deadline, trim_deadline, canvas_deadline;
  struct IdleCanvas idle;
  uint32_t *last_runs;
  unsigned last_run_words, last_run_capacity;
  struct WebPacket header;
  struct DmaFrame dma_frame;
  int dma_fd;
  bool native_size, allow_dma, dma_requested, dma_refused, dma_active;
  bool (*dma_import)(const struct DmaFrame *,int);
  size_t offset;
  char game_input[WEB_GAME_LIMIT+1], game_request[WEB_GAME_LIMIT+1];
  bool game_request_ready;
  char *editor_input, *editor_request;
  unsigned editor_request_id;
  bool allow_slide_reverse, allow_slide_bookmark, allow_editor, allow_editor_open, allow_slides, allow_jump, allow_range, allow_slide_pointer, allow_slide_ink, allow_slide_color, allow_slide_highlight, allow_slide_history, allow_slide_redo, allow_slide_shuffle;
  uint8_t partial_run[2 * sizeof(uint32_t)];
  uint32_t decoded_pixels;
  unsigned frame_width, frame_height, desired_width, desired_height;
  bool failed;
  bool ready, attached, allow_delta, allow_raw_delta, allow_raw_spans, allow_raw_rows, allow_row_groups, raw_base;
  bool allow_secondary_tap, allow_drop_text, allow_control_key, allow_hover, allow_reduced_motion;
  bool allow_theme, allow_visibility;
  int hover_x, hover_y;
  bool frames_visible, frame_ack_pending;
  uint64_t next_warm;
  char *document, *javascript,
      language[16];
  uint64_t opened;

} clients[CONTENT_LIMIT+1] = {
  [0 ... CONTENT_LIMIT] = {.channel=-1,.child=-1,.dma_fd=-1,.hover_x=-1,.hover_y=-1,.frames_visible=true}
};
static struct WebClient *wc=clients;
static struct WebviewStats totals;

#include "../monitor/gpu-clients.h"
void webview_gpu_roots(struct GpuRoots *roots) {
  for (unsigned i=0;i<CONTENT_LIMIT;i++)
    if (clients[i].attached) roots->web[i]=clients[i].child;
  if (clients[CONTENT_LIMIT].attached) roots->chat=clients[CONTENT_LIMIT].child;
}
struct WebviewStats webview_stats(void) {
  struct WebviewStats stats=totals;
  for (unsigned i=0; i<=CONTENT_LIMIT; ++i) {
    const struct WebClient *c=&clients[i];
    if (c->attached && c->channel>=0) {
      ++stats.attached;
      stats.visible+=c->frames_visible;
      stats.dma_active+=c->dma_active;
    }
    if (c->front) {
      uint64_t bytes=(uint64_t)c->frame_width*c->frame_height*sizeof *c->front;
      stats.buffers+=bytes-c->idle.released;
      /* 色段和 DMA-BUF 都有自己的生命週期，此處只計入隱藏的原始畫布。 */
      if (!c->frames_visible && !c->last_runs && !c->dma_active) {
        stats.hidden_canvas+=bytes;
        stats.reclaimed+=c->idle.released;
      }
    }
    if (c->back) stats.buffers+=c->back_bytes;
    if (c->last_runs) stats.buffers+=(uint64_t)c->last_run_capacity*sizeof *c->last_runs;
  }
  return stats;
}
void webview_bind(unsigned slot) { wc=&clients[slot]; }

static void release_back(void) {
  free(wc->back);
  wc->back = NULL;
  wc->back_bytes = 0;
}

unsigned webview_idle_wait(uint64_t now, unsigned wait_ms) {
  for (unsigned i = 0; i < wc->retiring_count; ++i) {
    uint64_t deadline = wc->retiring[i].deadline;
    uint64_t delay = deadline == UINT64_MAX ? 80 : deadline > now ? deadline - now : 0;
    if (delay < wait_ms) wait_ms = (unsigned)delay;
  }
  /* 完整表頭之後，暫存正在接收或解碼該畫格。 */
  if (wc->offset >= sizeof wc->header)
    return wait_ms;
  /* 沒有色段表的軟體畫格仍是下次差分的基底，不能直接丟棄。 */
  if (!wc->frames_visible && wc->front && !wc->last_runs && !wc->dma_active)
    wait_ms = idle_canvas_wait(&wc->idle, wc->front, wc->frame_width, wc->frame_height,
                               now, wait_ms, linux_image_detach);
  /* 大型畫布在背景只需保留已驗證的完整色段。短暫遮擋不拆掉畫布。 */
  if (!wc->frames_visible && wc->front && wc->last_runs &&
      (size_t)wc->frame_width * wc->frame_height * sizeof *wc->front > WEB_RETAIN_BYTES) {
    if (!wc->canvas_deadline) wc->canvas_deadline = now + WEB_SCRATCH_IDLE_MS;
    if (now >= wc->canvas_deadline) {
      linux_image_detach(wc->front);
      free(wc->front);
      wc->front = NULL;
      wc->canvas_deadline = 0;
    } else if (wc->canvas_deadline - now < wait_ms) {
      wait_ms = (unsigned)(wc->canvas_deadline - now);
    }
  } else {
    wc->canvas_deadline = 0;
  }
  /* 色段表是下次差分的基準。只退還空餘容量，保留有效資料。
   * 前景至少閒置半張表且能省下一頁時，才安排延後收縮。 */
  unsigned spare = wc->last_run_capacity - wc->last_run_words;
  if (spare && (!wc->frames_visible ||
                (spare >= wc->last_run_words && spare * sizeof *wc->last_runs >= 4096))) {
    if (!wc->trim_deadline)
      wc->trim_deadline = now + WEB_SCRATCH_IDLE_MS;
    if (!wc->frames_visible || now >= wc->trim_deadline) {
      uint32_t *next = realloc(wc->last_runs, wc->last_run_words * sizeof *next);
      if (next) {
        wc->last_runs = next;
        wc->last_run_capacity = wc->last_run_words;
      }
      wc->trim_deadline = 0;
    } else if (wc->trim_deadline - now < wait_ms) {
      wait_ms = (unsigned)(wc->trim_deadline - now);
    }
  } else {
    wc->trim_deadline = 0;
  }
  if (!wc->back || (wc->frames_visible && wc->back_bytes <= WEB_RETAIN_BYTES))
    return wait_ms;
  /* 背景視窗暫停送圖，保留顯示畫布和差分基準即可。 */
  if (!wc->frames_visible || now >= wc->back_deadline) {
    release_back();
    return wait_ms;
  }
  uint64_t remaining = wc->back_deadline - now;
  return remaining < wait_ms ? (unsigned)remaining : wait_ms;
}
static void reap_retiring(void) {
  if (!wc->retiring_count) return;
  uint64_t now = hal.millis();
  for (unsigned i = 0; i < wc->retiring_count;) {
    struct RetiringWorker *worker = &wc->retiring[i];
    pid_t result = waitpid(worker->pid, NULL, WNOHANG);
    if (result > 0 || (result < 0 && errno == ECHILD)) {
      *worker = wc->retiring[--wc->retiring_count];
      continue;
    }
    if (!result && now >= worker->deadline) {
      kill(-worker->pid, SIGKILL);
      kill(worker->pid, SIGKILL);
      worker->deadline = UINT64_MAX;
    }
    ++i;
  }
}
static void release_page(void) {
  free(wc->document); wc->document = NULL;
  free(wc->javascript); wc->javascript = NULL;
}
static void disconnect(void) {
  release_page();
  wc->frame_damage = (struct WebPixelSpan){0};
  wc->damage_span_count = 0;
  wc->strided_damage = false;
  if (wc->dma_fd >= 0) close(wc->dma_fd);
  wc->dma_fd = -1;
  wc->native_size = false;
  wc->allow_dma = wc->dma_requested = wc->dma_refused = wc->dma_active = false;
  if (wc->channel >= 0) {
    close(wc->channel);
    wc->channel = -1;
  }
  if (wc->child > 0) {
    // 通道關閉會通知引擎結束，讓啟動器先回收原生 WebView 的暫存目錄。
    wc->retiring[wc->retiring_count++] = (struct RetiringWorker){wc->child, hal.millis() + RETIRE_GRACE_MS};
    wc->child = -1;
    reap_retiring();
  }
  release_back();
  free(wc->last_runs);
  wc->last_runs = NULL;
  wc->last_run_words = wc->last_run_capacity = 0;
  wc->trim_deadline = wc->canvas_deadline = 0;
  free(wc->output);
  wc->output = NULL;
  wc->output_start = wc->output_end = wc->output_capacity = 0;
  wc->queued_hover = false;
  free(wc->editor_input);
  free(wc->editor_request);
  wc->editor_input = wc->editor_request = NULL;
  wc->offset = 0;
  wc->game_request_ready = false;
  wc->ready = false;
  wc->allow_delta = false;
  wc->allow_secondary_tap = wc->allow_drop_text = wc->allow_control_key = wc->allow_hover = wc->allow_reduced_motion = false;
  wc->allow_theme = wc->allow_visibility = false;
  wc->hover_x = wc->hover_y = -1;
  wc->allow_slide_reverse = wc->allow_slide_bookmark = wc->allow_editor = wc->allow_editor_open = wc->allow_slides = wc->allow_jump = wc->allow_range = wc->allow_slide_pointer = wc->allow_slide_ink = wc->allow_slide_color = wc->allow_slide_highlight = wc->allow_slide_history = wc->allow_slide_redo = wc->allow_slide_shuffle = false;
  wc->allow_raw_delta = wc->allow_raw_spans = wc->allow_raw_rows = wc->allow_row_groups = wc->raw_base = false;
  wc->frame_ack_pending = false;
}
void webview_close(void) {
  disconnect();
  idle_canvas_clear(&wc->idle);
  free(wc->front);
  wc->front = NULL;
  wc->frame_width = wc->frame_height = 0;
  wc->failed = wc->attached = false;
  wc->next_warm = hal.millis() + 2000;
  wc->opened = 0;
}
void webview_defer_prewarm(bool defer) {
  defer_prewarm=defer;
  if(defer && !wc->attached && wc->channel>=0) webview_close();
}
bool webview_failed(void) { return wc->failed; }
bool webview_ready(void) { return wc->ready; }

int webview_descriptor(void) { return wc->channel; }
short webview_events(void) {
  bool pending = wc->output_start < wc->output_end || (wc->frames_visible && wc->frame_ack_pending);
  return POLLIN | (pending ? POLLOUT : 0);
}
static void failure(void) {
  disconnect();
  wc->failed = true;
  wc->next_warm = hal.millis() + 60000;
  desktop_invalidate();
}
/* 還原完成後才公開新位址。失敗時由呼叫端終止通道。 */
static bool restore_canvas(void) {
  idle_canvas_restore(&wc->idle);
  if (wc->front || !wc->last_runs) return true;
  unsigned pixels = wc->frame_width * wc->frame_height;
  uint32_t *canvas = malloc((size_t)pixels * sizeof *canvas);
  if (!canvas) return false;
  if (!web_unpack_runs(canvas,pixels,wc->last_runs,wc->last_run_words)) {
    free(canvas);
    return false;
  }
  wc->front = canvas;
  wc->canvas_deadline = 0;
  return true;
}
/* 客體忙碌時保留尚未送出的資料，繼續處理桌面事件。 */
static bool flush_output(void) {
  if (wc->output_start == wc->output_end)
    return true;
  ssize_t sent;
  do {
    sent = send(wc->channel, wc->output + wc->output_start, wc->output_end - wc->output_start,
                MSG_DONTWAIT | MSG_NOSIGNAL);
  } while (sent < 0 && errno == EINTR);
  if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
    return true;
  if (sent <= 0) {
    failure();
    return false;
  }
  wc->output_start += (size_t)sent;
  if (wc->output_start == wc->output_end) {
    wc->output_start = wc->output_end = 0;
    if (wc->output_capacity > OUTPUT_LIMIT) {
      free(wc->output);
      wc->output = NULL;
      wc->output_capacity = 0;
    }
  }
  return true;
}
static bool command(unsigned kind, unsigned x, unsigned y, const char *data) {
  if (wc->channel < 0 || !wc->ready)
    return false;
  size_t bytes = data ? strlen(data) : 0;
  if (bytes > web_command_limit(kind))
    return false;
  struct WebPacket packet = {kind, x, y, (unsigned)bytes};
  size_t total = sizeof packet + bytes, sent = 0;
  if (wc->output_start == wc->output_end) {
    struct iovec parts[] = {{&packet, sizeof packet}, {(void *)data, bytes}};
    struct msghdr msg = {.msg_iov = parts, .msg_iovlen = bytes ? 2 : 1};
    ssize_t n;
    do {
      n = sendmsg(wc->channel, &msg, MSG_DONTWAIT | MSG_NOSIGNAL);
    } while (n < 0 && errno == EINTR);
    if (n == (ssize_t)total)
      return true;
    if (n > 0)
      sent = (size_t)n;
    else if (!n || (errno != EAGAIN && errno != EWOULDBLOCK)) {
      failure();
      return false;
    }
  }
  size_t remaining = total - sent, queued = wc->output_end - wc->output_start;
  /* 只改寫佇列末尾尚未送出任何位元組的移動封包。離開、點擊及其他
   * 指令皆保留順序，已送出部分表頭時不可改動剩下的座標。 */
  bool move = kind == WEB_POINTER_HOVER && !bytes && x != UINT32_MAX && y != UINT32_MAX;
  if (move && wc->queued_hover && queued >= sizeof packet) {
    memcpy(wc->output + wc->output_end - sizeof packet, &packet, sizeof packet);
    return true;
  }
  wc->queued_hover = move && !sent;
  size_t needed = remaining + queued;
  size_t limit = wc->output_capacity > OUTPUT_LIMIT ? wc->output_capacity : OUTPUT_LIMIT;
  if ((kind == WEB_SCRIPT || kind == WEB_LOAD) && needed > limit && needed <= PAGE_LIMIT)
    limit = needed + 1024;
  if (kind == WEB_EDITOR_REPLY && needed > limit &&
      needed <= WEB_EDITOR_REPLY_LIMIT + OUTPUT_LIMIT) {
    limit = needed + OUTPUT_LIMIT;
    if (limit > WEB_EDITOR_REPLY_LIMIT + OUTPUT_LIMIT)
      limit = WEB_EDITOR_REPLY_LIMIT + OUTPUT_LIMIT;
  }
  if (needed > limit) {
    /* 不能丟棄半個封包，也不能只遺失按下或放開其中一筆。 */
    failure();
    return false;
  }
  if (remaining > wc->output_capacity - wc->output_end && wc->output_start) {
    memmove(wc->output, wc->output + wc->output_start, queued);
    wc->output_start = 0;
    wc->output_end = queued;
  }
  if (remaining > wc->output_capacity - wc->output_end) {
    uint8_t *next = realloc(wc->output,limit);
    if (!next) {
      failure();
      return false;
    }
    wc->output = next;
    wc->output_capacity = limit;
  }
  if (sent < sizeof packet) {
    size_t header_bytes = sizeof packet - sent;
    memcpy(wc->output + wc->output_end, (const uint8_t *)&packet + sent, header_bytes);
    wc->output_end += header_bytes;
    sent = sizeof packet;
  }
  size_t skip = sent - sizeof packet;
  if (bytes > skip) {
    memcpy(wc->output + wc->output_end, data + skip, bytes - skip);
    wc->output_end += bytes - skip;
  }
  return true;
}
void webview_set_visible(bool visible) {
  bool changed = wc->frames_visible != visible;
  wc->frames_visible = visible;
  if (visible) {
    wc->canvas_deadline = 0;
    if (!restore_canvas()) { failure(); return; }
  }
  if (changed && wc->allow_visibility) {
    /* 恢復通知排在延後的 ACK 之前，避免主機在背景反覆取得靜止頁快照。 */
    if (visible && !wc->front) wc->opened = hal.millis();
    command(WEB_VISIBILITY, visible, 0, NULL);
  }
}
static char render_node_env[64];
static gid_t nvidia_render_group;
static void update_dma_mode(void) {
  bool enable = wc->dma_import && !wc->dma_refused;
  if (wc->allow_dma && enable != wc->dma_requested && command(WEB_DMA_MODE,enable,0,NULL))
    wc->dma_requested = enable;
}
void webview_set_dma_import(bool (*import)(const struct DmaFrame *,int)) {
  if (wc->dma_import == import) return;
  wc->dma_import = import;
  if (!import) wc->dma_active = false;
  wc->dma_refused = false;
  update_dma_mode();
}
bool webview_dma_extent(unsigned *w,unsigned *h) {
  if (!wc->dma_active) return false;
  *w = wc->frame_width;
  *h = wc->frame_height;
  return true;
}
void webview_fallback_dma(void) {
  wc->dma_refused = true;
  update_dma_mode();
}
void webview_set_render_node(const char *node) {
  render_node_env[0] = 0;
  nvidia_render_group = 0;
  if (!node || strncmp(node,"/dev/dri/renderD",16) || !node[16] ||
      node[16+strspn(node+16,"0123456789")] || strlen(node) >= 32) return;
  snprintf(render_node_env,sizeof render_node_env,"AGENTICOS_WEBVIEW_RENDER_NODE=%s",node);
  if (access("/opt/agenticos/nvidia-webview/version",R_OK)) return;
  char sys[80], driver[128];
  snprintf(sys,sizeof sys,"/sys/class/drm/%s/device/driver",node+9);
  ssize_t length = readlink(sys,driver,sizeof driver-1);
  if (length < 0 || length == sizeof driver-1) return;
  driver[length] = '\0';
  const char *base = strrchr(driver,'/');
  struct stat ctrl;
  if (base && !strcmp(base+1,"nvidia") && !lstat("/dev/nvidiactl",&ctrl) &&
      S_ISCHR(ctrl.st_mode) && !ctrl.st_uid && (ctrl.st_mode & 0060) == 0060)
    nvidia_render_group = ctrl.st_gid;
}

static void run(int socket) {
  if (prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() == 1 || setsid() < 0 ||
      dup2(socket, 0) < 0 || dup2(socket, 1) < 0)
    _exit(126);
  if (socket > 2)
    close(socket);
  if (!geteuid()) {
    struct group *render = getgrnam("render");
    /* 根據實體節點的群組授權，讓外層使用者命名空間能保留裝置存取。 */
    gid_t group = nvidia_render_group ? nvidia_render_group : render ? render->gr_gid : 65534;
    if (setgroups(1, &group) || setgid(group) || setuid(65534))
      _exit(126);
  }
  if (prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() == 1 ||
      prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0))
    _exit(126);
  char *const args[] = {"agenticos-webview-launch", NULL};
  char *const env[] = {"PATH=/usr/local/bin:/usr/bin:/bin", "LC_ALL=C.UTF-8",
                       *render_node_env ? render_node_env : NULL, NULL};
  execve("/usr/local/libexec/agenticos-webview-launch", args, env);
  perror("啟動 WebView");
  _exit(127);
}
static bool launch(void) {
  reap_retiring();
  if (wc->retiring_count == RETIRE_LIMIT) {
    wc->failed = true;
    return false;
  }
  int s[2];
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, s)) {
    wc->failed = true;
    return false;
  }
  wc->child = fork();
  if (!wc->child) {
    close(s[0]);
    run(s[1]);
  }
  close(s[1]);
  wc->channel = s[0];
  if (wc->child < 0) {
    failure();
    return false;
  }
  wc->opened = hal.millis();
  wc->failed = false;
  return true;
}
// 握手前保留視窗尺寸，舊引擎在首次載入前才套用較小的畫格上限。
void webview_extent(unsigned w,unsigned h,unsigned *fw,unsigned *fh) {
  unsigned budget = !wc->ready || wc->native_size ? WEB_MAX_PIXELS : WEB_LEGACY_PIXELS;
  if (web_size(w,h) && w*h <= budget) {
    *fw=w;
    *fh=h;
    return;
  }
  if (!w || !h) { *fw=*fh=0; return; }
  double scale = fmin((double)WEB_MAX_EDGE / w, (double)WEB_MAX_EDGE / h);
  scale = fmin(scale, sqrt((double)budget / ((double)w * h)));
  *fw = (unsigned)fmax(1., w * scale);
  *fh = (unsigned)fmax(1., h * scale);
}
static bool load_page(const char *html,const char *script) {
  webview_extent(wc->desired_width,wc->desired_height,&wc->desired_width,&wc->desired_height);
  return command(WEB_LANG, 0, 0, wc->language) &&
         command(WEB_SCRIPT, 0, 0, script) &&
         command(WEB_LOAD, wc->desired_width, wc->desired_height, html);
}
void webview_set_reduced_motion(bool reduced) {
  if (reduced_motion == reduced) return;
  reduced_motion = reduced;
  struct WebClient *saved=wc;
  for (wc=clients; wc<=clients+CONTENT_LIMIT; ++wc)
    if (wc->allow_reduced_motion) command(WEB_REDUCED_MOTION,reduced,0,NULL);
  wc=saved;
}
void webview_set_theme(unsigned preset) {
  if (preset >= THEME_PRESET_COUNT || preset == web_theme) return;
  web_theme = preset;
  struct WebClient *saved=wc;
  for (wc=clients; wc<=clients+CONTENT_LIMIT; ++wc)
    if (wc->allow_theme) command(WEB_THEME,preset,0,NULL);
  wc=saved;
}
bool webview_open(const char *html, const char *script, const char *locale,
                  unsigned w, unsigned h) {
  if (!web_size(w, h) || strlen(html) > WEB_MAX_DOCUMENT || strlen(script) > WEB_MAX_SCRIPT)
    return false;
  if (wc->attached)
    webview_close();
  wc->attached = true;
  if (wc->channel < 0 && !launch())
    return false;
  wc->desired_width = w;
  wc->desired_height = h;
  snprintf(wc->language, sizeof wc->language, "%s", locale);
  /* 已預熱的通道可直接送出，command 自行複製未寫入的部分。 */
  if (wc->ready) {
    wc->opened = hal.millis();
    return load_page(html,script);
  }
  wc->document = strdup(html);
  wc->javascript = strdup(script);
  if (!wc->document || !wc->javascript) { webview_close(); return false; }
  return true;
}
void webview_resize(unsigned w, unsigned h) {
  if (web_size(w, h) && (w != wc->desired_width || h != wc->desired_height)) {
    wc->desired_width = w;
    wc->desired_height = h;
    command(WEB_RESIZE, w, h, NULL);
  }
}
/* 調整視窗時，等前一次要求的尺寸完成畫格再送下一次。 */
void webview_resize_after_frame(unsigned w, unsigned h) {
  if (wc->frame_width == wc->desired_width && wc->frame_height == wc->desired_height)
    webview_resize(w, h);
}
bool webview_drop_text(unsigned x,unsigned y,const char *text,bool drop) {
  if (!wc->allow_drop_text || !wc->attached || wc->failed || !*text ||
      strlen(text)>WEB_DROP_TEXT_LIMIT || x>=wc->frame_width || y>=wc->frame_height) return false;
  return !drop || command(WEB_DROP_TEXT,x,y,text);
}
bool webview_secondary_tap(unsigned x, unsigned y) {
  return wc->allow_secondary_tap && wc->attached && !wc->failed && command(WEB_SECONDARY_TAP, x, y, NULL);
}
void webview_tap(unsigned x, unsigned y) { command(WEB_TAP, x, y, NULL); }
void webview_hover(int x,int y) {
  /* DMA-BUF 匯入後不保留 CPU 畫布，仍可直接將座標送給 WebView。 */
  if (!wc->allow_hover || !wc->attached || (!wc->front && !wc->dma_active) ||
      (x == wc->hover_x && y == wc->hover_y)) return;
  if (command(WEB_POINTER_HOVER,(unsigned)x,(unsigned)y,NULL)) {
    wc->hover_x = x;
    wc->hover_y = y;
  }
}
void webview_key(unsigned code, unsigned symbol, bool down) {
  if ((code & WEB_KEY_CONTROL) && !wc->allow_control_key) return;
  if (!wc->allow_editor) code &= ~WEB_KEY_SHIFT;
  command(down ? WEB_KEY_DOWN : WEB_KEY_UP, code, symbol, NULL);
}
const char *webview_game_request(void) {
  if (!wc->game_request_ready) return NULL;
  wc->game_request_ready = false;
  return wc->game_request;
}
void webview_game_reply(const char *reply) {
  if (wc->attached) command(WEB_GAME_REPLY,0,0,reply);
}
bool webview_editor_supported(void) { return wc->allow_editor && wc->attached && !wc->failed; }
char *webview_editor_request(unsigned *id) {
  char *request = wc->editor_request;
  wc->editor_request = NULL;
  *id = wc->editor_request_id;
  return request;
}
void webview_editor_reply(unsigned id,const char *reply) {
  if (webview_editor_supported()) command(WEB_EDITOR_REPLY,id,0,reply);
}
void webview_editor_check_close(void) {
  if (webview_editor_supported()) command(WEB_EDITOR_CHECK_CLOSE,0,0,NULL);
}
static unsigned slide_page(const char **text) {
  const char *p=*text;
  unsigned page=0;
  if (*p=='0') return 0;
  while (*p>='0' && *p<='9') {
    page=page*10+(*p++-'0');
    if (page>WEB_SLIDE_PAGE_MAX) return 0;
  }
  *text=p;
  return page;
}
bool webview_slide_action(const char *action) {
  if (!wc->allow_slides || !webview_editor_supported()) return false;
  if (wc->allow_jump && !strncmp(action,"goto:",5)) {
    const char *p=action+5;
    unsigned page=slide_page(&p);
    return page && !*p && command(WEB_SLIDE_ACTION,UINT32_MAX,page,NULL);
  }
  if (wc->allow_range && !strncmp(action,"range:",6)) {
    const char *p=action+6;
    unsigned first=slide_page(&p);
    if (!first || *p++!=':') return false;
    unsigned last=slide_page(&p);
    return last>=first && !*p && command(WEB_SLIDE_RANGE,first,last,NULL);
  }
  if (!wc->allow_slide_bookmark && (!strcmp(action,"bookmark") || !strcmp(action,"unbookmark") ||
                                      !strcmp(action,"nextmark") || !strcmp(action,"prevmark"))) return false;
  if ((!wc->allow_slide_redo || !wc->allow_slide_ink) && !strcmp(action,"redoink")) return false;
  if (!wc->allow_slide_reverse && !strcmp(action,"reverse")) return false;
  if (!wc->allow_slide_shuffle && (!strcmp(action,"shuffle") || !strcmp(action,"ordered"))) return false;
  if (!wc->allow_slide_history && (!strcmp(action,"back") || !strcmp(action,"forward"))) return false;
  if (!wc->allow_slide_highlight && !strcmp(action,"highlighter")) return false;
  if (!wc->allow_slide_color && !strncmp(action,"pen-",4)) return false;
  if (!wc->allow_slide_ink && (!strcmp(action,"pen") || !strcmp(action,"undoink") ||
                               !strcmp(action,"clearink"))) return false;
  if (!wc->allow_slide_pointer && (!strcmp(action,"white") || !strcmp(action,"laser") ||
                               !strcmp(action,"pointer"))) return false;
  for (unsigned i=0; web_slide_action(i); ++i)
    if (!strcmp(action,web_slide_action(i))) return command(WEB_SLIDE_ACTION,i,0,NULL);
  return false;
}
bool webview_editor_notify_open(void) {
  return wc->allow_editor_open && webview_editor_supported() && command(WEB_EDITOR_OPEN,0,0,NULL);
}
void webview_editor_pointer(unsigned kind,unsigned x,unsigned y) {
  if (webview_editor_supported()) command(kind,x,y,NULL);
}
const uint32_t *webview_pixels(unsigned *w, unsigned *h) {
  /* 視窗縮圖或切換桌面可能早於下一輪可見性判斷。 */
  if (!restore_canvas()) failure();
  return webview_peek_pixels(w,h);
}
const uint32_t *webview_peek_pixels(unsigned *w, unsigned *h) {
  *w = wc->frame_width;
  *h = wc->frame_height;
  return wc->idle.released ? NULL : wc->front;
}
struct WebPixelSpan webview_frame_damage(void) { return wc->frame_damage; }
/* 僅提供驗證完成的色段或原始像素分區，桌面會複製描述。 */
unsigned webview_frame_patches(struct LayerPatch *patches,unsigned capacity) {
  if (capacity<wc->damage_span_count) return 0;
  for (unsigned i=0;i<wc->damage_span_count;++i) {
    struct WebPixelSpan span=wc->damage_spans[i];
    unsigned rows=wc->strided_damage ? wc->damage_rows[i] : 1;
    patches[i]=(struct LayerPatch){span.start,span.count,rows>1 ? wc->frame_width : span.count,rows};
  }
  return wc->damage_span_count;
}
/* 封包可在任意位元組斷開。已完整收到的色段直接寫入尚未顯示的畫格。 */
static ssize_t receive_runs(size_t have) {
  uint32_t runs[4096];
  uint8_t *bytes = (uint8_t *)runs;
  size_t partial = have % sizeof wc->partial_run;
  memcpy(bytes, wc->partial_run, partial);
  size_t limit = sizeof runs - partial;
  size_t need = wc->header.bytes - have;
  ssize_t got = recv(wc->channel, bytes + partial, need < limit ? need : limit, MSG_DONTWAIT);
  if (got <= 0)
    return got;
  size_t total = partial + (size_t)got;
  size_t trailing = total % sizeof wc->partial_run;
  size_t complete = total - trailing;
  if (!web_append_runs(wc->back, wc->header.x * wc->header.y, &wc->decoded_pixels, runs,
                       (uint32_t)(complete / sizeof *runs)))
    return 0;
  memcpy(wc->partial_run, bytes + complete, trailing);
  return got;
}
/* 首尾變更推算出同一欄的矩形。列數超出分區表時，逐一驗證所有
   列間空隙，才可只同步矩形。取樣僅用來排除零散或密集的畫格。 */
static bool split_vertical_span(struct WebPixelSpan span,const uint32_t *next) {
  unsigned stride=wc->frame_width;
  if (span.count<4096 || span.count<=WEB_RAW_MAX_SPANS*stride) return false;
  unsigned rows=(span.count-1)/stride+1;
  unsigned width=span.count-(rows-1)*stride;
  /* 文件捲動也能沿用單一矩形。兩側至少省下四分之一列才值得檢查間隙。 */
  if (width>stride*3/4 || span.start%stride+width>stride) return false;
  const uint32_t *old=wc->front+span.start;
  for (unsigned i=1;i<=3;++i) {
    unsigned at=(rows*i/4)*stride;
    if (same_pixels(old+at,next+at,width) ||
        !same_pixels(old+at+width,next+at+width,stride-width)) return false;
  }
  for (unsigned row=0,at=width;row+1<rows;++row,at+=stride)
    if (!same_pixels(old+at,next+at,stride-width)) return false;
  wc->damage_spans[0]=(struct WebPixelSpan){span.start,width};
  wc->damage_rows[0]=rows;
  wc->damage_span_count=1;
  wc->strided_damage=true;
  return true;
}

/* 多段窄條可能錯開或中斷。逐列核對完整範圍，只合併相鄰且左右邊界
   相同的列。所有分區確認後才公布數量，失敗時仍可走原來的連續更新。 */
static bool split_row_bands(struct WebPixelSpan span,const uint32_t *next) {
  unsigned stride=wc->frame_width;
  if (span.count<4096 || span.count<=WEB_RAW_MAX_SPANS*stride) return false;
  if (split_vertical_span(span,next)) return true;
  unsigned words;
  unsigned count=web_find_rows(wc->front+span.start,next,span,stride,stride/4,
                               span.count/2+3*WEB_RAW_MAX_SPANS,wc->damage_spans,wc->damage_rows,&words);
  if (!count || (words-3*count)*2>=span.count || wc->damage_spans[0].start!=span.start)
    return false;
  struct WebPixelSpan last=wc->damage_spans[count-1];
  if (last.start+(wc->damage_rows[count-1]-1)*stride+last.count!=span.start+span.count)
    return false;
  wc->damage_span_count=count;
  wc->strided_damage=true;
  return true;
}

/* 兩個相距很遠的欄位同時更新時，單列外框會涵蓋中央未變的內容。
 * 只在完整畫格上按帶檢查，因為首尾列也需要讀到外框以外的像素。 */
static bool split_columns(struct WebPixelSpan span) {
  unsigned stride=wc->frame_width;
  if (stride<128 || span.count<=WEB_RAW_MAX_SPANS*stride) return false;
  unsigned end=span.start+span.count;
  unsigned left=span.start%stride, right=(end-1)%stride;
  if (right<left+stride/3) return false;
  unsigned row=(span.start/stride+(end-1)/stride)/2*stride;
  if (wc->front[row+left]==wc->back[row+left] ||
      wc->front[row+right]==wc->back[row+right] ||
      !same_pixels(wc->front+row+(left+right)/2,wc->back+row+(left+right)/2,16))
    return false;
  unsigned words;
  unsigned n=web_find_row_groups(wc->front,wc->back,span,stride,span.count/4,
                                 wc->damage_spans,wc->damage_rows,&words);
  /* 色帶可能延伸到首尾列未變動的區域。桌面要求分區與外框邊界完全一致。 */
  if (!n || wc->damage_spans[0].start!=span.start) return false;
  struct WebPixelSpan last=wc->damage_spans[n-1];
  if (last.start+(wc->damage_rows[n-1]-1)*stride+last.count!=end) return false;
  wc->damage_span_count=n;
  wc->strided_damage=true;
  return true;
}

/* next 指向外框首像素，完整畫格與單段差分共用相對偏移。
 * 確認每個分區後才轉回桌面的絕對像素索引。 */
static void split_pixels(struct WebPixelSpan span,const uint32_t *next,bool full) {
  _Static_assert(GFX_LAYER_PATCH_LIMIT >= WEB_RAW_MAX_SPANS, "分區緩衝區不足");
  if (span.count<4096 || split_row_bands(span,next)) return;
  if (full && split_columns(span)) return;
  const uint32_t *old=wc->front+span.start;
  for (unsigned i=1; i<=3; ++i) {
    unsigned at=i*(span.count/4);
    if (!same_pixels(old+at,next+at,64)) continue;
    uint32_t words;
    wc->damage_span_count=web_split_pixels(old,next,(struct WebPixelSpan){0,span.count},
                                          span.count/4,wc->damage_spans,&words);
    for (unsigned j=0;j<wc->damage_span_count;++j)
      wc->damage_spans[j].start+=span.start;
    break;
  }
}
/* 完整原始畫格與分段解碼後的色段共用相同的像素邊界。
   尺寸不同時沿用整層重繪，即使像素總數未變。 */
static bool full_frame_changed(void) {
  if (!wc->front || wc->header.x != wc->frame_width || wc->header.y != wc->frame_height)
    return true;
  struct WebPixelSpan span = web_changed_pixels(wc->front, wc->back, wc->frame_width * wc->frame_height);
  if (!span.count) return false;
  wc->frame_damage = span;
  split_pixels(span,wc->back+span.start,true);
  return true;
}
/* 兩份編碼合計最多半張像素畫布。高密度色段仍以 16 KiB 分段展開。 */
static bool compact_frame(void) {
  return (wc->header.type & WEB_RLE_FLAG) && wc->header.bytes <= wc->header.x * wc->header.y;
}
/* 完整色段表會與接收暫存交換。只有同尺寸連續畫格且原容量不足時才分級增長，
 * 每次最多多留 4 KiB，兩份表格合計仍不超過半張畫布。 */
static size_t compact_capacity(size_t bytes) {
  size_t limit = (size_t)wc->header.x * wc->header.y;
  size_t current = wc->back_bytes;
  if (current >= bytes) {
    size_t spare = current - bytes;
    return current <= limit && spare <= bytes / 4 && spare <= 4096 ? current : bytes;
  }
  if (!current || !wc->last_runs) return bytes;
  size_t step = 8;
  while (step < 4096 && step <= bytes / 8) step *= 2;
  size_t rounded = (bytes + step - 1) & ~(step - 1);
  /* 上限不一定是完整色段的倍數。靠近上限時仍可重用最後一級。 */
  return rounded <= limit ? rounded : limit & ~(size_t)7;
}

static bool valid_runs(const uint32_t *runs, unsigned words, unsigned pixels) {
  for (unsigned i = 0; i < words; i += 2) {
    if (!runs[i] || runs[i] > pixels)
      return false;
    pixels -= runs[i];
  }
  return !pixels;
}
/* 色段被分割或合併時，兩端仍可能有大片同色區域。只讀已驗證的色段表，
   依像素數比較前後綴，不必先展開整張畫布。反向從尾端後一格開始。 */
static unsigned matching_edge(const uint32_t *a, const uint32_t *b, unsigned limit, bool reverse) {
  unsigned equal=0, left=0, right=0;
  while (equal<limit) {
    if (!left) {
      if (reverse) a-=2;
      left=a[0];
    }
    if (!right) {
      if (reverse) b-=2;
      right=b[0];
    }
    if (a[1]!=b[1]) break;
    unsigned step=left<right ? left : right;
    if (step>=limit-equal) return limit;
    equal+=step;
    left-=step;
    right-=step;
    if (!reverse) {
      if (!left) a+=2;
      if (!right) b+=2;
    }
  }
  return equal;
}

struct RunDamage {
  unsigned count, covered, start, last;
  unsigned head, tail;
  uint8_t pending[GFX_LAYER_PATCH_LIMIT];
};

/* 同一列可能交錯更新多處。按最後一次寫入的起點排隊，保留下一列仍有
   機會接續的分區。每段最多進出一次，不必逐段回掃整份清單。 */
static inline void commit_run_damage(struct RunDamage *d) {
  _Static_assert(WEB_MAX_EDGE<=UINT16_MAX, "畫格高度超過列數容量");
  _Static_assert(GFX_LAYER_PATCH_LIMIT<=UINT8_MAX+1, "分區索引容量不足");
  unsigned n=d->last-d->start, stride=wc->frame_width;
  d->covered+=n;
  /* 單一長條沿用原位，不必每列移動佇列。 */
  if (d->count==1 && n<stride && n==wc->damage_spans[0].count &&
      wc->damage_spans[0].start+wc->damage_rows[0]*stride==d->start) {
    ++wc->damage_rows[0];
    return;
  }
  unsigned index=d->count;
  if (n<stride) {
    while (d->head!=d->tail) {
      unsigned i=d->pending[d->head%GFX_LAYER_PATCH_LIMIT];
      struct WebPixelSpan prior=wc->damage_spans[i];
      unsigned next=prior.start+wc->damage_rows[i]*stride;
      if (next>d->start) break;
      ++d->head;
      if (next==d->start && prior.count==n) {
        index=i;
        break;
      }
    }
  }
  if (index==d->count) {
    if (d->count++>=GFX_LAYER_PATCH_LIMIT) return;
    wc->damage_spans[index]=(struct WebPixelSpan){d->start,n};
    wc->damage_rows[index]=1;
  } else {
    ++wc->damage_rows[index];
  }
  if (n<stride) d->pending[d->tail++%GFX_LAYER_PATCH_LIMIT]=(uint8_t)index;
}

static inline void record_run_damage(struct RunDamage *d,unsigned start,unsigned n) {
  if (!d->last) d->start=start;
  else if (start-d->last>16 && d->count<=GFX_LAYER_PATCH_LIMIT) {
    commit_run_damage(d);
    d->start=start;
  }
  d->last=start+n;
}

static void finish_run_damage(struct RunDamage d) {
  if (!d.last) return;
  if (d.count<=GFX_LAYER_PATCH_LIMIT) commit_run_damage(&d);
  unsigned first=wc->damage_spans[0].start;
  wc->frame_damage=(struct WebPixelSpan){first,d.last-first};
  if (d.count<=GFX_LAYER_PATCH_LIMIT &&
      (d.covered*2<d.last-first || (d.count==1 && wc->damage_rows[0]>1))) {
    wc->damage_span_count=d.count;
    wc->strided_damage=true;
  }
}

/* 原始畫格沒有舊色段表。分塊比對長色段，避免一個小變動重寫整段背景。 */
static bool paint_mixed_runs(const uint32_t *runs,unsigned words,unsigned start) {
  struct RunDamage d={0};
  for (unsigned i=0;i<words;i+=2) {
    unsigned end=start+runs[i];
    uint32_t color=runs[i+1];
    while (start<end) {
      unsigned n=end-start<512 ? end-start : 512;
      uint32_t *out=wc->front+start;
      unsigned first=0,last=n;
      if (out[0]==color) {
        uint32_t different=0;
        for (unsigned j=0;j<n;++j) different|=out[j]^color;
        if (!different) { start+=n; continue; }
        while (out[first]==color) ++first;
      }
      while (out[last-1]==color) --last;
      for (unsigned j=first;j<last;++j) out[j]=color;
      record_run_damage(&d,start+first,last-first);
      start+=n;
    }
  }
  finish_run_damage(d);
  return d.last!=0;
}

/* 已驗證的兩份色段表涵蓋相同像素數。依兩邊最近的色段邊界前進，
   即使同色背景在不同位置分段，也不必重寫未變的像素。 */
static void paint_sparse_runs(const uint32_t *runs, const uint32_t *old, unsigned skip,
                              unsigned start, unsigned length) {
  unsigned left=skip, right=skip;
  while (left>=runs[0]) { left-=runs[0]; runs+=2; }
  while (right>=old[0]) { right-=old[0]; old+=2; }
  left=runs[0]-left;
  right=old[0]-right;
  unsigned end=start+length;
  struct RunDamage d={0};
  while (start<end) {
    unsigned n=left<right ? left : right;
    if (n>end-start) n=end-start;
    if (runs[1]!=old[1]) {
      uint32_t color=runs[1];
      for (unsigned i=0;i<n;++i) wc->front[start+i]=color;
      record_run_damage(&d,start,n);
    }
    start+=n;
    if (start==end) break;
    left-=n;
    right-=n;
    if (!left) { runs+=2; left=runs[0]; }
    if (!right) { old+=2; right=old[0]; }
  }
  finish_run_damage(d);
}

static void paint_runs(const uint32_t *restrict runs, unsigned words, unsigned start, unsigned length,
                       const uint32_t *old, unsigned old_words, bool *changed) {
  if (old) {
    unsigned skip=matching_edge(runs,old,length,false);
    if (skip==length) return;
    length-=skip;
    unsigned tail=matching_edge(runs+words,old+old_words,length,true);
    length-=tail;
    start+=skip;
    *changed=true;
    wc->frame_damage=(struct WebPixelSpan){start,length};
    // 大片、低密度色段才交叉比對。短更新、密集色段與單色填滿仍連續寫入。
    if (length>=4096 && words+old_words<=length/8 && (words>2 || old_words>2)) {
      paint_sparse_runs(runs,old,skip,start,length);
      return;
    }
    while (skip>=runs[0]) { skip-=runs[0]; runs+=2; words-=2; }
    while (tail>=runs[words-2]) { tail-=runs[words-2]; words-=2; }
    if (skip) {
      unsigned n=runs[0]-skip;
      if (n>length) n=length;
      for (unsigned j=0; j<n; ++j) wc->front[start+j]=runs[1];
      start+=n;
      length-=n;
      runs+=2;
      words-=2;
      if (!length) return;
    }
    if (tail) {
      words-=2;
      unsigned n=runs[words]-tail;
      uint32_t *last=wc->front+start+length-n;
      for (unsigned j=0; j<n; ++j) last[j]=runs[words+1];
    }
    uint32_t *out=wc->front+start;
    for (unsigned i=0; i<words; i+=2) {
      unsigned n=runs[i];
      uint32_t color=runs[i+1];
      for (unsigned j=0; j<n; ++j) out[j]=color;
      out+=n;
    }
    return;
  }
  if (!*changed) {
    *changed=paint_mixed_runs(runs,words,start);
    return;
  }
  // 首幀和尺寸變更時，畫布內容尚未初始化。
  wc->frame_damage=(struct WebPixelSpan){start,length};
  for (unsigned i=0;i<words;i+=2) {
    for (unsigned j=0;j<runs[i];++j) wc->front[start+j]=runs[i+1];
    start+=runs[i];
  }
}
/* 收齊的封包先驗證，再修改可見畫布。相同的首尾色段已由前一幀驗過。 */
static bool apply_compact_frame(unsigned words, bool *changed) {
  unsigned count = wc->header.x * wc->header.y;
  unsigned begin = 0, end = words, left = 0, right = count;
  bool same_size = wc->front && wc->header.x == wc->frame_width && wc->header.y == wc->frame_height;
  *changed = !same_size;
  unsigned old_end = wc->last_run_words;
  if (same_size && wc->last_runs) {
    if (words == wc->last_run_words && same_pixels(wc->back, wc->last_runs, words))
      return true;
    while (begin < end && begin < old_end && wc->back[begin] == wc->last_runs[begin] &&
           wc->back[begin + 1] == wc->last_runs[begin + 1]) {
      left += wc->back[begin];
      begin += 2;
    }
    while (end > begin && old_end > begin && wc->back[end - 2] == wc->last_runs[old_end - 2] &&
           wc->back[end - 1] == wc->last_runs[old_end - 1]) {
      right -= wc->back[end - 2];
      end -= 2;
      old_end -= 2;
    }
  }
  if (!valid_runs(wc->back + begin, end - begin, right - left))
    return false;
  if (!same_size) {
    uint32_t *next = realloc(wc->front, count * sizeof *wc->front);
    if (!next)
      return false;
    wc->front = next;
  }
  const uint32_t *old_runs = same_size && wc->last_runs ? wc->last_runs + begin : NULL;
  paint_runs(wc->back + begin, end - begin, left, right - left, old_runs, old_end - begin, changed);
  if (!same_size) wc->frame_damage = (struct WebPixelSpan){0};
  uint32_t *old = wc->last_runs;
  unsigned capacity = wc->back_bytes / sizeof *wc->back;
  wc->back_bytes = wc->last_run_capacity * sizeof *wc->last_runs;
  wc->last_runs = wc->back;
  wc->last_run_words = words;
  wc->last_run_capacity = capacity;
  wc->trim_deadline = 0;
  wc->back = old;
  return true;
}

static unsigned run_pixels(const uint32_t *runs, unsigned words) {
  unsigned pixels = 0;
  for (unsigned i = 0; i < words; i += 2)
    pixels += runs[i];
  return pixels;
}

static bool apply_delta_frame(bool *changed) {
  if (!wc->last_runs || wc->header.x != wc->frame_width || wc->header.y != wc->frame_height)
    return false;
  struct WebRunDelta part = {wc->back[0], wc->back[1]};
  unsigned replacement = wc->header.bytes / sizeof *wc->back - WEB_RLE_DELTA_HEADER;
  unsigned words = web_delta_words(part, wc->last_run_words, replacement,
                                   web_delta_limit(wc->header.x, wc->header.y) / sizeof *wc->back);
  if (!words)
    return false;
  /* 保留整張前一幀的封包連畫素都無需修改，照常回覆 ACK。 */
  *changed = false;
  if (part.prefix + part.suffix == wc->last_run_words && !replacement)
    return true;

  /* 前一幀的色段已驗證。只累計最短的兩段，第三段可由總像素推算。 */
  unsigned total = wc->frame_width * wc->frame_height;
  unsigned old_end = wc->last_run_words - part.suffix;
  unsigned removed = old_end - part.prefix;
  unsigned left, length;
  if (part.prefix <= part.suffix) {
    left = run_pixels(wc->last_runs, part.prefix);
    length = removed < part.suffix
                 ? run_pixels(wc->last_runs + part.prefix, removed)
                 : total - left - run_pixels(wc->last_runs + old_end, part.suffix);
  } else {
    unsigned right = total - run_pixels(wc->last_runs + old_end, part.suffix);
    left = part.prefix < removed ? run_pixels(wc->last_runs, part.prefix)
                                 : right - run_pixels(wc->last_runs + part.prefix, removed);
    length = right - left;
  }
  const uint32_t *runs = wc->back + WEB_RLE_DELTA_HEADER;
  if (!valid_runs(runs, replacement, length))
    return false;
  if (words > wc->last_run_capacity) {
    /* 逐字更新時預留四分之一容量，仍受協定與畫布大小限制。 */
    unsigned limit = web_delta_limit(wc->header.x, wc->header.y) / sizeof *wc->last_runs;
    unsigned capacity = wc->last_run_capacity + wc->last_run_capacity / 4 + 2;
    if (capacity < words) capacity = words;
    if (capacity > limit) capacity = limit;
    uint32_t *next = realloc(wc->last_runs, capacity * sizeof *next);
    if (!next && capacity > words) {
      capacity = words;
      next = realloc(wc->last_runs, capacity * sizeof *next);
    }
    if (!next)
      return false;
    wc->last_runs = next;
    wc->last_run_capacity = capacity;
    wc->trim_deadline = 0;
  }
  // 重排舊表之前計算差異。驗證和配置都已成功，後續不再有失敗路徑。
  paint_runs(runs, replacement, left, length, wc->last_runs + part.prefix, removed, changed);
  if (part.suffix && part.prefix + replacement != old_end)
    memmove(wc->last_runs + part.prefix + replacement, wc->last_runs + old_end,
            part.suffix * sizeof *wc->last_runs);
  memcpy(wc->last_runs + part.prefix, runs, replacement * sizeof *wc->last_runs);
  wc->last_run_words = words;
  return true;
}

static bool apply_raw_delta(bool *changed) {
  unsigned start = wc->back[0];
  unsigned total = wc->frame_width * wc->frame_height;
  unsigned count = wc->header.bytes / sizeof *wc->back - 1;
  if (start > total || count > total - start)
    return false;
  const uint32_t *next=wc->back+1;
  struct WebPixelSpan span=web_trim_span(wc->front+start,next,count);
  *changed=span.count!=0;
  if (!*changed) return true;
  next+=span.start;
  span.start+=start;
  wc->frame_damage=span;
  split_pixels(span,next,false);
  if (!wc->damage_span_count) {
    memcpy(wc->front+span.start,next,(size_t)span.count*sizeof *next);
  } else {
    for (unsigned i=0;i<wc->damage_span_count;i++) {
      struct WebPixelSpan part=wc->damage_spans[i];
      size_t bytes=(size_t)part.count*sizeof *next;
      unsigned rows=wc->strided_damage ? wc->damage_rows[i] : 1;
      for (unsigned row=0,at=part.start;row<rows;++row,at+=wc->frame_width)
        memcpy(wc->front+at,next+(at-span.start),bytes);
    }
  }
  return true;
}

bool webview_poll_frame(void) {
  wc->frame_damage = (struct WebPixelSpan){0};
  wc->damage_span_count = 0;
  wc->strided_damage = false;
  reap_retiring();
  if (wc->channel < 0) {
    if (wc!=clients || !prewarm_enabled || defer_prewarm || wc->attached)
      return false;
    uint64_t t = hal.millis();
    if (t < wc->next_warm)
      return false;
    wc->next_warm = t + 60000;
    if (access("/var/lib/agenticos-dev/webview-vm/start", X_OK) ||
        memory_pages(true) < (1024u * 1024u / 4u) || !launch())
      return false;
  }
  bool paused = wc->allow_visibility && !wc->frames_visible;
  if ((!wc->ready || (wc->attached && !paused && !wc->front && !wc->last_runs && !wc->dma_active)) && hal.millis() - wc->opened > 600000) {
    failure();
    return false;
  }
  if (!flush_output())
    return false;
  if (wc->frames_visible && wc->frame_ack_pending) {
    if (!command(WEB_ACK, 0, 0, NULL))
      return false;
    wc->frame_ack_pending = false;
  }
  for (unsigned i = 0; i < 24; i++) {
    bool reading_header = wc->offset < sizeof wc->header;
    size_t have = reading_header ? wc->offset : wc->offset - sizeof wc->header;
    ssize_t n;
    if (reading_header)
      n = dma_recv_fd(wc->channel,(uint8_t *)&wc->header+have,sizeof wc->header-have,MSG_DONTWAIT,&wc->dma_fd);
    else if (wc->header.type == WEB_FRAME_FD)
      n = recv(wc->channel,(uint8_t *)&wc->dma_frame+have,sizeof wc->dma_frame-have,MSG_DONTWAIT);
    else if (wc->header.type == WEB_GAME_REQUEST)
      n = recv(wc->channel, wc->game_input + have, wc->header.bytes - have, MSG_DONTWAIT);
    else if (wc->header.type == WEB_EDITOR_REQUEST)
      n = recv(wc->channel, wc->editor_input + have, wc->header.bytes - have, MSG_DONTWAIT);
    else if ((wc->header.type & WEB_RLE_FLAG) && !compact_frame())
      n = receive_runs(have);
    else
      n = recv(wc->channel, (uint8_t *)wc->back + have, wc->header.bytes - have, MSG_DONTWAIT);
    if (n < 0 && errno == EINTR)
      continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
      return false;
    if (n <= 0) {
      failure();
      return false;
    }
    wc->offset += (size_t)n;
    if (reading_header && wc->offset == sizeof wc->header) {
      if (wc->header.type == WEB_FRAME_FD) {
        if (wc->ready && wc->allow_dma && wc->attached && wc->dma_fd >= 0 && wc->header.bytes == sizeof wc->dma_frame &&
            web_size(wc->header.x,wc->header.y)) continue;
        failure();
        return false;
      }
      if (wc->dma_fd >= 0) {
        failure();
        return false;
      }
      if (wc->header.type == WEB_READY && !wc->header.bytes && !wc->ready) {
        wc->offset = 0;
        wc->ready = true;
        wc->opened = hal.millis();
        unsigned features = wc->header.x & (WEB_RLE_SUPPORT | WEB_DIRECT_LOAD | WEB_RAW_DELTA_SUPPORT |
                                        WEB_EDITOR_SUPPORT | WEB_EDITOR_OPEN_SUPPORT | WEB_POINTER_HOVER_SUPPORT |
                                        WEB_DROP_TEXT_SUPPORT | WEB_SECONDARY_TAP_SUPPORT);
        wc->allow_secondary_tap = (features & WEB_SECONDARY_TAP_SUPPORT) != 0;
        wc->allow_drop_text = (features & WEB_DROP_TEXT_SUPPORT) != 0;
        wc->allow_delta = (features & WEB_RLE_SUPPORT) && (wc->header.x & WEB_RLE_DELTA_SUPPORT);
        wc->allow_raw_delta = (features & WEB_RAW_DELTA_SUPPORT) != 0;
        wc->allow_raw_spans = wc->allow_raw_delta && (wc->header.x & WEB_RAW_SPANS_SUPPORT);
        if (wc->allow_raw_spans)
          features |= WEB_RAW_SPANS_SUPPORT;
        wc->allow_raw_rows = wc->allow_raw_delta && (wc->header.x & WEB_RAW_ROWS_SUPPORT);
        if (wc->allow_raw_rows)
          features |= WEB_RAW_ROWS_SUPPORT;
        wc->allow_row_groups = wc->allow_raw_rows && (wc->header.x & WEB_ROW_GROUPS_SUPPORT);
        if (wc->allow_row_groups)
          features |= WEB_ROW_GROUPS_SUPPORT;
        wc->allow_control_key = (wc->header.x & WEB_KEY_CONTROL_SUPPORT) != 0;
        wc->allow_editor = (features & WEB_EDITOR_SUPPORT) != 0;
        wc->allow_slides = wc->allow_editor && (wc->header.x & WEB_SLIDE_SUPPORT);
        wc->allow_slide_shuffle = wc->allow_slides && (wc->header.x & WEB_SLIDE_SHUFFLE_SUPPORT);
        wc->allow_slide_reverse = wc->allow_slides && (wc->header.x & WEB_SLIDE_REVERSE_SUPPORT);
        wc->allow_slide_bookmark = wc->allow_slides && (wc->header.x & WEB_SLIDE_BOOKMARK_SUPPORT);
        wc->allow_slide_redo = wc->allow_slides && (wc->header.x & WEB_SLIDE_REDO_SUPPORT);
        wc->allow_slide_history = wc->allow_slides && (wc->header.x & WEB_SLIDE_HISTORY_SUPPORT);
        wc->allow_slide_ink = wc->allow_slides && (wc->header.x & WEB_SLIDE_INK_SUPPORT);
        wc->allow_slide_highlight = wc->allow_slide_ink && (wc->header.x & WEB_SLIDE_HIGHLIGHT_SUPPORT);
        wc->allow_slide_color = wc->allow_slide_ink && (wc->header.x & WEB_SLIDE_COLOR_SUPPORT);
        wc->allow_slide_pointer = wc->allow_slides && (wc->header.x & WEB_SLIDE_POINTER_SUPPORT);
        wc->allow_range = wc->allow_slides && (wc->header.x & WEB_SLIDE_RANGE_SUPPORT);
        wc->allow_jump = wc->allow_slides && (wc->header.x & WEB_SLIDE_JUMP_SUPPORT);
        wc->allow_editor_open = wc->allow_editor && (features & WEB_EDITOR_OPEN_SUPPORT);
        wc->allow_hover = (features & WEB_POINTER_HOVER_SUPPORT) != 0;
        wc->allow_reduced_motion = (wc->header.x & WEB_REDUCED_MOTION_SUPPORT) != 0;
        wc->allow_theme = (wc->header.x & WEB_THEME_SUPPORT) != 0;
        wc->allow_visibility = (wc->header.x & WEB_VISIBILITY_SUPPORT) != 0;
        wc->native_size = (wc->header.x & WEB_NATIVE_SIZE_SUPPORT) != 0;
        wc->allow_dma = (wc->header.x & WEB_DMA_SUPPORT) != 0;
        if (wc->allow_reduced_motion && !command(WEB_REDUCED_MOTION,reduced_motion,0,NULL))
          return false;
        if (wc->allow_theme && !command(WEB_THEME,web_theme,0,NULL)) return false;
        if (wc->allow_visibility && !wc->frames_visible && !command(WEB_VISIBILITY,0,0,NULL)) return false;
        if (wc->allow_delta)
          features |= WEB_RLE_DELTA_SUPPORT;
        if (features && !command(WEB_FEATURES, features,
                                 (features & WEB_DIRECT_LOAD) && !wc->attached, NULL))
          return false;
        update_dma_mode();
        if (wc->attached) {
          bool sent=load_page(wc->document,wc->javascript);
          release_page();
          if (!sent) return false;
        }
        continue;
      }
      if (wc->header.type == WEB_GAME_REQUEST && wc->ready && wc->attached && wc->header.bytes > 0 && wc->header.bytes <= WEB_GAME_LIMIT)
        continue;
      if (wc->header.type == WEB_EDITOR_REQUEST && webview_editor_supported() &&
          wc->header.x && !wc->header.y && wc->header.bytes && wc->header.bytes <= WEB_EDITOR_FILE_LIMIT+128 &&
          !wc->editor_input && !wc->editor_request) {
        wc->editor_input = malloc((size_t)wc->header.bytes+1);
        if (wc->editor_input) continue;
      }
      bool raw_spans = (wc->header.type & WEB_RAW_SPANS_FLAG) != 0;
      bool raw_rows = (wc->header.type & WEB_RAW_ROWS_FLAG) != 0;
      bool raw_delta = raw_spans || raw_rows || (wc->header.type & WEB_RAW_DELTA_FLAG);
      if (!web_valid_frame(&wc->header) || ((wc->header.type & WEB_RLE_DELTA_FLAG) && !wc->allow_delta) ||
          (raw_spans && !wc->allow_raw_spans) || (raw_rows && !wc->allow_raw_rows) ||
          (raw_delta && (!wc->allow_raw_delta || !wc->raw_base ||
                         wc->header.x != wc->frame_width || wc->header.y != wc->frame_height))) {
        failure();
        return false;
      }
      /* 隱藏前送出的畫格仍可能抵達。換掉色段基準前先還原，以免中途顯示空白。 */
      if (!restore_canvas()) {
        failure();
        return false;
      }
      bool compact = compact_frame();
      size_t size = compact || raw_delta ? wc->header.bytes : wc->header.x * wc->header.y * sizeof *wc->back;
      if (!compact || wc->header.x != wc->frame_width || wc->header.y != wc->frame_height) {
        free(wc->last_runs);
        wc->last_runs = NULL;
        wc->last_run_words = wc->last_run_capacity = 0;
      }
      /* 完整原始畫格會交換為畫布，按像素精確配置。差分不參與交換。 */
      bool delta = raw_delta || (wc->header.type & WEB_RLE_DELTA_FLAG);
      size_t capacity = size;
      if (delta && wc->back_bytes >= size &&
          (wc->back_bytes <= WEB_RETAIN_BYTES || wc->back_bytes <= 2 * size))
        capacity = wc->back_bytes;
      else if (compact && !delta)
        capacity = compact_capacity(size);
      if (!wc->back || capacity != wc->back_bytes) {
        uint32_t *next = realloc(wc->back, capacity);
        if (!next && capacity > size) {
          capacity = size;
          next = realloc(wc->back, capacity);
        }
        if (!next) {
          failure();
          return false;
        }
        wc->back = next;
        wc->back_bytes = capacity;
      }
      wc->decoded_pixels = 0;
    } else if (!reading_header && wc->offset == sizeof wc->header + wc->header.bytes) {
      if (wc->header.type == WEB_FRAME_FD) {
        int fd = wc->dma_fd;
        wc->dma_fd = -1;
        wc->offset = 0;
        bool ok = wc->dma_requested && wc->dma_import && wc->header.x == wc->dma_frame.width && wc->header.y == wc->dma_frame.height &&
                  dma_frame_valid(&wc->dma_frame) && wc->dma_import(&wc->dma_frame,fd);
        close(fd);
        if (!ok) {
          ++totals.rejected;
          webview_fallback_dma();
          return false;
        }
        if (!wc->dma_active) fprintf(stderr,"WebView 畫格已由 Vulkan 匯入\n");
        ++totals.imports;
        wc->dma_active = true;
        wc->frame_width = wc->header.x;
        wc->frame_height = wc->header.y;
        wc->raw_base = false;
        idle_canvas_clear(&wc->idle);
        free(wc->front);
        wc->front = NULL;
        release_back();
        free(wc->last_runs);
        wc->last_runs = NULL;
        wc->last_run_words = wc->last_run_capacity = 0;
        if (!wc->frames_visible) wc->frame_ack_pending = true;
        else if (!command(WEB_ACK,0,0,NULL)) return false;
        return true;
      }
      if (wc->header.type == WEB_EDITOR_REQUEST) {
        if (memchr(wc->editor_input,0,wc->header.bytes)) { failure(); return false; }
        wc->editor_input[wc->header.bytes] = 0;
        wc->editor_request = wc->editor_input;
        wc->editor_input = NULL;
        wc->editor_request_id = wc->header.x;
        wc->offset = 0;
        return false;
      }
      if (wc->header.type == WEB_GAME_REQUEST) {
        memcpy(wc->game_request,wc->game_input,wc->header.bytes);
        wc->game_request[wc->header.bytes] = 0;
        wc->game_request_ready = true;
        wc->offset = 0;
        return false;
      }
      bool changed;
      if (wc->header.type & WEB_RAW_ROWS_FLAG) {
        enum WebSpansResult result = web_apply_rows(wc->front,wc->frame_width,wc->frame_height,
            wc->back,wc->header.bytes / sizeof *wc->back,wc->allow_row_groups,&wc->frame_damage,
            wc->damage_spans,wc->damage_rows,&wc->damage_span_count);
        if (result == WEB_SPANS_INVALID) {
          failure();
          return false;
        }
        changed = result == WEB_SPANS_CHANGED;
        wc->strided_damage = changed;
      } else if (wc->header.type & WEB_RAW_SPANS_FLAG) {
        struct WebPixelSpan extent;
        enum WebSpansResult result = web_apply_raw_regions(wc->front, wc->frame_width * wc->frame_height,
                                                        wc->back, wc->header.bytes / sizeof *wc->back, &extent,
                                                        wc->damage_spans,&wc->damage_span_count);
        if (result == WEB_SPANS_INVALID) {
          failure();
          return false;
        }
        changed = result == WEB_SPANS_CHANGED;
        if (changed) wc->frame_damage = extent;
      } else if (wc->header.type & WEB_RAW_DELTA_FLAG) {
        if (!apply_raw_delta(&changed)) {
          failure();
          return false;
        }
      } else if (compact_frame()) {
        bool applied = wc->header.type & WEB_RLE_DELTA_FLAG
                           ? apply_delta_frame(&changed)
                           : apply_compact_frame(wc->header.bytes / sizeof *wc->back, &changed);
        if (!applied) {
          failure();
          return false;
        }
      } else {
        if ((wc->header.type & WEB_RLE_FLAG) && wc->decoded_pixels != wc->header.x * wc->header.y) {
          failure();
          return false;
        }
        changed = full_frame_changed();
        if (changed) {
          uint32_t *old = wc->front;
          wc->front = wc->back;
          wc->back = old;
          /* DMA-BUF 匯入成功後仍有尺寸，但沒有舊的 CPU 畫布可供交換。 */
          wc->back_bytes = old ? (size_t)wc->frame_width * wc->frame_height * sizeof *old : 0;
        }
      }
      if (wc->dma_active) changed = true;
      /* 收齊並通過格式檢查後才計數。差分先分類，避免重複計入色段。 */
      if (wc->header.type & (WEB_RAW_ROWS_FLAG|WEB_RAW_SPANS_FLAG|WEB_RAW_DELTA_FLAG|WEB_RLE_DELTA_FLAG)) ++totals.delta;
      else if (wc->header.type & WEB_RLE_FLAG) ++totals.rle;
      else ++totals.raw;
      totals.bytes+=wc->header.bytes;
      totals.canvas_bytes+=(uint64_t)wc->header.x*wc->header.y*4;
      if (wc->header.type & WEB_RAW_ROWS_FLAG) {
        ++totals.row_frames;
        totals.row_bytes+=wc->header.bytes;
      }
      if (!changed) ++totals.unchanged;
      wc->dma_active = false;
      if (changed) {
        wc->frame_width = wc->header.x;
        wc->frame_height = wc->header.y;
      }
      wc->raw_base = (wc->header.type & WEB_RLE_FLAG) == 0;
      wc->offset = 0;
      if (wc->back_bytes > WEB_RETAIN_BYTES)
        wc->back_deadline = hal.millis() + WEB_SCRATCH_IDLE_MS;
      /* 隱藏時留住已完成的畫布。引擎等 ACK 期間只保留最新待送畫格。 */
      if (!wc->frames_visible)
        wc->frame_ack_pending = true;
      else if (!command(WEB_ACK, 0, 0, NULL))
        return false;
      return changed;
    }
  }
  return false;
}
void webview_poll(void) {
  if (webview_poll_frame())
    desktop_invalidate();
}

#include "../chat-web/view.h"
extern const char local_chat_html[], local_chat_script[];
static void chat_bind(bool enter) {
  static struct WebClient *saved;
  if (enter) { saved=wc; webview_bind(CONTENT_LIMIT); }
  else wc=saved;
}
static bool chat_open(const char *locale,unsigned w,unsigned h) {
  webview_extent(w,h,&w,&h);
  return webview_open(local_chat_html,local_chat_script,locale,w,h);
}
static void chat_resize(unsigned w,unsigned h) {
  webview_extent(w,h,&w,&h);
  webview_resize(w,h);
}
static bool chat_poll(unsigned *first,unsigned *length) {
  if (!webview_poll_frame()) return false;
  struct WebPixelSpan damage=webview_frame_damage();
  *first=damage.start;
  *length=damage.count;
  return true;
}
const struct ChatWebDriver chat_web_driver={
  chat_bind,chat_open,webview_close,chat_poll,webview_failed,chat_resize,
  webview_peek_pixels,webview_editor_request,webview_editor_reply,webview_editor_notify_open,webview_editor_pointer,webview_hover,webview_set_visible,
  webview_frame_patches
};
