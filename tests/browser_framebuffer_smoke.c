/* Linux socketpair 驗證 RFB 接收執行緒與桌面共用畫面的時序。連結時使用 --gc-sections。 */
#define _GNU_SOURCE
#undef NDEBUG
#include <stdatomic.h>
#include <stdlib.h>
static void track_free(void *ptr);
#define free track_free
#include "../linux/browser/client.c"
#undef free
#include "../linux/browser/image-wire.h"
#include <assert.h>

enum { W = 192, H = 96 };
static int peer;
static uint32_t expected[H][W], source_pixels[H][W];
static atomic_uint released;

static void track_free(void *ptr) {
  if (ptr) {
    free(ptr);
    atomic_fetch_add(&released, 1);
  }
}
static uint64_t test_millis(void) { return 1; }
const Hardware hal = {.millis=test_millis};
void webview_defer_prewarm(bool defer) { (void)defer; }
static bool visible = true;
static bool screen_awake = true;
static bool locked;
static bool real_chrome;
static unsigned redraws;
static bool retain_frame;
static struct DamageRegions refreshed;
bool window_content_visible(enum WinId id) { assert(id == WIN_BROWSER); return visible; }
enum WinId window_focus(void) { return visible ? WIN_BROWSER : WIN_NONE; }
bool linux_screen_awake(void) { return screen_awake; }
bool screen_guard_active(void) { return locked; }
bool power_waiting(void) { return false; }
static const char imported_directory[] = "/home/desktop/Downloads/Chrome";
static unsigned download_requests, upload_requests, opened_directories;
static FilePickerChoices confirm_picker;
void file_picker_open_many(enum WinId owner,const char *directory,const char *extensions,
                           size_t limit,FilePickerChoices chosen,void *context) {
  assert(owner == WIN_BROWSER && !strcmp(directory,".") && !strcmp(extensions,"*"));
  assert(limit == FILE_PICKER_CHOICE_LIMIT && chosen && !context);
  confirm_picker = chosen;
}
void files_open_directory(const char *path) {
  assert(!strcmp(path,imported_directory));
  opened_directories++;
}
pid_t desktop_start_file_input(const char *path,char *const args[],int input,int *output) {
  assert(!strcmp(path,download_helper));
  assert(input == download_fd && input >= 0);
  bool upload = !strcmp(args[1],"stage");
  if (upload) {
    assert(!strcmp(args[2],"/home/desktop/selected") && !strcmp(args[3],"資料.txt") && !args[4]);
    upload_requests++;
  } else {
    assert(!strcmp(args[1],"import") && !args[2]);
    download_requests++;
  }
  int pair[2];
  assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,pair));
  pid_t pid = fork();
  assert(pid >= 0);
  if (!pid) {
    close(pair[0]);
    if (!upload) dprintf(pair[1],"%s\n",imported_directory);
    _exit(0);
  }
  close(pair[1]);
  *output = pair[0];
  return pid;
}
void desktop_invalidate(void) { redraws++; }
bool linux_refresh_browser_frame(const uint32_t *frame, unsigned w, unsigned h,
                                 const struct DamageRegions *damage) {
  if (real_chrome) return false;
  assert(frame == pixels && w == W && h == H);
  refreshed = *damage;
  return retain_frame;
}

static void timed_out(int sig) { _exit(128 + sig); }

static void put(const void *ptr, size_t size) {
  const char *data = ptr;
  while (size) {
    ssize_t n = write(peer, data, size);
    assert(n > 0);
    data += n;
    size -= (size_t)n;
  }
}

static void take(size_t bytes) {
  uint8_t data[64];
  while (bytes) {
    ssize_t n = read(peer, data, bytes < sizeof data ? bytes : sizeof data);
    assert(n > 0);
    bytes -= (size_t)n;
  }
}

static void check_download_button(void) {
  int pair[2];
  assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,pair));
  download_fd = pair[0];
  int w = 336, h = 270;
  struct ControlRect box = browser_control(BROWSER_DOWNLOADS,w,h);
  assert(box.x+box.w < browser_control(BROWSER_KEYBOARD,w,h).x);
  for (unsigned i=0; i<2; ++i) {
    browser_press(box.x+box.w/2,box.y+box.h/2,w,h);
    assert(file_transfer.worker > 0);
    browser_press(box.x+box.w/2,box.y+box.h/2,w,h);
    assert(download_requests == i+1);
    siginfo_t info;
    assert(!waitid(P_PID,(id_t)file_transfer.worker,&info,WEXITED|WNOWAIT));
    poll_file_transfer(i == 0);
    assert(opened_directories == 1 && file_transfer.output == -1 && !file_transfer.worker);
  }
  assert(!browser_control(BROWSER_UPLOAD,w,h).w);
  file_transfer.can_upload = true;
  struct ControlRect upload = browser_control(BROWSER_UPLOAD,w,h);
  box = browser_control(BROWSER_DOWNLOADS,w,h);
  assert(box.x+box.w < upload.x);
  assert(upload.x+upload.w <= browser_control(BROWSER_KEYBOARD,w,h).x);
  browser_press(upload.x+upload.w/2,upload.y+upload.h/2,w,h);
  assert(confirm_picker && !file_transfer.worker && !upload_requests);
  const char *selection[] = {"資料.txt"};
  locked = true;
  confirm_picker("/home/desktop/selected",selection,1,NULL);
  assert(!upload_requests);
  locked = false;
  confirm_picker("/home/desktop/selected",selection,1,NULL);
  confirm_picker("/home/desktop/selected",selection,1,NULL);
  assert(upload_requests == 1 && file_transfer.worker > 0 && file_transfer.uploading);
  siginfo_t info;
  assert(!waitid(P_PID,(id_t)file_transfer.worker,&info,WEXITED|WNOWAIT));
  poll_file_transfer(true);
  assert(file_transfer.notice == T_browser_upload_ready && opened_directories == 1);
  close(download_fd);
  close(pair[1]);
  download_fd = -1;
  file_transfer.can_upload = false;
  puts("Chrome 檔案圖示、選檔確認、重複點擊及鎖定時的操作防護通過。");
}

static void update(unsigned x, unsigned y, unsigned w, unsigned h,
                   unsigned encoding) {
  uint8_t header[] = {0, 0, 0, 1, 0, x, 0, y, 0, w, 0, h, 0, 0, 0, encoding};
  put(header, sizeof header);
}

