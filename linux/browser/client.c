#define _GNU_SOURCE
#include "client.h"
#include "clipboard-wire.h"
#include "image-clipboard.h"
#include "../activity.h"
#include "../app-view.h"
#include "../audio-spatial.h"
#include "../file-picker.h"
#include "../files-view.h"
#include "../graphics/damage.h"
#include "../graphics/pixels.h"
#include "../controls.h"
#include "../keyboard.h"
#include "../navigation-keys.h"
#include "../monitor-view.h"
#include "../power.h"
#include "../surface.h"
#include "../webview/client.h"
#include "../windows.h"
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
  bool positioned, left, pending, queued;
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
static uint8_t incoming[16384];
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
  free(*rectangle);
  *rectangle = NULL;
  *capacity = 0;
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
/* 保留尚未消耗的片段，補齊目前要檢查的短標頭。 */
static bool refill_input(size_t minimum) {
  size_t left = input_end - input_start;
  if (left)
    memmove(incoming, incoming + input_start, left);
  input_start = 0;
  input_end = left;
  while (input_end < minimum) {
    ssize_t n = receive_pixels(incoming + input_end, sizeof incoming - input_end);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      return false;
    input_end += (size_t)n;
  }
  return true;
}
static bool readall(void *ptr, size_t n) {
  /* Hextile 的格旗標和數量各佔一個位元組，大多已由 socket 預讀。 */
  if (n == 1 && input_start < input_end) {
    *(uint8_t *)ptr = incoming[input_start++];
    return true;
  }
  char *s = ptr;
  while (n) {
    if (input_start == input_end && !refill_input(1))
      return false;
    size_t take = input_end - input_start < n ? input_end - input_start : n;
    memcpy(s, incoming + input_start, take);
    s += take;
    n -= take;
    input_start += take;
  }
  return true;
}
/* 原始矩形可直接收進目標。先消耗讀取封包標頭時已經預讀的畫素。 */
static bool read_raw_pixels(void *ptr, size_t n) {
  if (n < sizeof incoming)
    return readall(ptr, n);
  size_t buffered = input_end - input_start;
  memcpy(ptr, incoming + input_start, buffered);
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
  input_start = (size_t)(input->next - incoming);
  if (minimum > sizeof incoming || !refill_input(minimum))
    return false;
  input->next = incoming + input_start;
  input->available = input_end - input_start;
  return true;
}

static bool decode_rectangle(uint32_t encoding, uint32_t *pixels, unsigned w,
                             unsigned h, unsigned stride) {
  if (encoding != 5)
    return rfb_rectangle_into(encoding, pixels, w, h, stride,
                              encoding == 0 ? read_raw_pixels : readall);
  RfbInput input = {.next = incoming + input_start, .available = input_end - input_start,
                    .refill = refill_hextile};
  if (!rfb_hextile(pixels, w, h, stride, &input))
    return false;
  input_start = (size_t)(input.next - incoming);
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
  if (!refresh_visible || refresh_inflight || !width || failed)
    return true;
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
enum { RFB_TRIM_COLS = 8, RFB_TRIM_MIN_PIXELS = 64 };
static inline bool edge_unchanged(const uint32_t *a, unsigned stride,
                                  const uint32_t *b, unsigned next_stride,
                                  unsigned rows) {
  /* 已知首尾兩列有異動，先比對這兩列，避免為了末列的差異掃過整段。 */
  if (!same_pixels(a, b, RFB_TRIM_COLS)) return false;
  for (unsigned y = rows - 1; y > 0; --y)
    if (!same_pixels(a + y * stride, b + y * next_stride, RFB_TRIM_COLS))
      return false;
  return true;
}

/* 大矩形可能只更新幾處。先略過相同的整列，再將變更合併成有限的面板更新區。 */
static struct DamageRegions rectangle_damage(const uint32_t *old, unsigned stride,
                                              const uint32_t *next, unsigned next_stride,
                                              struct Region box,
                                              unsigned frame_pixels) {
  struct DamageRegions whole = {.count=1,.areas={box}}, updates = {0};
  enum { RFB_FINE_MIN_PIXELS = 16384, RFB_DAMAGE_COLS = 32, RFB_DAMAGE_ROWS = 8 };
  unsigned area = box.w * box.h;
  if (area < RFB_FINE_MIN_PIXELS || area * 6 < frame_pixels) {
    if (area < RFB_TRIM_MIN_PIXELS)
      return rectangle_differs(old,stride,next,next_stride,box.w,box.h) ? whole : updates;
    /* 沿四邊略過未變的列與欄，仍只送一個矩形。 */
    unsigned top = 0, bottom = box.h, left = 0, right = box.w;
    while (top < bottom && !span_differs(old + top * stride, next + top * next_stride, box.w))
      ++top;
    if (top == bottom) return updates;
    while (bottom > top + 1 && !span_differs(old + (bottom - 1) * stride,
                                             next + (bottom - 1) * next_stride, box.w))
      --bottom;
    old += top * stride;
    next += top * next_stride;
    while (right - left > RFB_TRIM_COLS &&
           edge_unchanged(old + left, stride, next + left, next_stride, bottom - top))
      left += RFB_TRIM_COLS;
    while (right - left > RFB_TRIM_COLS &&
           edge_unchanged(old + right - RFB_TRIM_COLS, stride,
                          next + right - RFB_TRIM_COLS, next_stride, bottom - top))
      right -= RFB_TRIM_COLS;
    whole.areas[0] = (struct Region){box.x + left, box.y + top, right - left, bottom - top};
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
    if (dense) return whole;
  }
  unsigned touched = 0, budget = area / 4;
  for (unsigned y = 0; y < box.h; y += RFB_DAMAGE_ROWS) {
    unsigned h = box.h - y < RFB_DAMAGE_ROWS ? box.h - y : RFB_DAMAGE_ROWS;
    const uint32_t *before = old + (size_t)y * stride, *after = next + (size_t)y * next_stride;
    if (!rectangle_differs(before,stride,after,next_stride,box.w,h))
      continue;
    unsigned start = 0, run = 0;
    for (unsigned x = 0; x < box.w;) {
      unsigned w = box.w - x < RFB_DAMAGE_COLS ? box.w - x : RFB_DAMAGE_COLS;
      if (rectangle_differs(before + x,stride,after + x,next_stride,w,h)) {
        touched += w * h;
        if (touched > budget) return whole;
        if (!run) start = x;
        run += w;
      } else if (run) {
        graphics_add_region(&updates,(struct Region){box.x + start,box.y + y,run,h});
        run = 0;
      }
      x += w;
    }
    if (run)
      graphics_add_region(&updates,(struct Region){box.x + start,box.y + y,run,h});
  }
  unsigned total = 0;
  for (unsigned i = 0; i < updates.count; i++)
    total += updates.areas[i].w * updates.areas[i].h;
  return total > budget ? whole : updates;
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
      out[width - 1] = in[width - 1];
    }
  }
}

