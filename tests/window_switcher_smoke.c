/* 從原生桌面事件驗證視窗焦點、最小化還原及觸控切換。 */
#define _GNU_SOURCE
#undef NDEBUG
#include "../linux/shell/windows.c"
#include "../linux/shell/shell-menu.c"
#define EDGE_LEFT DESKTOP_WIDGET_EDGE_LEFT
#define EDGE_RIGHT DESKTOP_WIDGET_EDGE_RIGHT
#define EDGE_TOP DESKTOP_WIDGET_EDGE_TOP
#define EDGE_BOTTOM DESKTOP_WIDGET_EDGE_BOTTOM
#include "../linux/shell/desktop-design.c"
#undef EDGE_LEFT
#undef EDGE_RIGHT
#undef EDGE_TOP
#undef EDGE_BOTTOM
#include "../linux/input/clipboard.h"
#include "../linux/shell/desktop-open.h"
#include "../linux/shell/desktop-folder.h"
#include "../linux/files/file-picker.h"
#include "../linux/connectivity/firewall-view.h"
#include "../linux/ui/font.h"
#include "../linux/shell/quick-launch.h"
#include <assert.h>
#include <limits.h>
#include <poll.h>
#include <sys/wait.h>
#include <pwd.h>
#include <unistd.h>
#ifdef AOS_TEST_YOURDESK_HOST
#ifndef YOURDESK_SETTINGS_DIR
#define YOURDESK_SETTINGS_DIR "/tmp"
#endif
#include "../linux/sharing/yourdesk-host.c"
#include "../linux/display/screenshot.h"
#endif

enum { WIDTH = 960, HEIGHT = 600, BODY = HEIGHT-LINUX_STATUS_HEIGHT,
       CORNER_HEIGHT = 720, CORNER_BODY = CORNER_HEIGHT-LINUX_STATUS_HEIGHT,
       SPLIT_HEIGHT = 960, SPLIT_BODY = SPLIT_HEIGHT-LINUX_STATUS_HEIGHT };
static uint32_t canvas[WIDTH*SPLIT_HEIGHT], pixels[WIDTH*SPLIT_HEIGHT];
void occlusion_test_composition(bool);
void occlusion_begin(uint32_t *,int,int);
void occlusion_finish(uint32_t *);
void occlusion_draw_scene(void);
struct ControlRect occlusion_text_box(enum WinId);
enum CursorShape occlusion_pointer_at(int,int);
struct ControlRect occlusion_hint_box(enum WinId owner,unsigned title);

static void draw(int height,const char *path) {
  occlusion_begin(canvas,WIDTH,height);
  linux_surface_draw(WIDTH,height-LINUX_STATUS_HEIGHT);
  occlusion_finish(pixels);
  if (!path) return;
  FILE *output = fopen(path,"wb");
  assert(output);
  fprintf(output,"P6\n%d %d\n255\n",WIDTH,height);
  for (size_t i = 0; i < (size_t)WIDTH*height; ++i) {
    fputc(pixels[i]>>16&255,output);
    fputc(pixels[i]>>8&255,output);
    fputc(pixels[i]&255,output);
  }
  assert(!fclose(output));
}

static uint32_t frame_mix(unsigned under, unsigned over, unsigned hits, unsigned samples) {
  unsigned alpha = (hits * 255 + samples / 2) / samples;
  uint32_t rgb = 0;
  for (unsigned shift = 0; shift < 24; shift += 8) {
    unsigned bg = (under >> shift) & 255, fg = (over >> shift) & 255;
    rgb |= ((bg * (255 - alpha) + fg * alpha + 127) / 255) << shift;
  }
  return rgb;
}

static void verify_window_outline(void) {
  const unsigned background = 0x173243;
  windows_size(WIDTH, BODY);
  window_open(WIN_MONITOR);
  const struct Window *p = window_get(WIN_MONITOR);
  occlusion_begin(canvas, WIDTH, HEIGHT);
  rect(0, 0, WIDTH, BODY, background);
  draw_frame_surface(p, NAV, false, false);

  unsigned y = p->y + LINUX_STATUS_HEIGHT;
  /* 依主題圓角找出外框全覆蓋且標題列只覆蓋部分的位置。 */
  int radius = WINDOW_RADIUS*16, outer = radius+16;
  int sample_x = -1, sample_y = -1;
  unsigned hits[4] = {0}, total = 0;
  for (int px=0; px<WINDOW_RADIUS && sample_x<0; ++px) {
    for (int py=0; py<WINDOW_RADIUS; ++py) {
      int x = radius-px*16-1, dy = radius-py*16-1;
      if (x*x+dy*dy > outer*outer) continue;
      memset(hits,0,sizeof hits);
      total = 0;
      for (int row=0; row<8; ++row) for (int col=0; col<8; ++col) {
        int dx = x-2*col, d = dy-2*row;
        if (dx*dx+d*d > radius*radius) continue;
        ++hits[(row/4)*2+col/4];
        ++total;
      }
      if (total && total < 64) { sample_x = px; sample_y = py; break; }
    }
  }
  assert(sample_x >= 0 && total > 0 && total < 64);
  const unsigned border = theme_resolve(LINE), title = theme_resolve(NAV);
  const struct EdgePixel *edge = linux_edge_at(p->x+sample_x,y+sample_y);
  assert(edge && linux_display_pixel(p->x+sample_x,y+sample_y) == frame_mix(border,title,total,64));
  uint32_t samples[4];
  linux_edge_colors(edge, samples);
  for (unsigned i = 0; i < 4; ++i) assert(samples[i] == frame_mix(border,title,hits[i],16));
  assert(linux_display_pixel(p->x+p->w-sample_x-1,y+sample_y) == edge->expected);

  /* 四側只保留一像素外框，底部外側應能直接看到桌面。 */
  assert(linux_display_pixel(p->x + p->w / 2, y - 1) == border);
  assert(linux_display_pixel(p->x + p->w / 2, y + p->h) == border);
  assert(linux_display_pixel(p->x + p->w / 2, y + p->h + 1) == background);
  assert(linux_display_pixel(p->x - 1, y + p->h / 2) == border);
  assert(linux_display_pixel(p->x + p->w, y + p->h / 2) == border);

  occlusion_begin(canvas, WIDTH, HEIGHT);
  rect(0, 0, WIDTH, BODY, background);
  draw_frame_surface(p, NAV, true, false);
  const int center_x = p->x + p->w / 2;
  const int middle_y = y + WINDOW_TITLE_DIVIDER / 2;
  assert(linux_display_pixel(center_x,y-1) == border);
  assert(linux_display_pixel(p->x-1,middle_y) == border);
  assert(linux_display_pixel(p->x+p->w,middle_y) == border);
  assert(linux_display_pixel(center_x,y+WINDOW_TITLE_DIVIDER) == border);
  bool glass = theme_effect(THEME_GLASS);
  unsigned expected = frame_mix(background,title,glass ? 150 : 189,255);
  if (glass && theme_drawing() == THEME_CLASSIC) {
    uint32_t seed = (uint32_t)center_x*0x85ebca6bu ^ (uint32_t)(middle_y-LINUX_STATUS_HEIGHT)*0xc2b2ae35u;
    unsigned grain = (seed ^ (seed >> 16)) & 3;
    if (grain != 1) expected = frame_mix(expected,grain == 0 ? 0 : 0xffffff,3,255);
  }
  assert(linux_display_pixel(center_x,middle_y) == expected);
  window_close(WIN_MONITOR);
  puts("視窗四側描邊、實色圓角的子像素取樣與半透明標題列通過。");
}

static void key(unsigned scan) {
  on_key(scan,true);
  on_key(scan,false);
}

static void tap(int x,int y) {
  y += LINUX_STATUS_HEIGHT;
  linux_pointer(x,y,false,true);
  linux_pointer(x,y,true,true);
  linux_pointer(x,y,false,true);
}

static void pointer(int x,int y,bool down,bool mouse) {
  linux_pointer(x,y+LINUX_STATUS_HEIGHT,down,mouse);
}

static void verify_traditional_desktop(void) {
  on_frame('@',"advanced");
  assert(desktop_agent() && desktop_clipboard_editor());
  strcpy(desktop_clipboard_editor(),"Agent 草稿");
  windows_desktop_toggle();
  assert(windows_desktop_showing());
  on_frame('@',"desktop");
  assert(desktop_mode() == HOME_DESKTOP && !windows_desktop_showing());
  assert(!desktop_clipboard_editor());

  occlusion_begin(canvas,WIDTH,HEIGHT);
  occlusion_draw_scene();
  struct Scene scene = desktop_scene(WIDTH,BODY);
  struct ControlRect tile = shortcut_box(&scene,0);
  assert(tile.w && linux_display_pixel(tile.x+tile.w/2,tile.y+9+LINUX_STATUS_HEIGHT) != 0);
  tap(tile.x+tile.w/2,tile.y+20);
  assert(window_focus() == WIN_NONE);
  tap(tile.x+tile.w/2,tile.y+20);
  assert(window_focus() == WIN_FILES && desktop_mode() == HOME_DESKTOP);
  window_close(WIN_FILES);

  struct ControlRect apps = shortcut_box(&scene,1);
  pointer(apps.x+apps.w/2,apps.y+20,true,false);
  pointer(apps.x+apps.w/2,apps.y+20,false,false);
  assert(window_focus() == WIN_APPS && !desktop_agent());
  window_close(WIN_APPS);
  on_key(KEY_LEFT_SHIFT,true);
  key(KEY_TAB);
  on_key(KEY_LEFT_SHIFT,false);
  key(KEY_ENTER);
  assert(window_focus() == WIN_FILES);
  window_close(WIN_FILES);

  pointer(WIDTH-165,BODY-160,false,true);
  linux_pointer_context();
  assert(linux_context_menu_active());
  key(KEY_DOWN);
  key(KEY_DOWN);
  key(KEY_ENTER);
  assert(window_focus() == WIN_DISPLAY && linux_wallpaper_settings_visible());
  window_close(WIN_DISPLAY);
  on_frame('@',"simple");
  assert(desktop_simple() && !desktop_clipboard_editor());
  on_frame('@',"advanced");
  assert(desktop_agent() && !strcmp(desktop_clipboard_editor(),"Agent 草稿"));
  *desktop_clipboard_editor() = 0;
  puts("三種模式、桌面快捷方式、觸控鍵盤與桌布選單通過。");
}

static void desktop_folder_step(bool active) {
  struct pollfd waiters[DESKTOP_FOLDER_WAITERS];
  uint64_t now = hal.millis();
  desktop_folder_prepare(active,now,waiters);
  int ready = poll(waiters,DESKTOP_FOLDER_WAITERS,(int)desktop_folder_wait(now,30));
  desktop_folder_poll(ready > 0 ? waiters : NULL,hal.millis());
}

static void verify_desktop_folder(const char *path) {
  on_frame('@',"desktop");
  uint64_t deadline = hal.millis()+5000;
  while (!desktop_folder_available() && hal.millis() < deadline) desktop_folder_step(true);
  assert(desktop_folder_available() && !desktop_folder_count() && access(path,F_OK));
  pointer(WIDTH-215,BODY-200,false,true);
  linux_pointer_context();
  assert(linux_context_menu_active());
  key(KEY_DOWN);
  key(KEY_DOWN);
  key(KEY_ENTER);
  deadline = hal.millis()+5000;
  while (window_focus() != WIN_FILES && hal.millis() < deadline) desktop_folder_step(true);
  struct stat st;
  assert(!stat(path,&st) && S_ISDIR(st.st_mode));
  const struct passwd *desktop_user = getpwnam("agenticos");
  assert(desktop_user && st.st_uid == desktop_user->pw_uid);
  assert(window_focus() == WIN_FILES);
  window_close(WIN_FILES);

  char report[PATH_MAX], directory[PATH_MAX], moved[PATH_MAX], hidden[PATH_MAX];
  assert(snprintf(report,sizeof report,"%s/01-工作摘要.txt",path) < (int)sizeof report);
  assert(snprintf(directory,sizeof directory,"%s/02-素材",path) < (int)sizeof directory);
  assert(snprintf(moved,sizeof moved,"%s/03-待辦.txt",path) < (int)sizeof moved);
  assert(snprintf(hidden,sizeof hidden,"%s/.隱藏",path) < (int)sizeof hidden);
  FILE *file = fopen(report,"w");
  assert(file && fputs("AgenticOS\n",file) >= 0 && !fclose(file));
  assert(!mkdir(directory,0755));
  assert(!mkdir(hidden,0755));
  deadline = hal.millis()+5000;
  while (desktop_folder_count() != 2 && hal.millis() < deadline) desktop_folder_step(true);
  assert(desktop_folder_count() == 2 && desktop_folder_item(0)->kind == 'f');
  assert(!strcmp(desktop_folder_item(0)->label,"01-工作摘要.txt"));
  assert(desktop_folder_item(1)->kind == 'd');

  draw(HEIGHT,getenv("AOS_DESKTOP_FOLDER_SCREENSHOT"));
  struct Scene grid = desktop_scene(WIDTH,BODY);
  struct ControlRect tile = shortcut_box(&grid,BUILTIN_COUNT+1);
  assert(tile.w > 0 && grid.count == BUILTIN_COUNT+2);
  tap(tile.x+tile.w/2,tile.y+18);
  assert(window_focus() == WIN_NONE);
  tap(tile.x+tile.w/2,tile.y+18);
  assert(window_focus() == WIN_FILES);
  window_close(WIN_FILES);

  assert(!rename(report,moved) && !rmdir(directory));
  deadline = hal.millis()+5000;
  while (desktop_folder_count() != 1 && hal.millis() < deadline) desktop_folder_step(true);
  assert(desktop_folder_count() == 1 && !strcmp(desktop_folder_item(0)->label,"03-待辦.txt"));
  on_frame('@',"advanced");
  desktop_folder_step(false);
  assert(!desktop_folder_available() && !desktop_folder_count() && desktop_agent());
  puts("桌面資料夾的建立、圖示開啟、即時更名與刪除均通過。");
}

static void verify_compact_switch(void) {
  struct ControlRect input = {70,56,46,36};
  int left = input.x+input.w-CONTROL_SWITCH_WIDTH;
  int top = LINUX_STATUS_HEIGHT+input.y+(input.h-CONTROL_SWITCH_HEIGHT)/2;
  for (int on=0;on<=1;++on) {
    occlusion_begin(canvas,WIDTH,HEIGHT);
    control_switch(input,on,false);
    occlusion_finish(pixels);
    int min_x=WIDTH, min_y=HEIGHT, max_x=-1, max_y=-1;
    for (int y=top-4;y<top+24;++y) {
      for (int x=left-4;x<left+40;++x) {
        if ((pixels[y*WIDTH+x]&0xffffff)==theme_resolve(NAV)) continue;
        if (x<min_x) min_x=x;
        if (x>max_x) max_x=x;
        if (y<min_y) min_y=y;
        if (y>max_y) max_y=y;
      }
    }
    assert(min_x==left && max_x==left+CONTROL_SWITCH_WIDTH-1 &&
           min_y==top && max_y==top+CONTROL_SWITCH_HEIGHT-1);
    int thumb_center = CONTROL_SWITCH_HEIGHT/2;
    int thumb_x = on ? CONTROL_SWITCH_WIDTH-thumb_center : thumb_center;
    assert((pixels[(top+thumb_center)*WIDTH+left+thumb_x]&0xffffff)==0xffffff);
  }
  linux_wifi_open();
  occlusion_draw_scene();
  struct ControlRect entry = occlusion_hint_box(WIN_WIFI,T_firewall_title);
  assert(entry.w==CONTROL_QUICK_WIDTH && entry.h==CONTROL_QUICK_HEIGHT);
  tap(entry.x+entry.w/2,entry.y+entry.h/2);
  occlusion_draw_scene();
  assert(occlusion_hint_box(WIN_WIFI,T_back).w==CONTROL_QUICK_WIDTH);
  key(KEY_ESCAPE);
  occlusion_draw_scene();
  assert(occlusion_hint_box(WIN_WIFI,T_firewall_title).w==CONTROL_QUICK_WIDTH);
  key(KEY_ENTER);
  occlusion_draw_scene();
  assert(occlusion_hint_box(WIN_WIFI,T_back).w==CONTROL_QUICK_WIDTH);
  window_close(WIN_WIFI);
  puts("Switch 實際繪圖尺寸、滑塊位置與防火牆頁的滑鼠和鍵盤操作通過。");
}

static void firewall_pump(void) {
  linux_status_poll();
  usleep(10000);
}

static bool firewall_config_has(const char *value) {
  char data[2048];
  FILE *file = fopen("/etc/agenticos/firewall.json","r");
  if (!file) return false;
  size_t count=fread(data,1,sizeof data-1,file);
  assert(!fclose(file));
  data[count] = 0;
  return strstr(data,value)!=NULL;
}

static void firewall_tap_hint(unsigned label) {
  occlusion_draw_scene();
  struct ControlRect hit = occlusion_hint_box(WIN_WIFI,label);
  if (!hit.w || !hit.h) fprintf(stderr,"缺少防火牆提示 %u。\n",label);
  assert(hit.w>0 && hit.h>0);
  tap(hit.x+hit.w/2,hit.y+hit.h/2);
}

static void firewall_wait_hint(unsigned label) {
  for (int i=0;i<250;++i) {
    firewall_pump();
    occlusion_draw_scene();
    if (occlusion_hint_box(WIN_WIFI,label).w>0) return;
  }
  fprintf(stderr,"等待防火牆提示 %u 逾時。\n",label);
  assert(!"防火牆未切換至預期頁面");
}

static void firewall_wait_field(const char *value) {
  for (int i=0;i<250;++i) {
    const char *field = firewall_view_editor();
    if (field && !strcmp(field,value)) return;
    firewall_pump();
  }
  const char *actual = firewall_view_editor();
  fprintf(stderr,"防火牆欄位預期「%s」，目前%s「%s」。\n",
          value,actual ? "顯示" : "無法讀取",actual ? actual : "");
  assert(!"防火牆欄位未顯示預期文字");
}

static void firewall_paste_keys(const char *text) {
  clipboard_copy(text);
  on_key(KEY_LEFT_CTRL,true);
  key(KEY_PASTE);
  on_key(KEY_LEFT_CTRL,false);
}

static void verify_firewall_editor(void) {
  const char *engine = getenv("AOS_FIREWALL_EDITOR_LIVE");
  const char *kernel_rule = !engine ? NULL : !strcmp(engine,"nftables") ?
    "nft list chain inet agenticos_firewall input | grep -q 'iifname \"eth0\" ip6 saddr 2001:db8::/64 udp dport 5353-5355 accept'" :
    "ip6tables-legacy -C AOS_FIREWALL_INPUT -i eth0 -s 2001:db8::/64 -p udp --dport 5353:5355 -m comment --comment manual -j RETURN";
  assert(access("/.dockerenv",F_OK)==0 && firewall_config_has("\"port\":8443"));
  assert(firewall_config_has(engine ? "\"enabled\":true" : "\"enabled\":false"));
  linux_wifi_open();
  firewall_tap_hint(T_firewall_title);

  firewall_wait_hint(T_firewall_service_policies);
  firewall_tap_hint(T_firewall_service_policies);
  key(KEY_TAB); // 由 IPMI 移到 Redfish。
  key(KEY_SPACE);
  firewall_wait_hint(T_firewall_resume_rule);
  assert(firewall_config_has("\"paused_services\":[\"redfish\"]"));
  key(KEY_SPACE);
  for (int i=0;i<250;++i) {
    firewall_pump();
    occlusion_draw_scene();
    if (!occlusion_hint_box(WIN_WIFI,T_firewall_resume_rule).w) break;
  }
  assert(!firewall_config_has("\"paused_services\""));
  key(KEY_ESCAPE);

  // 編輯原本不限來源的規則，儲存後只保留規範化的 IPv4 網段。
  firewall_wait_hint(T_firewall_edit);
  firewall_tap_hint(T_firewall_edit);
  firewall_wait_field("8443");
  key(KEY_ENTER);
  firewall_wait_field("");
  firewall_paste_keys("192.0.2.9/24");
  firewall_tap_hint(T_settings_port_save);
  firewall_wait_hint(T_firewall_edit);
  assert(firewall_config_has("\"protocol\":\"tcp\",\"port\":8443,\"source\":{\"address\":\"192.0.2.0\",\"prefix\":24}"));
  assert(!firewall_config_has("\"source\":null"));
  firewall_tap_hint(T_firewall_pause_rule);
  firewall_wait_hint(T_firewall_resume_rule);
  assert(firewall_config_has("\"paused_rules\":[{\"protocol\":\"tcp\",\"port\":8443"));
  key(KEY_SPACE);
  firewall_wait_hint(T_firewall_pause_rule);
  assert(!firewall_config_has("\"paused_rules\""));

  for (int i=0;i<250 && !firewall_view_editor();++i) {
    firewall_pump();
    firewall_tap_hint(T_firewall_add);
  }
  firewall_wait_field("");
  key(KEY_0);
  firewall_wait_field("0");
  firewall_tap_hint(T_settings_port_save);
  firewall_wait_field("0");
  assert(!firewall_config_has("\"port\":0"));
  key(KEY_BACKSPACE);
  on_key(KEY_LEFT_SHIFT,true);
  key(KEY_TAB);
  on_key(KEY_LEFT_SHIFT,false);
  key(KEY_SPACE); // 選擇 UDP。
  key(KEY_TAB);
  assert(firewall_view_input_label()==T_firewall_rule_ports);
  firewall_paste_keys("5355:5353");
  firewall_tap_hint(T_settings_port_save);
  firewall_wait_field("5355:5353");
  assert(!firewall_config_has("\"port\":5355"));
  for (size_t i=0;i<strlen("5355:5353");++i) key(KEY_BACKSPACE);
  firewall_paste_keys("5353:5355");
  firewall_wait_field("5353:5355");
  key(KEY_ENTER);
  firewall_paste_keys("2001:db8::cafe/129");
  firewall_tap_hint(T_settings_port_save);
  firewall_wait_field("2001:db8::cafe/129");
  assert(!firewall_config_has("\"port\":5353"));
  for (size_t i=0;i<strlen("2001:db8::cafe/129");++i) key(KEY_BACKSPACE);
  firewall_paste_keys("來源位址");
  firewall_tap_hint(T_settings_port_save);
  assert(!firewall_config_has("\"port\":5353")); // 不接受貼上失敗後的不限來源。
  key(KEY_BACKSPACE);
  firewall_paste_keys("2001:db8::cafe/64");
  firewall_wait_field("2001:db8::cafe/64");
  key(KEY_TAB);
  assert(firewall_view_input_label()==T_firewall_rule_interface);
  firewall_paste_keys("eth+");
  firewall_tap_hint(T_settings_port_save);
  firewall_wait_field("");
  assert(!firewall_config_has("\"port\":5353"));
  firewall_paste_keys("eth0");
  firewall_wait_field("eth0");
  firewall_tap_hint(T_settings_port_save);
  for (int i=0;i<250 && !firewall_config_has("\"port\":5353");++i) firewall_pump();
  assert(firewall_config_has("\"protocol\":\"udp\",\"port\":5353,\"port_end\":5355,\"source\":{\"address\":\"2001:db8::\",\"prefix\":64}"));
  assert(firewall_config_has("\"interface\":\"eth0\""));
  if (kernel_rule) assert(system(kernel_rule)==0);
  firewall_wait_hint(T_firewall_remove);

  // 操作第二筆規則。取消不會改變設定，再確認後只移除選取的 UDP 規則。
  key(KEY_TAB);
  key(KEY_TAB);
  key(KEY_DOWN);
  key(KEY_DELETE);
  key(KEY_ENTER);
  assert(firewall_config_has("\"port\":5353"));
  if (kernel_rule) assert(system(kernel_rule)==0);
  key(KEY_DELETE);
  key(KEY_TAB);
  key(KEY_ENTER);
  for (int i=0;i<250 && firewall_config_has("\"port\":5353");++i) firewall_pump();
  assert(!firewall_config_has("\"port\":5353") && firewall_config_has("\"port\":8443"));
  assert(firewall_config_has(engine ? "\"enabled\":true" : "\"enabled\":false"));
  if (kernel_rule) assert(system(kernel_rule)!=0);

  window_close(WIN_WIFI);
  puts("防火牆桌面新增、編輯、暫停、恢復、輸入驗證、取消與移除規則均與 CLI 設定一致。");
}

static bool wait_viewer_color(struct RemoteViewer *viewer,int x,int y,uint32_t color,unsigned tolerance) {
  for (unsigned i=0;i<230 && remote_viewer_fd(viewer)>=0;++i) {
    struct pollfd state={remote_viewer_fd(viewer),POLLIN,0};
    int ready=poll(&state,1,120);
    remote_viewer_poll(viewer,ready>0 ? state.revents : 0,true);
    draw(HEIGHT,NULL);
    uint32_t pixel=pixels[(y+LINUX_STATUS_HEIGHT)*WIDTH+x];
    bool same=true;
    for (unsigned shift=0;shift<24;shift+=8) {
      int received=(int)((pixel>>shift)&255), expected=(int)((color>>shift)&255);
      if ((unsigned)abs(received-expected)>tolerance) same=false;
    }
    if (same) return true;
  }
  return false;
}

static void verify_remote_viewer(bool yourdesk) {
  const char *server=getenv(yourdesk ? "AOS_YOURDESK_UI_SMOKE" : "AOS_VNC_VIEWER_UI_SMOKE");
  const char *password=getenv(yourdesk ? "AOS_YOURDESK_TEST_PASSWORD" : "AOS_VNC_VIEWER_TEST_PASSWORD");
  const enum WinId id=yourdesk ? WIN_YOURDESK : WIN_VNC_VIEWER;
  const enum WinId other=yourdesk ? WIN_VNC_VIEWER : WIN_YOURDESK;
  const struct Window *window=window_get(id);
  struct RemoteViewer *viewer=remote_viewer(id);
  on_frame(yourdesk ? YOURDESK_FRAME : VNC_VIEWER_FRAME,"");
  assert(window_focus()==id && !vnc_share_sharing());
  assert(!window_get(WIN_VNC_SHARE)->open && !window_get(other)->open);
  for (const char *p=server;*p;++p) remote_viewer_character(viewer,*p);
  if (password) {
    key(yourdesk?KEY_ENTER:KEY_TAB);
    for (const char *p=password;*p;++p) remote_viewer_character(viewer,*p);
    assert(!remote_viewer_copy_text(viewer));
  }
  key(KEY_ENTER);
  assert(remote_viewer_fd(viewer)>=0);
  const int x=window->x+window->w/2, y=window->y+window->h/2+22;
  assert(wait_viewer_color(viewer,x,y,0x285a82,yourdesk ? 3 : 0));
  assert(window_focus()==id && !vnc_share_sharing());
  tap(x,y);
  linux_pointer_context();
  linux_pointer_wheel(-LINUX_WHEEL_LINES);
  linux_pointer_wheel(LINUX_WHEEL_LINES);
  key(KEY_A);
  assert(wait_viewer_color(viewer,x,y,0x348048,yourdesk ? 3 : 0));
  on_frame(yourdesk ? VNC_VIEWER_FRAME : YOURDESK_FRAME,"");
  assert(window_focus()==other && remote_viewer_fd(viewer)>=0);
  assert(remote_viewer_fd(remote_viewer(other))<0);
  window_close(other);
  window_close(id);
  assert(remote_viewer_fd(viewer)<0);
  for (unsigned i=0;i<160 && remote_viewer_reaping(viewer);++i) {
    usleep(10000);
    remote_viewer_poll(viewer,0,true);
  }
  assert(!remote_viewer_reaping(viewer));
  printf("%s 正常顯示遠端畫面、接受輸入，另一個遠端桌面及共享入口維持獨立。\n",yourdesk ? "YourDesk" : "VNC Viewer");
}