static void check_frame(void) {
  pthread_mutex_lock(&lock);
  assert(first_content && pixels && width == W && height == H);
  assert(memcmp(expected, pixels, sizeof expected) == 0);
  pthread_mutex_unlock(&lock);
}

static void acknowledge(void) {
  eventfd_t n;
  pthread_mutex_lock(&lock);
  assert(changed && eventfd_read(update_fd, &n) == 0 && n == 1);
  changed = false;
  frame_damage.count = 0;
  pthread_mutex_unlock(&lock);
}

static void check_empty_updates(bool ready) {
  const uint8_t empty[4] = {0};
  const uint8_t incremental[] = {3, 1, 0, 0, 0, 0, 0, W, 0, H};
  struct pollfd event = {.fd = update_fd, .events = POLLIN};
  for (unsigned i = 0; i < 8; i++) {
    uint8_t request[sizeof incremental];
    put(empty, sizeof empty);
    assert(recv(peer, request, sizeof request, MSG_WAITALL) == sizeof request);
    assert(memcmp(request, incremental, sizeof request) == 0);
    assert(poll(&event, 1, 0) == 0);
    pthread_mutex_lock(&lock);
    assert(!changed && first_content == ready);
    assert(memcmp(expected, pixels, sizeof expected) == 0);
    pthread_mutex_unlock(&lock);
  }
}

static void check_slow_batch(void) {
  struct pollfd event = {.fd = update_fd, .events = POLLIN};
  uint8_t header[] = {0,0,0,3};
  uint8_t tile[] = {0,0,0,0,0,1,0,1,0,0,0,0,0x35,0x43,0x87,0};
  uint64_t started = monotonic_ms();
  put(header, sizeof header);
  put(tile, sizeof tile);
  tile[1] = 1;
  put(tile, 14); /* 第二個矩形只收到半個畫素。 */
  assert(poll(&event, 1, 1500) == 1);
  expected[0][0] = 0x874335;
  check_frame();
  acknowledge();
  put(tile+14, 2);
  tile[1] = 2;
  put(tile, 14);
  if (monotonic_ms() - started < 175)
    assert(poll(&event, 1, 70) == 0);  /* 不為每個矩形立即重畫。 */
  assert(poll(&event, 1, 1500) == 1);
  expected[0][1] = 0x874335;
  check_frame();
  acknowledge();
  put(tile+14, 2);
  take(10);
  expected[0][2] = 0x874335;
  check_frame();
  acknowledge();
}

static void check_duplicate_updates(void) {
  struct pollfd event = {.fd = update_fd, .events = POLLIN};
  update(0, 0, W, H, 0);
  put(expected, sizeof expected);
  take(10);
  assert(poll(&event, 1, 0) == 0);

  update(0, 0, 3, 1, 1);
  const uint8_t source[] = {0, 0, 0, 0};
  put(source, sizeof source);
  take(10);
  assert(poll(&event, 1, 0) == 0);

  /* 兩個相同色塊，中間讓接收執行緒等資料，仍沒有中途重繪。 */
  const uint8_t batch[] = {0,0,0,2, 0,0,0,0,0,3,0,1,0,0,0,2,
                            0,0,0,0,0x35,0x43,0x87,0};
  put(batch, sizeof batch);
  assert(poll(&event, 1, 120) == 0);
  const uint8_t tile[] = {0,0,0,0,0,3,0,1,0,0,0,5, 2,0x35,0x43,0x87,0};
  put(tile, sizeof tile);
  take(10);
  assert(poll(&event, 1, 0) == 0);
  check_frame();
}

static void check_damage_updates(void) {
  const uint32_t color = 0x123456;
  unsigned before = redraws;
  retain_frame = true;
  update(13, 17, 1, 1, 0);
  put(&color, sizeof color);
  expected[17][13] = color;
  take(10);
  update(42, 68, 1, 1, 0);
  put(&color, sizeof color);
  expected[68][42] = color;
  take(10);
  update(184, 91, 1, 1, 0);
  put(&color, sizeof color);
  expected[91][184] = color;
  take(10);
  browser_poll();
  const struct Region areas[] = {{13, 17, 30, 52}, {184, 91, 1, 1}};
  assert(redraws == before && refreshed.count == 2 &&
         !memcmp(refreshed.areas, areas, sizeof areas));
  refreshed.count = 0;
  browser_poll();
  assert(!refreshed.count && redraws == before);
  retain_frame = false;
  check_frame();
}

static void check_hidden_updates(void) {
  const uint32_t color = 0x123456;
  struct pollfd requests = {.fd = peer, .events = POLLIN};
  struct pollfd event = {.fd = update_fd, .events = POLLIN};
  visible = false;
  browser_poll();
  assert(browser_update_fd() == -1);
  /* 已請求的畫面可完整接收，隱藏期間不會送下一次請求。 */
  update(0, 0, 1, 1, 0);
  put(&color, sizeof color);
  expected[0][0] = color;
  assert(poll(&event, 1, 1000) == 1);
  assert(poll(&requests, 1, 120) == 0);
  browser_poll();
  assert(!redraws);
  check_frame();
  visible = true;
  assert(browser_update_fd() == update_fd);
  browser_poll();
  assert(redraws == 1 && poll(&event, 1, 0) == 0);
  const uint8_t incremental[] = {3, 1, 0, 0, 0, 0, 0, W, 0, H};
  uint8_t request[sizeof incremental];
  assert(recv(peer, request, sizeof request, MSG_WAITALL) == sizeof request);
  assert(memcmp(request, incremental, sizeof request) == 0);

  /* 熄屏、喚醒再熄屏時，未完成的請求不會重送。空批次也能在熄屏時收尾。 */
  const uint8_t empty[4] = {0};
  screen_awake = false;
  browser_screen_changed(false);
  screen_awake = true;
  browser_screen_changed(true);
  assert(poll(&requests, 1, 50) == 0);
  screen_awake = false;
  browser_screen_changed(false);
  put(empty, sizeof empty);
  assert(poll(&requests, 1, 120) == 0);
  screen_awake = true;
  browser_screen_changed(true);
  assert(recv(peer, request, sizeof request, MSG_WAITALL) == sizeof request);
  assert(memcmp(request, incremental, sizeof request) == 0);
  browser_poll();
  assert(redraws == 1);
  check_frame();
}

