#define _GNU_SOURCE
#include "client.h"
#include "clipboard-wire.h"
#include "image-clipboard.h"
#include "../ui/activity.h"
#include "../apps/app-view.h"
#include "../audio/audio-spatial.h"
#include "../files/file-picker.h"
#include "../files/files-view.h"
#include "../graphics/damage.h"
#include "../graphics/idle-canvas.h"
#include "../graphics/pixels.h"
#include "../ui/controls.h"
#include "../input/keyboard.h"
#include "../input/navigation-keys.h"
#include "../monitor/monitor-view.h"
#include "../shell/power.h"
#include "../ui/surface.h"
#include "../webview/client.h"
#include "../shell/windows.h"
#include "strings.h"
#include "tiles.h"
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <pwd.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* 私有 RFB 3.8 連線，僅在本機程序的 socketpair 上交換畫面、輸入和剪貼簿。 */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t reader, writer;
static int linkfd = -1;
static int url_fd = -1;
enum { BROWSER_URL_QUEUE = 16384, BROWSER_URL_FD = 5 };
enum { BROWSER_DOWNLOAD_FD = 6, BROWSER_IMAGE_FD = 7, BROWSER_AUDIO_FD = 8 };
static const char download_helper[] = "/usr/local/libexec/agenticos-chrome-downloads";
static int download_fd = -1;
static struct {
  int output;
  pid_t worker;
  uint64_t notice_until;
  unsigned notice;
  bool abandoned, uploading, can_upload;
} file_transfer = {.output=-1};
static char url_queue[BROWSER_URL_QUEUE];
static size_t url_start, url_end;
static struct {
  char line[BROWSER_URL_LIMIT+1];
  size_t used;
  bool drop;
} mail_link;
static int update_fd = -1;
static int outgoing[2] = {-1, -1};
static pid_t child;
static pid_t audio_worker;
static uint64_t close_time, opened;
static bool closing, reopen;
static enum BrowserService streaming, reopen_streaming;
static bool joined = true, writer_running, failed, changed, shift, control_down;
static unsigned key_modifiers;
static bool first_content;
/* 換尺寸期間保留最後已公布的畫布，接收端只寫新畫布。 */
static struct BrowserFrame { uint32_t *data; unsigned w,h; } previous_frame;
static void release_previous_frame(void) {
  free(previous_frame.data);
  previous_frame = (struct BrowserFrame){0};
}
/* 接收與桌面執行緒在既有鎖內更新，避免每個矩形都呼叫計時器。 */
static struct BrowserCounters {
  uint64_t session, batches, rectangles, pixels, redraws;
} counters;
static bool refresh_visible, refresh_inflight, refresh_incremental;
static bool receiving_frame;
static struct IdleCanvas idle_frame;
enum { RFB_FRAME_MAX_W = 1920, RFB_FRAME_MAX_H = 1200 };
enum { RFB_SET_DESKTOP_SIZE = 251, RFB_EXTENDED_DESKTOP_SIZE = -308 };
static struct {
  unsigned w, h, requested_w, requested_h;
  uint8_t screen_id[4], screen_flags[4];
  bool supported, pending;
} viewport;
enum { RFB_LEFT_BUTTON = 1, RFB_MIDDLE_BUTTON = 2, RFB_RIGHT_BUTTON = 4, RFB_WHEEL_UP = 8, RFB_WHEEL_DOWN = 16 };
struct BrowserPoint { unsigned x,y; };
/* 保留最新的移動位置。按下、放開及捲輪仍在原佇列中依序傳送。 */
static struct {
  struct BrowserPoint at;
  bool positioned, left, pending, queued, needs_sync;
} pointer;
/* 接收執行緒只傳送已授權的資料，桌面執行緒負責讀寫系統剪貼簿。 */
static struct {
  bool enabled, announced;
  uint64_t gesture, requested, copy_until, revision, offer_until;
  uint8_t *offer;
  size_t offer_bytes;
  char *received;
} shared_clipboard;
enum { RFB_CLIPBOARD_TIMEOUT_MS = 3000 };
static unsigned width, height;
static uint32_t *pixels;
static struct DamageRegions frame_damage;
/* 原始畫素與封包共用預讀空間，不把未對齊的位元組當成畫素。 */
static union { uint8_t bytes[16384]; uint32_t words[4096]; } input_buffer;
static size_t input_start, input_end;
/* 只由 RFB 接收執行緒持有，記錄已整塊提交、尚未通知桌面的變更。 */
static bool preview_pending;
static uint64_t preview_after;
static void key_event(unsigned key, bool down);
static void clipboard_key(bool paste,bool ctrl);
int browser_update_fd(void) {
  return update_fd >= 0 && window_content_visible(WIN_BROWSER) ? update_fd : -1;
}
/* 呼叫端持有 lock。同一批尚未顯示的更新只需喚醒桌面一次。 */
static void notify_display(void) {
  if (!changed && update_fd >= 0) {
    while (eventfd_write(update_fd, 1) < 0 && errno == EINTR) {}
  }
  changed = true;
}
static uint64_t monotonic_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
enum { RFB_RETAIN_PIXELS = 64 * 1024 / sizeof(uint32_t), RFB_SCRATCH_IDLE_MS = 2000 };

unsigned browser_idle_wait(uint64_t now, unsigned wait) {
  if (linkfd < 0 || pthread_mutex_trylock(&lock)) return wait;
  if (first_content && !refresh_visible && !receiving_frame && !closing && !failed)
    wait = idle_canvas_wait(&idle_frame, pixels, width, height, now, wait, linux_image_detach);
  pthread_mutex_unlock(&lock);
  return wait;
}

/* 小區塊持續更新時，避免替先前的全螢幕暫存反覆延長保留時間。 */
static bool renew_scratch(size_t count, size_t capacity) {
  return count > RFB_RETAIN_PIXELS && count * 4 >= capacity;
}

#include <stdatomic.h>
static _Atomic size_t scratch_bytes;
static void release_scratch(uint32_t **rectangle, size_t *capacity) {
  free(*rectangle);
  atomic_store(&scratch_bytes,0);
  *rectangle = NULL;
  *capacity = 0;
}
/* 只在兩個伺服器封包之間回收。已開始接收的矩形可以任意分段。 */
static void trim_scratch(uint32_t **rectangle, size_t *capacity, uint64_t deadline) {
  if (*capacity <= RFB_RETAIN_PIXELS)
    return;
  uint64_t now = monotonic_ms();
  while (now < deadline) {
    if (input_start < input_end)
      return;
    struct pollfd fd = {.fd = linkfd, .events = POLLIN};
    int result = poll(&fd, 1, (int)(deadline - now));
    if (result >= 0 || errno != EINTR) {
      if (result)
        return;
      break;
    }
    now = monotonic_ms();
  }
  release_scratch(rectangle,capacity);
}
static ssize_t receive_pixels(void *dst, size_t size) {
  if (preview_pending) {
    ssize_t ready = recv(linkfd, dst, size, MSG_DONTWAIT);
    if (ready >= 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) return ready;
    /* 等候約一個 60 Hz 畫格，僅公布收齊的矩形。慢批次限制中途更新頻率。 */
    enum { MERGE_MS = 16, PREVIEW_MS = 100 };
    uint64_t now = monotonic_ms();
    int wait_ms = preview_after > now + MERGE_MS ? (int)(preview_after - now) : MERGE_MS;
    struct pollfd fd = {.fd = linkfd, .events = POLLIN};
    int result = poll(&fd, 1, wait_ms);
    if (result < 0) return -1;
    if (!result) {
      pthread_mutex_lock(&lock);
      notify_display();
      pthread_mutex_unlock(&lock);
      preview_after = monotonic_ms() + PREVIEW_MS;
      preview_pending = false;
    }
  }
  return recv(linkfd, dst, size, 0);
}
static bool fill_input_to(size_t minimum) {
  while (input_end < minimum) {
    ssize_t n = receive_pixels(input_buffer.bytes + input_end, sizeof input_buffer.bytes - input_end);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      return false;
    input_end += (size_t)n;
  }
  return true;
}
/* 保留尚未消耗的片段，補齊目前要檢查的短標頭。 */
static bool refill_input(size_t minimum) {
  size_t left = input_end - input_start;
  if (left)
    memmove(input_buffer.bytes, input_buffer.bytes + input_start, left);
  input_start = 0;
  input_end = left;
  return fill_input_to(minimum);
}
static bool readall(void *ptr, size_t n) {
  /* Hextile 的格旗標和數量各佔一個位元組，大多已由 socket 預讀。 */
  if (n == 1 && input_start < input_end) {
    *(uint8_t *)ptr = input_buffer.bytes[input_start++];
    return true;
  }
  char *s = ptr;
  while (n) {
    if (input_start == input_end && !refill_input(1))
      return false;
    size_t take = input_end - input_start < n ? input_end - input_start : n;
    memcpy(s, input_buffer.bytes + input_start, take);
    s += take;
    n -= take;
    input_start += take;
  }
  return true;
}
/* 原始矩形可直接收進目標。先消耗讀取封包標頭時已經預讀的畫素。 */
static bool read_raw_pixels(void *ptr, size_t n) {
  if (n < sizeof input_buffer.bytes)
    return readall(ptr, n);
  size_t buffered = input_end - input_start;
  memcpy(ptr, input_buffer.bytes + input_start, buffered);
  input_start = input_end;
  char *next = (char *)ptr + buffered;
  n -= buffered;
  while (n) {
    ssize_t got = receive_pixels(next, n);
    if (got < 0 && errno == EINTR)
      continue;
    if (got <= 0)
      return false;
    next += got;
    n -= (size_t)got;
  }
  return true;
}
static bool refill_hextile(RfbInput *input, size_t minimum) {
  input_start = (size_t)(input->next - input_buffer.bytes);
  if (minimum > sizeof input_buffer.bytes || !refill_input(minimum))
    return false;
  input->next = input_buffer.bytes + input_start;
  input->available = input_end - input_start;
  return true;
}

static bool decode_rectangle(uint32_t encoding, uint32_t *pixels, unsigned w,
                             unsigned h, unsigned stride) {
  if (encoding != 5)
    return rfb_rectangle_into(encoding, pixels, w, h, stride,
                              encoding == 0 ? read_raw_pixels : readall);
  RfbInput input = {.next = input_buffer.bytes + input_start, .available = input_end - input_start,
                    .refill = refill_hextile};
  if (!rfb_hextile(pixels, w, h, stride, &input))
    return false;
  input_start = (size_t)(input.next - input_buffer.bytes);
  return true;
}