#ifdef AOS_TEST_YOURDESK_HOST
bool test_platform_shared_frame_size(unsigned *width,unsigned *height);
bool test_platform_read_shared_panel(void (*read_panel)(const struct BootPanel *,void *),void *context);
static bool fixture_active, fixture_changed;
bool linux_shared_frame_size(unsigned *width,unsigned *height) {
  if (!fixture_active) return test_platform_shared_frame_size(width,height);
  *width = WIDTH;
  *height = HEIGHT;
  return true;
}
bool linux_read_shared_panel(void (*read_panel)(const struct BootPanel *,void *),void *context) {
  if (!fixture_active) return test_platform_read_shared_panel(read_panel,context);
  uint32_t *pixels=malloc((size_t)WIDTH*HEIGHT*sizeof *pixels);
  assert(pixels);
  const uint32_t color = fixture_changed ? 0x348048 : 0x285a82;
  for (size_t i=0,n=(size_t)WIDTH*HEIGHT;i<n;++i) pixels[i] = color;
  const struct BootPanel panel = {(uint8_t *)pixels,WIDTH*sizeof *pixels,WIDTH,HEIGHT,4,0,
                                  {16,8},{8,8},{0,8},{0,0},NULL};
  read_panel(&panel,context);
  free(pixels);
  return true;
}
static void verify_yourdesk_host(void) {
  fixture_active=true;
  const char *client=getenv("AOS_YOURDESK_HOST_UI_SMOKE");
  on_frame(YOURDESK_FRAME,"");
  draw(HEIGHT,NULL);
  const struct Window *viewer=window_get(WIN_YOURDESK);
  tap(viewer->x+2+28,viewer->y+36+68);
  assert(window_focus()==WIN_YOURDESK_HOST && !yourdesk_host_sharing());
  draw(HEIGHT,NULL);
  const struct Window *window=window_get(WIN_YOURDESK_HOST);
  for (unsigned i=0;i<1000 && yourdesk_host_reaping();++i) { yourdesk_host_poll(0,true); usleep(5000); }
  assert(!pairing.failed && !pairing.pid);
  yourdesk_host_tap(44,96,window->w-4,window->h-40);
  // 只在隔離帳號建立測試密碼，保留既有設定。
  assert(!pairing.saved && !yourdesk_host_enabled());
  const char fixture_password[]="YourDeskFixtureKeyOnly99";
  assert(sizeof fixture_password==25);
  memcpy(pairing.draft,fixture_password,sizeof fixture_password);
  save_password();
  for (unsigned i=0;i<1000 && yourdesk_host_reaping();++i) { yourdesk_host_poll(0,true); usleep(5000); }
  assert(pairing.saved);
  // 本測試驗證 IP 直連，介面預設使用裝置 ID。
  if (host.by_id) yourdesk_host_tap(yd_side(window->w-4)+48,74,window->w-4,window->h-40);
  tap(window->x+2+window->w-4-88,window->y+36+74);
  assert(pairing.pending);
  for (unsigned i=0;i<1000 && pairing.pending;++i) { yourdesk_host_poll(0,true); usleep(5000); }
  assert(yourdesk_host_sharing() && !vnc_share_sharing());
  assert(yourdesk_host_enabled() && pairing.saved);
  assert(remote_viewer_fd(remote_viewer(WIN_YOURDESK))<0);
  const int indicator=first_indicator(WIDTH)-indicator_pitch(WIDTH)/2;
  struct ControlRect hint;
  assert(shell_bar_hint(indicator,WIDTH,&hint)==T_yourdesk_host_title);
  int pipefd[2];
  assert(!pipe(pipefd));
  pid_t child=fork();
  assert(child>=0);
  if (child==0) {
    close(pipefd[1]);
    if (dup2(pipefd[0],STDIN_FILENO)<0) _exit(126);
    close(pipefd[0]);
    execl(client,client,(char *)NULL);
    _exit(127);
  }
  close(pipefd[0]);
  assert(write(pipefd[1],fixture_password,sizeof fixture_password)==sizeof fixture_password);
  close(pipefd[1]);
  int status=0;
  bool client_done=false;
  for (unsigned n=0;n<1200 && yourdesk_host_sharing();++n) {
    struct pollfd state=yourdesk_host_waiter();
    int ready=poll(&state,1,25);
    yourdesk_host_poll(ready>0 ? state.revents : 0,true);
    if (!fixture_changed && screen_share_key_held(KEY_A) && (host.stream.buttons&1u)) {
      char text[CLIPBOARD_CAPACITY];
      assert(clipboard_paste(text) && !strcmp(text,"原生端🍎"));
      assert(clipboard_copy("桌面端🖥"));
      fixture_changed=true;
      yourdesk_host_presented(&(struct DamageRegions){.count=1,.areas={{16,24,12,12}}});
    }
    if (!client_done) {
      client_done=waitpid(child,&status,WNOHANG)==child;
      if (client_done && (!WIFEXITED(status) || WEXITSTATUS(status)!=0)) {
        fprintf(stderr,"YourDesk 分享測試失敗：已連線=%d、擷取尺寸=%ux%u、收到遠端輸入=%d\n",
                host.stream.connected,host.stream.width,host.stream.height,fixture_changed);
        break;
      }
    }
    if (client_done && !host.stream.connected) break;
  }
  assert(client_done && WIFEXITED(status) && WEXITSTATUS(status)==0);
  assert(fixture_changed && !screen_share_key_held(KEY_A) && host.stream.buttons==0);
  assert(yourdesk_host_sharing() && !host.stream.connected);
  window_close(WIN_YOURDESK_HOST);
  assert(yourdesk_host_sharing());
  yourdesk_host_open();
  toggle();
  assert(!yourdesk_host_sharing() && !yourdesk_host_enabled());
  settings_start("--clear-password",false);
  for (unsigned i=0;i<160 && yourdesk_host_reaping();++i) {
    usleep(10000);
    yourdesk_host_poll(0,true);
  }
  assert(!yourdesk_host_reaping());
  puts("YourDesk 被控端透過本機原生視窗完成連線、輸入、局部擷取、斷線釋放與停止共享。");
}
#endif

static void grab_title(const struct Window *p,bool mouse) {
  pointer(p->x+35,p->y+16,false,mouse);
  pointer(p->x+35,p->y+16,true,mouse);
}

static void arrange_key(unsigned scan) {
  on_key(KEY_RIGHT_CTRL,true);
  on_key(KEY_RIGHT_SUPER,true);
  key(scan);
  on_key(KEY_RIGHT_SUPER,false);
  on_key(KEY_RIGHT_CTRL,false);
}

static void adjust_shortcut(unsigned scan) {
  on_key(KEY_RIGHT_ALT,true);
  key(scan);
  on_key(KEY_RIGHT_ALT,false);
  assert(windows_adjusting());
}

static void verify_keyboard_adjustment(void) {
  window_open(WIN_TERMINAL);
  struct DockWorkspace area = shell_dock_workspace(WIDTH,BODY);
  set_window_bounds(&windows[WIN_TERMINAL],(struct RectBounds){
    area.x+46,area.y+50,area.x+566,area.y+395
  });
  const struct Window *terminal = window_get(WIN_TERMINAL);
  struct Window original = *terminal;
  adjust_shortcut(KEY_F7);
  assert(adjust.window == WIN_TERMINAL && !adjust.resize);
  key(KEY_RIGHT);
  on_key(KEY_LEFT_SHIFT,true);
  key(KEY_DOWN);
  on_key(KEY_LEFT_SHIFT,false);
  assert(adjust.preview.left == original.x+16 && adjust.preview.top == original.y+1);
  assert(terminal->x == original.x && terminal->y == original.y && terminal->w == original.w);
  key(KEY_F4);
  assert(window_focus() == WIN_TERMINAL && !window_get(WIN_ACCOUNT)->open);
  draw(HEIGHT,getenv("AOS_WINDOW_MOVE_SCREENSHOT"));
  assert(pixels[(adjust.preview.top+LINUX_STATUS_HEIGHT)*WIDTH+adjust.preview.left] == theme_resolve(ACCENT));
  key(KEY_ENTER);
  assert(!windows_adjusting() && terminal->x == original.x+16 && terminal->y == original.y+1);

  original = *terminal;
  arrange_key(KEY_LEFT);
  assert(terminal->placement == WINDOW_LEFT);
  struct Window tiled = *terminal;
  adjust_shortcut(KEY_F8);
  assert(adjust.resize && adjust.preview.left == original.x);
  key(KEY_LEFT);
  key(KEY_UP);
  assert(adjust.edges == (EDGE_LEFT|EDGE_TOP) && adjust.preview.left == original.x-16);
  key(KEY_ESCAPE);
  assert(!windows_adjusting() && terminal->placement == tiled.placement && terminal->x == tiled.x &&
         terminal->w == tiled.w && terminal->old_x == original.x && terminal->old_w == original.w);
  arrange_key(KEY_DOWN);

  pointer(terminal->x+36,terminal->y+17,false,true);
  linux_pointer_context();
  draw(HEIGHT,getenv("AOS_WINDOW_TITLE_MENU_SCREENSHOT"));
  key(KEY_DOWN);
  key(KEY_DOWN);
  on_key(KEY_ENTER,true);
  on_key(KEY_ENTER,true);
  on_key(KEY_ENTER,false);
  assert(windows_adjusting() && adjust.resize);
  key(KEY_RIGHT);
  key(KEY_UP);
  assert(adjust.edges == (EDGE_RIGHT|EDGE_TOP) && adjust.preview.right == original.x+original.w+16 &&
         adjust.preview.top == original.y-16 && adjust.preview.bottom == original.y+original.h);
  draw(HEIGHT,getenv("AOS_WINDOW_RESIZE_SCREENSHOT"));
  key(KEY_KP_ENTER);
  assert(!windows_adjusting() && terminal->x == original.x && terminal->y == original.y-16 &&
         terminal->w == original.w+16 && terminal->h == original.h+16);

  adjust_shortcut(KEY_F8);
  key(KEY_RIGHT);
  for (int i = 0; i < 100; ++i) key(KEY_LEFT);
  assert(adjust.preview.right-adjust.preview.left == terminal->min_w);
  key(KEY_ESCAPE);
  adjust_shortcut(KEY_F7);
  tap(terminal->x+terminal->w-54,terminal->y+16);
  assert(!windows_adjusting() && !terminal->minimized);

  adjust_shortcut(KEY_F7);
  key(KEY_LEFT);
  windows_size(1280,BODY);
  assert(!windows_adjusting() && terminal->x == original.x);
  windows_size(WIDTH,BODY);
  adjust_shortcut(KEY_F8);
  window_open(WIN_TIME);
  assert(!windows_adjusting() && window_focus() == WIN_TIME);
  const struct Window *clock = window_get(WIN_TIME);
  pointer(clock->x+34,clock->y+16,false,true);
  linux_pointer_context();
  for (int i = 0; i < 4; ++i) key(KEY_DOWN);
  key(KEY_ENTER);
  assert(clock->minimized && window_focus() == WIN_TERMINAL);
  window_close(WIN_TIME);
  window_close(WIN_TERMINAL);
}

static void verify_snap(void) {
  window_open(WIN_TERMINAL);
  assert(window_place(WIN_TERMINAL,WINDOW_FLOATING));
  struct DockWorkspace area = shell_dock_workspace(WIDTH,BODY);
  int half_width = area.w/2-6;
  const struct Window *left = window_get(WIN_TERMINAL);
  struct Window original = *left;
  grab_title(left,true);
  pointer(1,220,true,true);
  assert(left->placement == WINDOW_FLOATING && snap_preview == WINDOW_LEFT);
  draw(HEIGHT,getenv("AOS_WINDOW_SNAP_PREVIEW"));
  assert(pixels[(220+LINUX_STATUS_HEIGHT)*WIDTH+area.x+3] == theme_resolve(ACCENT));
  pointer(1,220,false,true);
  assert(left->placement == WINDOW_LEFT && left->x == area.x+3 && left->w == half_width);
  assert(left->y+left->h == area.y+area.h-SNAP_BOTTOM_INSET && drag == WIN_NONE);

  window_open(WIN_TIME);
  assert(window_place(WIN_TIME,WINDOW_FLOATING));
  const struct Window *right = window_get(WIN_TIME);
  grab_title(right,false);
  pointer(WIDTH-1,210,true,false);
  assert(snap_preview == WINDOW_RIGHT);
  pointer(WIDTH-1,210,false,false);
  assert(right->placement == WINDOW_RIGHT && right->x == area.x+area.w/2+3);
  assert(left->x+left->w < right->x && left->h == right->h);
  draw(HEIGHT,getenv("AOS_WINDOW_SNAP_SCREENSHOT"));

  /* 鍵盤與按鈕共用原始尺寸，換邊及最大化時保留還原目的地。 */
  tap(left->x+35,left->y+16);
  assert(left->placement == WINDOW_LEFT);
  arrange_key(KEY_RIGHT);
  assert(left->placement == WINDOW_RIGHT);
  arrange_key(KEY_UP);
  assert(left->placement == WINDOW_MAXIMIZED && left->w == area.w-6);
  arrange_key(KEY_DOWN);
  assert(left->placement == WINDOW_FLOATING && left->x == original.x && left->y == original.y &&
         left->w == original.w && left->h == original.h);

  grab_title(left,true);
  pointer(200,-1,true,true);
  assert(snap_preview == WINDOW_MAXIMIZED);
  pointer(200,-1,false,true);
  assert(left->placement == WINDOW_MAXIMIZED);
  grab_title(left,true);
  pointer(1,230,true,true);
  assert(left->w == original.w && snap_preview == WINDOW_LEFT);
  desktop_release_pointer();
  assert(drag == WIN_NONE && snap_preview == WINDOW_FLOATING && left->placement == WINDOW_FLOATING);
  pointer(1,230,false,true);
  original = *left;
  arrange_key(KEY_LEFT);
  tap(left->x+left->w-100,left->y+16);
  assert(left->placement == WINDOW_FLOATING && left->x == original.x && left->y == original.y &&
         left->w == original.w && left->h == original.h);

  arrange_key(KEY_LEFT);
  int edge_x = left->x+left->w-2, edge_y = left->y+160;
  pointer(edge_x,edge_y,true,true);
  pointer(edge_x+26,edge_y,true,true);
  pointer(edge_x+26,edge_y,false,true);
  assert(left->placement == WINDOW_FLOATING && left->w == half_width+26);
  window_close(WIN_TIME);
  window_close(WIN_TERMINAL);

  window_open(WIN_FILES);
  const struct Window *file_window = window_get(WIN_FILES);
  int original_width = file_window->w;
  arrange_key(KEY_LEFT);
  assert(file_window->placement == WINDOW_FLOATING && file_window->w == original_width);
  windows_size(1280,BODY);
  struct DockWorkspace wide = shell_dock_workspace(1280,BODY);
  arrange_key(KEY_LEFT);
  assert(file_window->placement == WINDOW_LEFT && file_window->w == wide.w/2-6);
  windows_size(WIDTH,BODY);
  assert(file_window->placement == WINDOW_FLOATING && file_window->w == original_width);
  window_close(WIN_FILES);
}

static void verify_drag_workspace_change(void) {
  enum DockPosition saved=dock_position;
  dock_position=DOCK_BOTTOM;
  windows_size(1440,960);
  window_open(WIN_TERMINAL);
  struct Window *p=&windows[WIN_TERMINAL];
  assert(window_place(WIN_TERMINAL,WINDOW_FLOATING));
  p->w=640; p->h=420; p->x=220; p->y=160;
  int x=p->x+180, y=p->y+18;
  assert(windows_press(x,y,NULL));
  assert(windows_move(x+40,y+20,true) && windows_translating());
  dock_position=DOCK_RIGHT;
  windows_receive_message(DESKTOP_THEME_CHANGED,0);
  assert(workspace.w<1440 && workspace.h==960);
  assert(windows_translating() && p->x==260 && p->y==180);
  assert(windows_move(x+120,y+35,true) && p->x==340 && p->y==195);
  assert(windows_move(x+120,y+35,false) && !windows_translating());
  char reply[WINDOWS_REPLY_LIMIT];
  assert(windows_can_undo_layout(WIN_TERMINAL));
  assert(windows_request("undo-layout\tterminal",reply,sizeof reply));
  assert(p->x==260 && p->y==180);
  assert(windows_can_redo_layout(WIN_TERMINAL));
  assert(windows_request("redo-layout\tterminal",reply,sizeof reply));
  assert(p->x==340 && p->y==195);

  /* 工作區縮小時仍可拖回來，真實尺寸變動則須放開先前的抓取。 */
  x=p->x+180; y=p->y+18;
  assert(windows_press(x,y,NULL) && windows_move(80,y,true));
  dock_position=DOCK_LEFT;
  windows_size(1440,960);
  assert(windows_translating() && p->x==workspace.x && p->x>0);
  assert(windows_move(x,y,true) && p->x==340 && p->y==195);
  windows_size(1280,800);
  assert(!windows_translating() && !windows_move(x,y,true));

  assert(windows_press(p->x+p->w-2,p->y+p->h-2,NULL));
  assert(window_resizing(WIN_TERMINAL));
  dock_position=DOCK_BOTTOM;
  windows_size(1280,800);
  assert(!window_resizing(WIN_TERMINAL));
  window_close(WIN_TERMINAL);
  dock_position=saved;
  windows_size(WIDTH,BODY);
}

static void verify_workspace_fit(void) {
  enum DockPosition saved = dock_position;
  dock_position = DOCK_BOTTOM;
  windows_size(1280,772);
  window_open(WIN_TERMINAL);
  const struct Window *p = window_get(WIN_TERMINAL);
  assert(window_place(WIN_TERMINAL,WINDOW_MAXIMIZED));
  windows_size(WIDTH,BODY);
  assert(window_place(WIN_TERMINAL,WINDOW_FLOATING));
  for (int side=0; side<DOCK_POSITIONS; ++side) {
    dock_position = (enum DockPosition)side;
    windows_size(WIDTH,BODY);
    struct DockWorkspace area = shell_dock_workspace(WIDTH,BODY);
    assert(p->x >= area.x && p->x+p->w <= area.x+area.w);
    assert(p->y >= area.y && p->y+p->h <= area.y+area.h);
    int x = p->x+p->w-2, y = p->y+p->h-2;
    assert(windows_press(x,y,NULL));
    assert(windows_move(WIDTH-1,BODY-1,false));
    assert(p->x+p->w <= area.x+area.w && p->y+p->h <= area.y+area.h);
  }
  window_close(WIN_TERMINAL);
  dock_position = saved;
  windows_size(WIDTH,BODY);
}

static void verify_corner_tiles(void) {
  /* 四角須容納終端機的最小高度，包含 Dock 與貼齊下緣間距。 */
  draw(CORNER_HEIGHT,NULL);
  window_open(WIN_TERMINAL);
  assert(window_place(WIN_TERMINAL,WINDOW_FLOATING));
  const struct Window *p = window_get(WIN_TERMINAL);
  struct Window original = *p;
  struct DockWorkspace area = shell_dock_workspace(WIDTH,CORNER_BODY);
  int middle_x = area.x+area.w/2, top = area.y+2, bottom = area.y+area.h-SNAP_BOTTOM_INSET;
  int middle_y = top+(bottom-top)/2;
  static const enum WindowPlacement corners[] = {
    WINDOW_TOP_LEFT,WINDOW_TOP_RIGHT,WINDOW_BOTTOM_LEFT,WINDOW_BOTTOM_RIGHT,
  };
  for (int i=0;i<4;i++) {
    bool right = i%2, lower = i>=2;
    bool mouse = i%2;
    int x = right ? WIDTH-1 : 1, y = lower ? CORNER_BODY-1 : 1;
    grab_title(p,mouse);
    pointer(x,y,true,mouse);
    assert(p->placement == WINDOW_FLOATING && snap_preview == corners[i]);
    if (!i) draw(CORNER_HEIGHT,getenv("AOS_WINDOW_CORNER_PREVIEW"));
    pointer(x,y,false,mouse);
    assert(p->placement == corners[i] && drag == WIN_NONE);
    assert(p->x == (right ? middle_x+3 : area.x+3));
    assert(p->x+p->w == (right ? area.x+area.w-3 : middle_x-3));
    assert(p->y == (lower ? middle_y+3 : top) && p->y+p->h == (lower ? bottom : middle_y-3));
    assert(p->old_x == original.x && p->old_y == original.y && p->old_w == original.w && p->old_h == original.h);
  }
  arrange_key(KEY_2);
  assert(p->placement == WINDOW_TOP_RIGHT);
  arrange_key(KEY_3);
  assert(p->placement == WINDOW_BOTTOM_LEFT);
  arrange_key(KEY_DOWN);
  assert(p->placement == WINDOW_FLOATING && p->x == original.x && p->y == original.y &&
         p->w == original.w && p->h == original.h);

  pointer(p->x+35,p->y+16,false,true);
  linux_pointer_context();
  for (int row=0;row<=WINDOW_ACTION_TILE;row++) key(KEY_DOWN);
  key(KEY_RIGHT);
  draw(CORNER_HEIGHT,getenv("AOS_WINDOW_TILE_MENU"));
  for (int row=0;row<6;row++) key(KEY_DOWN);
  key(KEY_ENTER);
  assert(p->placement == WINDOW_BOTTOM_RIGHT);

  enum DockPosition saved = dock_position;
  for (int dock=0;dock<DOCK_POSITIONS;dock++) {
    dock_position = (enum DockPosition)dock;
    windows_size(1280,772);
    area = shell_dock_workspace(1280,772);
    assert(p->placement == WINDOW_BOTTOM_RIGHT);
    assert(p->x == area.x+area.w/2+3 && p->x+p->w == area.x+area.w-3);
    assert(p->y > area.y+area.h/2-40 && p->y+p->h == area.y+area.h-SNAP_BOTTOM_INSET);
  }
  dock_position = saved;
  windows_size(WIDTH,CORNER_BODY);
  arrange_key(KEY_DOWN);
  assert(p->placement == WINDOW_FLOATING && p->w == original.w && p->h == original.h);
  window_close(WIN_TERMINAL);

  window_open(WIN_FILES);
  const struct Window *files = window_get(WIN_FILES);
  assert(!window_can_place(WIN_FILES,WINDOW_TOP_LEFT));
  arrange_key(KEY_1);
  assert(files->placement == WINDOW_FLOATING);
  char reply[WINDOWS_REPLY_LIMIT];
  assert(windows_request("tile\tfiles\ttop-left",reply,sizeof reply) && !strcmp(reply,"E\tsize\n"));
  window_close(WIN_FILES);
  assert(windows_request("geometry\tfiles",reply,sizeof reply) && !strcmp(reply,"E\tclosed\n"));
  draw(HEIGHT,NULL);
}

static void verify_restore_after_reopen(void) {
  char home[] = "/tmp/agenticos-window-restore.XXXXXX";
  const char *old_home = getenv("HOME");
  char *saved_home = old_home ? strdup(old_home) : NULL;
  assert((!old_home || saved_home) && mkdtemp(home) && !setenv("HOME",home,1));
  windows_size(1440,960);
  window_open(WIN_TERMINAL);
  struct Window *p = &windows[WIN_TERMINAL];
  const struct RectBounds original = {140,117,1130,743};
  set_window_bounds(p,original);
  assert(window_place(WIN_TERMINAL,WINDOW_LEFT));
  window_close(WIN_TERMINAL);

  windows_size(WIDTH,BODY);
  window_open(WIN_TERMINAL);
  assert(p->placement == WINDOW_LEFT);
  assert(window_place(WIN_TERMINAL,WINDOW_RIGHT));
  window_close(WIN_TERMINAL);

  windows_size(1440,960);
  window_open(WIN_TERMINAL);
  assert(p->placement == WINDOW_RIGHT);
  char reply[WINDOWS_REPLY_LIMIT];
  assert(windows_request("tile\tterminal\tfloating",reply,sizeof reply));
  assert(p->placement == WINDOW_FLOATING);
  assert(p->x == original.left && p->y == original.top &&
         p->w == original.right-original.left && p->h == original.bottom-original.top);
  window_close(WIN_TERMINAL);
  windows_size(WIDTH,BODY);

  int dir = layout_directory(false);
  assert(dir >= 0 && !unlinkat(dir,"terminal",0) && !close(dir));
  char layout[sizeof home+32];
  snprintf(layout,sizeof layout,"%s/.agenticos-windows",home);
  assert(!rmdir(layout) && !rmdir(home));
  assert(saved_home ? !setenv("HOME",saved_home,1) : !unsetenv("HOME"));
  free(saved_home);
  puts("貼齊視窗在較小工作區重新開啟、換邊並回到大工作區後，保留原始浮動範圍。");
}

static void split_shortcut(unsigned scan,bool fine) {
  on_key(KEY_RIGHT_CTRL,true);
  on_key(KEY_RIGHT_SUPER,true);
  on_key(KEY_LEFT_ALT,true);
  if (fine) on_key(KEY_LEFT_SHIFT,true);
  key(scan);
  if (fine) on_key(KEY_LEFT_SHIFT,false);
  on_key(KEY_LEFT_ALT,false);
  on_key(KEY_RIGHT_SUPER,false);
  on_key(KEY_RIGHT_CTRL,false);
}