static void copy_update(unsigned x, unsigned y, unsigned w, unsigned h,
                        unsigned sx, unsigned sy) {
  uint32_t before[H][W];
  memcpy(before, expected, sizeof before);
  update(x, y, w, h, 1);
  uint8_t source[] = {0, sx, 0, sy};
  put(source, sizeof source);
  for (unsigned row = 0; row < h; row++)
    memcpy(&expected[y + row][x], &before[sy + row][sx], w * sizeof(uint32_t));
  take(10);
  check_frame();
}

static void check_fragmented_hextile(void) {
  enum { SIDE = 64, TILES_PER_ROW = SIDE / 16, COUNT = 255 };
  uint8_t tiles[TILES_PER_ROW * TILES_PER_ROW][6 + COUNT * 6] = {0};
  _Static_assert(sizeof tiles > sizeof incoming, "Hextile 測試須跨越接收緩衝區");
  const unsigned left = 9, top = 6;
  for (unsigned tile = 0; tile < TILES_PER_ROW * TILES_PER_ROW; tile++) {
    uint8_t *wire = tiles[tile];
    wire[0] = 26;
    wire[1] = tile + 1;
    wire[5] = COUNT;
    for (unsigned i = 0; i < COUNT; i++) {
      wire[6 + i * 6] = i;
      wire[8 + i * 6] = 0x12;
      wire[10 + i * 6] = 0xff;
    }
  }
  update(left, top, SIDE, SIDE, 5);
  const uint8_t *wire = (const uint8_t *)&tiles;
  size_t cut = sizeof incoming - 5;
  put(wire, cut);
  check_frame(); /* 整個矩形完整前，仍顯示上一個畫格。 */
  put(wire + cut, sizeof tiles - cut);
  for (unsigned y = 0; y < SIDE; y++)
    for (unsigned x = 0; x < SIDE; x++)
      expected[top + y][left + x] = x % 16 == 15 && y % 16 == 15
          ? 0x1200fe : y / 16 * TILES_PER_ROW + x / 16 + 1;
  take(10);
  check_frame();
}

static void check_idle_scratch(void) {
  _Static_assert(W * H > RFB_RETAIN_PIXELS, "完整畫格必須達到回收門檻");
  memset(source_pixels, 0x34, sizeof source_pixels);
  update(0, 0, W, H, 0);
  put(source_pixels, sizeof source_pixels / 2);
  unsigned before = atomic_load(&released);
  uint64_t limit = monotonic_ms() + RFB_SCRATCH_IDLE_MS + 50;
  while (monotonic_ms() < limit)
    poll(NULL, 0, 25);
  assert(atomic_load(&released) == before);
  check_frame();

  put(source_pixels[H / 2], sizeof source_pixels / 2);
  take(10);
  memcpy(expected, source_pixels, sizeof expected);
  check_frame();
  limit = monotonic_ms() + RFB_SCRATCH_IDLE_MS + 1000;
  while (atomic_load(&released) == before && monotonic_ms() < limit)
    poll(NULL, 0, 25);
  assert(atomic_load(&released) == before + 1);
  check_frame();

  /* 回收後的第一次更新會重新配置暫存。 */
  const uint32_t color = 0x42a511;
  update(3, 2, 1, 1, 0);
  put(&color, sizeof color);
  take(10);
  expected[2][3] = color;
  check_frame();
}

static size_t saturate_connection(void) {
  int size = 2048;
  assert(setsockopt(linkfd, SOL_SOCKET, SO_SNDBUF, &size, sizeof size) == 0);
  const uint8_t padding[512] = {0};
  size_t queued = 0;
  for (;;) {
    ssize_t sent = send(linkfd, padding, sizeof padding, MSG_DONTWAIT);
    if (sent < 0) {
      assert(errno == EAGAIN || errno == EWOULDBLOCK);
      break;
    }
    assert(sent > 0);
    queued += (size_t)sent;
  }
  assert(queued > 0);
  return queued;
}

static void check_input_under_backpressure(void) {
  size_t queued = saturate_connection();
  /* 先操作桌面，再讓客體接收資料。若輸入直接寫入 RFB 連線，這裡會停住。 */
  int w = W*2, h = H*2+BROWSER_TOOLBAR_HEIGHT;
  assert(!browser_press(20,30,w,h));
  assert(browser_pointer_drag(40,50,w,h,true));
  for (int i=0; i<6000; ++i) assert(browser_pointer_drag(42+i%320,70,w,h,true));
  assert(browser_pointer_drag(w+90,-10,w,h,false));
  assert(!browser_pointer_drag(25,35,w,h,true));
  assert(browser_key(30, true) && browser_key(30, false));
  const uint8_t empty_update[] = {0, 0, 0, 0};
  put(empty_update, sizeof empty_update);
  take(queued);

  const uint8_t expected_messages[] = {
      5, 1, 0, 10, 0, 15, 5, 1, 0, 20, 0, 25, 5, 0, 0, W-1, 0, 0,
      4, 1, 0, 0, 0, 0, 0, 'a', 4, 0, 0, 0, 0, 0, 0, 'a',
      3, 1, 0, 0, 0, 0, 0, W, 0, H};
  uint8_t messages[sizeof expected_messages];
  assert(recv(peer, messages, sizeof messages, MSG_WAITALL) == sizeof messages);
  assert(memcmp(messages, expected_messages, sizeof messages) == 0);
}
static void expect_pointer(unsigned buttons,unsigned x,unsigned y) {
  uint8_t message[RFB_POINTER_BYTES];
  assert(recv(peer,message,sizeof message,MSG_WAITALL) == sizeof message);
  assert(message[0] == 5 && message[1] == buttons && be16(message+2) == x && be16(message+4) == y);
}
static void check_mouse(void) {
  int w = W*2, h = H*2+BROWSER_TOOLBAR_HEIGHT;
  browser_pointer_hover(36,72,w,h);
  expect_pointer(0,18,36);
  browser_pointer_hover(37,73,w,h);
  assert(browser_pointer_context(40,80,w,h));
  expect_pointer(RFB_RIGHT_BUTTON,20,40);
  expect_pointer(0,20,40);
  browser_pointer_scroll(80,90,w,h,2*LINUX_WHEEL_LINES);
  for (int i=0; i<2; ++i) {
    expect_pointer(RFB_WHEEL_DOWN,40,45);
    expect_pointer(0,40,45);
  }
  assert(!browser_press(80,90,w,h));
  expect_pointer(RFB_LEFT_BUTTON,40,45);
  browser_pointer_scroll(96,92,w,h,-LINUX_WHEEL_LINES);
  expect_pointer(RFB_LEFT_BUTTON|RFB_WHEEL_UP,48,46);
  expect_pointer(RFB_LEFT_BUTTON,48,46);
  browser_screen_changed(false);
  expect_pointer(0,48,46);
  assert(!browser_pointer_drag(80,90,w,h,false));
  browser_screen_changed(true);

  struct pollfd events = {peer,POLLIN,0};
  assert(!browser_pointer_context(40,h-10,w,h));
  browser_pointer_scroll(42,h-10,w,h,LINUX_WHEEL_LINES);
  browser_pointer_hover(42,h-10,w,h);
  assert(poll(&events,1,30) == 0);
  const uint8_t cursor[] = {
      0,0,0,2,
      0,0,0,0,0,0,0,0,0xff,0xff,0xff,0x11,
      0,1,0,1,0,2,0,2,0xff,0xff,0xff,0x11,
      0,0,255,0, 0,255,0,0, 255,0,0,0, 255,255,255,0, 0xc0,0x40,
  };
  put(cursor,sizeof cursor);
  take(10);
  struct pollfd display = {update_fd,POLLIN,0};
  assert(poll(&display,1,0) == 0);
  check_frame();
  puts("Chrome 滑鼠移動、右鍵、滾輪、拖曳釋放與工具列邊界通過。");
}

