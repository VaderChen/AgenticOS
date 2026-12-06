/* 經原生桌面及系統指令驗證 DNS、連通測試與取消。 */
#undef NDEBUG
#include "../linux/network-lookup.c"
#include "../linux/font.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

enum { WIDTH = 960, HEIGHT = 600, DESKTOP_HEIGHT = HEIGHT-LINUX_STATUS_HEIGHT };
static uint32_t frame[WIDTH*HEIGHT], pixels[WIDTH*HEIGHT];
void occlusion_begin(uint32_t *,int,int);
void occlusion_draw_scene(void);
void occlusion_finish(uint32_t *);
struct ControlRect occlusion_hint_box(enum WinId,unsigned);

static void draw(const char *path) {
  occlusion_begin(frame,WIDTH,HEIGHT);
  occlusion_draw_scene();
  occlusion_finish(pixels);
  if (!path) return;
  FILE *file = fopen(path,"wb");
  assert(file);
  fprintf(file,"P6\n%d %d\n255\n",WIDTH,HEIGHT);
  for (size_t i = 0; i < WIDTH*HEIGHT; ++i) {
    fputc(pixels[i]>>16&255,file);
    fputc(pixels[i]>>8&255,file);
    fputc(pixels[i]&255,file);
  }
  assert(!fclose(file));
}
static void tap(int x,int y) {
  const struct Window *w = window_get(WIN_WIFI);
  assert(linux_surface_tap(w->x+2+x,w->y+36+y,WIDTH,DESKTOP_HEIGHT));
}
static void press(unsigned key) { on_key(key,true); on_key(key,false); }
static void shortcut(unsigned key) {
  on_key(KEY_LEFT_CTRL,true);
  press(key);
  on_key(KEY_LEFT_CTRL,false);
}
static void settle(void) {
  uint64_t deadline = hal.millis()+5000;
  while ((lookup.pending || lookup.child > 0) && hal.millis() < deadline) {
    linux_status_poll();
    nanosleep(&(struct timespec){.tv_nsec=5000000},NULL);
  }
  assert(!lookup.pending && lookup.child == 0);
}
static void paste_and_resolve(const char *host) {
  assert(network_lookup_editor());
  lookup.host[0] = 0;
  clipboard_copy(host);
  shortcut(KEY_PASTE);
  press(KEY_ENTER);
  assert(lookup.pending);
}

static void wait_for_reply(void) {
  uint64_t deadline = hal.millis()+3000;
  while (!lookup.count && lookup.pending && hal.millis() < deadline) {
    linux_status_poll();
    nanosleep(&(struct timespec){.tv_nsec=5000000},NULL);
  }
  assert(lookup.pending && lookup.count && lookup.count < PING_PROBES && lookup.replies == lookup.count);
}

static void test_ping(int w) {
  struct ControlRect ping = mode_button(w,PING_MODE);
  tap(ping.x+12,ping.y+13);
  assert(lookup.mode == PING_MODE && network_lookup_editor());
  paste_and_resolve("-c100");
  settle();
  assert(lookup.error == T_net_lookup_invalid && !lookup.count && !*lookup.target);
  paste_and_resolve("127.0.0.1");
  wait_for_reply();
  assert(!strcmp(lookup.target,"127.0.0.1"));
  draw(getenv("AOS_PING_PENDING_SCREENSHOT"));
  settle();
  assert(!lookup.error && lookup.count == PING_PROBES && lookup.replies == PING_PROBES);
  draw(getenv("AOS_PING_SCREENSHOT"));
  struct ControlRect copy = copy_button(w);
  tap(copy.x+8,copy.y+8);
  char paste[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(paste) && strstr(paste,"127.0.0.1\n1\t") && strstr(paste,"\n4\t"));

  struct ControlRect field = host_field(w);
  tap(field.x+10,field.y+10);
  paste_and_resolve("::1");
  wait_for_reply();
  size_t partial = lookup.count;
  press(KEY_ESCAPE);
  settle();
  assert(lookup.error == T_net_lookup_cancelled && lookup.count == partial && !strcmp(lookup.target,"::1"));

  paste_and_resolve("192.0.2.99");
  settle();
  assert(!lookup.error && lookup.count == PING_PROBES && !lookup.replies && !lookup.rows[0][0]);
  press(KEY_ESCAPE);
  assert(!linux_network_name_editor());
  puts("Ping 的 IPv4、IPv6、逐筆回覆、無回覆、部分結果保留與剪貼簿通過。");
}

