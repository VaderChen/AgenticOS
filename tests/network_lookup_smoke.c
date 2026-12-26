/* 經原生桌面及系統指令驗證 DNS、連通測試與取消。 */
#undef NDEBUG
#include "../linux/connectivity/network-lookup.c"
#include "../linux/ui/font.h"
#include <assert.h>
#include <netinet/in.h>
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
  char *editor = network_lookup_editor();
  assert(editor);
  editor[0] = 0;
  clipboard_copy(host);
  shortcut(KEY_PASTE);
  press(KEY_ENTER);
  assert(lookup.pending);
}

static void test_tcp(int w,int min_w) {
  struct ControlRect button = mode_button(w,TCP_MODE);
  tap(button.x+12,button.y+12);
  assert(lookup.mode == TCP_MODE && network_lookup_editor() == lookup.endpoint);
  assert(network_lookup_input_label() == T_net_tcp_endpoint);
  paste_and_resolve("https://example.com:443");
  settle();
  assert(lookup.error == T_net_tcp_endpoint && !lookup.count);

  int v4 = socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0);
  assert(v4 >= 0);
  struct sockaddr_in ipv4 = {.sin_family=AF_INET,.sin_addr={.s_addr=htonl(INADDR_LOOPBACK)}};
  socklen_t length = sizeof ipv4;
  assert(!bind(v4,(struct sockaddr *)&ipv4,length) && !getsockname(v4,(struct sockaddr *)&ipv4,&length));
  char endpoint[ADDRESS_BYTES];
  snprintf(endpoint,sizeof endpoint,"127.0.0.1:%u",(unsigned)ntohs(ipv4.sin_port));
  paste_and_resolve(endpoint);
  settle();
  assert(!lookup.error && lookup.count == 1 && !lookup.reached && !lookup.limited);
  assert(lookup.captions[0] == T_net_tcp_refused && !lookup.tcp_source[0][0]);

  assert(!listen(v4,4));
  paste_and_resolve(endpoint);
  settle();
  assert(!lookup.error && lookup.count == 1 && lookup.reached);
  assert(!strcmp(lookup.rows[0],endpoint) && !strncmp(lookup.tcp_source[0],"127.0.0.1:",10));
  assert(!close(v4));

  int v6 = socket(AF_INET6,SOCK_STREAM|SOCK_CLOEXEC,0);
  assert(v6 >= 0);
  struct sockaddr_in6 ipv6 = {.sin6_family=AF_INET6,.sin6_addr=IN6ADDR_LOOPBACK_INIT};
  length = sizeof ipv6;
  assert(!bind(v6,(struct sockaddr *)&ipv6,length) && !getsockname(v6,(struct sockaddr *)&ipv6,&length));
  snprintf(endpoint,sizeof endpoint,"[::1]:%u",(unsigned)ntohs(ipv6.sin6_port));
  assert(!listen(v6,4));
  paste_and_resolve(endpoint);
  settle();
  assert(!lookup.error && lookup.count == 1 && lookup.reached && lookup.captions[0] == T_net_tcp_connected);
  assert(!strcmp(lookup.rows[0],endpoint) && !strncmp(lookup.tcp_source[0],"[::1]:",6));
  assert(!close(v6));

  for (unsigned lang = 0; lang < UI_LANGUAGE_COUNT; ++lang) {
    desktop_set_language(lang);
    for (enum Mode mode = DNS_MODE; mode < MODES; ++mode)
      assert(text_width(tr(modes[mode].tab)) <= mode_button(min_w,mode).w);
    draw(NULL);
  }
  desktop_set_language(1);
  paste_and_resolve(endpoint);
  settle();
  struct ControlRect copy = copy_button(w);
  tap(copy.x+8,copy.y+8);
  char pasted[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(pasted) && strstr(pasted,endpoint) && strstr(pasted,"連線遭拒"));
  puts("TCP 診斷的 IPv4、IPv6、來源位址、拒絕、輸入驗證、四語與剪貼簿通過。");
}