static void clipboard_signal(unsigned action) {
  uint8_t message[RFB_CLIPBOARD_HEADER];
  rfb_clipboard_header(message,3,RFB_CLIPBOARD_UTF8|action,0);
  put(message,sizeof message);
}
static void expect_clipboard_message(unsigned action) {
  uint8_t response[RFB_CLIPBOARD_HEADER];
  assert(recv(peer,response,sizeof response,MSG_WAITALL) == sizeof response);
  assert(response[0] == 6 && be32(response+8) == (action|RFB_CLIPBOARD_UTF8));
}
static void expect_clipboard_text(const char *expected) {
  char current[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(current) && !strcmp(current,expected));
}
static void receive_clipboard_text(const uint8_t *message,size_t bytes) {
  struct pollfd ready = {update_fd,POLLIN,0};
  put(message,bytes);
  assert(poll(&ready,1,1500) == 1);
  browser_poll();
}
static void check_clipboard(void) {
  struct pollfd requests = {peer,POLLIN,0};
  struct pollfd updates = {update_fd,POLLIN,0};
  uint8_t caps[RFB_CLIPBOARD_HEADER+4] = {0};
  unsigned features = RFB_CLIPBOARD_CAPS|RFB_CLIPBOARD_ACTIONS;
  rfb_clipboard_header(caps,3,features|RFB_CLIPBOARD_UTF8,4);
  put(caps,sizeof caps);
  expect_clipboard_message(features);
  take(4);

  const char *phrase = "AgenticOS\n繁體中文\t日本語\n한국어";
  uint8_t packet[RFB_CLIPBOARD_WIRE_MAX];
  size_t bytes = rfb_clipboard_encode(packet,phrase);
  assert(bytes);
  packet[0] = 3;
  clipboard_copy("請保留此文字");
  clipboard_signal(RFB_CLIPBOARD_NOTIFY);
  put(packet,bytes);
  assert(poll(&requests,1,30) == 0 && poll(&updates,1,0) == 0);
  expect_clipboard_text("請保留此文字");

  struct ControlRect copy = browser_control(BROWSER_COPY,384,270);
  assert(!browser_press(copy.x+copy.w/2,copy.y+copy.h/2,384,270));
  take(32); /* 由視窗工具列送出的 Ctrl+C。 */
  clipboard_signal(RFB_CLIPBOARD_NOTIFY);
  expect_clipboard_message(RFB_CLIPBOARD_REQUEST);
  receive_clipboard_text(packet,bytes);
  expect_clipboard_text(phrase);

  browser_clipboard_shortcut(false,true);
  take(16);
  clipboard_signal(RFB_CLIPBOARD_NOTIFY);
  expect_clipboard_message(RFB_CLIPBOARD_REQUEST);
  clipboard_copy("較新的系統內容");
  receive_clipboard_text(packet,bytes);
  expect_clipboard_text("較新的系統內容");

  browser_clipboard_shortcut(false,true);
  take(16);
  clipboard_signal(RFB_CLIPBOARD_NOTIFY);
  expect_clipboard_message(RFB_CLIPBOARD_REQUEST);
  locked = true;
  receive_clipboard_text(packet,bytes);
  locked = false;
  browser_poll();
  expect_clipboard_text("較新的系統內容");

  clipboard_copy(phrase);
  struct ControlRect paste = browser_control(BROWSER_PASTE,384,270);
  assert(!browser_press(paste.x+paste.w/2,paste.y+paste.h/2,384,270));
  expect_clipboard_message(RFB_CLIPBOARD_NOTIFY);
  take(32);
  clipboard_signal(RFB_CLIPBOARD_REQUEST);
  uint8_t response[RFB_CLIPBOARD_HEADER];
  assert(recv(peer,response,sizeof response,MSG_WAITALL) == sizeof response);
  assert(response[0] == 6 && be32(response+8) == (RFB_CLIPBOARD_PROVIDE|RFB_CLIPBOARD_UTF8));
  unsigned size = 0u-be32(response+4)-4u;
  assert(size && size <= sizeof packet && recv(peer,packet,size,MSG_WAITALL) == (ssize_t)size);
  char decoded[CLIPBOARD_CAPACITY];
  assert(rfb_clipboard_decode(packet,size,decoded) && !strcmp(decoded,phrase));
  assert(!rfb_clipboard_decode(packet,size-1,decoded));
  clipboard_signal(RFB_CLIPBOARD_REQUEST);
  assert(poll(&requests,1,30) == 0);

  puts("瀏覽器剪貼簿通過四語文字、換行、使用者授權、覆寫保護與鎖定測試。");
}

static const char sample_png[] =
  "iVBORw0KGgoAAAANSUhEUgAAAEgAAAA4CAIAAADRrSnRAAAAXElEQVR4nO3PAQkAIBDAwC9iLrPbxhgyOViA"
  "3Zy1v2yeH4CBgSUDqwVWC6wWWC2wWmC1wGqB1QKrBVYLrBZYLbBaYLXAaoHVAqsFVgusFlgtsFpgtcBqgdUC"
  "q3UBi+N97ePdIbQAAAAASUVORK5CYII=";

