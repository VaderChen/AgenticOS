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
static unsigned detached;
void linux_image_detach(const uint32_t *frame) {
  assert(frame && frame == pixels);
  ++detached;
}

static void track_free(void *ptr) {
  if (ptr) {
    free(ptr);
    atomic_fetch_add(&released, 1);
  }
}
static uint64_t test_millis(void) { return 1; }
const Hardware hal = {.millis=test_millis};
void webview_defer_prewarm(bool defer) { (void)defer; }
static bool resizing, splitting;
bool linux_host_fullscreen_supported(void) { return false; }
void desktop_message_publish(uint32_t topic,uint64_t changed) { (void)topic; (void)changed; }
void send_frame(char type,const char *text) { (void)type; (void)text; assert(0); }
bool window_resizing(enum WinId id) { return id == WIN_BROWSER && resizing; }
bool windows_splitting(void) { return splitting; }
static bool visible = true;
static bool screen_awake = true;
static bool locked;
static bool real_chrome;
static unsigned mail_links;
static char mail_uri[BROWSER_URL_LIMIT+1];
static unsigned redraws;
static bool retain_frame;
static struct DamageRegions refreshed;
bool window_content_visible(enum WinId id) { assert(id == WIN_BROWSER); return visible; }
enum WinId window_focus(void) { return visible ? WIN_BROWSER : WIN_NONE; }
bool linux_screen_awake(void) { return screen_awake; }
bool screen_guard_active(void) { return locked; }
bool power_waiting(void) { return false; }
bool app_view_open_mailto(const char *uri) {
  if (strncmp(uri,"mailto:",7)) return false;
  snprintf(mail_uri,sizeof mail_uri,"%s",uri);
  ++mail_links;
  return true;
}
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
/* 由桌面執行緒重播局部更新，不讀取下一批尚未通知的像素。 */
static uint32_t *motion_frame;
static uint64_t motion_pixels;
static unsigned motion_frames;
bool linux_refresh_browser_frame(const uint32_t *frame, unsigned w, unsigned h,
                                 const struct DamageRegions *damage) {
  if (motion_frame) {
    assert(w == 1188 && h == 650);
    for (unsigned i=0; i<damage->count; ++i) {
      struct Region r = damage->areas[i];
      assert(r.x<w && r.y<h && r.w && r.h && r.w<=w-r.x && r.h<=h-r.y);
      for (unsigned y=r.y; y<r.y+r.h; ++y) {
        size_t offset = (size_t)y*w+r.x;
        memcpy(motion_frame+offset,frame+offset,r.w*sizeof *frame);
      }
      motion_pixels += r.w*r.h;
    }
    assert(!memcmp(motion_frame,frame,(size_t)w*h*sizeof *frame));
    ++motion_frames;
    return true;
  }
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
static void check_mail_link_stream(void) {
  int pair[2];
  assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,pair));
  url_fd = pair[0];
  /* 啟動網址應先於 RFB 尺寸協商，而且只送一次。 */
  const char initial[] = "https://example.test/start\n";
  char actual[sizeof initial];
  assert(!width);
  memcpy(url_queue,initial,sizeof initial-1);
  url_end = sizeof initial-1;
  browser_poll();
  assert(recv(pair[1],actual,sizeof actual,MSG_DONTWAIT)==sizeof initial-1);
  assert(!memcmp(actual,initial,sizeof initial-1) && !url_end);
  browser_poll();
  assert(recv(pair[1],actual,sizeof actual,MSG_DONTWAIT)<0 && errno==EAGAIN);
  browser_screen_changed(false);
  assert(dprintf(pair[1],"mailto:first")==12);
  receive_mail_links(true);
  assert(!mail_links);
  assert(dprintf(pair[1],"@example.test\n")==14);
  receive_mail_links(true);
  assert(mail_links==1 && !strcmp(mail_uri,"mailto:first@example.test"));

  assert(dprintf(pair[1],"mailto:private")==14);
  receive_mail_links(true);
  receive_mail_links(false);
  assert(dprintf(pair[1],"@example.test\n")==14);
  receive_mail_links(true);
  assert(mail_links==1);
  const char malformed[] = "mailto:a\0b@example.test\nhttps://example.test\n";
  assert(write(pair[1],malformed,sizeof malformed-1)==sizeof malformed-1);
  receive_mail_links(true);
  assert(mail_links==1);
  char too_long[BROWSER_URL_LIMIT+9];
  memset(too_long,'x',sizeof too_long);
  memcpy(too_long,"mailto:",7);
  too_long[sizeof too_long-1]='\n';
  assert(write(pair[1],too_long,sizeof too_long)==sizeof too_long);
  receive_mail_links(true);
  receive_mail_links(true);
  assert(mail_links==1);
  assert(dprintf(pair[1],"mailto:second@example.test\n")==27);
  receive_mail_links(true);
  assert(mail_links==2 && !strcmp(mail_uri,"mailto:second@example.test"));
  close(pair[1]);
  close(url_fd);
  url_fd = -1;
}

static void check_file_actions(void) {
  int pair[2];
  assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,pair));
  download_fd = pair[0];
  assert(browser_action_can(BROWSER_DOWNLOADS));
  assert(browser_action_caption(BROWSER_DOWNLOADS) == T_browser_import_downloads);
  for (unsigned i=0; i<2; ++i) {
    browser_action_run(BROWSER_DOWNLOADS);
    assert(file_transfer.worker > 0);
    assert(!browser_action_can(BROWSER_DOWNLOADS));
    browser_action_run(BROWSER_DOWNLOADS);
    assert(download_requests == i+1);
    siginfo_t info;
    assert(!waitid(P_PID,(id_t)file_transfer.worker,&info,WEXITED|WNOWAIT));
    poll_file_transfer(i == 0);
    assert(opened_directories == 1 && file_transfer.output == -1 && !file_transfer.worker);
  }
  assert(!browser_action_can(BROWSER_UPLOAD));
  file_transfer.can_upload = true;
  assert(browser_action_can(BROWSER_UPLOAD));
  browser_action_run(BROWSER_UPLOAD);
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
  puts("Chrome 檔案選單、選檔確認、重複操作及鎖定防護通過。");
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
  if (monotonic_ms() - started < 60)
    assert(poll(&event, 1, 35) == 0);  /* 不為每個矩形立即重畫。 */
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
  /* 一個游標像素改變後，後續不變的 Hextile、RRE 和 CopyRect 不應擴大重繪範圍。 */
  const uint8_t mixed[] = {0,0,0,4,
    0,180,0,90,0,1,0,1,0,0,0,0,0x66,0x55,0x44,0,
    0,1,0,0,0,2,0,1,0,0,0,5,2,0x35,0x43,0x87,0,
    0,1,0,0,0,2,0,1,0,0,0,2,0,0,0,0,0x35,0x43,0x87,0,
    0,1,0,0,0,2,0,1,0,0,0,1,0,1,0,0};
  put(mixed,sizeof mixed);
  expected[90][180]=0x445566;
  take(10);
  browser_poll();
  assert(refreshed.count==1 && refreshed.areas[0].x==180 && refreshed.areas[0].y==90 &&
         refreshed.areas[0].w==1 && refreshed.areas[0].h==1);
  check_frame();
  refreshed.count=0;
  /* 整片單色背景只擦除一個像素，重繪範圍應跟著縮小。 */
  uint32_t flat[16][48] = {0};
  flat[7][13]=color;
  update(60,30,48,16,0);
  put(flat,sizeof flat);
  take(10);
  browser_poll();
  update(60,30,48,16,2);
  put((const uint8_t[8]){0},8);
  take(10);
  browser_poll();
  for (unsigned row=30;row<46;++row) memset(&expected[row][60],0,sizeof flat[0]);
  assert(refreshed.count==1 && refreshed.areas[0].x==73 && refreshed.areas[0].y==37 &&
         refreshed.areas[0].w==1 && refreshed.areas[0].h==1);
  check_frame();
  refreshed.count=0;
  /* 非零起點、跨列擦除，保留相鄰的畫素。 */
  flat[7][13]=0;
  for (unsigned row=1;row<15;++row) flat[row][25]=color;
  update(60,30,48,16,0);
  put(flat,sizeof flat);
  take(10);
  browser_poll();
  update(60,30,48,16,2);
  put((const uint8_t[8]){0},8);
  take(10);
  browser_poll();
  assert(refreshed.count==1 && refreshed.areas[0].x==85 && refreshed.areas[0].y==31 &&
         refreshed.areas[0].w==1 && refreshed.areas[0].h==14);
  check_frame();
  memset(flat,0,sizeof flat);
  refreshed.count=0;
  /* 透過真實接收路徑在中央修改與復原，兩次只需刷新一列的單一異動畫素。 */
  for (unsigned step = 0; step < 2; ++step) {
    flat[7][13] = 0;
    flat[8][22] = step ? 0 : color;
    expected[38][82] = flat[8][22];
    update(60,30,48,16,0);
    put(flat,sizeof flat);
    take(10);
    browser_poll();
    assert(refreshed.count == 1 && refreshed.areas[0].x == 82 && refreshed.areas[0].y == 38 &&
           refreshed.areas[0].w == 1 && refreshed.areas[0].h == 1);
    check_frame();
    refreshed.count = 0;
  }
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

static void check_copy_widths(void) {
  /* 列距不同、起點錯開，驗證每列前後與其他列都沒有被改寫。 */
  static uint32_t src[5][2057], dest[5][2063], expected_copy[5][2063];
  for (unsigned y = 0; y < 5; ++y)
    for (unsigned x = 0; x < 2057; ++x)
      src[y][x] = y * 2057 + x;
  for (unsigned w = 1; w <= 2049; ++w) {
    memset(dest, 0xa5, sizeof dest);
    memset(expected_copy, 0xa5, sizeof expected_copy);
    for (unsigned y = 1; y <= 3; ++y)
      memcpy(&expected_copy[y][3], &src[y][1], w * sizeof(uint32_t));
    copy_browser_rows(&dest[1][3], 2063, &src[1][1], 2057, w, 3);
    assert(!memcmp(expected_copy, dest, sizeof dest));
  }
}