static void test_tls(int w,int min_w,const char *port) {
  struct ControlRect tab = mode_button(w,TLS_MODE);
  tap(tab.x+12,tab.y+12);
  assert(lookup.mode == TLS_MODE && network_lookup_input_label() == T_net_tls_endpoint);
  char endpoint[ADDRESS_BYTES];
  snprintf(endpoint,sizeof endpoint,"tls.smoke:%s",port);
  paste_and_resolve(endpoint);
  draw(NULL);
  settle();
  assert(!lookup.error && lookup.count >= 6 && lookup.captions[0] == T_net_tls_result);
  assert(lookup.value_labels[0] == T_net_tls_trusted);
  bool fingerprint = false, expires = false;
  for (size_t i = 0; i < lookup.count; ++i) {
    if (lookup.captions[i] == T_net_tls_sha256)
      fingerprint = strlen(lookup.rows[i]) == 64;
    if (lookup.captions[i] == T_net_tls_not_after)
      expires = strlen(lookup.rows[i]) == 20 && lookup.rows[i][19]=='Z';
  }
  assert(fingerprint && expires);
  for (unsigned lang = 0; lang < UI_LANGUAGE_COUNT; ++lang) {
    desktop_set_language(lang);
    for (enum Mode mode = DNS_MODE; mode < MODES; ++mode)
      assert(text_width(tr(modes[mode].tab)) <= mode_button(min_w,mode).w);
    draw(NULL);
  }
  desktop_set_language(1);
  snprintf(endpoint,sizeof endpoint,"wrong.smoke:%s",port);
  paste_and_resolve(endpoint);
  settle();
  assert(!lookup.error && lookup.value_labels[0] == T_net_tls_name_mismatch);
  struct ControlRect copy = copy_button(w);
  tap(copy.x+8,copy.y+8);
  char pasted[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(pasted) && strstr(pasted,"憑證與主機名稱不符") && strstr(pasted,"憑證 SHA-256"));
  puts("TLS 診斷的信任驗證、名稱不符、憑證效期與指紋、四語及剪貼簿通過。");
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

static void test_local_route(int w,int min_w) {
  struct ControlRect route = mode_button(w,ROUTE_MODE);
  tap(route.x+12,route.y+13);
  assert(lookup.mode == ROUTE_MODE && network_lookup_editor());
  assert(network_lookup_input_label() == T_net_route_destination);
  paste_and_resolve("127.0.0.1/8");
  settle();
  assert(lookup.error == T_net_route_invalid && !lookup.count);
  if (getenv("AOS_ROUTE_NO_DEFAULT")) {
    paste_and_resolve("192.0.2.41");
    settle();
    assert(lookup.error == T_net_route_unreachable && !lookup.count);
  }
  const char *addresses[] = {"127.0.0.1","::1"};
  for (size_t i = 0; i < sizeof addresses/sizeof *addresses; ++i) {
    paste_and_resolve(addresses[i]);
    settle();
    assert(!lookup.error && lookup.count == ROUTE_FIELDS);
    assert(!strcmp(lookup.target,addresses[i]) && !strcmp(lookup.rows[0],"lo"));
    assert(!strcmp(lookup.rows[1],addresses[i]) && !lookup.rows[2][0]);
    assert(!strcmp(route_value(2),tr(T_net_route_direct)));
  }
  for (unsigned lang = 0; lang < UI_LANGUAGE_COUNT; ++lang) {
    desktop_set_language(lang);
    for (enum Mode mode = DNS_MODE; mode < MODES; ++mode)
      assert(text_width(tr(modes[mode].tab)) <= mode_button(min_w,mode).w);
    int address = text_width("ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff");
    assert(address+route_label_width()+8 <= results(min_w,358).area.w);
    draw(NULL);
    assert(occlusion_hint_box(WIN_WIFI,T_clipboard_copy).w == 40);
  }
  desktop_set_language(1);
  draw(getenv("AOS_ROUTE_SCREENSHOT"));
  struct ControlRect copy = copy_button(w);
  tap(copy.x+8,copy.y+8);
  char paste[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(paste) && strstr(paste,"來源位址\t::1") && strstr(paste,"閘道\t無閘道"));
  puts("本機路由的 IPv4、IPv6、無閘道、輸入驗證、四語與剪貼簿通過。");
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

static void test_dns_configuration(int w, bool missing) {
  struct ControlRect route = mode_button(w,ROUTE_MODE);
  tap(route.x+12,route.y+12);
  assert(lookup.mode == ROUTE_MODE);
  struct ControlRect button = config_button(w);
  draw(NULL);
  assert(occlusion_hint_box(WIN_WIFI,T_net_config).w == button.w);
  tap(button.x+12,button.y+12);
  assert(lookup.mode == CONFIG_MODE && lookup.pending && !network_lookup_editor());
  settle();
  if (missing) {
    assert(lookup.error == T_net_config_missing && !lookup.count);
  } else {
    assert(!lookup.error && !lookup.limited && lookup.count == 7);
    assert(lookup.captions[0] == T_net_config_invalid && !strcmp(lookup.rows[0],"1"));
    assert(lookup.captions[1] == T_net_config_local && !strcmp(lookup.rows[1],"127.0.0.53"));
    assert(lookup.captions[2] == T_net_config_server && !strcmp(lookup.rows[2],"fe80::5%eth0"));
    assert(lookup.captions[3] == T_net_config_search && !strcmp(lookup.rows[3],"office.test"));
    assert(lookup.captions[4] == T_net_config_search && !strcmp(lookup.rows[4],"研發.test"));
    assert(lookup.captions[6] == T_net_config_option && !strcmp(lookup.rows[6],"ndots:3"));
    for (unsigned lang = 0; lang < UI_LANGUAGE_COUNT; ++lang) {
      desktop_set_language(lang);
      draw(NULL);
      assert(occlusion_hint_box(WIN_WIFI,T_clipboard_copy).w == button.w);
    }
    desktop_set_language(1);
    draw(getenv("AOS_DNS_CONFIG_SCREENSHOT"));
    press(KEY_TAB);
    assert(lookup.focus == COPY);
    press(KEY_ENTER);
    char paste[CLIPBOARD_CAPACITY];
    assert(clipboard_paste(paste) && strstr(paste,"搜尋網域\toffice.test\n") &&
           strstr(paste,"解析器選項\tndots:3\n"));
  }
  press(KEY_F5);
  assert(lookup.pending);
  settle();
  assert(lookup.error == (missing ? T_net_config_missing : 0));
  press(KEY_ESCAPE);
  assert(lookup.mode == ROUTE_MODE && network_lookup_editor() && window_get(WIN_WIFI)->open);
  puts("DNS 設定頁開啟、背景讀取、重新整理及鍵盤返回通過。");
}

static void test_route_table(int w) {
  struct ControlRect route = mode_button(w,ROUTE_MODE);
  tap(route.x+12,route.y+12);
  draw(NULL);
  assert(occlusion_hint_box(WIN_WIFI,T_net_route_table).w == 40);
  struct ControlRect button = table_button(w);
  tap(button.x+12,button.y+12);
  assert(lookup.mode == TABLE_MODE && lookup.pending && !network_lookup_editor());
  settle();
  assert(!lookup.error && !lookup.limited && lookup.count > 0);
  assert(strstr(lookup.copied,"198.51.100.0/24 dev lo table 42") && strstr(lookup.copied,"metric 137"));
  struct ControlRect ipv6 = family_button(true);
  tap(ipv6.x+12,ipv6.y+12);
  assert(lookup.routes_ipv6 && lookup.pending && !lookup.count);
  settle();
  assert(!lookup.error && !lookup.limited && lookup.count > 0);
  bool custom = false;
  for (size_t row=0; row<lookup.count; ++row)
    if (strstr(lookup.rows[row],"blackhole 2001:db8:42::/64") && strstr(lookup.rows[row]," table 42 "))
      custom = true;
  assert(custom && !strstr(lookup.copied,"198.51.100."));
  for (unsigned lang=0; lang<UI_LANGUAGE_COUNT; ++lang) {
    desktop_set_language(lang);
    draw(NULL);
    assert(occlusion_hint_box(WIN_WIFI,T_clipboard_copy).w == 40);
  }
  desktop_set_language(1);
  draw(getenv("AOS_ROUTE_TABLE_SCREENSHOT"));
  shortcut(KEY_COPY);
  char text[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(text) && !strcmp(text,lookup.copied));
  press(KEY_F5);
  assert(lookup.pending);
  press(KEY_ESCAPE);
  settle();
  assert(!lookup.count && lookup.error == T_net_lookup_cancelled);
  press(KEY_F5);
  settle();
  assert(!lookup.error && lookup.count > 0);
  on_key(KEY_LEFT_SHIFT,true);
  press(KEY_TAB);
  on_key(KEY_LEFT_SHIFT,false);
  assert(lookup.focus == TABLE_IPV4);
  press(KEY_SPACE);
  settle();
  assert(!lookup.routes_ipv6 && !lookup.error && strstr(lookup.copied,"198.51.100.0/24"));
  press(KEY_ESCAPE);
  assert(lookup.mode == ROUTE_MODE && network_lookup_editor() && window_get(WIN_WIFI)->open);
  puts("路由表通過 IPv4、IPv6、非主路由表、重新整理、取消、四語繪製及剪貼簿。");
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
  draw(NULL);
  if (getenv("AOS_WIFI_DIAGNOSTICS")) {
    wifi_diagnostic_poll(true,0);
    for (int i=1;i<=400 && wifi_diag.child>0;i++) {
      nanosleep(&(struct timespec){.tv_nsec=10000000},NULL);
      wifi_diagnostic_poll(true,10*i);
    }
    assert(!wifi_diag.child && wifi_diag.requested);
    char sample[]="unbound\t14c3:7925\tmt7925e\n";
    wifi_diagnostic_parse(sample);
    assert(wifi_diagnostic_status()==T_net_wifi_unbound);
    assert(!strcmp(wifi_diagnostic_device(),"14c3:7925 · mt7925e"));
    for (int i=0;i<4;i++) {
      desktop_set_language(i);
      draw(i==1 ? getenv("AOS_WIFI_OVERVIEW") : NULL);
    }
    struct ControlRect setup=occlusion_hint_box(WIN_WIFI,T_net_wifi_setup);
    assert(setup.w>0 && setup.h>0);
    tap(setup.x-window->x-2+setup.w/2,setup.y-window->y-36+setup.h/2);
    for (int i=0;i<4;i++) {
      desktop_set_language(i);
      draw(i==1 ? getenv("AOS_WIFI_SETTINGS") : NULL);
    }
    wifi_diagnostic_poll(false,5000);
    assert(!wifi_diagnostic_status() && !*wifi_diagnostic_device());
    char blocked[]="soft\n";
    wifi_diagnostic_parse(blocked);
    assert(wifi_diagnostic_status()==T_net_wifi_soft_block);
    wifi_diagnostic_refresh();
    puts("Wi-Fi 硬體診斷、背景查詢、四語繪製與關閉重設通過");
    return 0;
  }
  struct ControlRect entry_hint = occlusion_hint_box(WIN_WIFI,T_net_diagnostics);
  assert(entry_hint.w > 0 && entry_hint.h > 0);
  int entry_x=entry_hint.x-window->x-2+entry_hint.w/2, entry_y=entry_hint.y-window->y-36+entry_hint.h/2;
  tap(entry_x,entry_y);
  assert(network_lookup_editor() && desktop_clipboard_editor() == network_lookup_editor());
  const char *dns_test = getenv("AOS_DNS_CONFIG_FIXTURE");
  if (dns_test) {
    test_dns_configuration(w,!strcmp(dns_test,"missing"));
    return 0;
  }
  if (getenv("AOS_ROUTE_ONLY")) {
    test_local_route(w,window->min_w-4);
    return 0;
  }
  if (getenv("AOS_ROUTE_TABLE_ONLY")) {
    test_route_table(w);
    return 0;
  }
  if (getenv("AOS_TCP_ONLY")) {
    test_tcp(w,window->min_w-4);
    return 0;
  }
  const char *tls_port = getenv("AOS_TLS_TEST_PORT");
  if (tls_port) {
    test_tls(w,window->min_w-4,tls_port);
    return 0;
  }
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
    assert(text_width(tr(T_net_diagnostics)) <= w-80);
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
  tap(entry_x,entry_y);
  test_ping(w);
  tap(entry_x,entry_y);
  test_trace(w);
  press(KEY_ESCAPE);
  tap(entry_x,entry_y);
  test_local_route(w,window->min_w-4);
}