static bool send_to_guest(const void *buf, size_t n) {
  const char *p = buf;
  while (n) {
    ssize_t r = send(linkfd, p, n, MSG_NOSIGNAL);
    if (r < 0 && errno == EINTR)
      continue;
    if (r <= 0)
      return false;
    p += r;
    n -= r;
  }
  return true;
}
enum { RFB_MESSAGE_MAX = RFB_CLIPBOARD_WIRE_MAX, QUEUED_POINTER_MOTION = 0xff, RFB_POINTER_BYTES = 6 };
/* 由同一個工作執行緒送出畫面請求和輸入。客體暫停讀取時，桌面也能立刻處理其他操作。 */
static bool queue_message(const void *buf,size_t n,bool required) {
  if (outgoing[0] < 0 || !n || n > RFB_MESSAGE_MAX)
    return false;
  ssize_t sent;
  do {
    sent = send(outgoing[0], buf, n, MSG_DONTWAIT | MSG_NOSIGNAL);
  } while (sent < 0 && errno == EINTR);
  if (sent == (ssize_t)n)
    return true;
  /* 必須依序傳送的封包若無法排入，結束連線以免客體留下按住的狀態。 */
  if (required) shutdown(linkfd,SHUT_RDWR);
  return false;
}
static bool send_message(const void *buf,size_t n) { return queue_message(buf,n,true); }
/* 使用既有螢幕 ID，讓 X11 調整同一個輸出並通知 Chrome 重排。呼叫端持有 lock。 */
static bool request_viewport(void) {
  unsigned w = viewport.w, h = viewport.h;
  if (!refresh_visible || failed || closing || !viewport.supported || viewport.pending || !w || !h ||
      (w == width && h == height) || (w == viewport.requested_w && h == viewport.requested_h))
    return true;
  uint8_t message[24] = {RFB_SET_DESKTOP_SIZE,0,w>>8,w,h>>8,h,1,0,
                         0,0,0,0,0,0,0,0,w>>8,w,h>>8,h};
  memcpy(message+8,viewport.screen_id,4);
  memcpy(message+20,viewport.screen_flags,4);
  if (!send_message(message,sizeof message)) return false;
  viewport.requested_w = w;
  viewport.requested_h = h;
  viewport.pending = true;
  return true;
}
static void set_viewport(int w,int h) {
  /* 拖曳期間由桌面縮放，放開後的重繪才讓客體重新排版。 */
  if (window_resizing(WIN_BROWSER) || windows_splitting()) return;
  if (w <= 0 || h <= 0) return;
  if (w > RFB_FRAME_MAX_W || h > RFB_FRAME_MAX_H) {
    /* 大螢幕超過畫格上限時，保留內容區的長寬比例。 */
    if ((int64_t)w * RFB_FRAME_MAX_H > (int64_t)h * RFB_FRAME_MAX_W) {
      h = (int)((int64_t)h * RFB_FRAME_MAX_W / w);
      w = RFB_FRAME_MAX_W;
    } else {
      w = (int)((int64_t)w * RFB_FRAME_MAX_H / h);
      h = RFB_FRAME_MAX_H;
    }
  }
  if (w <= 0 || h <= 0 || (viewport.w == (unsigned)w && viewport.h == (unsigned)h)) return;
  viewport.w = w;
  viewport.h = h;
  if (!viewport.pending) viewport.requested_w = viewport.requested_h = 0;
  request_viewport();
}
static void pointer_message(uint8_t *out,struct BrowserPoint at,unsigned buttons) {
  const uint8_t event[RFB_POINTER_BYTES] = {5,buttons,at.x>>8,at.x,at.y>>8,at.y};
  memcpy(out,event,sizeof event);
}
static void queue_pointer_motion(void) {
  if (!pointer.pending || pointer.queued) return;
  uint8_t message[1+RFB_POINTER_BYTES] = {QUEUED_POINTER_MOTION};
  pointer_message(message+1,pointer.at,pointer.left ? RFB_LEFT_BUTTON : 0);
  if (queue_message(message,sizeof message,false)) {
    pointer.queued = true;
    pointer.pending = false;
  }
}
/* 呼叫端持有 lock。隱藏可讓已送出的請求收尾，還原時才續取。 */
static bool request_frame(void) {
  if (refresh_visible && idle_frame.deadline) idle_canvas_restore(&idle_frame);
  if (!refresh_visible || refresh_inflight || !width || failed)
    return true;
  /* 首次顯示前同步虛擬指標。否則伺服器會把預設指標烙進畫面中央，
   * 與桌面自行合成的指標重複。已有實際滑鼠輸入時保留其位置。 */
  if (pointer.needs_sync && !pointer.positioned) {
    uint8_t initial[RFB_POINTER_BYTES];
    pointer_message(initial,(struct BrowserPoint){0,0},0);
    if (!send_message(initial,sizeof initial)) return false;
    pointer.positioned = true;
    pointer.at = (struct BrowserPoint){0,0};
  }
  pointer.needs_sync = false;
  const unsigned char update[] = {3, refresh_incremental, 0, 0, 0, 0,
                                   width >> 8, width, height >> 8, height};
  if (!send_message(update, sizeof update))
    return false;
  refresh_inflight = refresh_incremental = true;
  return true;
}
static void *transmit(void *unused) {
  (void)unused;
  unsigned char message[RFB_MESSAGE_MAX];
  for (;;) {
    ssize_t size = recv(outgoing[1], message, sizeof message, 0);
    if (size < 0 && errno == EINTR)
      continue;
    if (size <= 0)
      break;
    if (size == 1+RFB_POINTER_BYTES && message[0] == QUEUED_POINTER_MOTION) {
      if (!send_to_guest(message+1,RFB_POINTER_BYTES)) break;
      pthread_mutex_lock(&lock);
      pointer.queued = false;
      queue_pointer_motion();
      pthread_mutex_unlock(&lock);
      continue;
    }
    bool sent = send_to_guest(message,(size_t)size);
    if (message[0] == 6) explicit_bzero(message,(size_t)size);
    if (!sent)
      break;
  }
  shutdown(linkfd, SHUT_RDWR);
  return NULL;
}
static unsigned be16(const unsigned char *p) {
  return ((unsigned)p[0] << 8) | p[1];
}
static unsigned be32(const unsigned char *p) {
  return (be16(p) << 16) | be16(p + 2);
}
static bool skip(unsigned n) {
  unsigned char buf[512];
  if (n > 1024 * 1024)
    return false;
  while (n) {
    unsigned part = n > sizeof buf ? sizeof buf : n;
    if (!readall(buf, part))
      return false;
    n -= part;
  }
  return true;
}
static void clear_clipboard_offer(void) {
  if (shared_clipboard.offer) {
    explicit_bzero(shared_clipboard.offer,shared_clipboard.offer_bytes);
    free(shared_clipboard.offer);
    shared_clipboard.offer = NULL;
  }
  shared_clipboard.offer_bytes = shared_clipboard.offer_until = 0;
}
static void clear_clipboard_receive(void) {
  if (!shared_clipboard.received) return;
  explicit_bzero(shared_clipboard.received,strlen(shared_clipboard.received));
  free(shared_clipboard.received);
  shared_clipboard.received = NULL;
}
static void cancel_clipboard_transfer(void) {
  clear_clipboard_offer();
  clear_clipboard_receive();
  shared_clipboard.requested = shared_clipboard.copy_until = 0;
  shared_clipboard.announced = false;
}
static bool clipboard_message(unsigned action) {
  uint8_t message[RFB_CLIPBOARD_HEADER];
  rfb_clipboard_header(message,6,action|RFB_CLIPBOARD_UTF8,0);
  return send_message(message,sizeof message);
}
static void request_browser_clipboard(uint64_t now) {
  if (shared_clipboard.enabled && shared_clipboard.announced && !shared_clipboard.requested &&
      now < shared_clipboard.copy_until && clipboard_message(RFB_CLIPBOARD_REQUEST)) {
    shared_clipboard.requested = shared_clipboard.gesture;
    shared_clipboard.announced = false;
  }
}
static bool read_clipboard(void) {
  uint8_t header[7], flags_bytes[4];
  if (!readall(header,sizeof header)) return false;
  unsigned size = be32(header+3);
  if (!(size & 0x80000000u)) return skip(size);
  size = 0u-size;
  if (size < 4 || size > RFB_CLIPBOARD_WIRE_MAX) return skip(size);
  if (!readall(flags_bytes,sizeof flags_bytes)) return false;
  size -= 4;
  unsigned flags = be32(flags_bytes), formats = flags & 0xffff, action = flags & 0xff000000u;
  if (action == RFB_CLIPBOARD_PROVIDE && formats == RFB_CLIPBOARD_UTF8) {
    uint8_t data[RFB_CLIPBOARD_WIRE_MAX];
    if (!readall(data,size)) return false;
    pthread_mutex_lock(&lock);
    uint64_t now = monotonic_ms();
    if (shared_clipboard.requested && shared_clipboard.requested == shared_clipboard.gesture &&
        now < shared_clipboard.copy_until) {
      char text[CLIPBOARD_CAPACITY];
      if (rfb_clipboard_decode(data,size,text)) {
        shared_clipboard.received = strdup(text);
        shared_clipboard.copy_until = 0;
        notify_display();
      }
      explicit_bzero(text,sizeof text);
    }
    shared_clipboard.requested = 0;
    request_browser_clipboard(now);
    pthread_mutex_unlock(&lock);
    explicit_bzero(data,size);
    return true;
  }
  if (!skip(size)) return false;
  pthread_mutex_lock(&lock);
  uint64_t now = monotonic_ms();
  if ((action & RFB_CLIPBOARD_CAPS) && size == (unsigned)__builtin_popcount(formats)*4) {
    unsigned required = RFB_CLIPBOARD_ACTIONS|RFB_CLIPBOARD_UTF8;
    shared_clipboard.enabled = (flags & required) == required;
    if (shared_clipboard.enabled) {
      uint8_t caps[RFB_CLIPBOARD_HEADER+4] = {0};
      rfb_clipboard_header(caps,6,RFB_CLIPBOARD_CAPS|required,4);
      send_message(caps,sizeof caps);
    }
  } else if (!size && shared_clipboard.enabled && (formats & RFB_CLIPBOARD_UTF8)) {
    if (action == RFB_CLIPBOARD_REQUEST && shared_clipboard.offer) {
      if (now < shared_clipboard.offer_until)
        send_message(shared_clipboard.offer,shared_clipboard.offer_bytes);
      clear_clipboard_offer();
    } else if (action == RFB_CLIPBOARD_NOTIFY && now < shared_clipboard.copy_until) {
      shared_clipboard.announced = true;
      request_browser_clipboard(now);
    }
  }
  pthread_mutex_unlock(&lock);
  return true;
}
static bool pointer_position(int x,int y,int w,int h,bool clamp,struct BrowserPoint *at) {
  if (closing || failed || !width || !height || w <= 0 || h <= 0) return false;
  if (x < 0 || x >= w || y < 0 || y >= h) {
    if (!clamp) return false;
    x = x < 0 ? 0 : x >= w ? w-1 : x;
    y = y < 0 ? 0 : y >= h ? h-1 : y;
  }
  *at = (struct BrowserPoint){(unsigned)x*width/(unsigned)w,(unsigned)y*height/(unsigned)h};
  return true;
}
static void mark_pointer_position(struct BrowserPoint at) {
  pointer.at = at;
  pointer.positioned = true;
  pointer.pending = false;
}
static void move_pointer(struct BrowserPoint at) {
  if (!pointer.positioned || at.x != pointer.at.x || at.y != pointer.at.y) {
    mark_pointer_position(at);
    pointer.pending = true;
  }
  queue_pointer_motion();
}
static void send_left_button(struct BrowserPoint at,bool down) {
  uint8_t message[RFB_POINTER_BYTES];
  mark_pointer_position(at);
  pointer_message(message,at,down ? RFB_LEFT_BUTTON : 0);
  pointer.left = send_message(message,sizeof message) && down;
}
static void release_pointer(void) {
  if (pointer.left) send_left_button(pointer.at,false);
  pointer.positioned = pointer.pending = false;
}
void browser_pointer_cancel(void) {
  pthread_mutex_lock(&lock);
  release_pointer();
  pthread_mutex_unlock(&lock);
}
void browser_pointer_hover(int x,int y,int w,int h) {
  pthread_mutex_lock(&lock);
  struct BrowserPoint at;
  if (!pointer.left && pointer_position(x,y,w,h,false,&at)) move_pointer(at);
  pthread_mutex_unlock(&lock);
}
bool browser_pointer_drag(int x,int y,int w,int h,bool down) {
  pthread_mutex_lock(&lock);
  bool captured = pointer.left;
  if (captured) {
    struct BrowserPoint at;
    if (!pointer_position(x,y,w,h,true,&at)) release_pointer();
    else if (down) move_pointer(at);
    else send_left_button(at,false);
  }
  pthread_mutex_unlock(&lock);
  return captured;
}
static bool pointer_click(int x,int y,int w,int h,unsigned button) {
  if (browser_image_pasting()) browser_image_invalidate(monotonic_ms());
  pthread_mutex_lock(&lock);
  struct BrowserPoint at;
  bool hit = !pointer.left && pointer_position(x,y,w,h,false,&at);
  if (hit) {
    uint8_t message[2*RFB_POINTER_BYTES];
    mark_pointer_position(at);
    pointer_message(message,at,button);
    pointer_message(message+RFB_POINTER_BYTES,at,0);
    send_message(message,sizeof message);
  }
  pthread_mutex_unlock(&lock);
  return hit;
}
bool browser_pointer_context(int x,int y,int w,int h) {
  return pointer_click(x,y,w,h,RFB_RIGHT_BUTTON);
}
bool browser_pointer_middle(int x,int y,int w,int h) {
  return pointer_click(x,y,w,h,RFB_MIDDLE_BUTTON);
}
void browser_pointer_scroll(int x,int y,int w,int h,int lines) {
  if (!lines) return;
  pthread_mutex_lock(&lock);
  struct BrowserPoint at;
  if (pointer_position(x,y,w,h,false,&at)) {
    /* 桌面工具以列為單位，RFB 每一格滾輪需要一組按下及放開事件。 */
    int steps = lines/LINUX_WHEEL_LINES;
    if (!steps) steps = lines > 0 ? 1 : -1;
    if (steps > LINUX_WHEEL_STEPS_MAX) steps = LINUX_WHEEL_STEPS_MAX;
    if (steps < -LINUX_WHEEL_STEPS_MAX) steps = -LINUX_WHEEL_STEPS_MAX;
    unsigned wheel = steps > 0 ? RFB_WHEEL_DOWN : RFB_WHEEL_UP;
    unsigned buttons = pointer.left ? RFB_LEFT_BUTTON : 0;
    unsigned count = steps > 0 ? (unsigned)steps : (unsigned)-steps;
    uint8_t message[LINUX_WHEEL_STEPS_MAX*2*RFB_POINTER_BYTES];
    mark_pointer_position(at);
    for (unsigned i=0; i<count; ++i) {
      pointer_message(message+i*2*RFB_POINTER_BYTES,at,buttons|wheel);
      pointer_message(message+(i*2+1)*RFB_POINTER_BYTES,at,buttons);
    }
    send_message(message,count*2*RFB_POINTER_BYTES);
  }
  pthread_mutex_unlock(&lock);
}
static bool span_differs(const uint32_t *a, const uint32_t *b, unsigned count) {
  if (a[0] != b[0] || a[count - 1] != b[count - 1])
    return true;
  /* 常見的整塊更新直接比對固定寬度，省去每列的可變長度迴圈。 */
  if (count == 16) return !same_pixels(a, b, 16);
  if (count == 32) return !same_pixels(a, b, 32);
  if (count == 64) return !same_pixels(a, b, 64);
  /* 捲動時長列常在前段就有差異。固定區塊可以提早結束，
   * 最後不足一塊時從尾端往回比，重疊部分仍在同一列內。 */
  if (count < 16) return !same_pixels(a, b, count);
  if (!same_pixels(a, b, 16)) return true;
  unsigned x = 16;
  for (; x + 64 <= count; x += 64)
    if (!same_pixels(a + x, b + x, 64)) return true;
  for (; x + 16 <= count; x += 16)
    if (!same_pixels(a + x, b + x, 16)) return true;
  return x < count && !same_pixels(a + count - 16, b + count - 16, 16);
}
static bool rectangle_differs(const uint32_t *a, unsigned a_stride,
                              const uint32_t *b, unsigned b_stride,
                              unsigned w, unsigned h) {
  if (a == b && a_stride == b_stride)
    return false;
  if (w == a_stride && w == b_stride)
    return span_differs(a, b, w * h);
  for (unsigned row = 0; row < h; row++)
    if (span_differs(a + (size_t)row * a_stride, b + (size_t)row * b_stride, w))
      return true;
  return false;
}
/* 呼叫端持有 lock。保留桌面尚未接收的所有矩形，含慢批次已完成的部分。 */
static void mark_frame_damage(unsigned x, unsigned y, unsigned w, unsigned h) {
  for (unsigned i = 0; i < frame_damage.count; ++i) {
    struct Region previous = frame_damage.areas[i];
    if (x >= previous.x && y >= previous.y &&
        x + w <= previous.x + previous.w && y + h <= previous.y + previous.h)
      return;
  }
  graphics_add_region(&frame_damage, (struct Region){x, y, w, h});
}

