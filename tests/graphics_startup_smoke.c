/* 將本測試掛到三個 Vulkan 工作者路徑，讓實際程序、socket 和等待迴圈交握。 */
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

static int worker(const char *path, int sock) {
  int fd = open(mode_path, O_RDONLY);
  char scenario;
  assert(fd >= 0 && read(fd, &scenario, 1) == 1 && !close(fd));
  bool board = !strcmp(path, workers[0]), gnu = !strcmp(path, workers[1]);
  struct GraphicsReply reply = {.abi = GRAPHICS_ABI, .device = "Vulkan startup fixture"};
  reply.device[GFX_CAPABILITIES_BYTE] = GFX_CAP_UI_BATCH;
  if (scenario == 'R') {
    assert(board);
    fd = open(gate_path, O_RDONLY);
    char signal;
    assert(fd >= 0 && read(fd, &signal, 1) == 1 && !close(fd));
  } else if (scenario == 'F' && gnu) {
    /* 此程序永不回應，讓桌面使用自己的期限切換下一個候選。 */
    for (;;) pause();
  } else if (scenario == 'E' || board) {
    reply.status = GFX_ERROR;
  } else {
    reply.abi = 6;
  }
  assert(send(sock, &reply, sizeof reply, MSG_NOSIGNAL) == sizeof reply);
  struct GraphicsRequest request;
  return recv(sock, &request, sizeof request, 0) == 0 ? 0 : 2;
}

static short wait_reply(void) {
  struct pollfd poller = {graphics_start_fd(), POLLIN, 0};
  assert(poller.fd >= 0 && poll(&poller, 1, 3000) == 1);
  assert(poller.revents & POLLIN);
  return poller.revents;
}

static void reap_all(void) {
  for (unsigned step = 0; step < 200; ++step) {
    reap_retired();
    if (!retired[0] && !retired[1] && !retired[2]) return;
    usleep(1000);
  }
  assert(!"仍有未回收的啟動程序");
}

int main(int argc, char **argv) {
  if (argc == 4 && !strcmp(argv[1], "--serve")) return worker(argv[0], atoi(argv[2]));
  assert(!mkfifo(gate_path, 0600));
  mode('R');
  uint64_t started = graphics_test_now();
  assert(graphics_start(32, 32, 64, 64, started));
  assert(!graphics_device() && graphics_start_fd() >= 0);
  assert(graphics_start_wait(started, 9000) == STARTUP_TIMEOUT_MS);
  struct pollfd event = {graphics_start_fd(), POLLIN, 0};
  assert(poll(&event, 1, 40) == 0);
  assert(!graphics_start_poll(graphics_test_now(), event.revents));
  const struct Vertex vertices[3] = {0};
  assert(!graphics_scene(16, 16, vertices, 3));
  /* 模擬桌面已完成一張畫面後，才讓 GPU 工作者回應。 */
  int gate = open(gate_path, O_WRONLY);
  assert(gate >= 0 && write(gate, "r", 1) == 1 && !close(gate));
  short events = wait_reply();
  assert(graphics_start_poll(graphics_test_now(), events));
  assert(graphics_start_fd() < 0 && graphics_device() && supports_tiles && supports_batch);
  graphics_stop();

  mode('F');
  assert(graphics_start(32, 32, 64, 64, 1000));
  events = wait_reply();
  assert(!graphics_start_poll(1010, events) && !graphics_device() && next_worker == 2);
  assert(!graphics_start_poll(6009, 0) && graphics_start_wait(6009, 80) == 1);
  assert(!graphics_start_poll(6010, 0) && next_worker == 3);
  events = wait_reply();
  assert(graphics_start_poll(6020, events) && graphics_device() && !supports_tiles && !supports_batch);
  graphics_stop();
  reap_all();

  mode('E');
  assert(graphics_start(32, 32, 64, 64, 1000));
  for (unsigned candidate = 0; candidate < 3; ++candidate) {
    events = wait_reply();
    assert(graphics_start_poll(1000 + candidate, events) == (candidate == 2));
  }
  assert(!graphics_device() && graphics_start_fd() < 0 && !shared && child < 0);
  reap_all();
  assert(!unlink(mode_path) && !unlink(gate_path));
  puts("Vulkan 非同步啟動、逾時、舊協定回退與程序清理通過。");
  return 0;
}