static void verify_tile_dividers(void) {
  struct SplitGrip grips[4];
  char response[WINDOWS_REPLY_LIMIT];
  window_open(WIN_TERMINAL);
  arrange_key(KEY_LEFT);
  assert(windows_request("split\tcolumns\t60",response,sizeof response) &&
         !strcmp(response,"E\tadjacent\n"));
  window_open(WIN_TIME);
  arrange_key(KEY_RIGHT);
  assert(split_grips(grips) == 1 && grips[0].axis == SPLIT_COLUMNS);
  const struct Window *left = window_get(WIN_TERMINAL), *right = window_get(WIN_TIME);
  struct RectBounds restore = restore_bounds(left);
  struct ControlRect hit = grips[0].hit;
  int x = split_position(SPLIT_COLUMNS), y = hit.y+hit.h/2;
  int initial_width = left->w, initial_right = right->x;
  pointer(x,y,true,false);
  pointer(x+30,y,true,false);
  assert(windows_splitting() && split_drag.preview == x+30);
  assert(left->w == initial_width && right->x == initial_right);
  draw(HEIGHT,getenv("AOS_WINDOW_SPLIT_PREVIEW"));
  pointer(x+30,y,false,false);
  assert(!windows_splitting() && left->w == initial_width+30 && right->x == initial_right+30);
  assert(left->placement == WINDOW_LEFT && right->placement == WINDOW_RIGHT && window_focus() == WIN_TIME);

  split_shortcut(KEY_LEFT,false);
  split_shortcut(KEY_RIGHT,true);
  assert(split_position(SPLIT_COLUMNS) == x+15);
  int current = split_position(SPLIT_COLUMNS);
  pointer(current,y,true,true);
  pointer(0,y,true,true);
  assert(windows_splitting() && split_drag.preview == split_limits(SPLIT_COLUMNS).first);
  key(KEY_ESCAPE);
  pointer(0,y,false,true);
  assert(!windows_splitting() && split_position(SPLIT_COLUMNS) == current);
  struct SplitRange old = split_area(SPLIT_COLUMNS);
  enum DockPosition dock = dock_position;
  pointer(current,y,true,true);
  pointer(current+10,y,true,true);
  assert(windows_splitting());
  dock_position = DOCK_TOP;
  windows_size(1280,772);
  assert(!windows_splitting());
  struct SplitRange wide = split_area(SPLIT_COLUMNS);
  int scaled = split_position(SPLIT_COLUMNS);
  assert(abs((scaled-wide.first)*(old.last-old.first)-(current-old.first)*(wide.last-wide.first))
         <= old.last-old.first);
  assert(left->x+left->w+SPLIT_GAP == scaled && right->x-SPLIT_GAP == scaled);
  dock_position = dock;
  windows_size(WIDTH,BODY);
  pointer(current,y,false,true);
  assert(split_position(SPLIT_COLUMNS) == current);
  assert(windows_request("split\tcolumns\t100",response,sizeof response));
  assert(!strncmp(response,"s\tcolumns\t",10) && right->w == right->min_w);
  assert(windows_request("split\tcolumns\t50",response,sizeof response) && split_position(SPLIT_COLUMNS) == x);
  arrange_key(KEY_DOWN);
  window_open(WIN_TERMINAL);
  arrange_key(KEY_DOWN);
  struct RectBounds returned = window_bounds(left);
  assert(!memcmp(&returned,&restore,sizeof restore));
  window_close(WIN_TERMINAL);
  window_close(WIN_TIME);

  draw(SPLIT_HEIGHT,NULL);
  static const enum WinId ids[] = {WIN_TERMINAL,WIN_BROWSER,WIN_NOTIFICATIONS,WIN_CONTENT};
  for (int i=0;i<4;i++) {
    window_open(ids[i]);
    assert(window_place(ids[i],(enum WindowPlacement)(WINDOW_TOP_LEFT+i)));
  }
  assert(split_grips(grips) == 4);
  const struct Window *upper = window_get(WIN_BROWSER), *lower = window_get(WIN_CONTENT);
  int before = split_position(SPLIT_ROWS);
  split_shortcut(KEY_DOWN,false);
  int after = split_position(SPLIT_ROWS);
  assert(after > before && upper->y+upper->h == after-SPLIT_GAP && lower->y == after+SPLIT_GAP);
  assert(window_get(WIN_NOTIFICATIONS)->y == lower->y && left->h == upper->h);
  assert(windows_request("split\trows\t50",response,sizeof response) &&
         !strncmp(response,"s\trows\t",7) && split_position(SPLIT_ROWS) == before);

  window_open(WIN_SETTINGS);
  set_window_bounds(&windows[WIN_SETTINGS],(struct RectBounds){x-40,0,x+40,SPLIT_BODY-50});
  assert(!split_available(SPLIT_COLUMNS,WIN_NONE));
  window_close(WIN_SETTINGS);
  for (int i=3;i>=0;i--) window_close(ids[i]);
  assert(split_grips(grips) == 0);
  draw(HEIGHT,NULL);
}

static enum WinId switcher_selection(void) {
  assert(windows_switcher_active());
  return switcher.ids[switcher.selected];
}

static void choose_menu_item(const int *items,int count,int item) {
  key(KEY_HOME);
  for (int i = 0; i < count; ++i) {
    if (items[menu.selection] == item) {
      key(KEY_ENTER);
      return;
    }
    key(KEY_DOWN);
  }
  assert(!"找不到選單項目");
}

static void choose_workspace_item(int item) {
  assert(menu.page == MENU_ROOT);
  choose_menu_item(menu_root,LENGTH(menu_root),MENU_GROUP_BASE+MENU_WORKSPACE);
  assert(menu.page == MENU_WORKSPACE);
  choose_menu_item(menu_workspace,LENGTH(menu_workspace),item);
}

static void show_from_menu(void) {
  linux_status_tap(16,WIDTH);
  choose_workspace_item(MENU_SWITCHER);
  assert(windows_switcher_active() && !switcher.hold_alt);
}

static void desktop_menu_item(void) {
  linux_status_tap(16,WIDTH);
  if (windows_desktop_showing()) draw(HEIGHT,getenv("AOS_RESTORE_WINDOWS_SCREENSHOT"));
  choose_workspace_item(MENU_SHOW_DESKTOP);
}

static void verify_show_desktop(void) {
  assert(windows_desktop_available());
  arrange_key(KEY_D);
  assert(windows_desktop_showing() && window_focus() == WIN_NONE);
  key(KEY_ESCAPE);
  assert(!windows_desktop_showing());
  window_open(WIN_TERMINAL);
  arrange_key(KEY_LEFT);
  const struct Window *terminal = window_get(WIN_TERMINAL);
  struct Window arrangement = *terminal;
  window_open(WIN_TIME);
  const struct Window *clock = window_get(WIN_TIME);
  tap(clock->x+clock->w-56,clock->y+16);
  assert(clock->open && clock->minimized);
  window_open(WIN_SETTINGS);
  const struct Window *settings = window_get(WIN_SETTINGS);
  draw(HEIGHT,NULL);
  size_t sample = (settings->y+LINUX_STATUS_HEIGHT+34)*WIDTH+settings->x+12;
  uint32_t frame_color = pixels[sample];

  on_key(KEY_LEFT_CTRL,true);
  on_key(KEY_RIGHT_SUPER,true);
  on_key(KEY_D,true);
  on_key(KEY_D,true);
  on_key(KEY_RIGHT_SUPER,false);
  on_key(KEY_LEFT_CTRL,false);
  on_key(KEY_D,false);
  assert(windows_desktop_showing() && window_focus() == WIN_NONE);
  assert(settings->open && !settings->minimized && !window_content_visible(WIN_SETTINGS));
  assert(terminal->placement == WINDOW_LEFT && !window_content_visible(WIN_TERMINAL));
  assert(!windows_press(settings->x+settings->w-23,settings->y+16,NULL));
  draw(HEIGHT,getenv("AOS_SHOW_DESKTOP_SCREENSHOT"));
  assert(pixels[sample] != frame_color);

  arrange_key(KEY_D);
  assert(!windows_desktop_showing() && window_focus() == WIN_SETTINGS && window_content_visible(WIN_SETTINGS));
  assert(terminal->x == arrangement.x && terminal->y == arrangement.y &&
         terminal->w == arrangement.w && terminal->h == arrangement.h &&
         terminal->placement == arrangement.placement && clock->minimized);
  draw(HEIGHT,NULL);
  assert(pixels[sample] == frame_color);

  desktop_menu_item();
  assert(windows_desktop_showing() && window_focus() == WIN_NONE);
  desktop_menu_item();
  assert(!windows_desktop_showing() && window_focus() == WIN_SETTINGS);

  arrange_key(KEY_D);
  show_from_menu();
  assert(switcher_selection() == WIN_SETTINGS);
  key(KEY_DOWN);
  assert(switcher_selection() == WIN_TIME);
  key(KEY_ENTER);
  assert(!windows_desktop_showing() && window_focus() == WIN_TIME);
  assert(!clock->minimized && settings->open);

  arrange_key(KEY_D);
  assert(windows_desktop_showing());
  draw(HEIGHT,NULL);
  struct DockLayout layout = dock_layout(WIDTH,BODY);
  int terminal_slot = 0;
  while (terminal_slot < layout.visible && dock[dock_item(layout,terminal_slot)].id != WIN_TERMINAL)
    ++terminal_slot;
  assert(!layout.paged && terminal_slot < layout.visible);
  struct ControlRect cell = dock_cell(layout,terminal_slot);
  tap(cell.x+cell.w/2,cell.y+cell.h/2);
  assert(!windows_desktop_showing() && window_focus() == WIN_TERMINAL && settings->open);

  window_open(WIN_INSTALL);
  arrange_key(KEY_D);
  assert(!windows_desktop_available() && !windows_desktop_showing() && window_focus() == WIN_INSTALL);
  window_close(WIN_INSTALL);
  window_close(WIN_SETTINGS);
  window_close(WIN_TIME);
  window_close(WIN_TERMINAL);
}

static void verify_switcher_pages(void) {
  const enum WinId ids[] = {WIN_TIME,WIN_VOLUME,WIN_DISPLAY,WIN_POWER,WIN_ABOUT,WIN_INPUT,
                            WIN_VOICE,WIN_USAGE,WIN_CONSOLE,WIN_TOOL_LOG,WIN_LANGUAGE,WIN_SETTINGS};
  int count = sizeof ids/sizeof *ids;
  for (int i=0;i<count;++i) {
    assert(switcher_icon(ids[i]) != IC_RESTORE);
    window_open(ids[i]);
  }
  show_from_menu();
  int rows = switcher_layout().list.rows;
  assert(rows == 8 && switcher.count == count);
  key(KEY_PAGEDOWN);
  assert(switcher.selected == rows && switcher.first == count-rows);
  key(KEY_PAGEDOWN);
  assert(switcher.selected == count-1 && switcher.first == count-rows);
  draw(HEIGHT,getenv("AOS_SWITCHER_PAGE_SCREENSHOT"));
  key(KEY_PAGEUP);
  assert(switcher.first == 0 && switcher.selected == count-1-rows);
  key(KEY_PAGEUP);
  assert(switcher.selected == 0);
  key(KEY_END);
  enum WinId wanted = switcher.ids[switcher.first+1];
  key(KEY_2);
  assert(!windows_switcher_active() && window_focus() == wanted);
  on_key(KEY_LEFT_ALT,true);
  key(KEY_TAB);
  key(KEY_KP_8);
  assert(switcher.selected == 7 && window_focus() == wanted);
  key(KEY_KP_5);
  assert(switcher.selected == 4);
  key(KEY_KP_3);
  assert(switcher.selected == 2);
  wanted = switcher_selection();
  on_key(KEY_LEFT_ALT,false);
  assert(!windows_switcher_active() && window_focus() == wanted);
  for (int i=2;i<count;++i) window_close(ids[i]);
  show_from_menu();
  key(KEY_3);
  assert(windows_switcher_active() && switcher.count == 2);
  key(KEY_1);
  assert(!windows_switcher_active());
  window_close(ids[0]);
  window_close(ids[1]);
}

static void verify_keyboard(void) {
  linux_open_panel(WIN_FILES);
  uint64_t deadline = hal.millis()+4000;
  while (files_fd() >= 0 && hal.millis() < deadline) {
    struct pollfd event = {files_fd(),POLLIN,0};
    poll(&event,1,20);
    files_poll();
  }
  assert(files_fd() < 0);
  window_open(WIN_PLANS);
  window_open(WIN_SETTINGS);
  on_key(KEY_LEFT_ALT,true);
  key(KEY_TAB);
  assert(switcher_selection() == WIN_PLANS && window_focus() == WIN_SETTINGS);
  key(KEY_TAB);
  assert(switcher_selection() == WIN_FILES);
  key(KEY_TAB);
  assert(switcher_selection() == WIN_SETTINGS);
  key(KEY_TAB);
  on_key(KEY_LEFT_ALT,false);
  assert(!windows_switcher_active() && window_focus() == WIN_PLANS);

  keyboard_toggle();
  on_key(KEY_RIGHT_ALT,true);
  on_key(KEY_LEFT_SHIFT,true);
  key(KEY_TAB);
  assert(switcher_selection() == WIN_FILES && window_focus() == WIN_PLANS);
  key(KEY_ESCAPE);
  on_key(KEY_LEFT_SHIFT,false);
  on_key(KEY_RIGHT_ALT,false);
  assert(!windows_switcher_active() && window_focus() == WIN_PLANS);
  assert(keyboard_visible());
  keyboard_toggle();

  const struct Window *plan = window_get(WIN_PLANS);
  tap(plan->x+plan->w-56,plan->y+16);
  assert(plan->minimized && window_focus() == WIN_SETTINGS);
  on_key(KEY_LEFT_ALT,true);
  key(KEY_TAB);
  assert(switcher_selection() == WIN_PLANS);
  on_key(KEY_LEFT_ALT,false);
  assert(!plan->minimized && window_focus() == WIN_PLANS);

  on_key(KEY_LEFT_CTRL,true);
  on_key(KEY_LEFT_ALT,true);
  key(KEY_TAB);
  on_key(KEY_LEFT_ALT,false);
  on_key(KEY_LEFT_CTRL,false);
  assert(switcher_selection() == WIN_PLANS);
  key(KEY_DOWN);
  assert(switcher_selection() == WIN_SETTINGS);
  key(KEY_ENTER);
  assert(window_focus() == WIN_SETTINGS && !windows_switcher_active());

  on_key(KEY_LEFT_ALT,true);
  key(KEY_TAB);
  assert(switcher_selection() == WIN_PLANS);
  window_close(WIN_PLANS);
  assert(switcher_selection() == WIN_FILES);
  on_key(KEY_LEFT_ALT,false);
  assert(!plan->open && window_focus() == WIN_FILES);

  on_key(KEY_LEFT_ALT,true);
  key(KEY_TAB);
  assert(switcher_selection() == WIN_SETTINGS);
  linux_reset_input_modifiers();
  key(KEY_TAB);
  assert(!windows_switcher_active() && window_focus() == WIN_FILES);
  on_key(KEY_LEFT_ALT,false);
}

static void verify_touch(void) {
  window_open(WIN_PLANS);
  const struct Window *plan = window_get(WIN_PLANS);
  assert(linux_surface_tap(plan->x+plan->w-56,plan->y+16,WIDTH,BODY) && plan->minimized);
  window_open(WIN_TIME);
  show_from_menu();
  assert(switcher_selection() == WIN_TIME);
  draw(HEIGHT,getenv("AOS_WINDOW_SWITCHER_SCREENSHOT"));
  struct SwitcherLayout layout = switcher_layout();
  int index = 0;
  while (switcher.ids[index] != WIN_PLANS && index+1 < switcher.count) ++index;
  assert(index < layout.list.rows && switcher.ids[index] == WIN_PLANS);
  struct ControlRect row = list_view_row(layout.list,index);
  tap(row.x+50,row.y+15);
  assert(!windows_switcher_active() && window_focus() == WIN_PLANS && !plan->minimized);

  show_from_menu();
  int close_x = plan->x+plan->w-22, close_y = plan->y+15;
  assert(!control_contains(switcher_layout().panel,close_x,close_y));
  tap(close_x,close_y);
  assert(!windows_switcher_active() && plan->open && window_focus() == WIN_PLANS);

  const enum WinId extra[] = {WIN_VOLUME,WIN_DISPLAY,WIN_POWER,WIN_ABOUT,WIN_INPUT,
                              WIN_VOICE,WIN_USAGE,WIN_CONSOLE,WIN_TOOL_LOG,WIN_LANGUAGE};
  for (size_t i = 0; i < sizeof extra/sizeof *extra; ++i) window_open(extra[i]);
  show_from_menu();
  on_key(KEY_END,true);
  on_key(KEY_END,false);
  assert(switcher.selected == switcher.count-1 && switcher.first > 0);
  key(KEY_HOME);
  layout = switcher_layout();
  assert(layout.bar.last > 0);
  linux_window_scroll(layout.list.area.x+12,layout.list.area.y+12,3);
  assert(switcher.first == 3 && switcher.selected == 3 && switcher.scroll.expires);
  layout = switcher_layout();
  int x = layout.bar.track.x+7, y = layout.bar.thumb.y+4;
  linux_pointer(x,y+LINUX_STATUS_HEIGHT,false,true);
  linux_pointer(x,y+LINUX_STATUS_HEIGHT,true,true);
  assert(switcher.scroll.dragging);
  y = layout.bar.track.y+layout.bar.track.h+2;
  linux_pointer(x,y+LINUX_STATUS_HEIGHT,true,true);
  linux_pointer(x,y+LINUX_STATUS_HEIGHT,false,true);
  assert(switcher.first == (int)layout.bar.last && !switcher.scroll.dragging);
  key(KEY_ESCAPE);
  assert(!windows_switcher_active());
}

static void open_system_menu(void) {
  linux_pointer(16,8,false,true);
  linux_pointer(16,8,true,true);
  linux_pointer(16,8,false,true);
  assert(shell_menu_active() && menu.first == 0 && !menu.press.active);
}

static void verify_system_menu_scroll(void) {
  enum { SHORT_HEIGHT = 300, SHORT_BODY = SHORT_HEIGHT-LINUX_STATUS_HEIGHT };
  draw(HEIGHT,NULL);
  window_open(WIN_TERMINAL);
  enum WinId original = window_focus();
  open_system_menu();
  struct MenuLayout layout = menu_layout(HEIGHT-LINUX_STATUS_HEIGHT);
  assert(layout.list.rows == LENGTH(menu_root) && !layout.bar.last);
  draw(HEIGHT,getenv("AOS_WINDOW_SWITCHER_MENU_SCREENSHOT"));

  for (enum MenuPage page=MENU_WORKSPACE; page<=MENU_VIRTUAL_DESKTOPS; ++page) {
    int index = 0;
    while (menu_root[index] != MENU_GROUP_BASE+(int)page) ++index;
    struct ControlRect group = list_view_row(layout.list,index);
    tap(group.x+30,group.y+group.h/2);
    assert(menu.page == page && window_focus() == original);
    struct MenuLayout child = menu_layout(HEIGHT-LINUX_STATUS_HEIGHT);
    assert(child.box.x == layout.box.x+layout.box.w && child.box.y+child.box.h <= HEIGHT-LINUX_STATUS_HEIGHT);
    key(KEY_LEFT);
    assert(menu.page == MENU_ROOT);
    pointer(group.x+31,group.y+group.h/2,false,true);
    assert(menu.page == page && menu.parent_selection == index);
    key(KEY_LEFT);
    assert(menu.page == MENU_ROOT && menu.selection == index);
  }
  assert(!menu_layout(HEIGHT-LINUX_STATUS_HEIGHT).bar.last);
  key(KEY_END);
  assert(menu_root[menu.selection] == MENU_POWER);
  key(KEY_ENTER);
  assert(!shell_menu_active() && window_focus() == WIN_POWER_ACTIONS);
  window_close(WIN_POWER_ACTIONS);

  draw(SHORT_HEIGHT,NULL);
  open_system_menu();
  key(KEY_END);
  key(KEY_UP);
  key(KEY_UP);
  assert(menu_root[menu.selection] == MENU_GROUP_BASE+MENU_APPLICATIONS);
  key(KEY_RIGHT);
  layout = menu_layout(SHORT_BODY);
  assert(menu.page == MENU_APPLICATIONS && layout.bar.last && layout.list.row_height >= MENU_MIN_ROW);
  struct ControlRect row = list_view_row(layout.list,2);
  pointer(row.x+22,row.y+15,false,true);
  linux_pointer_wheel(-3);
  assert(menu.first == 3 && menu.selection == 5);
  pointer(WIDTH-10,row.y+15,false,true);
  linux_pointer_wheel(-4);
  assert(menu.first == 3 && window_focus() == original);
  shell_menu_tick(menu.scroll.expires);
  assert(!scroll_bar_visible(&menu.scroll));
  key(KEY_HOME);
  assert(menu.first == 0 && menu.selection == 0);

  row = list_view_row(layout.list,4);
  int x = row.x+22, y = row.y+row.h/2;
  pointer(x,y,false,false);
  pointer(x,y,true,false);
  assert(menu.press.active);
  y -= layout.list.row_height*3;
  pointer(x,y,true,false);
  pointer(x,y,false,false);
  assert(menu.page == MENU_APPLICATIONS && menu.first == 3 && !menu.press.active);
  layout = menu_layout(SHORT_BODY);
  scroll_bar_show(&menu.scroll,hal.millis());
  x = layout.bar.thumb.x+layout.bar.thumb.w/2;
  y = layout.bar.thumb.y+layout.bar.thumb.h/2;
  pointer(x,y,false,true);
  pointer(x,y,true,true);
  assert(menu.scroll.dragging);
  pointer(x,SHORT_BODY-1,true,true);
  pointer(x,SHORT_BODY-1,false,true);
  assert(menu.first == layout.bar.last && !menu.scroll.dragging);
  draw(SHORT_HEIGHT,getenv("AOS_SYSTEM_MENU_LAST_SCREENSHOT"));
  key(KEY_ESCAPE);
  assert(menu.page == MENU_ROOT && shell_menu_active());
  key(KEY_ESCAPE);
  assert(!shell_menu_active() && window_focus() == original);
  window_close(WIN_TERMINAL);
  puts("系統子選單的滑鼠、觸控、鍵盤返回和短視窗捲動通過。");
}

static void verify_pinned_windows(void) {
  window_open(WIN_TERMINAL);
  struct Window *terminal = &windows[WIN_TERMINAL];
  set_window_bounds(terminal,(struct RectBounds){270,76,642,363});
  on_key(KEY_LEFT_CTRL,true);
  on_key(KEY_RIGHT_SUPER,true);
  on_key(KEY_T,true);
  on_key(KEY_T,true);
  on_key(KEY_RIGHT_SUPER,false);
  on_key(KEY_LEFT_CTRL,false);
  on_key(KEY_T,false);
  assert(terminal->pinned);

  window_open(WIN_CONSOLE);
  struct Window *console = &windows[WIN_CONSOLE];
  set_window_bounds(console,(struct RectBounds){100,76,729,450});
  assert(window_focus() == WIN_CONSOLE && window_at(330,100) == WIN_TERMINAL);
  assert(window_at(190,100) == WIN_CONSOLE);
  draw(HEIGHT,getenv("AOS_WINDOW_PIN_SCREENSHOT"));
  const size_t title_row = (76+31+LINUX_STATUS_HEIGHT)*WIDTH;
  const uint32_t covered_title = pixels[title_row+330], exposed_title = pixels[title_row+190];

  arrange_key(KEY_T);
  assert(console->pinned && window_at(330,100) == WIN_CONSOLE);
  draw(HEIGHT,NULL);
  assert(pixels[title_row+330] != covered_title && pixels[title_row+190] == exposed_title);
  arrange_key(KEY_T);
  assert(!console->pinned && window_at(330,100) == WIN_TERMINAL);
  window_open(WIN_FILE_PICKER);
  assert(window_focus() == WIN_FILE_PICKER && window_at(390,160) == WIN_FILE_PICKER);
  window_close(WIN_FILE_PICKER);
  assert(window_focus() == WIN_CONSOLE && window_at(390,160) == WIN_TERMINAL);
  assert(window_fullscreen_set(WIN_CONSOLE,true) && !window_content_visible(WIN_TERMINAL));
  assert(window_fullscreen_set(WIN_CONSOLE,false) && window_content_visible(WIN_TERMINAL));

  tap(terminal->x+terminal->w-56,terminal->y+16);
  assert(terminal->minimized && terminal->pinned && window_at(330,100) == WIN_CONSOLE);
  window_open(WIN_TERMINAL);
  assert(!terminal->minimized && terminal->pinned && window_at(330,100) == WIN_TERMINAL);
  arrange_key(KEY_D);
  assert(window_at(330,100) == WIN_NONE && terminal->pinned);
  arrange_key(KEY_D);
  assert(window_at(330,100) == WIN_TERMINAL && terminal->pinned);

  pointer(330,95,false,true);
  linux_pointer_context();
  for (int row = 0; row <= WINDOW_ACTION_PIN; ++row) key(KEY_DOWN);
  key(KEY_ENTER);
  assert(!terminal->pinned);
  struct ControlRect pin = pin_button(terminal);
  int x = terminal->x+pin.x+pin.w/2, y = terminal->y+pin.y+pin.h/2;
  for (int press = 0; press < 2; ++press) {
    pointer(x,y,false,false);
    pointer(x,y,true,false);
    pointer(x,y,false,false);
    assert(terminal->pinned == (press == 0));
  }
  window_open(WIN_CONSOLE);
  assert(window_at(330,100) == WIN_CONSOLE);

  char reply[WINDOWS_REPLY_LIMIT];
  assert(windows_request("pin\tterminal",reply,sizeof reply));
  assert(strstr(reply,"terminal\t1\t0\t0\n") && window_focus() == WIN_CONSOLE);
  assert(windows_request("pin\tfile-picker",reply,sizeof reply) && !strcmp(reply,"E\tclosed\n"));
  window_close(WIN_TERMINAL);
  assert(windows_request("unpin\tterminal",reply,sizeof reply) && !strcmp(reply,"E\tclosed\n"));
  window_open(WIN_TERMINAL);
  assert(!terminal->pinned);
  window_close(WIN_TERMINAL);
  window_close(WIN_CONSOLE);
}

static void title_menu_shortcut(void) {
  on_key(KEY_LEFT_SHIFT,true);
  key(KEY_F10);
  on_key(KEY_LEFT_SHIFT,false);
}

static void open_pair_picker(bool vertical) {
  title_menu_shortcut();
  for (int row=0;row<WINDOW_ACTION_TILE;++row) key(KEY_DOWN);
  key(KEY_RIGHT);
  // 從末端略過置中和各種三欄配置。鍵盤導覽會跳過尺寸不足的項目。
  for (int tile=WINDOW_CENTER;tile<WINDOW_PLACEMENTS;++tile)
    if (window_can_place(window_focus(),tile)) key(KEY_UP);
  key(KEY_UP); // 上下並排
  if (!vertical) key(KEY_UP);
  key(KEY_ENTER);
  assert(windows_switcher_active() && !linux_context_menu_active());
}