/* 固定寬度比較讓編譯器向量化整段，避免每列重複判斷長度與兩端像素。 */
enum { RFB_TRIM_COLS = 8, RFB_TRIM_MIN_PIXELS = 64, RFB_FINE_MIN_PIXELS = 16384 };
static inline bool edge_unchanged(const uint32_t *a, unsigned stride,
                                  const uint32_t *b, unsigned next_stride,
                                  unsigned rows, unsigned cols) {
  /* 已知首尾兩列有異動，先比對這兩列，避免為了末列的差異掃過整段。 */
  if (!same_pixels(a, b, cols)) return false;
  for (unsigned y = rows - 1; y > 0; --y)
    if (!same_pixels(a + y * stride, b + y * next_stride, cols))
      return false;
  return true;
}

/* 更新通常已貼齊至少一側，先看兩端連續的像素，避免為了尾端變更掃過整列。 */
static inline bool row_differs(const uint32_t *a, const uint32_t *b, unsigned width) {
  if (width < 32) return span_differs(a,b,width);
  if (!same_pixels(a,b,32)) return true;
  if (width == 32) return false;
  if (!same_pixels(a+width-32,b+width-32,32)) return true;
  return width > 64 && span_differs(a+32,b+32,width-64);
}

/* 每一欄累積各列的差異。以八欄為一組，最後一組只保留真正變動的邊界。
 * next_stride 為零時所有列都與同一列背景比較。 */
static inline unsigned edge_padding(const uint32_t *a,unsigned stride,
                                    const uint32_t *b,unsigned next_stride,
                                    unsigned rows,unsigned width,bool reverse) {
  unsigned edge=reverse ? width-1 : 0;
  if (a[edge]!=b[edge] || a[(rows-1)*stride+edge]!=b[(rows-1)*next_stride+edge]) return 0;
  unsigned pad=0;
  while (width-pad>=32) {
    unsigned x=reverse ? width-pad-32 : pad;
    if (!edge_unchanged(a+x,stride,b+x,next_stride,rows,32)) break;
    pad+=32;
  }
  /* 尾端不足八欄時，回到列內最後一組。重疊部分已確認相同。 */
  while (width>=RFB_TRIM_COLS && pad<width) {
    if (width-pad<RFB_TRIM_COLS) pad=width-RFB_TRIM_COLS;
    unsigned x=reverse ? width-pad-RFB_TRIM_COLS : pad;
    uint32_t different[RFB_TRIM_COLS]={0};
    for (unsigned y=0;y<rows;y++) {
      const uint32_t *old=a+(size_t)y*stride+x, *next=b+(size_t)y*next_stride+x;
      for (unsigned i=0;i<RFB_TRIM_COLS;i++) different[i]|=old[i]^next[i];
    }
    for (unsigned i=0;i<RFB_TRIM_COLS;i++)
      if (different[reverse ? RFB_TRIM_COLS-1-i : i]) return pad+i;
    pad+=RFB_TRIM_COLS;
  }
  while (pad<width) {
    unsigned x=reverse ? width-1-pad : pad;
    if (!edge_unchanged(a+x,stride,b+x,next_stride,rows,1)) break;
    ++pad;
  }
  return pad;
}
/* 大片內容捲動時固定側欄可能很寬。先由第一列取得左右上限，
 * 後續逐列只驗證仍可略過的區間，避免以欄為主反覆跨越整張畫面。 */
static unsigned margin_width(const uint32_t *a,const uint32_t *b,unsigned width,bool reverse) {
  if (!width || a[reverse ? width-1 : 0]!=b[reverse ? width-1 : 0]) return 0;
  if (same_pixels(a,b,width)) return width;
  return edge_padding(a,0,b,0,1,width,reverse);
}

#if defined(__x86_64__)
/* 靜態 musl 不提供 __cpu_model。除處理器旗標外也要確認系統保存 YMM。 */
static bool browser_has_avx2(void) {
  static atomic_int cached;
  int result=atomic_load_explicit(&cached,memory_order_relaxed);
  if (!result) {
    unsigned a,b,c,d;
    result=-1;
    if (__get_cpuid(1,&a,&b,&c,&d) && (c & bit_OSXSAVE) && (c & bit_AVX)) {
      __asm__ volatile("xgetbv" : "=a"(a),"=d"(d) : "c"(0));
      if ((a&6)==6 && __get_cpuid_count(7,0,&a,&b,&c,&d) && (b & bit_AVX2)) result=1;
    }
    atomic_store_explicit(&cached,result,memory_order_relaxed);
  }
  return result>0;
}
/* 同時處理不同列距、反向掃描及單色背景。每列獨立累積像素差異，
 * 第一列不同即停止，避免對長條的空白區逐小格檢查。 */
static __attribute__((target("avx2"))) unsigned matching_rows(
    const uint32_t *a,ptrdiff_t pitch_a,const uint32_t *b,ptrdiff_t pitch_b,
    unsigned width,unsigned rows) {
  for (unsigned i=0;i<rows;i++) {
    const uint32_t *p=a+i*pitch_a, *q=b+i*pitch_b;
    uint32_t diff=0;
    for (unsigned x=0;x<width;x++) diff|=p[x]^q[x];
    if (diff) return i;
  }
  return rows;
}
#endif

static struct Region trim_rectangle(const uint32_t *old,unsigned stride,
                                    const uint32_t *next,unsigned next_stride,struct Region box) {
  unsigned top = 0, bottom = box.h, left = 0, right = box.w;
#if defined(__x86_64__)
  if (box.w>=64 && box.h>=8 && browser_has_avx2()) {
    if (old[0]==next[0])
      top=matching_rows(old,stride,next,next_stride,box.w,box.h);
    if (top==bottom) return (struct Region){0};
    const uint32_t *a=old+(size_t)(bottom-1)*stride, *b=next+(size_t)(bottom-1)*next_stride;
    if (a[box.w-1]==b[box.w-1])
      bottom-=matching_rows(a,-(ptrdiff_t)stride,b,-(ptrdiff_t)next_stride,box.w,bottom-top-1);
  } else
#endif
  {
    while (top < bottom && !row_differs(old + top * stride, next + top * next_stride, box.w))
      ++top;
    if (top == bottom) return (struct Region){0};
    while (bottom > top + 1 && !row_differs(old + (bottom - 1) * stride,
                                             next + (bottom - 1) * next_stride, box.w))
      --bottom;
  }
  old += top * stride;
  next += top * next_stride;
  unsigned rows = bottom-top;
  if (rows==1 && box.w<=64) {
    /* 單列已確認有差異，游標附近不必再做跨列比對。 */
    while (old[left]==next[left]) ++left;
    while (old[right-1]==next[right-1]) --right;
  } else if (rows>=32 && box.w>=128 && rows*box.w>=RFB_FINE_MIN_PIXELS) {
    left=edge_padding(old,0,next,0,1,box.w,false);
    right-=edge_padding(old,0,next,0,1,box.w,true);
    unsigned start=1;
#if defined(__x86_64__)
    if (stride==box.w && next_stride==stride && box.w-right+left>=64 && browser_has_avx2()) {
      /* 第一列的左緣已知。先核對最後一列右緣，其餘每列的右緣與下一列
       * 左緣可連續比對。遇到不同時，從尚未證實右緣的那一列重新裁切。 */
      size_t last=(size_t)(rows-1)*stride+right;
      right=box.w-margin_width(old+last,next+last,box.w-right,true);
      unsigned matched=matching_rows(old+right,stride,next+right,stride,box.w-right+left,rows-1);
      if (matched==rows-1) return (struct Region){box.x+left,box.y+top,right-left,rows};
      if (matched) start=matched;
    }
#endif
    for (unsigned i=rows-1;i>=start && (left || right<box.w);--i) {
      const uint32_t *a=old+(size_t)i*stride,*b=next+(size_t)i*next_stride;
      left=margin_width(a,b,left,false);
      right=box.w-margin_width(a+right,b+right,box.w-right,true);
    }
  } else {
    left=edge_padding(old,stride,next,next_stride,rows,box.w,false);
    right-=edge_padding(old,stride,next,next_stride,rows,box.w,true);
  }
  return (struct Region){box.x+left,box.y+top,right-left,rows};
}

enum { RFB_DAMAGE_COLS = 32, RFB_DAMAGE_ROWS = 8 };
_Static_assert(RFB_FRAME_MAX_W <= 63 * RFB_DAMAGE_COLS, "分區遮罩最上位須保留為零");

/* 逐列連續讀取，直接記下這組列內變動的區段，避免先找異動再逐格重掃。
 * 最後一段只讀到列尾，單色背景的 next_stride 可以為零。 */
static uint64_t band_changes(const uint32_t *old, unsigned stride,
                             const uint32_t *next, unsigned next_stride,
                             unsigned width, unsigned rows) {
  uint64_t mask=0;
  const unsigned aligned=width/RFB_DAMAGE_COLS*RFB_DAMAGE_COLS;
  for (unsigned y=0;y<rows;y++) {
    const uint32_t *a=old+y*stride, *b=next+y*next_stride;
    for (unsigned x=0;x<aligned;x+=RFB_DAMAGE_COLS)
      if (!same_pixels(a+x,b+x,RFB_DAMAGE_COLS)) mask|=UINT64_C(1)<<(x/RFB_DAMAGE_COLS);
    if (aligned<width && span_differs(a+aligned,b+aligned,width-aligned))
      mask|=UINT64_C(1)<<(aligned/RFB_DAMAGE_COLS);
  }
  return mask;
}

