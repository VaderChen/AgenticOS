#include "../linux/connectivity/wifi-query.c"
#undef NDEBUG
#include <assert.h>
static unsigned found, completed, canceled, errors;
static void event(enum WifiQueryEvent type, const char *name) {
  if (type == WIFI_NETWORK) {
    assert(!strcmp(name, found ? "第二台" : "第一台"));
    ++found;
  }
  if (type == WIFI_SCAN_DONE)
    ++completed;
  if (type == WIFI_QUERY_CANCELED)
    ++canceled;
  if (type == WIFI_QUERY_ERROR)
    ++errors;
}
static void post(int peer, const char *data) {
  assert(send(peer, data, strlen(data), 0) == (ssize_t)strlen(data));
  wifi_query_poll(true, 25, event);
}
static void command(int peer, const char *expected) {
  char line[80];
  ssize_t n = recv(peer, line, sizeof line - 1, MSG_DONTWAIT);
  assert(n > 0);
  line[n] = 0;
  assert(!strcmp(line, expected));
}
int main(void) {
  int pair[2];
  assert(!socketpair(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK, 0, pair));
  fd = pair[0];
  pending = ATTACH;
  deadline = 1025;
  post(pair[1], "OK\n");
  command(pair[1], "SCAN_RESULTS");
  post(pair[1], "bssid / frequency / signal level / flags / ssid\n");
  command(pair[1], "SCAN");
  post(pair[1], "OK\n");
  post(pair[1], "<3>CTRL-EVENT-BSS-ADDED 7 02:00:00:00:00:01");
  command(pair[1], "BSS ID-7");
  post(pair[1], "id=7\nssid=第一台\n");
  assert(found == 1 && !completed);
  post(pair[1], "<3>CTRL-EVENT-BSS-ADDED 8 02:00:00:00:00:02");
  command(pair[1], "BSS ID-8");
  post(pair[1], "id=8\nssid=第二台\n");
  assert(found == 2 && !completed);
  post(pair[1], "<3>CTRL-EVENT-SCAN-RESULTS");
  command(pair[1], "SCAN_RESULTS");
  post(pair[1], "bssid / frequency / signal level / flags / ssid\n");
  assert(completed == 1);
  post(pair[1], "<3>CTRL-EVENT-SCAN-STARTED");
  post(pair[1], "<3>CTRL-EVENT-SCAN-FAILED ret=-1");
  assert(errors == 1 && !scan_deadline);
  post(pair[1], "<3>CTRL-EVENT-SCAN-STARTED");
  wifi_query_poll(true, 30026, event);
  assert(errors == 2 && !scan_deadline);
  wifi_query_poll(false, 100, event);
  assert(canceled == 1 && fd < 0);
  close(pair[1]);
  puts("Wi-Fi 逐台通知、完成與取消通過。");
}