static void check_span_widths(void) {
  /* 起點故意錯開，兩端外側保留差異，檢查整塊與不滿一塊的比較範圍。 */
  enum { MAX_SPAN = 529 };
  uint32_t a[MAX_SPAN + 3] = {0}, b[MAX_SPAN + 4] = {0};
  b[1] = 1;
  for (unsigned w = 1; w <= MAX_SPAN; ++w) {
    b[w+2] = 1;
    assert(!span_differs(a+1,b+2,w));
    for (unsigned x = 0; x < w; ++x) {
      b[x+2] = 1u << (x % 32);
      assert(span_differs(a+1,b+2,w));
      b[x+2] = 0;
    }
    b[w+2] = 0;
  }
}

static void check_medium_rectangle_damage(void) {
  /* 模擬畫布與暫存列距不同，變更落在邊界、單列和不完整的末欄。 */
  uint32_t base[17][83] = {0}, incoming_frame[17][73] = {0};
  const struct Region box = {9,11,73,17};
  for (unsigned y = 0; y < box.h; ++y) {
    for (unsigned x = 0; x < box.w; ++x) {
      incoming_frame[y][x] = 1;
      struct DamageRegions changes = rectangle_damage(base[0],83,incoming_frame[0],73,box,W*H);
      assert(changes.count == 1);
      struct Region part = changes.areas[0];
      assert(part.y == box.y+y && part.h == 1);
      assert(part.x == box.x+x && part.w == 1);
      incoming_frame[y][x] = 0;
    }
  }
  assert(!rectangle_damage(base[0],83,incoming_frame[0],73,box,W*H).count);
  /* 小圖示、細直線等局部刷新，異動前後的相同列都不用重畫。 */
  for (unsigned w = 4; w <= 32; ++w) {
    unsigned h = (64 + w - 1) / w;
    struct Region icon = {box.x,box.y,w,h};
    for (unsigned y = 0; y < h; ++y) {
      incoming_frame[y][w-1] = 1;
      struct DamageRegions hit = rectangle_damage(base[0],83,incoming_frame[0],73,icon,W*H);
      assert(hit.count == 1 && hit.areas[0].y == icon.y+y && hit.areas[0].h == 1);
      assert(hit.areas[0].x+hit.areas[0].w == icon.x+w && hit.areas[0].w == 1);
      incoming_frame[y][w-1] = 0;
    }
    assert(!rectangle_damage(base[0],83,incoming_frame[0],73,icon,W*H).count);
    incoming_frame[0][0] = incoming_frame[h-1][w-1] = 1;
    struct DamageRegions corners = rectangle_damage(base[0],83,incoming_frame[0],73,icon,W*H);
    assert(corners.count == 1 && !memcmp(corners.areas,&icon,sizeof icon));
    incoming_frame[0][0] = incoming_frame[h-1][w-1] = 0;
  }
  /* 寬度跨過 8、16 的倍數時，兩側都必須收窄至實際變更的像素。 */
  for (unsigned w = 16; w <= box.w; ++w) {
    struct Region narrow = {box.x,box.y,w,box.h};
    for (unsigned x = 0; x < w; ++x) {
      incoming_frame[7][x] = 1;
      struct DamageRegions changes = rectangle_damage(base[0],83,incoming_frame[0],73,narrow,W*H);
      assert(changes.count == 1);
      struct Region part = changes.areas[0];
      assert(part.x == box.x + x);
      assert(part.w == 1);
      assert(part.y == box.y+7 && part.h == 1);
      incoming_frame[7][x] = 0;
    }
  }
  incoming_frame[2][32] = incoming_frame[14][39] = 1;
  struct DamageRegions changes = rectangle_damage(base[0],83,incoming_frame[0],73,box,W*H);
  assert(changes.count == 1 && changes.areas[0].x == box.x+32 && changes.areas[0].w == 8 &&
         changes.areas[0].y == box.y+2 && changes.areas[0].h == 13);
  /* 只有中間列的邊緣出現變更，逐一覆蓋左右兩段的每個像素。 */
  for (unsigned x = 0; x < 16; ++x) {
    incoming_frame[8][x] = incoming_frame[8][box.w-1-x] = 2;
    changes = rectangle_damage(base[0],83,incoming_frame[0],73,box,W*H);
    assert(changes.count == 1 && changes.areas[0].x == box.x+x &&
           changes.areas[0].w == box.w-2*x && changes.areas[0].y == box.y+2 &&
           changes.areas[0].h == 13);
    incoming_frame[8][x] = incoming_frame[8][box.w-1-x] = 0;
  }
}

static void check_strip_damage(void) {
  /* 首尾覆疊時仍需驗證中間每個像素，緊鄰色帶的異色像素不可影響判定。 */
  for (unsigned n=1;n<=65;++n) {
    uint32_t row[67]={0};
    for (unsigned i=1;i<=n;++i) row[i]=0x123456;
    assert(solid_row(row+1,n,0x123456));
    for (unsigned i=1;i<=n;++i) {
      row[i]^=1;
      assert(!solid_row(row+1,n,0x123456));
      row[i]^=1;
    }
  }
  enum { PITCH=960, HEIGHT=600 };
  static uint32_t screen[HEIGHT][PITCH], next[900*128];
  const struct Region boxes[]={{13,11,900,44},{37,17,128,560},{37,17,321,221},{29,7,217,289}};
  for (unsigned i=0;i<sizeof boxes/sizeof *boxes;i++) {
    struct Region r=boxes[i];
    for (unsigned j=0;j<2;j++) {
      next[9*r.w+17]=next[(r.h-7)*r.w+r.w-19]=j?0:1;
      frame_damage.count=0;
      commit_rectangle(screen[0],next,NULL,PITCH,HEIGHT,r);
      assert(frame_damage.count==2);
      for (unsigned k=0;k<frame_damage.count;k++)
        assert(frame_damage.areas[k].w==1 && frame_damage.areas[k].h==1);
      for (unsigned y=0;y<r.h;y++)
        assert(!memcmp(screen[r.y+y]+r.x,next+y*r.w,r.w*sizeof(uint32_t)));
      frame_damage.count=0;
      commit_rectangle(screen[0],next,NULL,PITCH,HEIGHT,r);
      assert(!frame_damage.count);
    }
  }
  /* 奇數寬高的中央行與列不能被略過。密集區應保持整塊。 */
  const struct Region panel={9,13,321,221};
  for (unsigned step=0;step<5;++step) {
    for (unsigned y=0;y<panel.h;++y) for (unsigned x=0;x<panel.w;++x) {
      bool corner=(x<72 || x>=panel.w-72) && (y<52 || y>=panel.h-52);
      bool small=(x<8 || x>=panel.w-8) && (y<8 || y>=panel.h-8);
      bool center=x==panel.w/2 || y==panel.h/2;
      next[y*panel.w+x]=step==0?corner:step==1?(corner || center):step==2?1:step==4 && small;
    }
    frame_damage.count=0;
    commit_rectangle(screen[0],next,NULL,PITCH,HEIGHT,panel);
    if (!step) {
      assert(frame_damage.count==4);
      for (unsigned k=0;k<frame_damage.count;k++)
        assert(frame_damage.areas[k].w==72 && frame_damage.areas[k].h==52);
    }
    if (step==4) {
      /* 四個小角落依繪圖層的合併成本，會形成兩條橫帶。 */
      assert(frame_damage.count==2);
      for (unsigned k=0;k<frame_damage.count;k++)
        assert(frame_damage.areas[k].w==panel.w && frame_damage.areas[k].h==8);
    }
    if (step==3) assert(frame_damage.count==1 && frame_damage.areas[0].w==panel.w &&
                        frame_damage.areas[0].h==panel.h);
    for (unsigned y=0;y<panel.h;++y)
      assert(!memcmp(screen[panel.y+y]+panel.x,next+y*panel.w,panel.w*sizeof *next));
  }
  frame_damage.count=0;
  preview_pending=false;
}

/* 以逐像素真值核對跨列距、窄邊、單色來源和非整塊寬度。 */
static void check_scroll_bounds(void) {
  enum { PITCH=521, ROWS=93 };
  static uint32_t original[ROWS][PITCH], patch[ROWS][PITCH-2];
  unsigned seed=137;
  for (unsigned i=0; i<1200; ++i) {
    unsigned w=9+i*47%(PITCH-10), h=8+i*31%(ROWS-8);
    unsigned stride=i%3 ? PITCH-2 : 0;
    unsigned left=w, right=0, top=h, bottom=0;
    for (unsigned j=0; j<1+i%7; ++j) {
      seed=seed*1664525u+1013904223u;
      unsigned x=seed%w;
      seed=seed*1664525u+1013904223u;
      unsigned y=seed%h;
      if (!j) y=0;
      if (j==1) y=h-1;
      original[y][x]=1;
      if (x<left) left=x;
      if (x+1>right) right=x+1;
      if (y<top) top=y;
      if (y+1>bottom) bottom=y+1;
    }
    struct Region box={17,33,w,h};
    struct DamageRegions changed=rectangle_damage(original[0],PITCH,patch[0],stride,box,1920*1080);
    struct Region expected_box={17+left,33+top,right-left,bottom-top};
    assert(changed.count && changed.count<=GFX_DAMAGE_MAX_REGIONS);
    struct Region bounds=changed.areas[0];
    for (unsigned j=0;j<changed.count;j++) {
      struct Region r=changed.areas[j];
      assert(r.w && r.h && r.x>=box.x && r.y>=box.y &&
             r.x+r.w<=box.x+w && r.y+r.h<=box.y+h);
      unsigned x=r.x<bounds.x?r.x:bounds.x, y=r.y<bounds.y?r.y:bounds.y;
      unsigned end_x=r.x+r.w>bounds.x+bounds.w?r.x+r.w:bounds.x+bounds.w;
      unsigned end_y=r.y+r.h>bounds.y+bounds.h?r.y+r.h:bounds.y+bounds.h;
      bounds=(struct Region){x,y,end_x-x,end_y-y};
      for (unsigned k=0;k<r.h;k++)
        memset(original[r.y-box.y+k]+r.x-box.x,0,r.w*sizeof(uint32_t));
    }
    assert(!memcmp(&bounds,&expected_box,sizeof bounds));
    for (unsigned y=0;y<h;y++) assert(!memcmp(original[y],patch[0],w*sizeof(uint32_t)));
    memset(original,0,h*sizeof original[0]);
  }
}