static size_t expect_image_command(int fd,unsigned opcode) {
  uint8_t data[IMAGE_HEADER_BYTES];
  assert(recv(fd,data,sizeof data,MSG_WAITALL) == sizeof data && data[0] == opcode);
  return image_wire_u32(data+1);
}
static void image_reply(int fd,unsigned opcode,const uint8_t *data,size_t bytes) {
  uint8_t header[IMAGE_HEADER_BYTES];
  image_wire_header(header,opcode,(uint32_t)bytes);
  assert(write(fd,header,sizeof header) == sizeof header);
  if (bytes) assert(write(fd,data,bytes) == (ssize_t)bytes);
  browser_poll();
}
static void check_image_clipboard(void) {
  int images[2];
  assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,images));
  browser_image_attach(images[0]);
  assert(!browser_control(BROWSER_IMAGE,336,270).w);
  image_reply(images[1],IMAGE_READY,NULL,0);

  file_transfer.can_upload = true;
  int downloads[2];
  assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,downloads));
  download_fd = downloads[0];
  int right = 0;
  for (enum BrowserAction action = BROWSER_BACK; action < BROWSER_ACTIONS; ++action) {
    struct ControlRect box = browser_control(action,336,270);
    assert(box.x >= right && box.w >= 28);
    right = box.x+box.w;
  }
  close(downloads[0]);
  close(downloads[1]);
  download_fd = -1;
  file_transfer.can_upload = false;
  struct ControlRect button = browser_control(BROWSER_IMAGE,336,270);
  assert(button.w >= 28);

  assert(clipboard_take_image(strdup(sample_png),sizeof sample_png-1));
  browser_clipboard_shortcut(true,false);
  assert(browser_image_pasting());
  browser_poll();
  uint8_t png[256];
  size_t bytes = expect_image_command(images[1],IMAGE_PUT);
  assert(bytes && bytes <= sizeof png && recv(images[1],png,bytes,MSG_WAITALL) == (ssize_t)bytes);
  struct pollfd input_ready = {peer,POLLIN,0};
  assert(poll(&input_ready,1,25) == 0); /* 未確認 X11 擁有選取資料前，不可先送貼上。 */
  image_reply(images[1],IMAGE_ACK,NULL,0);
  uint8_t keys[32];
  assert(recv(peer,keys,sizeof keys,MSG_WAITALL) == sizeof keys && keys[15] == 'v' && !keys[17]);
  assert(!browser_image_pasting());
  browser_image_invalidate(monotonic_ms());
  assert(!expect_image_command(images[1],IMAGE_CLEAR));

  for (unsigned i = 0; i < 3; ++i) {
    clipboard_copy("保留原剪貼簿");
    browser_press(button.x+button.w/2,button.y+button.h/2,336,270);
    browser_poll();
    assert(browser_image_importing() && !expect_image_command(images[1],IMAGE_GET));
    if (i == 1) clipboard_copy("較新的剪貼簿");
    if (i == 2) locked = true;
    image_reply(images[1],IMAGE_DATA,png,bytes);
    locked = false;
    assert(!browser_image_importing());
    if (i == 0) assert(clipboard_image(NULL) && !strcmp(clipboard_image(NULL),sample_png));
    else expect_clipboard_text(i == 1 ? "較新的剪貼簿" : "保留原剪貼簿");
  }
  browser_image_close();
  close(images[1]);
  clipboard_clear();
  puts("圖片剪貼簿在 X11 確認後貼上，匯入受使用者選擇、鎖定及剪貼簿版本保護。");
}

static void check_close_under_backpressure(void) {
  int pair[2];
  assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
  linkfd = pair[0];
  saturate_connection();
  assert(start_transport());
  assert(send_message("queued", 6));
  /* 對端從未讀取，收尾仍要能喚醒傳送執行緒。 */
  disconnect_display();
  assert(joined && !writer_running && linkfd < 0);
  close(pair[1]);
}

static void chrome_address_paste(const char *text) {
  clipboard_copy(text);
  key_event(0xffe3,true);
  key_event('l',true);
  key_event('l',false);
  key_event(0xffe3,false);
  poll(NULL,0,150);
  browser_clipboard_shortcut(true,false);
  uint64_t deadline = monotonic_ms()+2700;
  bool transferred = false;
  do {
    pthread_mutex_lock(&lock);
    transferred = shared_clipboard.offer == NULL;
    pthread_mutex_unlock(&lock);
    if (!transferred) poll(NULL,0,20);
  } while (!transferred && monotonic_ms() < deadline);
  assert(transferred);
  /* X11 取得選取資料後，Chrome 還要處理完成貼上。 */
  poll(NULL,0,250);
}