static void test_trace(int w) {
  struct ControlRect trace = mode_button(w,TRACE_MODE);
  tap(trace.x+12,trace.y+13);
  assert(lookup.mode == TRACE_MODE && network_lookup_editor());
  paste_and_resolve("https://invalid.test");
  settle();
  assert(lookup.error == T_net_lookup_invalid && !lookup.count);
  const char *hosts[] = {"127.0.0.1","::1"};
  for (unsigned i = 0; i < sizeof hosts/sizeof *hosts; ++i) {
    paste_and_resolve(hosts[i]);
    settle();
    assert(!lookup.error && lookup.reached && lookup.count == 1 &&
           !strcmp(lookup.rows[0],hosts[i]) && strstr(lookup.latency[0]," ms"));
  }
  paste_and_resolve("192.0.2.41");
  uint64_t deadline = hal.millis()+2000;
  while (!lookup.count && lookup.pending && hal.millis()<deadline) {
    linux_status_poll();
    nanosleep(&(struct timespec){.tv_nsec=5000000},NULL);
  }
  assert(lookup.pending && lookup.count == 1 && !strcmp(lookup.rows[0],"192.0.2.1"));
  draw(getenv("AOS_TRACE_PENDING_SCREENSHOT"));
  press(KEY_ESCAPE);
  settle();
  assert(lookup.error == T_net_lookup_cancelled && lookup.count == 1);
  struct ControlRect copy = copy_button(w);
  tap(copy.x+8,copy.y+8);
  char paste[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(paste) && strstr(paste,"1\t192.0.2.1\t") && lookup.copied_notice);

  struct ControlRect field = host_field(w);
  tap(field.x+10,field.y+10);
  paste_and_resolve("192.0.2.42");
  settle();
  assert(!lookup.error && !lookup.reached && lookup.count == TRACE_HOPS && lookup.replies == 2);
  assert(!*lookup.rows[1] && strstr(lookup.latency[2],"!X"));
  for (unsigned lang = 0; lang < UI_LANGUAGE_COUNT; ++lang) {
    desktop_set_language(lang);
    for (enum Mode mode = DNS_MODE; mode < MODES; ++mode)
      assert(text_width(tr(modes[mode].tab)) <= mode_button(w,mode).w);
    draw(NULL);
    assert(occlusion_hint_box(WIN_WIFI,T_net_trace_copy).w == 40);
  }
  desktop_set_language(1);
  draw(getenv("AOS_TRACE_SCREENSHOT"));
  press(KEY_PAGEDOWN);
  assert(lookup.top > 0);
  puts("路由追蹤的 IPv4、IPv6、逐跳顯示、取消、未回覆、捲動與複製通過。");
}

int main(void) {
  assert(getuid() != 0 && linux_font_load("/fonts") >= 2);
  desktop_set_language(1);
  desktop_select_input(0);
  draw(NULL);
  window_close(WIN_WIFI);
  linux_wifi_open();
  const struct Window *window = window_get(WIN_WIFI);
  int w = window->w-4;
  struct ControlRect dns_card = {8,210,w-16,95};
  struct ControlRect dns = network_lookup_link(dns_card);
  tap(dns.x+12,dns.y+14);
  assert(network_lookup_editor() && desktop_clipboard_editor() == network_lookup_editor());
  press(KEY_L);
  assert(!strcmp(network_lookup_editor(),"l") && !*desktop_conversation_draft());
  press(KEY_BACKSPACE);
  assert(!*network_lookup_editor());

  paste_and_resolve("lookup.smoke\n");
  assert(!strcmp(lookup.submitted,"lookup.smoke"));
  draw(NULL);
  settle();
  assert(!lookup.error && lookup.count == 2);
  assert(strstr(lookup.copied,"192.0.2.41\n") && strstr(lookup.copied,"2001:db8::41\n"));
  for (unsigned lang = 0; lang < UI_LANGUAGE_COUNT; ++lang) {
    desktop_set_language(lang);
    dns = network_lookup_link(dns_card);
    assert(dns.x >= w/2 && text_width(tr(T_net_diagnostics))+8 <= dns.w);
    draw(NULL);
    struct ControlRect copy_hint = occlusion_hint_box(WIN_WIFI,T_net_lookup_copy);
    assert(copy_hint.w == 40 && copy_hint.h == 36 && *tr(T_net_lookup_copy));
  }
  desktop_set_language(1);
  draw(getenv("AOS_LOOKUP_SCREENSHOT"));
  struct ControlRect copy = copy_button(w);
  tap(copy.x+8,copy.y+8);
  char paste[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(paste) && !strcmp(paste,lookup.copied));

  struct ControlRect field = host_field(w);
  tap(field.x+10,field.y+10);
  paste_and_resolve("https://invalid.test");
  settle();
  assert(lookup.error == T_net_lookup_invalid && !lookup.count);
  paste_and_resolve("slow.smoke.");
  assert(lookup.pending);
  press(KEY_ESCAPE);
  settle();
  assert(lookup.error == T_net_lookup_cancelled && !lookup.count);
  paste_and_resolve("slow.smoke.");
  press(KEY_ESCAPE);
  press(KEY_ESCAPE);
  settle();
  assert(window_get(WIN_WIFI)->open && !linux_network_name_editor() && !lookup.error && lookup.fd < 0);
  puts("Network panel, input, clipboard, IPv4/IPv6 and cancellation passed.");
  tap(dns.x+12,dns.y+14);
  test_ping(w);
  tap(dns.x+12,dns.y+14);
  test_trace(w);
}