static void verify_window_pair(void) {
  draw(SPLIT_HEIGHT,NULL);
  window_open(WIN_TIME);
  window_open(WIN_TERMINAL);
  struct Window *first = &windows[WIN_TERMINAL], *second = &windows[WIN_TIME];
  struct RectBounds original_first = window_bounds(first), original_second = window_bounds(second);
  assert(window_minimize(WIN_TIME) && second->minimized);
  on_key(KEY_LEFT_SHIFT,true);
  arrange_key(KEY_UP);
  assert(first->placement == WINDOW_TOP);
  arrange_key(KEY_DOWN);
  assert(first->placement == WINDOW_BOTTOM);
  on_key(KEY_LEFT_SHIFT,false);
  arrange_key(KEY_DOWN);
  assert(first->placement == WINDOW_FLOATING);

  open_pair_picker(true);
  assert(switcher.pair_anchor == WIN_TERMINAL && switcher.count == 1 && switcher_selection() == WIN_TIME);
  draw(SPLIT_HEIGHT,getenv("AOS_WINDOW_PAIR_PICKER_SCREENSHOT"));
  key(KEY_ESCAPE);
  assert(!windows_switcher_active() && second->minimized && first->placement == WINDOW_FLOATING);
  open_pair_picker(true);
  struct ControlRect choice = list_view_row(switcher_layout().list,0);
  tap(choice.x+50,choice.y+choice.h/2);
  assert(!windows_switcher_active() && window_focus() == WIN_TERMINAL && !second->minimized);
  assert(first->placement == WINDOW_TOP && second->placement == WINDOW_BOTTOM);
  int divider = split_position(SPLIT_ROWS);
  assert(first->x == second->x && first->w == second->w &&
         first->y+first->h == divider-SPLIT_GAP && second->y == divider+SPLIT_GAP);
  split_shortcut(KEY_DOWN,false);
  assert(split_position(SPLIT_ROWS) > divider && first->y+first->h+2*SPLIT_GAP == second->y);
  draw(SPLIT_HEIGHT,getenv("AOS_WINDOW_PAIR_SCREENSHOT"));

  char reply[WINDOWS_REPLY_LIMIT];
  struct RectBounds current = window_bounds(first);
  int minimum = first->min_h;
  first->min_h = workspace.h;
  assert(windows_request("pair\trows\tterminal\tclock",reply,sizeof reply) && !strcmp(reply,"E\tsize\n"));
  struct RectBounds after = window_bounds(first);
  assert(!memcmp(&after,&current,sizeof after) && second->placement == WINDOW_BOTTOM);
  first->min_h = first->h+10;
  int preferred = split_position(SPLIT_ROWS);
  assert(windows_request("pair\trows\tterminal\tclock",reply,sizeof reply) &&
         !strncmp(reply,"a\trows\tterminal\tclock\t",22));
  assert(split_position(SPLIT_ROWS) == preferred+10 && first->h == first->min_h);
  first->min_h = minimum;

  open_pair_picker(false);
  assert(switcher.partner == PARTNER_COLUMNS && switcher_selection() == WIN_TIME);
  key(KEY_1);
  assert(!windows_switcher_active());
  assert(first->placement == WINDOW_LEFT && second->placement == WINDOW_RIGHT);
  open_pair_picker(false);
  key(KEY_ENTER);
  assert(first->placement == WINDOW_LEFT && second->placement == WINDOW_RIGHT);
  assert(windows_desktop_create() && window_move_to_desktop(WIN_TIME,2) && windows_desktop_switch(1));
  assert(!windows_pair_available(WIN_TERMINAL,false));
  assert(windows_request("pair\tcolumns\tterminal\tclock",reply,sizeof reply) &&
         !strcmp(reply,"E\tunavailable\n"));
  assert(windows_desktop_close(2));
  assert(window_place(WIN_TERMINAL,WINDOW_FLOATING) && window_place(WIN_TIME,WINDOW_FLOATING));
  struct RectBounds returned_first = window_bounds(first), returned_second = window_bounds(second);
  assert(!memcmp(&returned_first,&original_first,sizeof returned_first) &&
         !memcmp(&returned_second,&original_second,sizeof returned_second));
  windows_size(600,SPLIT_BODY);
  assert(!window_can_place(WIN_TERMINAL,WINDOW_LEFT) && windows_pair_available(WIN_TERMINAL,true));
  open_pair_picker(true);
  key(KEY_ESCAPE);
  window_close(WIN_TIME);
  window_close(WIN_TERMINAL);
  puts("標題選單、上下半部快捷鍵、取消、選取最小化視窗、共同分隔線與尺寸原子檢查通過。");
}

static void verify_center_window(void) {
  draw(CORNER_HEIGHT,NULL);
  window_open(WIN_TERMINAL);
  struct Window *p=&windows[WIN_TERMINAL];
  assert(window_place(WIN_TERMINAL,WINDOW_FLOATING));
  set_window_bounds(p,(struct RectBounds){31,40,31+p->min_w,40+p->min_h});
  struct Window original=*p;
  arrange_key(KEY_UP);
  arrange_key(KEY_5);
  assert(p->placement==WINDOW_CENTER && p->w==original.w && p->h==original.h);
  assert(p->x==workspace.x+(workspace.w-p->w)/2 && p->y==workspace.y+(workspace.h-p->h)/2);
  windows_size(WIDTH+113,CORNER_BODY+71);
  assert(p->x==workspace.x+(workspace.w-p->w)/2 && p->y==workspace.y+(workspace.h-p->h)/2);
  windows_size(WIDTH,CORNER_BODY);
  arrange_key(KEY_DOWN);
  assert(p->placement==WINDOW_FLOATING && p->x==original.x && p->y==original.y);
  pointer(p->x+35,p->y+16,false,true);
  linux_pointer_context();
  for (int row=0;row<=WINDOW_ACTION_TILE;row++) key(KEY_DOWN);
  key(KEY_RIGHT);
  key(KEY_UP);
  key(KEY_ENTER);
  assert(p->placement==WINDOW_CENTER);
  window_close(WIN_TERMINAL);
  window_open(WIN_TERMINAL);
  assert(p->placement==WINDOW_CENTER);
  arrange_key(KEY_DOWN);
  assert(p->x==original.x && p->y==original.y);
  puts("視窗置中快捷鍵、工作區調整、標題列選單、重開及還原通過。");
}

static void verify_window_thirds(void) {
  char reply[1024];
  assert(quick_launch_shortcuts_request("search\tthird",reply,sizeof reply));
  assert(strstr(reply,"Ctrl+Super+6") && strstr(reply,"Ctrl+Super+7") && strstr(reply,"Ctrl+Super+8"));
  draw(CORNER_HEIGHT,NULL);
  window_open(WIN_TERMINAL);
  struct Window *p=&windows[WIN_TERMINAL];
  assert(window_place(WIN_TERMINAL,WINDOW_FLOATING));
  struct Window original=*p;
  assert(!window_can_place(WIN_TERMINAL,WINDOW_LEFT_THIRD));
  arrange_key(KEY_6);
  assert(p->placement==WINDOW_FLOATING && p->x==original.x && p->w==original.w);
  windows_size(1921,CORNER_BODY);
  struct RectBounds area=tile_area();
  int split=split_position(SPLIT_COLUMNS), previous=area.left-2*SPLIT_GAP;
  for(int i=0;i<3;i++){
    arrange_key(KEY_6+i);
    assert((int)p->placement==WINDOW_LEFT_THIRD+i);
    assert(p->x==previous+2*SPLIT_GAP && p->y==area.top);
    assert(p->h==area.bottom-area.top && abs(3*p->w-(area.right-area.left-4*SPLIT_GAP))<=2);
    previous=p->x+p->w;
  }
  assert(previous==area.right && split==split_position(SPLIT_COLUMNS));
  for (int width=1920;width<=1922;width++) {
    windows_size(width,CORNER_BODY);
    area=tile_area();
    int divider=split_position(SPLIT_COLUMNS);
    arrange_key(KEY_6);
    int left_end=p->x+p->w;
    arrange_key(KEY_8);
    int right_start=p->x;
    arrange_key(KEY_9);
    assert(p->placement==WINDOW_LEFT_TWO_THIRDS && p->x==area.left &&
           p->x+p->w+2*SPLIT_GAP==right_start);
    arrange_key(KEY_0);
    assert(p->placement==WINDOW_RIGHT_TWO_THIRDS && p->x==left_end+2*SPLIT_GAP &&
           p->x+p->w==area.right && p->y==area.top && p->y+p->h==area.bottom);
    assert(divider==split_position(SPLIT_COLUMNS));
  }
  window_close(WIN_TERMINAL);
  window_open(WIN_TERMINAL);
  assert(p->placement==WINDOW_RIGHT_TWO_THIRDS);
  arrange_key(KEY_8);
  window_close(WIN_TERMINAL);
  window_open(WIN_TERMINAL);
  assert(p->placement==WINDOW_RIGHT_THIRD);
  // 指標事件會重新讀取畫布寬度，使用與視窗一致的寬螢幕。
  static uint32_t wide[1600*CORNER_HEIGHT],wide_pixels[1600*CORNER_HEIGHT];
  occlusion_begin(wide,1600,CORNER_HEIGHT);
  linux_surface_draw(1600,CORNER_BODY);
  occlusion_finish(wide_pixels);
  assert(p->placement==WINDOW_RIGHT_THIRD && p->x+p->w==tile_area().right);
  arrange_key(KEY_DOWN);
  assert(p->x==original.x && p->y==original.y && p->w==original.w && p->h==original.h);
  pointer(p->x+35,p->y+16,false,true);
  linux_pointer_context();
  for(int row=0;row<=WINDOW_ACTION_TILE;row++)key(KEY_DOWN);
  key(KEY_RIGHT);
  // 選單會跳過無法容納視窗的直向格局。
  for(int i=0;i<5;i++)key(KEY_UP);
  for(int i=WINDOW_TOP_THIRD;i<=WINDOW_BOTTOM_TWO_THIRDS;i++)
    if(window_can_place(WIN_TERMINAL,i)) key(KEY_UP);
  key(KEY_ENTER);
  assert(p->placement==WINDOW_RIGHT_TWO_THIRDS);
  arrange_key(KEY_8);
  assert(p->placement==WINDOW_RIGHT_THIRD);
  windows_size(WIDTH,CORNER_BODY);
  assert(p->placement==WINDOW_FLOATING && p->w>=p->min_w);
  for (int height=1198;height<=1200;height++) {
    windows_size(WIDTH,height);
    area=tile_area();
    int divider=split_position(SPLIT_ROWS);
    int ends[3],starts[3];
    for (int i=0;i<5;i++) {
      on_key(KEY_LEFT_SHIFT,true);
      arrange_key(KEY_6+i);
      on_key(KEY_LEFT_SHIFT,false);
      assert((int)p->placement==WINDOW_TOP_THIRD+i);
      assert(p->x==area.left && p->x+p->w==area.right);
      if (i<3) {
        starts[i]=p->y;
        ends[i]=p->y+p->h;
        assert(starts[i]==(i ? ends[i-1]+2*SPLIT_GAP : area.top));
        assert(abs(3*p->h-(area.bottom-area.top-4*SPLIT_GAP))<=2);
      } else {
        assert(p->y==starts[i-3] && p->y+p->h==ends[i-2]);
      }
    }
    assert(ends[2]==area.bottom && divider==split_position(SPLIT_ROWS));
  }
  arrange_key(KEY_DOWN);
  assert(p->placement==WINDOW_FLOATING);
  puts("三列與三欄快捷鍵、選單、間距、還原、重開、解析度變更與最小尺寸通過。");
}

static void draw_group_desktop(void) {
  static uint32_t panel[1920*1200], rendered[1920*1200];
  occlusion_begin(panel,1920,1200);
  linux_surface_draw(1920,1200-LINUX_STATUS_HEIGHT);
  occlusion_finish(rendered);
}
static void verify_window_groups(void) {
  draw_group_desktop();
  dock_position = DOCK_RIGHT;
  draw_group_desktop();
  window_open(WIN_TERMINAL);
  const struct Window *win=window_get(WIN_TERMINAL);
  int x=win->x,y=win->y;
  assert(windows_cursor_shape(x,y)==POINTER_NW_SE);
  assert(windows_cursor_shape(x+win->w-1,y)==POINTER_NE_SW);
  assert(windows_cursor_shape(x,y+50)==POINTER_HORIZONTAL);
  assert(windows_cursor_shape(x+50,y)==POINTER_VERTICAL);
  assert(windows_press(x+50,y+18,NULL));
  assert(windows_cursor_shape(x,y)==POINTER_MOVE);
  windows_move(x+50,y+18,false);
  assert(windows_cursor_shape(x,y)==POINTER_NW_SE);
  enum WinId ids[]={WIN_TIME,WIN_TEXT_EDITOR,WIN_FILES,WIN_DEVELOPMENT};
  const char *names[]={"clock","text editor","files","developer"};
  assert(windows_open_new_background(ids,4));
  while (windows_desktop_count()<VIRTUAL_DESKTOP_LIMIT) assert(windows_desktop_create_background());
  char reply[2048];
  assert(windows_request("arrange\tthirds\tclock,text-editor,terminal",reply,sizeof reply));
  assert(!strcmp(reply,"E\tunavailable\n"));
  assert(windows_request("arrange\tgrid\tclock,files,files,development",reply,sizeof reply));
  assert(!strcmp(reply,"E\tlayout\n"));
  assert(windows[WIN_TIME].placement==WINDOW_FLOATING);
  const enum WindowPlacement expected[][4]={
    {WINDOW_LEFT_THIRD,WINDOW_CENTER_THIRD,WINDOW_RIGHT_THIRD},
    {WINDOW_LEFT,WINDOW_TOP_RIGHT,WINDOW_BOTTOM_RIGHT},
    {WINDOW_RIGHT,WINDOW_TOP_LEFT,WINDOW_BOTTOM_LEFT},
    {WINDOW_TOP,WINDOW_BOTTOM_LEFT,WINDOW_BOTTOM_RIGHT},
    {WINDOW_BOTTOM,WINDOW_TOP_LEFT,WINDOW_TOP_RIGHT},
    {WINDOW_TOP_THIRD,WINDOW_MIDDLE_THIRD,WINDOW_BOTTOM_THIRD},
    {WINDOW_TOP_LEFT,WINDOW_TOP_RIGHT,WINDOW_BOTTOM_LEFT,WINDOW_BOTTOM_RIGHT},
    {WINDOW_LEFT_TWO_THIRDS,WINDOW_RIGHT_THIRD},
    {WINDOW_RIGHT_TWO_THIRDS,WINDOW_LEFT_THIRD},
    {WINDOW_TOP_TWO_THIRDS,WINDOW_BOTTOM_THIRD},
    {WINDOW_BOTTOM_TWO_THIRDS,WINDOW_TOP_THIRD}};
  for (int pass=0;pass<2;pass++) for (int mode=0;mode<GROUP_LAYOUT_COUNT;mode++) {
    quick_launch_open();
    int count=mode>=GROUP_LEFT_MAIN?2:mode==GROUP_GRID?4:3;
    for (int i=0;i<count;i++) {
      strcpy(quick_launch_editor(),names[i]);
      draw_group_desktop();
      key(KEY_F6);
    }
    if (pass) {
      on_key(KEY_LEFT_SHIFT,true);
      key(KEY_F6);
      on_key(KEY_LEFT_SHIFT,false);
    }
    draw_group_desktop();
    occlusion_draw_scene();
    unsigned hints[]={T_window_group_thirds,T_window_group_left_stack,T_window_group_right_stack,
                      T_window_group_top_stack,T_window_group_bottom_stack,T_window_group_rows,T_window_group_grid,
                      T_window_group_left_main,T_window_group_right_main,T_window_group_top_main,T_window_group_bottom_main};
    struct ControlRect box=occlusion_hint_box(WIN_QUICK_LAUNCH,hints[mode]);
    assert(box.w==40);
    if (pass) tap(box.x+20,box.y+17);
    else {
      const unsigned keys[]={KEY_F7,KEY_F8,KEY_F8,KEY_F9,KEY_F9,KEY_F7,KEY_F7,KEY_F7,KEY_F8,KEY_F9,KEY_F9};
      bool shift=mode==GROUP_RIGHT_STACK || mode==GROUP_BOTTOM_STACK || mode==GROUP_ROWS ||
                 mode==GROUP_LEFT_MAIN || mode==GROUP_RIGHT_MAIN || mode==GROUP_BOTTOM_MAIN;
      if (shift) on_key(KEY_LEFT_SHIFT,true);
      key(keys[mode]);
      if (shift) on_key(KEY_LEFT_SHIFT,false);
    }
    assert(window_focus()==WIN_TERMINAL && windows_desktop_current()==1 && windows_desktop_count()==8);
    for (int i=0;i<count;i++) {
      // 第二輪將末位移到首位，其他視窗應保持原相對順序。
      int slot=pass ? (i+1)%count : i;
      assert(window_desktop(ids[i])==2 && windows[ids[i]].placement==expected[mode][slot]);
      assert(!windows[ids[i]].minimized);
    }
  }
  assert(windows_request("arrange\tgrid\tclock,text-editor,files,development",reply,sizeof reply));
  assert(!strncmp(reply,"layout\t2\n",9));
  int height=windows[WIN_FILES].min_h;
  windows[WIN_FILES].min_h=1200;
  assert(windows_request("arrange\trows\tclock,text-editor,files",reply,sizeof reply));
  assert(!strcmp(reply,"E\tsize\n"));
  windows[WIN_FILES].min_h=height;
  int width=windows[WIN_FILES].min_w;
  windows[WIN_FILES].min_w=1920;
  assert(windows_request("arrange\tthirds\tclock,text-editor,files",reply,sizeof reply));
  assert(!strcmp(reply,"E\tsize\n"));
  windows[WIN_FILES].min_w=width;
  for (int i=0;i<4;i++) assert(windows[ids[i]].placement==expected[GROUP_GRID][i]);
  assert(window_focus()==WIN_TERMINAL);
  puts("八桌面背景三欄、四方向主窗、四格、焦點保留與整組拒絕通過。");
}

static void verify_layout_undo(void) {
  draw(SPLIT_HEIGHT,NULL);
  char reply[WINDOWS_REPLY_LIMIT];
  const char *undo="undo-layout\tterminal";
  window_open(WIN_TIME);
  window_open(WIN_TERMINAL);
  struct Window *a=&windows[WIN_TERMINAL], *b=&windows[WIN_TIME];
  struct LayoutSlot first=layout_slot(a), second=layout_slot(b);
  assert(!windows_can_undo_layout(WIN_TIME));
  assert(windows_request("pair\trows\tterminal\tclock\t58",reply,sizeof reply) && reply[0]=='a');
  assert(windows_can_undo_layout(WIN_TIME));
  assert(window_set_pinned(WIN_TERMINAL,true));
  int split=split_position(SPLIT_ROWS);
  assert(!windows_request(undo,reply,20) && a->placement==WINDOW_TOP && b->placement==WINDOW_BOTTOM);
  b->x++;
  assert(!windows_can_undo_layout(WIN_TERMINAL));
  assert(windows_request(undo,reply,sizeof reply) && !strcmp(reply,"E\thistory\n"));
  b->x--;
  int minimum=b->min_w;
  b->min_w=second.w+1;
  if (second.w<workspace.w) assert(!windows_can_undo_layout(WIN_TERMINAL));
  b->min_w=minimum;
  title_menu_shortcut();
  for (int row=0;row<WINDOW_ACTION_UNDO;++row) key(KEY_DOWN);
  draw(SPLIT_HEIGHT,getenv("AOS_LAYOUT_MENU"));
  key(KEY_ENTER);
  assert(same_slot(first,layout_slot(a)) && same_slot(second,layout_slot(b)));
  assert(a->pinned && window_focus()==WIN_TERMINAL && !windows_can_undo_layout(WIN_TERMINAL));
  assert(split!=split_position(SPLIT_ROWS));
  const char *redo="redo-layout\tclock";
  assert(windows_can_redo_layout(WIN_TIME) && windows_can_redo_layout(WIN_TERMINAL));
  assert(windows_request("layout-history\tterminal",reply,sizeof reply));
  assert(!strncmp(reply,"history\t1\t16\nundo\t0\t0\nredo\t1\t1\t",strlen("history\t1\t16\nundo\t0\t0\nredo\t1\t1\t")));
  assert(strstr(reply,"clock") && strstr(reply,"terminal"));
  assert(!windows_request(redo,reply,18) && same_slot(first,layout_slot(a)) && same_slot(second,layout_slot(b)));
  b->y++;
  assert(windows_request(redo,reply,sizeof reply) && !strcmp(reply,"E\thistory\n"));
  assert(same_slot(first,layout_slot(a)));
  b->y--;
  title_menu_shortcut();
  // 復原到最前端時，方向鍵會跳過已停用的「復原」。
  for (int row=0;row<WINDOW_ACTION_REDO;++row) if (row!=WINDOW_ACTION_UNDO) key(KEY_DOWN);
  draw(SPLIT_HEIGHT,getenv("AOS_REDO_MENU"));
  key(KEY_ENTER);
  assert(a->placement==WINDOW_TOP && b->placement==WINDOW_BOTTOM && split==split_position(SPLIT_ROWS));
  assert(!windows_can_redo_layout(WIN_TIME) && windows_can_undo_layout(WIN_TIME));
  arrange_key(KEY_Z);
  arrange_key(KEY_Y);
  assert(split==split_position(SPLIT_ROWS) && !windows_can_redo_layout(WIN_TIME));
  arrange_key(KEY_Z);
  on_key(KEY_LEFT_SHIFT,true);
  arrange_key(KEY_Z);
  on_key(KEY_LEFT_SHIFT,false);
  assert(split==split_position(SPLIT_ROWS) && !windows_can_redo_layout(WIN_TIME));
  arrange_key(KEY_Z);
  assert(same_slot(first,layout_slot(a)) && same_slot(second,layout_slot(b)));
  arrange_key(KEY_LEFT);
  assert(!windows_can_redo_layout(WIN_TIME));
  assert(a->placement==WINDOW_LEFT && windows_can_undo_layout(WIN_TERMINAL));
  arrange_key(KEY_LEFT);
  arrange_key(KEY_Z);
  assert(same_slot(first,layout_slot(a)) && !windows_can_undo_layout(WIN_TERMINAL));
  assert(windows_press(a->x+50,a->y+18,NULL));
  assert(windows_move(first.x+64,first.y+27,true));
  assert(!windows_can_undo_layout(WIN_TERMINAL));
  assert(windows_move(first.x+64,first.y+27,false));
  assert(!same_slot(first,layout_slot(a)));
  arrange_key(KEY_Z);
  assert(same_slot(first,layout_slot(a)));
  windows_title_action(WIN_TERMINAL,WINDOW_ACTION_ZOOM);
  assert(a->placement==WINDOW_MAXIMIZED);
  arrange_key(KEY_Z);
  assert(same_slot(first,layout_slot(a)));
  // 共用分隔線必須連同未直接指定、已最小化的第三扇視窗一起復原。
  window_open(WIN_TEXT_EDITOR);
  assert(window_place(WIN_TEXT_EDITOR,WINDOW_TOP) && window_minimize(WIN_TEXT_EDITOR));
  struct LayoutSlot third=layout_slot(&windows[WIN_TEXT_EDITOR]);
  assert(windows_request("pair\trows\tterminal\tclock\t58",reply,sizeof reply) && reply[0]=='a');
  assert(checked_layout_step(WIN_TERMINAL,false)->count==3);
  assert(windows_desktop_create());
  window_open(WIN_CALCULATOR);
  assert(window_place(WIN_CALCULATOR,WINDOW_MAXIMIZED));
  assert(windows_request(undo,reply,sizeof reply) && !strncmp(reply,"undo\t1\t3\n",9));
  assert(same_slot(first,layout_slot(a)) && same_slot(second,layout_slot(b)));
  assert(same_slot(third,layout_slot(&windows[WIN_TEXT_EDITOR])) && windows[WIN_TEXT_EDITOR].minimized);
  assert(current_desktop==1 && window_focus()==WIN_CALCULATOR && windows_can_undo_layout(WIN_CALCULATOR));
  assert(windows_request(redo,reply,sizeof reply) && !strncmp(reply,"redo\t1\t3\n",9));
  assert(windows[WIN_TEXT_EDITOR].minimized && !same_slot(third,layout_slot(&windows[WIN_TEXT_EDITOR])));
  assert(current_desktop==1 && window_focus()==WIN_CALCULATOR && windows_can_undo_layout(WIN_CALCULATOR));
  assert(windows_request(undo,reply,sizeof reply) && same_slot(third,layout_slot(&windows[WIN_TEXT_EDITOR])));
  arrange_key(KEY_Z);
  assert(windows[WIN_CALCULATOR].placement==WINDOW_FLOATING);
  assert(windows_desktop_switch(1));
  assert(windows_request("pair\trows\tterminal\tclock",reply,sizeof reply) && reply[0]=='a');
  assert(windows_can_undo_layout(WIN_TERMINAL));
  window_close(WIN_TIME);
  window_open(WIN_TIME);
  assert(!windows_can_undo_layout(WIN_TERMINAL));
  assert(windows_request("swap\tterminal\tclock",reply,sizeof reply) && reply[0]=='s');
  assert(window_move_to_desktop(WIN_TIME,2) && !windows_can_undo_layout(WIN_TERMINAL));
  assert(window_move_to_desktop(WIN_TIME,1) && !windows_can_undo_layout(WIN_TIME));
  assert(windows_request("swap\tterminal\tclock",reply,sizeof reply) && reply[0]=='s');
  assert(windows_can_undo_layout(WIN_TERMINAL));
  windows_size(WIDTH+100,SPLIT_BODY);
  assert(!windows_can_undo_layout(WIN_TERMINAL));
  dock_position=DOCK_RIGHT;
  draw_group_desktop();
  assert(window_move_to_desktop(WIN_CALCULATOR,1));
  enum WinId ids[]={WIN_TERMINAL,WIN_TIME,WIN_TEXT_EDITOR,WIN_CALCULATOR};
  struct LayoutSnapshot before_grid;
  layout_snapshot(0,&before_grid);
  assert(windows_request("arrange\tgrid\tterminal,clock,text-editor,calculator",reply,sizeof reply) && reply[0]=='l');
  assert(checked_layout_step(WIN_TIME,false)->count==4);
  assert(windows_request(undo,reply,sizeof reply) && !strncmp(reply,"undo\t1\t4\n",9));
  for (int i=0;i<4;i++) assert(same_slot(before_grid.slots[ids[i]],layout_slot(&windows[ids[i]])));
  assert(windows_request(redo,reply,sizeof reply) && !strncmp(reply,"redo\t1\t4\n",9));
  assert(windows_request("pair\tcolumns\tterminal\tclock",reply,sizeof reply) && reply[0]=='a');
  struct LayoutSlot left=layout_slot(a),right=layout_slot(b);
  int divider=split_position(SPLIT_COLUMNS);
  assert(windows_request("split\tcolumns\t60",reply,sizeof reply) && reply[0]=='s');
  assert(split_position(SPLIT_COLUMNS)!=divider && windows_can_undo_layout(WIN_TERMINAL));
  assert(windows_request(undo,reply,sizeof reply) && reply[0]=='u');
  assert(same_slot(left,layout_slot(a)) && same_slot(right,layout_slot(b)) && split_position(SPLIT_COLUMNS)==divider);
  assert(windows_can_redo_layout(WIN_TIME));
  assert(windows_request(undo,reply,sizeof reply) && reply[0]=='u');
  assert(a->placement==WINDOW_TOP_LEFT && b->placement==WINDOW_TOP_RIGHT);
  assert(windows_request(undo,reply,sizeof reply) && !strncmp(reply,"undo\t1\t4\n",9));
  for (int i=0;i<4;i++) assert(same_slot(before_grid.slots[ids[i]],layout_slot(&windows[ids[i]])));
  assert(windows_request(redo,reply,sizeof reply) && !strncmp(reply,"redo\t1\t4\n",9));
  assert(windows_request(redo,reply,sizeof reply) && same_slot(left,layout_slot(a)) && same_slot(right,layout_slot(b)));
  assert(windows_request(redo,reply,sizeof reply) && split_position(SPLIT_COLUMNS)!=divider);
  assert(!windows_can_redo_layout(WIN_TIME));
  // 滿額只移除最早的動作。游標移到最前時，拒絕再復原；新操作會截斷可重做的分支。
  struct LayoutSlot last[LAYOUT_HISTORY_LIMIT+1];
  for (int i=-3;i<=LAYOUT_HISTORY_LIMIT;++i) {
    assert(window_place(WIN_TERMINAL,i%2 ? WINDOW_MAXIMIZED : WINDOW_TOP));
    if (i>=0) last[i]=layout_slot(a);
  }
  for (int i=LAYOUT_HISTORY_LIMIT-1;i>=0;--i)
    assert(windows_request(undo,reply,sizeof reply) && reply[0]=='u' && same_slot(last[i],layout_slot(a)));
  assert(windows_request(undo,reply,sizeof reply) && !strcmp(reply,"E\thistory\n"));
  assert(windows_request("layout-history\tclock",reply,sizeof reply));
  assert(!strcmp(reply,"history\t1\t16\nundo\t0\t0\nredo\t16\t1\tterminal\n"));
  assert(windows_request(redo,reply,sizeof reply) && !strcmp(reply,"E\thistory\n"));
  for (int i=1;i<=LAYOUT_HISTORY_LIMIT;++i)
    assert(windows_request("redo-layout\tterminal",reply,sizeof reply) && reply[0]=='r' && same_slot(last[i],layout_slot(a)));
  assert(!windows_can_redo_layout(WIN_TERMINAL));
  assert(windows_request(undo,reply,sizeof reply) && reply[0]=='u');
  assert(window_place(WIN_TERMINAL,WINDOW_MAXIMIZED) && windows_can_redo_layout(WIN_TERMINAL));
  assert(window_place(WIN_TERMINAL,WINDOW_LEFT) && !windows_can_redo_layout(WIN_TERMINAL));
  // 關窗不應刪掉較新的無關步驟，但不能穿越失效的舊步驟。
  assert(window_place(WIN_TIME,WINDOW_MAXIMIZED));
  assert(window_place(WIN_TERMINAL,WINDOW_TOP));
  window_close(WIN_TIME);
  assert(windows_request(undo,reply,sizeof reply) && reply[0]=='u' && a->placement==WINDOW_LEFT);
  assert(!windows_can_undo_layout(WIN_TERMINAL) && windows_can_redo_layout(WIN_TERMINAL));
  window_close(WIN_TERMINAL);
  window_open(WIN_TERMINAL);
  assert(!windows_can_redo_layout(WIN_TERMINAL));
  puts("兩組重做快捷鍵、選單、背景桌面、三步群組排列、十六步往返、上限、分支與關窗截斷通過。");
  printf("每桌面索引 %zu 位元組，每步 %zu 位元組，另加每個參與視窗 %zu 位元組。\n",
         sizeof(struct LayoutHistory),sizeof(struct LayoutStep),sizeof(struct LayoutChange));
  puts("復原排列選單、按鍵、拖曳、最大化、四格、分隔線、最小化、背景桌面、位置異動、重開、移動與工作區更新通過。");
}