/* 檢查每一格的遮罩，含不滿八列、單色背景、未對齊列距及最右位元。
 * 左右兩條捲軸同時更新時，不得擴大到中央未變的文件。 */
static void check_damage_bands(void) {
  enum { PITCH=RFB_FRAME_MAX_W+7, ROWS=103 };
  static uint32_t frame[PITCH*ROWS], source[RFB_FRAME_MAX_W*ROWS];
  const unsigned widths[]={1,31,32,33,63,64,65,959,960,1889,1919,RFB_FRAME_MAX_W};
  for (unsigned k=0;k<sizeof widths/sizeof *widths;k++) {
    unsigned width=widths[k];
    for (unsigned h=1;h<=8;h++) {
      for (unsigned start=0;start<width;start+=32) {
        unsigned x=start+31<width ? start+31 : width-1;
        unsigned offset=(h-1)*PITCH+x;
        frame[offset]=1;
        uint64_t expected=UINT64_C(1)<<(start/32);
        assert(band_changes(frame,PITCH,source,width,width,h)==expected);
        assert(band_changes(frame,PITCH,source,0,width,h)==expected);
        frame[offset]=0;
      }
    }
    if (width<512) continue;
    for (unsigned row=0;row<ROWS;row++) {
      frame[row*PITCH+1]=7;
      frame[row*PITCH+width-1]=9;
    }
    struct Region box={5,7,width,ROWS};
    for (unsigned mode=0;mode<2;mode++) {
      struct DamageRegions r=rectangle_damage(frame,PITCH,source,mode ? width : 0,box,width*ROWS);
      assert(r.count==2);
      unsigned left=0,right=0;
      for (unsigned i=0;i<r.count;i++) {
        struct Region part=r.areas[i];
        assert(part.w==1 && part.h==ROWS && part.y==box.y);
        left+=part.x==box.x+1;
        right+=part.x==box.x+width-1;
      }
      assert(left==1 && right==1);
    }
    memset(frame,0,sizeof frame);
  }
}

/* 合併後的分區可能含有沒變的邊條，裁切後仍須能完全還原畫格。 */
static void check_merged_damage(void) {
  enum { ROWS=101, COLS=199, PITCH=211 };
  static uint32_t frame[ROWS][PITCH],incoming[ROWS][COLS];
  unsigned seed=101;
  for (unsigned trial=0;trial<500;trial++) {
    unsigned pitch=trial%2 ? COLS : 0;
    memset(frame,0,sizeof frame);
    for (unsigned j=0;j<=trial%23;j++) {
      seed=seed*1664525u+1013904223u;
      unsigned x=seed%COLS;
      seed=seed*1664525u+1013904223u;
      frame[seed%ROWS][x]=1;
    }
    struct Region box={7,11,COLS,ROWS};
    struct DamageRegions changes=rectangle_damage(frame[0],PITCH,incoming[0],pitch,box,COLS*ROWS);
    assert(changes.count && changes.count<=GFX_DAMAGE_MAX_REGIONS);
    for (unsigned j=0;j<changes.count;j++) {
      struct Region r=changes.areas[j];
      assert(r.w && r.h && r.x>=box.x && r.y>=box.y &&
             r.x+r.w<=box.x+COLS && r.y+r.h<=box.y+ROWS);
      for (unsigned y=0;y<r.h;y++) memset(frame[r.y-box.y+y]+r.x-box.x,0,r.w*sizeof(uint32_t));
    }
    for (unsigned y=0;y<ROWS;y++) assert(!memcmp(frame[y],incoming[0],sizeof incoming[0]));
  }
}

/* 中央文件捲動，左右固定欄可能各有一個未被取樣的小變更。 */
static void check_dense_margins(void) {
  enum { PITCH=341, COLS=319, ROWS=181 };
  static uint32_t frame[ROWS][PITCH],incoming[ROWS][COLS];
  for (unsigned trial=0;trial<160;trial++) {
    unsigned pitch=trial%2 ? COLS : 0;
    unsigned left=trial%97, right=COLS-1-((trial*13)%100);
    unsigned top=trial%17, bottom=ROWS-1-trial%23;
    memset(frame,0,sizeof frame);
    for (unsigned y=top;y<=bottom;y++)
      for (unsigned x=left;x<=right;x++) frame[y][x]=1;
    if (trial%3==0) frame[79][left/=2]=2;
    if (trial%5==0) frame[92][right=(right+COLS)/2]=3;
    struct Region box={9,7,COLS,ROWS};
    struct DamageRegions changes=rectangle_damage(frame[0],PITCH,incoming[0],pitch,box,COLS*ROWS);
    assert(changes.count==1);
    struct Region r=changes.areas[0];
    assert(r.x==box.x+left && r.y==box.y+top && r.w==right-left+1 && r.h==bottom-top+1);
  }
}

/* 同一份資料以緊密和帶填充的列距比對，並逐列插入不對齊的側欄變更。 */
static void check_contiguous_margins(void) {
  enum { ROWS=79, STRIDE=962 };
  static uint32_t a[STRIDE*ROWS],b[STRIDE*ROWS];
  const unsigned widths[]={255,319,960,961};
  for (unsigned w=0;w<sizeof widths/sizeof *widths;w++) {
    unsigned width=widths[w];
    struct Region box={2,3,width,ROWS};
    for (unsigned i=0;i<ROWS*4;i++) {
      unsigned left=i%4==0 ? 0 : width/4-1;
      unsigned right=i%4==1 ? width : width*3/4;
      unsigned top=i%5,bottom=ROWS-i%7;
      memset(a,0,sizeof a);
      for (unsigned y=top;y<bottom;y++)
        for (unsigned x=left;x<right;x++) a[y*width+x]=1;
      unsigned y=i/4;
      if (y>=top && y<bottom) {
        if (left && i%4!=3) { left/=2; a[y*width+left]=2; }
        if (right<width && i%4!=2) { right+=(width-right)/2; a[y*width+right-1]=3; }
      }
      struct Region fast=trim_rectangle(a,width,b,width,box);
      struct Region padded=trim_rectangle(a,width,b,STRIDE,box);
      assert(fast.x==box.x+left && fast.y==box.y+top && fast.w==right-left && fast.h==bottom-top);
      assert(!memcmp(&fast,&padded,sizeof fast));
    }
  }
#if defined(__x86_64__)
  printf("Chrome 連續側欄與非對齊邊界通過，AVX2=%d\n",browser_has_avx2());
#else
  puts("Chrome 連續側欄與非對齊邊界通過");
#endif
}

static void check_large_rectangle_damage(void) {
  static uint32_t frame[H][W];
  static uint32_t partial[H-2][W-16];
  struct pollfd event = {.fd=update_fd,.events=POLLIN};
  const unsigned before = redraws;
  retain_frame = true;
  memcpy(frame,expected,sizeof frame);
  frame[5][4] ^= 0x00125789;
  frame[H-6][W-5] ^= 0x000defab;
  update(0,0,W,H,0);
  put(frame,sizeof frame/2);
  assert(poll(&event,1,30) == 0);
  check_frame();
  put(frame[H/2],sizeof frame/2);
  take(10);
  memcpy(expected,frame,sizeof expected);
  browser_poll();
  const struct Region sparse[] = {{4,5,1,1},{W-5,H-6,1,1}};
  assert(redraws == before && refreshed.count == 2 && !memcmp(refreshed.areas,sparse,sizeof sparse));
  check_frame();

  for (unsigned row = 0; row < H-2; row++)
    memcpy(partial[row],expected[row+1]+8,sizeof partial[row]);
  partial[0][0] ^= 0x00010203;
  partial[H-3][W-17] ^= 0x00030201;
  update(8,1,W-16,H-2,0);
  put(partial,sizeof partial);
  take(10);
  expected[1][8] = partial[0][0];
  expected[H-2][W-9] = partial[H-3][W-17];
  browser_poll();
  const struct Region clipped[] = {{8,1,1,1},{W-9,H-2,1,1}};
  assert(redraws == before && refreshed.count == 2 && !memcmp(refreshed.areas,clipped,sizeof clipped));
  check_frame();

  update(8,1,W-16,H-2,0);
  put(partial,sizeof partial);
  take(10);
  assert(poll(&event,1,30) == 0);

  for (unsigned row = 0; row < H; row++)
    for (unsigned col = 0; col < W; col++)
      frame[row][col] = expected[row][col] ^ 0x00ffffff;
  update(0,0,W,H,0);
  put(frame,sizeof frame);
  take(10);
  memcpy(expected,frame,sizeof expected);
  browser_poll();
  const struct Region whole = {0,0,W,H};
  assert(redraws == before && refreshed.count == 1 && !memcmp(refreshed.areas,&whole,sizeof whole));
  check_frame();
  retain_frame = false;
}

