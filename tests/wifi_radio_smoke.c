/* 在隔離的 Linux 容器驗證原生桌面讀取與呈現無線診斷資料。 */
#undef NDEBUG
#include "../linux/shell/touch-ui.c"
#include "../linux/ui/font.h"
#include <assert.h>

enum { WIDTH=960, HEIGHT=600 };
static uint32_t pixels[WIDTH*HEIGHT], composited[WIDTH*HEIGHT];
static const char state_path[]="/run/agenticos-wifi-link";
static const char details_path[]="/run/agenticos-wifi-link-details";
void occlusion_begin(uint32_t *,int,int);
void occlusion_draw_scene(void);
void occlusion_finish(uint32_t *);

static void write_record(const char *path,const char *mode,const char *record) {
  FILE *file=fopen(path,mode);
  assert(file && fputs(record,file)!=EOF && !fclose(file));
}
static struct WifiRadio check_records(void) {
  struct WifiRadio radio;
  write_record(state_path,"wx","v1\t100\twlan0\t5180\t5\t36\t80+80\t-72\t-94\t433\tWPA2-PSK\n");
  assert(network_wifi_radio("wlan0",108,&radio));
  assert(radio.signal==-72 && radio.noise==-94 && radio.tx_rate==433);
  assert(!radio.average_signal && !radio.center_frequency1 && !radio.center_frequency2);
  assert(!network_wifi_radio("wlan0",109,&radio));
  assert(!network_wifi_radio("wlan0",99,&radio));
  assert(!network_wifi_radio("wlan1",100,&radio));

  write_record(details_path,"wx","v1\t99\twlan0\t-75\t5210\t5530\n");
  assert(network_wifi_radio("wlan0",100,&radio) && !radio.average_signal);
  write_record(details_path,"w","v1\t100\twlan1\t-75\t5210\t5530\n");
  assert(network_wifi_radio("wlan0",100,&radio) && !radio.average_signal);
  write_record(details_path,"w","v1\t100\twlan0\t999\t100000\t5530\n");
  assert(network_wifi_radio("wlan0",100,&radio));
  assert(!radio.average_signal && !radio.center_frequency1 && radio.center_frequency2==5530);
  write_record(details_path,"w","v1\t100\twlan0\t-75\t5210\t5530\textra\n");
  assert(network_wifi_radio("wlan0",100,&radio) && !radio.average_signal);
  write_record(details_path,"w","v1\t100\twlan0\t-75\t5210\t5530\n");
  assert(network_wifi_radio("wlan0",100,&radio));
  assert(radio.average_signal==-75 && radio.center_frequency1==5210 && radio.center_frequency2==5530);
  assert(!unlink(state_path) && !unlink(details_path));
  return radio;
}
static void check_layout(void) {
  int w=window_get(WIN_WIFI)->min_w-4;
  int available=w-24-(w/2+20);
  const unsigned keys[]={T_net_wifi_channel,T_net_wifi_frequency,T_net_wifi_center_freq,T_net_wifi_width,
                         T_net_wifi_tx_rate,T_net_wifi_avg_signal,T_net_wifi_noise,T_net_wifi_snr};
  for (unsigned language=0; language<UI_LANGUAGE_COUNT; ++language) {
    desktop_set_language(language);
    for (size_t i=0; i<sizeof keys/sizeof *keys; ++i)
      assert(text_width(tr(keys[i]))<=available*3/5-8);
    assert(text_width("5210 / 5530")<=available-available*3/5);
  }
  desktop_set_language(1);
}
static void render(const char *path) {
  occlusion_begin(pixels,WIDTH,HEIGHT);
  occlusion_draw_scene();
  if (!path) return;
  occlusion_finish(composited);
  FILE *file=fopen(path,"wb");
  assert(file);
  fprintf(file,"P6\n%d %d\n255\n",WIDTH,HEIGHT);
  for (size_t i=0; i<WIDTH*HEIGHT; ++i) {
    uint32_t pixel=composited[i];
    unsigned char rgb[]={pixel>>16,pixel>>8,pixel};
    assert(fwrite(rgb,1,3,file)==3);
  }
  assert(!fclose(file));
}
int main(int argc,char **argv) {
  const char *fixture=getenv("AOS_WIFI_RADIO_SANDBOX");
  assert(fixture && !strcmp(fixture,"1") && argc==2 && linux_font_load(argv[1])>=2);
  wifi_radio=check_records();
  occlusion_begin(pixels,WIDTH,HEIGHT);
  windows_size(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  render(NULL);
  window_open(WIN_WIFI);
  net_page=NET_WIFI;
  wifi_radio_ready=true;
  signal_bars=2;
  strcpy(network.wifi.name,"wlan0");
  strcpy(network.wifi.ipv4,"192.0.2.18/24");
  strcpy(network.wifi.gateway4,"192.0.2.1");
  network.wifi.carrier=true;
  strcpy(wifi_state,"已連線");
  check_layout();
  render(getenv("AOS_WIFI_RADIO_SCREENSHOT"));
  puts("無線鏈路基本與補充快照、逾期及介面比對、四語排版通過。");
}