static void copy_chrome_frame(uint32_t *snapshot,unsigned w,unsigned h) {
  pthread_mutex_lock(&lock);
  assert(pixels && width == w && height == h);
  memcpy(snapshot,pixels,(size_t)w*h*sizeof *pixels);
  pthread_mutex_unlock(&lock);
}
static void wait_chrome_change(const uint32_t *snapshot,unsigned w,unsigned h,unsigned minimum) {
  uint64_t deadline = monotonic_ms()+3000;
  unsigned changed;
  do {
    changed = 0;
    pthread_mutex_lock(&lock);
    assert(pixels && width == w && height == h);
    for (size_t i=(size_t)h*w/3; i<(size_t)w*h && changed<minimum; ++i)
      changed += (pixels[i]&0xffffff) != (snapshot[i]&0xffffff);
    pthread_mutex_unlock(&lock);
    if (changed < minimum) poll(NULL,0,20);
  } while (changed < minimum && monotonic_ms() < deadline);
  assert(changed >= minimum);
}
static void check_real_chrome_mouse(void) {
  const char *sample = "AgenticOS-pointer-row";
  char path[] = "/tmp/agenticos-pointer-XXXXXX.txt", url[128];
  int fd = mkstemps(path,4);
  assert(fd >= 0);
  FILE *document = fdopen(fd,"w");
  assert(document);
  for (unsigned i=0; i<180; ++i)
    assert(fprintf(document,"%s %u %.*s\n",sample,i,(int)(i%19),"abcdefghijklmnopqrs") > 0);
  assert(!fclose(document));
  snprintf(url,sizeof url,"file://%s",path);

  pthread_mutex_lock(&lock);
  unsigned w = width, h = height;
  pthread_mutex_unlock(&lock);
  uint32_t *snapshot = malloc((size_t)w*h*sizeof *snapshot);
  assert(snapshot);
  copy_chrome_frame(snapshot,w,h);
  chrome_address_paste(url);
  browser_enter();
  wait_chrome_change(snapshot,w,h,2000);

  int view = (int)h+BROWSER_TOOLBAR_HEIGHT;
  browser_pointer_hover((int)w/2,(int)h/2,(int)w,view);
  poll(NULL,0,150);
  copy_chrome_frame(snapshot,w,h);
  browser_pointer_scroll((int)w/2,(int)h/2,(int)w,view,4*LINUX_WHEEL_LINES);
  wait_chrome_change(snapshot,w,h,1200);

  poll(NULL,0,180);
  copy_chrome_frame(snapshot,w,h);
  assert(browser_pointer_context((int)w/2,(int)h/2,(int)w,view));
  wait_chrome_change(snapshot,w,h,1500);
  key_event(0xff1b,true);
  key_event(0xff1b,false);
  poll(NULL,0,150);

  assert(!browser_press(4,(int)h/3,(int)w,view));
  assert(browser_pointer_drag((int)w/4,(int)h/2,(int)w,view,true));
  assert(browser_pointer_drag((int)w/2,2*(int)h/3,(int)w,view,false));
  clipboard_copy("請由滑鼠選取文件內容");
  poll(NULL,0,150);
  browser_clipboard_shortcut(false,false);
  char selected[CLIPBOARD_CAPACITY];
  uint64_t deadline = monotonic_ms()+2700;
  do {
    browser_poll();
    assert(clipboard_paste(selected));
    if (strstr(selected,sample)) break;
    poll(NULL,0,20);
  } while (monotonic_ms() < deadline);
  assert(strstr(selected,sample));
  assert(!unlink(path));
  free(snapshot);
  puts("Google Chrome 實際頁面的滾輪、右鍵選單與拖曳選字通過。");
}

static void check_chrome_png(int w,int h) {
  const unsigned color = 0xd91d57;
  char path[] = "/tmp/agenticos-chrome-image-XXXXXX.html", url[128];
  int fd = mkstemps(path,5);
  assert(fd >= 0);
  assert(dprintf(fd,"<!DOCTYPE html><title>Clipboard</title>"
                    "<img style='position:absolute;left:24px;top:24px' src='data:image/png;base64,%s'>"
                    "<div contenteditable style='position:absolute;left:216px;top:24px;width:400px;"
                    "height:210px;padding:16px;background:#e0f6ed'></div>",sample_png) > 0);
  assert(!close(fd));
  snprintf(url,sizeof url,"file://%s",path);
  uint32_t *snapshot = malloc((size_t)w*h*sizeof *snapshot);
  assert(snapshot);
  copy_chrome_frame(snapshot,(unsigned)w,(unsigned)h);
  chrome_address_paste(url);
  browser_enter();
  wait_chrome_change(snapshot,(unsigned)w,(unsigned)h,2000);
  uint64_t deadline = monotonic_ms()+3500;
  unsigned source = 0;
  int source_y = 0;
  do {
    copy_chrome_frame(snapshot,(unsigned)w,(unsigned)h);
    source = 0;
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < 180; ++x) {
        if ((snapshot[(size_t)y*w+x]&0xffffff) != color) continue;
        if (!source) source_y = y;
        ++source;
      }
    if (source >= 72*56) break;
    poll(NULL,0,20);
  } while (monotonic_ms() < deadline);
  assert(source >= 72*56);
  int view = h+BROWSER_TOOLBAR_HEIGHT;
  browser_press(280,source_y+48,w,view);
  assert(browser_pointer_drag(280,source_y+48,w,view,false));
  assert(clipboard_take_image(strdup(sample_png),sizeof sample_png-1));
  browser_clipboard_shortcut(true,false);
  deadline = monotonic_ms()+6000;
  unsigned pasted = 0;
  do {
    browser_poll();
    copy_chrome_frame(snapshot,(unsigned)w,(unsigned)h);
    pasted = 0;
    for (int y = 0; y < h; ++y)
      for (int x = 216; x < w; ++x) pasted += (snapshot[(size_t)y*w+x]&0xffffff) == color;
    if (pasted >= 72*56) break;
    poll(NULL,0,20);
  } while (monotonic_ms() < deadline);
  if (pasted < 72*56) {
    const char *capture = getenv("AOS_CHROME_IMAGE_DEBUG");
    if (capture) {
      FILE *out = fopen(capture,"wb");
      assert(out && fprintf(out,"P6\n%d %d\n255\n",w,h) > 0);
      for (int i = 0; i < w*h; ++i) {
        unsigned rgb = snapshot[i];
        uint8_t pixel[] = {rgb>>16,rgb>>8,rgb};
        assert(fwrite(pixel,1,sizeof pixel,out) == sizeof pixel);
      }
      assert(!fclose(out));
    }
    fprintf(stderr,"圖片像素：來源 %u，貼上 %u，傳輸 %s，提示 %u\n",
            source,pasted,browser_image_pasting() ? "等候" : "結束",file_transfer.notice);
  }
  assert(pasted >= 72*56);
  clipboard_copy("等待匯入 Chrome 的圖片");
  browser_poll();
  assert(browser_pointer_context(42,source_y+12,w,view));
  wait_chrome_change(snapshot,(unsigned)w,(unsigned)h,1200);
  poll(NULL,0,150);
  /* 測試瀏覽器映像的「複製圖片」位於「在新分頁開啟」與「另存圖片」之後。 */
  const unsigned menu_keys[] = {0xff50,0xff54,0xff54,0xff0d};
  for (size_t i = 0; i < sizeof menu_keys/sizeof *menu_keys; ++i) {
    key_event(menu_keys[i],true);
    key_event(menu_keys[i],false);
  }
  poll(NULL,0,250);
  struct ControlRect import = browser_control(BROWSER_IMAGE,w,view);
  browser_press(import.x+import.w/2,import.y+import.h/2,w,view);
  deadline = monotonic_ms()+4000;
  while (browser_image_importing() && monotonic_ms() < deadline) {
    browser_poll();
    poll(NULL,0,20);
  }
  const char *imported = clipboard_image(NULL);
  assert(imported && !strncmp(imported,sample_png,32)); /* PNG 標頭、寬度與高度。 */
  puts("Google Chrome 可貼入系統 PNG，並可從「複製圖片」匯回桌面。");
  assert(!unlink(path));
  free(snapshot);
}