static void verify_window_swap(void) {
  draw(SPLIT_HEIGHT,NULL);
  window_open(WIN_TIME);
  assert(!windows_swap_available(WIN_TIME));
  window_open(WIN_TERMINAL);
  struct Window *a=&windows[WIN_TERMINAL], *b=&windows[WIN_TIME];
  char reply[WINDOWS_REPLY_LIMIT];
  const char *request="swap\tterminal\tclock";
  assert(windows_request("pair\trows\tterminal\tclock",reply,sizeof reply) && reply[0]=='a');
  int divider=split_position(SPLIT_ROWS);
  struct RectBounds initial=window_bounds(a), other=window_bounds(b);
  assert(window_set_pinned(WIN_TERMINAL,true));
  assert(windows_swap_available(WIN_TERMINAL));
  title_menu_shortcut();
  for (int row=0;row<WINDOW_ACTION_SWAP;++row) key(KEY_DOWN);
  key(KEY_ENTER);
  assert(windows_switcher_active() && switcher_selection()==WIN_TIME);
  key(KEY_ESCAPE);
  assert(!windows_switcher_active() && a->placement==WINDOW_TOP);
  assert(!windows_request(request,reply,70) && a->placement==WINDOW_TOP && b->placement==WINDOW_BOTTOM);
  arrange_key(KEY_CUT);
  assert(windows_switcher_active() && switcher_selection()==WIN_TIME);
  key(KEY_ENTER);
  assert(window_focus()==WIN_TERMINAL && a->pinned && !b->pinned && split_position(SPLIT_ROWS)==divider);
  struct RectBounds after=window_bounds(a), after_other=window_bounds(b);
  assert(!memcmp(&after,&other,sizeof after) && !memcmp(&after_other,&initial,sizeof initial));
  assert(a->placement==WINDOW_BOTTOM && b->placement==WINDOW_TOP);
  arrange_key(KEY_CUT);
  assert(windows_switcher_active());
  int minimum=b->min_h;
  b->min_h=workspace.h;
  key(KEY_ENTER);
  assert(a->placement==WINDOW_BOTTOM && b->placement==WINDOW_TOP);
  assert(windows_request(request,reply,sizeof reply) && !strcmp(reply,"E\tsize\n"));
  b->min_h=minimum;
  assert(window_minimize(WIN_TIME) && !windows_swap_available(WIN_TERMINAL));
  assert(windows_request(request,reply,sizeof reply) && !strcmp(reply,"E\tunavailable\n"));
  window_open(WIN_TIME);
  assert(windows_desktop_create());
  window_open(WIN_CALCULATOR);
  assert(windows_request("swap\tterminal\tcalculator",reply,sizeof reply) && !strcmp(reply,"E\tunavailable\n"));
  assert(windows_request(request,reply,sizeof reply) && !strncmp(reply,"swap\t1\n",7));
  assert(current_desktop==1 && window_focus()==WIN_CALCULATOR && a->placement==WINDOW_TOP &&
         b->placement==WINDOW_BOTTOM && a->pinned);
  puts("視窗交換選單、快捷鍵、取消、焦點、置頂、尺寸、回覆容量與跨桌面隔離通過。");
}

static void verify_window_pair_ipc(void) {
  draw(SPLIT_HEIGHT,NULL);
  if (getenv("AOS_WINDOW_WIDE")) {
    dock_position = DOCK_RIGHT;
    windows_size(1920,1200-LINUX_STATUS_HEIGHT);
    window_open(WIN_CALCULATOR);
    window_open(WIN_TEXT_EDITOR);
  }
  window_open(WIN_TERMINAL);
  window_open(WIN_TIME);
  desktop_open_start();
  FILE *ready = fopen("/tmp/window-pair-ready","w");
  assert(ready && !fclose(ready));
  uint64_t end = hal.millis()+18000;
  while (hal.millis() < end && access("/tmp/window-pair-done",F_OK)) {
    struct pollfd waiters[DESKTOP_OPEN_FDS];
    desktop_open_waiters(waiters);
    poll(waiters,DESKTOP_OPEN_FDS,20);
    desktop_open_poll(waiters,hal.millis(),access("/tmp/window-pair-lock",F_OK) != 0);
  }
  assert(!access("/tmp/window-pair-done",F_OK));
  assert(window_focus() == WIN_TERMINAL && windows[WIN_TERMINAL].placement == WINDOW_TOP &&
         windows[WIN_TIME].placement == WINDOW_BOTTOM);
  puts("終端機並排、幾何回覆、已鎖定時拒絕及最小化視窗還原通過。");
}

static void verify_touch_title_menu(void) {
  window_open(WIN_BROWSER);
  struct Window *p = &windows[WIN_BROWSER];
  struct RectBounds original = window_bounds(p);
  set_window_bounds(p,(struct RectBounds){original.left+24,original.top+24,
                                          original.right-24,original.bottom-24});
  int left = p->x, top = p->y;
  int x = left+48, y = top+18;

  pointer(x,y,true,false);
  pointer(x,y,false,false);
  assert(!linux_context_menu_active());

  pointer(x,y,true,false);
  pointer(x+3,y+2,true,false);
  usleep(600000);
  pointer(x+3,y+2,false,false);
  assert(linux_context_menu_active() && window_focus() == WIN_BROWSER);
  assert(p->x == left && p->y == top);
  key(KEY_ESCAPE);

  pointer(x,y,true,true);
  usleep(600000);
  pointer(x,y,false,true);
  assert(!linux_context_menu_active());

  pointer(x,y,true,false);
  usleep(600000);
  pointer(x+16,y+16,true,false);
  assert(p->x == left+16 && p->y == top+16);
  pointer(x,y,true,false);
  pointer(x,y,false,false);
  assert(!linux_context_menu_active() && p->x == left && p->y == top);
  window_close(WIN_BROWSER);
  puts("觸控長按標題列、輕點、滑鼠按住及拖曳驗證通過。");
}

static void verify_window_inventory_and_title_menu(void) {
  char reply[WINDOWS_REPLY_LIMIT], request[64], row[64];
  for (enum WinId id = 0; id < WIN_COUNT; ++id) {
    window_open(id);
    const struct Window *p = window_get(id);
    const char *name = window_specs[id].key;
    assert(name && window_focus() == id);
    for (enum WinId older = 0; older < id; ++older)
      assert(strcmp(name,window_specs[older].key));
    snprintf(row,sizeof row,"\n%s\t0\t0\t1\n",name);
    assert(windows_request("list-all",reply,sizeof reply) && strstr(reply,row));
    assert(windows_request("list",reply,sizeof reply) && (strstr(reply,row) != NULL) == window_specs[id].pinnable);
    snprintf(request,sizeof request,"geometry\t%s",name);
    snprintf(row,sizeof row,"g\t%s\tfloating\t%d\t%d\t%d\t%d\n",name,p->x,p->y,p->w,p->h);
    assert(windows_request(request,reply,sizeof reply) && !strcmp(reply,row));

    title_menu_shortcut();
    assert(linux_context_menu_active() && !shell_menu_active());
    assert(window_focus() == id);
    on_key(KEY_ESCAPE,true);
    on_key(KEY_ESCAPE,true);
    on_key(KEY_ESCAPE,false);
    assert(p->open && !linux_context_menu_active());
    window_close(id);
  }

  /* 驗證桌面回覆可容納所有視窗，同時保留單一鍵盤焦點。 */
  for (enum WinId id = 0; id < WIN_COUNT; ++id) windows[id].open = true;
  assert(windows_request("list-all",reply,sizeof reply));
  unsigned lines = 0;
  for (const char *p = reply; *p; ++p) lines += *p == '\n';
  assert(lines == WIN_COUNT+1);
  for (enum WinId id = 0; id < WIN_COUNT; ++id) windows[id].open = false;

  window_open(WIN_SETTINGS);
  assert(windows_request("pin\tsettings",reply,sizeof reply) && !strcmp(reply,"E\tunavailable\n"));
  title_menu_shortcut();
  title_menu_shortcut();
  assert(!linux_context_menu_active());
  title_menu_shortcut();
  key(KEY_DOWN);
  key(KEY_DOWN);
  key(KEY_DOWN);
  key(KEY_ENTER);
  assert(window_get(WIN_SETTINGS)->minimized);
  window_close(WIN_SETTINGS);

  quick_launch_open();
  desktop_select_input(2);
  key(KEY_1);
  char reading[128] = "", after[128] = "";
  desktop_input_preview(reading,sizeof reading);
  assert(*reading);
  title_menu_shortcut();
  key(KEY_DOWN);
  key(KEY_ENTER);
  assert(windows_adjusting() && adjust.resize && adjust.window == WIN_QUICK_LAUNCH);
  key(KEY_ESCAPE);
  desktop_input_preview(after,sizeof after);
  assert(!strcmp(reading,after) && window_get(WIN_QUICK_LAUNCH)->open);
  window_close(WIN_QUICK_LAUNCH);
  desktop_select_input(0);
  puts("所有原生視窗的 ID、幾何資訊與鍵盤標題選單均已驗證。");
}

static void verify_windows_ipc(bool divider) {
  window_open(WIN_TERMINAL);
  window_open(WIN_SETTINGS);
  enum WinId other = divider ? WIN_TIME : WIN_CONSOLE;
  if (divider) window_open(WIN_BROWSER);
  window_open(other);
  desktop_open_start();
  FILE *ready = fopen("/tmp/window-pin-ready","w");
  assert(ready && !fclose(ready));
  uint64_t end = hal.millis()+18000;
  while (hal.millis() < end && access("/tmp/window-pin-done",F_OK)) {
    struct pollfd waiters[DESKTOP_OPEN_FDS];
    desktop_open_waiters(waiters);
    poll(waiters,DESKTOP_OPEN_FDS,20);
    desktop_open_poll(waiters,hal.millis(),access("/tmp/window-pin-lock",F_OK) != 0);
  }
  assert(!access("/tmp/window-pin-done",F_OK));
  assert(!window_get(WIN_TERMINAL)->pinned && window_focus() == other);
}

