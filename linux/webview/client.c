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
static int channel = -1;
static pid_t child = -1;
/* 每次啟動前預留回收位置，快速切換時也不必在桌面執行緒等待子程序。 */
enum { RETIRE_LIMIT = 8, RETIRE_GRACE_MS = 750 };
static struct RetiringWorker { pid_t pid; uint64_t deadline; } retiring[RETIRE_LIMIT];
static unsigned retiring_count;
enum { OUTPUT_LIMIT = WEB_MAX_DOCUMENT + WEB_MAX_SCRIPT + 1024, WEB_RETAIN_BYTES = 64 * 1024, WEB_SCRATCH_IDLE_MS = 2000 };
static uint8_t *output;
static size_t output_start, output_end, output_capacity;
static uint32_t *front, *back;
static struct WebPixelSpan frame_damage;
static size_t back_bytes;
static uint64_t back_deadline;
static uint32_t *last_runs;
static unsigned last_run_words, last_run_capacity;
static struct WebPacket header;
static struct DmaFrame dma_frame;
static int dma_fd = -1;
static bool native_size, allow_dma, dma_requested, dma_refused, dma_active;
static bool (*dma_import)(const struct DmaFrame *,int);
static size_t offset;
static char game_input[WEB_GAME_LIMIT+1], game_request[WEB_GAME_LIMIT+1];
static bool game_request_ready;
static char *editor_input, *editor_request;
static unsigned editor_request_id;
static bool allow_editor, allow_editor_open, allow_slides, allow_jump, allow_range, allow_slide_pointer;
static uint8_t partial_run[2 * sizeof(uint32_t)];
static uint32_t decoded_pixels;
static unsigned frame_width, frame_height, desired_width, desired_height;
static bool failed;
static bool ready, attached, allow_delta, allow_raw_delta, allow_raw_spans, raw_base;
static bool allow_control_key, allow_hover, allow_reduced_motion;
static bool reduced_motion;
static bool allow_theme;
static unsigned web_theme = THEME_CLASSIC;
static int hover_x = -1, hover_y = -1;
static bool frames_visible = true, frame_ack_pending;
static uint64_t next_warm;
static bool prewarm_enabled, defer_prewarm;
void webview_desktop_ready(void) {
  prewarm_enabled = access("/etc/agenticos/webview-prewarm", F_OK) == 0;
}
static char document[WEB_MAX_DOCUMENT + 1], javascript[WEB_MAX_SCRIPT + 1],
    language[16];
static uint64_t opened;

static void release_back(void) {
  free(back);
  back = NULL;
  back_bytes = 0;
}

