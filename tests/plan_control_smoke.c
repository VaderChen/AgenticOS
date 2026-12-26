/* 以正式桌面 socket 和訊框驗證命令列控制，不要求 framebuffer。 */
#undef NDEBUG
#define main agenticos_desktop_main
#include "../linux/shell/platform.c"
#undef main
#include <assert.h>

int main(int argc,char **argv) {
  assert(argc == 5);
  assert(!fcntl(STDIN_FILENO,F_SETFL,O_NONBLOCK));
  windows_size(960,572);
  desktop_open_start();
  send_frame('M',"{\"arch\":\"smoke\"}");
  sync_wire();
  FILE *ready = fopen(argv[1],"w");
  assert(ready && !fclose(ready));
  bool reported = false;
  while (true) {
    struct pollfd waiters[1+DESKTOP_OPEN_FDS] = {{STDIN_FILENO,POLLIN,0}};
    desktop_open_waiters(waiters+1);
    int count = poll(waiters,1+DESKTOP_OPEN_FDS,20);
    assert(count >= 0 || errno == EINTR);
    if (count < 0) continue;
    desktop_open_poll(waiters+1,now(),access(argv[2],F_OK) != 0);
    wire_readable = waiters[0].revents != 0;
    if (wire_readable || pos < available) serial_poll();
    if (access(argv[3],F_OK) != 0) sync_wire();
    if (!reported && window_get(WIN_PLANS)->open) {
      FILE *shown = fopen(argv[4],"w");
      assert(shown && !fclose(shown));
      reported = true;
    }
  }
}