static void verify_settings_navigation(void) {
  enum { COMPACT_HEIGHT = 420 };
  draw(COMPACT_HEIGHT,NULL);
  window_open(WIN_SETTINGS);
  key(KEY_HOME);
  key(KEY_RIGHT);
  assert(settings_focus_group == 1 && settings_focus_row == 0);
  on_key(KEY_ENTER,true);
  on_key(KEY_ENTER,true);
  on_key(KEY_ENTER,false);
  assert(window_focus() == WIN_LANGUAGE);
  window_close(WIN_LANGUAGE);
  key(KEY_LEFT);
  for (int i=0; i<settings[SETTINGS_CONNECTIONS].count; ++i) key(KEY_DOWN);
  assert(settings_focus_group == 2 && settings_focus_row == 0);
  key(KEY_SPACE);
  assert(window_focus() == WIN_DISPLAY);
  window_close(WIN_DISPLAY);
  key(KEY_HOME);
  on_key(KEY_LEFT_SHIFT,true);
  key(KEY_TAB);
  on_key(KEY_LEFT_SHIFT,false);
  assert(settings_focus_group == 3 && settings_focus_row == settings[3].count-1);
  key(KEY_TAB);
  assert(settings_focus_group == 0 && settings_focus_row == 0);
  const struct Window *panel = window_get(WIN_SETTINGS);
  int w = panel->w-4, h = panel->h-40;
  int origin_x = panel->x+2, origin_y = panel->y+36;
  struct SettingsLayout layout = settings_layout(w,h);
  assert(layout.bar.last && layout.grid.row >= GROUP_ROW_MIN && !settings_offset);
  key(KEY_END);
  struct ControlRect last = settings_card(layout,SETTINGS_SYSTEM);
  int bottom = origin_y+layout.pane.y+layout.pane.h;
  int final_row = origin_y+last.y+layout.grid.header+settings_focus_row*layout.grid.row;
  assert(settings_offset && final_row+layout.grid.row <= bottom);
  key(KEY_HOME);
  assert(!settings_offset);

  int x = origin_x+30, y = bottom-35;
  pointer(x,y,false,true);
  int wheel = (int)(layout.bar.last/layout.grid.row)+1;
  linux_pointer_wheel(-wheel);
  assert(settings_offset == layout.bar.last);
  linux_pointer_wheel(wheel);
  assert(!settings_offset);

  const int travel = 105;
  pointer(x,y,true,false);
  pointer(x,y-travel,true,false);
  pointer(x,y-travel,false,false);
  size_t expected_offset = layout.bar.last < (size_t)travel ? layout.bar.last : (size_t)travel;
  assert(settings_offset == expected_offset && window_focus() == WIN_SETTINGS);
  key(KEY_HOME);
  assert(!settings_offset);

  layout = settings_layout(w,h);
  int thumb_x = origin_x+layout.bar.thumb.x+layout.bar.thumb.w/2;
  int thumb_y = origin_y+layout.bar.thumb.y+layout.bar.thumb.h/2;
  pointer(thumb_x,thumb_y,true,true);
  pointer(thumb_x,bottom-1,true,true);
  pointer(thumb_x,bottom-1,false,true);
  assert(settings_offset == layout.bar.last && scroll_bar_visible(&settings_scroll));
  shell_menu_tick(settings_scroll.expires);
  assert(!scroll_bar_visible(&settings_scroll) && settings_offset == layout.bar.last);

  draw(COMPACT_HEIGHT,getenv("AOS_SETTINGS_SCREENSHOT"));
  occlusion_draw_scene();
  struct ControlRect fixed_search = occlusion_hint_box(WIN_SETTINGS,T_settings_search);
  assert(fixed_search.y == origin_y+settings_search_button(w).y && fixed_search.h == 36);

  key(KEY_END);
  for (int i = 0; i < settings[SETTINGS_SYSTEM].count; ++i) {
    if (settings[settings_focus_group].rows[settings_focus_row].panel.id == WIN_DEVELOPMENT) break;
    key(KEY_UP);
  }
  assert(settings_focus_group == SETTINGS_SYSTEM &&
         settings[settings_focus_group].rows[settings_focus_row].panel.id == WIN_DEVELOPMENT);
  last = settings_card(layout,SETTINGS_SYSTEM);
  y = origin_y+last.y+layout.grid.header+settings_focus_row*layout.grid.row+layout.grid.row/2;
  x = origin_x+last.x+last.w-15;
  draw(COMPACT_HEIGHT,NULL);
  assert(pixels[(y+LINUX_STATUS_HEIGHT)*WIDTH+x] == theme_resolve(TINT));
  tap(x,y);
  assert(window_focus() == WIN_DEVELOPMENT);
  window_close(WIN_DEVELOPMENT);

#ifdef AOS_BMC_TEST_SWITCHES
  assert(!mkdir(BMC_SETTINGS_DIR,0700));
  int flags = open(BMC_SETTINGS_DIR,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
  assert(flags >= 0);
  assert(shell_settings_open_page("ipmi") && window_focus() == WIN_SETTINGS);
  assert(bmc_enabled(flags,"ipmi.disabled") && bmc_enabled(flags,"redfish.disabled"));
  key(KEY_SPACE);
  assert(!bmc_enabled(flags,"ipmi.disabled") && bmc_enabled(flags,"redfish.disabled"));
  key(KEY_TAB);
  key(KEY_ENTER);
  assert(!bmc_enabled(flags,"redfish.disabled"));
  layout = settings_layout(w,h);
  const struct ControlRect connection = settings_card(layout,SETTINGS_CONNECTIONS);
  tap(panel->x+2+connection.x+connection.w-30,
      panel->y+36+connection.y+layout.grid.header+3*layout.grid.row+layout.grid.row/2);
  assert(bmc_enabled(flags,"ipmi.disabled") && !bmc_enabled(flags,"redfish.disabled"));
  assert(shell_settings_open_page("redfish"));
  key(KEY_SPACE);
  assert(bmc_enabled(flags,"redfish.disabled"));
  key(KEY_RIGHT);
  assert(!strcmp(shell_settings_port_editor(),"443"));
  key(KEY_0);
  key(KEY_ENTER);
  assert(port_error == T_settings_port_invalid && faccessat(flags,"redfish.listen-port",F_OK,0) < 0);
  shell_settings_port_paste("19443\n");
  key(KEY_ENTER);
  assert(!shell_settings_port_editor() && port_entry && port_saved && bmc_enabled(flags,"redfish.disabled"));
  char configured_port[8] = {0};
  int saved_port = openat(flags,"redfish.listen-port",O_RDONLY|O_CLOEXEC);
  assert(saved_port >= 0 && read(saved_port,configured_port,sizeof configured_port) == 6);
  assert(!close(saved_port) && !strcmp(configured_port,"19443\n"));
  key(KEY_RIGHT);
  assert(!strcmp(shell_settings_port_editor(),"19443"));
  int profile = openat(flags,"redfish.listener.json",O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
  assert(profile >= 0 && !close(profile));
  assert(bmc_read_health(port_entry).label == T_settings_listener_unavailable);
  assert(!unlinkat(flags,"redfish.listener.json",0));
  key(KEY_ESCAPE);
  tap(panel->x+2+connection.x+connection.w-70,
      panel->y+36+connection.y+layout.grid.header+3*layout.grid.row+layout.grid.row/2);
  assert(!strcmp(shell_settings_port_editor(),"623") && bmc_enabled(flags,"ipmi.disabled"));
  key(KEY_ESCAPE);
  assert(!unlinkat(flags,"redfish.listen-port",0));
  assert(!close(flags) && !rmdir(BMC_SETTINGS_DIR));
#endif

  char reply[SETTINGS_REPLY_LIMIT];
  int expected = 0;
  for (int i=0; i<LENGTH(settings); ++i) expected += settings[i].count;
  for (unsigned language=0; language<UI_LANGUAGE_COUNT; ++language) {
    desktop_set_language(language);
    assert(shell_settings_request("list",reply,sizeof reply) && !strncmp(reply,"v1\n",3));
    int rows=0;
    for (char *line=reply+3; *line; ++line) rows += *line == '\n';
    assert(rows == expected && strstr(reply,window_title(WIN_DISPLAY)));
  }
  desktop_set_language(1);
  on_key(KEY_ESCAPE,true);
  on_key(KEY_ESCAPE,true);
  on_key(KEY_ESCAPE,false);
  assert(!window_get(WIN_SETTINGS)->open);
  puts("設定四組卡片在矮視窗的鍵盤焦點、滾輪、觸控、捲軸及四語清單驗證通過。");
}

static void verify_settings_search(void) {
  window_open(WIN_SETTINGS);
  draw(HEIGHT,NULL);
  occlusion_draw_scene();
  struct ControlRect search_button = occlusion_hint_box(WIN_SETTINGS,T_settings_search);
  assert(search_button.h==36);
  tap(search_button.x+search_button.w/2,search_button.y+search_button.h/2);
  assert(window_focus()==WIN_QUICK_LAUNCH && quick_launch_title()==T_settings_search && !keyboard_visible());
  desktop_clipboard_paste("放大鏡");
  assert(!strcmp(quick_launch_editor(),"放大鏡"));
  draw(HEIGHT,getenv("AOS_SETTINGS_SEARCH_SCREENSHOT"));
  key(KEY_ENTER);
  draw(HEIGHT,NULL);
  occlusion_draw_scene();
  assert(window_focus()==WIN_DISPLAY && !window_get(WIN_QUICK_LAUNCH)->open &&
         occlusion_hint_box(WIN_DISPLAY,T_back).w);
  key(KEY_ESCAPE);
  draw(HEIGHT,NULL);
  occlusion_draw_scene();
  assert(window_focus()==WIN_DISPLAY && occlusion_hint_box(WIN_DISPLAY,T_screen_off).w);
  window_close(WIN_DISPLAY);

  on_key(KEY_LEFT_CTRL,true);
  key(KEY_E);
  on_key(KEY_LEFT_CTRL,false);
  assert(window_focus()==WIN_QUICK_LAUNCH && quick_launch_title()==T_settings_search);
  desktop_clipboard_paste("不存在的設定");
  key(KEY_ENTER);
  assert(window_focus()==WIN_QUICK_LAUNCH && !window_get(WIN_DISPLAY)->open);
  key(KEY_ESCAPE);
  assert(window_focus()==WIN_SETTINGS);

  const char *words[]={"IDLE lock","自動鎖定","自動ロック","자동 잠금"};
  struct SettingsMatch item;
  char wire[SETTINGS_REPLY_LIMIT], request[128];
  for (unsigned locale=0; locale<UI_LANGUAGE_COUNT; ++locale) {
    desktop_set_language(locale);
    assert(shell_settings_find(words[locale],&item,1)==1 && !strcmp(item.id,"screen-idle") &&
           !strcmp(item.title,tr(T_screen_idle_settings)) && !strcmp(item.category,tr(T_settings_device)));
    snprintf(request,sizeof request,"search\t%s",words[locale]);
    assert(shell_settings_request(request,wire,sizeof wire) && strstr(wire,"device\tscreen-idle\t") &&
           strstr(wire,tr(T_screen_idle_settings)));
  }
  desktop_set_language(1);
  assert(shell_settings_find("BRIGHTNESS 明るさ",&item,1)==1 && !strcmp(item.id,"display"));
  window_close(WIN_SETTINGS);
  puts("設定搜尋的四語索引、鍵盤、貼上、直接開啟子頁及空結果通過。");
}

static void verify_language_navigation(void) {
  desktop_set_language(1);
  desktop_select_input(3);
  linux_open_panel(WIN_LANGUAGE);
  key(KEY_HOME);
  key(KEY_DOWN);
  key(KEY_DOWN);
  key(KEY_ENTER);
  assert(!window_get(WIN_LANGUAGE)->open && desktop_locale() == 2 && desktop_input_option() == 0);

  linux_open_panel(WIN_INPUT);
  key(KEY_TAB);
  on_key(KEY_SPACE,true);
  on_key(KEY_SPACE,true);
  on_key(KEY_SPACE,false);
  assert(window_get(WIN_INPUT)->open && desktop_input_option() == 1);
  assert(!strcmp(desktop_input_id(desktop_input_option()),"japanese-romaji"));
  linux_open_panel(WIN_INPUT);
  key(KEY_END);
  key(KEY_ENTER);
  // End 選取末列輸入法，螢幕鍵盤由獨立控制開啟。
  assert(window_get(WIN_INPUT)->open && !keyboard_visible());
  assert(desktop_input_option()+1 == desktop_input_count());
  key(KEY_HOME);
  key(KEY_DOWN);
  key(KEY_ENTER);
  assert(!strcmp(desktop_input_id(desktop_input_option()),"japanese-romaji"));
  char keyboard_state[128];
  assert(keyboard_request("show",keyboard_state,sizeof keyboard_state) &&
         strstr(keyboard_state,"\tjapanese-romaji\n"));
  assert(window_get(WIN_INPUT)->open && keyboard_visible());
  key(KEY_ESCAPE);
  assert(!keyboard_visible() && !window_get(WIN_INPUT)->open);

  draw(366,NULL);
  linux_open_panel(WIN_VOICE);
  key(KEY_END);
  key(KEY_HOME);
  key(KEY_RIGHT);
  char reply[LANGUAGE_SETTINGS_REPLY_LIMIT];
  assert(linux_language_settings_line(reply,sizeof reply) && strstr(reply,"\t55\n"));
  key(KEY_TAB);
  key(KEY_END);
  draw(366,getenv("AOS_VOICE_LOCALE_SCREENSHOT"));
  key(KEY_ENTER);
  assert(!window_get(WIN_VOICE)->open && desktop_voice_locale() == 3 && !desktop_voice_follows_system());
  assert(linux_language_settings_line(reply,sizeof reply) && strstr(reply,"\t55\n"));
  on_frame('>',"115");
  assert(linux_language_settings_line(reply,sizeof reply) &&
         !strcmp(reply,"v1\tja\tjapanese-romaji\tローマ字入力\tko\t0\t115\n"));
  linux_open_panel(WIN_VOICE);
  key(KEY_DOWN);
  key(KEY_ENTER);
  assert(desktop_voice_follows_system() && desktop_voice_locale() == desktop_locale());
  desktop_set_language(1);
  on_frame('>',"100");
  draw(HEIGHT,NULL);
  puts("系統語言、輸入法、螢幕鍵盤及語音辨識語言的鍵盤操作通過。");
}

static void verify_shortcut_guide(void) {
  char reply[SHORTCUT_REPLY_LIMIT], request[128], expected[128];
  for (unsigned locale=0; locale<UI_LANGUAGE_COUNT; ++locale) {
    desktop_set_language(locale);
    assert(quick_launch_shortcuts_request("list",reply,sizeof reply) > 1000);
    assert(strstr(reply,tr(T_shortcuts_switcher_page)) && strstr(reply,tr(T_shortcuts_switcher_row)));
    snprintf(expected,sizeof expected,"quick-launch-background\tsystem\t%s\t%s\tShift+Enter",
             tr(T_settings_system),tr(T_quick_launch_background));
    assert(strstr(reply,expected));
    snprintf(request,sizeof request,"search\t%s",tr(T_shortcuts_undo));
    snprintf(expected,sizeof expected,"document-undo\ttext-editor\t%s\t%s\tCtrl+Z",tr(T_text_title),tr(T_shortcuts_undo));
    assert(quick_launch_shortcuts_request(request,reply,sizeof reply) && strstr(reply,expected));
    assert(quick_launch_shortcuts_request("search\toffice",reply,sizeof reply));
    snprintf(expected,sizeof expected,"office-undo\toffice\tAgentic Office\t%s\tCtrl+Z",tr(T_shortcuts_undo));
    assert(strstr(reply,"office-bold\toffice\t") && strstr(reply,"Ctrl+B"));
    assert(strstr(reply,"office-italic\toffice\t") && strstr(reply,"Ctrl+I"));
    assert(strstr(reply,"office-underline\toffice\t") && strstr(reply,"Ctrl+U"));
    assert(strstr(reply,"office-align-left\toffice\t") && strstr(reply,"\tCtrl+L\n"));
    assert(strstr(reply,"office-align-center\toffice\t") && strstr(reply,"\tCtrl+E\n"));
    assert(strstr(reply,"office-align-right\toffice\t") && strstr(reply,"\tCtrl+R\n"));
    assert(strstr(reply,"office-align-justify\toffice\t") && strstr(reply,"\tCtrl+J\n"));
    assert(strstr(reply,"office-strike\toffice\t") && strstr(reply,"Ctrl+5"));
    assert(strstr(reply,"office-subscript\toffice\t") && strstr(reply,"Ctrl+="));
    assert(strstr(reply,"office-superscript\toffice\t") && strstr(reply,"Ctrl+Shift+="));
    assert(strstr(reply,"office-insert-name\toffice\t") && strstr(reply,"\tF3\n"));
    assert(strstr(reply,"office-data-edge\toffice\t") && strstr(reply,"\tCtrl+Arrow\n"));
    assert(strstr(reply,"office-extend-edge\toffice\t") && strstr(reply,"\tCtrl+Shift+Arrow\n"));
    assert(strstr(reply,"office-sheet-bounds\toffice\t") && strstr(reply,"\tCtrl+Home, Ctrl+End\n"));
    assert(strstr(reply,"office-select-row\toffice\t") && strstr(reply,"\tShift+Space\n"));
    assert(strstr(reply,"office-select-column\toffice\t") && strstr(reply,"\tCtrl+Space\n"));
    assert(strstr(reply,"office-select-sheet\toffice\t") && strstr(reply,"\tCtrl+A\n"));
    assert(strstr(reply,"office-name-manager\toffice\t") && strstr(reply,"Ctrl+F3"));
    assert(strstr(reply,"office-go-to-cell\toffice\t") && strstr(reply,"Ctrl+G, F5"));
    assert(strstr(reply,"office-fill-down\toffice\t") && strstr(reply,"Ctrl+D"));
    assert(strstr(reply,"office-fill-right\toffice\t") && strstr(reply,"Ctrl+R"));
    assert(strstr(reply,"office-paste-values\toffice\t") && strstr(reply,"Ctrl+Shift+V"));
    assert(strstr(reply,"office-add-sheet\toffice\t") && strstr(reply,"Shift+F11"));
    assert(strstr(reply,"office-rename-sheet\toffice\t") && strstr(reply,"F2"));
    assert(strstr(reply,"office-new-slide\toffice\t") && strstr(reply,"Ctrl+M"));
    assert(strstr(reply,"office-find\toffice\t") && strstr(reply,"Ctrl+F"));
    assert(strstr(reply,"office-replace\toffice\t") && strstr(reply,"Ctrl+H"));
    assert(strstr(reply,expected) && strstr(reply,"office-redo\toffice\t") && strstr(reply,"Ctrl+Y, Ctrl+Shift+Z"));
  }
  assert(quick_launch_shortcuts_request("search\tno-such-key",reply,sizeof reply)==3 && !strcmp(reply,"v1\n"));
  assert(quick_launch_shortcuts_request("search\tCTRL+SUPER+M",reply,sizeof reply) &&
         strstr(reply,"magnifier\tsystem\t") && !strstr(reply,"clipboard-history"));
  desktop_set_language(1);
  assert(shell_settings_request("list",reply,sizeof reply) &&
         strstr(reply,"interaction\tkeyboard\t鍵盤\n") &&
         !strstr(reply,"interaction\tkeyboard-shortcuts\t") &&
         !strstr(reply,"interaction\tslow-keys\t"));
  assert(shell_settings_open_page("keyboard") && window_focus() == WIN_INPUT && !linux_keyboard_editor());
  const unsigned tabs[] = {T_input_method,T_key_repeat_title,T_slow_keys_title,T_bounce_keys_title,
                           T_sticky_keys_title,T_shortcuts_title};
  for (unsigned locale=0; locale<UI_LANGUAGE_COUNT; ++locale) {
    desktop_set_language(locale);
    draw(HEIGHT,NULL);
    occlusion_draw_scene();
    for (unsigned i=0; i<KEYBOARD_PAGE_COUNT; ++i)
      assert(occlusion_hint_box(WIN_INPUT,tabs[i]).h == 34);
  }
  desktop_set_language(1);
  struct Window *keyboard = &windows[WIN_INPUT];
  keyboard->w = keyboard->min_w;
  draw(HEIGHT,NULL);
  occlusion_draw_scene();
  struct ControlRect input = occlusion_hint_box(WIN_INPUT,T_input_method);
  struct ControlRect guide = occlusion_hint_box(WIN_INPUT,T_shortcuts_title);
  assert(guide.y > input.y && guide.x+guide.w < keyboard->x+keyboard->w);
  tap(guide.x+guide.w/2,guide.y+guide.h/2);
  assert(window_focus() == WIN_INPUT && linux_keyboard_editor());
  on_key(KEY_LEFT_CTRL,true);
  key(KEY_TAB);
  assert(window_focus() == WIN_INPUT && !linux_keyboard_editor());
  on_key(KEY_LEFT_SHIFT,true);
  key(KEY_TAB);
  on_key(KEY_LEFT_SHIFT,false);
  on_key(KEY_LEFT_CTRL,false);
  assert(window_focus() == WIN_INPUT && linux_keyboard_editor());
  key(KEY_F6);
  assert(!linux_keyboard_editor());
  key(KEY_RIGHT);
  key(KEY_LEFT);
  key(KEY_ENTER);
  assert(linux_keyboard_editor() && !keyboard_visible());
  key(KEY_ESCAPE);

  enum WinId previous = window_focus();
  key(KEY_F10);
  assert(shell_menu_active());
  key(KEY_HOME);
  while (menu_root[menu.selection] != MENU_GROUP_BASE+MENU_WORKSPACE) key(KEY_DOWN);
  key(KEY_RIGHT);
  while (menu_workspace[menu.selection] != MENU_SHORTCUTS) key(KEY_DOWN);
  key(KEY_ENTER);
  assert(window_focus()==WIN_INPUT && linux_keyboard_editor());
  draw(HEIGHT,getenv("AOS_SHORTCUTS_SCREENSHOT"));
  desktop_clipboard_paste("Ctrl+Super+M");
  draw(HEIGHT,NULL);
  occlusion_draw_scene();
  struct ControlRect copy = occlusion_hint_box(WIN_INPUT,T_clipboard_copy);
  assert(copy.w > 0);
  tap(copy.x+copy.w/2,copy.y+copy.h/2);
  char pasted[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(pasted) && !strcmp(pasted,"Ctrl+Super+M"));
  uint64_t copied_version, next_version;
  assert(clipboard_paste_versioned(pasted,&copied_version) && copied_version);
  assert(clipboard_copy("Ctrl+Super+M"));
  assert(clipboard_paste_versioned(pasted,&next_version) && next_version != copied_version);
  assert(clipboard_copy_formatted(CLIP_GRID,"{\"tsv\":\"=6*7\"}\n42"));
  assert(clipboard_paste_versioned(pasted,&copied_version) && !strcmp(pasted,"42"));
  assert(!clipboard_formatted(CLIP_GRID,0) && !clipboard_formatted(CLIP_GRID,next_version));
  assert(!strcmp(clipboard_formatted(CLIP_GRID,copied_version),"G\n{\"tsv\":\"=6*7\"}"));
  assert(!clipboard_copy_formatted(CLIP_GRID,"invalid\n42") && clipboard_formatted(CLIP_GRID,copied_version));
  assert(clipboard_copy("42"));
  assert(clipboard_paste_versioned(pasted,&next_version) && !clipboard_formatted(CLIP_GRID,next_version));
  assert(!clipboard_formatted(CLIP_GRID,copied_version));
  assert(clipboard_copy_formatted(CLIP_OFFICE,"{\"styles\":\"17\"}\n甲😀"));
  assert(clipboard_paste_versioned(pasted,&copied_version) && !strcmp(pasted,"甲😀"));
  assert(!clipboard_formatted(CLIP_GRID,copied_version));
  assert(!strcmp(clipboard_formatted(CLIP_OFFICE,copied_version),"R\n{\"styles\":\"17\"}"));
  assert(clipboard_copy("Ctrl+Super+M"));
  linux_open_panel(WIN_QUICK_LAUNCH);
  assert(window_focus() == WIN_QUICK_LAUNCH && !*quick_launch_editor());
  key(KEY_ESCAPE);
  assert(window_focus() == WIN_INPUT && !strcmp(linux_keyboard_editor(),"Ctrl+Super+M"));
  key(KEY_ESCAPE);
  assert(window_focus()==previous && !window_get(WIN_INPUT)->open);

  window_open(WIN_SETTINGS);
  on_key(KEY_LEFT_CTRL,true);
  key(KEY_F);
  on_key(KEY_LEFT_CTRL,false);
  desktop_clipboard_paste("keyboard-shortcuts");
  key(KEY_ENTER);
  assert(window_focus()==WIN_INPUT && linux_keyboard_editor());
  on_key(KEY_LEFT_CTRL,true);
  on_key(KEY_LEFT_SUPER,true);
  key(KEY_F1);
  assert(window_focus()==WIN_SETTINGS);
  on_key(KEY_F1,true);
  on_key(KEY_F1,true);
  on_key(KEY_F1,false);
  on_key(KEY_LEFT_SUPER,false);
  on_key(KEY_LEFT_CTRL,false);
  assert(window_focus()==WIN_INPUT && linux_keyboard_editor());
  key(KEY_ESCAPE);
  window_close(WIN_SETTINGS);
  puts("快捷鍵工具的四語索引、查詢、系統選單、設定、熱鍵與剪貼簿驗證通過。");
}

static void verify_settings_ipc(bool language,bool shortcuts,bool recents) {
  if (language) {
    desktop_set_language(1);
    desktop_select_input(3);
    on_frame('J',"ja");
    on_frame('>',"115");
  }
  if (shortcuts) desktop_set_language(2);
  desktop_open_start();
  FILE *ready = fopen("/tmp/settings-ready","w");
  assert(ready && !fclose(ready));
  uint64_t end = hal.millis()+20000;
  while (hal.millis() < end && access("/tmp/settings-done",F_OK)) {
    struct pollfd waiters[DESKTOP_OPEN_FDS];
    desktop_open_waiters(waiters);
    poll(waiters,DESKTOP_OPEN_FDS,20);
    desktop_open_poll(waiters,hal.millis(),access("/tmp/settings-lock",F_OK) != 0);
  }
  enum WinId expected = recents ? WIN_QUICK_LAUNCH : language || shortcuts ? WIN_NONE : WIN_DISPLAY;
  assert(!access("/tmp/settings-done",F_OK) && window_focus()==expected);
  if (recents) assert(quick_launch_title()==T_files_recent);
}

static void ignore_choice(const char *path,void *context) {
  (void)path;
  (void)context;
}

static void verify_window_actions(void) {
  char reply[WINDOWS_REPLY_LIMIT];
  window_open(WIN_TERMINAL);
  assert(window_place(WIN_TERMINAL,WINDOW_LEFT));
  assert(window_set_pinned(WIN_TERMINAL,true));
  struct Window terminal = *window_get(WIN_TERMINAL);
  window_open(WIN_SETTINGS);
  assert(windows_request("minimize\tterminal",reply,sizeof reply));
  assert(strstr(reply,"terminal\t1\t1\t0\n") && strstr(reply,"settings\t0\t0\t1\n"));
  assert(windows_request("focus\tterminal",reply,sizeof reply));
  const struct Window *restored = window_get(WIN_TERMINAL);
  assert(strstr(reply,"terminal\t1\t0\t1\n") && window_focus() == WIN_TERMINAL);
  assert(restored->placement == terminal.placement && restored->pinned);
  assert(restored->x == terminal.x && restored->y == terminal.y &&
         restored->w == terminal.w && restored->h == terminal.h);

  file_picker_open(WIN_TERMINAL,"/tmp","*",ignore_choice,NULL);
  assert(window_focus() == WIN_FILE_PICKER);
  assert(windows_request("minimize\tterminal",reply,sizeof reply) && !strcmp(reply,"E\tunavailable\n"));
  assert(windows_request("focus\tterminal",reply,sizeof reply) && strstr(reply,"file-picker\t0\t0\t1\n"));
  on_key(KEY_LEFT_ALT,true);
  on_key(KEY_F4,true);
  on_key(KEY_F4,true);
  on_key(KEY_LEFT_ALT,false);
  on_key(KEY_F4,false);
  assert(!window_get(WIN_FILE_PICKER)->open && window_focus() == WIN_TERMINAL && restored->open);

  assert(windows_request("minimize\tsettings",reply,sizeof reply) && strstr(reply,"settings\t0\t1\t0\n"));
  assert(windows_request("focus\tsettings",reply,sizeof reply) && strstr(reply,"settings\t0\t0\t1\n"));
  window_open(WIN_INSTALL);
  assert(windows_request("focus\tsettings",reply,sizeof reply) && !strcmp(reply,"E\tunavailable\n"));
  window_close(WIN_INSTALL);

  linux_wifi_open();
  keyboard_toggle();
  assert(window_focus() == WIN_WIFI && keyboard_visible());
  on_key(KEY_LEFT_ALT,true);
  key(KEY_F4);
  on_key(KEY_LEFT_ALT,false);
  assert(!window_get(WIN_WIFI)->open && !keyboard_visible() && window_focus() == WIN_SETTINGS);
  window_close(WIN_SETTINGS);
  window_close(WIN_TERMINAL);
  assert(windows_request("focus\tsettings",reply,sizeof reply) && !strcmp(reply,"E\tclosed\n"));

  on_key(KEY_LEFT_ALT,true);
  key(KEY_F4);
  on_key(KEY_LEFT_ALT,false);
  assert(window_focus() == WIN_NONE);
  key(KEY_F4);
  assert(window_focus() == WIN_ACCOUNT);
  window_close(WIN_ACCOUNT);
  puts("視窗焦點、最小化還原、對話框與 Alt+F4 按鍵重複防護通過。");
}

static void desktop_shortcut(unsigned scan,bool move) {
  on_key(KEY_LEFT_CTRL,true);
  on_key(KEY_LEFT_SUPER,true);
  if (move) on_key(KEY_LEFT_SHIFT,true);
  key(scan);
  if (move) on_key(KEY_LEFT_SHIFT,false);
  on_key(KEY_LEFT_SUPER,false);
  on_key(KEY_LEFT_CTRL,false);
}

static void open_virtual_desktop_menu(void) {
  on_key(KEY_LEFT_SUPER,true);
  key(KEY_TAB);
  on_key(KEY_LEFT_SUPER,false);
  assert(shell_menu_active() && menu.page == MENU_VIRTUAL_DESKTOPS);
}

static void verify_virtual_desktops(void) {
  char reply[WINDOWS_REPLY_LIMIT];
  assert(windows_desktop_count() == 1 && windows_desktop_current() == 1);
  window_open(WIN_TERMINAL);
  desktop_shortcut(KEY_W,false);
  assert(windows_desktop_count()==1 && window_focus()==WIN_TERMINAL);
  desktop_shortcut(KEY_N,true);
  assert(windows_desktop_current()==1 && window_desktop(WIN_TERMINAL)==2);
  desktop_shortcut(KEY_N,true);
  assert(windows_desktop_count()==2);
  open_virtual_desktop_menu();
  key(KEY_3);
  assert(shell_menu_active() && windows_desktop_count()==2 && windows_desktop_current()==1);
  key(KEY_2);
  assert(!shell_menu_active() && windows_desktop_current()==2 && window_focus()==WIN_TERMINAL);
  open_virtual_desktop_menu();
  on_key(KEY_LEFT_SHIFT,true);
  key(KEY_1);
  on_key(KEY_LEFT_SHIFT,false);
  assert(!shell_menu_active() && windows_desktop_current()==2 && window_desktop(WIN_TERMINAL)==1);
  on_key(KEY_LEFT_CTRL,true); on_key(KEY_LEFT_SUPER,true);
  on_key(KEY_N,true); on_key(KEY_N,true); on_key(KEY_N,false);
  assert(windows_desktop_count()==3 && windows_desktop_current()==3);
  on_key(KEY_W,true); on_key(KEY_W,true);
  on_key(KEY_LEFT_SUPER,false); on_key(KEY_LEFT_CTRL,false); on_key(KEY_W,false);
  assert(windows_desktop_count()==2 && windows_desktop_current()==2);
  desktop_shortcut(KEY_W,false);
  assert(windows_desktop_count()==1 && window_focus()==WIN_TERMINAL);
  assert(window_place(WIN_TERMINAL,WINDOW_LEFT));
  window_open(WIN_TIME);
  assert(window_place(WIN_TIME,WINDOW_RIGHT));
  assert(windows_request("split\tcolumns\t57",reply,sizeof reply) && !strncmp(reply,"s\tcolumns\t",10));
  open_virtual_desktop_menu();
  key(KEY_END);
  key(KEY_UP);
  key(KEY_UP);
  key(KEY_ENTER);
  assert(windows_desktop_current()==1 && windows_desktop_count()==2 && window_focus()==WIN_TIME);
  assert(windows_desktop_switch(2));
  window_open(WIN_MONITOR);
  assert(windows_desktop_switch(1) && window_focus()==WIN_TIME);
  assert(windows_desktop_close(2) && window_focus()==WIN_TIME && window_desktop(WIN_MONITOR)==1);
  window_close(WIN_MONITOR);
  int first_split = split_position(SPLIT_COLUMNS);
  struct SplitRange span = split_area(SPLIT_COLUMNS);
  assert(first_split != span.first+(span.last-span.first)/2);
  open_virtual_desktop_menu();
  draw(HEIGHT,NULL);
  key(KEY_END);
  key(KEY_UP);
  key(KEY_ENTER);
  assert(!shell_menu_active() && windows_desktop_current() == 2 && windows_desktop_count() == 2);
  assert(!windows_switcher_available() && window_focus() == WIN_NONE);
  assert(windows[WIN_TERMINAL].open && !window_content_visible(WIN_TERMINAL));
  assert(window_at(windows[WIN_TERMINAL].x+10,windows[WIN_TERMINAL].y+50) == WIN_NONE);
  assert(split_position(SPLIT_COLUMNS) != first_split);

  window_open(WIN_MONITOR);
  assert(window_desktop(WIN_MONITOR) == 2 && window_fullscreen_set(WIN_MONITOR,true));
  assert(window_content_visible(WIN_MONITOR) && !window_content_visible(WIN_TIME));
  desktop_shortcut(KEY_PAGEUP,false);
  assert(windows_desktop_current() == 1 && window_fullscreen_id() == WIN_NONE);
  assert(window_focus() == WIN_TIME && window_content_visible(WIN_TERMINAL));
  assert(split_position(SPLIT_COLUMNS) == first_split);
  windows_switcher_open(false,false);
  assert(switcher.count == 2 && switcher.ids[0] == WIN_TIME && switcher.ids[1] == WIN_TERMINAL);
  windows_switcher_cancel();
  desktop_shortcut(KEY_PAGEDOWN,false);
  assert(windows_desktop_current() == 2 && window_fullscreen_id() == WIN_MONITOR);
  window_open(WIN_TERMINAL);
  assert(windows_desktop_current() == 1 && window_focus() == WIN_TERMINAL);

  window_open(WIN_TIME);
  title_menu_shortcut();
  assert(linux_context_menu_active());
  key(KEY_UP);
  key(KEY_RIGHT);
  draw(HEIGHT,NULL);
  key(KEY_DOWN);
  key(KEY_ENTER);
  assert(!linux_context_menu_active() && window_desktop(WIN_TIME) == 2);
  assert(windows_desktop_current() == 1 && window_focus() == WIN_TERMINAL);
  window_open(WIN_FILE_PICKER);
  assert(!windows_desktop_switch(2) && !windows_desktop_create() && !window_move_to_desktop(WIN_TERMINAL,2));
  window_close(WIN_FILE_PICKER);
  desktop_shortcut(KEY_PAGEDOWN,true);
  assert(window_desktop(WIN_TERMINAL) == 2 && windows_desktop_current() == 1);
  assert(!window_content_visible(WIN_TERMINAL) && window_focus() == WIN_NONE);

  desktop_shortcut(KEY_PAGEDOWN,false);
  assert(windows_desktop_current() == 2);
  assert(windows_request("minimize\tclock",reply,sizeof reply) && strstr(reply,"clock\t0\t1\t0\n"));
  assert(windows[WIN_TIME].minimized);
  open_virtual_desktop_menu();
  key(KEY_END);
  key(KEY_ENTER);
  assert(windows_desktop_count() == 1 && windows_desktop_current() == 1);
  assert(window_desktop(WIN_TERMINAL) == 1 && window_desktop(WIN_TIME) == 1 && window_desktop(WIN_MONITOR) == 1);
  assert(windows[WIN_TERMINAL].open && windows[WIN_TIME].open && windows[WIN_MONITOR].open);
  assert(windows[WIN_TIME].minimized);
  assert(!windows_desktop_close(1));
  assert(VIRTUAL_DESKTOP_LIMIT == 8);
  window_open(WIN_TERMINAL);
  assert(windows_request("desktop\topen\tcalculator\t1",reply,sizeof reply) && !strcmp(reply,"E\tforeground\n"));
  assert(windows_request("desktop\topen\tinstaller\tnew",reply,sizeof reply) && !strcmp(reply,"E\tunsupported\n"));
  assert(windows_request("desktop\topen\tterminal\tnew",reply,sizeof reply) && !strcmp(reply,"E\talready-open\n"));
  assert(windows_desktop_count()==1);
  assert(windows_request("desktop\topen\tcalculator\tnew",reply,sizeof reply) && !strncmp(reply,"d1\t1\t2\n",7));
  assert(window_focus()==WIN_TERMINAL && window_desktop(WIN_CALCULATOR)==2 && !window_content_visible(WIN_CALCULATOR));
  assert(windows_desktop_switch(2) && window_focus()==WIN_CALCULATOR);
  window_close(WIN_CALCULATOR);
  assert(windows_desktop_close(2));
  window_open(WIN_TERMINAL);
  assert(window_focus()==WIN_TERMINAL);
  assert(windows_request("desktop\tmove\tmonitor\tnew",reply,sizeof reply) && !strncmp(reply,"d1\t1\t2\n",7));
  assert(window_desktop(WIN_MONITOR)==2 && window_focus()==WIN_TERMINAL);
  assert(!window_content_visible(WIN_MONITOR) && windows[WIN_MONITOR].open);
  title_menu_shortcut();
  key(KEY_UP);
  key(KEY_RIGHT);
  key(KEY_UP);
  key(KEY_ENTER);
  assert(window_desktop(WIN_TERMINAL)==3 && windows_desktop_current()==1);
  for (unsigned i=3;i<VIRTUAL_DESKTOP_LIMIT;++i) assert(windows_desktop_create());
  assert(windows_desktop_current()==8 && windows_desktop_count()==8);
  open_virtual_desktop_menu();
  key(KEY_3);
  assert(windows_desktop_current()==3 && window_focus()==WIN_TERMINAL);
  desktop_shortcut(KEY_N,true);
  assert(windows_desktop_count()==8 && window_desktop(WIN_TERMINAL)==3);
  open_virtual_desktop_menu();
  key(KEY_8);
  assert(windows_desktop_current()==8);
  assert(windows_request("desktop\tmove\tterminal\tnew",reply,sizeof reply) && !strcmp(reply,"E\tdesktop-limit\n"));
  assert(window_desktop(WIN_TERMINAL)==3);
  assert(!windows_desktop_create() && windows_desktop_count() == VIRTUAL_DESKTOP_LIMIT);
  assert(windows_desktop_close(3) && windows_desktop_current() == VIRTUAL_DESKTOP_LIMIT-1);
  assert(windows_request("desktop\tswitch\t99",reply,sizeof reply) && !strcmp(reply,"E\tdesktop-number\n"));
  puts("虛擬桌面的原生選單、快捷鍵、視窗隔離、貼齊比例及關閉後的視窗合併通過。");
}

static void verify_desktop_names(void) {
  draw(HEIGHT,NULL);
  window_open(WIN_TERMINAL);
  unsigned revision=windows_desktop_revision();
  open_virtual_desktop_menu();
  struct MenuLayout layout=menu_layout(HEIGHT);
  struct ControlRect edit=desktop_edit_box(list_view_row(layout.list,0));
  assert(shell_menu_tap(edit.x+12,edit.y+16,HEIGHT));
  assert(window_focus()==WIN_DESKTOP_NAME && !shell_menu_active());
  assert(desktop_clipboard_editor()==shell_desktop_name_editor() && !*shell_desktop_name_editor());
  desktop_clipboard_paste("開發");
  key(KEY_2);
  assert(!strcmp(shell_desktop_name_editor(),"開發2"));
  key(KEY_BACKSPACE);
  draw(HEIGHT,getenv("AOS_DESKTOP_NAME_EDITOR"));
  key(KEY_ENTER);
  assert(shell_menu_active() && menu.selection==0 && window_focus()==WIN_TERMINAL);
  assert(!strcmp(windows_desktop_name(1),"開發") && windows_desktop_revision()!=revision);
  assert(windows_desktop_create_background());
  assert(windows_desktop_create_background());
  assert(windows_desktop_rename(3,"會議",windows_desktop_revision()));
  key(KEY_DOWN);
  key(KEY_F2);
  assert(window_focus()==WIN_DESKTOP_NAME && !*desktop_clipboard_editor());
  desktop_clipboard_paste("客戶 A");
  key(KEY_ESCAPE);
  assert(menu.selection==1 && !*windows_desktop_name(2) && !shell_desktop_name_editor());
  layout=menu_layout(HEIGHT);
  edit=desktop_edit_box(list_view_row(layout.list,1));
  assert(shell_menu_motion(edit.x+16,edit.y+10,true,HEIGHT));
  assert(shell_menu_motion(edit.x+16,edit.y+10,false,HEIGHT));
  assert(window_focus()==WIN_DESKTOP_NAME);
  desktop_clipboard_paste("企劃");
  const struct Window *editor=window_get(WIN_DESKTOP_NAME);
  int w=editor->w-4;
  struct ControlRect save=name_action(w,true);
  draw(HEIGHT,NULL);
  tap(editor->x+2+save.x+save.w/2,editor->y+36+save.y+save.h/2);
  assert(shell_menu_active() && menu.selection==1 && !strcmp(windows_desktop_name(2),"企劃"));
  assert(window_focus()==WIN_TERMINAL && windows_desktop_current()==1);
  draw(HEIGHT,getenv("AOS_DESKTOP_NAME_MENU"));
  // 在對話框按下取消，拖到另一個桌面上方才放開，不可切換或改變選取列。
  key(KEY_F2);
  struct ControlRect cancel=name_action(w,false), third=list_view_row(layout.list,2);
  pointer(editor->x+2+cancel.x+12,editor->y+36+cancel.y+12,true,true);
  pointer(third.x+46,third.y+12,true,true);
  pointer(third.x+46,third.y+12,false,true);
  assert(menu.open && menu.selection==1 && windows_desktop_current()==1);
  pointer(third.x+47,third.y+12,false,true);
  assert(menu.selection==2);
  key(KEY_UP);
  // 編輯到一半，另一個本機工具以相同版本先改名。不得覆寫或悄悄變更目標。
  key(KEY_F2);
  assert(!strcmp(desktop_clipboard_editor(),"企劃"));
  key(KEY_1);
  char raw[512], reply[WINDOWS_REPLY_LIMIT], stamp[DESKTOP_STAMP_BYTES], seq[ORDER_BYTES];
  desktop_order(seq);
  desktop_stamp(stamp);
  snprintf(raw,sizeof raw,"desktop\tv3\trename\t2\t%s\t書房",stamp);
  assert(windows_request(raw,reply,sizeof reply) && !strncmp(reply,"d3\t1\t3\t",7));
  assert(strstr(reply,"\t開發\t書房\t會議\n"));
  key(KEY_ENTER);
  assert(window_focus()==WIN_DESKTOP_NAME && !strcmp(windows_desktop_name(2),"書房"));
  draw(HEIGHT,getenv("AOS_DESKTOP_NAME_STALE"));
  key(KEY_ESCAPE);
  assert(menu.selection==0 && windows_desktop_current()==1);
  assert(windows_request(raw,reply,sizeof reply) && !strcmp(reply,"E\tdesktop-changed\n"));
  desktop_stamp(stamp);
  snprintf(raw,sizeof raw,"desktop\tv3\trename\t1\t%s\tbad\tname",stamp);
  assert(windows_request(raw,reply,sizeof reply) && !strcmp(reply,"E\tdesktop-name\n"));
  assert(windows_request("desktop\tv3\trename\t2\t",reply,sizeof reply) && !strcmp(reply,"E\tdesktop-changed\n"));
  assert(windows_request("desktop\tv2\tlist",reply,sizeof reply) && !strstr(reply,"開發"));
  assert(windows_request("desktop\tlist",reply,sizeof reply) && !strstr(reply,"開發"));
  assert(windows_desktop_reorder(3,1));
  assert(!strcmp(windows_desktop_name(1),"會議") && !strcmp(windows_desktop_name(2),"開發"));
  assert(windows_desktop_current()==2);
  key(KEY_HOME);
  key(KEY_F2);
  draw(HEIGHT,NULL);
  struct ControlRect clear=name_clear(w);
  tap(editor->x+2+clear.x+16,editor->y+36+clear.y+16);
  assert(!*desktop_clipboard_editor());
  desktop_clipboard_paste("前面有字但最後有空格 ");
  key(KEY_ENTER);
  assert(!strcmp(windows_desktop_name(1),"會議") && window_focus()==WIN_DESKTOP_NAME);
  tap(editor->x+2+clear.x+16,editor->y+36+clear.y+16);
  key(KEY_ENTER);
  assert(!*windows_desktop_name(1) && window_focus()==WIN_TERMINAL);
  key(KEY_F2);
  desktop_clipboard_paste("遠端");
  assert(windows_desktop_reorder(1,2));
  key(KEY_ENTER);
  assert(!strcmp(windows_desktop_name(1),"開發") && !*windows_desktop_name(2));
  key(KEY_ESCAPE);
  assert(windows_desktop_close(3) && windows_desktop_create_background());
  assert(!*windows_desktop_name(3));
  puts("單一及多桌面改名、中文輸入、鉛筆按鈕、F2、取消、清除、舊版相容、重排與編輯衝突通過。");
}

static void verify_desktop_order(void) {
  char before[ORDER_BYTES], after[ORDER_BYTES], reply[WINDOWS_REPLY_LIMIT];
  draw(HEIGHT,NULL);
  window_open(WIN_TERMINAL);
  assert(window_place(WIN_TERMINAL,WINDOW_MAXIMIZED));
  assert(windows_desktop_create());
  window_open(WIN_TIME);
  assert(windows_desktop_create());
  window_open(WIN_MONITOR);
  assert(windows_desktop_switch(1));
  assert(window_focus()==WIN_TERMINAL);
  desktop_order(before);
  struct LayoutHistory first=desktops[0].history;
  assert(first.cursor && first.steps[0]);
  int split=split_position(SPLIT_COLUMNS);
  assert(window_set_pinned(WIN_TERMINAL,true));
  assert(window_fullscreen_set(WIN_TERMINAL,true));
  assert(windows_desktop_reorder(1,3) && window_fullscreen_id()==WIN_TERMINAL);
  assert(windows_desktop_switch(1) && window_focus()==WIN_TIME && window_fullscreen_id()==WIN_NONE);
  assert(window_minimize(WIN_TIME));
  assert(windows_desktop_reorder(3,1) && windows_desktop_current()==2 && window_get(WIN_TIME)->minimized);
  assert(windows_desktop_switch(1) && window_fullscreen_id()==WIN_TERMINAL && window_get(WIN_TERMINAL)->pinned);
  assert(window_fullscreen_set(WIN_TERMINAL,false));
  assert(window_set_pinned(WIN_TERMINAL,false));
  desktop_shortcut(KEY_G,false);
  assert(shell_menu_active() && menu.page==MENU_VIRTUAL_DESKTOPS);
  draw(HEIGHT,getenv("AOS_DESKTOP_ORDER_BEFORE"));
  on_key(KEY_LEFT_SHIFT,true);
  key(KEY_UP);
  assert(menu.selection==0 && windows_desktop_current()==1);
  key(KEY_DOWN);
  on_key(KEY_LEFT_SHIFT,false);
  draw(HEIGHT,getenv("AOS_DESKTOP_ORDER_AFTER"));
  assert(menu.selection==1 && windows_desktop_current()==2 && window_focus()==WIN_TERMINAL);
  assert(window_desktop(WIN_TIME)==1 && window_desktop(WIN_MONITOR)==3);
  assert(desktops[1].history.steps[0]==first.steps[0] && split_position(SPLIT_COLUMNS)==split);
  struct MenuLayout layout=menu_layout(HEIGHT);
  struct ControlRect top=list_view_row(layout.list,0), last=list_view_row(layout.list,2);
  int up=last.x+last.w-DESKTOP_ARROW-10, down=last.x+last.w-10, x=last.x+45;
  assert(shell_menu_tap(up,last.y+10,HEIGHT));
  assert(window_desktop(WIN_MONITOR)==2 && windows_desktop_current()==3);
  struct ControlRect mid=list_view_row(layout.list,1);
  assert(shell_menu_motion(down,mid.y+10,true,HEIGHT));
  assert(shell_menu_motion(down,mid.y+10,false,HEIGHT));
  assert(window_desktop(WIN_MONITOR)==3 && window_desktop(WIN_TERMINAL)==2);
  assert(shell_menu_motion(x,top.y+10,true,HEIGHT));
  assert(shell_menu_motion(x,last.y+10,true,HEIGHT));
  draw(HEIGHT,getenv("AOS_DESKTOP_ORDER_DRAG"));
  assert(shell_menu_motion(x,last.y+10,false,HEIGHT));
  assert(window_desktop(WIN_TIME)==3 && window_desktop(WIN_MONITOR)==2 && window_desktop(WIN_TERMINAL)==1);
  assert(windows_desktop_current()==1 && window_focus()==WIN_TERMINAL);
  assert(shell_menu_motion(x,mid.y+10,true,HEIGHT));
  assert(shell_menu_motion(x-200,last.y+10,false,HEIGHT));
  assert(window_desktop(WIN_MONITOR)==2 && windows_desktop_current()==1);
  // 另一個用戶端在按下與放開之間重排，不能誤觸被替換的項目。
  assert(shell_menu_motion(down,mid.y+10,true,HEIGHT));
  assert(windows_desktop_reorder(3,2));
  assert(shell_menu_motion(down,mid.y+10,false,HEIGHT));
  assert(window_desktop(WIN_TIME)==2 && window_desktop(WIN_MONITOR)==3 && shell_menu_active());
  shell_menu_close();
  desktop_order(after);
  assert(!strcmp(before,after));
  assert(!windows_desktop_reorder(0,1) && !windows_desktop_reorder(1,4));
  assert(windows_request("desktop\tv2\treorder\t1\t3\told",reply,sizeof reply) && !strcmp(reply,"E\tdesktop-order\n"));
  assert(windows_request("desktop\tv2\treorder\t1\t",reply,sizeof reply) && !strcmp(reply,"E\tdesktop-number\n"));
  assert(windows_request("desktop\tv2\tlist",reply,sizeof reply) && strstr(reply,before));
  assert(windows_request("desktop\tlist",reply,sizeof reply) && !strncmp(reply,"d1\t1\t3\n",7));
  occlusion_test_composition(true);
  assert(windows_desktop_reorder(1,3));
  occlusion_test_composition(false);
  assert(windows_desktop_current()==3 && window_focus()==WIN_TERMINAL);
  assert(windows_request("undo-layout\tterminal",reply,sizeof reply) && windows[WIN_TERMINAL].placement!=WINDOW_MAXIMIZED);
  assert(windows_request("redo-layout\tterminal",reply,sizeof reply) && windows[WIN_TERMINAL].placement==WINDOW_MAXIMIZED);
  for (int n=3;n<VIRTUAL_DESKTOP_LIMIT;++n) assert(windows_desktop_create_background());
  assert(windows_desktop_reorder(3,8) && windows_desktop_current()==8 && window_focus()==WIN_TERMINAL);
  desktop_order(before);
  assert(strlen(before)==ORDER_BYTES-1);
  for (unsigned i=1;i<=8;++i) {
    for (unsigned j=1;j<=8;++j) {
      assert(windows_desktop_reorder(i,j));
      assert(window_focus()==WIN_TERMINAL && window_desktop(WIN_TERMINAL)==windows_desktop_current());
      assert(windows_desktop_reorder(j,i));
      desktop_order(after);
      assert(!strcmp(before,after));
    }
  }
  assert(windows_desktop_close(4) && windows_desktop_create_background());
  desktop_order(after);
  assert(strcmp(before,after) && windows_desktop_current()==7 && window_desktop(WIN_TERMINAL)==7);
  puts("八桌面 64 組跨位重排、原生按鍵與指標、按住期間順序變動、焦點與復原紀錄通過。");
}

static void verify_virtual_desktop_ipc(void) {
  draw(SPLIT_HEIGHT,NULL);
  remember_split(SPLIT_COLUMNS,WIDTH/3,current_desktop);
  window_open(WIN_TERMINAL);
  desktop_open_start();
  FILE *ready = fopen("/tmp/desktops-ready","w");
  assert(ready && !fclose(ready));
  uint64_t end = hal.millis()+18000;
  while (hal.millis() < end && access("/tmp/desktops-done",F_OK)) {
    struct pollfd waiters[DESKTOP_OPEN_FDS];
    desktop_open_waiters(waiters);
    poll(waiters,DESKTOP_OPEN_FDS,20);
    desktop_open_poll(waiters,hal.millis(),access("/tmp/desktops-lock",F_OK) != 0);
  }
  assert(!access("/tmp/desktops-done",F_OK));
  assert(windows_desktop_count() == 1 && window_desktop(WIN_TERMINAL) == 1);
}

int main(int argc,char **argv) {
  if (getenv("AOS_WINDOW_FRAME_SMOKE")) {
    verify_window_outline();
    return 0;
  }
  assert(argc == 2 && linux_font_load(argv[1]) >= 2);
  desktop_set_language(1);
  on_frame('@',"advanced");
  draw(HEIGHT,NULL);
  window_close(WIN_WIFI);
  assert(!windows_switcher_available());
  if (getenv("AOS_DRAG_WORKSPACE_SMOKE")) {
    verify_drag_workspace_change();
    puts("工作區變動時的拖曳、邊界、復原與取消均通過。");
    return 0;
  }
  if (getenv("AOS_RAM_CACHE_SMOKE")) {
    draw(800,NULL);
    assert(shell_settings_open_page("ram-cache") && cache_page);
    const struct Window *win = window_get(WIN_SETTINGS);
    int width = win->w-4;
    key(KEY_HOME);
    key(KEY_LEFT);
    assert(cache_choice==64);
    for (int i=0;i<4;i++) {
      struct ControlRect r = cache_button(width,i);
      shell_settings_tap(r.x+5,r.y+5,width,win->h-40);
      assert(cache_choice==(unsigned)(i+1)*64);
    }
    key(KEY_RIGHT);
    assert(cache_choice==256);
    key(KEY_LEFT);
    assert(cache_choice==255);
    draw(800,getenv("AOS_RAM_CACHE_SHOT"));
    key(KEY_ESCAPE);
    assert(!cache_page && win->open);
    struct SettingsMatch found[4];
    assert(shell_settings_find("ramdisk",found,4) && !strcmp(found[0].id,"ram-cache"));
    return 0;
  }
  if (getenv("AOS_SETTINGS_OVERVIEW_SMOKE")) {
    draw(800,NULL);
    window_open(WIN_SETTINGS);
    draw(800,getenv("AOS_SETTINGS_OVERVIEW_SHOT"));
    const struct Window *win = window_get(WIN_SETTINGS);
    struct SettingsLayout wide = settings_layout(win->w-4,win->h-40);
    assert(wide.grid.columns == 2 && !wide.bar.last);
    struct SettingsLayout narrow = settings_layout(360,420);
    assert(narrow.grid.columns == 1 && narrow.bar.last);
    for (int i=0; i<LENGTH(settings); ++i) {
      struct ControlRect a = settings_card(wide,i), b = settings_card(wide,i^1);
      assert(a.y == b.y && a.h == b.h && a.y+a.h <= wide.pane.y+wide.pane.h);
      if (i) {
        struct ControlRect prev = settings_card(narrow,i-1), next = settings_card(narrow,i);
        assert(prev.x == next.x && prev.y+prev.h < next.y);
      }
    }
    windows_size(380,480);
    assert(settings_columns(win->w-4) == 1);
    key(KEY_HOME);
    for (int j=0;j<settings[SETTINGS_CONNECTIONS].count;j++) key(KEY_DOWN);
    assert(settings_focus_group == SETTINGS_INTERACTION && settings_focus_row == 0);
    key(KEY_UP);
    assert(settings_focus_group == SETTINGS_CONNECTIONS && settings_focus_row == settings[0].count-1);
    key(KEY_END);
    assert(settings_offset > 0);
    key(KEY_HOME);
    window_close(WIN_SETTINGS);
    verify_settings_navigation();
    verify_settings_search();
    return 0;
  }
  on_key(KEY_LEFT_ALT,true);
  key(KEY_TAB);
  on_key(KEY_LEFT_ALT,false);
  assert(!windows_switcher_active() && window_focus() == WIN_NONE);
  if (getenv("AOS_SWITCHER_PAGE_SMOKE")) {
    verify_switcher_pages();
    puts("視窗切換器翻頁、數字選取與焦點切換通過");
    return 0;
  }
  if (getenv("AOS_WIDGET_CURSOR_SMOKE")) {
    on_frame('@',"desktop");
    occlusion_begin(canvas,WIDTH,HEIGHT);
    occlusion_draw_scene();
    struct ControlRect r=widget_face(pointer_scene.widgets[THEME_WIDGET_AGENT]);
    assert(r.w>100 && r.h>50);
    int x=r.x,y=r.y,right=x+r.w-1,bottom=y+r.h-1;
    assert(occlusion_pointer_at(x,y)==POINTER_NW_SE);
    assert(occlusion_pointer_at(right,bottom)==POINTER_NW_SE);
    assert(occlusion_pointer_at(right,y)==POINTER_NE_SW);
    assert(occlusion_pointer_at(x,bottom)==POINTER_NE_SW);
    assert(occlusion_pointer_at(x,y+30)==POINTER_HORIZONTAL);
    assert(occlusion_pointer_at(x+40,bottom)==POINTER_VERTICAL);
    struct ControlRect close=widget_remove_box(r);
    assert(occlusion_pointer_at(close.x+8,close.y+12)==POINTER_HAND);
    assert(occlusion_pointer_at(close.x-10,close.y+10)==POINTER_MOVE);
    assert(occlusion_pointer_at(pointer_scene.prompt.x+5,pointer_scene.prompt.y+5)==POINTER_TEXT);
    desktop_design_tap(right,bottom,WIDTH,BODY,true);
    assert(occlusion_pointer_at(x,y+30)==POINTER_NW_SE);
    desktop_design_cancel_press();
    desktop_design_tap(close.x-10,close.y+10,WIDTH,BODY,true);
    assert(occlusion_pointer_at(x,y+30)==POINTER_MOVE);
    desktop_design_cancel_press();
    assert(occlusion_pointer_at(x,y+30)==POINTER_HORIZONTAL);
    on_frame('@',"advanced");
    assert(desktop_design_cursor(x,y+30)==POINTER_ARROW);
    puts("桌面元件四角、邊界、移動、移除、文字及取消操作通過。");
    return 0;
  }
  if (getenv("AOS_INPUT_CURSOR_SMOKE")) {
    occlusion_draw_scene();
    struct ControlRect blank=occlusion_text_box(WIN_NONE);
    assert(blank.w>0 && blank.h>0 && occlusion_pointer_at(blank.x+4,blank.y+4)==POINTER_TEXT);
    char *draft=desktop_clipboard_editor();
    assert(draft && !*draft);
    strcpy(draft,"第一行\n第二行");
    occlusion_draw_scene();
    struct ControlRect multi=occlusion_text_box(WIN_NONE);
    assert(multi.h>blank.h);
    assert(occlusion_pointer_at(multi.x+4,multi.y+3)==POINTER_TEXT);
    assert(occlusion_pointer_at(multi.x+4,multi.y+multi.h-3)==POINTER_TEXT);
    assert(!strcmp(draft,"第一行\n第二行"));
    *draft=0;
    clipboard_history_enable(false);
    window_open(WIN_CLIPBOARD_HISTORY);
    occlusion_draw_scene();
    assert(!occlusion_text_box(WIN_CLIPBOARD_HISTORY).w);
    window_close(WIN_CLIPBOARD_HISTORY);
    clipboard_history_enable(true);
    enum WinId ids[]={WIN_QUICK_LAUNCH,WIN_CLIPBOARD_HISTORY,WIN_CHARACTERS,WIN_TOOL_LOG};
    for (unsigned i=0;i<sizeof ids/sizeof ids[0];++i) {
      window_open(ids[i]);
      if (ids[i]==WIN_TOOL_LOG) tool_catalog_open();
      occlusion_draw_scene();
      struct ControlRect field=occlusion_text_box(ids[i]);
      if (!field.w) fprintf(stderr,"缺少輸入區域 %s\n",window_title(ids[i]));
      assert(field.w>0 && field.h>0);
      int x=field.x+field.w/2, y=field.y+field.h/2;
      assert(occlusion_pointer_at(x,y)==POINTER_TEXT);
      assert(occlusion_pointer_at(x,field.y+field.h)!=POINTER_TEXT);
      assert(window_focus()==ids[i]);
      if (ids[i]==WIN_QUICK_LAUNCH) {
        window_open(WIN_CALCULATOR);
        windows[WIN_CALCULATOR].x=x-60;
        windows[WIN_CALCULATOR].y=y-50;
        occlusion_draw_scene();
        assert(window_at(x,y)==WIN_CALCULATOR && occlusion_pointer_at(x,y)!=POINTER_TEXT);
        window_close(WIN_CALCULATOR);
        occlusion_draw_scene();
        assert(occlusion_pointer_at(x,y)==POINTER_TEXT);
      }
      struct ControlRect close=occlusion_hint_box(ids[i],T_window_close);
      assert(occlusion_pointer_at(close.x+close.w/2,close.y+close.h/2)==POINTER_HAND);
      window_close(ids[i]);
      occlusion_draw_scene();
      assert(occlusion_pointer_at(x,y)!=POINTER_TEXT);
    }
    window_open(WIN_CALCULATOR);
    occlusion_draw_scene();
    const struct Window *win=window_get(WIN_CALCULATOR);
    assert(occlusion_pointer_at(win->x+42,win->y+100)==POINTER_TEXT);
    assert(occlusion_pointer_at(win->x,win->y+100)==POINTER_HORIZONTAL);
    assert(windows_press(win->x+50,win->y+18,NULL));
    assert(occlusion_pointer_at(win->x+42,win->y+100)==POINTER_MOVE);
    puts("多行草稿、搜尋欄、視窗遮擋、計算機、關閉按鈕、視窗邊緣與拖曳指標通過。");
    return 0;
  }
  if (getenv("AOS_QUICK_GROUP_SMOKE")) {
    char reply[2048];
    assert(quick_launch_shortcuts_request("search\tquick-launch-group",reply,sizeof reply) &&
           strstr(reply,"F6"));
    window_open(WIN_TERMINAL);
    quick_launch_open();
    desktop_clipboard_paste("calculator");
    draw(HEIGHT,NULL);
    occlusion_draw_scene();
    struct ControlRect pick = occlusion_hint_box(WIN_QUICK_LAUNCH,T_quick_launch_group_toggle);
    struct ControlRect add = occlusion_hint_box(WIN_QUICK_LAUNCH,T_quick_launch_background);
    assert(pick.w==36 && pick.x+pick.w < add.x);
    tap(pick.x+18,pick.y+18);
    occlusion_draw_scene();
    assert(occlusion_hint_box(WIN_QUICK_LAUNCH,T_quick_launch_group_remove).x==pick.x);
    struct ControlRect clear = occlusion_hint_box(WIN_QUICK_LAUNCH,T_quick_launch_group_clear);
    assert(clear.w==40);
    tap(clear.x+20,clear.y+17);
    occlusion_draw_scene();
    assert(occlusion_hint_box(WIN_QUICK_LAUNCH,T_quick_launch_group_toggle).w==36);
    key(KEY_F6);
    key(KEY_F6);
    key(KEY_F6);
    strcpy(quick_launch_editor(),"clock");
    draw(HEIGHT,NULL);
    key(KEY_F6);
    occlusion_draw_scene();
    struct ControlRect launch = occlusion_hint_box(WIN_QUICK_LAUNCH,T_quick_launch_group_open);
    assert(launch.w==40 && launch.x>clear.x+clear.w && windows_desktop_count()==1);
    tap(launch.x+20,launch.y+17);
    assert(window_desktop(WIN_CALCULATOR)==2 && window_desktop(WIN_TIME)==2 &&
           windows_desktop_current()==1 && window_focus()==WIN_TERMINAL);
    quick_launch_open();
    desktop_clipboard_paste("hardware");
    draw(HEIGHT,NULL);
    key(KEY_F6);
    key(KEY_ESCAPE);
    quick_launch_open();
    desktop_clipboard_paste("text editor");
    draw(HEIGHT,NULL);
    key(KEY_F6);
    strcpy(quick_launch_editor(),"developer");
    draw(HEIGHT,NULL);
    key(KEY_F6);
    strcpy(quick_launch_editor(),"unmatched-query-9587");
    draw(HEIGHT,NULL);
    on_key(KEY_LEFT_SHIFT,true);
    key(KEY_ENTER);
    on_key(KEY_LEFT_SHIFT,false);
    assert(window_desktop(WIN_TEXT_EDITOR)==3 && window_desktop(WIN_DEVELOPMENT)==3 &&
           !window_get(WIN_HARDWARE)->open && windows_desktop_current()==1 && window_focus()==WIN_TERMINAL);
    quick_launch_open();
    desktop_clipboard_paste("calculator");
    draw(HEIGHT,NULL);
    key(KEY_F6);
    strcpy(quick_launch_editor(),"hardware");
    draw(HEIGHT,NULL);
    occlusion_draw_scene();
    assert(occlusion_hint_box(WIN_QUICK_LAUNCH,T_quick_launch_group_mixed).w==36);
    key(KEY_F6);
    strcpy(quick_launch_editor(),"text editor");
    draw(HEIGHT,NULL);
    key(KEY_F6);
    occlusion_draw_scene();
    launch = occlusion_hint_box(WIN_QUICK_LAUNCH,T_quick_launch_group_move);
    assert(launch.w==40);
    tap(launch.x+20,launch.y+17);
    assert(window_desktop(WIN_CALCULATOR)==4 && window_desktop(WIN_TEXT_EDITOR)==4 &&
           window_desktop(WIN_TIME)==2 && window_desktop(WIN_DEVELOPMENT)==3 &&
           !window_get(WIN_HARDWARE)->open && windows_desktop_current()==1 && window_focus()==WIN_TERMINAL);
    draw(SPLIT_HEIGHT,NULL);
    int original = split_position(SPLIT_COLUMNS);
    quick_launch_open();
    strcpy(quick_launch_editor(),"calculator");
    draw(SPLIT_HEIGHT,NULL);
    key(KEY_F6);
    strcpy(quick_launch_editor(),"text editor");
    draw(SPLIT_HEIGHT,NULL);
    key(KEY_F6);
    occlusion_draw_scene();
    assert(quick_launch_shortcuts_request("search\tquick-launch-group-first",reply,sizeof reply) &&
           strstr(reply,"Shift+F6"));
    struct ControlRect first = occlusion_hint_box(WIN_QUICK_LAUNCH,T_quick_launch_group_first);
    struct ControlRect remove = occlusion_hint_box(WIN_QUICK_LAUNCH,T_quick_launch_group_remove);
    assert(first.w==36 && first.x+first.w<remove.x);
    tap(first.x+18,first.y+18);
    occlusion_draw_scene();
    assert(!occlusion_hint_box(WIN_QUICK_LAUNCH,T_quick_launch_group_first).w);
    struct ControlRect pair = occlusion_hint_box(WIN_QUICK_LAUNCH,T_window_pair_columns);
    assert(pair.w==40);
    tap(pair.x+20,pair.y+17);
    assert(window_focus()==WIN_TERMINAL && windows_desktop_current()==1 && windows_desktop_count()==4);
    assert(windows[WIN_TEXT_EDITOR].placement==WINDOW_LEFT && windows[WIN_CALCULATOR].placement==WINDOW_RIGHT);
    assert(split_position(SPLIT_COLUMNS)==original);
    assert(windows_request("pair\trows\tcalculator\tclock",reply,sizeof reply) && !strcmp(reply,"E\tunavailable\n"));
    assert(windows[WIN_CALCULATOR].placement==WINDOW_RIGHT);
    while (windows_desktop_count()<VIRTUAL_DESKTOP_LIMIT) assert(windows_desktop_create_background());
    quick_launch_open();
    strcpy(quick_launch_editor(),"text editor");
    draw(SPLIT_HEIGHT,NULL);
    key(KEY_F6);
    strcpy(quick_launch_editor(),"calculator");
    draw(SPLIT_HEIGHT,NULL);
    key(KEY_F6);
    on_key(KEY_LEFT_SHIFT,true);
    key(KEY_F6);
    key(KEY_F6); // 已在首位時維持原順序
    on_key(KEY_LEFT_SHIFT,false);
    key(KEY_F8);
    assert(window_focus()==WIN_TERMINAL && windows_desktop_current()==1 && windows_desktop_count()==8);
    assert(windows[WIN_CALCULATOR].placement==WINDOW_TOP && windows[WIN_TEXT_EDITOR].placement==WINDOW_BOTTOM);
    assert(window_desktop(WIN_TEXT_EDITOR)==4 && window_desktop(WIN_CALCULATOR)==4);
    for (int action=0;action<4;action++) {
      quick_launch_open();
      strcpy(quick_launch_editor(),"calculator");
      draw(SPLIT_HEIGHT,NULL);
      key(KEY_F6);
      occlusion_draw_scene();
      const unsigned hints[]={T_quick_background_center,T_quick_background_restore_center,
                              T_quick_background_maximize,T_quick_background_restore_max};
      struct ControlRect button=occlusion_hint_box(WIN_QUICK_LAUNCH,hints[action]);
      assert(button.w==40);
      if (action<2) tap(button.x+20,button.y+17);
      else key(KEY_F8);
      const enum WindowPlacement modes[]={WINDOW_CENTER,WINDOW_FLOATING,WINDOW_MAXIMIZED,WINDOW_FLOATING};
      assert(windows[WIN_CALCULATOR].placement==modes[action]);
      assert(window_focus()==WIN_TERMINAL && windows_desktop_current()==1 && windows_desktop_count()==8);
    }
    keyboard_toggle();
    assert(keyboard_visible());
    occlusion_test_composition(true);
    remember_split(SPLIT_COLUMNS,WIDTH/3,current_desktop);
    original = split_position(SPLIT_COLUMNS);
    assert(windows_request("pair\tcolumns\tcalculator\ttext-editor",reply,sizeof reply));
    int actual = 0;
    assert(sscanf(reply,"a\tcolumns\tcalculator\ttext-editor\t%d",&actual)==1);
    assert(actual==split_position_on(SPLIT_COLUMNS,3) && actual!=original);
    assert(window_focus()==WIN_TERMINAL && keyboard_visible() && split_position(SPLIT_COLUMNS)==original);
    struct Window *calc=&windows[WIN_CALCULATOR];
    struct RectBounds saved=restore_bounds(calc);
    assert(windows_request("tile\tcalculator\tcenter",reply,sizeof reply) && calc->placement==WINDOW_CENTER);
    assert(windows_request("tile\tcalculator\tleft",reply,sizeof reply) && calc->placement==WINDOW_LEFT);
    assert(calc->x+calc->w==actual-SPLIT_GAP && split_position(SPLIT_COLUMNS)==original);
    assert(window_focus()==WIN_TERMINAL && keyboard_visible() && windows_desktop_current()==1);
    desktops[3].fullscreen=WIN_TEXT_EDITOR;
    assert(windows_request("tile\tcalculator\tmaximized",reply,sizeof reply) && !strcmp(reply,"E\tunavailable\n"));
    assert(calc->placement==WINDOW_LEFT);
    desktops[3].fullscreen=WIN_NONE;
    calc->minimized=true;
    assert(windows_request("tile\tcalculator\tfloating",reply,sizeof reply) && calc->minimized);
    assert(calc->placement==WINDOW_FLOATING && calc->x==saved.left && calc->y==saved.top);
    assert(calc->w==saved.right-saved.left && calc->h==saved.bottom-saved.top);
    occlusion_test_composition(false);
    keyboard_toggle();
    puts("快速搜尋的背景群組開啟、搬移、觸控並排與八桌面鍵盤重排通過。");
    return 0;
  }
  if (getenv("AOS_QUICK_BACKGROUND_SMOKE")) {
    char reply[2048];
    assert(quick_launch_shortcuts_request("search\tquick-launch-background",reply,sizeof reply) &&
           strstr(reply,"Shift+Enter"));
    window_open(WIN_TERMINAL);
    quick_launch_open();
    desktop_clipboard_paste("calculator");
    draw(HEIGHT,NULL);
    occlusion_draw_scene();
    struct ControlRect add = occlusion_hint_box(WIN_QUICK_LAUNCH,T_quick_launch_background);
    assert(add.w==36 && add.h==36);
    tap(add.x+18,add.y+18);
    assert(window_desktop(WIN_CALCULATOR)==2 && windows_desktop_current()==1 && window_focus()==WIN_TERMINAL);
    quick_launch_open();
    desktop_clipboard_paste("calculator");
    draw(HEIGHT,NULL);
    occlusion_draw_scene();
    add = occlusion_hint_box(WIN_QUICK_LAUNCH,T_quick_launch_already_open);
    assert(add.w==36);
    tap(add.x+18,add.y+18);
    assert(window_focus()==WIN_QUICK_LAUNCH && windows_desktop_count()==2 && windows_desktop_current()==1);
    key(KEY_ENTER);
    assert(window_focus()==WIN_CALCULATOR && windows_desktop_current()==2);
    assert(windows_desktop_switch(1));
    quick_launch_open();
    desktop_clipboard_paste("clock");
    draw(HEIGHT,NULL);
    on_key(KEY_LEFT_SHIFT,true);
    key(KEY_ENTER);
    on_key(KEY_LEFT_SHIFT,false);
    assert(window_desktop(WIN_TIME)==3 && windows_desktop_current()==1 && window_focus()==WIN_TERMINAL);
    const char *queries[] = {"text editor","developer"};
    const enum WinId targets[] = {WIN_TEXT_EDITOR,WIN_DEVELOPMENT};
    for (unsigned i=0;i<sizeof targets/sizeof *targets;++i) {
      quick_launch_open();
      desktop_clipboard_paste(queries[i]);
      draw(HEIGHT,NULL);
      on_key(KEY_LEFT_SHIFT,true);
      key(KEY_ENTER);
      on_key(KEY_LEFT_SHIFT,false);
      assert(window_desktop(targets[i])==4+i && windows_desktop_current()==1 && window_focus()==WIN_TERMINAL);
    }
    while (windows_desktop_count()<VIRTUAL_DESKTOP_LIMIT) assert(windows_desktop_create_background());
    quick_launch_open();
    desktop_clipboard_paste("hardware");
    draw(HEIGHT,NULL);
    occlusion_draw_scene();
    assert(occlusion_hint_box(WIN_QUICK_LAUNCH,T_quick_launch_desktop_limit).w==36);
    on_key(KEY_LEFT_SHIFT,true);
    key(KEY_ENTER);
    on_key(KEY_LEFT_SHIFT,false);
    assert(window_focus()==WIN_QUICK_LAUNCH && !window_get(WIN_HARDWARE)->open &&
           windows_desktop_count()==VIRTUAL_DESKTOP_LIMIT && windows_desktop_current()==1);
    puts("快速搜尋的背景啟動按鈕、快捷鍵、焦點還原、重複啟動和桌面上限通過。");
    return 0;
  }
  if (getenv("AOS_BACKGROUND_OPEN_SMOKE")) {
    const enum WinId apps[] = {WIN_CALCULATOR,WIN_TIME,WIN_FILES,WIN_TERMINAL,WIN_MONITOR,WIN_HARDWARE,WIN_TEXT_EDITOR,WIN_DEVELOPMENT};
    char request[80],reply[WINDOWS_REPLY_LIMIT];
    for (unsigned i=0;i<sizeof apps/sizeof *apps;++i) {
      enum WinId id=apps[i];
      occlusion_test_composition(true);
      unsigned target = i+2 <= VIRTUAL_DESKTOP_LIMIT ? i+2 : 2;
      snprintf(request,sizeof request,"desktop\topen\t%s\t%s",window_key(id),target==i+2 ? "new" : "2");
      assert(windows_request(request,reply,sizeof reply) && !strncmp(reply,"d1\t1\t",5));
      occlusion_test_composition(false);
      if (id==WIN_TEXT_EDITOR) assert(text_editor_editing());
      assert(window_focus()==WIN_NONE && window_desktop(id)==target && !window_content_visible(id));
      assert(windows_desktop_switch(target) && window_focus()==id);
      draw(HEIGHT,NULL);
      assert(windows_desktop_switch(1) && window_focus()==WIN_NONE);
    }
    puts("八種背景程式的桌面歸屬、切換焦點與繪製通過。");
    return 0;
  }
  if (getenv("AOS_DESKTOP_NAMES_SMOKE")) {
    verify_desktop_names();
    return 0;
  }
  if (getenv("AOS_DESKTOP_ORDER_SMOKE")) {
    verify_desktop_order();
    return 0;
  }
  if (getenv("AOS_VIRTUAL_DESKTOP_UI_SMOKE")) {
    verify_virtual_desktops();
    return 0;
  }
  if (getenv("AOS_VIRTUAL_DESKTOP_IPC")) {
    verify_virtual_desktop_ipc();
    return 0;
  }
  if (getenv("AOS_SETTINGS_SEARCH_UI_SMOKE")) {
    verify_settings_navigation();
    verify_settings_search();
    return 0;
  }
  if (getenv("AOS_SHORTCUTS_UI_SMOKE")) {
    verify_shortcut_guide();
    verify_language_navigation();
    return 0;
  }
  if (getenv("AOS_SYSTEM_SUBMENU_SMOKE")) {
    verify_system_menu_scroll();
    return 0;
  }
  if (getenv("AOS_WINDOW_RESTORE_SMOKE")) {
    verify_restore_after_reopen();
    return 0;
  }
  if (getenv("AOS_WINDOW_UNDO")) {
    verify_layout_undo();
    return 0;
  }
  if (getenv("AOS_WINDOW_SWAP")) {
    verify_window_swap();
    return 0;
  }
  if (getenv("AOS_WINDOW_PAIR_SMOKE")) {
    verify_window_pair();
    return 0;
  }
  if (getenv("AOS_WINDOW_GROUPS")) {
    verify_window_groups();
    return 0;
  }
  if (getenv("AOS_WINDOW_THIRDS")) {
    verify_window_thirds();
    return 0;
  }
  if (getenv("AOS_WINDOW_CENTER")) {
    verify_center_window();
    return 0;
  }
  if (getenv("AOS_WINDOW_OTHERS")) {
    draw(HEIGHT,NULL);
    window_open(WIN_CALCULATOR);
    assert(window_minimize(WIN_CALCULATOR));
    window_open(WIN_TIME);
    assert(window_set_pinned(WIN_TIME,true));
    window_open(WIN_TERMINAL);
    assert(windows_other_action(false)==OTHERS_MINIMIZE);
    arrange_key(KEY_HOME);
    assert(windows[WIN_TIME].minimized && windows[WIN_CALCULATOR].minimized);
    assert(window_focus()==WIN_TERMINAL && windows_other_action(false)==OTHERS_RESTORE);
    linux_status_tap(16,WIDTH);
    choose_workspace_item(MENU_OTHER_WINDOWS);
    assert(!windows[WIN_TIME].minimized && windows[WIN_TIME].pinned);
    assert(windows[WIN_CALCULATOR].minimized && window_focus()==WIN_TERMINAL);
    linux_status_tap(16,WIDTH);
    choose_workspace_item(MENU_OTHER_WINDOWS);
    assert(windows[WIN_TIME].minimized);
    window_open(WIN_TIME);
    assert(window_minimize(WIN_TIME));
    assert(!windows_other_action(false));
    window_open(WIN_TIME);
    arrange_key(KEY_HOME);
    assert(windows[WIN_TERMINAL].minimized);
    window_close(WIN_TERMINAL);
    assert(!windows_other_action(false));
    puts("快捷鍵、選單、置頂、事先最小化與手動還原通過");
    return 0;
  }
  if (getenv("AOS_WINDOW_PAIR_IPC")) {
    verify_window_pair_ipc();
    return 0;
  }
  verify_window_outline();
  const char *desktop_path = getenv("AOS_DESKTOP_FOLDER_SMOKE");
  if (desktop_path) {
    verify_desktop_folder(desktop_path);
    return 0;
  }
  bool language = getenv("AOS_LANGUAGE_SETTINGS_IPC") != NULL;
  const bool shortcuts = getenv("AOS_SHORTCUTS_IPC") != NULL;
  const bool recents = getenv("AOS_RECENTS_IPC") != NULL;
  if (language || shortcuts || recents || getenv("AOS_SETTINGS_IPC")) {
    verify_settings_ipc(language,shortcuts,recents);
    return 0;
  }
  if (getenv("AOS_COMPACT_SWITCH_SMOKE")) {
    verify_compact_switch();
    return 0;
  }
  if (getenv("AOS_FIREWALL_EDITOR_SMOKE")) {
    verify_firewall_editor();
    return 0;
  }
  if (getenv("AOS_ANDROID_UI_SMOKE")) {
    const char *apk=getenv("AOS_ANDROID_UI_SMOKE");
    desktop_open_start();
    pid_t cli=fork();
    assert(cli>=0);
    if (!cli) {
      unsetenv("DISPLAY");
      unsetenv("WAYLAND_DISPLAY");
      const char *mcp=getenv("AOS_ANDROID_MCP_SMOKE");
      if (mcp) execl("/bin/sh","sh",mcp,"launch",(char *)NULL);
      else execl("/opt/agenticos/agenticos","agenticos","--android",apk,(char *)NULL);
      _exit(127);
    }
    int status=0;
    bool received=false;
    for (unsigned i=0;i<100 && !received;++i) {
      struct pollfd fds[DESKTOP_OPEN_FDS];
      desktop_open_waiters(fds);
      assert(poll(fds,DESKTOP_OPEN_FDS,50)>=0 || errno==EINTR);
      desktop_open_poll(fds,i*50,true);
      received=waitpid(cli,&status,WNOHANG)==cli;
    }
    assert(received && WIFEXITED(status) && WEXITSTATUS(status)==0 && window_focus()==WIN_ANDROID);
    struct RemoteViewer *viewer=remote_viewer(WIN_ANDROID);
    const struct Window *w=window_get(WIN_ANDROID);
    assert(remote_viewer_fd(viewer)>=0 && !android_open(apk));
    window_open(WIN_WIFI);
    assert(window_focus()==WIN_WIFI && window_focus_excluding(WIN_WIFI)==WIN_ANDROID);
    window_close(WIN_WIFI);
    assert(window_focus()==WIN_ANDROID);
    bool drawn=false;
    const char *duration=getenv("AOS_ANDROID_OBSERVE");
    bool observe=duration!=NULL;
    long seconds=observe ? strtol(duration,NULL,10) : 0;
    if (seconds<2 || seconds>180) seconds=30;
    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC,&start);
    for (int i=0;i<(observe ? seconds*100 : 220) && remote_viewer_fd(viewer)>=0;++i) {
      struct pollfd state={remote_viewer_fd(viewer),POLLIN,0};
      int ready=poll(&state,1,100);
      remote_viewer_poll(viewer,ready>0 ? state.revents : 0,true);
      draw(HEIGHT,NULL);
      struct timespec now;
      clock_gettime(CLOCK_MONOTONIC,&now);
      if (observe) {
        if (now.tv_sec-start.tv_sec>=seconds) break;
        continue;
      }
      if (now.tv_sec-start.tv_sec<3) continue;
      // AdaptiveIconDemo 在兩個引擎都要顯示藍圓，另核對各自的底色。
      int blue=0, red=0;
      for (int y=w->y+70;y<w->y+w->h-40;y+=4)
        for (int x=w->x+8;x<w->x+w->w/2;x+=4) {
          uint32_t rgb=pixels[(y+LINUX_STATUS_HEIGHT)*WIDTH+x]&0xffffff;
          if (rgb==0x0000ff) ++blue;
          if (rgb==0xff0000) ++red;
        }
      bool shiraz=getenv("AOS_ANDROID_SHIRAZ_SMOKE")!=NULL;
      if (blue>150 && (shiraz ? red==0 : red>30)) {
        uint32_t lower=pixels[(w->y+LINUX_STATUS_HEIGHT+w->h-80)*WIDTH+w->x+w->w/2];
        assert((lower&0xffffff)>0xe0e0e0);
        drawn=true;
        break;
      }
    }
    draw(HEIGHT,getenv("AOS_ANDROID_CAPTURE"));
    char summary[256];
    assert(android_session_status(summary,sizeof summary)>0);
    printf("Android session %s\n",summary);
    const char *reason=getenv("AOS_ANDROID_EXPECT_END");
    if (reason) {
      char match[64];
      assert(strlen(reason)<32);
      snprintf(match,sizeof match,"\"end_reason\":\"%s\"",reason);
      assert(strstr(summary,match) && remote_viewer_fd(viewer)<0);
    }
    if (drawn) {
      assert(strstr(summary,"\"state\":\"streaming\"") && strstr(summary,"\"black_frame\":false"));
      assert(!strstr(summary,"\"frames\":0,"));
    }
    if (getenv("AOS_ANDROID_NOTICE")) {
      assert(strstr(summary,"\"black_frame\":true") && strstr(summary,"\"frames\":1,"));
      // 點擊提示卡的關閉鈕，確認原視窗仍在，且底下的黑色畫格恢復。
      const int cx=w->x+w->w/2, cy=w->y+w->h-54;
      assert(w->w>=464 && w->h>=180);
      size_t index=(size_t)(cy+LINUX_STATUS_HEIGHT)*WIDTH+cx;
      assert((pixels[index]&0xffffffu)!=0);
      tap(cx+192,cy);
      draw(HEIGHT,NULL);
      assert((pixels[index]&0xffffffu)==0 && remote_viewer_fd(viewer)>=0);
      puts("Android 黑畫面提示已顯示並可關閉");
    }
    if (getenv("AOS_ANDROID_DIAG")) {
      pid_t query=fork();
      assert(query>=0);
      if (!query) {
        execl("/bin/sh","sh",getenv("AOS_ANDROID_DIAG"),"session",summary,(char *)NULL);
        _exit(127);
      }
      bool done=false;
      for (unsigned i=0;i<150 && !done;++i) {
        struct pollfd fds[DESKTOP_OPEN_FDS];
        desktop_open_waiters(fds);
        assert(poll(fds,DESKTOP_OPEN_FDS,50)>=0 || errno==EINTR);
        desktop_open_poll(fds,hal.millis(),true);
        done=waitpid(query,&status,WNOHANG)==query;
      }
      assert(done && WIFEXITED(status) && WEXITSTATUS(status)==0);
    }
    if (observe) {
      bool alive=remote_viewer_fd(viewer)>=0;
      printf("Android 觀察結果  %s\n",alive ? "通道仍在運作，請核對實際畫面" : "通道提前結束");
      window_close(WIN_ANDROID);
      for (unsigned i=0;i<160 && remote_viewer_reaping(viewer);++i) {
        usleep(10000);
        remote_viewer_poll(viewer,0,true);
      }
      return (alive || reason) ? 0 : 1;
    }
    assert(drawn && remote_viewer_fd(viewer)>=0);
    tap(w->x+w->w/2,w->y+w->h/2);
    key(KEY_A);
    for (int i=0;i<6;++i) {
      struct pollfd state={remote_viewer_fd(viewer),POLLIN,0};
      int ready=poll(&state,1,50);
      remote_viewer_poll(viewer,ready>0 ? state.revents : 0,true);
    }
    assert(remote_viewer_fd(viewer)>=0);
    window_close(WIN_ANDROID);
    for (unsigned i=0;i<160 && remote_viewer_reaping(viewer);++i) {
      usleep(10000);
      remote_viewer_poll(viewer,0,true);
    }
    assert(remote_viewer_fd(viewer)<0 && !remote_viewer_reaping(viewer));
    assert(android_session_status(summary,sizeof summary)>0 && strstr(summary,"\"state\":\"closed\""));
    assert(strstr(summary,"\"end_reason\":\"window_closed\""));
    puts("Android 原生視窗收到畫面、送出點擊與按鍵並關閉");
    return 0;
  }
  if (getenv("AOS_VNC_VIEWER_UI_SMOKE")) {
    verify_remote_viewer(false);
    return 0;
  }
  if (getenv("AOS_YOURDESK_UI_SMOKE")) {
    verify_remote_viewer(true);
    return 0;
  }
#ifdef AOS_TEST_YOURDESK_HOST
  if (getenv("AOS_YOURDESK_HOST_UI_SMOKE")) {
    verify_yourdesk_host();
    return 0;
  }
#endif
  if (getenv("AOS_VNC_SHARE_UI_SMOKE")) {
    on_frame(YOURDESK_FRAME,"");
    assert(window_focus()==WIN_YOURDESK && !vnc_share_sharing());
    assert(!window_get(WIN_VNC_SHARE)->open);
    draw(HEIGHT,NULL);
    window_close(WIN_YOURDESK);
    on_frame(VNC_SHARE_FRAME,"");
    assert(window_focus()==WIN_VNC_SHARE && !vnc_share_sharing());
    draw(HEIGHT,NULL);
    const struct Window *desk=window_get(WIN_VNC_SHARE);
    tap(desk->x+desk->w-112,desk->y+36+190);
    assert(vnc_share_sharing());
    on_frame(YOURDESK_FRAME,"");
    assert(window_focus()==WIN_YOURDESK && vnc_share_sharing());
    window_close(WIN_YOURDESK);
    assert(window_focus()==WIN_VNC_SHARE && vnc_share_sharing());
    draw(HEIGHT,NULL);
    int x=first_indicator(WIDTH)-indicator_pitch(WIDTH)/2;
    struct ControlRect hit;
    assert(shell_bar_hint(x,WIDTH,&hit)==T_vnc_share_status);
    assert(linux_surface_tap(desk->x+desk->w-56,desk->y+16,WIDTH,BODY) && desk->minimized);
    shell_bar_tap(x,WIDTH);
    assert(window_focus()==WIN_VNC_SHARE);
    window_close(WIN_VNC_SHARE);
    assert(!vnc_share_sharing());
    puts("YourDesk 與 VNC 螢幕共享入口分離，VNC 的共享按鈕、狀態列及關閉視窗均通過。");
    return 0;
  }
  verify_pinned_windows();
  bool divider = getenv("AOS_WINDOW_DIVIDER_IPC") != NULL;
  if (divider || getenv("AOS_WINDOW_PIN_IPC")) {
    verify_windows_ipc(divider);
    puts("視窗配置、視窗置頂、焦點與終端機通道驗證通過。");
    return 0;
  }
  verify_window_inventory_and_title_menu();
  verify_touch_title_menu();
  verify_window_actions();
  verify_show_desktop();
  verify_traditional_desktop();
  verify_snap();
  verify_restore_after_reopen();
  verify_workspace_fit();
  verify_drag_workspace_change();
  verify_corner_tiles();
  verify_tile_dividers();
  verify_keyboard_adjustment();
  verify_switcher_pages();
  verify_keyboard();
  verify_touch();
  verify_system_menu_scroll();
  verify_settings_navigation();
  verify_shortcut_guide();
  key(KEY_F10);
  choose_workspace_item(MENU_RECENT_FILES);
  assert(window_focus()==WIN_QUICK_LAUNCH && quick_launch_title()==T_files_recent);
  key(KEY_ESCAPE);
  verify_language_navigation();
  puts("系統選單的滾輪、觸控、滑塊與鍵盤捲動均通過，視窗操作回歸測試通過。");
}