static void check_real_chrome(const char *session_path,bool images_enabled) {
  int pair[2];
  int images[2] = {-1,-1};
  assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
  if (images_enabled) assert(!socketpair(AF_UNIX,SOCK_STREAM,0,images));
  pid_t session_pid = fork();
  assert(session_pid >= 0);
  if (!session_pid) {
    close(pair[0]);
    if (dup2(pair[1],0) < 0 || dup2(pair[1],1) < 0) _exit(126);
    close(pair[1]);
    if (images_enabled) {
      close(images[0]);
      if (!inherit_endpoint(images[1],BROWSER_IMAGE_FD) ||
          setenv("AGENTICOS_CHROME_IMAGE_FD","7",1)) _exit(126);
    }
    execl("/bin/bash","bash",session_path,(char *)NULL);
    _exit(127);
  }
  close(pair[1]);
  if (images_enabled) {
    close(images[1]);
    browser_image_attach(images[0]);
  }
  real_chrome = true;
  linkfd = pair[0];
  update_fd = eventfd(0,EFD_CLOEXEC|EFD_NONBLOCK);
  refresh_visible = true;
  assert(update_fd >= 0 && start_transport());
  uint64_t deadline = monotonic_ms()+45000;
  bool ready = false;
  do {
    pthread_mutex_lock(&lock);
    ready = first_content && shared_clipboard.enabled;
    bool broken = failed;
    pthread_mutex_unlock(&lock);
    if (ready || broken) break;
    poll(NULL,0,30);
  } while (monotonic_ms() < deadline);
  assert(ready);

  const char *phrase = "AgenticOS 繁體中文 日本語 한국어";
  chrome_address_paste(phrase);
  clipboard_copy("請由 Chrome 複製新的文字");
  key_event(0xffe3,true);
  key_event('a',true);
  key_event('a',false);
  browser_clipboard_shortcut(false,true);
  key_event(0xffe3,false);
  char actual[CLIPBOARD_CAPACITY];
  deadline = monotonic_ms()+2700;
  do {
    browser_poll();
    assert(clipboard_paste(actual));
    if (!strcmp(actual,phrase)) break;
    poll(NULL,0,20);
  } while (monotonic_ms() < deadline);
  if (strcmp(actual,phrase))
    fprintf(stderr,"Chrome 剪貼簿往返未取得測試文字，收到 %zu 位元組\n",strlen(actual));
  assert(!strcmp(actual,phrase));
  puts("Google Chrome 網址列與 AgenticOS 剪貼簿的四語文字往返通過。");
  check_real_chrome_mouse();
  if (images_enabled) {
    browser_poll();
    assert(browser_image_available());
    check_chrome_png((int)width,(int)height);
  }
  disconnect_display();
  kill(session_pid,SIGTERM);
  deadline = monotonic_ms()+3000;
  pid_t reaped;
  do {
    reaped = waitpid(session_pid,NULL,WNOHANG);
    if (!reaped) poll(NULL,0,20);
  } while (!reaped && monotonic_ms() < deadline);
  if (!reaped) {
    kill(session_pid,SIGKILL);
    reaped = waitpid(session_pid,NULL,0);
  }
  assert(reaped == session_pid);
}

