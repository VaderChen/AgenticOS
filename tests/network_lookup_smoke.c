/* 使用原生桌面、鍵盤、剪貼簿與實際解析程序，測試兩種架構的網路面板。 */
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
void occlusion_finish(uint32_t *);

static void draw(const char *path) {
  occlusion_begin(frame,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,DESKTOP_HEIGHT);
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
    assert(dns.x >= w/2 && text_width(tr(T_net_lookup))+8 <= dns.w);
    assert(text_width(tr(T_net_lookup_copy))+36 <= copy_button(w).w);
    draw(NULL);
  }
  desktop_set_language(1);
  draw(getenv("AOS_LOOKUP_SCREENSHOT"));
  struct ControlRect copy = copy_button(w);
  tap(copy.x+8,copy.y+8);
  char paste[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(paste) && !strcmp(paste,lookup.copied));

  tap(20,90);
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
}