unsigned webview_idle_wait(uint64_t now, unsigned wait_ms) {
  for (unsigned i = 0; i < retiring_count; ++i) {
    uint64_t deadline = retiring[i].deadline;
    uint64_t delay = deadline == UINT64_MAX ? 80 : deadline > now ? deadline - now : 0;
    if (delay < wait_ms) wait_ms = (unsigned)delay;
  }
  /* 完整表頭之後，暫存正在接收或解碼該畫格。 */
  if (back_bytes <= WEB_RETAIN_BYTES || offset >= sizeof header)
    return wait_ms;
  if (now >= back_deadline) {
    release_back();
    return wait_ms;
  }
  uint64_t remaining = back_deadline - now;
  return remaining < wait_ms ? (unsigned)remaining : wait_ms;
}
static void reap_retiring(void) {
  if (!retiring_count) return;
  uint64_t now = hal.millis();
  for (unsigned i = 0; i < retiring_count;) {
    struct RetiringWorker *worker = &retiring[i];
    pid_t result = waitpid(worker->pid, NULL, WNOHANG);
    if (result > 0 || (result < 0 && errno == ECHILD)) {
      *worker = retiring[--retiring_count];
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
  frame_damage = (struct WebPixelSpan){0};
  if (dma_fd >= 0) close(dma_fd);
  dma_fd = -1;
  native_size = false;
  allow_dma = dma_requested = dma_refused = dma_active = false;
  if (channel >= 0) {
    close(channel);
    channel = -1;
  }
  if (child > 0) {
    // 通道關閉會通知引擎結束，讓啟動器先回收原生 WebView 的暫存目錄。
    retiring[retiring_count++] = (struct RetiringWorker){child, hal.millis() + RETIRE_GRACE_MS};
    child = -1;
    reap_retiring();
  }
  release_back();
  free(last_runs);
  last_runs = NULL;
  last_run_words = last_run_capacity = 0;
  free(output);
  output = NULL;
  output_start = output_end = output_capacity = 0;
  free(editor_input);
  free(editor_request);
  editor_input = editor_request = NULL;
  offset = 0;
  game_request_ready = false;
  ready = false;
  allow_delta = false;
  allow_control_key = allow_hover = allow_reduced_motion = false;
  allow_theme = false;
  hover_x = hover_y = -1;
  allow_editor = allow_editor_open = allow_slides = allow_jump = allow_range = allow_slide_pointer = false;
  allow_raw_delta = allow_raw_spans = raw_base = false;
  frame_ack_pending = false;
}
void webview_close(void) {
  disconnect();
  free(front);
  front = NULL;
  frame_width = frame_height = 0;
  failed = attached = false;
  next_warm = hal.millis() + 2000;
  opened = 0;
}
void webview_defer_prewarm(bool defer) {
  defer_prewarm=defer;
  if(defer && !attached && channel>=0) webview_close();
}
bool webview_failed(void) { return failed; }
bool webview_ready(void) { return ready; }
void webview_set_visible(bool visible) { frames_visible = visible; }
int webview_descriptor(void) { return channel; }
short webview_events(void) {
  return POLLIN | (output_start < output_end ? POLLOUT : 0);
}
static void failure(void) {
  disconnect();
  failed = true;
  next_warm = hal.millis() + 60000;
  desktop_invalidate();
}
/* 客體忙碌時保留尚未送出的資料，繼續處理桌面事件。 */
static bool flush_output(void) {
  if (output_start == output_end)
    return true;
  ssize_t sent;
  do {
    sent = send(channel, output + output_start, output_end - output_start,
                MSG_DONTWAIT | MSG_NOSIGNAL);
  } while (sent < 0 && errno == EINTR);
  if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
    return true;
  if (sent <= 0) {
    failure();
    return false;
  }
  output_start += (size_t)sent;
  if (output_start == output_end) {
    output_start = output_end = 0;
    if (output_capacity > OUTPUT_LIMIT) {
      free(output);
      output = NULL;
      output_capacity = 0;
    }
  }
  return true;
}
static bool command(unsigned kind, unsigned x, unsigned y, const char *data) {
  if (channel < 0 || !ready)
    return false;
  size_t bytes = data ? strlen(data) : 0;
  if (bytes > web_command_limit(kind))
    return false;
  struct WebPacket packet = {kind, x, y, (unsigned)bytes};
  size_t total = sizeof packet + bytes, sent = 0;
  if (output_start == output_end) {
    struct iovec parts[] = {{&packet, sizeof packet}, {(void *)data, bytes}};
    struct msghdr msg = {.msg_iov = parts, .msg_iovlen = bytes ? 2 : 1};
    ssize_t n;
    do {
      n = sendmsg(channel, &msg, MSG_DONTWAIT | MSG_NOSIGNAL);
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
  size_t remaining = total - sent, queued = output_end - output_start;
  size_t needed = remaining + queued;
  size_t limit = output_capacity > OUTPUT_LIMIT ? output_capacity : OUTPUT_LIMIT;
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
  if (remaining > output_capacity - output_end && output_start) {
    memmove(output, output + output_start, queued);
    output_start = 0;
    output_end = queued;
  }
  if (remaining > output_capacity - output_end) {
    uint8_t *next = realloc(output,limit);
    if (!next) {
      failure();
      return false;
    }
    output = next;
    output_capacity = limit;
  }
  if (sent < sizeof packet) {
    size_t header_bytes = sizeof packet - sent;
    memcpy(output + output_end, (const uint8_t *)&packet + sent, header_bytes);
    output_end += header_bytes;
    sent = sizeof packet;
  }
  size_t skip = sent - sizeof packet;
  if (bytes > skip) {
    memcpy(output + output_end, data + skip, bytes - skip);
    output_end += bytes - skip;
  }
  return true;
}
static char render_node_env[64];
static gid_t nvidia_render_group;
static void update_dma_mode(void) {
  bool enable = dma_import && !dma_refused;
  if (allow_dma && enable != dma_requested && command(WEB_DMA_MODE,enable,0,NULL))
    dma_requested = enable;
}
void webview_set_dma_import(bool (*import)(const struct DmaFrame *,int)) {
  if (dma_import == import) return;
  dma_import = import;
  dma_refused = false;
  update_dma_mode();
}
bool webview_dma_extent(unsigned *w,unsigned *h) {
  if (!dma_active) return false;
  *w = frame_width;
  *h = frame_height;
  return true;
}
void webview_fallback_dma(void) {
  dma_refused = true;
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
  if (retiring_count == RETIRE_LIMIT) {
    failed = true;
    return false;
  }
  int s[2];
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, s)) {
    failed = true;
    return false;
  }
  child = fork();
  if (!child) {
    close(s[0]);
    run(s[1]);
  }
  close(s[1]);
  channel = s[0];
  if (child < 0) {
    failure();
    return false;
  }
  opened = hal.millis();
  failed = false;
  return true;
}
// 握手前保留視窗尺寸，舊引擎在首次載入前才套用較小的畫格上限。
void webview_extent(unsigned w,unsigned h,unsigned *fw,unsigned *fh) {
  unsigned budget = !ready || native_size ? WEB_MAX_PIXELS : WEB_LEGACY_PIXELS;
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
  webview_extent(desired_width,desired_height,&desired_width,&desired_height);
  return command(WEB_LANG, 0, 0, language) &&
         command(WEB_SCRIPT, 0, 0, javascript) &&
         command(WEB_LOAD, desired_width, desired_height, document);
}
void webview_set_reduced_motion(bool reduced) {
  if (reduced_motion == reduced) return;
  reduced_motion = reduced;
  if (allow_reduced_motion) command(WEB_REDUCED_MOTION,reduced,0,NULL);
}
void webview_set_theme(unsigned preset) {
  if (preset >= THEME_PRESET_COUNT || preset == web_theme) return;
  web_theme = preset;
  if (allow_theme) command(WEB_THEME,preset,0,NULL);
}
bool webview_open(const char *html, const char *script, const char *locale,
                  unsigned w, unsigned h) {
  if (!web_size(w, h) || strlen(html) > WEB_MAX_DOCUMENT || strlen(script) > WEB_MAX_SCRIPT)
    return false;
  if (attached)
    webview_close();
  attached = true;
  if (channel < 0 && !launch())
    return false;
  desired_width = w;
  desired_height = h;
  snprintf(document, sizeof document, "%s", html);
  snprintf(javascript, sizeof javascript, "%s", script);
  snprintf(language, sizeof language, "%s", locale);
  if (ready)
    opened = hal.millis();
  return !ready || load_page();
}
void webview_resize(unsigned w, unsigned h) {
  if (web_size(w, h) && (w != desired_width || h != desired_height)) {
    desired_width = w;
    desired_height = h;
    command(WEB_RESIZE, w, h, NULL);
  }
}
/* 調整視窗時，等前一次要求的尺寸完成畫格再送下一次。 */
void webview_resize_after_frame(unsigned w, unsigned h) {
  if (frame_width == desired_width && frame_height == desired_height)
    webview_resize(w, h);
}
void webview_tap(unsigned x, unsigned y) { command(WEB_TAP, x, y, NULL); }
void webview_hover(int x,int y) {
  if (!allow_hover || !attached || !front || (x == hover_x && y == hover_y)) return;
  if (command(WEB_POINTER_HOVER,(unsigned)x,(unsigned)y,NULL)) {
    hover_x = x;
    hover_y = y;
  }
}
void webview_key(unsigned code, unsigned symbol, bool down) {
  if ((code & WEB_KEY_CONTROL) && !allow_control_key) return;
  if (!allow_editor) code &= ~WEB_KEY_SHIFT;
  command(down ? WEB_KEY_DOWN : WEB_KEY_UP, code, symbol, NULL);
}
const char *webview_game_request(void) {
  if (!game_request_ready) return NULL;
  game_request_ready = false;
  return game_request;
}
void webview_game_reply(const char *reply) {
  if (attached) command(WEB_GAME_REPLY,0,0,reply);
}
bool webview_editor_supported(void) { return allow_editor && attached && !failed; }
char *webview_editor_request(unsigned *id) {
  char *request = editor_request;
  editor_request = NULL;
  *id = editor_request_id;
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
  if (!allow_slides || !webview_editor_supported()) return false;
  if (allow_jump && !strncmp(action,"goto:",5)) {
    const char *p=action+5;
    unsigned page=slide_page(&p);
    return page && !*p && command(WEB_SLIDE_ACTION,UINT32_MAX,page,NULL);
  }
  if (allow_range && !strncmp(action,"range:",6)) {
    const char *p=action+6;
    unsigned first=slide_page(&p);
    if (!first || *p++!=':') return false;
    unsigned last=slide_page(&p);
    return last>=first && !*p && command(WEB_SLIDE_RANGE,first,last,NULL);
  }
  if (!allow_slide_pointer && (!strcmp(action,"white") || !strcmp(action,"laser") ||
                               !strcmp(action,"pointer"))) return false;
  for (unsigned i=0; web_slide_action(i); ++i)
    if (!strcmp(action,web_slide_action(i))) return command(WEB_SLIDE_ACTION,i,0,NULL);
  return false;
}
bool webview_editor_notify_open(void) {
  return allow_editor_open && webview_editor_supported() && command(WEB_EDITOR_OPEN,0,0,NULL);
}
void webview_editor_pointer(unsigned kind,unsigned x,unsigned y) {
  if (webview_editor_supported()) command(kind,x,y,NULL);
}
const uint32_t *webview_pixels(unsigned *w, unsigned *h) {
  *w = frame_width;
  *h = frame_height;
  return front;
}
struct WebPixelSpan webview_frame_damage(void) { return frame_damage; }
/* 封包可在任意位元組斷開。已完整收到的色段直接寫入尚未顯示的畫格。 */
static ssize_t receive_runs(size_t have) {
  uint32_t runs[4096];
  uint8_t *bytes = (uint8_t *)runs;
  size_t partial = have % sizeof partial_run;
  memcpy(bytes, partial_run, partial);
  size_t limit = sizeof runs - partial;
  size_t need = header.bytes - have;
  ssize_t got = recv(channel, bytes + partial, need < limit ? need : limit, MSG_DONTWAIT);
  if (got <= 0)
    return got;
  size_t total = partial + (size_t)got;
  size_t trailing = total % sizeof partial_run;
  size_t complete = total - trailing;
  if (!web_append_runs(back, header.x * header.y, &decoded_pixels, runs,
                       (uint32_t)(complete / sizeof *runs)))
    return 0;
  memcpy(partial_run, bytes + complete, trailing);
  return got;
}
static bool same_frame(void) {
  /* 文字游標、按鈕和動畫通常連續更新同一區，先核對上次變色的位置。 */
  static unsigned last_difference;
  if (!front || header.x != frame_width || header.y != frame_height)
    return false;
  unsigned count = frame_width * frame_height, first = 0;
  if (last_difference < count && front[last_difference] != back[last_difference])
    return false;
  while (count - first >= 64 && same_pixels(front + first, back + first, 64))
    first += 64;
  while (first < count && front[first] == back[first])
    first++;
  if (first == count)
    return true;
  last_difference = first;
  return false;
}
/* 兩份編碼合計最多半張像素畫布。高密度色段仍以 16 KiB 分段展開。 */
static bool compact_frame(void) {
  return (header.type & WEB_RLE_FLAG) && header.bytes <= header.x * header.y;
}
static bool valid_runs(const uint32_t *runs, unsigned words, unsigned pixels) {
  for (unsigned i = 0; i < words; i += 2) {
    if (!runs[i] || runs[i] > pixels)
      return false;
    pixels -= runs[i];
  }
  return !pixels;
}
static void paint_runs(const uint32_t *runs, unsigned words, unsigned start, bool *changed) {
  for (unsigned i = 0; i < words; i += 2) {
    unsigned n = runs[i];
    uint32_t color = runs[i + 1];
    if (!*changed) {
      uint32_t different = 0;
      for (unsigned j = 0; j < n; j++)
        different |= front[start + j] ^ color;
      *changed = different != 0;
    }
    if (*changed)
      for (unsigned j = 0; j < n; j++)
        front[start + j] = color;
    start += n;
  }
}
/* 收齊的封包先驗證，再修改可見畫布。相同的首尾色段已由前一幀驗過。 */
static bool apply_compact_frame(unsigned words, bool *changed) {
  unsigned count = header.x * header.y;
  unsigned begin = 0, end = words, left = 0, right = count;
  bool same_size = front && header.x == frame_width && header.y == frame_height;
  *changed = !same_size;
  if (same_size && last_runs) {
    if (words == last_run_words && same_pixels(back, last_runs, words))
      return true;
    unsigned old_end = last_run_words;
    while (begin < end && begin < old_end && back[begin] == last_runs[begin] &&
           back[begin + 1] == last_runs[begin + 1]) {
      left += back[begin];
      begin += 2;
    }
    while (end > begin && old_end > begin && back[end - 2] == last_runs[old_end - 2] &&
           back[end - 1] == last_runs[old_end - 1]) {
      right -= back[end - 2];
      end -= 2;
      old_end -= 2;
    }
  }
  if (!valid_runs(back + begin, end - begin, right - left))
    return false;
  if (!same_size) {
    uint32_t *next = realloc(front, count * sizeof *front);
    if (!next)
      return false;
    front = next;
  }
  paint_runs(back + begin, end - begin, left, changed);
  if (same_size && *changed) frame_damage = (struct WebPixelSpan){left,right-left};
  uint32_t *old = last_runs;
  back_bytes = last_run_capacity * sizeof *last_runs;
  last_runs = back;
  last_run_words = last_run_capacity = words;
  back = old;
  return true;
}

static unsigned run_pixels(const uint32_t *runs, unsigned words) {
  unsigned pixels = 0;
  for (unsigned i = 0; i < words; i += 2)
    pixels += runs[i];
  return pixels;
}

static bool apply_delta_frame(bool *changed) {
  if (!last_runs || header.x != frame_width || header.y != frame_height)
    return false;
  struct WebRunDelta part = {back[0], back[1]};
  unsigned replacement = header.bytes / sizeof *back - WEB_RLE_DELTA_HEADER;
  unsigned words = web_delta_words(part, last_run_words, replacement,
                                   web_delta_limit(header.x, header.y) / sizeof *back);
  if (!words)
    return false;
  /* 保留整張前一幀的封包連畫素都無需修改，照常回覆 ACK。 */
  *changed = false;
  if (part.prefix + part.suffix == last_run_words && !replacement)
    return true;

  /* 前一幀的色段已驗證。只累計最短的兩段，第三段可由總像素推算。 */
  unsigned total = frame_width * frame_height;
  unsigned old_end = last_run_words - part.suffix;
  unsigned removed = old_end - part.prefix;
  unsigned left, length;
  if (part.prefix <= part.suffix) {
    left = run_pixels(last_runs, part.prefix);
    length = removed < part.suffix
                 ? run_pixels(last_runs + part.prefix, removed)
                 : total - left - run_pixels(last_runs + old_end, part.suffix);
  } else {
    unsigned right = total - run_pixels(last_runs + old_end, part.suffix);
    left = part.prefix < removed ? run_pixels(last_runs, part.prefix)
                                 : right - run_pixels(last_runs + part.prefix, removed);
    length = right - left;
  }
  const uint32_t *runs = back + WEB_RLE_DELTA_HEADER;
  if (!valid_runs(runs, replacement, length))
    return false;
  if (words > last_run_capacity) {
    uint32_t *next = realloc(last_runs, words * sizeof *last_runs);
    if (!next)
      return false;
    last_runs = next;
    last_run_capacity = words;
  }
  if (part.suffix && part.prefix + replacement != old_end)
    memmove(last_runs + part.prefix + replacement, last_runs + old_end,
            part.suffix * sizeof *last_runs);
  memcpy(last_runs + part.prefix, runs, replacement * sizeof *last_runs);
  last_run_words = words;
  paint_runs(runs, replacement, left, changed);
  if (*changed) frame_damage = (struct WebPixelSpan){left,length};
  return true;
}

static bool apply_raw_delta(bool *changed) {
  unsigned start = back[0];
  unsigned total = frame_width * frame_height;
  unsigned count = header.bytes / sizeof *back - 1;
  if (start > total || count > total - start)
    return false;
  *changed = count && !same_pixels(front + start, back + 1, count);
  if (*changed) {
    memcpy(front + start, back + 1, (size_t)count * sizeof *front);
    frame_damage = (struct WebPixelSpan){start,count};
  }
  return true;
}

bool webview_poll_frame(void) {
  frame_damage = (struct WebPixelSpan){0};
  reap_retiring();
  if (channel < 0) {
    if (!prewarm_enabled || defer_prewarm || attached)
      return false;
    uint64_t t = hal.millis();
    if (t < next_warm)
      return false;
    next_warm = t + 60000;
    if (access("/var/lib/agenticos-dev/webview-vm/start", X_OK) ||
        memory_pages(true) < (1024u * 1024u / 4u) || !launch())
      return false;
  }
  if ((!ready || (attached && !front && !dma_active)) && hal.millis() - opened > 600000) {
    failure();
    return false;
  }
  if (!flush_output())
    return false;
  if (frames_visible && frame_ack_pending) {
    if (!command(WEB_ACK, 0, 0, NULL))
      return false;
    frame_ack_pending = false;
  }
  for (unsigned i = 0; i < 24; i++) {
    bool reading_header = offset < sizeof header;
    size_t have = reading_header ? offset : offset - sizeof header;
    ssize_t n;
    if (reading_header)
      n = dma_recv_fd(channel,(uint8_t *)&header+have,sizeof header-have,MSG_DONTWAIT,&dma_fd);
    else if (header.type == WEB_FRAME_FD)
      n = recv(channel,(uint8_t *)&dma_frame+have,sizeof dma_frame-have,MSG_DONTWAIT);
    else if (header.type == WEB_GAME_REQUEST)
      n = recv(channel, game_input + have, header.bytes - have, MSG_DONTWAIT);
    else if (header.type == WEB_EDITOR_REQUEST)
      n = recv(channel, editor_input + have, header.bytes - have, MSG_DONTWAIT);
    else if ((header.type & WEB_RLE_FLAG) && !compact_frame())
      n = receive_runs(have);
    else
      n = recv(channel, (uint8_t *)back + have, header.bytes - have, MSG_DONTWAIT);
    if (n < 0 && errno == EINTR)
      continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
      return false;
    if (n <= 0) {
      failure();
      return false;
    }
    offset += (size_t)n;
    if (reading_header && offset == sizeof header) {
      if (header.type == WEB_FRAME_FD) {
        if (ready && allow_dma && attached && dma_fd >= 0 && header.bytes == sizeof dma_frame &&
            web_size(header.x,header.y)) continue;
        failure();
        return false;
      }
      if (dma_fd >= 0) {
        failure();
        return false;
      }
      if (header.type == WEB_READY && !header.bytes && !ready) {
        offset = 0;
        ready = true;
        opened = hal.millis();
        unsigned features = header.x & (WEB_RLE_SUPPORT | WEB_DIRECT_LOAD | WEB_RAW_DELTA_SUPPORT |
                                        WEB_EDITOR_SUPPORT | WEB_EDITOR_OPEN_SUPPORT | WEB_POINTER_HOVER_SUPPORT);
        allow_delta = (features & WEB_RLE_SUPPORT) && (header.x & WEB_RLE_DELTA_SUPPORT);
        allow_raw_delta = (features & WEB_RAW_DELTA_SUPPORT) != 0;
        allow_raw_spans = allow_raw_delta && (header.x & WEB_RAW_SPANS_SUPPORT);
        if (allow_raw_spans)
          features |= WEB_RAW_SPANS_SUPPORT;
        allow_control_key = (header.x & WEB_KEY_CONTROL_SUPPORT) != 0;
        allow_editor = (features & WEB_EDITOR_SUPPORT) != 0;
        allow_slides = allow_editor && (header.x & WEB_SLIDE_SUPPORT);
        allow_slide_pointer = allow_slides && (header.x & WEB_SLIDE_POINTER_SUPPORT);
        allow_range = allow_slides && (header.x & WEB_SLIDE_RANGE_SUPPORT);
        allow_jump = allow_slides && (header.x & WEB_SLIDE_JUMP_SUPPORT);
        allow_editor_open = allow_editor && (features & WEB_EDITOR_OPEN_SUPPORT);
        allow_hover = (features & WEB_POINTER_HOVER_SUPPORT) != 0;
        allow_reduced_motion = (header.x & WEB_REDUCED_MOTION_SUPPORT) != 0;
        allow_theme = (header.x & WEB_THEME_SUPPORT) != 0;
        native_size = (header.x & WEB_NATIVE_SIZE_SUPPORT) != 0;
        allow_dma = (header.x & WEB_DMA_SUPPORT) != 0;
        if (allow_reduced_motion && !command(WEB_REDUCED_MOTION,reduced_motion,0,NULL))
          return false;
        if (allow_theme && !command(WEB_THEME,web_theme,0,NULL)) return false;
        if (allow_delta)
          features |= WEB_RLE_DELTA_SUPPORT;
        if (features && !command(WEB_FEATURES, features,
                                 (features & WEB_DIRECT_LOAD) && !attached, NULL))
          return false;
        update_dma_mode();
        if (attached && !load_page())
          return false;
        continue;
      }
      if (header.type == WEB_GAME_REQUEST && ready && attached && header.bytes > 0 && header.bytes <= WEB_GAME_LIMIT)
        continue;
      if (header.type == WEB_EDITOR_REQUEST && webview_editor_supported() &&
          header.x && !header.y && header.bytes && header.bytes <= WEB_EDITOR_FILE_LIMIT+128 &&
          !editor_input && !editor_request) {
        editor_input = malloc((size_t)header.bytes+1);
        if (editor_input) continue;
      }
      bool raw_spans = (header.type & WEB_RAW_SPANS_FLAG) != 0;
      bool raw_delta = raw_spans || (header.type & WEB_RAW_DELTA_FLAG);
      if (!web_valid_frame(&header) || ((header.type & WEB_RLE_DELTA_FLAG) && !allow_delta) ||
          (raw_spans && !allow_raw_spans) ||
          (raw_delta && (!allow_raw_delta || !raw_base ||
                         header.x != frame_width || header.y != frame_height))) {
        failure();
        return false;
      }
      bool compact = compact_frame();
      size_t size = compact || raw_delta ? header.bytes : header.x * header.y * sizeof *back;
      if (!compact || header.x != frame_width || header.y != frame_height) {
        free(last_runs);
        last_runs = NULL;
        last_run_words = last_run_capacity = 0;
      }
      if (size != back_bytes) {
        uint32_t *next = realloc(back, size);
        if (!next) {
          failure();
          return false;
        }
        back = next;
        back_bytes = size;
      }
      decoded_pixels = 0;
    } else if (!reading_header && offset == sizeof header + header.bytes) {
      if (header.type == WEB_FRAME_FD) {
        int fd = dma_fd;
        dma_fd = -1;
        offset = 0;
        bool ok = dma_requested && dma_import && header.x == dma_frame.width && header.y == dma_frame.height &&
                  dma_frame_valid(&dma_frame) && dma_import(&dma_frame,fd);
        close(fd);
        if (!ok) {
          webview_fallback_dma();
          return false;
        }
        if (!dma_active) fprintf(stderr,"WebView 畫格已由 Vulkan 匯入\n");
        dma_active = true;
        frame_width = header.x;
        frame_height = header.y;
        raw_base = false;
        free(front);
        front = NULL;
        release_back();
        free(last_runs);
        last_runs = NULL;
        last_run_words = last_run_capacity = 0;
        if (!frames_visible) frame_ack_pending = true;
        else if (!command(WEB_ACK,0,0,NULL)) return false;
        return true;
      }
      if (header.type == WEB_EDITOR_REQUEST) {
        if (memchr(editor_input,0,header.bytes)) { failure(); return false; }
        editor_input[header.bytes] = 0;
        editor_request = editor_input;
        editor_input = NULL;
        editor_request_id = header.x;
        offset = 0;
        return false;
      }
      if (header.type == WEB_GAME_REQUEST) {
        memcpy(game_request,game_input,header.bytes);
        game_request[header.bytes] = 0;
        game_request_ready = true;
        offset = 0;
        return false;
      }
      bool changed;
      if (header.type & WEB_RAW_SPANS_FLAG) {
        struct WebPixelSpan extent;
        enum WebSpansResult result = web_apply_raw_spans(front, frame_width * frame_height,
                                                        back, header.bytes / sizeof *back, &extent);
        if (result == WEB_SPANS_INVALID) {
          failure();
          return false;
        }
        changed = result == WEB_SPANS_CHANGED;
        if (changed) frame_damage = extent;
      } else if (header.type & WEB_RAW_DELTA_FLAG) {
        if (!apply_raw_delta(&changed)) {
          failure();
          return false;
        }
      } else if (compact_frame()) {
        bool applied = header.type & WEB_RLE_DELTA_FLAG
                           ? apply_delta_frame(&changed)
                           : apply_compact_frame(header.bytes / sizeof *back, &changed);
        if (!applied) {
          failure();
          return false;
        }
      } else {
        if ((header.type & WEB_RLE_FLAG) && decoded_pixels != header.x * header.y) {
          failure();
          return false;
        }
        changed = !same_frame();
        if (changed) {
          uint32_t *old = front;
          front = back;
          back = old;
          back_bytes = (size_t)frame_width * frame_height * sizeof *back;
        }
      }
      if (dma_active) changed = true;
      dma_active = false;
      if (changed) {
        frame_width = header.x;
        frame_height = header.y;
      }
      raw_base = (header.type & WEB_RLE_FLAG) == 0;
      offset = 0;
      if (back_bytes > WEB_RETAIN_BYTES)
        back_deadline = hal.millis() + WEB_SCRATCH_IDLE_MS;
      /* 隱藏時留住已完成的畫布。引擎等 ACK 期間只保留最新待送畫格。 */
      if (!frames_visible)
        frame_ack_pending = true;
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