/* 大矩形可能只更新幾處。先略過相同的整列，再將變更合併成有限的面板更新區。 */
static struct DamageRegions rectangle_damage(const uint32_t *old, unsigned stride,
                                              const uint32_t *next, unsigned next_stride,
                                              struct Region box,
                                              unsigned frame_pixels) {
  struct DamageRegions whole = {.count=1,.areas={box}}, updates = {0};
  unsigned area = box.w * box.h;
  if (area < RFB_FINE_MIN_PIXELS || area * 6 < frame_pixels) {
    if (area < RFB_TRIM_MIN_PIXELS)
      return rectangle_differs(old,stride,next,next_stride,box.w,box.h) ? whole : updates;
    struct Region trimmed=trim_rectangle(old,stride,next,next_stride,box);
    if (!trimmed.w) return updates;
    /* 先裁掉共同邊界。長條只沿長軸分割，其他中型區域若中央留白，
     * 最多分成四塊再各自裁切。取樣只決定是否值得細分，不排除任何變更。 */
    if (trimmed.w*trimmed.h>=RFB_FINE_MIN_PIXELS) {
      unsigned cols=trimmed.h>=4*trimmed.w ? 1 : 2;
      unsigned rows=trimmed.w>=4*trimmed.h ? 1 : 2;
      if (cols==2 && rows==2) {
        unsigned x=trimmed.x-box.x+trimmed.w/2-8;
        unsigned y=trimmed.y-box.y+trimmed.h/2;
        if (!same_pixels(old+(size_t)y*stride+x,next+(size_t)y*next_stride+x,16)) {
          whole.areas[0]=trimmed;
          return whole;
        }
      }
      for (unsigned j=0;j<rows;++j) {
        unsigned top=j*trimmed.h/rows, bottom=(j+1)*trimmed.h/rows;
        for (unsigned i=0;i<cols;++i) {
          unsigned left=i*trimmed.w/cols, right=(i+1)*trimmed.w/cols;
          struct Region part={trimmed.x+left,trimmed.y+top,right-left,bottom-top};
          unsigned x=part.x-box.x, y=part.y-box.y;
          struct Region r=trim_rectangle(old+(size_t)y*stride+x,stride,
                                         next+(size_t)y*next_stride+x,next_stride,part);
          if (r.w) graphics_add_region(&updates,r);
        }
      }
      return updates;
    }
    whole.areas[0]=trimmed;
    return whole;
  }
  /* 大片捲動時，若分散的取樣位置都有變更，直接沿用原矩形。 */
  if (box.w >= 2 * RFB_DAMAGE_COLS) {
    bool dense = true;
    for (unsigned i = 1; i <= 3; i++) {
      unsigned y = i * box.h / 4, x = i * (box.w - RFB_DAMAGE_COLS) / 4;
      if (same_pixels(old + (size_t)y * stride + x,next + (size_t)y * next_stride + x,RFB_DAMAGE_COLS)) {
        dense = false;
        break;
      }
    }
    if (dense) goto dense_update;
    /* 中央文件的兩側常有固定面板。沿四列檢查中央四分之一的
     * 左、中、右位置，確定值得直接找外框時略過逐小格統計。 */
    if (box.w>=128 && box.h>=32) {
      dense=true;
      for (unsigned i=0;i<4;i++) {
        unsigned y=(2*i+1)*box.h/8;
        const uint32_t *a=old+(size_t)y*stride, *b=next+(size_t)y*next_stride;
        if (a[box.w/2]==b[box.w/2] || a[3*box.w/8]==b[3*box.w/8] ||
            a[5*box.w/8]==b[5*box.w/8]) {
          dense=false;
          break;
        }
      }
      if (dense) goto dense_update;
    }
  }
  /* 先延長相同的直條，再交給桌面合併。若每八列就合併左右兩側，
   * 小矩形的合併容差可能讓沒變動的中央內容也被整片重畫。 */
  unsigned touched=0, budget=area/4, top=0, row_cost=0;
  uint64_t previous=0;
  for (unsigned y=0;;) {
    unsigned h=box.h-y<RFB_DAMAGE_ROWS ? box.h-y : RFB_DAMAGE_ROWS;
    uint64_t mask=0;
    if (h) {
      const uint32_t *before=old+(size_t)y*stride, *after=next+(size_t)y*next_stride;
      /* 連續且上一帶無變化時，整帶一次比對。連續更新時直接建立遮罩。 */
      if (previous || stride!=box.w || next_stride!=box.w || span_differs(before,after,h*box.w))
        mask=band_changes(before,stride,after,next_stride,box.w,h);
    }
    if (mask!=previous) {
      while (previous) {
        unsigned start=__builtin_ctzll(previous);
        unsigned length=__builtin_ctzll(~(previous>>start));
        unsigned x=start*RFB_DAMAGE_COLS, end=(start+length)*RFB_DAMAGE_COLS;
        if (end>box.w) end=box.w;
        graphics_add_region(&updates,(struct Region){box.x+x,box.y+top,end-x,y-top});
        previous&=UINT64_MAX<<(start+length);
      }
      previous=mask;
      top=y;
      row_cost=__builtin_popcountll(mask)*RFB_DAMAGE_COLS;
      unsigned tail=box.w%RFB_DAMAGE_COLS;
      if (tail && (mask>>(box.w/RFB_DAMAGE_COLS))) row_cost-=RFB_DAMAGE_COLS-tail;
    }
    if (!h) break;
    touched+=row_cost*h;
    if (touched>budget) goto dense_update;
    y+=h;
  }
  unsigned total = 0;
  for (unsigned i = 0; i < updates.count; i++)
    total += updates.areas[i].w * updates.areas[i].h;
  if (total > budget) goto dense_update;
  /* 先合併再裁切，避免每個 32 × 8 區塊都重新掃描。密集更新不進入這裡。 */
  unsigned kept=0;
  for (unsigned i=0;i<updates.count;i++) {
    struct Region part=updates.areas[i];
    unsigned x=part.x-box.x, y=part.y-box.y;
    part=trim_rectangle(old+(size_t)y*stride+x,stride,next+(size_t)y*next_stride+x,next_stride,part);
    if (part.w) updates.areas[kept++]=part;
  }
  updates.count=kept;
  return updates;

dense_update:
  /* 取樣只能判斷是否值得細分，不能證明頁首、頁尾和側欄都改變。
   * 兩個對角都已變動時，外接矩形必然涵蓋整區。 */
  if (old[0]==next[0] ||
      old[(size_t)(box.h-1)*stride+box.w-1]==next[(size_t)(box.h-1)*next_stride+box.w-1])
    whole.areas[0]=trim_rectangle(old,stride,next,next_stride,box);
  return whole;
}

/* 來源為獨立解碼緩衝區。每列一次複製 16 像素，
 * 尾端不足時從列尾往前取完整一塊，重疊部分寫入相同像素。 */
static inline void copy_browser_rows(uint32_t *dest, unsigned stride,
                                     const uint32_t *source, unsigned pitch,
                                     unsigned width, unsigned rows) {
  if (width >= 16) {
    unsigned last = width - 16;
    for (unsigned y = 0; y < rows; ++y) {
      uint32_t *out = dest + (size_t)y * stride;
      const uint32_t *in = source + (size_t)y * pitch;
      for (unsigned x = 0; x < last; x += 16)
        __builtin_memcpy(out + x, in + x, 16 * sizeof *out);
      __builtin_memcpy(out + last, in + last, 16 * sizeof *out);
    }
    return;
  }
  /* 細邊與窄直線直接搬移首尾兩塊，避免每列呼叫變長 memcpy。 */
  if (!width) return;
  for (unsigned y = 0; y < rows; ++y) {
    uint32_t *out = dest + (size_t)y * stride;
    const uint32_t *in = source + (size_t)y * pitch;
    if (width >= 8) {
      __builtin_memcpy(out, in, 8 * sizeof *out);
      __builtin_memcpy(out + width - 8, in + width - 8, 8 * sizeof *out);
    } else if (width >= 4) {
      __builtin_memcpy(out, in, 4 * sizeof *out);
      __builtin_memcpy(out + width - 4, in + width - 4, 4 * sizeof *out);
    } else {
      out[0] = in[0];
      if (width == 3) out[1] = in[1];
      if (width>1) out[width - 1] = in[width - 1];
    }
  }
}

static uint32_t *commit_rectangle(uint32_t *display, const uint32_t *next, uint32_t **scratch,
                                  unsigned stride, unsigned height, struct Region box) {
  /* 接收執行緒是畫素的唯一寫入者，關閉連線時也會等它退出才回收。 */
  /* 只有獨立配置的解碼暫存可與整張畫布交換。 */
  struct DamageRegions updates = rectangle_damage(display + (size_t)box.y * stride + box.x,
                                                   stride,next,box.w,box,stride * height);
  if (!updates.count) return display;
  pthread_mutex_lock(&lock);
  if (scratch && box.w == stride && box.h == height) {
    pixels = *scratch;
    *scratch = display;
    display = pixels;
  } else {
    for (unsigned i = 0; i < updates.count; i++) {
      struct Region part = updates.areas[i];
      uint32_t *dest = display + (size_t)part.y * stride + part.x;
      const uint32_t *source = next + (size_t)(part.y - box.y) * box.w + part.x - box.x;
      if (part.w == stride) {
        memcpy(dest,source,(size_t)part.h * stride * sizeof *dest);
        continue;
      }
      copy_browser_rows(dest, stride, source, box.w, part.w, part.h);
    }
  }
  for (unsigned i = 0; i < updates.count; i++) {
    struct Region part = updates.areas[i];
    mark_frame_damage(part.x,part.y,part.w,part.h);
  }
  preview_pending = true;
  pthread_mutex_unlock(&lock);
  return display;
}

/* 最多四個變更矩形。以矩形上下邊切成橫帶，每帶只合併相交或相鄰的區間。
 * 同列向右搬時從右往左，同欄向下搬時從下往上，確保來源尚未被覆蓋。 */
static void copy_sparse_rows(uint32_t *dest, const uint32_t *src, unsigned stride,
                             struct Region box, const struct DamageRegions *updates,
                             bool down, bool right) {
  struct Region sorted[GFX_DAMAGE_MAX_REGIONS];
  unsigned first = box.h, end = 0;
  for (unsigned i = 0; i < updates->count; ++i) {
    struct Region part = updates->areas[i];
    part.x -= box.x;
    part.y -= box.y;
    if (down) part.y = box.h - part.y - part.h;
    if (part.y < first) first = part.y;
    if (part.y + part.h > end) end = part.y + part.h;
    unsigned j = i;
    while (j && sorted[j-1].x > part.x) {
      sorted[j] = sorted[j-1];
      --j;
    }
    sorted[j] = part;
  }
  while (first < end) {
    struct { unsigned left, limit; } spans[GFX_DAMAGE_MAX_REGIONS];
    unsigned n = 0, next = end;
    for (unsigned i = 0; i < updates->count; ++i) {
      struct Region part = sorted[i];
      unsigned bottom = part.y + part.h;
      if (bottom <= first) continue;
      if (part.y > first) {
        if (part.y < next) next = part.y;
        continue;
      }
      if (bottom < next) next = bottom;
      if (!n || part.x > spans[n-1].limit) {
        spans[n].left = part.x;
        spans[n++].limit = part.x + part.w;
      } else if (part.x + part.w > spans[n-1].limit) {
        spans[n-1].limit = part.x + part.w;
      }
    }
    if (n) {
      for (unsigned j = first; j < next; ++j) {
        size_t row = (size_t)(down ? box.h - 1 - j : j) * stride;
        for (unsigned i = 0; i < n; ++i) {
          unsigned k = right ? n - 1 - i : i;
          size_t start = row + spans[k].left;
          memmove(dest + start, src + start, (spans[k].limit - spans[k].left) * sizeof *dest);
        }
      }
    }
    first = next;
  }
}

/* 捲動或搬移視窗時，伺服器可引用桌面已有的像素。重疊的列依搬移方向複製。 */
static bool copy_rectangle(uint32_t *display, unsigned w, unsigned h,
                           unsigned x, unsigned y, unsigned rw, unsigned rh) {
  unsigned char source[4];
  if (!readall(source, sizeof source))
    return false;
  unsigned sx = be16(source), sy = be16(source + 2);
  if (sx + rw > w || sy + rh > h)
    return false;
  if (sx == x && sy == y) return true;
  uint32_t *dest = display + (size_t)y * w + x;
  const uint32_t *src = display + (size_t)sy * w + sx;
  struct Region box = {x,y,rw,rh};
  struct DamageRegions updates = {.count=1,.areas={box}};
  /* 接收執行緒獨佔寫入，先在鎖外比對。來源和目標都使用畫布的列距。 */
  if (first_content)
    updates = rectangle_damage(dest,w,src,w,box,w*h);
  if (!updates.count) return true;
  pthread_mutex_lock(&lock);
  if (updates.count == 1) {
    struct Region part = updates.areas[0];
    size_t offset = (size_t)(part.y-y)*w + part.x-x;
    if (part.w == w) {
      memmove(dest+offset,src+offset,(size_t)part.h*w*sizeof *display);
    } else {
      /* 單區捲動只走訪實際變更的列，橫向重疊由 memmove 處理。 */
      for (unsigned j=0; j<part.h; ++j) {
        unsigned row = y > sy ? part.h-1-j : j;
        size_t start = offset + (size_t)row*w;
        memmove(dest+start,src+start,part.w*sizeof *display);
      }
    }
  } else {
    copy_sparse_rows(dest, src, w, box, &updates, y > sy, x > sx);
  }
  preview_pending = first_content;
  if (first_content) {
    for (unsigned i=0; i<updates.count; i++) {
      struct Region part = updates.areas[i];
      mark_frame_damage(part.x,part.y,part.w,part.h);
    }
  }
  pthread_mutex_unlock(&lock);
  return true;
}
static bool read_layout(unsigned reason,unsigned status,unsigned w,unsigned h,
                        uint32_t **display,unsigned *frame_w,unsigned *frame_h) {
  unsigned char header[4], screen[16] = {0};
  if (!readall(header,sizeof header)) return false;
  if (header[0] == 1) {
    if (!readall(screen,sizeof screen)) return false;
  } else if (!skip(header[0]*sizeof screen)) return false;
  bool response = reason == 1;
  if (response && status) {
    /* 伺服器可拒絕尺寸。保留既有畫面，直到視窗尺寸再次改變。 */
    pthread_mutex_lock(&lock);
    viewport.pending = false;
    pthread_mutex_unlock(&lock);
    return true;
  }
  if (!w || !h || w > RFB_FRAME_MAX_W || h > RFB_FRAME_MAX_H) return false;
  bool changed_size = *frame_w != w || *frame_h != h;
  uint32_t *next = changed_size ? calloc((size_t)w*h,sizeof *next) : *display;
  if (!next) return false;
  pthread_mutex_lock(&lock);
  if (response) viewport.pending = false;
  viewport.supported = header[0] == 1 && !be16(screen+4) && !be16(screen+6) &&
                       be16(screen+8) == w && be16(screen+10) == h;
  if (viewport.supported) {
    memcpy(viewport.screen_id,screen,4);
    memcpy(viewport.screen_flags,screen+12,4);
  }
  if (changed_size) {
    release_pointer();
    pointer.positioned = false;
    if (first_content) {
      previous_frame = (struct BrowserFrame){*display,*frame_w,*frame_h};
      *display = NULL;
    }
    pixels = next;
    width = w;
    height = h;
    frame_damage.count = 0;
    first_content = false;
    preview_pending = false;
    /* 尺寸確實變更時才重取整張畫面。同尺寸的配置公告沿用增量更新。 */
    refresh_incremental = false;
    notify_display();
  }
  pthread_mutex_unlock(&lock);
  if (changed_size) {
    free(*display);
    *display = next;
    *frame_w = w;
    *frame_h = h;
  }
  return true;
}
/* 接收執行緒是唯一寫入者。鎖外比對單色區塊的上下邊界，避免長時間阻塞輸入。 */
static inline bool solid_span(const uint32_t *row, unsigned w, uint32_t color) {
  uint32_t different = 0;
  for (unsigned x = 0; x < w; ++x) different |= row[x] ^ color;
  return different == 0;
}