static uint32_t *commit_rectangle(uint32_t *display, uint32_t **scratch,
                                  unsigned stride, unsigned height, struct Region box) {
  /* 接收執行緒是畫素的唯一寫入者，關閉連線時也會等它退出才回收。 */
  const uint32_t *next = *scratch;
  struct DamageRegions updates = rectangle_damage(display + (size_t)box.y * stride + box.x,
                                                   stride,next,box.w,box,stride * height);
  if (!updates.count) return display;
  pthread_mutex_lock(&lock);
  if (box.w == stride && box.h == height) {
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
  if (updates.count == 1 && updates.areas[0].w == w) {
    struct Region part = updates.areas[0];
    size_t offset = (size_t)(part.y-y)*w;
    memmove(dest+offset,src+offset,(size_t)part.h*w*sizeof *display);
  } else {
    /* 依垂直方向走訪，同一列只搬一次，避免重疊區域蓋掉尚未使用的來源。 */
    for (unsigned j = 0; j < rh; j++) {
      unsigned row = y > sy ? rh - 1 - j : j;
      unsigned left = x+rw, right = x;
      for (unsigned i=0; i<updates.count; i++) {
        struct Region part = updates.areas[i];
        if (y+row < part.y || y+row >= part.y+part.h) continue;
        if (part.x < left) left = part.x;
        if (part.x+part.w > right) right = part.x+part.w;
      }
      if (left >= right) continue;
      size_t offset = (size_t)row*w + (left-x);
      memmove(dest+offset,src+offset,(right-left)*sizeof *display);
    }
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
static bool solid_row(const uint32_t *row, unsigned w, uint32_t color) {
  if (row[0] != color || row[w-1] != color) return false;
  uint32_t different = 0;
  for (unsigned x = 0; x < w; ++x) different |= row[x] ^ color;
  return different == 0;
}
static void commit_solid(uint32_t *display,unsigned stride,struct Region box,uint32_t color) {
  uint32_t *dst = display + (size_t)box.y * stride + box.x;
  unsigned first = 0, end = box.h;
  while (first < end && solid_row(dst + (size_t)first * stride,box.w,color)) ++first;
  if (first == end) return;
  while (end > first+1 && solid_row(dst + (size_t)(end-1) * stride,box.w,color)) --end;
  pthread_mutex_lock(&lock);
  for (unsigned row = first; row < end; ++row)
    for (unsigned col = 0; col < box.w; ++col)
      dst[(size_t)row * stride + col] = color;
  mark_frame_damage(box.x,box.y+first,box.w,end-first);
  preview_pending = true;
  pthread_mutex_unlock(&lock);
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
        if (!be32(incoming + input_start)) {
          uint32_t color;
          memcpy(&color, incoming + input_start + 4, sizeof color);
          input_start += 8;
          commit_solid(display,w,(struct Region){x,y,rw,rh},color);
          continue;
        }
      }
      size_t count = (size_t)rw * rh;
      if (count > capacity) {
        uint32_t *larger = realloc(rectangle, count * sizeof *rectangle);
        if (!larger)
          goto stop;
        rectangle = larger;
        capacity = count;
      }
      if (!decode_rectangle(encoding, rectangle, rw, rh, rw))
        goto stop;
      used_large_scratch |= count > RFB_RETAIN_PIXELS;
      display = commit_rectangle(display,&rectangle,w,h,(struct Region){x,y,rw,rh});
    }
    if (used_large_scratch)
      scratch_deadline = monotonic_ms() + RFB_SCRATCH_IDLE_MS;
    bool repaint = preview_pending;
    preview_pending = false;
    pthread_mutex_lock(&lock);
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
  free(rectangle);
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
bool browser_performance(unsigned char payload[BROWSER_PERF_BYTES]) {
  pthread_mutex_lock(&lock);
  bool ready = linkfd >= 0 && first_content && !failed && !closing;
  uint64_t data[] = {streaming, counters.session, monotonic_ms(), refresh_visible,
                     counters.batches, counters.rectangles, counters.pixels, counters.redraws};
  pthread_mutex_unlock(&lock);
  if (!ready) return false;
  _Static_assert(sizeof data + 2 == BROWSER_PERF_BYTES, "browser counter layout");
  payload[0] = 0;
  payload[1] = 1;
  for (unsigned i=0; i<sizeof data / sizeof *data; ++i)
    for (unsigned j=0; j<8; ++j)
      payload[2+i*8+j] = (unsigned char)(data[i] >> (56-j*8));
  return true;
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
