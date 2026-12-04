/* Linux socketpair 驗證 RFB 接收執行緒與桌面共用畫面的時序。連結時使用 --gc-sections。 */
#define _GNU_SOURCE
#undef NDEBUG
#include <stdatomic.h>
#include <stdlib.h>
static void track_free(void *ptr);
#define free track_free
#include "../linux/browser/client.c"
#undef free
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
const Hardware hal = {0};
void webview_defer_prewarm(bool defer) { (void)defer; }
static bool visible = true;
static bool screen_awake = true;
static unsigned redraws;
static bool retain_frame;
static struct DamageRegions refreshed;
bool window_content_visible(enum WinId id) { assert(id == WIN_BROWSER); return visible; }
bool linux_screen_awake(void) { return screen_awake; }
void desktop_invalidate(void) { redraws++; }
bool linux_refresh_browser_frame(const uint32_t *frame, unsigned w, unsigned h,
                                 const struct DamageRegions *damage) {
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
  assert(!browser_tap(20, 30, W * 2, H * 2 + 38));
  assert(browser_key(30, true) && browser_key(30, false));
  const uint8_t empty_update[] = {0, 0, 0, 0};
  put(empty_update, sizeof empty_update);
  take(queued);

  const uint8_t expected_messages[] = {
      5, 1, 0, 10, 0, 15, 5, 0, 0, 10, 0, 15,
      4, 1, 0, 0, 0, 0, 0, 'a', 4, 0, 0, 0, 0, 0, 0, 'a',
      3, 1, 0, 0, 0, 0, 0, W, 0, H};
  uint8_t messages[sizeof expected_messages];
  assert(recv(peer, messages, sizeof messages, MSG_WAITALL) == sizeof messages);
  assert(memcmp(messages, expected_messages, sizeof messages) == 0);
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

int main(void) {
  signal(SIGALRM, timed_out);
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
  uint8_t enc[20];
  const uint8_t expected_enc[] = {2, 0, 0, 4, 0, 0, 0, 1, 0, 0, 0, 5, 0, 0, 0, 2, 0, 0, 0, 0};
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
  check_close_under_backpressure();
  puts("Chrome 輸入回壓、空批次、首幀、重複畫面、隱藏與熄屏暫停、子程序收尾及像素回歸通過。");
  return 0;
}