static bool solid_row(const uint32_t *row, unsigned w, uint32_t color) {
  /* 窄色帶用固定寬度比對首尾，可向量化且讀取不跨列。 */
  if (w < 4) return row[0] == color && row[w-1] == color && (w != 3 || row[1] == color);
  if (w < 8) return solid_span(row,4,color) && solid_span(row+w-4,4,color);
  if (w < 16) return solid_span(row,8,color) && solid_span(row+w-8,8,color);
  if (row[0] != color || row[w-1] != color) return false;
  return solid_span(row,w,color);
}
static struct DamageRegions solid_damage(uint32_t *display,unsigned stride,struct Region box,uint32_t color) {
  uint32_t *dst = display + (size_t)box.y * stride + box.x;
  unsigned first = 0, end = box.h;
  while (first < end && solid_row(dst + (size_t)first * stride,box.w,color)) ++first;
  if (first == end) return (struct DamageRegions){0};
  while (end > first+1 && solid_row(dst + (size_t)(end-1) * stride,box.w,color)) --end;
  struct Region dirty = {box.x,box.y+first,box.w,end-first};
  struct DamageRegions updates = {.count=1,.areas={dirty}};
  const uint32_t *top = dst + (size_t)first*stride;
  if (dirty.h == 1) {
    /* 文字游標與水平細線，首尾位置已知不會同時越過整列。 */
    unsigned left=0, right=dirty.w;
    while (top[left] == color) ++left;
    while (top[right-1] == color) --right;
    updates.areas[0].x += left;
    updates.areas[0].w = right-left;
  } else if (dirty.w >= RFB_TRIM_COLS*2 &&
             (top[0] == color || top[dirty.w-1] == color ||
              dirty.w*dirty.h >= RFB_FINE_MIN_PIXELS)) {
    /* 重複使用一列背景色，列距零代表每列都比對同一段。
     * 沿用原始畫面和捲動的區域合併策略，無須配置整張單色圖。 */
    uint32_t background[RFB_FRAME_MAX_W];
    for (unsigned x=0; x<dirty.w; ++x) background[x]=color;
    updates = rectangle_damage(top,stride,background,0,dirty,stride*height);
  }
  return updates;
}

static void apply_solid_locked(uint32_t *display,unsigned stride,struct DamageRegions updates,uint32_t color) {
  for (unsigned i=0; i<updates.count; ++i) {
    struct Region part = updates.areas[i];
    for (unsigned y=0; y<part.h; ++y) {
      uint32_t *row = display + (size_t)(part.y+y)*stride + part.x;
      for (unsigned x=0; x<part.w; ++x) row[x]=color;
    }
    mark_frame_damage(part.x,part.y,part.w,part.h);
  }
  preview_pending = true;
}

static void commit_solid(uint32_t *display,unsigned stride,struct Region box,uint32_t color) {
  struct DamageRegions updates=solid_damage(display,stride,box,color);
  if (!updates.count) return;
  pthread_mutex_lock(&lock);
  apply_solid_locked(display,stride,updates,color);
  pthread_mutex_unlock(&lock);
}

/* Hextile 第一格指定背景色，後續各格只有沿用背景的零旗標。
 * 只檢查完整的預讀資料，遇到其他編碼或分段封包時不移動游標。 */
static bool buffered_solid_tile(unsigned w, unsigned h, uint32_t *color) {
  size_t size = (size_t)((w+15)/16)*((h+15)/16) + sizeof *color;
  const uint8_t *p = input_buffer.bytes + input_start;
  if (input_end-input_start < size || p[0] != 2) return false;
  for (size_t i=5; i<size; ++i)
    if (p[i]) return false;
  __builtin_memcpy(color,p+1,sizeof *color);
  input_start += size;
  return true;
}

/* 規劃會暫存細節格的來源指標。補讀只能追加，若尾端不足就等規劃退出
 * 再把整個矩形移到緩衝區開頭，最多重試一次。一般解碼仍可由原點接手。 */
struct PlanInput {
  RfbInput stream;
  size_t compact;
};

static bool append_plan_input(RfbInput *input, size_t minimum) {
  size_t offset = (size_t)(input->next - input_buffer.bytes);
  if (minimum > sizeof input_buffer.bytes - offset) {
    struct PlanInput *plan = (struct PlanInput *)input;
    plan->compact = offset - input_start + minimum;
    return false;
  }
  if (!fill_input_to(offset + minimum)) return false;
  input->available = input_end - offset;
  return true;
}

static size_t receive_tile_plan(struct RfbTilePlan *plan, unsigned w, unsigned h) {
  for (;;) {
    struct PlanInput in = {.stream = {.next = input_buffer.bytes + input_start,
      .available = input_end - input_start, .refill = append_plan_input}};
    size_t used = rfb_hextile_plan_input(plan, w, h, &in.stream);
    if (!in.compact || in.compact > sizeof input_buffer.bytes) return used;
    if (!refill_input(in.compact)) return 0;
  }
}

/* 記錄純色區間和少量帶文字、線條或原始像素的格子。資料不足或超過容量時，
 * 保留接收游標，讓一般解碼器從原處接手。所有比對完成後才一次提交。 */
enum PlanSource { BUFFERED_RRE, BUFFERED_TILES, STREAM_TILES };
static bool commit_plan(uint32_t *display, unsigned stride, struct Region box, enum PlanSource source) {
  bool stream = source == STREAM_TILES;
  if (!stream && input_start == input_end) return false;
  if (source == BUFFERED_TILES && box.w * box.h < RFB_FINE_MIN_PIXELS) {
    uint8_t first = input_buffer.bytes[input_start];
    /* 狹長的分隔線首格就可能帶有前景，跨過細節格數上限時仍值得合併。 */
    bool strip = ((box.h <= 16 && box.w > 16 * RFB_DETAILS) ||
                  (box.w <= 16 && box.h > 16 * RFB_DETAILS)) && (first & (1 | 2 | 8)) == (2 | 8);
    if (first != 2 && !strip) return false;
  }
  struct RfbTilePlan plan;
  const uint8_t *data = input_buffer.bytes + input_start;
  size_t available = input_end - input_start;
  size_t bytes;
  if (stream) bytes = receive_tile_plan(&plan, box.w, box.h);
  else if (source == BUFFERED_RRE) bytes = rfb_rre_plan(&plan, box.w, box.h, data, available);
  else bytes = rfb_hextile_plan(&plan, box.w, box.h, data, available);
  if (!bytes) return false;
  input_start += bytes;
  struct DamageRegions changes[RFB_BANDS];
  struct Region details[RFB_DETAILS];
  bool dirty = false;
  for (unsigned i = 0; i < plan.bands; ++i) {
    const struct RfbBand *b = &plan.solid[i];
    struct Region part = {box.x + b->x, box.y + b->y, b->w, b->h};
    changes[i] = solid_damage(display, stride, part, b->color);
    dirty |= changes[i].count != 0;
  }
  for (unsigned i = 0; i < plan.details; ++i) {
    const struct RfbDetail *t = &plan.tile[i];
    struct Region part = {box.x + t->x, box.y + t->y, t->w, t->h};
    const uint32_t *old = display + (size_t)part.y * stride + part.x;
    details[i] = trim_rectangle(old, stride, t->pixels, 16, part);
    dirty |= details[i].w != 0;
  }
  if (!dirty) return true;
  pthread_mutex_lock(&lock);
  for (unsigned i = 0; i < plan.bands; ++i)
    if (changes[i].count) apply_solid_locked(display, stride, changes[i], plan.solid[i].color);
  for (unsigned i = 0; i < plan.details; ++i) {
    struct Region part = details[i];
    if (!part.w) continue;
    const struct RfbDetail *t = &plan.tile[i];
    const uint32_t *src = t->pixels + (part.y - box.y - t->y) * 16 + (part.x - box.x - t->x);
    copy_browser_rows(display + (size_t)part.y * stride + part.x, stride, src, 16, part.w, part.h);
    mark_frame_damage(part.x, part.y, part.w, part.h);
  }
  preview_pending = true;
  pthread_mutex_unlock(&lock);
  return true;
}

static bool try_buffered_plan(uint32_t *display, unsigned stride, struct Region box, bool rre) {
  return commit_plan(display, stride, box, rre ? BUFFERED_RRE : BUFFERED_TILES);
}

static bool commit_buffered_bands(uint32_t *display, unsigned stride, struct Region box) {
  return try_buffered_plan(display, stride, box, false);
}