static void check_hidden_updates(bool gradient) {
  /* 每個圖樣獨立計算隱藏與還原造成的重繪。上一輪回到前景時已有一次重繪。 */
  const unsigned initial_redraws=redraws;
  const uint32_t color = 0x123456;
  struct pollfd requests = {.fd = peer, .events = POLLIN};
  struct pollfd event = {.fd = update_fd, .events = POLLIN};
  uint32_t saved[H][W];
  memcpy(saved,expected,sizeof saved);
  for (unsigned y=0;y<H;++y)
    for (unsigned x=0;x<W;++x) expected[y][x]=x+0x50500+(gradient ? y*0x100 : 0);
  update(0,0,W,H,0);
  put(expected,sizeof expected);
  take(10);
  acknowledge();
  check_frame();
  assert(browser_idle_wait(1000,30000)==30000);
  visible = false;
  browser_poll();
  assert(browser_update_fd() == -1);
  unsigned before=detached;
  assert(browser_idle_wait(1000,30000)==2000);
  assert(browser_idle_wait(2999,30000)==1 && detached==before);
  pthread_mutex_lock(&lock);
  assert(browser_idle_wait(3000,30000)==30000 && !idle_frame.base);
  pthread_mutex_unlock(&lock);
  assert(browser_idle_wait(3000,30000)==30000 && detached==before+1);
  bool small_pages=sysconf(_SC_PAGESIZE)<=16384;
  if (small_pages) assert(browser_buffers().frame<(gradient ? sizeof expected : sizeof expected/2));
  struct BrowserBuffers hidden=browser_buffers();
  assert(hidden.hidden_canvas==sizeof expected && hidden.reclaimed==sizeof expected-hidden.frame);
  unsigned char snapshot[BROWSER_PERF_V3_BYTES];
  assert(browser_performance(snapshot,3)==sizeof snapshot && snapshot[1]==3);
  assert(be32(snapshot+94)==hidden.hidden_canvas && be32(snapshot+102)==hidden.reclaimed);
  /* 已請求的畫面可完整接收，隱藏期間不會送下一次請求。 */
  update(0, 0, 1, 1, 0);
  uint64_t limit=monotonic_ms()+2000;
  for (;;) {
    pthread_mutex_lock(&lock);
    bool reading=receiving_frame;
    pthread_mutex_unlock(&lock);
    if (reading) break;
    assert(monotonic_ms()<limit);
    poll(NULL,0,1);
  }
  assert(browser_idle_wait(6000,30000)==30000);
  assert(browser_buffers().frame==sizeof expected);
  check_frame();
  put(&color, sizeof color);
  expected[0][0] = color;
  assert(poll(&event, 1, 1000) == 1);
  assert(poll(&requests, 1, 120) == 0);
  browser_poll();
  assert(redraws==initial_redraws);
  check_frame();
  assert(browser_idle_wait(7000,30000)==2000);
  browser_idle_wait(9000,30000);
  pthread_mutex_lock(&lock);
  assert(visible_frame().data==pixels && !idle_frame.base);
  pthread_mutex_unlock(&lock);
  assert(browser_buffers().hidden_canvas==sizeof expected && !browser_buffers().reclaimed);
  check_frame();
  assert(browser_idle_wait(10000,30000)==2000);
  browser_idle_wait(12000,30000);
  if (small_pages) assert(browser_buffers().frame<(gradient ? sizeof expected : sizeof expected/2));
  visible = true;
  assert(browser_update_fd() == update_fd);
  browser_poll();
  assert(!browser_buffers().hidden_canvas && !browser_buffers().reclaimed);
  check_frame();
  assert(redraws == initial_redraws+1 && poll(&event, 1, 0) == 0);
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
  assert(redraws == initial_redraws+1);
  check_frame();
  memcpy(expected,saved,sizeof expected);
  expected[0][0]=color;
  update(0,0,W,H,0);
  put(expected,sizeof expected);
  take(10);
  acknowledge();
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

/* 用快照比對重疊搬移，也要求所有變更區外的像素完全不寫入。 */
static void check_sparse_bands(void) {
  enum { pitch = 160, height = 56, width = 128, rows = 40 };
  uint32_t before[pitch*height], actual[pitch*height], want[pitch*height];
  for (unsigned i = 0; i < pitch*height; ++i) before[i] = i + 1;
  unsigned seed = 73;
  for (unsigned trial = 0; trial < 1000; ++trial) {
    unsigned x = trial & 1 ? 24 : 2, sx = 26 - x;
    unsigned y = trial & 2 ? 12 : 1, sy = trial & 4 ? y : 13 - y;
    struct Region box = {x,y,width,rows};
    struct DamageRegions updates = {.count=4, .areas={
      {x+120,y,8,rows},{x,y,8,rows},{x+5,y+4,6,7},{x+11,y+8,3,11}
    }};
    if (trial >= 8) {
      updates.count = 2 + trial%3;
      for (unsigned i = 0; i < updates.count; ++i) {
        unsigned v[4];
        for (unsigned j=0;j<4;++j) {
          seed = seed*1664525u + 1013904223u;
          v[j] = seed >> 8;
        }
        unsigned left = v[0]%width, top = v[1]%rows;
        updates.areas[i] = (struct Region){x+left,y+top,1+v[2]%(width-left),1+v[3]%(rows-top)};
      }
    }
    memcpy(actual,before,sizeof actual);
    memcpy(want,before,sizeof want);
    for (unsigned i = 0; i < updates.count; ++i) {
      struct Region part = updates.areas[i];
      for (unsigned j = 0; j < part.h; ++j) {
        unsigned start = (part.y+j)*pitch + part.x;
        unsigned from = (sy+part.y-y+j)*pitch + sx+part.x-x;
        memcpy(want+start,before+from,part.w*sizeof *want);
      }
    }
    copy_sparse_rows(actual+y*pitch+x,actual+sy*pitch+sx,pitch,box,&updates,y>sy,x>sx);
    assert(!memcmp(actual,want,sizeof want));
  }
  puts("Chrome 1000 組稀疏區間與重疊捲動逐像素比對通過");
}

/* 大面積搬移時只有少數文字改變，兩個方向都要保留重疊來源。 */
static void check_center_scroll(void) {
  retain_frame=true;
  for (unsigned down=0;down<2;down++) {
    memset(expected,0,sizeof expected);
    for (unsigned y=0;y<H;y++)
      for (unsigned x=62;x<W-62;x++) expected[y][x]=y+1;
    update(0,0,W,H,0);
    put(expected,sizeof expected);
    take(10);
    browser_poll();
    refreshed.count=0;
    copy_update(0,down,W,H-1,0,1-down);
    browser_poll();
    assert(refreshed.count==1);
    struct Region r=refreshed.areas[0];
    assert(r.x==62 && r.y==down && r.w==W-124 && r.h==H-1);
  }
  retain_frame=false;
}

static void check_sparse_scroll(void) {
  const unsigned moves[][4] = {{6,4,1,1},{1,1,6,4},{6,1,1,1},{1,1,6,1}};
  retain_frame = true;
  for (unsigned n=0; n<4; ++n) {
    memset(expected,0,sizeof expected);
    expected[9][12] = 0xabcdef;
    expected[10][13] = 0x987654;
    expected[82][174] = 0x345678;
    update(0,0,W,H,0);
    put(expected,sizeof expected);
    take(10);
    browser_poll();
    refreshed.count=0;
    const unsigned *m=moves[n];
    copy_update(m[0],m[1],W-8,H-5,m[2],m[3]);
    browser_poll();
    unsigned area=0;
    for (unsigned i=0;i<refreshed.count;i++)
      area+=refreshed.areas[i].w*refreshed.areas[i].h;
    printf("Chrome 捲動方向 %u，更新 %u / %u 畫素\n",n,area,(W-8)*(H-5));
    assert(area && area<=2048);
  }
  retain_frame=false;
}

/* 非對齊的原始格，含右側窄列與底部不足 16 列的區塊。 */
static void check_raw_tiles(void) {
  update(7, 5, 19, 21, 5);
  for (unsigned y = 0; y < 21; y += 16) {
    for (unsigned x = 0; x < 19; x += 16) {
      const uint8_t mode = 1;
      put(&mode, 1);
      unsigned cols = x ? 3 : 16;
      for (unsigned row = y; row < y + 16 && row < 21; ++row) {
        uint32_t *dst = expected[5 + row] + 7 + x;
        for (unsigned col = 0; col < cols; ++col)
          dst[col] = 0x550000 + row * 256 + x + col;
        put(dst, cols * sizeof *dst);
      }
    }
  }
  take(10);
  check_frame();
}

static void check_fragmented_hextile(void) {
  enum { SIDE = 64, TILES_PER_ROW = SIDE / 16, COUNT = 255 };
  uint8_t tiles[TILES_PER_ROW * TILES_PER_ROW][6 + COUNT * 6] = {0};
  _Static_assert(sizeof tiles > sizeof input_buffer.bytes, "Hextile 測試須跨越接收緩衝區");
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
  size_t cut = sizeof input_buffer.bytes - 5;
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

static void check_buffered_rre(void) {
  enum { STRIDE = 48, ROWS = 32, START = 3 };
  struct Region box = {5, 3, 35, 27};
  static uint32_t canvas[ROWS][STRIDE], reference[ROWS][STRIDE];
  uint8_t *wire = input_buffer.bytes + START;
  for (unsigned count = 1; count <= 9; ++count) {
    memset(wire, 0, 8 + 12 * count);
    wire[3] = count;
    wire[4] = 41;
    /* 每多一條垂直線就多出兩個色塊。第八條開始須退回一般解碼。 */
    for (unsigned i = 0; i < count; ++i) {
      uint8_t *part = wire + 8 + 12 * i;
      part[0] = i + 1;
      part[5] = 2 * i + 1;
      part[9] = 1;
      part[11] = box.h;
    }
    input_end = START + 8 + 12 * count;
    input_buffer.bytes[input_end++] = 0x55;
    input_start = START;
    assert(decode_rectangle(2, &reference[box.y][box.x], box.w, box.h, STRIDE));
    assert(input_start == input_end - 1);
    input_start = START;
    frame_damage.count = 0;
    preview_pending = false;
    if (2 * count + 1 > RFB_BANDS) {
      assert(!try_buffered_plan(*canvas, STRIDE, box, true));
      assert(input_start == START && !frame_damage.count && !preview_pending);
      assert(canvas[box.y][box.x + 2 * count - 1] == 41);
      assert(decode_rectangle(2, &canvas[box.y][box.x], box.w, box.h, STRIDE));
    } else {
      assert(try_buffered_plan(*canvas, STRIDE, box, true));
      assert(frame_damage.count && preview_pending);
      frame_damage.count = 0;
      preview_pending = false;
      input_start = START;
      assert(try_buffered_plan(*canvas, STRIDE, box, true));
      assert(!frame_damage.count && !preview_pending);
    }
    assert(input_start == input_end - 1 && input_buffer.bytes[input_start] == 0x55);
    assert(!memcmp(canvas, reference, sizeof canvas));
  }
  input_start = input_end = 0;
}

static void check_buffered_tiles(void) {
  check_buffered_rre();
  uint32_t color=0;
  const uint8_t tile[]={2,1,2,3,0,0,0,0,0x55};
  input_start=3;
  memcpy(input_buffer.bytes+input_start,tile,sizeof tile);
  input_end=input_start+7;
  assert(!buffered_solid_tile(17,17,&color) && input_start==3);
  input_end=input_start+sizeof tile;
  for (unsigned i=5;i<8;++i) {
    input_buffer.bytes[3+i]=8;
    assert(!buffered_solid_tile(17,17,&color) && input_start==3);
    input_buffer.bytes[3+i]=0;
  }
  assert(buffered_solid_tile(17,17,&color) && color==0x030201);
  assert(input_start==11 && input_buffer.bytes[input_start]==0x55);
  /* 非對齊起點、跨列繼承背景、右下裁切及下一筆資料。 */
  const uint8_t bands[]={2,1,2,3,0,0,2,4,5,6,0, 2,1,2,3,0,0,2,4,5,6,0, 0,0,0, 0x55};
  uint32_t canvas[40][40]={0}, reference[40][40]={0};
  struct Region box={3,2,35,33};
  input_start=3;
  memcpy(input_buffer.bytes+3,bands,sizeof bands);
  for (input_end=3;input_end<3+sizeof bands-1;++input_end)
    assert(!commit_buffered_bands(*canvas,40,box) && input_start==3);
  ++input_end;
  input_buffer.bytes[input_end-2]=8;
  assert(!commit_buffered_bands(*canvas,40,box) && input_start==3);
  input_buffer.bytes[input_end-2]=0;
  assert(!memcmp(canvas,reference,sizeof canvas) && !frame_damage.count && !preview_pending);
  assert(decode_rectangle(5,&reference[2][3],35,33,40));
  assert(input_start==input_end-1);
  input_start=3;
  assert(commit_buffered_bands(*canvas,40,box) && input_start==input_end-1);
  assert(!memcmp(canvas,reference,sizeof canvas) && frame_damage.count && preview_pending);
  frame_damage.count=0;
  preview_pending=false;
  input_start=3;
  assert(commit_buffered_bands(*canvas,40,box) && !frame_damage.count && !preview_pending);
  input_start=input_end=0;
  for (unsigned i=0;i<25;++i) {
    input_buffer.bytes[input_end++]=2;
    uint32_t bg=i+1;
    memcpy(input_buffer.bytes+input_end,&bg,sizeof bg);
    input_end+=sizeof bg;
  }
  static uint32_t complex[80*80];
  assert(!commit_buffered_bands(complex,80,(struct Region){0,0,80,80}));
  assert(!input_start && !frame_damage.count && !preview_pending);
  assert(decode_rectangle(5,complex,80,80,80) && complex[80*80-1]==25);
  input_start=input_end=0;
}

/* 先傳跨列背景，再穿插兩個相距較遠的細節格和不足 16 像素的尾格。 */
static void check_mixed_tiles(void) {
  enum { STRIDE=355, ROWS=75, RW=345, RH=68 };
  static uint32_t screen[ROWS][STRIDE], expected[ROWS][STRIDE];
  struct Region box = {5, 4, RW, RH};
  const unsigned start = 3;
  uint8_t *p = input_buffer.bytes + start;
  *p++ = 2;
  const uint32_t bg = 0x224466;
  memcpy(p, &bg, 4);
  p += 4;
  for (unsigned i=1; i<110; ++i) {
    if (i==22 || i==85 || i==109) {
      /* 同一像素覆寫兩次。 */
      const uint8_t two[] = {24,2, 0x55,0x22,0,0,0x83,0, 0xaa,0x77,0,0,0x83,0};
      memcpy(p, two, sizeof two);
      p += sizeof two;
    } else *p++ = 0;
  }
  size_t end = p - input_buffer.bytes;
  *p = 0xee;
  input_start = start;
  assert(!preview_pending && !frame_damage.count);
  for (input_end = start; input_end < end; ++input_end) {
    assert(!commit_buffered_bands(*screen, STRIDE, box));
    assert(input_start == start && !preview_pending && !frame_damage.count);
  }
  assert(!memcmp(screen, expected, sizeof screen));
  input_end = end + 1;
  p[-1] = 1; /* 尾格只剩四列，第 4 列不可向下畫兩格。 */
  assert(!commit_buffered_bands(*screen, STRIDE, box) && input_start == start);
  assert(!preview_pending && !frame_damage.count && !memcmp(screen, expected, sizeof screen));
  p[-1] = 0;
  assert(decode_rectangle(5, &expected[box.y][box.x], RW, RH, STRIDE) && input_start == end);
  input_start = start;
  assert(commit_buffered_bands(*screen, STRIDE, box) && input_start == end);
  assert(!memcmp(screen, expected, sizeof screen) && preview_pending && frame_damage.count);
  frame_damage.count = 0;
  preview_pending = false;
  input_start = start;
  assert(commit_buffered_bands(*screen, STRIDE, box) && !preview_pending && !frame_damage.count);
  input_start = start;
  p[-6] ^= 1;
  assert(commit_buffered_bands(*screen, STRIDE, box) && preview_pending);
  expected[box.y+RH-1][box.x+RW-1] ^= 1;
  assert(!memcmp(screen, expected, sizeof screen));
  struct Region changed = frame_damage.areas[0];
  assert(frame_damage.count == 1 && changed.w == 1 && changed.h == 1 &&
         changed.x == box.x+RW-1 && changed.y == box.y+RH-1);
  frame_damage.count = 0;
  preview_pending = false;
  /* 第九格超出細節容量時，整塊退回常規解碼器。 */
  input_start = start;
  p = input_buffer.bytes + start + 5;
  for (unsigned i=0; i<=RFB_DETAILS; ++i) {
    const uint8_t dot[] = {24,1, 0x11,0x22,0,0,0x00,0};
    memcpy(p, dot, sizeof dot);
    p += sizeof dot;
  }
  input_end = p - input_buffer.bytes;
  struct Region wide = {0,0,(RFB_DETAILS+2)*16,16};
  assert(!commit_buffered_bands(*screen, STRIDE, wide));
  assert(input_start == start && !preview_pending && !frame_damage.count);
  assert(!memcmp(screen, expected, sizeof screen));
  assert(decode_rectangle(5, *screen, wide.w, wide.h, STRIDE) && input_start == input_end);
  assert(screen[0][wide.w-16] == 0x2211);
  input_start = input_end = 0;
}

/* 單列或單欄的細線跨越細節格容量。測試前景繼承與逐格指定色彩兩條路徑。 */
static void check_stripe_tiles(void) {
  enum { LONG=317, SHORT=13, STRIDE=LONG+9, ROWS=LONG+7, START=3 };
  static uint32_t screen[ROWS][STRIDE], reference[ROWS][STRIDE];
  for (unsigned axis=0;axis<2;axis++) for (unsigned colored=0;colored<2;colored++) {
    struct Region box={4,3,axis?SHORT:LONG,axis?LONG:SHORT};
    uint8_t *p=input_buffer.bytes+START;
    for (unsigned i=0;i<LONG;i+=16) {
      unsigned n=LONG-i<16?LONG-i:16;
      *p++=(i?0:2)|(colored?24:(i?8:12));
      if (!i) {memset(p,0,4);p+=4;}
      if (!colored && !i) {memset(p,0x23,4);p+=4;}
      *p++=1;
      if (colored) {memset(p,0x23,4);p+=4;}
      *p++=axis?0x40:4;
      *p++=axis?16+n-1:((n-1)<<4)|1;
    }
    size_t end=p-input_buffer.bytes;
    *p=0x55;
    memset(screen,0,sizeof screen);
    memset(reference,0,sizeof reference);
    input_start=START;
    frame_damage.count=0;
    preview_pending=false;
    for (input_end=START;input_end<end;input_end++) {
      assert(!commit_buffered_bands(*screen,STRIDE,box));
      assert(input_start==START && !frame_damage.count && !preview_pending);
    }
    uint8_t last=p[-1];
    p[-1]=0xff;
    assert(!commit_buffered_bands(*screen,STRIDE,box));
    assert(input_start==START && !memcmp(screen,reference,sizeof screen));
    p[-1]=last;
    input_end=end+1;
    assert(decode_rectangle(5,&reference[box.y][box.x],box.w,box.h,STRIDE));
    assert(input_start==end);
    input_start=START;
    assert(commit_buffered_bands(*screen,STRIDE,box));
    assert(input_start==end && !memcmp(screen,reference,sizeof screen));
    assert(frame_damage.count==1 && preview_pending);
    struct Region changed=frame_damage.areas[0];
    assert(changed.x==box.x+(axis?4:0) && changed.y==box.y+(axis?0:4));
    assert(changed.w==(axis?2:LONG) && changed.h==(axis?LONG:2));
    input_start=START;
    frame_damage.count=0;
    preview_pending=false;
    assert(commit_buffered_bands(*screen,STRIDE,box));
    assert(input_start==end && !frame_damage.count && !preview_pending);
  }
  input_start=input_end=0;
}

/* 讓原始格指標在緩衝區尾端建立，下一格背景色必須搬移後重試。 */
static void check_plan_refill(void) {
  struct RfbTilePlan plan;
  uint8_t wire[1025 + 5 + 70 + 1] = {1};
  memset(wire+1,0x35,1024);
  wire[1025] = 2;
  wire[1026] = 0x61;
  wire[sizeof wire-1] = 0xe3;
  for (size_t left=1025; left<=1030; ++left) {
    input_start = sizeof input_buffer.bytes - left;
    input_end = sizeof input_buffer.bytes;
    memcpy(input_buffer.bytes+input_start,wire,left);
    put(wire+left,sizeof wire-left);
    size_t used = receive_tile_plan(&plan,W,H);
    assert(used == sizeof wire-1 && plan.details == 1);
    assert(plan.tile[0].pixels[255] == 0x35353535 && plan.solid[0].color == 0x61);
    input_start += used;
    uint8_t sentinel;
    assert(readall(&sentinel,1) && sentinel == 0xe3);
  }
  /* 第九格超出細節容量，原解碼器必須能從第一格完整重讀。 */
  uint8_t raw[9][1025];
  for (unsigned i=0; i<9; ++i) {
    memset(raw[i],i+1,sizeof raw[i]);
    raw[i][0]=1;
  }
  input_start = input_end = 0;
  put(raw,sizeof raw);
  assert(!receive_tile_plan(&plan,144,16) && !input_start);
  uint32_t decoded[16][144];
  assert(decode_rectangle(5,*decoded,144,16,144));
  for (unsigned y=0; y<16; ++y)
    for (unsigned x=0; x<144; ++x) assert(decoded[y][x] == (x/16+1)*0x01010101u);
  /* 8 個原始格加上 9,000 個旗標，僅超過預讀容量，細節格仍未超限。 */
  enum { COLS=1920, ROWS=1200, FLAGS=COLS/16*(ROWS/16) };
  static uint8_t large[FLAGS+8*1024+4+1];
  memcpy(large,raw,8*1025);
  large[8*1025]=2;
  large[8*1025+1]=0x73;
  large[sizeof large-1]=0xf1;
  input_start = input_end = 0;
  put(large,sizeof large);
  assert(!receive_tile_plan(&plan,COLS,ROWS) && !input_start);
  assert(input_end == sizeof input_buffer.bytes);
  uint32_t *screen = malloc(COLS*ROWS*sizeof *screen);
  assert(screen && decode_rectangle(5,screen,COLS,ROWS,COLS));
  for (unsigned y=0; y<ROWS; ++y)
    for (unsigned x=0; x<COLS; ++x)
      assert(screen[y*COLS+x] == (y<16 && x<128 ? (x/16+1)*0x01010101u : 0x73));
  free(screen);
  uint8_t marker;
  assert(readall(&marker,1) && marker==0xf1);
  input_start = input_end = 0;
}

static void check_idle_scratch(void) {
  assert(!renew_scratch(RFB_RETAIN_PIXELS, RFB_RETAIN_PIXELS));
  assert(!renew_scratch(320 * 200, 1920 * 1080));
  assert(renew_scratch(960 * 540, 1920 * 1080));
  assert(renew_scratch(320 * 200, 320 * 200));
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
  struct BrowserBuffers b=browser_buffers();
  assert(b.frame==sizeof source_pixels && !b.previous && !b.scratch);
  unsigned char out[BROWSER_PERF_V2_BYTES];
  assert(browser_performance(out,2)==sizeof out && out[1]==2 && be32(out+70)==sizeof source_pixels);
  assert(browser_performance(out,1)==BROWSER_PERF_BYTES && out[1]==1);
  assert(!browser_performance(out,4));
  check_frame();

  /* 預讀上限內的原始矩形不配置暫存，半包也不可提早公布。 */
  uint32_t patch[32][128];
  memset(patch,0x52,sizeof patch);
  _Static_assert(sizeof patch == sizeof input_buffer.bytes, "覆蓋預讀容量邊界");
  update(5,3,128,32,0);
  put(patch,sizeof patch-1);
  poll(NULL,0,30);
  check_frame();
  put((uint8_t *)patch+sizeof patch-1,1);
  take(10);
  for (unsigned y=0; y<32; ++y) memcpy(&expected[3+y][5],patch[y],sizeof patch[y]);
  check_frame();
  assert(!browser_buffers().scratch);
  /* 重疊 RRE 的最後一個位元組未收到前，不能改動畫布或配置像素暫存。 */
  const uint8_t layers[] = {0,0,0,2, 1,0,0,0,
                            2,0,0,0, 0,7,0,5,0,40,0,25,
                            3,0,0,0, 0,12,0,8,0,35,0,60};
  update(0,0,W,H,2);
  put(layers, sizeof layers - 1);
  poll(NULL,0,30);
  check_frame();
  assert(!browser_buffers().scratch);
  put(layers + sizeof layers - 1, 1);
  take(10);
  for (unsigned y=0; y<H; ++y)
    for (unsigned x=0; x<W; ++x)
      expected[y][x] = x>=12 && x<47 && y>=8 && y<68 ? 3 :
                       x>=7 && x<47 && y>=5 && y<30 ? 2 : 1;
  check_frame();
  assert(!browser_buffers().scratch);
  /* Hextile 矩形跨多次收取，混合背景及細節格，最後一格前不得改動畫布。 */
  uint8_t split[72+4+4+1+2] = {14, 0x11,0,0,0, 0x22,0,0,0, 1,0x23,0x11};
  update(0,0,W,H,5);
  put(split,3);
  poll(NULL,0,20);
  check_frame();
  put(split+3,sizeof split-4);
  poll(NULL,0,20);
  check_frame();
  put(split+sizeof split-1,1);
  take(10);
  for (unsigned y=0; y<H; ++y)
    for (unsigned x=0; x<W; ++x)
      expected[y][x] = (x==2 || x==3) && (y==3 || y==4) ? 0x22 : 0x11;
  check_frame();
  assert(!browser_buffers().scratch);
  /* 同一封包後面的原始像素可能未對齊。 */
  const uint8_t mixed[] = {0,0,0,2, 0,0,0,0,0,17,0,33,0,0,0,5,
      2,0x12,0x34,0x56,0,0,0,0,0,0,
      0,20,0,4,0,1,0,1,0,0,0,0, 0x89,0x67,0x45,0};
  put(mixed,sizeof mixed);
  take(10);
  for (unsigned y=0; y<33; ++y)
    for (unsigned x=0; x<17; ++x) expected[y][x]=0x563412;
  expected[4][20]=0x456789;
  check_frame();
  assert(!browser_buffers().scratch);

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
  int w = W*2, h = H*2;
  browser_press(20,30,w,h);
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
static void check_navigation_keys(void) {
  const unsigned keys[] = {KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7, KEY_F8,
    KEY_F9, KEY_F10, KEY_F11, KEY_F12, KEY_ESCAPE, KEY_BACKSPACE, KEY_TAB, KEY_ENTER,
    KEY_KP_ENTER, KEY_HOME, KEY_LEFT, KEY_UP, KEY_RIGHT, KEY_DOWN, KEY_PAGEUP, KEY_PAGEDOWN,
    KEY_END, KEY_INSERT, KEY_DELETE, KEY_KP_7};
  const unsigned symbols[] = {0xffbe,0xffbf,0xffc0,0xffc1,0xffc2,0xffc3,0xffc4,0xffc5,
    0xffc6,0xffc7,0xffc8,0xffc9,0xff1b,0xff08,0xff09,0xff0d,0xff0d,0xff50,0xff51,0xff52,
    0xff53,0xff54,0xff55,0xff56,0xff57,0xff63,0xffff,'7'};
  _Static_assert(sizeof keys == sizeof symbols, "按鍵數量不符");
  for (unsigned i = 0; i < sizeof keys / sizeof keys[0]; ++i) {
    assert(browser_key(keys[i],true) && browser_key(keys[i],false));
    uint8_t events[16];
    assert(recv(peer,events,sizeof events,MSG_WAITALL) == sizeof events);
    for (unsigned j = 0; j < 2; ++j) {
      const uint8_t *e = events + j*8;
      assert(e[0] == 4 && e[1] == 1-j && !be16(e+4) && be16(e+6) == symbols[i]);
    }
  }
}
static void check_modifier_releases(void) {
  assert(browser_key(KEY_RIGHT_SHIFT,true));
  assert(browser_key(30,true) && browser_key(30,false));
  browser_release_sticky_modifier(KEY_RIGHT_SHIFT);
  browser_release_sticky_modifier(KEY_RIGHT_SHIFT);
  assert(browser_key(30,true) && browser_key(30,false));
  assert(browser_key(KEY_RIGHT_ALT,true));
  browser_release_sticky_modifier(KEY_RIGHT_ALT);
  const uint8_t expected_events[] = {
    4,1,0,0,0,0,0xff,0xe2, 4,1,0,0,0,0,0,'A', 4,0,0,0,0,0,0,'A',
    4,0,0,0,0,0,0xff,0xe2, 4,1,0,0,0,0,0,'a', 4,0,0,0,0,0,0,'a',
    4,1,0,0,0,0,0xff,0xea, 4,0,0,0,0,0,0xff,0xea,
  };
  uint8_t received[sizeof expected_events];
  assert(recv(peer,received,sizeof received,MSG_WAITALL) == sizeof received);
  assert(!memcmp(received,expected_events,sizeof received));
  puts("瀏覽器修飾鍵釋放通過，延遲清除只送出一次放開事件。");
}
static void check_mouse(void) {
  int w = W*2, h = H*2;
  browser_pointer_hover(36,72,w,h);
  expect_pointer(0,18,36);
  browser_pointer_hover(37,73,w,h);
  assert(browser_pointer_context(40,80,w,h));
  expect_pointer(RFB_RIGHT_BUTTON,20,40);
  expect_pointer(0,20,40);
  assert(browser_pointer_middle(44,82,w,h));
  expect_pointer(2,22,41);
  expect_pointer(0,22,41);
  browser_pointer_scroll(80,90,w,h,2*LINUX_WHEEL_LINES);
  for (int i=0; i<2; ++i) {
    expect_pointer(RFB_WHEEL_DOWN,40,45);
    expect_pointer(0,40,45);
  }
  browser_press(80,90,w,h);
  expect_pointer(RFB_LEFT_BUTTON,40,45);
  assert(!browser_pointer_middle(44,82,w,h));
  browser_pointer_scroll(96,92,w,h,-LINUX_WHEEL_LINES);
  expect_pointer(RFB_LEFT_BUTTON|RFB_WHEEL_UP,48,46);
  expect_pointer(RFB_LEFT_BUTTON,48,46);
  browser_screen_changed(false);
  expect_pointer(0,48,46);
  assert(!browser_pointer_drag(80,90,w,h,false));
  browser_screen_changed(true);

  struct pollfd events = {peer,POLLIN,0};
  assert(!browser_pointer_context(40,h,w,h));
  assert(!browser_pointer_middle(w,40,w,h));
  browser_pointer_scroll(42,h,w,h,LINUX_WHEEL_LINES);
  browser_pointer_hover(42,h,w,h);
  assert(poll(&events,1,30) == 0);
  browser_press(w-1,h-1,w,h);
  expect_pointer(RFB_LEFT_BUTTON,W-1,H-1);
  assert(browser_pointer_drag(w-1,h-1,w,h,false));
  expect_pointer(0,W-1,H-1);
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
  puts("Chrome 滑鼠移動、右鍵、滾輪、拖曳釋放及內容底部點擊通過。");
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

  browser_action_run(BROWSER_COPY);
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
  browser_action_run(BROWSER_PASTE);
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
  assert(!browser_action_can(BROWSER_IMAGE));
  image_reply(images[1],IMAGE_READY,NULL,0);
  assert(browser_action_can(BROWSER_IMAGE));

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
    browser_action_run(BROWSER_IMAGE);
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
/* 沙箱把獨立的 browser-profile 掛到 /tmp/browser。此時從該設定目錄
 * 執行測試，Chrome 開啟的網址和測試端建立的檔案才會對應到同一份內容。 */
#ifdef AGENTICOS_TEST_BROWSER_SANDBOX
#define CHROME_FIXTURE_DIR "./"
#define CHROME_FIXTURE_URL "file:///tmp/browser/%s"
#else
#define CHROME_FIXTURE_DIR "/tmp/"
#define CHROME_FIXTURE_URL "file://%s"
#endif

static void check_real_chrome_mouse(void) {
  const char *sample = "AgenticOS-pointer-row";
  char path[] = CHROME_FIXTURE_DIR "agenticos-pointer-XXXXXX.txt", url[128];
  int fd = mkstemps(path,4);
  assert(fd >= 0);
  FILE *document = fdopen(fd,"w");
  assert(document);
  for (unsigned i=0; i<180; ++i)
    assert(fprintf(document,"%s %u %.*s\n",sample,i,(int)(i%19),"abcdefghijklmnopqrs") > 0);
  assert(!fclose(document));
  snprintf(url,sizeof url,CHROME_FIXTURE_URL,path);

  pthread_mutex_lock(&lock);
  unsigned w = width, h = height;
  pthread_mutex_unlock(&lock);
  uint32_t *snapshot = malloc((size_t)w*h*sizeof *snapshot);
  assert(snapshot);
  copy_chrome_frame(snapshot,w,h);
  chrome_address_paste(url);
  browser_enter();
  wait_chrome_change(snapshot,w,h,2000);

  int view = (int)h;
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

  browser_press(4,(int)h/3,(int)w,view);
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

static void wait_chrome_viewport(unsigned w,unsigned h,unsigned color) {
  uint64_t deadline = monotonic_ms()+9000;
  unsigned painted, actual_w, actual_h;
  bool pending;
  do {
    painted = 0;
    pthread_mutex_lock(&lock);
    actual_w = width;
    actual_h = height;
    pending = viewport.pending;
    if (first_content && width == w && height == h && !viewport.pending) {
      for (unsigned y = 0; y < h/2; ++y) {
        for (unsigned x = 0; x < 140; ++x)
          painted += (pixels[(size_t)y*w+x]&0xffffff) == color;
      }
    }
    pthread_mutex_unlock(&lock);
    if (painted == 80*50) break;
    poll(NULL,0,25);
  } while (monotonic_ms() < deadline);
  if (painted != 80*50)
    fprintf(stderr,"Chrome 尺寸：要求 %u × %u，收到 %u × %u，等候 %u，色塊 %u 像素\n",
            w,h,actual_w,actual_h,pending,painted);
  assert(painted == 80*50);
}
static void check_real_chrome_viewport(void) {
  char path[] = CHROME_FIXTURE_DIR "agenticos-viewport-XXXXXX.html", url[128];
  int fd = mkstemps(path,5);
  assert(fd >= 0);
  assert(dprintf(fd,"<!DOCTYPE html><meta charset=utf-8><title>Viewport</title>"
                    "<style>div{width:80px;height:50px;background:#19753f}"
                    "@media(min-width:1000px){div{background:#c12971}}</style><div></div>") > 0);
  assert(!close(fd));
  snprintf(url,sizeof url,CHROME_FIXTURE_URL,path);
  chrome_address_paste(url);
  browser_enter();
  const unsigned widths[] = {1188,757,1188};
  for (unsigned i = 0; i < sizeof widths/sizeof *widths; ++i) {
    unsigned w = widths[i], h = i == 1 ? 501 : 650;
    pthread_mutex_lock(&lock);
    set_viewport(w,h);
    pthread_mutex_unlock(&lock);
    wait_chrome_viewport(w,h,i == 1 ? 0x19753f : 0xc12971);
  }
  assert(!unlink(path));
  puts("Google Chrome 依視窗放大、縮小與還原時，頁面重新排版，80 × 50 CSS 像素維持原尺寸。");
}

static void check_chrome_png(int w,int h) {
  const unsigned color = 0xd91d57;
  char path[] = CHROME_FIXTURE_DIR "agenticos-chrome-image-XXXXXX.html", url[128];
  int fd = mkstemps(path,5);
  assert(fd >= 0);
  assert(dprintf(fd,"<!DOCTYPE html><title>Clipboard</title>"
                    "<img style='position:absolute;left:24px;top:24px' src='data:image/png;base64,%s'>"
                    "<div contenteditable style='position:absolute;left:216px;top:24px;width:400px;"
                    "height:210px;padding:16px;background:#e0f6ed'></div>",sample_png) > 0);
  assert(!close(fd));
  snprintf(url,sizeof url,CHROME_FIXTURE_URL,path);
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
  int view = h;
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
  browser_action_run(BROWSER_IMAGE);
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

/* 不依賴外部網站或檔案掛載。只驗證接收端已通知的畫面。 */
static void check_real_chrome_motion(void) {
  chrome_address_paste("data:text/html,%3Cstyle%3E"
      "div{width:80px;height:50px;background:%23c12971}"
      "i{display:block;width:64px;height:48px;background:%2319753f;"
      "animation:move%201s%20steps(64)%20infinite%20alternate}"
      "@keyframes%20move{to{transform:translate(512px,128px)}}"
      "%3C/style%3E%3Cdiv%3E%3C/div%3E%3Ci%3E%3C/i%3E");
  browser_enter();
  wait_chrome_viewport(1188,650,0xc12971);
  /* 動畫仍在執行，隱藏後先等最後一批矩形到齊，再以實際畫面測試喚醒。 */
  visible=false;
  browser_poll();
  uint64_t limit=monotonic_ms()+3000;
  for (;;) {
    pthread_mutex_lock(&lock);
    if (!refresh_inflight && !receiving_frame) break;
    pthread_mutex_unlock(&lock);
    assert(monotonic_ms()<limit);
    poll(NULL,0,5);
  }
  size_t bytes = (size_t)width*height*sizeof *pixels;
  motion_frame = malloc(bytes);
  assert(motion_frame);
  memcpy(motion_frame,pixels,bytes);
  pthread_mutex_unlock(&lock);
  uint64_t now=monotonic_ms();
  for (unsigned i=0;i<IDLE_SLICE_COUNT+3;++i) {
    unsigned delay=browser_idle_wait(now,30000);
    if (delay==30000) break;
    now+=delay;
  }
  pthread_mutex_lock(&lock);
  assert(idle_frame.released && idle_frame.next==idle_frame.count);
  fprintf(stderr,"Chrome 隱藏後歸還 %u / %zu 位元組。\n",idle_frame.released,bytes);
  assert(!memcmp(visible_frame().data,motion_frame,bytes));
  struct BrowserCounters start = counters;
  pthread_mutex_unlock(&lock);
  visible=true;
  browser_poll();
  uint64_t begin = monotonic_ms(), last = begin, gap = 0;
  unsigned moves = 0, incomplete = 0, previous = 1188, low = 1188, high = 0;
  struct pollfd event = {.fd=update_fd,.events=POLLIN};
  while (monotonic_ms()-begin < 3000) {
    if (poll(&event,1,50) <= 0) continue;
    unsigned before=motion_frames;
    browser_poll();
    if (motion_frames == before) continue;
    unsigned left=1188, right=0, top=650, bottom=0, count=0;
    for (unsigned y=0; y<650; ++y)
      for (unsigned x=0; x<1188; ++x)
        if ((motion_frame[(size_t)y*1188+x]&0xffffff) == 0x19753f) {
          if (x < left) left = x;
          if (x > right) right = x;
          if (y < top) top = y;
          bottom = y;
          ++count;
        }
    if (count != 64*48 || right-left != 63 || bottom-top != 47) {
      if (incomplete < 6) fprintf(stderr,"Chrome 破格 %u x=%u..%u y=%u..%u 前=%u\n",count,left,right,top,bottom,previous);
      ++incomplete;
      continue;
    }
    if (previous == left) continue;
    previous = left;
    if (left < low) low = left;
    if (left > high) high = left;
    uint64_t now=monotonic_ms();
    if (now-last > gap) gap=now-last;
    last=now;
    ++moves;
  }
  pthread_mutex_lock(&lock);
  assert(!failed);
  struct BrowserCounters end = counters;
  pthread_mutex_unlock(&lock);
  free(motion_frame);
  motion_frame = NULL;
  fprintf(stderr,"Chrome 局部重繪 %u 次，複製 %llu 像素，逐像素比對通過。\n",
          motion_frames,(unsigned long long)motion_pixels);
  fprintf(stderr,"Chrome 動畫 %llu ms，位移 %u 次，跨距 %u，最長間隔 %llu ms，"
          "不完整 %u，更新 %llu 批，像素 %llu，重繪 %llu\n",
          (unsigned long long)(monotonic_ms()-begin),moves,high>low?high-low:0,
          (unsigned long long)gap,incomplete,(unsigned long long)(end.batches-start.batches),
          (unsigned long long)(end.pixels-start.pixels),(unsigned long long)(end.redraws-start.redraws));
  assert(moves >= 12 && high > low+384 && !incomplete && end.redraws > start.redraws);
}

static void check_real_chrome(const char *session_path,bool images_enabled,bool viewport_only,bool motion) {
  viewport_only |= motion;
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
    if (access(session_path,X_OK) == 0) execl(session_path,session_path,(char *)NULL);
    else execl("/bin/bash","bash",session_path,(char *)NULL);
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
  if (viewport_only) set_viewport(1188,650);
  assert(update_fd >= 0 && start_transport());
  uint64_t deadline = monotonic_ms()+45000;
  bool ready = false;
  do {
    pthread_mutex_lock(&lock);
    ready = first_content && shared_clipboard.enabled &&
            (!viewport_only || (width == 1188 && height == 650));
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
  if (motion) check_real_chrome_motion();
  else if (viewport_only) check_real_chrome_viewport();
  else check_real_chrome_mouse();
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

static void send_layout(unsigned reason,unsigned status,unsigned w,unsigned h) {
  const uint8_t packet[] = {0,0,0,1, 0,reason,0,status,w>>8,w,h>>8,h,0xff,0xff,0xfe,0xcc,
                            1,0,0,0, 0x12,0x34,0x56,0x78,0,0,0,0,w>>8,w,h>>8,h,0,0,0,1};
  put(packet,sizeof packet);
}
static void expect_viewport(unsigned w,unsigned h) {
  const uint8_t expected[] = {251,0,w>>8,w,h>>8,h,1,0,0x12,0x34,0x56,0x78,
                              0,0,0,0,w>>8,w,h>>8,h,0,0,0,1};
  uint8_t request[sizeof expected];
  assert(recv(peer,request,sizeof request,MSG_WAITALL) == sizeof request);
  assert(!memcmp(request,expected,sizeof request));
}
static void check_viewport(void) {
  pthread_mutex_lock(&lock);
  set_viewport(1188,650);
  pthread_mutex_unlock(&lock);
  struct pollfd requests = {.fd=peer,.events=POLLIN};
  assert(poll(&requests,1,30) == 0);
  send_layout(0,0,W,H);
  expect_viewport(1188,650);
  take(10);

  send_layout(1,1,0,0);
  take(10);
  assert(poll(&requests,1,30) == 0);
  pthread_mutex_lock(&lock);
  assert(width == W && height == H && first_content);
  struct BrowserFrame original = visible_frame();
  for (int i=0;i<160;++i) {
    resizing = i<80;
    splitting = !resizing;
    set_viewport(500+i,350+i);
    assert(!viewport.pending && visible_frame().data == original.data);
  }
  resizing = splitting = false;
  set_viewport(756,500);
  set_viewport(1188,650); /* 調整期間只保留最後一個尺寸。 */
  pthread_mutex_unlock(&lock);
  expect_viewport(756,500);
  send_layout(1,0,756,500);
  expect_viewport(1188,650);
  const uint8_t full[] = {3,0,0,0,0,0,2,244,1,244};
  uint8_t request[sizeof full];
  assert(recv(peer,request,sizeof request,MSG_WAITALL) == sizeof request);
  assert(!memcmp(request,full,sizeof full));
  send_layout(1,0,1188,650);
  take(10);
  send_layout(0,0,1188,650);
  const uint8_t incremental[] = {3,1,0,0,0,0,4,164,2,138};
  assert(recv(peer,request,sizeof request,MSG_WAITALL) == sizeof request);
  assert(!memcmp(request,incremental,sizeof incremental));
  pthread_mutex_lock(&lock);
  assert(width == 1188 && height == 650 && !viewport.pending);
  struct BrowserFrame retained = visible_frame();
  assert(!first_content && retained.data == original.data && retained.w==W && retained.h==H);
  assert(retained.data != pixels && !memcmp(retained.data,expected,sizeof expected));
  struct BrowserPoint point;
  assert(pointer_position(800,330,1188,650,false,&point) && point.x == 800 && point.y == 330);
  set_viewport(2560,1440);
  pthread_mutex_unlock(&lock);
  expect_viewport(1920,1080);
  send_layout(1,1,0,0);
  take(10);
  pthread_mutex_lock(&lock);
  set_viewport(W,H);
  pthread_mutex_unlock(&lock);
  expect_viewport(W,H);
  send_layout(1,0,W,H);
  take(10);
  for (unsigned y = 0; y < H/2; ++y)
    for (unsigned x = W/2; x < W; ++x)
      expected[y][x] = 0x2683a9;
  update(0,0,W,H,0);
  put(expected,sizeof expected);
  take(10);
  check_frame();
  acknowledge();
  pthread_mutex_lock(&lock);
  assert(!previous_frame.data && visible_frame().data==pixels);
  pthread_mutex_unlock(&lock);
  puts("瀏覽器拖曳與分割調整、跨尺寸保留上一幀、畫面交接通過。");
  puts("Chrome 視窗尺寸協商、拒絕回退、連續調整和指標座標通過。");
}

/* 每次換尺寸後先解碼首幀，再觸發完整畫布與暫存區交換。 */
static void check_resize_swap(void) {
  const unsigned widths[] = {W,W/2,W};
  for (unsigned i=0; i<3; ++i) {
    unsigned w=widths[i];
    if (i) {
      pthread_mutex_lock(&lock);
      set_viewport(w,H);
      pthread_mutex_unlock(&lock);
      expect_viewport(w,H);
      unsigned before=atomic_load(&released);
      send_layout(1,0,w,H);
      take(10);
      if (w<W) assert(atomic_load(&released)>before);
    }
    for (unsigned phase=0; phase<2; ++phase) {
      for (unsigned y=0; y<H; ++y)
        for (unsigned x=0; x<w; ++x) expected[y][x]=(i<<20)|(phase<<16)|(y<<8)|x;
      update(0,0,w,H,0);
      for (unsigned y=0; y<H; ++y) put(expected[y],w*sizeof(uint32_t));
      take(10);
      pthread_mutex_lock(&lock);
      assert(first_content && width==w && height==H);
      for (unsigned y=0; y<H; ++y) assert(!memcmp(pixels+y*w,expected[y],w*sizeof(uint32_t)));
      pthread_mutex_unlock(&lock);
      acknowledge();
    }
  }
  puts("Chrome 縮小、整幀交換及重新放大逐列核對通過。");
}

int main(int argc,char **argv) {
  check_contiguous_margins();
  check_buffered_tiles();
  check_mixed_tiles();
  check_stripe_tiles();
  check_strip_damage();
  signal(SIGALRM, timed_out);
  if (argc == 3 && (!strcmp(argv[1],"--chrome") || !strcmp(argv[1],"--chrome-image") ||
                    !strcmp(argv[1],"--chrome-motion") || !strcmp(argv[1],"--chrome-viewport"))) {
    alarm(60);
    check_real_chrome(argv[2],!strcmp(argv[1],"--chrome-image"),!strcmp(argv[1],"--chrome-viewport"),
                      !strcmp(argv[1],"--chrome-motion"));
    return 0;
  }
  assert(argc == 1);
  alarm(15);
  check_mail_link_stream();
  int pair[2];
  assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
  linkfd = pair[0];
  peer = pair[1];
  check_plan_refill();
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
  const uint8_t expected_enc[] = {2, 0, 0, 7, 0, 0, 0, 1, 0, 0, 0, 5, 0, 0, 0, 2, 0, 0, 0, 0,
                                  0xc0, 0xa1, 0xe5, 0xce, 0xff, 0xff, 0xff, 0x11, 0xff, 0xff, 0xfe, 0xcc};
  uint8_t enc[sizeof expected_enc];
  assert(recv(peer, enc, sizeof enc, MSG_WAITALL) == sizeof enc);
  assert(memcmp(enc, expected_enc, sizeof enc) == 0);
  struct pollfd requests = {.fd = peer, .events = POLLIN};
  assert(poll(&requests, 1, 50) == 0);
  browser_screen_changed(true);
  expect_pointer(0,0,0);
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
  check_hidden_updates(false);
  check_hidden_updates(true);
  check_damage_updates();
  check_copy_widths();
  check_sparse_bands();
  check_span_widths();
  check_medium_rectangle_damage();
  check_scroll_bounds();
  check_damage_bands();
  check_merged_damage();
  check_dense_margins();
  check_large_rectangle_damage();
  check_clipboard();
  check_image_clipboard();
  check_file_actions();
  assert(browser_action_caption(BROWSER_DOWNLOADS) == T_browser_downloads);
  browser_action_run(BROWSER_DOWNLOADS);
  const uint8_t download_keys[] = {4,1,0,0,0,0,0xff,0xe3, 4,1,0,0,0,0,0,'j',
                                   4,0,0,0,0,0,0,'j', 4,0,0,0,0,0,0xff,0xe3};
  uint8_t key_events[sizeof download_keys];
  assert(recv(peer,key_events,sizeof key_events,MSG_WAITALL) == sizeof key_events);
  assert(!memcmp(key_events,download_keys,sizeof download_keys));
  check_mouse();
  check_navigation_keys();
  check_modifier_releases();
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

  check_sparse_scroll();
  check_center_scroll();
  check_raw_tiles();
  check_fragmented_hextile();
  check_idle_scratch();
  check_viewport();
  check_resize_swap();

  /* 超過預讀緩衝區後中斷，已直接收進暫存區的半張新畫面也不能提前公布。 */
  update(0, 0, W, H, 0);
  _Static_assert(sizeof source_pixels / 2 > sizeof input_buffer.bytes, "測試必須跨越預讀邊界");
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
  check_close_under_backpressure();
  puts("Chrome 輸入回壓、空批次、首幀、重複畫面、隱藏與熄屏暫停、子程序收尾及像素回歸通過。");
  return 0;
}