int main(int argc,char **argv) {
  signal(SIGALRM, timed_out);
  if (argc == 3 && (!strcmp(argv[1],"--chrome") || !strcmp(argv[1],"--chrome-image"))) {
    alarm(60);
    check_real_chrome(argv[2],!strcmp(argv[1],"--chrome-image"));
    return 0;
  }
  assert(argc == 1);
  alarm(15);
  int pair[2];
  assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
  linkfd = pair[0];
  peer = pair[1];
  update_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  assert(update_fd >= 0);
  /* 半張畫面的資料大於傳送緩衝區，返回時接收端已讀取部分畫素。 */
  int queue_bytes = 2048;
  assert(setsockopt(peer, SOL_SOCKET, SO_SNDBUF, &queue_bytes, sizeof queue_bytes) == 0);
  assert(start_transport());

  put("RFB 003.008\n", 12);
  const uint8_t security[] = {1, 1, 0, 0, 0, 0};
  put(security, sizeof security);
  const uint8_t init[24] = {0, W, 0, H};
  put(init, sizeof init);
  take(12 + 1 + 1 + 20);
  const uint8_t expected_enc[] = {2, 0, 0, 6, 0, 0, 0, 1, 0, 0, 0, 5, 0, 0, 0, 2, 0, 0, 0, 0,
                                  0xc0, 0xa1, 0xe5, 0xce, 0xff, 0xff, 0xff, 0x11};
  uint8_t enc[sizeof expected_enc];
  assert(recv(peer, enc, sizeof enc, MSG_WAITALL) == sizeof enc);
  assert(memcmp(enc, expected_enc, sizeof enc) == 0);
  struct pollfd requests = {.fd = peer, .events = POLLIN};
  assert(poll(&requests, 1, 50) == 0);
  browser_screen_changed(true);
  uint8_t request[10];
  const uint8_t full[] = {3, 0, 0, 0, 0, 0, 0, W, 0, H};
  assert(recv(peer, request, sizeof request, MSG_WAITALL) == sizeof request);
  assert(memcmp(request, full, sizeof request) == 0);

  for (unsigned y = 0; y < H; ++y)
    for (unsigned x = 0; x < W; ++x)
      source_pixels[y][x] = (y + 1) * 256 + x;
  struct pollfd event = {.fd = update_fd, .events = POLLIN};
  assert(poll(&event, 1, 1500) == 1);
  acknowledge(); /* 連線已告知尺寸，但第一張內容尚未公布。 */
  check_empty_updates(false);
  /* 首幀前的窄幅矩形跨兩列。桌面仍顯示既有的載入動畫，接收端照常續取。 */
  update(17, 3, 4, 2, 0);
  const uint32_t small[2][4] = {{1, 2, 3, 4}, {5, 6, 7, 8}};
  put(small, sizeof small);
  take(10);
  assert(poll(&event, 1, 0) == 0);
  memcpy(&expected[3][17], small[0], sizeof small[0]);
  memcpy(&expected[4][17], small[1], sizeof small[1]);
  pthread_mutex_lock(&lock);
  assert(!first_content && !changed && memcmp(pixels, expected, sizeof expected) == 0);
  pthread_mutex_unlock(&lock);
  const uint8_t startup[] = {0,0,0,2, 0,0,0,8,0,W,0,64,0,0,0,0};
  put(startup, sizeof startup);
  put(source_pixels, 64 * sizeof source_pixels[0]);
  memcpy(expected[8], source_pixels, 64 * sizeof source_pixels[0]);
  assert(poll(&event, 1, 90) == 0);
  pthread_mutex_lock(&lock);
  assert(!first_content);
  pthread_mutex_unlock(&lock);
  const uint8_t last[] = {0,0,0,0,0,1,0,1,0,0,0,0,0,0,0,0};
  put(last, sizeof last);
  take(10);
  check_frame();
  acknowledge();
  check_slow_batch();
  check_empty_updates(true);
  check_duplicate_updates();
  check_hidden_updates();
  check_damage_updates();
  check_clipboard();
  check_image_clipboard();
  struct ControlRect legacy_download = browser_control(BROWSER_DOWNLOADS,336,270);
  assert(!browser_press(legacy_download.x+20,legacy_download.y+17,336,270));
  const uint8_t download_keys[] = {4,1,0,0,0,0,0xff,0xe3, 4,1,0,0,0,0,0,'j',
                                   4,0,0,0,0,0,0,'j', 4,0,0,0,0,0,0xff,0xe3};
  uint8_t key_events[sizeof download_keys];
  assert(recv(peer,key_events,sizeof key_events,MSG_WAITALL) == sizeof key_events);
  assert(!memcmp(key_events,download_keys,sizeof download_keys));
  check_mouse();
  check_input_under_backpressure();

  /* 零個子矩形的 RRE 更新只改動指定的區域。 */
  update(3, 7, 5, 2, 2);
  const uint8_t rre[] = {0, 0, 0, 0, 0xfe, 0xdc, 0xba, 0};
  put(rre, 3);
  assert(poll(&event, 1, 30) == 0);
  put(rre + 3, 3);
  assert(poll(&event, 1, 30) == 0);
  check_frame();
  put(rre + 6, 2);
  for (unsigned y = 7; y < 9; ++y)
    for (unsigned x = 3; x < 8; ++x)
      expected[y][x] = 0xbadcfe;
  take(10);
  check_frame();
  acknowledge();
  /* 有子矩形時須等完整資料，預讀的背景色不應提前覆寫桌面。 */
  update(1, 2, 3, 2, 2);
  const uint8_t indexed[] = {0,0,0,1, 0x78,0x56,0x34,0, 0x44,0x55,0x66,0,
                             0,1,0,0,0,1,0,2};
  put(indexed, 5);
  assert(poll(&event, 1, 30) == 0);
  put(indexed + 5, 13);
  assert(poll(&event, 1, 30) == 0);
  check_frame();
  put(indexed + 18, 2);
  take(10);
  for (unsigned y = 2; y < 4; y++)
    for (unsigned x = 1; x < 4; x++)
      expected[y][x] = x == 2 ? 0x665544 : 0x345678;
  check_frame();
  /* 傳一半時桌面仍能持鎖讀取上一張完整內容。 */
  update(0, 0, W, H, 0);
  put(source_pixels, sizeof source_pixels / 2);
  check_frame();
  put(source_pixels[H / 2], sizeof source_pixels / 2);
  memcpy(expected, source_pixels, sizeof expected);
  take(10);
  check_frame();
  copy_update(8, 7, 98, 75, 11, 3);
  copy_update(11, 3, 98, 75, 8, 7);
  copy_update(12, 9, 96, 50, 5, 9);
  copy_update(0, 0, W, H - 5, 0, 5);
  copy_update(0, 5, W, H - 5, 0, 0);

  /* 非滿寬、非整格的 Hextile 與後續的整列更新也要保留矩形外畫素。 */
  update(9, 6, 18, 17, 5);
  const uint8_t tiles[] = {2, 0xaa, 0xbb, 0xcc, 0, 0, 0, 0};
  put(tiles, sizeof tiles);
  for (unsigned y = 6; y < 23; ++y)
    for (unsigned x = 9; x < 27; ++x)
      expected[y][x] = 0xccbbaa;
  take(10);
  check_frame();
  update(0, 88, W, 8, 0);
  put(source_pixels, 8 * sizeof source_pixels[0]);
  memcpy(expected[88], source_pixels, 8 * sizeof source_pixels[0]);
  take(10);
  check_frame();

  check_fragmented_hextile();
  check_idle_scratch();

  /* 超過預讀緩衝區後中斷，已直接收進暫存區的半張新畫面也不能提前公布。 */
  update(0, 0, W, H, 0);
  _Static_assert(sizeof source_pixels / 2 > sizeof incoming, "測試必須跨越預讀邊界");
  memset(source_pixels, 0x27, sizeof source_pixels / 2);
  put(source_pixels, sizeof source_pixels / 2);
  check_frame();
  assert(shutdown(peer, SHUT_WR) == 0);
  assert(pthread_join(reader, NULL) == 0);
  joined = true;
  assert(failed);
  check_frame();
  disconnect_display();
  close(peer);

  /* 隱藏的視窗仍要收尾已退出的 Chrome 子程序。 */
  visible = false;
  child = fork();
  assert(child >= 0);
  if (!child) _exit(0);
  siginfo_t info;
  assert(!waitid(P_PID, (id_t)child, &info, WEXITED | WNOWAIT));
  closing = true;
  browser_poll();
  assert(!closing && child == 0);

  assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
  linkfd = pair[0]; peer = pair[1]; input_start = input_end = 0;
  unsigned char outside[] = {0, W - 1, 0, H - 1};
  put(outside, sizeof outside);
  assert(!copy_rectangle(&expected[0][0], W, H, 0, 0, 2, 2));
  put(outside, 2);
  assert(shutdown(peer, SHUT_WR) == 0);
  assert(!copy_rectangle(&expected[0][0], W, H, 0, 0, 2, 2));
  close(linkfd); close(peer);
  failed = false;
  check_download_button();
  check_close_under_backpressure();
  puts("Chrome 輸入回壓、空批次、首幀、重複畫面、隱藏與熄屏暫停、子程序收尾及像素回歸通過。");
  return 0;
}