static bool session(void) {
  input_start = input_end = 0;
  preview_pending = false;
  preview_after = 0;
  unsigned char b[32];
  if (!readall(b, 12) || memcmp(b, "RFB 003.008\n", 12) || !send_message(b, 12) ||
      !readall(b, 1))
    return false;
  unsigned count = b[0];
  bool none = false;
  for (unsigned i = 0; i < count; i++) {
    if (!readall(b, 1))
      return false;
    if (b[0] == 1)
      none = true;
  }
  unsigned char one = 1;
  if (!none || !send_message(&one, 1) || !readall(b, 4) || be32(b) ||
      !send_message(&one, 1) || !readall(b, 24))
    return false;
  unsigned w = be16(b), h = be16(b + 2);
  if (!w || !h || w > RFB_FRAME_MAX_W || h > RFB_FRAME_MAX_H || !skip(be32(b + 20)))
    return false;
  unsigned char format[20] = {0, 0,   0, 0,   32, 24, 0, 1, 0, 255,
                              0, 255, 0, 255, 16, 8,  0, 0, 0, 0};
  /* 由桌面合成指標，讓滑鼠移動與 Chrome 畫格分開更新。 */
  unsigned char enc[] = {2, 0, 0, 7, 0, 0, 0, 1, 0, 0, 0, 5, 0, 0, 0, 2, 0, 0, 0, 0,
                         0xc0, 0xa1, 0xe5, 0xce, 0xff, 0xff, 0xff, 0x11,
                         0xff, 0xff, 0xfe, (uint8_t)RFB_EXTENDED_DESKTOP_SIZE};
  if (!send_message(format, sizeof format) || !send_message(enc, sizeof enc))
    return false;
  uint32_t *display = calloc((size_t)w * h, sizeof *display);
  if (!display)
    return false;
  uint32_t *rectangle = NULL;
  size_t capacity = 0;
  uint64_t scratch_deadline = 0;
  pthread_mutex_lock(&lock);
  pixels = display;
  pointer.needs_sync = true;
  width = w;
  height = h;
  notify_display();
  bool requested = request_frame();
  pthread_mutex_unlock(&lock);
  if (!requested)
    return false;
  for (;;) {
    trim_scratch(&rectangle, &capacity, scratch_deadline);
    if (!readall(b, 1))
      break;
    if (b[0] == 2)
      continue;
    if (b[0] == 3) {
      if (!read_clipboard())
        break;
      continue;
    }
    if (b[0] || !readall(b, 3))
      break;
    unsigned rects = be16(b + 1);
    if (rects > 8192)
      break;
    /* 請求可能在隱藏前已送出。從第一個矩形到整批結束，包含鎖外
       比對、CopyRect 及換尺寸，桌面都不能移動畫布內的像素。 */
    pthread_mutex_lock(&lock);
    receiving_frame = true;
    idle_canvas_restore(&idle_frame);
    pthread_mutex_unlock(&lock);
    unsigned image_rects = 0;
    uint64_t image_pixels = 0;
    bool used_large_scratch = false;
    for (unsigned i = 0; i < rects; i++) {
      if (!readall(b, 12))
        goto stop;
      unsigned x = be16(b), y = be16(b + 2), rw = be16(b + 4), rh = be16(b + 6);
      uint32_t encoding = be32(b+8);
      if (encoding == (uint32_t)RFB_EXTENDED_DESKTOP_SIZE) {
        if (!read_layout(x,y,rw,rh,&display,&w,&h)) goto stop;
        /* 整幀交換後原畫布會變成暫存區。縮小時先釋放超過新畫布的配置，
         * 使交換兩側的容量一致，避免再放大後依舊容量寫入較小的畫布。 */
        if (capacity > (size_t)w*h) release_scratch(&rectangle,&capacity);
        continue;
      }
      if (encoding == (uint32_t)-239) {
        uint64_t bytes = (uint64_t)(rw*4+(rw+7)/8)*rh;
        if (bytes > UINT32_MAX || !skip((unsigned)bytes)) goto stop;
        continue;
      }
      if (!rw || !rh || x + rw > w || y + rh > h)
        goto stop;
      ++image_rects;
      image_pixels += (uint64_t)rw * rh;
      if (encoding == 1) {
        if (!copy_rectangle(display, w, h, x, y, rw, rh))
          goto stop;
        continue;
      }
      /* 首張內容公布前只有接收執行緒使用畫布，可依實際列距直接解碼各區塊。 */
      if (!first_content) {
        if (!decode_rectangle(encoding, display + (size_t)y * w + x, rw, rh, w))
          goto stop;
        continue;
      }
      if (encoding == 2) {
        if (input_end - input_start < 8 && !refill_input(8))
          goto stop;
        /* 零個子矩形的 RRE 只含背景色。收齊後可在鎖內直接上色。 */
        uint32_t parts = be32(input_buffer.bytes + input_start);
        if (!parts) {
          uint32_t color;
          memcpy(&color, input_buffer.bytes + input_start + 4, sizeof color);
          input_start += 8;
          commit_solid(display,w,(struct Region){x,y,rw,rh},color);
          continue;
        }
        if (parts > rw * rh) goto stop;
        if (parts <= RFB_RRE_MAX_PARTS) {
          _Static_assert(8 + RFB_RRE_MAX_PARTS * 12 <= sizeof input_buffer.bytes,
                         "RRE 色塊規劃須能放入預讀區");
          size_t bytes = 8 + parts * 12;
          if (input_end - input_start < bytes && !refill_input(bytes)) goto stop;
          if (try_buffered_plan(display,w,(struct Region){x,y,rw,rh},true)) continue;
        }
      }
      size_t count = (size_t)rw * rh;
      if (!encoding && count <= sizeof input_buffer.words / sizeof *input_buffer.words) {
        size_t bytes = count * sizeof *display;
        if (input_end-input_start < bytes && !refill_input(bytes)) goto stop;
        /* 未對齊時借用已消耗的標頭空間，僅移動本矩形，後方封包保持原位。 */
        size_t aligned = input_start - input_start % sizeof *display;
        if (aligned != input_start)
          memmove(input_buffer.bytes + aligned, input_buffer.bytes + input_start, bytes);
        const uint32_t *raw = input_buffer.words + aligned / sizeof *display;
        commit_rectangle(display,raw,NULL,w,h,(struct Region){x,y,rw,rh});
        input_start += bytes;
        continue;
      } else if (encoding == 5) {
        uint32_t color;
        if (buffered_solid_tile(rw,rh,&color)) {
          commit_solid(display,w,(struct Region){x,y,rw,rh},color);
          continue;
        }
        struct Region box = {x,y,rw,rh};
        if (count >= RFB_FINE_MIN_PIXELS ? commit_plan(display,w,box,STREAM_TILES)
                                        : commit_buffered_bands(display,w,box)) continue;
      }
      if (count > capacity) {
        uint32_t *larger = realloc(rectangle, count * sizeof *rectangle);
        if (!larger)
          goto stop;
        rectangle = larger;
        capacity = count;
        atomic_store(&scratch_bytes,capacity*sizeof *rectangle);
      }
      if (!decode_rectangle(encoding, rectangle, rw, rh, rw))
        goto stop;
      used_large_scratch |= renew_scratch(count, capacity);
      display = commit_rectangle(display,rectangle,&rectangle,w,h,(struct Region){x,y,rw,rh});
    }
    if (used_large_scratch)
      scratch_deadline = monotonic_ms() + RFB_SCRATCH_IDLE_MS;
    bool repaint = preview_pending;
    preview_pending = false;
    pthread_mutex_lock(&lock);
    receiving_frame = false;
    if (image_rects) {
      ++counters.batches;
      counters.rectangles += image_rects;
      counters.pixels += image_pixels;
    }
    if (rects) {
      if (!first_content) {
        uint32_t background = display[0] & 0xffffff;
        unsigned different = 0;
        for (unsigned y = 0; y < h && !first_content; y += 5)
          for (unsigned x = 0; x < w; x += 5)
            if ((display[(size_t)y * w + x] & 0xffffff) != background &&
                ++different >= 64) {
              release_previous_frame();
              first_content = true;
              break;
            }
        repaint = first_content;
      }
      /* 載入動畫由桌面計時器更新。就緒前收到的空白畫面只需繼續要求下一批。 */
      if (repaint)
        notify_display();
    }
    refresh_inflight = false;
    requested = request_viewport() && request_frame();
    pthread_mutex_unlock(&lock);
    if (!requested)
      break;
  }
stop:
  release_scratch(&rectangle,&capacity);
  return false;
}
static void *receive(void *unused) {
  (void)unused;
  session();
  shutdown(outgoing[0], SHUT_RDWR);
  shutdown(linkfd, SHUT_RDWR);
  pthread_mutex_lock(&lock);
  cancel_clipboard_transfer();
  shared_clipboard.enabled = false;
  failed = true;
  notify_display();
  pthread_mutex_unlock(&lock);
  return NULL;
}
static bool start_transport(void) {
  if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, outgoing) ||
      pthread_create(&writer, NULL, transmit, NULL))
    return false;
  writer_running = true;
  if (pthread_create(&reader, NULL, receive, NULL))
    return false;
  joined = false;
  return true;
}
static void disconnect_display(void) {
  browser_image_close();
  if (linkfd >= 0)
    shutdown(linkfd, SHUT_RDWR);
  if (outgoing[0] >= 0)
    shutdown(outgoing[0], SHUT_RDWR);
  if (!joined) {
    pthread_join(reader, NULL);
    joined = true;
  }
  if (writer_running) {
    pthread_join(writer, NULL);
    writer_running = false;
  }
  for (unsigned i = 0; i < sizeof outgoing / sizeof *outgoing; i++) {
    if (outgoing[i] >= 0)
      close(outgoing[i]);
    outgoing[i] = -1;
  }
  if (update_fd >= 0) {
    close(update_fd);
    update_fd = -1;
  }
  if (linkfd >= 0) {
    close(linkfd);
    linkfd = -1;
  }
  if (url_fd >= 0) {
    close(url_fd);
    url_fd = -1;
  }
  explicit_bzero(&mail_link,sizeof mail_link);
  if (download_fd >= 0) {
    shutdown(download_fd,SHUT_RDWR);
    close(download_fd);
    download_fd = -1;
  }
  if (file_transfer.worker > 0) file_transfer.abandoned = true;
  file_transfer.notice = 0;
  file_transfer.can_upload = false;
  release_previous_frame();
  idle_canvas_clear(&idle_frame);
  receiving_frame = false;
  free(pixels);
  pixels = NULL;
  width = height = 0;
  frame_damage.count = 0;
  first_content = false;
  refresh_visible = refresh_inflight = refresh_incremental = false;
  memset(&viewport,0,sizeof viewport);
  memset(&pointer,0,sizeof pointer);
  cancel_clipboard_transfer();
  shared_clipboard.enabled = false;
  shift = control_down = false;
  key_modifiers = 0;
  failed = changed = false;
}
static bool url_control_available(void) {
  return access("/var/lib/agenticos-dev/browser/url-open-v1", R_OK) == 0;
}
static bool download_control_available(void) {
  return access(download_helper,X_OK) == 0 &&
         access("/var/lib/agenticos-dev/browser/download-export-v1",R_OK) == 0;
}
static bool inherit_endpoint(int fd,int target) {
  if (fd < 0) return true;
  if (dup2(fd,target) < 0 || fcntl(target,F_SETFD,0) < 0) return false;
  if (fd != target) close(fd);
  return true;
}
static void clear_urls(void) {
  explicit_bzero(url_queue+url_start,url_end-url_start);
  url_start = url_end = 0;
}
void browser_close(void) {
  webview_defer_prewarm(false);
  reopen = false;
  clear_urls();
  browser_image_close();
  if (audio_worker > 0) kill(audio_worker,SIGTERM);
  if (closing)
    return;
  if (child <= 0) {
    disconnect_display();
    return;
  }
  closing = true;
  close_time = hal.millis();
  pthread_mutex_lock(&lock);
  cancel_clipboard_transfer();
  release_pointer();
  refresh_visible = false;
  bool ready = first_content && !failed;
  pthread_mutex_unlock(&lock);
  if (!ready) {
    disconnect_display();
    return;
  }
  // 先讓 Chrome 關閉彈出視窗與主視窗，保持 RFB 可用直到設定磁碟寫完。
  key_event(0xff1b, true);
  key_event(0xff1b, false);
  key_event(0xffe3, true);
  key_event(0xffe1, true);
  key_event('W', true);
  key_event('W', false);
  key_event(0xffe1, false);
  key_event(0xffe3, false);
}
static void start_browser(enum BrowserService media) {
  webview_defer_prewarm(true);
  if (!closing && linkfd >= 0 && streaming != media)
    browser_close();
  if (closing) {
    reopen = true;
    reopen_streaming = media;
    opened = hal.millis();
    return;
  }
  if (linkfd >= 0)
    return;
  streaming = media;
  opened = hal.millis();
  int s[2];
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, s)) {
    failed = true;
    return;
  }
  int urls[2] = {-1,-1};
  if (!media && url_control_available() &&
      socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,urls))
    urls[0] = urls[1] = -1;
  int files[2] = {-1,-1};
  if (!media && download_control_available() &&
      socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,files))
    files[0] = files[1] = -1;
  int images[2] = {-1,-1};
  if (!media && access("/var/lib/agenticos-dev/browser/clipboard-image-v1",R_OK) == 0 &&
      socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,images))
    images[0] = images[1] = -1;
  int audio[2] = {-1,-1};
  char *spatial = !access("/usr/bin/aplay",X_OK) ? audio_spatial_profile() : NULL;
  if (audio_worker <= 0 && (spatial || !access("/opt/agenticos/voice/play",X_OK)) &&
      !access("/var/lib/agenticos-dev/browser/audio-pcm-v1",R_OK) &&
      socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,audio))
    audio[0] = audio[1] = -1;
  if (audio[0] < 0) spatial = NULL;
  child = fork();
  if (!child) {
    close(s[0]);
    if (urls[0] >= 0) close(urls[0]);
    if (files[0] >= 0) close(files[0]);
    if (images[0] >= 0) close(images[0]);
    if (audio[0] >= 0) close(audio[0]);
    if (setsid() < 0 || dup2(s[1], 0) < 0 || dup2(s[1], 1) < 0)
      _exit(126);
    if (s[1] > 2)
      close(s[1]);
    if (!inherit_endpoint(urls[1],BROWSER_URL_FD) || !inherit_endpoint(files[1],BROWSER_DOWNLOAD_FD) ||
        !inherit_endpoint(images[1],BROWSER_IMAGE_FD) || !inherit_endpoint(audio[1],BROWSER_AUDIO_FD))
      _exit(126);
    const struct passwd *u =
        geteuid() ? getpwuid(geteuid()) : getpwnam("agenticos-browser");
    if (!u || !u->pw_uid)
      _exit(126);
    if (geteuid() == 0 && (initgroups(u->pw_name, u->pw_gid) ||
                           setgid(u->pw_gid) || setuid(u->pw_uid)))
      _exit(126);
    if (prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() == 1 || chdir(u->pw_dir))
      _exit(126);
    char home[512];
    snprintf(home, sizeof home, "HOME=%s", u->pw_dir);
    char *env[9] = {home,"LANG=C.UTF-8","PATH=/usr/local/bin:/usr/bin:/bin"};
    unsigned next = 3;
    if (urls[1] >= 0) env[next++] = "AGENTICOS_CHROME_OPEN_FD=5";
    if (files[1] >= 0) env[next++] = "AGENTICOS_CHROME_DOWNLOAD_FD=6";
    if (images[1] >= 0) env[next++] = "AGENTICOS_CHROME_IMAGE_FD=7";
    if (audio[1] >= 0) env[next++] = "AGENTICOS_CHROME_AUDIO_FD=8";
    if (spatial) env[next] = "AGENTICOS_CHROME_SURROUND=1";
    if (media)
      execle("/opt/agenticos/agenticos","agenticos","--streaming-webview",media == BROWSER_SPOTIFY ? "spotify" : "netflix",(char *)NULL,env);
    else execle("/usr/local/libexec/agenticos-chrome", "agenticos-chrome", (char *)NULL, env);
    _exit(127);
  }
  close(s[1]);
  if (urls[1] >= 0) close(urls[1]);
  if (files[1] >= 0) close(files[1]);
  if (images[1] >= 0) close(images[1]);
  if (audio[1] >= 0) close(audio[1]);
  if (audio[0] >= 0) {
    if (child > 0) {
      char *args[] = {"agenticos","--browser-audio-pcm",spatial,NULL};
      int output = -1;
      audio_worker = desktop_start_file_input("/opt/agenticos/agenticos",args,audio[0],&output);
      if (output >= 0) close(output);
    }
    close(audio[0]);
  }
  url_fd = urls[0];
  download_fd = files[0];
  browser_image_attach(images[0]);
  file_transfer.can_upload = download_fd >= 0 &&
      access("/var/lib/agenticos-dev/browser/upload-stage-v1",R_OK) == 0;
  linkfd = s[0];
  counters = (struct BrowserCounters){.session = monotonic_ms()};
  failed = false;
  update_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  refresh_visible = linux_screen_awake() && window_content_visible(WIN_BROWSER);
  if (child < 0 || !start_transport()) {
    browser_close();
    failed = true;
    return;
  }
}
void browser_open(void) { start_browser(BROWSER_NORMAL); }
static struct BrowserBuffers buffers_locked(void) {
  uint64_t bytes=pixels ? (uint64_t)width*height*sizeof *pixels : 0;
  return (struct BrowserBuffers){
    .frame=bytes-idle_frame.released,
    .previous=previous_frame.data ? (uint64_t)previous_frame.w*previous_frame.h*sizeof *pixels : 0,
    .scratch=atomic_load(&scratch_bytes),
    .hidden_canvas=refresh_visible ? 0 : bytes,
    .reclaimed=idle_frame.released
  };
}
struct BrowserBuffers browser_buffers(void) {
  pthread_mutex_lock(&lock);
  struct BrowserBuffers buffers=buffers_locked();
  pthread_mutex_unlock(&lock);
  return buffers;
}
unsigned browser_performance(unsigned char *payload,unsigned version) {
  if (version<1 || version>3) return 0;
  pthread_mutex_lock(&lock);
  bool ready = linkfd >= 0 && (first_content || (version>=2 && previous_frame.data)) && !failed && !closing;
  struct BrowserBuffers b=buffers_locked();
  /* 第二版以非零容量識別首幀。整張單色畫布都歸還時提供原始容量。 */
  if (version==2 && !b.frame) b.frame=b.reclaimed;
  uint64_t data[] = {streaming, counters.session, monotonic_ms(), refresh_visible,
                     counters.batches, counters.rectangles, counters.pixels, counters.redraws,
                     b.frame,b.previous,b.scratch,b.hidden_canvas,b.reclaimed};
  pthread_mutex_unlock(&lock);
  if (!ready) return 0;
  _Static_assert(sizeof data + 2 == BROWSER_PERF_V3_BYTES, "browser counter layout");
  unsigned length=version==1 ? BROWSER_PERF_BYTES : version==2 ? BROWSER_PERF_V2_BYTES : BROWSER_PERF_V3_BYTES;
  payload[0] = 0;
  payload[1] = version;
  for (unsigned i=0; i<(length-2)/8; ++i)
    for (unsigned j=0; j<8; ++j)
      payload[2+i*8+j] = (unsigned char)(data[i] >> (56-j*8));
  return length;
}

