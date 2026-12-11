/* 將本測試掛到 Vulkan 工作者路徑，驗證程序、socket 和等待迴圈。 */
#define _GNU_SOURCE
#undef NDEBUG
#include "../linux/graphics/client.c"
#include "graphics_start_fixture.h"

static const char mode_path[] = "/tmp/aos-graphics-start-mode";
static const char gate_path[] = "/tmp/aos-graphics-start-gate";

static void mode(char value) {
  int fd = open(mode_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  assert(fd >= 0 && write(fd, &value, 1) == 1 && !close(fd));
}

static int worker(const char *path, int sock,const char *pci) {
  int fd = open(mode_path, O_RDONLY);
  char scenario;
  assert(fd >= 0 && read(fd, &scenario, 1) == 1 && !close(fd));
  bool board = !strcmp(path, workers[BOARD_WORKER].path), gnu = !strcmp(path, workers[GNU_WORKER].path);
  struct GraphicsReply reply = {.abi = GRAPHICS_ABI, .device = "Vulkan startup fixture"};
  reply.device[GFX_CAPABILITIES_BYTE] = GFX_CAP_UI_BATCH | GFX_CAP_DEVICE_KIND |
    (GFX_DEVICE_VIRTUAL << GFX_DEVICE_KIND_SHIFT);
  if (scenario == 'R') {
    assert(board);
    fd = open(gate_path, O_RDONLY);
    char signal;
    assert(fd >= 0 && read(fd, &signal, 1) == 1 && !close(fd));
  } else if (scenario == 'F' && gnu) {
    /* 此程序永不回應，讓桌面使用自己的期限切換下一個候選。 */
    for (;;) pause();
  } else if (scenario == 'E' || (scenario == 'F' && board) ||
             (scenario == 'P' && (!pci || strcmp(pci,"0000:01:00.0")))) {
    reply.status = GFX_ERROR;
  } else if (scenario == 'F') {
    reply.abi = 6;
  }
  assert(send(sock, &reply, sizeof reply, MSG_NOSIGNAL) == sizeof reply);
  struct GraphicsRequest request;
  ssize_t bytes = recv(sock, &request, sizeof request, 0);
  return bytes == 0 || (scenario == 'C' && bytes == sizeof request && request.op == GFX_COMPOSE) ? 0 : 2;
}

static short wait_reply(void) {
  struct pollfd poller = {graphics_event_fd(), POLLIN, 0};
  assert(poller.fd >= 0 && poll(&poller, 1, 3000) == 1);
  assert(poller.revents & POLLIN);
  return poller.revents;
}

static void reap_all(void) {
  for (unsigned step = 0; step < 200; ++step) {
    reap_retired();
    unsigned i = 0;
    while (i < sizeof retired/sizeof *retired && !retired[i]) ++i;
    if (i == sizeof retired/sizeof *retired) return;
    usleep(1000);
  }
  assert(!"仍有未回收的啟動程序");
}

static short disconnect(void) {
  assert(graphics_device() && !graphics_starting() && !kill(child, SIGKILL));
  struct pollfd event = {graphics_event_fd(), POLLIN, 0};
  assert(poll(&event, 1, 3000) == 1 && (event.revents & POLLHUP));
  return event.revents;
}

static void check_recovery(void) {
  mode('O');
  assert(graphics_start(32, 32, 64, 64, 10000));
  assert(graphics_event_poll(10001, wait_reply(), true) && graphics_device());
  assert(graphics_event_poll(10002, disconnect(), true));
  assert(!graphics_device() && !shared && graphics_event_fd() < 0);
  assert(graphics_state() == GFX_STATE_RETRY && graphics_device_kind() == GFX_DEVICE_UNKNOWN);
  assert(graphics_event_wait(11001, 80, true) == 1);
  assert(graphics_event_wait(11002, 80, false) == 80);
  assert(!graphics_event_poll(11002, 0, false) && !graphics_starting());
  assert(!graphics_event_poll(11001, 0, true));
  reap_all();

  mode('C');
  assert(graphics_event_poll(11002, 0, true) && graphics_starting());
  assert(graphics_event_poll(11003, wait_reply(), true) && graphics_device());
  /* 已就緒的程序讀取第一張畫面後關閉連線。 */
  const struct FrameSpec frame = {.sw=32, .sh=32, .dw=64, .dh=64, .w=64, .h=64};
  const uint32_t source[32 * 32] = {0};
  assert(!graphics_frame(&frame, source, NULL, NULL, false) && !graphics_device());
  assert(graphics_event_wait(11004, 80, true) == 0);
  assert(graphics_event_poll(11004, 0, true) && !shared);
  assert(graphics_event_wait(16003, 80, true) == 1);
  reap_all();

  mode('E');
  assert(graphics_event_poll(16004, 0, true) && graphics_starting());
  for (unsigned i = 0; i < 3; ++i)
    assert(graphics_event_poll(16005 + i, wait_reply(), true) == (i == 2));
  assert(!graphics_starting() && !graphics_device());
  assert(graphics_event_wait(46006, 80, true) == 1);
  reap_all();

  mode('O');
  assert(graphics_event_poll(46007, 0, true) && graphics_starting());
  assert(graphics_event_poll(46008, wait_reply(), true) && graphics_device());
  assert(graphics_event_poll(46009, disconnect(), true));
  assert(graphics_event_wait(100000, 80, true) == 80);
  assert(!graphics_event_poll(100000, 0, true) && !graphics_starting());
  assert(graphics_can_retry() && graphics_retry(100001) == GFX_RETRY_STARTED);
  pid_t retry_worker = child;
  assert(graphics_retry(100002) == GFX_RETRY_STARTING && child == retry_worker);
  assert(graphics_state() == GFX_STATE_STARTING && !graphics_retry_failed());
  assert(graphics_event_poll(100003, wait_reply(), true));
  assert(graphics_retry(100004) == GFX_RETRY_ACTIVE && child == retry_worker && !graphics_can_retry());
  assert(graphics_event_poll(100005, disconnect(), true));
  assert(graphics_event_wait(101004, 80, true) == 1);
  reap_all();
  mode('E');
  assert(graphics_retry(100006) == GFX_RETRY_STARTED && !recovery_at && !recovery_attempts);
  for (unsigned i = 0; i < 3; ++i)
    assert(graphics_event_poll(100007 + i, wait_reply(), true) == (i == 2));
  assert(graphics_can_retry() && graphics_retry_failed());
  graphics_stop();
  reap_all();

  mode('O');
  assert(graphics_start(32, 32, 64, 64, 110000));
  assert(graphics_event_poll(110001, wait_reply(), true));
  assert(graphics_event_poll(110002, disconnect(), true));
  reap_all();
  assert(graphics_event_poll(111002, 0, true) && graphics_starting());
  assert(graphics_event_poll(111003, wait_reply(), true));
  assert(graphics_event_poll(111003 + RECOVERY_STABLE_MS, disconnect(), true));
  assert(graphics_event_wait(112002 + RECOVERY_STABLE_MS, 80, true) == 1);
  graphics_stop();
  assert(!graphics_event_poll(200000, 0, true));
  reap_all();
}

static void check_preference(void) {
  mode('P');
  graphics_gpu_preference("0000:02:00.0","0000:01:00.0");
  graphics_test_start(32,32,64,64);
  assert(graphics_gpu_fallback() && (next_worker-1)/WORKERS == 1);
  graphics_stop();
  reap_all();

  graphics_gpu_preference("0000:01:00.0","0000:02:00.0");
  graphics_test_start(32,32,64,64);
  assert(!graphics_gpu_fallback() && (next_worker-1)/WORKERS == 0);
  graphics_gpu_preference(NULL,"0000:01:00.0");
  graphics_restart(graphics_test_now());
  assert(graphics_event_poll(graphics_test_now(),wait_reply(),true) && !graphics_gpu_fallback());
  graphics_stop();
  reap_all();
}

int main(int argc, char **argv) {
  if ((argc == 4 || argc == 5) && !strcmp(argv[1], "--serve"))
    return worker(argv[0], atoi(argv[2]), argc == 5 ? argv[4] : NULL);
  assert(!graphics_can_retry() && graphics_retry(0) == GFX_RETRY_UNAVAILABLE);
  assert(!mkfifo(gate_path, 0600));
  mode('R');
  uint64_t started = graphics_test_now();
  assert(graphics_start(32, 32, 64, 64, started));
  assert(!graphics_device() && graphics_starting());
  assert(graphics_state() == GFX_STATE_STARTING);
  assert(graphics_event_wait(started, 30000, true) == BOARD_STARTUP_TIMEOUT_MS);
  struct pollfd event = {graphics_event_fd(), POLLIN, 0};
  assert(poll(&event, 1, 40) == 0);
  uint64_t slow_board = started + 9000;
  assert(!graphics_event_poll(slow_board, event.revents, true));
  assert(graphics_starting() && !graphics_device());
  const struct Vertex vertices[3] = {0};
  assert(!graphics_scene(16, 16, vertices, 3));
  /* 模擬桌面已完成一張畫面後，才讓 GPU 工作者回應。 */
  int gate = open(gate_path, O_WRONLY);
  assert(gate >= 0 && write(gate, "r", 1) == 1 && !close(gate));
  short events = wait_reply();
  assert(graphics_event_poll(slow_board + 1, events, true));
  assert(!graphics_starting() && graphics_device() && supports_tiles && supports_batch);
  assert(graphics_state() == GFX_STATE_VULKAN && graphics_device_kind() == GFX_DEVICE_VIRTUAL);
  graphics_stop();
  assert(graphics_state() == GFX_STATE_SOFTWARE && graphics_device_kind() == GFX_DEVICE_UNKNOWN);
  reap_all();

  mode('F');
  assert(graphics_start(32, 32, 64, 64, 1000));
  events = wait_reply();
  assert(!graphics_event_poll(1010, events, true) && !graphics_device() &&
         next_worker == 2*WORKERS+GNU_WORKER+1);
  assert(!graphics_event_poll(6009, 0, true) && graphics_event_wait(6009, 80, true) == 1);
  assert(!graphics_event_poll(6010, 0, true) && next_worker == 2*WORKERS+MUSL_WORKER+1);
  events = wait_reply();
  assert(graphics_event_poll(6020, events, true) && graphics_device() && !supports_tiles && !supports_batch);
  assert(graphics_state() == GFX_STATE_VULKAN && graphics_device_kind() == GFX_DEVICE_UNKNOWN);
  graphics_stop();
  reap_all();

  mode('E');
  assert(graphics_start(32, 32, 64, 64, 1000));
  for (unsigned candidate = 0; candidate < 3; ++candidate) {
    events = wait_reply();
    assert(graphics_event_poll(1000 + candidate, events, true) == (candidate == 2));
  }
  assert(!graphics_device() && graphics_event_fd() < 0 && !shared && child < 0);
  assert(!graphics_event_poll(100000, 0, true));
  reap_all();
  check_recovery();
  check_preference();
  assert(!unlink(mode_path) && !unlink(gate_path));
  puts("Vulkan 非同步啟動、自動與手動復原、熄屏延後、舊協定與程序回收通過。");
  return 0;
}
