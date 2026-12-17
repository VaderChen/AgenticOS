#define _GNU_SOURCE
#include "client.h"
#include "../../kernel/system.h"
#include "../graphics/pixels.h"
#include "../surface.h"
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
#include "../windows.h"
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
  uint32_t *front, *back;
  struct WebPixelSpan frame_damage;
  size_t back_bytes;
  uint64_t back_deadline;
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
  bool ready, attached, allow_delta, allow_raw_delta, allow_raw_spans, raw_base;
  bool allow_drop_text, allow_control_key, allow_hover, allow_reduced_motion;
  bool allow_theme;
  int hover_x, hover_y;
  bool frames_visible, frame_ack_pending;
  uint64_t next_warm;
  char *document, *javascript,
      language[16];
  uint64_t opened;

} clients[CONTENT_LIMIT] = {
  [0 ... CONTENT_LIMIT-1] = {.channel=-1,.child=-1,.dma_fd=-1,.hover_x=-1,.hover_y=-1,.frames_visible=true}
};
static struct WebClient *wc=clients;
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
  if (wc->back_bytes <= WEB_RETAIN_BYTES || wc->offset >= sizeof wc->header)
    return wait_ms;
  if (now >= wc->back_deadline) {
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
static void disconnect(void) {
  wc->frame_damage = (struct WebPixelSpan){0};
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
  free(wc->output);
  wc->output = NULL;
  wc->output_start = wc->output_end = wc->output_capacity = 0;
  free(wc->editor_input);
  free(wc->editor_request);
  wc->editor_input = wc->editor_request = NULL;
  wc->offset = 0;
  wc->game_request_ready = false;
  wc->ready = false;
  wc->allow_delta = false;
  wc->allow_drop_text = wc->allow_control_key = wc->allow_hover = wc->allow_reduced_motion = false;
  wc->allow_theme = false;
  wc->hover_x = wc->hover_y = -1;
  wc->allow_slide_reverse = wc->allow_slide_bookmark = wc->allow_editor = wc->allow_editor_open = wc->allow_slides = wc->allow_jump = wc->allow_range = wc->allow_slide_pointer = wc->allow_slide_ink = wc->allow_slide_color = wc->allow_slide_highlight = wc->allow_slide_history = wc->allow_slide_redo = wc->allow_slide_shuffle = false;
  wc->allow_raw_delta = wc->allow_raw_spans = wc->raw_base = false;
  wc->frame_ack_pending = false;
}
void webview_close(void) {
  free(wc->document); wc->document = NULL;
  free(wc->javascript); wc->javascript = NULL;
  disconnect();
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
void webview_set_visible(bool visible) { wc->frames_visible = visible; }
int webview_descriptor(void) { return wc->channel; }
short webview_events(void) {
  return POLLIN | (wc->output_start < wc->output_end ? POLLOUT : 0);
}
static void failure(void) {
  disconnect();
  wc->failed = true;
  wc->next_warm = hal.millis() + 60000;
  desktop_invalidate();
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
static bool load_page(void) {
  webview_extent(wc->desired_width,wc->desired_height,&wc->desired_width,&wc->desired_height);
  return command(WEB_LANG, 0, 0, wc->language) &&
         command(WEB_SCRIPT, 0, 0, wc->javascript) &&
         command(WEB_LOAD, wc->desired_width, wc->desired_height, wc->document);
}
void webview_set_reduced_motion(bool reduced) {
  if (reduced_motion == reduced) return;
  reduced_motion = reduced;
  struct WebClient *saved=wc;
  for (wc=clients; wc<clients+CONTENT_LIMIT; ++wc)
    if (wc->allow_reduced_motion) command(WEB_REDUCED_MOTION,reduced,0,NULL);
  wc=saved;
}
void webview_set_theme(unsigned preset) {
  if (preset >= THEME_PRESET_COUNT || preset == web_theme) return;
  web_theme = preset;
  struct WebClient *saved=wc;
  for (wc=clients; wc<clients+CONTENT_LIMIT; ++wc)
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
  wc->document = strdup(html);
  wc->javascript = strdup(script);
  if (!wc->document || !wc->javascript) { webview_close(); return false; }
  snprintf(wc->language, sizeof wc->language, "%s", locale);
  if (wc->ready)
    wc->opened = hal.millis();
  return !wc->ready || load_page();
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
void webview_tap(unsigned x, unsigned y) { command(WEB_TAP, x, y, NULL); }
void webview_hover(int x,int y) {
  if (!wc->allow_hover || !wc->attached || !wc->front || (x == wc->hover_x && y == wc->hover_y)) return;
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
  *w = wc->frame_width;
  *h = wc->frame_height;
  return wc->front;
}
struct WebPixelSpan webview_frame_damage(void) { return wc->frame_damage; }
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
/* 完整原始畫格與分段解碼後的色段共用相同的像素邊界。
   尺寸不同時沿用整層重繪，即使像素總數未變。 */
static bool full_frame_changed(void) {
  if (!wc->front || wc->header.x != wc->frame_width || wc->header.y != wc->frame_height)
    return true;
  struct WebPixelSpan span = web_changed_pixels(wc->front, wc->back, wc->frame_width * wc->frame_height);
  if (!span.count) return false;
  wc->frame_damage = span;
  return true;
}
/* 兩份編碼合計最多半張像素畫布。高密度色段仍以 16 KiB 分段展開。 */
static bool compact_frame(void) {
  return (wc->header.type & WEB_RLE_FLAG) && wc->header.bytes <= wc->header.x * wc->header.y;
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
    // 只裁切兩端，讓中間的色段沿用連續寫入。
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
  // 從原始畫格轉成色段時沒有舊色段表，仍須核對已有的像素。
  const struct WebPixelSpan damage={start,length};
  for (unsigned i=0; i<words; i+=2) {
    unsigned n=runs[i];
    uint32_t color=runs[i+1];
    if (!*changed) {
      uint32_t different=0;
      for (unsigned j=0; j<n; ++j) different|=wc->front[start+j]^color;
      *changed=different!=0;
    }
    if (*changed)
      for (unsigned j=0; j<n; ++j) wc->front[start+j]=color;
    start+=n;
  }
  if (*changed) wc->frame_damage=damage;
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
  wc->back_bytes = wc->last_run_capacity * sizeof *wc->last_runs;
  wc->last_runs = wc->back;
  wc->last_run_words = wc->last_run_capacity = words;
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
    uint32_t *next = realloc(wc->last_runs, words * sizeof *wc->last_runs);
    if (!next)
      return false;
    wc->last_runs = next;
    wc->last_run_capacity = words;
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
  *changed = count && !same_pixels(wc->front + start, wc->back + 1, count);
  if (*changed) {
    memcpy(wc->front + start, wc->back + 1, (size_t)count * sizeof *wc->front);
    wc->frame_damage = (struct WebPixelSpan){start,count};
  }
  return true;
}

bool webview_poll_frame(void) {
  wc->frame_damage = (struct WebPixelSpan){0};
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
  if ((!wc->ready || (wc->attached && !wc->front && !wc->dma_active)) && hal.millis() - wc->opened > 600000) {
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
                                        WEB_EDITOR_SUPPORT | WEB_EDITOR_OPEN_SUPPORT | WEB_POINTER_HOVER_SUPPORT | WEB_DROP_TEXT_SUPPORT);
        wc->allow_drop_text = (features & WEB_DROP_TEXT_SUPPORT) != 0;
        wc->allow_delta = (features & WEB_RLE_SUPPORT) && (wc->header.x & WEB_RLE_DELTA_SUPPORT);
        wc->allow_raw_delta = (features & WEB_RAW_DELTA_SUPPORT) != 0;
        wc->allow_raw_spans = wc->allow_raw_delta && (wc->header.x & WEB_RAW_SPANS_SUPPORT);
        if (wc->allow_raw_spans)
          features |= WEB_RAW_SPANS_SUPPORT;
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
        wc->native_size = (wc->header.x & WEB_NATIVE_SIZE_SUPPORT) != 0;
        wc->allow_dma = (wc->header.x & WEB_DMA_SUPPORT) != 0;
        if (wc->allow_reduced_motion && !command(WEB_REDUCED_MOTION,reduced_motion,0,NULL))
          return false;
        if (wc->allow_theme && !command(WEB_THEME,web_theme,0,NULL)) return false;
        if (wc->allow_delta)
          features |= WEB_RLE_DELTA_SUPPORT;
        if (features && !command(WEB_FEATURES, features,
                                 (features & WEB_DIRECT_LOAD) && !wc->attached, NULL))
          return false;
        update_dma_mode();
        if (wc->attached && !load_page())
          return false;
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
      bool raw_delta = raw_spans || (wc->header.type & WEB_RAW_DELTA_FLAG);
      if (!web_valid_frame(&wc->header) || ((wc->header.type & WEB_RLE_DELTA_FLAG) && !wc->allow_delta) ||
          (raw_spans && !wc->allow_raw_spans) ||
          (raw_delta && (!wc->allow_raw_delta || !wc->raw_base ||
                         wc->header.x != wc->frame_width || wc->header.y != wc->frame_height))) {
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
      if (size != wc->back_bytes) {
        uint32_t *next = realloc(wc->back, size);
        if (!next) {
          failure();
          return false;
        }
        wc->back = next;
        wc->back_bytes = size;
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
          webview_fallback_dma();
          return false;
        }
        if (!wc->dma_active) fprintf(stderr,"WebView 畫格已由 Vulkan 匯入\n");
        wc->dma_active = true;
        wc->frame_width = wc->header.x;
        wc->frame_height = wc->header.y;
        wc->raw_base = false;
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
      if (wc->header.type & WEB_RAW_SPANS_FLAG) {
        struct WebPixelSpan extent;
        enum WebSpansResult result = web_apply_raw_spans(wc->front, wc->frame_width * wc->frame_height,
                                                        wc->back, wc->header.bytes / sizeof *wc->back, &extent);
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
          wc->back_bytes = (size_t)wc->frame_width * wc->frame_height * sizeof *wc->back;
        }
      }
      if (wc->dma_active) changed = true;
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