#include "../monitor/gpu-clients.h"
void browser_gpu_root(struct GpuRoots *roots) {
  if (child>0 && !closing) {
    roots->browser=child;
    roots->app=streaming;
  }
}
void browser_status(unsigned char payload[9]) {
  enum { CLOSED, STARTING, STREAMING, CLOSING, FAILED };
  pthread_mutex_lock(&lock);
  unsigned state = closing ? CLOSING : failed ? FAILED : linkfd < 0 ? CLOSED :
                   first_content ? STREAMING : STARTING;
  unsigned w = state == STREAMING ? width : 0, h = state == STREAMING ? height : 0;
  bool channel = !streaming && url_fd >= 0 && (state == STARTING || state == STREAMING);
  unsigned char data[] = {0, 1, streaming, state, channel, w >> 8, w, h >> 8, h};
  pthread_mutex_unlock(&lock);
  memcpy(payload, data, sizeof data);
}
enum BrowserService browser_service(void) { return (closing && reopen) ? reopen_streaming : streaming; }
bool browser_streaming(void) { return browser_service() != BROWSER_NORMAL; }
const char *browser_streaming_id(void) {
  return browser_service() == BROWSER_SPOTIFY ? SPOTIFY_APP_ID : NETFLIX_APP_ID;
}
unsigned char browser_open_streaming(enum BrowserService service) {
  if (service != BROWSER_NETFLIX && service != BROWSER_SPOTIFY) return 3;
  if (screen_guard_active() || power_waiting()) return 4;
  if (access(service == BROWSER_SPOTIFY ? "/var/lib/agenticos-dev/browser/streaming-spotify-v1" :
             "/var/lib/agenticos-dev/browser/streaming-webview-v1",R_OK) != 0) return 3;
  pthread_mutex_lock(&lock);
  bool broken = failed;
  pthread_mutex_unlock(&lock);
  if (broken && !closing) browser_close();
  window_open(WIN_BROWSER);
  start_browser(service);
  desktop_invalidate();
  pthread_mutex_lock(&lock);
  broken = failed;
  pthread_mutex_unlock(&lock);
  return broken && !closing ? 4 : 0;
}
unsigned char browser_open_url(const char *url) {
  size_t length = strnlen(url,BROWSER_URL_LIMIT+1);
  size_t prefix = !strncmp(url,"https://",8) ? 8 : !strncmp(url,"http://",7) ? 7 : 0;
  if (!prefix || length <= prefix || length > BROWSER_URL_LIMIT ||
      strchr("/?#",url[prefix])) return 4;
  for (size_t i = prefix; i < length; ++i)
    if ((unsigned char)url[i] <= 32 || (unsigned char)url[i] >= 127 || url[i] == '\\') return 4;
  if (!url_control_available()) return 3;
  pthread_mutex_lock(&lock);
  bool broken = failed;
  pthread_mutex_unlock(&lock);
  if (broken && !closing) browser_close();
  if (linkfd >= 0 && url_fd < 0 && !closing && !streaming) return 3;
  if (length+1 > sizeof url_queue-(url_end-url_start)) return 4;
  window_open(WIN_BROWSER);
  browser_open();
  if (url_fd < 0 && !reopen) return 4;
  if (length+1 > sizeof url_queue-url_end) {
    size_t pending = url_end-url_start;
    memmove(url_queue,url_queue+url_start,pending);
    explicit_bzero(url_queue+pending,url_end-pending);
    url_end = pending;
    url_start = 0;
  }
  memcpy(url_queue+url_end,url,length);
  url_end += length;
  url_queue[url_end++] = '\n';
  return 0;
}
static void send_urls(void) {
  if (url_fd < 0 || url_start == url_end) return;
  ssize_t length;
  do length = send(url_fd,url_queue+url_start,url_end-url_start,MSG_DONTWAIT|MSG_NOSIGNAL);
  while (length < 0 && errno == EINTR);
  if (length > 0) {
    explicit_bzero(url_queue+url_start,(size_t)length);
    url_start += (size_t)length;
    if (url_start == url_end) url_start = url_end = 0;
  } else if (length >= 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
    close(url_fd);
    url_fd = -1;
    clear_urls();
  }
}
static void receive_mail_links(bool foreground) {
  if (!foreground && mail_link.used) mail_link.drop = true;
  if (url_fd < 0) return;
  unsigned char bytes[BROWSER_URL_LIMIT+1];
  ssize_t size;
  do size = recv(url_fd,bytes,sizeof bytes,MSG_DONTWAIT); while (size < 0 && errno == EINTR);
  for (ssize_t i = 0; i < size; ++i) {
    unsigned char byte = bytes[i];
    if (byte == '\n') {
      if (foreground && !mail_link.drop && mail_link.used) {
        mail_link.line[mail_link.used] = 0;
        app_view_open_mailto(mail_link.line);
      }
      explicit_bzero(mail_link.line,mail_link.used);
      mail_link.used = 0;
      mail_link.drop = false;
    } else if (!foreground || byte <= 32 || byte >= 127 || mail_link.used == BROWSER_URL_LIMIT) {
      mail_link.drop = true;
    } else if (!mail_link.drop) {
      mail_link.line[mail_link.used++] = (char)byte;
    }
  }
  if (size > 0) explicit_bzero(bytes,(size_t)size);
}
void browser_screen_changed(bool awake) {
  bool visible = awake && window_content_visible(WIN_BROWSER);
  pthread_mutex_lock(&lock);
  if (!awake) {
    cancel_clipboard_transfer();
    release_pointer();
  }
  refresh_visible = visible && !closing;
  request_viewport();
  request_frame();
  pthread_mutex_unlock(&lock);
  if (!awake) browser_image_revoke(monotonic_ms());
}
static void transfer_notice(unsigned message) {
  file_transfer.notice = message;
  file_transfer.notice_until = hal.millis()+8000;
  desktop_invalidate();
}
static void start_file_transfer(char *const args[],bool uploading) {
  file_transfer.notice = 0;
  file_transfer.worker = desktop_start_file_input(download_helper,args,download_fd,&file_transfer.output);
  file_transfer.uploading = uploading;
  file_transfer.abandoned = false;
  if (file_transfer.worker < 0)
    transfer_notice(uploading ? T_browser_upload_failed : T_browser_import_failed);
  else desktop_invalidate();
}
static void import_downloads(void) {
  if (file_transfer.worker > 0) return;
  file_transfer.notice = 0;
  if (download_fd < 0) {
    key_event(0xffe3,true);
    key_event('j',true);
    key_event('j',false);
    key_event(0xffe3,false);
    return;
  }
  char *args[] = {"agenticos-chrome-downloads","import",NULL};
  start_file_transfer(args,false);
}
static bool can_stage_files(void) {
  return download_fd >= 0 && file_transfer.can_upload;
}
static void stage_files(const char *directory,const char *const *names,size_t count,void *context) {
  (void)context;
  if (!count || count > FILE_PICKER_CHOICE_LIMIT || closing || screen_guard_active() ||
      !can_stage_files() || file_transfer.worker > 0) return;
  char *args[4+FILE_PICKER_CHOICE_LIMIT] = {"agenticos-chrome-downloads","stage",(char *)directory};
  for (size_t i=0; i<count; ++i) args[3+i] = (char *)names[i];
  start_file_transfer(args,true);
}
static void pick_upload_files(void) {
  if (can_stage_files() && file_transfer.worker <= 0 && !screen_guard_active())
    file_picker_open_many(WIN_BROWSER,".","*",FILE_PICKER_CHOICE_LIMIT,stage_files,NULL);
}
static void poll_file_transfer(bool active) {
  if (file_transfer.notice && hal.millis() >= file_transfer.notice_until) {
    file_transfer.notice = 0;
    desktop_invalidate();
  }
  if (file_transfer.worker <= 0) return;
  int status;
  pid_t done = waitpid(file_transfer.worker,&status,WNOHANG);
  if (!done || (done < 0 && errno == EINTR)) return;
  file_transfer.worker = 0;
  char path[PATH_MAX+1];
  size_t bytes = 0;
  while (bytes+1 < sizeof path) {
    ssize_t part = recv(file_transfer.output,path+bytes,sizeof path-1-bytes,MSG_DONTWAIT);
    if (part < 0 && errno == EINTR) continue;
    if (part <= 0) break;
    bytes += (size_t)part;
  }
  close(file_transfer.output);
  file_transfer.output = -1;
  if (file_transfer.abandoned) return;
  bool success = done > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
  if (!success && (done < 0 || !WIFEXITED(status) || WEXITSTATUS(status) == 2) && download_fd >= 0) {
    close(download_fd);
    download_fd = -1;
  }
  if (file_transfer.uploading) {
    if (active) transfer_notice(success ? T_browser_upload_ready : T_browser_upload_failed);
  } else if (success && bytes > 1 && path[0] == '/' && path[bytes-1] == '\n') {
    path[bytes-1] = 0;
    if (active) files_open_directory(path);
  } else transfer_notice(T_browser_import_failed);
  desktop_invalidate();
}
void browser_poll(void) {
  if (audio_worker > 0) {
    pid_t reaped = waitpid(audio_worker,NULL,WNOHANG);
    if (reaped == audio_worker || (reaped < 0 && errno == ECHILD)) audio_worker = 0;
  }
  if (closing) {
    if (waitpid(child, NULL, WNOHANG) == child) {
      disconnect_display();
      child = 0;
      closing = false;
      if (reopen) {
        reopen = false;
        start_browser(reopen_streaming);
      }
    } else {
      uint64_t age = hal.millis() - close_time;
      if (linkfd >= 0 && age > 45000)
        disconnect_display();
      if (age > 100000) {
        int sig = age > 110000 ? SIGKILL : SIGTERM;
        kill(-child, sig);
        kill(child, sig);
      }
    }
  }
  bool active = linux_screen_awake() && !screen_guard_active() && !closing;
  poll_file_transfer(active && !power_waiting());
  bool visible = active && window_content_visible(WIN_BROWSER);
  pthread_mutex_lock(&lock);
  if (!active) {
    cancel_clipboard_transfer();
    release_pointer();
  }
  if (visible && !failed) queue_pointer_motion();
  uint64_t now = monotonic_ms();
  if (shared_clipboard.offer && now >= shared_clipboard.offer_until)
    clear_clipboard_offer();
  char *copied = shared_clipboard.received;
  uint64_t revision = shared_clipboard.revision;
  shared_clipboard.received = NULL;
  refresh_visible = visible && !closing;
  request_viewport();
  request_frame();
  /* 隱藏時保留一個通知。重新顯示時，即使客體沒有再送資料也能取得最新畫面。 */
  bool repaint = changed && visible;
  /* 網址通道獨立於畫面協商。先排入啟動網址，避免另開首頁。 */
  bool can_send_urls = !failed && !closing && !streaming;
  bool url_ready = width && !failed && !closing;
  if (repaint) {
    if (update_fd >= 0) {
      eventfd_t count;
      while (eventfd_read(update_fd, &count) < 0 && errno == EINTR) {}
    }
    changed = false;
    if (first_content && !failed && !closing) ++counters.redraws;
    if (frame_damage.count && !failed && !closing && first_content)
      repaint = !linux_refresh_browser_frame(pixels, width, height, &frame_damage);
    frame_damage.count = 0;
  }
  pthread_mutex_unlock(&lock);
  bool available = active && !power_waiting() && url_ready;
  bool pending = browser_image_importing() || browser_image_pasting();
  if (!active || power_waiting()) browser_image_revoke(now);
  enum BrowserImageResult image = browser_image_poll(now,available && window_focus() == WIN_BROWSER);
  if (pending && image == BROWSER_IMAGE_UNCHANGED &&
      !browser_image_importing() && !browser_image_pasting()) desktop_invalidate();
  switch (image) {
    case BROWSER_IMAGE_READY: desktop_invalidate(); break;
    case BROWSER_IMAGE_IMPORTED: transfer_notice(T_browser_image_copied); break;
    case BROWSER_IMAGE_PASTE_READY:
      clipboard_key(true,control_down);
      desktop_invalidate();
      break;
    case BROWSER_IMAGE_IMPORT_FAILED: transfer_notice(T_browser_image_empty); break;
    case BROWSER_IMAGE_PASTE_FAILED: transfer_notice(T_browser_image_paste_failed); break;
    case BROWSER_IMAGE_UNCHANGED: break;
  }
  if (copied) {
    if (revision == clipboard_files.revision) clipboard_copy(copied);
    explicit_bzero(copied,strlen(copied));
    free(copied);
  }
  if (can_send_urls) send_urls();
  receive_mail_links(available && visible && window_focus() == WIN_BROWSER);
  if (repaint)
    desktop_invalidate();
}
unsigned browser_action_caption(enum BrowserAction action) {
  switch (action) {
  case BROWSER_DOWNLOADS: return download_fd >= 0 ? T_browser_import_downloads : T_browser_downloads;
  case BROWSER_UPLOAD: return T_browser_upload;
  case BROWSER_IMAGE: return T_browser_image_import;
  case BROWSER_COPY: return T_clipboard_copy;
  case BROWSER_PASTE: return T_clipboard_paste;
  default: return 0;
  }
}
bool browser_action_can(enum BrowserAction action) {
  if (closing || !linux_screen_awake() || screen_guard_active() || power_waiting()) return false;
  if (streaming && action != BROWSER_COPY && action != BROWSER_PASTE) return false;
  pthread_mutex_lock(&lock);
  bool ready = width && first_content && !failed;
  pthread_mutex_unlock(&lock);
  if (!ready) return false;
  switch (action) {
  case BROWSER_DOWNLOADS: return file_transfer.worker <= 0;
  case BROWSER_UPLOAD: return can_stage_files() && file_transfer.worker <= 0;
  case BROWSER_IMAGE: return browser_image_available() && !browser_image_importing() && !browser_image_pasting();
  case BROWSER_COPY: return true;
  case BROWSER_PASTE: return !browser_image_pasting();
  default: return false;
  }
}
void browser_action_run(enum BrowserAction action) {
  if (!browser_action_can(action)) return;
  switch (action) {
  case BROWSER_DOWNLOADS: import_downloads(); break;
  case BROWSER_UPLOAD: pick_upload_files(); break;
  case BROWSER_IMAGE:
    if (browser_image_import(monotonic_ms())) {
      pthread_mutex_lock(&lock);
      cancel_clipboard_transfer();
      pthread_mutex_unlock(&lock);
      desktop_invalidate();
    }
    break;
  case BROWSER_COPY: case BROWSER_PASTE: browser_clipboard_shortcut(action == BROWSER_PASTE,false); break;
  default: break;
  }
}
/* 呼叫端持有接收鎖，直到繪圖完成。 */
static struct BrowserFrame visible_frame(void) {
  idle_canvas_restore(&idle_frame);
  return first_content ? (struct BrowserFrame){pixels,width,height} : previous_frame;
}
void browser_draw(int w, int h) {
  pthread_mutex_lock(&lock);
  set_viewport(w,h);
  struct BrowserFrame frame = visible_frame();
  if (frame.data && !closing && !failed) {
    linux_draw_browser_frame(w,h,frame.data,frame.w,frame.h);
  } else {
    rect(0,0,w,h,BG);
    if (!closing && failed)
      label(20, 30, tr(streaming == BROWSER_SPOTIFY ? T_spotify_unavailable : streaming ? T_netflix_unavailable : T_browser_unavailable), DIM, 1, w - 15);
    else
      window_draw_loading(WIN_BROWSER,
                          tr(width && !closing ? T_wait_first_frame :
                             browser_service() == BROWSER_SPOTIFY ? T_spotify_starting : browser_streaming() ? T_netflix_starting : T_browser_starting),
                          opened, w);
  }
  pthread_mutex_unlock(&lock);
  unsigned progress = 0;
  if (file_transfer.worker > 0 && !file_transfer.abandoned)
    progress = file_transfer.uploading ? T_browser_upload_progress : T_browser_import_progress;
  else if (browser_image_importing() || browser_image_pasting())
    progress = T_browser_image_working;
  unsigned caption = progress ? progress : file_transfer.notice;
  if (caption) {
    linux_protect_retained_regions();
    const char *message = tr(caption);
    int inset = progress ? 30 : 12;
    int notice_width = text_width(message)+inset+12;
    if (notice_width > w-24) notice_width = w-24;
    control_card(12,h-38,notice_width,30);
    if (progress) linux_activity(20,h-38+(30-ACTIVITY_SIZE)/2,ACCENT);
    row_label(12+inset,h-38,notice_width-inset-12,30,message,INK,1,false);
  }
}
static void key_event(unsigned key, bool down) {
  pthread_mutex_lock(&lock);
  bool ready = width && !failed;
  pthread_mutex_unlock(&lock);
  if (linkfd < 0 || !ready)
    return;
  unsigned char b[8] = {4, down, 0, 0, key >> 24, key >> 16, key >> 8, key};
  send_message(b, sizeof b);
}
static void clipboard_key(bool paste,bool ctrl) {
  if (!ctrl) key_event(0xffe3,true);
  key_event(paste ? 'v' : 'c',true);
  key_event(paste ? 'v' : 'c',false);
  if (!ctrl) key_event(0xffe3,false);
}
void browser_clipboard_shortcut(bool paste,bool ctrl) {
  if (closing || !linux_screen_awake() || screen_guard_active() || power_waiting()) return;
  uint64_t now = monotonic_ms();
  if (paste && clipboard_image(NULL)) {
    if (browser_image_pasting()) return;
    if (browser_image_paste(now)) {
      pthread_mutex_lock(&lock);
      cancel_clipboard_transfer();
      pthread_mutex_unlock(&lock);
      desktop_invalidate();
    } else transfer_notice(T_browser_image_paste_failed);
    return;
  }
  browser_image_invalidate(now);
  pthread_mutex_lock(&lock);
  bool shared = shared_clipboard.enabled && !failed;
  if (shared && !paste) {
    if (now >= shared_clipboard.copy_until) shared_clipboard.requested = 0;
    clear_clipboard_receive();
    clear_clipboard_offer();
    if (!++shared_clipboard.gesture) ++shared_clipboard.gesture;
    shared_clipboard.copy_until = now+RFB_CLIPBOARD_TIMEOUT_MS;
    shared_clipboard.revision = clipboard_files.revision;
    shared_clipboard.announced = false;
  }
  pthread_mutex_unlock(&lock);
  if (shared && paste) {
    char text[CLIPBOARD_CAPACITY];
    if (clipboard_paste(text)) {
      uint8_t *message = malloc(RFB_CLIPBOARD_WIRE_MAX);
      size_t bytes = message ? rfb_clipboard_encode(message,text) : 0;
      pthread_mutex_lock(&lock);
      clear_clipboard_offer();
      if (bytes && shared_clipboard.enabled && clipboard_message(RFB_CLIPBOARD_NOTIFY)) {
        shared_clipboard.offer = message;
        shared_clipboard.offer_bytes = bytes;
        shared_clipboard.offer_until = monotonic_ms()+RFB_CLIPBOARD_TIMEOUT_MS;
        message = NULL;
      }
      pthread_mutex_unlock(&lock);
      if (message) explicit_bzero(message,bytes);
      free(message);
    }
    explicit_bzero(text,sizeof text);
  }
  clipboard_key(paste,ctrl);
}
void browser_enter(void) {
  key_event(0xff0d, true);
  key_event(0xff0d, false);
}
void browser_press(int x,int y,int w,int h) {
  if (closing)
    return;
  pthread_mutex_lock(&lock);
  bool broken = failed;
  pthread_mutex_unlock(&lock);
  if (broken) {
    browser_close();
    start_browser(streaming);
    return;
  }
  if (browser_image_pasting()) browser_image_invalidate(monotonic_ms());
  pthread_mutex_lock(&lock);
  struct BrowserPoint at;
  if (!pointer.left && pointer_position(x,y,w,h,false,&at)) send_left_button(at,true);
  pthread_mutex_unlock(&lock);
}
static unsigned browser_modifier_bit(unsigned key) {
  switch (key) {
  case KEY_LEFT_SHIFT: return 1u<<0;
  case KEY_RIGHT_SHIFT: return 1u<<1;
  case KEY_LEFT_CTRL: return 1u<<2;
  case KEY_RIGHT_CTRL: return 1u<<3;
  case KEY_LEFT_ALT: return 1u<<4;
  case KEY_RIGHT_ALT: return 1u<<5;
  case KEY_LEFT_SUPER: return 1u<<6;
  case KEY_RIGHT_SUPER: return 1u<<7;
  default: return 0;
  }
}

