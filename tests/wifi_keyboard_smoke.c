/* 在可丟棄的 Linux 容器中走過桌面的 Wi-Fi 事件、畫布及設定請求。 */
#undef NDEBUG
#include "../linux/shell/touch-ui.c"
#include "../linux/ui/font.h"
#include <assert.h>

enum { WIDTH=960, HEIGHT=600 };
static uint32_t pixels[WIDTH*HEIGHT], composited[WIDTH*HEIGHT];
static const char *const request_path="/run/agenticos-wifi/request";
static const char *const manage_path="/run/agenticos-wifi/manage";
void occlusion_begin(uint32_t *,int,int);
void occlusion_draw_scene(void);
void occlusion_finish(uint32_t *);

static void write_sample(const char *path,const char *text) {
  FILE *out=fopen(path,"w");
  assert(out && fputs(text,out)!=EOF && !fclose(out));
}
static void read_sample(const char *path,char *out,size_t bytes) {
  FILE *file=fopen(path,"r");
  assert(file);
  size_t n=fread(out,1,bytes-1,file);
  assert(n && feof(file));
  out[n]=0;
  assert(!fclose(file));
}
static void key(unsigned code) {
  on_key(code,true);
  on_key(code,false);
}
static void shortcut(unsigned code) {
  on_key(KEY_LEFT_CTRL,true);
  key(code);
  on_key(KEY_LEFT_CTRL,false);
}
static void paste(const char *text) {
  clipboard_copy(text);
  shortcut(KEY_PASTE);
  clipboard_clear();
}
static void reverse_tab(void) {
  on_key(KEY_LEFT_SHIFT,true);
  key(KEY_TAB);
  on_key(KEY_LEFT_SHIFT,false);
}
static void draw_preview(const char *path) {
  occlusion_begin(pixels,WIDTH,HEIGHT);
  occlusion_draw_scene();
  if (!path) return;
  occlusion_finish(composited);
  FILE *file=fopen(path,"wb");
  assert(file);
  fprintf(file,"P6\n%d %d\n255\n",WIDTH,HEIGHT);
  for (size_t i=0; i<WIDTH*HEIGHT; ++i) {
    uint32_t value=composited[i];
    unsigned char rgb[]={value>>16,value>>8,value};
    assert(fwrite(rgb,1,3,file)==3);
  }
  assert(!fclose(file));
}
static void point(int x,int y,bool down) {
  const struct Window *w=window_get(WIN_WIFI);
  linux_pointer(w->x+2+x,w->y+36+LINUX_STATUS_HEIGHT+y,down,true);
}
static void list_networks(bool reverse) {
  wifi_event(WIFI_LIST,NULL);
  for (int i=0; i<20; ++i) {
    char name[40];
    snprintf(name,sizeof name,"Lab %02d",reverse ? 19-i : i);
    wifi_event(WIFI_NETWORK,name);
  }
  wifi_event(WIFI_NETWORK,"Lab 19");
  wifi_event(WIFI_LIST_END,NULL);
}
static void verify_nearby(void) {
  linux_wifi_open();
  for (int i=0; i<5 && network_focus!=2; ++i) key(KEY_TAB);
  assert(network_focus==2);
  key(KEY_ENTER);
  assert(wifi_setup && wifi_focus==WIFI_SSID);
  wifi_event(WIFI_SCAN_STARTED,NULL);
  wifi_event(WIFI_NETWORK,"Visible before scan completes");
  assert(wifi_query_scanning && wifi_nearby_has_entries());
  wifi_event(WIFI_LIST,NULL);
  wifi_event(WIFI_SCAN_ROW,"00:11:22:33:44:55\t5180\t-49\t[WPA2-PSK-CCMP][ESS]\tLab");
  wifi_event(WIFI_SCAN_ROW,"00:11:22:33:44:56\t2412\t-82\t[WPA2-PSK-CCMP][ESS]\tLab");
  wifi_event(WIFI_SCAN_ROW,"00:11:22:33:44:57\t2412\t-65\t[ESS]\tGuest");
  wifi_event(WIFI_LIST_END,NULL);
  assert(wifi_nearby_named("Lab")->secured && wifi_nearby_named("Lab")->signal==-49);
  assert(wifi_nearby_named("Guest")->known && !wifi_nearby_named("Guest")->secured);
  list_networks(false);
  draw_preview(NULL);
  const struct Window *w=window_get(WIN_WIFI);
  int x=32;
  list_networks(true);
  point(x,110,true);
  point(x,110,false);
  assert(wifi_focus==WIFI_PASSWORD && !strcmp(ssid,"Lab 00"));

  key(KEY_TAB);
  key(KEY_TAB);
  assert(wifi_focus==WIFI_NEARBY);
  key(KEY_END);
  list_networks(false);
  assert(!strcmp(wifi_nearby_choose(),"Lab 00"));
  key(KEY_END);
  draw_preview(getenv("AOS_WIFI_LIST_SCREENSHOT"));
  point(x,113,false);
  linux_pointer_wheel(5);
  assert(wifi_nearby_choose()==NULL);
  draw_preview(NULL);
  int bar=wifi_nearby_split(w->w-4)-14;
  point(bar,94,true);
  point(bar,109,true);
  point(bar,109,false);
  assert(wifi_nearby_choose()==NULL);
  key(KEY_ENTER);
  assert(!strcmp(ssid,"Lab 19") && wifi_focus==WIFI_PASSWORD);
  paste("fixture password");
  reverse_tab();
  key(KEY_A);
  assert(!strcmp(ssid,"Lab 19a") && !*pass);
  key(KEY_BACKSPACE);
  assert(!strcmp(ssid,"Lab 19"));
  key(KEY_ENTER);
  assert(wifi_focus==WIFI_PASSWORD);
  paste("xyz");
  key(KEY_ENTER);
  assert(wifi_focus==WIFI_PASSWORD && !strcmp(notice,tr(T_wifi_length)) && access(request_path,F_OK));
  clipboard_copy("測試剪貼簿");
  shortcut(KEY_COPY);
  char buffer[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(buffer) && !strcmp(buffer,"測試剪貼簿"));
  key(KEY_BACKSPACE); key(KEY_BACKSPACE); key(KEY_BACKSPACE);
  paste("fixture password");
  key(KEY_TAB);
  assert(wifi_focus==WIFI_CONNECT);
  key(KEY_SPACE);
  struct stat info;
  assert(!stat(request_path,&info) && (info.st_mode&0777)==0600);
  read_sample(request_path,buffer,sizeof buffer);
  assert(!strcmp(buffer,"Lab 19\nfixture password\n") && !*pass);
  assert(!unlink(request_path));
  key(KEY_ESCAPE);
  assert(!wifi_setup && network_focus==2);
}
static void check_management(const char *action,const char *ssid_hex) {
  char buffer[100], verb[16], id[65], token[7], reply[96];
  read_sample(manage_path,buffer,sizeof buffer);
  assert(sscanf(buffer,"%15s %64s %6s",verb,id,token)==3 && !strcmp(action,verb) && !strcmp(ssid_hex,id));
  assert(!unlink(manage_path));
  snprintf(reply,sizeof reply,"/run/agenticos-wifi/reply-%s",token);
  write_sample(reply,"ok\n");
  wifi_saved_poll(true,hal.millis()+1500);
  assert(access(reply,F_OK));
}
static void verify_saved(void) {
  write_sample("/run/agenticos-wifi/saved","4c6162\tLab\n4775657374\tGuest\n");
  key(KEY_TAB); key(KEY_ENTER);
  assert(net_page==NET_SAVED);
  key(KEY_END);
  key(KEY_TAB);
  key(KEY_SPACE);
  check_management("connect","4775657374");
  draw_preview(NULL);
  key(KEY_DELETE);
  on_key(KEY_ENTER,true);
  on_key(KEY_ENTER,true);
  on_key(KEY_ENTER,false);
  assert(access(manage_path,F_OK));
  key(KEY_DELETE);
  write_sample("/run/agenticos-wifi/saved","4775657374\tGuest\n4c6162\tLab\n");
  wifi_saved_poll(true,hal.millis()+3000);
  key(KEY_TAB);
  key(KEY_SPACE);
  check_management("forget","4775657374");
  key(KEY_ESCAPE);
  assert(net_page==NET_OVERVIEW && network_focus==3);
  window_close(WIN_WIFI);
}
int main(int argc,char **argv) {
  const char *fixture=getenv("AOS_WIFI_TEST_SANDBOX");
  assert(fixture && !strcmp(fixture,"1") && !mkdir("/run/agenticos-wifi",0700));
  assert(argc==2 && linux_font_load(argv[1])>=2);
  char decoded[WIFI_NAME_BYTES];
  assert(wifi_decode_ssid("\\xe6\\xb8\\xac",decoded) && !strcmp(decoded,"測"));
  assert(!wifi_decode_ssid("\\x0a",decoded));
  occlusion_begin(pixels,WIDTH,HEIGHT);
  windows_size(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  desktop_set_language(1);
  draw_preview(NULL);
  verify_nearby();
  verify_saved();
  puts("Wi-Fi 原生視窗的焦點、掃描、捲動、保密輸入、連線與忘記網路通過。");
}