bool browser_key(unsigned key, bool down) {
  if (closing)
    return true;
  static const char lower[] =
      "\0\0"
      "1234567890-=\0\0qwertyuiop[]\0\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
  static const char upper[] =
      "\0\0!@#$%^&*()_+\0\0QWERTYUIOP{}\0\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
  unsigned modifier = browser_modifier_bit(key);
  if (modifier) {
    key_modifiers = down ? key_modifiers | modifier : key_modifiers & ~modifier;
    shift = (key_modifiers & 3u) != 0;
    control_down = (key_modifiers & 12u) != 0;
  }
  unsigned sym = 0;
  switch (key) {
  case KEY_LEFT_CTRL:
    sym = 0xffe3;
    break;
  case KEY_RIGHT_CTRL:
    sym = 0xffe4;
    break;
  case KEY_LEFT_SHIFT:
    sym = 0xffe1;
    break;
  case KEY_RIGHT_SHIFT:
    sym = 0xffe2;
    break;
  case KEY_LEFT_ALT:
    sym = 0xffe9;
    break;
  case KEY_RIGHT_ALT:
    sym = 0xffea;
    break;
  case KEY_LEFT_SUPER:
    sym = 0xffeb;
    break;
  case KEY_RIGHT_SUPER:
    sym = 0xffec;
    break;
  default:
    sym = navigation_keysym(key);
    if (sym) break;
    if (key < sizeof lower - 1)
      sym = (unsigned char)(shift ? upper : lower)[key];
    else sym = (unsigned char)keypad_character(key);
  }
  if (sym && down && sym != 0xffe3 && sym != 0xffe4 && browser_image_pasting())
    browser_image_invalidate(monotonic_ms());
  if (sym)
    key_event(sym, down);
  return true;
}

void browser_release_sticky_modifier(unsigned key) {
  if (key_modifiers & browser_modifier_bit(key)) browser_key(key,false);
}
