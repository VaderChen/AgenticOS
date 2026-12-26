#define _POSIX_C_SOURCE 200809L
#include "../ui/controls.h"
#include "desktop_policy.h"
#include "../apps/app-view.h"
#include "../browser/client.h"
#include "../ui/collection.h"
#include "../clock/clock-timer.h"
#include "../apps/svn-view.h"
#include "strings.h"
#include "shell-menu.h"
#include "startup-apps.h"
#include "../apps/video-view.h"
#include "../apps/media-view.h"
#include "../sharing/vnc-share.h"
#include "../sharing/vnc-viewer.h"
#include "../sharing/yourdesk.h"
#include "../../kernel/system.h"
#include "../ui/font.h"
#include "../agent/plan-view.h"
#include "notification-view.h"
#include "../connectivity/bluetooth-view.h"
#include "../monitor/bmc-scope.h"
#include "desktop-folder.h"
#include "desktop-design.h"
#include "../display/display-info.h"
#include "../ui/theme-runtime.h"
#include "../files/files-view.h"
#include "../graphics/client.h"
#include "../graphics/damage.h"
#include "../ui/icons.h"
#include "../display/host-display.h"
#include "../ui/input-text.h"
#include "../input/keyboard.h"
#include "../connectivity/network-status.h"
#include "power.h"
#include "../ui/surface.h"
#include "../wallpaper/wallpaper.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/utsname.h>

struct Panel {
  enum WinId id;
  enum Icon icon;
};
static const struct {
  struct Panel panel;
  unsigned hint;
} indicators[] = {
    {{WIN_MONITOR, IC_MONITOR}, T_monitor}, {{WIN_PLANS, IC_PLAN}, T_plans},
    {{WIN_LANGUAGE, IC_LANG_EN}, T_sys_language}, {{WIN_INPUT, IC_KEYBOARD}, T_show_keyboard},
    {{WIN_VOICE, IC_VOICE}, T_voice_settings}, {{WIN_ACCOUNT, IC_ACCOUNT}, T_account_title},
    {{WIN_USAGE, IC_USAGE}, T_usage_title}, {{WIN_BLUETOOTH, IC_BLUETOOTH}, T_bt_title},
    {{WIN_WIFI, IC_WIFI}, T_net_title}, {{WIN_VOLUME, IC_VOLUME}, T_volume},
    {{WIN_DISPLAY, IC_DISPLAY}, T_display_panel}, {{WIN_POWER, IC_BATTERY}, T_battery},
    {{WIN_NOTIFICATIONS, IC_BELL}, T_notifications}};
enum { KEYBOARD_INDICATOR = 3, POWER_INDICATOR = 11, PERCENT_WIDTH = 46 };
static int charge = -1;
static enum Icon power_icon = IC_BATTERY;

unsigned shell_battery_update(int percent,const char *status) {
  if (percent < 0 || percent > 100) percent = -1;
  enum Icon icon = !strcmp(status,"Charging") || !strcmp(status,"Full") ? IC_BATTERY_CHARGING :
                   !strcmp(status,"Not charging") ? IC_PLUGGED : IC_BATTERY;
  if (charge == percent && icon == power_icon) return 0;
  bool layout = (charge < 0) != (percent < 0);
  charge = percent;
  power_icon = icon;
  return layout ? STATUS_ALL | STATUS_BATTERY : STATUS_BATTERY;
}
enum { MENU_ABOUT, MENU_SETTINGS, MENU_DESKTOP, MENU_CONVERSATION, MENU_AGENT, MENU_SWITCHER, MENU_SHOW_DESKTOP, MENU_OTHER_WINDOWS,
       MENU_QUICK_LAUNCH, MENU_SHORTCUTS, MENU_RECENT_FILES, MENU_NOTIFICATIONS, MENU_CLIPBOARD,
       MENU_FILES, MENU_EDITOR, MENU_APP_LIST, MENU_PLANS, MENU_CHROME, MENU_TERMINAL, MENU_MONITOR,
       MENU_HARDWARE, MENU_CONSOLE, MENU_UPDATES, MENU_PDF_READER, MENU_IMAGE_VIEWER, MENU_CHARACTERS, MENU_CALCULATOR, MENU_COLOR,
       MENU_SCREENSHOT, MENU_PRINT, MENU_TRANSFERS, MENU_POWER, MENU_EXIT_FULLSCREEN, MENU_MAIL, MENU_NETFLIX,MENU_SPOTIFY,
       MENU_SVN, MENU_BACKGROUND_DESKTOP, MENU_NEW_DESKTOP, MENU_CLOSE_DESKTOP, MENU_FIRST_DESKTOP, MENU_GROUP_BASE = MENU_FIRST_DESKTOP+VIRTUAL_DESKTOP_LIMIT };
static const struct Panel system_items[MENU_GROUP_BASE] = {{WIN_ABOUT, IC_INFO},
                                            {WIN_SETTINGS, IC_SETTINGS},
                                            [MENU_CONVERSATION] = {WIN_NONE, IC_VOICE},
                                            [MENU_AGENT] = {WIN_NONE, IC_CHAT},
                                            [MENU_DESKTOP] = {WIN_NONE, IC_DISPLAY},
                                            [MENU_SWITCHER] = {WIN_NONE, IC_RESTORE},
                                            [MENU_SHOW_DESKTOP] = {WIN_NONE, IC_VISIBILITY},
                                            [MENU_OTHER_WINDOWS] = {WIN_NONE, IC_MINIMIZE},
                                            [MENU_QUICK_LAUNCH] = {WIN_QUICK_LAUNCH, IC_SEARCH},
                                            [MENU_SHORTCUTS] = {WIN_NONE, IC_KEYBOARD},
                                            [MENU_RECENT_FILES] = {WIN_NONE, IC_TIME},
                                            {WIN_NOTIFICATIONS, IC_BELL},
                                            {WIN_CLIPBOARD_HISTORY, IC_PASTE},
                                            {WIN_FILES, IC_FOLDER}, {WIN_TEXT_EDITOR, IC_FILE}, {WIN_APPS, IC_APPS},
                                            {WIN_PLANS, IC_PLAN}, {WIN_BROWSER, IC_BROWSER},
                                            {WIN_TERMINAL, IC_CONSOLE}, {WIN_MONITOR, IC_MONITOR}, {WIN_HARDWARE, IC_INFO}, {WIN_CONSOLE, IC_CONSOLE}, {WIN_OTA, IC_RELOAD},
                                            {WIN_PDF_READER, IC_FILE}, {WIN_IMAGE_VIEWER, IC_IMAGE},
                                            {WIN_CHARACTERS, IC_CHARACTERS}, {WIN_CALCULATOR, IC_CALCULATOR},
                                            {WIN_COLOR_METER, IC_COLOR_METER}, {WIN_SCREENSHOT, IC_DISPLAY},
                                            {WIN_PRINT, IC_PRINTER},
                                            {WIN_FILE_TRANSFERS, IC_COPY},
                                            {WIN_POWER_ACTIONS, IC_POWER},
                                            {WIN_NONE, IC_EXIT_FULLSCREEN}, {WIN_NONE, IC_MAIL},
                                            {WIN_NONE, IC_FILM}, {WIN_NONE, IC_VOLUME},
                                            [MENU_SVN]={WIN_SVN,IC_BRANCH}, [MENU_BACKGROUND_DESKTOP]={WIN_NONE,IC_DISPLAY}, [MENU_NEW_DESKTOP]={WIN_NONE,IC_ADD}, [MENU_CLOSE_DESKTOP]={WIN_NONE,IC_CLOSE}};
enum MenuPage { MENU_ROOT, MENU_WORKSPACE, MENU_APPLICATIONS, MENU_MANAGEMENT, MENU_VIRTUAL_DESKTOPS };
static const int menu_root[] = {MENU_ABOUT,MENU_SETTINGS,MENU_DESKTOP,MENU_CONVERSATION,MENU_AGENT,MENU_QUICK_LAUNCH,
  MENU_GROUP_BASE+MENU_WORKSPACE,MENU_GROUP_BASE+MENU_VIRTUAL_DESKTOPS,MENU_GROUP_BASE+MENU_APPLICATIONS,
  MENU_GROUP_BASE+MENU_MANAGEMENT,MENU_POWER};
static const int menu_workspace[] = {MENU_SWITCHER,MENU_SHOW_DESKTOP,MENU_OTHER_WINDOWS,MENU_SHORTCUTS,
  MENU_RECENT_FILES,MENU_NOTIFICATIONS,MENU_CLIPBOARD};
static const int menu_applications[] = {MENU_APP_LIST,MENU_FILES,MENU_TRANSFERS,MENU_EDITOR,MENU_MAIL,MENU_PLANS,MENU_CHROME,MENU_NETFLIX,MENU_SPOTIFY,
  MENU_SVN,MENU_TERMINAL,MENU_PDF_READER,MENU_IMAGE_VIEWER,MENU_CHARACTERS,MENU_CALCULATOR,MENU_COLOR,MENU_SCREENSHOT,MENU_PRINT};
static const int menu_management[] = {MENU_MONITOR,MENU_HARDWARE,MENU_CONSOLE,MENU_UPDATES};
struct SettingsEntry {
  struct Panel panel;
  unsigned title;
  const char *key;
  bool (*open)(void);
  const char *keywords;
};
#define SETTING(panel,icon,keys) {{panel,icon},0,NULL,NULL,keys}
// 讓分類清單的顯示、搜尋和導覽都使用實際筆數。
#define SETTING_ROWS(...) {__VA_ARGS__}, (int)(sizeof((struct SettingsEntry[]){__VA_ARGS__}) / sizeof(struct SettingsEntry))
enum { SETTINGS_CONNECTIONS, SETTINGS_INTERACTION, SETTINGS_DEVICE, SETTINGS_SYSTEM };
static const struct {
  const char *key;
  unsigned title;
  struct SettingsEntry rows[10];
  int count;
} settings[] = {
  [SETTINGS_CONNECTIONS] = {"connectivity", T_settings_connectivity, SETTING_ROWS(
    SETTING(WIN_WIFI,IC_WIFI,"wifi wi-fi wlan ethernet dns 無線 有線 網路基地台 無線LAN ネットワーク 와이파이 이더넷"),
    SETTING(WIN_BLUETOOTH,IC_BLUETOOTH,"bluetooth pair devices 藍芽 配對 ペアリング 페어링"),
    {{WIN_NONE,IC_SEND},0,"airdrop",NULL,"AirDrop drop share 分享 傳送 接收 藍牙 共有 공유"},
    SETTING(WIN_PROVIDER,IC_CHAT,"ai api llm model openai claude 模型 金鑰 プロバイダー 모델 공급자"),
    {{WIN_NONE,IC_MONITOR},T_settings_ipmi,"ipmi",NULL,"bmc sensor server management 伺服器 遠端管理"},
    {{WIN_NONE,IC_MONITOR},T_settings_redfish,"redfish",NULL,"bmc sensor server management 伺服器 遠端管理"})},
  [SETTINGS_INTERACTION] = {"interaction", T_settings_interaction, SETTING_ROWS(
    SETTING(WIN_LANGUAGE,IC_LANG_EN,"language language-pack locale 翻譯 言語 언어"),
    {{WIN_INPUT,IC_KEYBOARD},0,"keyboard",NULL,"keyboard 鍵盤 キーボード 키보드"},
    SETTING(WIN_VOICE,IC_VOICE,"voice speech microphone speech-rate tts 語速 麥克風 播報 マイク 발화 속도 마이크"),
    SETTING(WIN_MOUSE,IC_MOUSE,"mouse pointer tracking speed scroll wheel 滑鼠 指標速度 自然捲動 滾輪 マウス 마우스"),
    SETTING(WIN_TOUCHPAD,IC_MOUSE,"trackpad tap click typing palm gesture 觸控板 輕點 手勢 防誤觸 トラックパッド タップ 터치패드 탭"),
    SETTING(WIN_MOUSE_KEYS,IC_KEYBOARD,"mouse keys keyboard pointer keypad 滑鼠鍵 鍵盤控制指標 數字鍵盤 マウスキー 마우스 키"))},
  [SETTINGS_DEVICE] = {"device", T_settings_device, SETTING_ROWS(
    SETTING(WIN_DISPLAY,IC_DISPLAY,"screen display brightness backlight resolution 亮度 背光 解析度 明るさ 解像度 밝기 해상도"),
    {{WIN_DISPLAY,IC_SETTINGS},T_theme_title,"theme",linux_open_theme,
      "theme palette appearance assets 主題 配色 素材 外觀 テーマ 色 테마 색상"},
    SETTING(WIN_AUDIO_DEVICES,IC_VOLUME,"volume sound mute 靜音 音量 ミュート 음소거 스피커 audio devices input output ALSA microphone speaker 聲卡 喇叭 收音裝置 麥克風 オーディオ マイク 오디오 마이크"),
    SETTING(WIN_POWER,IC_BATTERY,"battery charge 電量 充電 バッテリー 충전"),
    SETTING(WIN_POWER_PROFILE,IC_POWER,"power profile energy mode cpu governor 電源模式 省電模式 效能模式 調頻策略 電源モード 전원 모드"),
    SETTING(WIN_POWER_ACTIONS,IC_POWER,"power shutdown restart reboot sleep 關機 重新啟動 シャットダウン 재시작"),
    SETTING(WIN_DOCK,IC_SETTINGS,"dock icon-size position 捷徑 工具列 圖示大小 位置 ドック 도크"),
    SETTING(WIN_PRINT,IC_PRINTER,"printing printer queue CUPS 裝置 列印 印表機 送印 プリンター 印刷 프린터 인쇄"))},
  [SETTINGS_SYSTEM] = {"system", T_settings_system, SETTING_ROWS(
    SETTING(WIN_ACCOUNT,IC_ACCOUNT,"account user login 帳號 本機登入 アカウント 계정"),
    SETTING(WIN_VAULT,IC_LOCK,"vault credential password ssh 憑證 密碼 金庫 資格情報 자격 증명"),
    SETTING(WIN_USAGE,IC_USAGE,"usage tokens quota 用量 額度 トークン 사용량"),
    SETTING(WIN_MEMORY,IC_BOOKMARK,"global memory remember notes preferences 全局記憶 全域記憶 共通メモリ 전역 기억"),
    {{WIN_NONE,IC_DISK},T_settings_ram_cache,"ram-cache",NULL,"ram disk ramdisk tmpfs cache 暫存快取 記憶體磁碟 ラムディスク 램디스크"},
    SETTING(WIN_TIME,IC_TIME,"date time clock timezone timer 時區 時鐘 計時器 タイムゾーン 시간대"),
    SETTING(WIN_DEVELOPMENT,IC_CONSOLE,"developer sdk gcc rust cargo compiler 編譯器 開發套件 コンパイラ 컴파일러"),
    SETTING(WIN_STARTUP_APPS,IC_APPS,"startup apps login items open at login 登入項目 開機啟動 自動開啟 ログイン項目 시작 앱"),
    {{WIN_FILES,IC_APPS},T_files_default_app,"default-apps",files_open_default_settings,
      "default apps file association extension 副檔名 開啟方式 拡張子 확장자"})}
};
#undef SETTING_ROWS
#undef SETTING
static const struct SettingsEntry display_subpages[] = {
  {{WIN_DISPLAY,IC_TIME},T_screen_idle_settings,"screen-idle",linux_open_display_idle,
    "idle automatic lock display timeout 自動鎖定 鎖定螢幕 螢幕逾時 閒置熄屏 自動ロック 자동 잠금"},
  {{WIN_DISPLAY,IC_DISPLAY},T_keep_awake,"keep-awake",linux_open_keep_awake,
    "keep awake caffeinate prevent display sleep 保持螢幕開啟 簡報 暫停熄屏 画面点灯 화면 켜기"},
  {{WIN_DISPLAY,IC_COLOR_METER},T_display_color_filters,"display-colors",linux_open_display_colors,
    "color colour filter grayscale invert 灰階 反相 顏色 色反転 그레이스케일 색상 반전"},
  {{WIN_DISPLAY,IC_SEARCH},T_display_magnifier,"magnifier",linux_open_display_magnifier,
    "magnify magnifier zoom accessibility 螢幕放大 顯示縮放 확대 확대경"},
  {{WIN_DISPLAY,IC_WAVEFORM},T_display_motion,"display-motion",linux_open_display_motion,
    "motion animation reduce motion 減少動態效果 減少動畫 靜態光球 動きを減らす アニメーション 동작 줄이기 애니메이션"},
  {{WIN_DISPLAY,IC_CHARACTERS},T_display_text_size,"display-text-size",linux_open_display_text,
    "font text size accessibility 字型大小 字體大小 字級 文字サイズ 글자 크기"},
  {{WIN_DISPLAY,IC_NIGHT_LIGHT},T_night_light,"night-light",linux_open_night_light,
    "night light night shift color temperature night light schedule 夜間暖色 排程 色溫 夜覽 ナイトライト スケジュール 色温度 야간 모드 일정 색온도"},
  {{WIN_DISPLAY,IC_IMAGE},T_wallpaper_title,"wallpaper",linux_open_wallpaper,
    "wallpaper desktop background 桌布 桌面背景 壁紙 배경 화면"}
};
static const struct SettingsEntry keyboard_subpages[KEYBOARD_PAGE_COUNT] = {
  [KEYBOARD_INPUT] = {{WIN_INPUT,IC_KEYBOARD},T_input_method,"input",NULL,
    "ime zhuyin 注音 拼音 倉頡 螢幕鍵盤 入力方式 입력 방식"},
  [KEYBOARD_REPEAT] = {{WIN_INPUT,IC_KEYBOARD},T_key_repeat_title,"keyboard-repeat",NULL,
    "keyboard repeat delay rate key repeat 長按 重複速率 重複延遲 キーリピート 키 반복"},
  [KEYBOARD_SLOW] = {{WIN_INPUT,IC_KEYBOARD},T_slow_keys_title,"slow-keys",NULL,
    "slow keys filter keys acceptance delay accessibility 慢速按鍵 按鍵接受延遲 誤觸 スローキー 느린 키"},
  [KEYBOARD_BOUNCE] = {{WIN_INPUT,IC_KEYBOARD},T_bounce_keys_title,"bounce-keys",NULL,
    "bounce keys keyboard debounce accessibility 按鍵去彈跳 忽略快速重按 バウンスキー 바운스 키"},
  [KEYBOARD_STICKY] = {{WIN_INPUT,IC_KEYBOARD},T_sticky_keys_title,"sticky-keys",NULL,
    "sticky keys sequential shortcuts modifier latch 逐鍵輸入 組合鍵輔助 固定キー 고정 키"},
  [KEYBOARD_SHORTCUTS] = {{WIN_INPUT,IC_KEYBOARD},T_shortcuts_title,"keyboard-shortcuts",NULL,
    "shortcuts hotkeys keybindings quick keys 快捷鍵 快速鍵 ショートカット 단축키"},
};
#define LENGTH(list) ((int)(sizeof(list) / sizeof((list)[0])))
static const struct {
  const int *items;
  int count;
  unsigned title;
  enum Icon icon;
} menu_pages[] = {
  [MENU_ROOT]={menu_root,LENGTH(menu_root),T_hint_system_menu,IC_MARK},
  [MENU_WORKSPACE]={menu_workspace,LENGTH(menu_workspace),T_system_menu_workspace,IC_RESTORE},
  [MENU_APPLICATIONS]={menu_applications,LENGTH(menu_applications),T_system_menu_apps,IC_APPS},
  [MENU_MANAGEMENT]={menu_management,LENGTH(menu_management),T_system_menu_management,IC_SETTINGS},
  [MENU_VIRTUAL_DESKTOPS]={NULL,0,T_virtual_desktops,IC_RESTORE},
};
enum {
  SYSTEM_BUTTON = 48,
  MAX_INDICATOR_PITCH = 40,
  CLOCK_WIDTH = 64,
  MENU_X = 7,
  MENU_Y = 4,
  MENU_WIDTH = 216,
  MENU_MIN_ROW = 32,
  MENU_MAX_ROW = 38,
  MENU_PAD = 6,
  MENU_SCROLL_GUTTER = 20,
  DESKTOP_ARROW = 34,
  DESKTOP_EDIT_ACTION = 2,
  MENU_DRAG_THRESHOLD = 7
};
static struct {
  size_t first, parent_first;
  int selection, parent_selection;
  bool open, opening_press, opening_release;
  enum MenuPage page;
  struct ScrollBarInput scroll;
  struct {
    size_t first;
    int row, x, y, action, drop;
    unsigned revision;
    bool active, moved;
  } press;
} menu = {.selection=-1};

struct MenuLayout {
  struct ControlRect box;
  struct ListView list;
  struct ScrollBar bar;
};

static int page_count(enum MenuPage page) {
  if (page == MENU_VIRTUAL_DESKTOPS) return (int)windows_desktop_count()+3;
  return menu_pages[page].count + (page == MENU_ROOT && linux_host_fullscreen_supported());
}

static int page_item(enum MenuPage page,int row) {
  if (page == MENU_VIRTUAL_DESKTOPS) {
    int count = (int)windows_desktop_count();
    if (row < count) return MENU_FIRST_DESKTOP+row;
    if (row == count) return MENU_BACKGROUND_DESKTOP;
    return row == count+1 ? MENU_NEW_DESKTOP : MENU_CLOSE_DESKTOP;
  }
  if (page == MENU_ROOT && linux_host_fullscreen_supported() && row >= LENGTH(menu_root)-1)
    return row == LENGTH(menu_root)-1 ? MENU_EXIT_FULLSCREEN : MENU_POWER;
  return menu_pages[page].items[row];
}

static int menu_count(void) { return page_count(menu.page); }
static int menu_item(int row) { return page_item(menu.page,row); }

static struct MenuLayout page_layout(enum MenuPage page,int x,int y,int width,int height,size_t *first,int selection) {
  const int count = page_count(page);
  int available = height-MENU_Y-2*MENU_PAD-4;
  int row = available/count;
  if (row < MENU_MIN_ROW) row = MENU_MIN_ROW;
  if (row > MENU_MAX_ROW) row = MENU_MAX_ROW;
  int visible = available > 0 ? available/row : 0;
  if (visible > count) visible = count;
  struct ControlRect box = {x,y,width,2*MENU_PAD+visible*row};
  if (box.y+box.h > height-4) box.y = height-4-box.h;
  if (box.y < MENU_Y) box.y = MENU_Y;
  int gutter = visible < count ? MENU_SCROLL_GUTTER : 0;
  struct ListView list = list_view((struct ControlRect){box.x+5,box.y+MENU_PAD,
                                   box.w-10-gutter,visible*row},row);
  size_t last = scroll_last((size_t)count,(size_t)visible);
  (*first) = scroll_step((*first),last,0);
  if (visible && selection >= 0) {
    size_t selected = (size_t)selection;
    if (selected < (*first)) (*first) = selected;
    else if (selected >= (*first)+(size_t)visible) (*first) = selected-(size_t)visible+1;
  }
  struct ControlRect track = {list.area.x+list.area.w,list.area.y,gutter,list.area.h};
  return (struct MenuLayout){box,list,scroll_bar(track,(size_t)count,(size_t)visible,(*first))};
}

static int menu_width(void) {
  int half = (windows_width()-MENU_X-6)/2;
  return half < MENU_WIDTH ? half : MENU_WIDTH;
}

static struct MenuLayout root_layout(int height) {
  bool root = menu.page == MENU_ROOT;
  return page_layout(MENU_ROOT,MENU_X,MENU_Y,menu_width(),height,
                     root ? &menu.first : &menu.parent_first,
                     root ? menu.selection : menu.parent_selection);
}

static struct MenuLayout menu_layout(int height) {
  struct MenuLayout parent = root_layout(height);
  if (menu.page == MENU_ROOT) return parent;
  int row = menu.parent_selection-(int)menu.parent_first;
  int y = list_view_row(parent.list,row).y-MENU_PAD;
  int x=parent.box.x+parent.box.w, width=menu_width();
  if (menu.page==MENU_VIRTUAL_DESKTOPS) {
    int room=windows_width()-x-6;
    width=room<360 ? room : 360;
  }
  return page_layout(menu.page,x,y,width,height,&menu.first,menu.selection);
}

static int battery_extra(void) { return charge >= 0 ? PERCENT_WIDTH : 0; }
static int indicator_pitch(int w) {
  int pitch = (w-SYSTEM_BUTTON-CLOCK_WIDTH-battery_extra())/LENGTH(indicators);
  return pitch < 22 ? 22 : pitch > MAX_INDICATOR_PITCH ? MAX_INDICATOR_PITCH : pitch;
}
static int first_indicator(int w) { return w-CLOCK_WIDTH-battery_extra()-LENGTH(indicators)*indicator_pitch(w); }
/* 圖示、文字、觸控命中及局部重繪共用同一範圍，電量位數改變時不移動其他按鈕。 */
static struct ControlRect indicator_rect(int w,int index) {
  int pitch = indicator_pitch(w);
  int x = first_indicator(w)+index*pitch+(index>POWER_INDICATOR ? battery_extra() : 0);
  return (struct ControlRect){x,0,pitch+(index==POWER_INDICATOR ? battery_extra() : 0),LINUX_STATUS_HEIGHT};
}
static unsigned indicator_status_part(enum WinId id) {
  switch (id) {
  case WIN_INPUT: return STATUS_KEYBOARD;
  case WIN_PLANS: return STATUS_PLAN;
  case WIN_WIFI: return STATUS_NETWORK;
  case WIN_VOLUME: return STATUS_VOLUME;
  case WIN_POWER: return STATUS_BATTERY;
  default: return 0;
  }
}
/* 狀態列區段依 x 遞增。只合併相鄰區段，讓輪廓索引與實際重繪範圍一致。 */
static bool add_bar_span(struct DamageRegions *area,int left,int width) {
  if (area->count) {
    struct Region *last = &area->areas[area->count-1];
    if (last->x+last->w == (unsigned)left) {
      last->w += width;
      return true;
    }
  }
  if (area->count == GFX_DAMAGE_MAX_REGIONS) return false;
  area->areas[area->count++] = (struct Region){left,0,width,LINUX_STATUS_HEIGHT};
  return true;
}

struct DamageRegions shell_bar_regions(int w,unsigned *parts) {
  struct DamageRegions area = {0};
  if (*parts & STATUS_ALL) goto full_bar;
  for (int i=0; i<LENGTH(indicators); ++i) {
    struct ControlRect box = indicator_rect(w,i);
    if (box.x >= SYSTEM_BUTTON && (*parts & indicator_status_part(indicators[i].panel.id)) &&
        !add_bar_span(&area,box.x,box.w)) goto full_bar;
  }
  if (*parts & STATUS_CLOCK) {
    int left = w > CLOCK_WIDTH ? w-CLOCK_WIDTH : 0;
    if (!add_bar_span(&area,left,w-left)) goto full_bar;
  }
  return area;
full_bar:
  *parts = STATUS_ALL;
  return (struct DamageRegions){1,{{0,0,w,LINUX_STATUS_HEIGHT}}};
}
static bool sharing_indicator(int w,int *left) {
  *left = first_indicator(w)-indicator_pitch(w);
  return *left>=SYSTEM_BUTTON && vnc_share_sharing();
}
static bool yourdesk_indicator(int w,int *left) {
  int share_left;
  *left=(sharing_indicator(w,&share_left) ? share_left : first_indicator(w))-indicator_pitch(w);
  return *left>=SYSTEM_BUTTON && yourdesk_host_enabled();
}
static int indicator_at(int x,int w) {
  if (x < SYSTEM_BUTTON || x >= w-CLOCK_WIDTH) return -1;
  for (int i=0;i<LENGTH(indicators);++i) {
    struct ControlRect box = indicator_rect(w,i);
    if (box.x >= SYSTEM_BUTTON && x >= box.x && x < box.x+box.w) return i;
  }
  return -1;
}
bool shell_bar_restores(enum WinId id,int width) {
  if (id == WIN_INPUT) return false;
  for (size_t i=0; i<sizeof indicators/sizeof indicators[0]; ++i)
    if (indicators[i].panel.id == id)
      return indicator_rect(width,(int)i).x >= SYSTEM_BUTTON;
  return false;
}
unsigned shell_bar_hint(int x,int w,struct ControlRect *hit) {
  int top = -LINUX_STATUS_HEIGHT;
  if (x < SYSTEM_BUTTON) {
    *hit = (struct ControlRect){0,top,SYSTEM_BUTTON,LINUX_STATUS_HEIGHT};
    return T_hint_system_menu;
  }
  if (x >= w-CLOCK_WIDTH) {
    *hit = (struct ControlRect){w-CLOCK_WIDTH,top,CLOCK_WIDTH,LINUX_STATUS_HEIGHT};
    return T_date_time;
  }
  int left, pitch = indicator_pitch(w);
  if (sharing_indicator(w,&left) && x>=left && x<left+pitch) {
    *hit = (struct ControlRect){left,top,pitch,LINUX_STATUS_HEIGHT};
    return T_vnc_share_status;
  }
  if (yourdesk_indicator(w,&left) && x>=left && x<left+pitch) {
    *hit=(struct ControlRect){left,top,pitch,LINUX_STATUS_HEIGHT};
    return T_yourdesk_host_title;
  }
  int index = indicator_at(x,w);
  if (index < 0) return 0;
  *hit = indicator_rect(w,index);
  hit->y = top;
  if (index == KEYBOARD_INDICATOR) {
    enum StickyKeysState sticky = linux_sticky_keys_state();
    if (sticky) return sticky == STICKY_KEYS_LOCKED ? T_sticky_keys_locked : T_sticky_keys_waiting;
    if (keyboard_visible()) return T_hint_hide_keyboard;
  }
  return indicators[index].hint;
}
static int keyboard_left(int w) { return first_indicator(w)+KEYBOARD_INDICATOR*indicator_pitch(w); }
bool shell_keyboard_hit(int x, int w) {
  int left = keyboard_left(w);
  return x >= left && x < left + indicator_pitch(w);
}
static void draw_battery(struct ControlRect box) {
  bool powered = power_icon != IC_BATTERY;
  unsigned ink = powered ? SUCCESS_INK : charge >= 0 && charge < 16 ? WARNING_INK : STATUS_TEXT;
  int x = box.x + (box.w-22-battery_extra())/2;
  linux_icon(power_icon,x,3,22,ink,charge);
  if (charge >= 0) {
    char text[8];
    snprintf(text,sizeof text,"%d%%",charge);
    int pixels = linux_font_pixels(15);
    control_fit_caption((struct ControlRect){x+23,0,PERCENT_WIDTH-1,box.h},text,STATUS_TEXT,
                        pixels > box.h-6 ? box.h-6 : pixels,true);
  }
}
void shell_draw_locked_bar(int w) {
  int left = keyboard_left(w), pitch = indicator_pitch(w);
  linux_status_background(0,w,NAV,255);
  if (keyboard_visible()) rounded(left+3,2,pitch-6,LINUX_STATUS_HEIGHT-4,8,
                                 theme_is_dark(theme_drawing()) ? 0x55616c : STATUS_ACTIVE);
  linux_icon(IC_KEYBOARD,left+(pitch-22)/2,3,22,INK,0);
  if (charge >= 0 || power_icon != IC_BATTERY) draw_battery(indicator_rect(w,POWER_INDICATOR));
  enum StickyKeysState sticky = linux_sticky_keys_state();
  if (sticky) rounded(left+pitch-9,4,6,6,3,sticky == STICKY_KEYS_LOCKED ? 0xffcf8a : 0x8bd8ff);
}
bool shell_menu_active(void) { return menu.open; }

static void toggle_menu(void) {
  if (menu.open) { shell_menu_close(); return; }
  menu.open = true;
  if (menu_layout(windows_height()).bar.last) scroll_bar_show(&menu.scroll,hal.millis());
  desktop_invalidate();
}
/* 同一組視窗名稱與範圍供狀態列繪製及點選。 */
static enum WinId desktop_bar_nav(int w,int hit,bool draw) {
  static const enum WinId links[][3] = {
    [THEME_CLASSIC] = {WIN_APPS,WIN_FILES,WIN_QUICK_LAUNCH},
    [THEME_WORKBENCH] = {WIN_PLANS,WIN_FILES,WIN_MONITOR},
    [THEME_STUDIO] = {WIN_FILES,WIN_COLOR_METER,WIN_APPS},
    [THEME_MIDNIGHT] = {WIN_MONITOR,WIN_HARDWARE,WIN_TERMINAL},
  };
  enum ThemePreset style = theme_drawing();
  int limit = first_indicator(w), indicator;
  if (sharing_indicator(w,&indicator) && indicator < limit) limit = indicator;
  if (yourdesk_indicator(w,&indicator) && indicator < limit) limit = indicator;
  int x = SYSTEM_BUTTON+6, pixels = linux_font_pixels(12);
  for (int i=0; i<3; ++i) {
    enum WinId id = links[style][i];
    const char *title = window_title(id);
    int span = text_width_pixels(title,pixels)+20;
    if (x+span > limit-4) break;
    if (!draw && hit >= x && hit < x+span) return id;
    if (draw) {
      if (id == window_focus())
        rounded(x,3,span,LINUX_STATUS_HEIGHT-6,theme_drawing_spec(style).radius,STATUS_ACTIVE);
      row_label_pixels(x,0,span,LINUX_STATUS_HEIGHT,title,STATUS_TEXT,pixels,true);
    }
    x += span+2;
  }
  if (draw && style == THEME_MIDNIGHT && limit-x >= 42)
    ds_hud_slashes(x+5,8,5,11,ACCENT,150);
  return WIN_NONE;
}

void shell_draw_bar(int w,const char *clock,bool wireless,int network,int volume,unsigned parts) {
  const unsigned background = STATUS_SURFACE;
  const enum ThemePreset style = theme_drawing();
  const bool night = theme_is_dark(style);
  const unsigned connected = SUCCESS_INK;
  const unsigned warning = WARNING_INK;
  const unsigned info = night ? 0x8bd8ff : 0x204e82;
  const unsigned muted = 0x435369;
  const uint8_t opacity = theme_effect(THEME_TRANSLUCENCY) ?
                          (uint8_t)theme_drawing_spec(style).bar_opacity : 255;
  bool full = parts & STATUS_ALL;
  int pitch = indicator_pitch(w);
  if (full) {
    linux_status_background(0,w,background,opacity);
    if (menu.open) rounded(6,2,36,LINUX_STATUS_HEIGHT-4,8,STATUS_ACTIVE);
    linux_icon(IC_MARK,13,2,24,style == THEME_CLASSIC || style == THEME_WORKBENCH ? ACCENT : STATUS_TEXT,0);
    if (desktop_mode() == HOME_DESKTOP) desktop_bar_nav(w,0,true);
    int sharing_left;
    if (sharing_indicator(w,&sharing_left)) {
      linux_icon(IC_MONITOR,sharing_left+(pitch-22)/2,3,22,warning,0);
      rounded(sharing_left+pitch-9,4,6,6,3,warning);
    }
    if (yourdesk_indicator(w,&sharing_left)) {
      linux_icon(IC_LINK,sharing_left+(pitch-22)/2,3,22,warning,0);
      rounded(sharing_left+pitch-9,4,6,6,3,warning);
    }
  }
  for (int i = 0; i < LENGTH(indicators); ++i) {
    struct Panel p = indicators[i].panel;
    struct ControlRect box = indicator_rect(w,i);
    int left = box.x;
    if (left < SYSTEM_BUTTON || (!full && !(parts & indicator_status_part(p.id)))) continue;
    if (!full) linux_status_background(left,left+box.w,background,opacity);
    if (p.id == WIN_LANGUAGE) p.icon = linux_locale_icon(desktop_locale());
    if (i == KEYBOARD_INDICATOR ? keyboard_visible() : window_focus() == (p.id == WIN_VOLUME ? WIN_AUDIO_DEVICES : p.id))
      rounded(left + 3, 2, box.w - 6, LINUX_STATUS_HEIGHT - 4, 8,
              STATUS_ACTIVE);
    if (p.id == WIN_POWER) { draw_battery(box); continue; }
    int value = p.id == WIN_WIFI ? network : p.id == WIN_VOLUME ? volume : 0;
    unsigned color = STATUS_TEXT;
    if (p.id == WIN_BLUETOOTH) {
      enum BluetoothIndicator bt = bluetooth_indicator();
      value = bt == BT_OFF ? -1 : 0;
      color = bt == BT_CONNECTED ? connected : bt == BT_SEARCHING ? (night ? 0xffda89 : warning)
            : bt == BT_OFF || bt == BT_UNKNOWN ? (night ? 0xc0c8d0 : muted) : color;
    }
    if (p.id == WIN_WIFI)
      color = network >= 0 ? connected : (night ? 0xd9dee4 : muted);
    if (p.id == WIN_VOLUME && volume<=0)color=night ? 0xb6bec9 : muted;
    if (p.id == WIN_VOICE && desktop_recording())color=night ? 0x74efe1 : 0x125052;
    if (p.id == WIN_NOTIFICATIONS && notification_quiet()) value = -1;
    linux_icon(p.id == WIN_WIFI && !wireless ? IC_CABLE : p.icon, left + (pitch - 22) / 2, 3, 22, color, value);
    if ((p.id == WIN_PLANS && plan_active()) || (p.id == WIN_LANGUAGE && desktop_input_option()) ||
        (p.id == WIN_VOICE && desktop_voice_locale() != 0))
      rounded(left+pitch-8,19,4,4,2,connected);
    if (p.id == WIN_INPUT) {
      enum StickyKeysState sticky = linux_sticky_keys_state();
      if (sticky) rounded(left+pitch-9,4,6,6,3,sticky == STICKY_KEYS_LOCKED ? warning : info);
    }
    if (p.id == WIN_NOTIFICATIONS && notification_unread())
      rounded(left+pitch-9,4,6,6,3,info);
  }
  if (full || (parts & STATUS_CLOCK)) {
    if (!full) linux_status_background(w-CLOCK_WIDTH,w,background,opacity);
    row_label(w-CLOCK_WIDTH+4,0,CLOCK_WIDTH-8,LINUX_STATUS_HEIGHT,clock,STATUS_TEXT,1,true);
    if (clock_timer_finished()) rounded(w-10,4,6,6,3,night ? 0xffd187 : warning);
  }
}
void shell_bar_tap(int x, int w) {
  if (x < SYSTEM_BUTTON) {
    toggle_menu();
    return;
  }
  shell_menu_close();
  if (x >= w - CLOCK_WIDTH)
    linux_open_panel(WIN_TIME);
  else {
    int left;
    if (sharing_indicator(w,&left) && x>=left && x<left+indicator_pitch(w)) {
      vnc_share_open();
      return;
    }
    if (yourdesk_indicator(w,&left) && x>=left && x<left+indicator_pitch(w)) {
      yourdesk_host_open();
      return;
    }
    int index = indicator_at(x,w);
    if (index < 0) {
      if (desktop_mode() == HOME_DESKTOP) {
        enum WinId id = desktop_bar_nav(w,x,false);
        if (id != WIN_NONE) linux_open_panel(id);
      }
      return;
    }
    if (index == KEYBOARD_INDICATOR) keyboard_toggle();
    else linux_open_panel(indicators[index].panel.id);
  }
  desktop_invalidate();
}
void shell_menu_close(void) {
  if (!menu.open) return;
  memset(&menu,0,sizeof menu);
  menu.selection = -1;
  desktop_invalidate();
}

static bool menu_item_enabled(int index) {
  if (index == MENU_SWITCHER) return windows_switcher_available();
  if (index == MENU_OTHER_WINDOWS) return windows_other_action(false)!=0;
  if (index == MENU_SHOW_DESKTOP) return windows_desktop_available();
  if (index == MENU_NEW_DESKTOP || index == MENU_BACKGROUND_DESKTOP) return windows_desktop_switch_available() && windows_desktop_count() < VIRTUAL_DESKTOP_LIMIT;
  if (index == MENU_CLOSE_DESKTOP) return windows_desktop_switch_available() && windows_desktop_count() > 1;
  if (index >= MENU_FIRST_DESKTOP && index < MENU_GROUP_BASE) return windows_desktop_switch_available();
  return true;
}
static bool desktop_menu_row(int row) {
  return menu.page==MENU_VIRTUAL_DESKTOPS && row>=0 && (unsigned)row<windows_desktop_count();
}

static int desktop_arrow_space(int width) {
  return windows_desktop_count()>1 && width>=156 ? 2*DESKTOP_ARROW : 0;
}

static struct ControlRect desktop_edit_box(struct ControlRect r) {
  return (struct ControlRect){r.x+r.w-desktop_arrow_space(r.w)-DESKTOP_ARROW,r.y,DESKTOP_ARROW,r.h};
}
static int desktop_row_action(struct MenuLayout layout,int row,int x) {
  if (!desktop_menu_row(row)) return 0;
  struct ControlRect edit=desktop_edit_box(layout.list.area);
  if (x<edit.x) return 0;
  if (x<edit.x+edit.w) return DESKTOP_EDIT_ACTION;
  return x<edit.x+2*DESKTOP_ARROW ? -1 : 1;
}

static struct {
  unsigned target, revision;
  char text[DESKTOP_EDIT_BYTES];
} desktop_name;

char *shell_desktop_name_editor(void) { return desktop_name.target ? desktop_name.text : NULL; }
void shell_desktop_name_close(void) { memset(&desktop_name,0,sizeof desktop_name); }

static void edit_desktop_name(int row) {
  if (!desktop_menu_row(row) || !windows_desktop_switch_available() || window_fullscreen_id()!=WIN_NONE) return;
  shell_menu_close();
  if (window_get(WIN_DESKTOP_NAME)->open) window_close(WIN_DESKTOP_NAME);
  desktop_commit_input();
  desktop_name.target=(unsigned)row+1;
  desktop_name.revision=windows_desktop_revision();
  strcpy(desktop_name.text,windows_desktop_name(desktop_name.target));
  window_open(WIN_DESKTOP_NAME);
  input_caret_reset();
  desktop_invalidate();
}

static struct ControlRect name_field(int w) { return (struct ControlRect){16,43,w-32,38}; }
static struct ControlRect name_clear(int w) { return (struct ControlRect){w-52,44,36,36}; }
static struct ControlRect name_action(int w,bool save) {
  int width=w<352 ? 94 : 106;
  return (struct ControlRect){w-16-width-(save ? 0 : width+10),130,width,32};
}
bool shell_desktop_name_field_hit(int x,int y,int w) {
  return control_contains(name_field(w),x,y) && !(*desktop_name.text && control_contains(name_clear(w),x,y));
}

void shell_desktop_name_finish(bool save) {
  if (!desktop_name.target) return;
  unsigned number=desktop_name.target;
  bool valid=desktop_name.revision==windows_desktop_revision();
  if (save && (desktop_commit_input() ||
      !windows_desktop_rename(number,desktop_name.text,desktop_name.revision))) {
    desktop_invalidate();
    return;
  }
  keyboard_hide();
  window_close(WIN_DESKTOP_NAME);
  shell_menu_open_desktops();
  if (valid && desktop_menu_row((int)number-1)) menu.selection=(int)number-1;
}

void shell_desktop_name_draw(int w) {
  bool focused=window_focus()==WIN_DESKTOP_NAME;
  struct ControlRect field=name_field(w), clear=name_clear(w);
  char title[72];
  snprintf(title,sizeof title,"%s %u",tr(T_virtual_desktop),desktop_name.target);
  linux_icon(IC_DISPLAY,17,14,19,ACCENT,0);
  row_label(44,7,w-60,32,title,INK,1,false);
  control_field(field.x,field.y,field.w,field.h,focused);
  input_draw_line(field.x+9,field.y+10,*desktop_name.text ? clear.x : w-24,desktop_name.text,title,focused);
  if (*desktop_name.text) {
    linux_icon(IC_CLOSE,clear.x+10,clear.y+10,16,DIM,0);
    control_hint(clear,T_hint_reset_field);
  }
  bool stale=desktop_name.revision!=windows_desktop_revision();
  bool valid=!stale && desktop_valid_workspace_name(desktop_name.text,strlen(desktop_name.text));
  unsigned hint=stale ? T_virtual_desktop_changed : valid ? T_virtual_desktop_name_hint : T_virtual_desktop_name_invalid;
  control_fit_caption((struct ControlRect){16,84,w-32,34},tr(hint),valid ? DIM : DANGER_INK,14,false);
  struct ControlRect back=name_action(w,false), save=name_action(w,true);
  button(back.x,back.y,back.w,tr(T_cancel_action),false);
  if (valid) button(save.x,save.y,save.w,tr(T_files_confirm),true);
  else row_label(save.x,save.y,save.w,save.h,tr(T_files_confirm),DIM,1,true);
}

void shell_desktop_name_tap(int x,int y,int w) {
  if (control_contains(name_action(w,true),x,y)) shell_desktop_name_finish(true);
  else if (control_contains(name_action(w,false),x,y)) shell_desktop_name_finish(false);
  else if (*desktop_name.text && control_contains(name_clear(w),x,y)) {
    desktop_discard_input();
    desktop_name.text[0]=0;
    input_caret_reset();
    desktop_invalidate();
  }
}

static void desktop_move_row(int row,int target) {
  if (desktop_menu_row(row) && desktop_menu_row(target) &&
      windows_desktop_reorder((unsigned)row+1,(unsigned)target+1)) menu.selection=target;
  desktop_invalidate();
}

static void desktop_activate_row(int row,int action) {
  if (action==DESKTOP_EDIT_ACTION) edit_desktop_name(row);
  else desktop_move_row(row,row+action);
}

static void draw_menu_page(struct MenuLayout layout,enum MenuPage page,size_t first,int selection,const struct ScrollBarInput *scroll) {
  if (!layout.list.rows) return;
  linux_protect_retained_regions();
  struct ControlRect box = layout.box;
  int radius = (int)theme_drawing_spec(theme_drawing()).radius+4;
  theme_panel_surface(box.x-1,box.y-1,box.w+2,box.h+2,radius,LINE,MENU_SURFACE);
  for (int offset = 0; offset < layout.list.rows; ++offset) {
    int index = (int)first+offset;
    int i = page_item(page,index);
    struct ControlRect row = list_view_row(layout.list,offset);
    bool selected = index == selection;
    enum OtherWindowsAction others = i==MENU_OTHER_WINDOWS ? windows_other_action(false) : OTHERS_NONE;
    bool enabled = i==MENU_OTHER_WINDOWS ? others!=OTHERS_NONE : menu_item_enabled(i);
    if (selected)
      rounded(row.x,row.y+2,row.w,row.h-4,7,enabled ? ACCENT : TINT);
    unsigned color = enabled ? (selected ? ON_ACCENT : INK) : DIM;
    int icon = 20;
    bool restoring = i == MENU_SHOW_DESKTOP && windows_desktop_showing();
    bool desktop = i >= MENU_FIRST_DESKTOP && i < MENU_GROUP_BASE;
    enum Icon glyph = desktop ? IC_DISPLAY : i >= MENU_GROUP_BASE ? menu_pages[i-MENU_GROUP_BASE].icon : system_items[i].icon;
    if (desktop && (unsigned)(i-MENU_FIRST_DESKTOP+1)==windows_desktop_current()) glyph=IC_CHECK;
    if (others==OTHERS_RESTORE) glyph=IC_RESTORE;
    linux_icon(glyph,row.x+20-icon/2,row.y+(row.h-icon)/2,icon,color,restoring);
    int label_width = row.w-49;
    char desktop_label[DESKTOP_LABEL_BYTES];
    const char *title;
    if (i >= MENU_GROUP_BASE) {
      title = tr(menu_pages[i-MENU_GROUP_BASE].title);
      label_width -= 24;
      linux_icon(IC_FORWARD,row.x+row.w-25,row.y+(row.h-16)/2,16,color,0);
    } else if (desktop) {
      unsigned number = (unsigned)(i-MENU_FIRST_DESKTOP+1);
      windows_desktop_label(number,desktop_label);
      title = desktop_label;
      int arrows=desktop_arrow_space(row.w), end=row.x+row.w-arrows;
      struct ControlRect edit=desktop_edit_box(row);
      label_width -= arrows+edit.w;
      if (enabled && window_fullscreen_id()==WIN_NONE) {
        if (!selected) rounded(edit.x+2,row.y+5,edit.w-4,row.h-10,6,TINT);
        linux_icon(IC_PATH_EDIT,edit.x+(edit.w-16)/2,row.y+(row.h-16)/2,16,selected ? ON_ACCENT : ACCENT,0);
        control_hint(edit,T_virtual_desktop_rename);
      }
      int text=text_width(title)+12;
      if (label_width>=text+24) {
        windows_desktop_icons(number,row.x+41+text,row.y,label_width-text,row.h,color);
        label_width=text;
      }
      if (arrows) {
        for (int k=0;k<2;++k) {
          bool available=enabled && (k ? number<windows_desktop_count() : number>1);
          int x=end+k*DESKTOP_ARROW;
          if (available) {
            if (!selected) rounded(x+2,row.y+5,DESKTOP_ARROW-4,row.h-10,6,TINT);
            linux_icon(k ? IC_DOWN : IC_UP,x+(DESKTOP_ARROW-16)/2,row.y+(row.h-16)/2,16,
                       selected ? ON_ACCENT : ACCENT,0);
          }
        }
      }
      if (menu.press.active && menu.press.moved && menu.press.drop==index && menu.press.row!=index)
        rect(row.x+4,index<menu.press.row ? row.y : row.y+row.h-3,row.w-8,3,ACCENT);
    } else if (i == MENU_BACKGROUND_DESKTOP) title = tr(T_virtual_desktop_background);
    else if (i == MENU_NEW_DESKTOP) title = tr(T_virtual_desktop_new);
    else if (i == MENU_CLOSE_DESKTOP) title = tr(T_virtual_desktop_close);
    else if (i >= MENU_DESKTOP && i <= MENU_AGENT) {
      enum HomeMode mode = desktop_menu_mode(i-MENU_DESKTOP);
      title = tr(desktop_mode_label(mode));
      label_width -= 24;
      if (mode == desktop_mode())
        linux_icon(IC_CHECK,row.x+row.w-25,row.y+(row.h-16)/2,16,color,0);
    } else if (i == MENU_SWITCHER) title = tr(T_window_switcher);
    else if (i == MENU_OTHER_WINDOWS) title = tr(others==OTHERS_RESTORE ? T_restore_others : T_minimize_others);
    else if (i == MENU_SHOW_DESKTOP) title = tr(restoring ? T_windows_restore : T_show_desktop);
    else if (i == MENU_SHORTCUTS) title = tr(T_shortcuts_title);
    else if (i == MENU_RECENT_FILES) title = tr(T_files_recent);
    else if (i == MENU_EXIT_FULLSCREEN) title = tr(T_exit_fullscreen);
    else if (i == MENU_MAIL) title = tr(T_mail_app);
    else if (i == MENU_SPOTIFY) title = tr(T_spotify_app);
    else if (i == MENU_NETFLIX) title = tr(T_netflix_app);
    else if (i == MENU_CHROME) title = tr(T_browser);
    else title = window_title(system_items[i].id);
    row_label(row.x+41,row.y,label_width,row.h,title,color,1,false);
    if (i == MENU_SETTINGS || i == MENU_AGENT || i == MENU_GROUP_BASE+MENU_MANAGEMENT)
      rect(row.x+8,row.y+row.h-1,row.w-16,1,LINE);
  }
  scroll_bar_draw(layout.bar,scroll);
}
void shell_draw_menu(int height) {
  if (!menu.open) return;
  struct MenuLayout root = root_layout(height);
  bool child = menu.page != MENU_ROOT;
  const struct ScrollBarInput idle = {0};
  draw_menu_page(root,MENU_ROOT,child ? menu.parent_first : menu.first,
                 child ? menu.parent_selection : menu.selection,child ? &idle : &menu.scroll);
  if (child) {
    struct MenuLayout layout = menu_layout(height);
    draw_menu_page(layout,menu.page,menu.first,menu.selection,&menu.scroll);
  }
}
static void change_menu_page(enum MenuPage page,int selection) {
  menu.page = page;
  menu.first = page == MENU_ROOT ? menu.parent_first : 0;
  menu.selection = selection;
  memset(&menu.scroll,0,sizeof menu.scroll);
  memset(&menu.press,0,sizeof menu.press);
  if (menu_layout(windows_height()).bar.last) scroll_bar_show(&menu.scroll,hal.millis());
  desktop_invalidate();
}
static void select_menu(int index) {
  if (index < 0 || index >= menu_count()) { shell_menu_close(); return; }
  int row = index;
  index = menu_item(index);
  if (index >= MENU_GROUP_BASE) {
    menu.parent_first = menu.first;
    menu.parent_selection = row;
    change_menu_page((enum MenuPage)(index-MENU_GROUP_BASE),0);
    return;
  }
  if (!menu_item_enabled(index)) return;
  shell_menu_close();
  if (index >= 0 && index < LENGTH(system_items)) {
    if (index >= MENU_DESKTOP && index <= MENU_AGENT)
      desktop_set_mode(desktop_menu_mode(index-MENU_DESKTOP));
    else if (index == MENU_SWITCHER) windows_switcher_open(false,false);
    else if (index == MENU_SHOW_DESKTOP) windows_desktop_toggle();
    else if (index == MENU_OTHER_WINDOWS) windows_other_action(true);
    else if (index == MENU_SHORTCUTS) linux_open_shortcuts();
    else if (index == MENU_RECENT_FILES) linux_open_recent_files();
    else if (index == MENU_EXIT_FULLSCREEN) send_frame((char)HOST_FULLSCREEN_FRAME,"exit");
    else if (index == MENU_MAIL) app_view_open_mail();
    else if (index == MENU_SVN) svn_open(NULL);
    else if (index == MENU_NETFLIX) send_frame('L',NETFLIX_APP_ID);
    else if (index == MENU_SPOTIFY) send_frame('L',SPOTIFY_APP_ID);
    else if (index == MENU_BACKGROUND_DESKTOP) windows_desktop_create_background();
    else if (index == MENU_NEW_DESKTOP) windows_desktop_create();
    else if (index == MENU_CLOSE_DESKTOP) windows_desktop_close(windows_desktop_current());
    else if (index >= MENU_FIRST_DESKTOP) windows_desktop_switch((unsigned)(index-MENU_FIRST_DESKTOP+1));
    else linux_open_panel(system_items[index].id);
  }
}

void shell_menu_open_desktops(void) {
  if (screen_guard_active() || power_waiting()) return;
  if (menu.open && menu.page == MENU_VIRTUAL_DESKTOPS) { shell_menu_close(); return; }
  shell_menu_close();
  menu.open = true;
  for (int row=0;row<page_count(MENU_ROOT);++row) {
    if (page_item(MENU_ROOT,row) != MENU_GROUP_BASE+MENU_VIRTUAL_DESKTOPS) continue;
    menu.selection = row;
    root_layout(windows_height());
    select_menu(row);
    menu.selection = (int)windows_desktop_current()-1;
    menu.opening_press = linux_pointer_pressed();
    break;
  }
}

static int menu_hit(struct MenuLayout layout,int x,int y) {
  int row = list_view_hit(layout.list,x,y);
  return row < 0 ? -1 : (int)menu.first+row;
}

static void target_menu(int x,int y,int height) {
  if (menu.page != MENU_ROOT && control_contains(root_layout(height).box,x,y))
    change_menu_page(MENU_ROOT,menu.parent_selection);
}

bool shell_menu_tap(int x, int y, int height) {
  if (!menu.open) return false;
  target_menu(x,y,height);
  struct MenuLayout layout = menu_layout(height);
  int index = menu_hit(layout,x,y);
  int action=desktop_row_action(layout,index,x);
  if (action) desktop_activate_row(index,action);
  else if (index >= 0 || !control_contains(layout.box,x,y)) select_menu(index);
  return true;
}

bool shell_menu_motion(int x,int y,bool down,int height) {
  if (!menu.open) return false;
  // 從其他控制項按下時開啟的選單，不能接收該次拖曳或用放開位置重設鍵盤選取列。
  menu.opening_release=menu.opening_press && !down;
  if (menu.opening_press) {
    menu.opening_press=down;
    return true;
  }
  if (!down && !menu.press.active && !menu.scroll.dragging) return false;
  if (!menu.press.active && !menu.scroll.dragging) target_menu(x,y,height);
  struct MenuLayout layout = menu_layout(height);
  uint64_t now = hal.millis();
  if (menu.scroll.dragging) {
    if (scroll_bar_motion(layout.bar,&menu.scroll,y,down,now,&menu.first) || !down)
      desktop_invalidate();
    return true;
  }
  if (!menu.press.active) {
    if (!control_contains(layout.box,x,y)) select_menu(-1);
    else if (scroll_bar_press(layout.bar,&menu.scroll,x,y,now,&menu.first)) {
      menu.selection = -1;
      desktop_invalidate();
    } else {
      menu.selection = menu.press.row = menu_hit(layout,x,y);
      menu.press.action = desktop_row_action(layout,menu.press.row,x);
      menu.press.drop = -1;
      menu.press.revision = windows_desktop_revision();
      menu.press.x = x;
      menu.press.y = y;
      menu.press.first = menu.first;
      menu.press.active = true;
      menu.press.moved = false;
      desktop_invalidate();
    }
    return true;
  }
  int travel = menu.press.y-y;
  if (abs(travel) >= MENU_DRAG_THRESHOLD || abs(menu.press.x-x) >= MENU_DRAG_THRESHOLD)
    menu.press.moved = true;
  if (menu.page==MENU_VIRTUAL_DESKTOPS && menu.press.revision!=windows_desktop_revision()) {
    // 按住期間若 Agent 已調整桌面，放開時不得操作新編號代表的另一個桌面。
    menu.press.moved=true;
    menu.press.drop=menu.selection=-1;
    menu.press.active=down;
    desktop_invalidate();
    return true;
  }
  if (menu.press.moved && !menu.press.action && !layout.bar.last && desktop_menu_row(menu.press.row)) {
    int target=menu_hit(layout,x,y);
    if (!desktop_menu_row(target)) target=-1;
    if (menu.press.drop!=target) { menu.press.drop=target; desktop_invalidate(); }
    if (!down) {
      menu.press.active=false;
      desktop_move_row(menu.press.row,target);
    }
    return true;
  }
  if (menu.press.moved) {
    bool redraw = menu.selection >= 0;
    menu.selection = -1;
    if (layout.bar.last) {
      size_t first = scroll_step(menu.press.first,layout.bar.last,travel/layout.list.row_height);
      if (first != menu.first || abs(travel) >= MENU_DRAG_THRESHOLD) {
        if (scroll_bar_show(&menu.scroll,now) || first != menu.first) redraw = true;
        menu.first = first;
      }
    }
    if (redraw) desktop_invalidate();
  }
  if (!down) {
    menu.press.active = false;
    int row = menu_hit(layout,x,y);
    if (!menu.press.moved && row >= 0 && row == menu.press.row &&
        menu.press.action==desktop_row_action(layout,row,x)) {
      if (menu.press.action) desktop_activate_row(row,menu.press.action);
      else select_menu(row);
    }
  }
  return true;
}

bool shell_menu_scroll(int x,int y,int lines,int height) {
  if (!menu.open) return false;
  if (!menu.press.active && !menu.scroll.dragging) target_menu(x,y,height);
  struct MenuLayout layout = menu_layout(height);
  if (!menu.press.active && !menu.scroll.dragging && layout.bar.last && lines &&
      control_contains(layout.box,x,y)) {
    menu.first = scroll_step(menu.first,layout.bar.last,lines);
    menu.selection = menu_hit(layout,x,y);
    scroll_bar_show(&menu.scroll,hal.millis());
    desktop_invalidate();
  }
  return true;
}

bool shell_menu_hover(int x,int y,int height) {
  if (!menu.open) return false;
  if (menu.opening_press || menu.opening_release || menu.press.active || menu.scroll.dragging) return true;
  if (menu.page != MENU_ROOT) {
    struct MenuLayout root = root_layout(height);
    int row = list_view_hit(root.list,x,y);
    if (row >= 0 && row+(int)menu.parent_first == menu.parent_selection) return true;
    target_menu(x,y,height);
  }
  struct MenuLayout layout = menu_layout(height);
  int row = menu_hit(layout,x,y);
  bool redraw = scroll_bar_hover(layout.bar,&menu.scroll,x,y,hal.millis());
  if (redraw || row != menu.selection) desktop_invalidate();
  menu.selection = row;
  if (row >= 0 && menu.page == MENU_ROOT && menu_item(row) >= MENU_GROUP_BASE) {
    select_menu(row);
    menu.selection = -1;
  }
  return true;
}

#include "../connectivity/airdrop-settings.inc"
static void bmc_health_tick(uint64_t now);
static void settings_scroll_tick(uint64_t now);
void shell_menu_tick(uint64_t now) {
  if (menu.open && scroll_bar_tick(&menu.scroll,now)) desktop_invalidate();
  drop_tick(now);
  settings_scroll_tick(now);
  bmc_health_tick(now);
}

bool shell_menu_key(unsigned key, bool down, bool shift) {
  if (key == KEY_F10) {
    if (down)
      toggle_menu();
    return true;
  }
  if (!menu.open)
    return false;
  if (!down)
    return true;
  struct MenuLayout layout = menu_layout(windows_height());
  if (key == KEY_ESCAPE || key == KEY_LEFT) {
    if (menu.page != MENU_ROOT) change_menu_page(MENU_ROOT,menu.parent_selection);
    else if (key == KEY_ESCAPE) shell_menu_close();
    return true;
  }
  if (key == KEY_RIGHT) {
    if (!menu.press.active && !menu.scroll.dragging && menu.selection >= 0 &&
        menu_item(menu.selection) >= MENU_GROUP_BASE) select_menu(menu.selection);
    return true;
  }
  if (key == KEY_ENTER || key == KEY_KP_ENTER) {
    if (!menu.press.active && !menu.scroll.dragging && layout.list.rows)
      select_menu(menu.selection < 0 ? (int)menu.first : menu.selection);
    return true;
  }
  if (!layout.list.rows || menu.press.active || menu.scroll.dragging) return true;
  if (menu.page == MENU_VIRTUAL_DESKTOPS) {
    if (key==KEY_F2 && desktop_menu_row(menu.selection)) {
      edit_desktop_name(menu.selection);
      return true;
    }
    if (shift && (key==KEY_UP || key==KEY_DOWN) && desktop_menu_row(menu.selection)) {
      desktop_move_row(menu.selection,menu.selection+(key==KEY_UP ? -1 : 1));
      return true;
    }
    char digit = key>=KEY_1 && key<=KEY_8 ? '1'+(int)(key-KEY_1) : keypad_character(key);
    if (digit >= '1' && digit <= '8') {
      unsigned number = (unsigned)(digit-'0');
      // 不存在的編號不可落到下方的新增或關閉項目。
      if (number <= windows_desktop_count()) {
        if (shift) window_move_to_desktop(window_focus(),number);
        else select_menu((int)number-1);
      }
      return true;
    }
  }
  int selected = menu.selection;
  const int count = menu_count();
  switch (key) {
  case KEY_HOME: selected = 0; break;
  case KEY_END: selected = count-1; break;
  case KEY_DOWN: case KEY_TAB:
    selected = selected < 0 ? (int)menu.first : (selected+1)%count;
    break;
  case KEY_UP:
    if (selected < 0 && menu.first) selected = (int)menu.first-1;
    else selected = selected > 0 ? selected-1 : count-1;
    break;
  case KEY_PAGEUP:
    selected = selected < 0 ? (int)menu.first : selected-layout.list.rows;
    break;
  case KEY_PAGEDOWN:
    selected = selected < 0 ? (int)menu.first+layout.list.rows-1 : selected+layout.list.rows;
    break;
  default: return true;
  }
  menu.selection = selected < 0 ? 0 : selected >= count ? count-1 : selected;
  size_t previous = menu.first;
  menu_layout(windows_height());
  if (menu.first != previous) scroll_bar_show(&menu.scroll,hal.millis());
  desktop_invalidate();
  return true;
}
enum { GRID_GAP = 14, GRID_LEFT = 16, GRID_TOP = 58, GRID_FOOT = 32,
       GROUP_HEADER = 38, GROUP_ROW = 36, GROUP_ROW_MIN = 28, GROUP_BOTTOM = 7,
       SETTINGS_SCROLL_GUTTER = 20 };
static int settings_focus_group, settings_focus_row;
static unsigned settings_switch_error;
static size_t settings_offset;
static struct ScrollBarInput settings_scroll;
static struct { size_t offset; int x, y; bool active, moved; } settings_press;

#ifndef BMC_SETTINGS_DIR
#define BMC_SETTINGS_DIR "/etc/agenticos"
#endif
#ifndef BMC_STATE_DIR
#define BMC_STATE_DIR "/run/agenticos-bmc"
#endif
static const struct SettingsEntry *port_entry;
static char port_text[6];
static bool port_replace, port_focus, port_saved;
static unsigned port_error;
static uint64_t port_next_check;
static struct BmcHealth {
  unsigned label, port;
  bool missing_ipmi;
  char address[64];
  struct BmcScope scope;
} port_health;
static char port_local_ip[INET6_ADDRSTRLEN];
static size_t port_scope_offset;
static uint64_t port_ip_check;

static const char *bmc_disabled_flag(const struct SettingsEntry *entry) {
  if (entry->title == T_settings_ipmi) return "ipmi.disabled";
  if (entry->title == T_settings_redfish) return "redfish.disabled";
  return NULL;
}
static const char *bmc_port_file(const struct SettingsEntry *entry) {
  return entry->title == T_settings_ipmi ? "ipmi.listen-port" : "redfish.listen-port";
}
static unsigned parse_port(const char *text) {
  if (!*text || strspn(text,"0123456789") != strlen(text)) return 0;
  unsigned long port = strtoul(text,NULL,10);
  return port && port <= 65535 ? (unsigned)port : 0;
}
static unsigned bmc_requested_port(int dir,const struct SettingsEntry *entry) {
  unsigned port = entry->title == T_settings_ipmi ? 623 : 443;
  if (dir < 0) return port;
  int fd = openat(dir,bmc_port_file(entry),O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);
  if (fd < 0) return errno == ENOENT ? port : 0;
  char text[8];
  ssize_t bytes = read(fd,text,sizeof text-1);
  close(fd);
  if (bytes <= 0 || bytes >= (ssize_t)sizeof text-1 || text[bytes-1] != '\n') return 0;
  text[bytes-1] = 0;
  return parse_port(text);
}
static bool bmc_owner_alive(unsigned pid,uint64_t start) {
  if (!pid) return false;
  char path[44], stat[1024];
  snprintf(path,sizeof path,"/proc/%u/stat",pid);
  int fd = open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
  if (fd < 0) return false;
  ssize_t count = read(fd,stat,sizeof stat-1);
  close(fd);
  if (count <= 0) return false;
  stat[count] = 0;
  char *name = strrchr(stat,')');
  if (!name || name[1] != ' ' || !name[2] || name[2] == 'Z' || name[2] == 'X') return false;
  char *field = name+2;
  for (unsigned i=3; i<22; ++i) {
    field = strchr(field,' ');
    if (!field) return false;
    ++field;
  }
  char *end;
  uint64_t actual = strtoull(field,&end,10);
  return end != field && *end == ' ' && actual == start;
}
static void bmc_read_scope(int directory,bool ipmi,unsigned port,struct BmcScope *scope) {
  int fd = openat(directory,ipmi ? "ipmi.scope" : "redfish.scope",
                  O_RDONLY|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC);
  if (fd < 0) return;
  char line[801];
  struct stat file;
  ssize_t bytes = 0;
  if (!fstat(fd,&file) && S_ISREG(file.st_mode) && !file.st_uid && !(file.st_mode & 022))
    bytes = read(fd,line,sizeof line);
  close(fd);
  if (bytes <= 0 || bytes >= (ssize_t)sizeof line || line[bytes-1] != '\n') return;
  line[bytes-1] = 0;
  struct BmcScope parsed;
  unsigned pid;
  uint64_t start;
  if (bmc_parse_scope(line,port,&pid,&start,&parsed) && bmc_owner_alive(pid,start))
    *scope = parsed;
}
static void bmc_find_local_ip(uint64_t now) {
  char candidate[INET6_ADDRSTRLEN] = "";
  struct NetworkStatus network;
  if (network_sample(&network,true)) {
    const char *addresses[] = {network.cable.ipv4,network.wifi.ipv4,
                               network.cable.ipv6,network.wifi.ipv6};
    for (int i=0; i<LENGTH(addresses); ++i) {
      size_t n = strcspn(addresses[i],"/");
      if (!n || n >= sizeof candidate) continue;
      memcpy(candidate,addresses[i],n);
      candidate[n] = 0;
      if (bmc_ip_text(candidate)) break;
      candidate[0] = 0;
    }
  }
  port_ip_check = now+5000;
  if (strcmp(port_local_ip,candidate)) {
    snprintf(port_local_ip,sizeof port_local_ip,"%s",candidate);
    desktop_invalidate();
  }
}
static struct BmcHealth bmc_read_health(const struct SettingsEntry *entry) {
  bool ipmi = entry->title == T_settings_ipmi;
  struct BmcHealth result = {.label=T_settings_listener_unconfigured};
  result.missing_ipmi = ipmi && ((access("/usr/sbin/ipmi_sim",X_OK) && access("/usr/bin/ipmi_sim",X_OK)) ||
                                (access("/usr/sbin/sdrcomp",X_OK) && access("/usr/bin/sdrcomp",X_OK)));
  int config = open(BMC_SETTINGS_DIR,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  result.port = bmc_requested_port(config,entry);
  if (config < 0) return result;
  struct stat file;
  bool have_profile = fstatat(config,ipmi ? "ipmi.listener.json" : "redfish.listener.json",&file,AT_SYMLINK_NOFOLLOW) == 0;
  bool disabled = fstatat(config,bmc_disabled_flag(entry),&file,AT_SYMLINK_NOFOLLOW) == 0;
  close(config);
  if (disabled || !have_profile || !result.port) {
    if (disabled) result.label = T_settings_switch_off;
    else if (have_profile) result.label = T_settings_listener_invalid;
    return result;
  }
  result.label = T_settings_listener_unavailable;
  int run = open(BMC_STATE_DIR,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  if (run < 0) return result;
  bmc_read_scope(run,ipmi,result.port,&result.scope);
  int fd = openat(run,ipmi ? "ipmi.status" : "redfish.status",O_RDONLY|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC);
  close(run);
  if (fd < 0) return result;
  char line[194], state[24], address[64];
  ssize_t count = read(fd,line,sizeof line-1);
  close(fd);
  if (count < 1 || line[count-1] != '\n') return result;
  line[count] = 0;
  unsigned pid, port;
  uint64_t start;
  if (sscanf(line,"v1\t%u\t%" SCNu64 "\t%u\t%23s\t%63s",&pid,&start,&port,state,address) != 5 ||
      !bmc_owner_alive(pid,start)) return result;
  static const struct { const char *state; unsigned label; } states[] = {
    {"applying",T_settings_listener_applying}, {"listening",T_settings_listener_active},
    {"address_in_use",T_settings_listener_conflict}, {"address_unavailable",T_settings_listener_address},
    {"permission_denied",T_settings_listener_access}, {"configuration_error",T_settings_listener_invalid},
    {"startup_failed",T_settings_listener_failed}
  };
  if (!strcmp(state,"listening") && strspn(address,"0123456789abcdefABCDEF:.[]%") == strlen(address))
    snprintf(result.address,sizeof result.address,"%s",address);
  if (port != result.port) result.label = T_settings_listener_applying;
  else for (int i=0; i<LENGTH(states); ++i) {
    if (!strcmp(state,states[i].state)) { result.label = states[i].label; break; }
  }
  return result;
}
static void bmc_health_tick(uint64_t now) {
  if (!port_entry || window_focus() != WIN_SETTINGS || now < port_next_check) return;
  port_next_check = now+1000;
  struct BmcHealth refreshed = bmc_read_health(port_entry);
  if (refreshed.label == T_settings_listener_unconfigured && now >= port_ip_check)
    bmc_find_local_ip(now);
  if (refreshed.label != port_health.label || refreshed.port != port_health.port ||
      refreshed.missing_ipmi != port_health.missing_ipmi ||
      strcmp(refreshed.address,port_health.address) ||
      refreshed.scope.count != port_health.scope.count ||
      strcmp(refreshed.scope.bind,port_health.scope.bind) ||
      memcmp(refreshed.scope.sources,port_health.scope.sources,sizeof refreshed.scope.sources)) {
    if (port_replace && refreshed.port && refreshed.port != port_health.port) {
      snprintf(port_text,sizeof port_text,"%u",refreshed.port);
      port_saved = false;
    }
    if (refreshed.scope.count != port_health.scope.count) port_scope_offset = 0;
    port_health = refreshed;
    desktop_invalidate();
  }
}
static void bmc_port_open(const struct SettingsEntry *entry) {
  port_health = bmc_read_health(entry);
  if (port_health.label == T_settings_listener_unconfigured) bmc_find_local_ip(hal.millis());
  else port_ip_check = 0;
  port_scope_offset = 0;
  unsigned port = port_health.port ? port_health.port : entry->title == T_settings_ipmi ? 623 : 443;
  snprintf(port_text,sizeof port_text,"%u",port);
  port_entry = entry;
  port_focus = port_replace = true;
  port_saved = false;
  port_next_check = hal.millis()+1000;
  port_error = 0;
  input_caret_reset();
  desktop_invalidate();
}
static void bmc_port_save(void) {
  unsigned port = parse_port(port_text);
  if (!port) {
    port_error = T_settings_port_invalid;
    return;
  }
  char name[] = BMC_SETTINGS_DIR "/.listen-port.XXXXXX";
  int fd = mkstemp(name);
  bool saved = false;
  if (fd >= 0) {
    bool written = !fchmod(fd,0644) && dprintf(fd,"%u\n",port) > 0 && !fsync(fd);
    if (!close(fd) && written) {
      int dir = open(BMC_SETTINGS_DIR,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
      if (dir >= 0) {
        saved = !renameat(AT_FDCWD,name,dir,bmc_port_file(port_entry)) && !fsync(dir);
        close(dir);
      }
    }
    if (!saved) unlink(name);
  }
  if (saved) {
    port_focus = false;
    port_saved = port_replace = true;
    port_health = bmc_read_health(port_entry);
    port_next_check = hal.millis()+1000;
    port_error = 0;
  }
  else port_error = T_settings_switch_save_failed;
}
const char *shell_settings_port_editor(void) { return port_entry && port_focus ? port_text : NULL; }
void shell_settings_port_character(char c) {
  if (!port_entry) return;
  if (c != '\b' && (c < '0' || c > '9')) return;
  size_t n = port_replace ? 0 : strlen(port_text);
  if (c == '\b') port_text[n ? n-1 : 0] = 0;
  else if (n+1 < sizeof port_text) {
    port_text[n] = c;
    port_text[n+1] = 0;
  }
  port_replace = false;
  port_focus = true;
  port_saved = false;
  port_error = 0;
  input_caret_reset();
  desktop_invalidate();
}
void shell_settings_port_paste(const char *text) {
  size_t length = strcspn(text,"\r\n");
  if (length > 0 && length < sizeof port_text && strspn(text,"0123456789") == length) {
    memcpy(port_text,text,length);
    port_text[length] = 0;
    port_replace = false;
    port_saved = false;
    port_error = 0;
  } else port_error = T_settings_port_invalid;
}
static bool bmc_enabled(int dir,const char *flag) {
  struct stat status;
  return fstatat(dir,flag,&status,AT_SYMLINK_NOFOLLOW) < 0 && errno == ENOENT;
}
static void bmc_toggle(const struct SettingsEntry *entry,const char *flag) {
  int dir = open(BMC_SETTINGS_DIR,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  bool updated = false;
  if (dir >= 0) {
    if (bmc_enabled(dir,flag)) {
      int fd = openat(dir,flag,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0644);
      if (fd >= 0) updated = !close(fd);
    } else updated = !unlinkat(dir,flag,0);
    if (updated) updated = !fsync(dir);
    close(dir);
  }
  settings_switch_error = updated ? 0 : entry->title;
  desktop_invalidate();
}

static const char *setting_title(const struct SettingsEntry *entry) {
  if (entry->key && !strcmp(entry->key,"airdrop")) return "AirDrop";
  return entry->title ? tr(entry->title) : window_title(entry->panel.id);
}
static const char *setting_key(const struct SettingsEntry *entry) {
  return entry->key ? entry->key : window_key(entry->panel.id);
}
static const struct SettingsEntry *setting_entry(int group,int row) {
  if (row < settings[group].count) return &settings[group].rows[row];
  row -= settings[group].count;
  if (group == SETTINGS_INTERACTION && row < LENGTH(keyboard_subpages)) return &keyboard_subpages[row];
  return group == SETTINGS_DEVICE && row < LENGTH(display_subpages) ? &display_subpages[row] : NULL;
}
static unsigned ascii_fold(unsigned char byte) {
  return byte >= 'A' && byte <= 'Z' ? (unsigned)(byte-'A'+'a') : byte;
}
static int match_text(const char *text,const char *word,size_t length) {
  for (const char *at=text; *at; ++at) {
    size_t n = 0;
    while (n < length && at[n] && ascii_fold(at[n]) == ascii_fold(word[n])) ++n;
    if (n == length) return at != text ? 2 : at[n] ? 1 : 0;
  }
  return -1;
}
int shell_search_rank(const char *query,const char *title,const char *const *aliases,size_t count) {
  int rank = 0;
  for (const char *word=query; *word;) {
    word += strspn(word," \t\r\n");
    if (!*word) break;
    size_t length = strcspn(word," \t\r\n");
    int match = match_text(title,word,length);
    if (match < 0) {
      size_t i = 0;
      while (i < count && match_text(aliases[i],word,length) < 0) ++i;
      if (i == count) return -1;
      match = 3;
    }
    rank += match;
    word += length;
  }
  return rank;
}
size_t shell_settings_find(const char *query,struct SettingsMatch *matches,size_t capacity) {
  if (capacity > SETTINGS_MATCH_LIMIT) capacity = SETTINGS_MATCH_LIMIT;
  if (!capacity) return 0;
  int ranks[SETTINGS_MATCH_LIMIT];
  size_t count = 0;
  for (int group=0; group<LENGTH(settings); ++group) {
    const char *category = tr(settings[group].title);
    const struct SettingsEntry *entry;
    for (int row=0; (entry=setting_entry(group,row)); ++row) {
      const char *title = setting_title(entry), *id = setting_key(entry);
      const char *aliases[] = {id,entry->keywords,settings[group].key,category};
      int rank = shell_search_rank(query,title,aliases,LENGTH(aliases));
      if (rank < 0 || (count == capacity && rank >= ranks[count-1])) continue;
      size_t at = count == capacity ? count-1 : count++;
      while (at && rank < ranks[at-1]) {
        ranks[at] = ranks[at-1];
        matches[at] = matches[at-1];
        --at;
      }
      ranks[at] = rank;
      enum Icon icon = entry->panel.id == WIN_LANGUAGE ? linux_locale_icon(desktop_locale()) : entry->panel.icon;
      matches[at] = (struct SettingsMatch){id,title,settings[group].key,category,icon};
    }
  }
  return count;
}

static struct ControlRect settings_search_button(int w) { return (struct ControlRect){GRID_LEFT,11,w-2*GRID_LEFT,36}; }

struct SettingsGrid { int row, header, columns; };
static int settings_columns(int width) { return width >= 640 ? 2 : 1; }
static int settings_rows(int group,int columns) {
  int count = settings[group].count;
  if (columns == 2 && settings[group^1].count > count) count = settings[group^1].count;
  return count;
}
static struct SettingsGrid settings_grid(int width,int height) {
  int columns = settings_columns(width), rows = 0, groups = LENGTH(settings)/columns;
  for (int i = 0; i < LENGTH(settings); i += columns) rows += settings_rows(i,columns);
  int available = height-GRID_TOP-GRID_FOOT-(groups-1)*GRID_GAP-groups*GROUP_BOTTOM;
  int row = (available-GROUP_HEADER*groups)/rows;
  if (row < GROUP_ROW_MIN) row = GROUP_ROW_MIN;
  if (row > GROUP_ROW) row = GROUP_ROW;
  return (struct SettingsGrid){row,GROUP_HEADER,columns};
}
static int settings_card_height(int group,struct SettingsGrid grid) {
  return grid.header + settings_rows(group,grid.columns)*grid.row + GROUP_BOTTOM;
}
static struct ControlRect settings_group(int w,int i,struct SettingsGrid grid) {
  int n = grid.columns, cell = (w-2*GRID_LEFT-(n-1)*GRID_GAP)/n;
  int y = GRID_TOP;
  for (int first = 0; first < i-i%n; first += n) y += settings_card_height(first,grid)+GRID_GAP;
  return (struct ControlRect){GRID_LEFT+i%n*(cell+GRID_GAP),y,cell,settings_card_height(i,grid)};
}
struct SettingsLayout {
  struct SettingsGrid grid;
  struct ControlRect pane;
  struct ScrollBar bar;
  int cards_width;
};
enum { BMC_DETAIL_TOP = 47, BMC_SOURCE_TOP = 379, BMC_SOURCE_ROW = 24 };
static struct SettingsLayout bmc_detail_layout(int w,int h) {
  int bottom = 299;
  if (port_health.scope.count) bottom = BMC_SOURCE_TOP+BMC_SOURCE_ROW*(int)port_health.scope.count+10;
  else if (port_health.label == T_settings_listener_unconfigured) bottom = 396;
  int visible = h > BMC_DETAIL_TOP+4 ? h-BMC_DETAIL_TOP-4 : 0;
  struct ControlRect pane = {0,BMC_DETAIL_TOP,w,visible};
  struct ControlRect track = {w-SETTINGS_SCROLL_GUTTER,BMC_DETAIL_TOP,SETTINGS_SCROLL_GUTTER,visible};
  struct ScrollBar bar = scroll_bar(track,(size_t)(bottom-BMC_DETAIL_TOP),(size_t)visible,port_scope_offset);
  if (port_scope_offset > bar.last) port_scope_offset = bar.last;
  return (struct SettingsLayout){{BMC_SOURCE_ROW,0,1},pane,bar,w-(bar.last ? SETTINGS_SCROLL_GUTTER : 0)};
}
static struct SettingsLayout settings_layout(int w,int h) {
  struct SettingsGrid grid = settings_grid(w,h);
  struct ControlRect last = settings_group(w,LENGTH(settings)-1,grid);
  int bottom = last.y+last.h;
  int visible = h > GRID_TOP+GRID_FOOT ? h-GRID_TOP-GRID_FOOT : 0;
  struct ControlRect pane = {0,GRID_TOP,w,visible};
  struct ControlRect track = {w-SETTINGS_SCROLL_GUTTER,GRID_TOP,SETTINGS_SCROLL_GUTTER,visible};
  struct ScrollBar bar = scroll_bar(track,(size_t)(bottom-GRID_TOP),(size_t)visible,settings_offset);
  if (settings_offset > bar.last) settings_offset = bar.last;
  return (struct SettingsLayout){grid,pane,bar,w-(bar.last ? SETTINGS_SCROLL_GUTTER : 0)};
}
static struct ControlRect settings_card(struct SettingsLayout layout,int group) {
  struct ControlRect card = settings_group(layout.cards_width,group,layout.grid);
  card.y -= (int)settings_offset;
  return card;
}
static void settings_scroll_to(size_t offset) {
  bool visible_changed = scroll_bar_show(&settings_scroll,hal.millis());
  size_t *first = port_entry ? &port_scope_offset : &settings_offset;
  if (visible_changed || *first != offset) desktop_invalidate();
  *first = offset;
}
static void settings_reveal_focus(void) {
  const struct Window *p = window_get(WIN_SETTINGS);
  if (!p->open) return;
  struct SettingsLayout layout = settings_layout(p->w-4,p->h-40);
  struct ControlRect card = settings_card(layout,settings_focus_group);
  int height = layout.grid.row;
  int y = card.y+layout.grid.header+settings_focus_row*height;
  int top = settings_focus_row == 0 ? card.y : y;
  int end = settings_focus_row+1 == settings[settings_focus_group].count ? card.y+card.h : y+height;
  int bottom = layout.pane.y+layout.pane.h;
  int delta = top < layout.pane.y ? top-layout.pane.y : end > bottom ? end-bottom : 0;
  size_t offset = scroll_step(settings_offset,layout.bar.last,delta);
  if (offset != settings_offset) settings_scroll_to(offset);
}
enum AboutAction { ABOUT_REPORT, ABOUT_UPDATE, ABOUT_OK, ABOUT_ACTIONS };
static enum AboutAction about_focus=ABOUT_OK;

void shell_about_open(void) { about_focus=ABOUT_OK; }
static struct ControlRect about_button(enum AboutAction action,int w,int h) {
  int width=w>=480 ? 126 : (w-52)/3;
  int x=action==ABOUT_REPORT ? 14 : w-14-width-(action==ABOUT_UPDATE ? width+8 : 0);
  return (struct ControlRect){x,h-48,width,34};
}
static void about_activate(enum AboutAction action) {
  window_close(WIN_ABOUT);
  if (action==ABOUT_REPORT) linux_open_panel(WIN_HARDWARE);
  if (action==ABOUT_UPDATE) linux_open_panel(WIN_OTA);
}
void shell_about_tap(int x,int y,int w,int h) {
  for (int i=0;i<ABOUT_ACTIONS;++i)
    if (control_contains(about_button(i,w,h),x,y)) { about_activate(i); return; }
}
bool shell_about_key(unsigned key,bool down,bool reverse) {
  switch (key) {
  case KEY_TAB: case KEY_LEFT: case KEY_RIGHT:
    if (down) {
      int step=key==KEY_LEFT || (key==KEY_TAB && reverse) ? -1 : 1;
      about_focus=(about_focus+ABOUT_ACTIONS+step)%ABOUT_ACTIONS;
      desktop_invalidate();
    }
    return true;
  case KEY_ENTER: case KEY_KP_ENTER: case KEY_SPACE: case KEY_ESCAPE:
    if (down) about_activate(key==KEY_ESCAPE ? ABOUT_OK : about_focus);
    return true;
  default: return false;
  }
}
static void settings_release(char *release,size_t cap) {
  const char *product_release=AGENTICOS_RELEASE;
  const char *build=strstr(product_release," build ");
  if (build) {
    char version[48];
    snprintf(version,sizeof version,"%.*s",(int)(build-product_release),product_release);
    snprintf(release,cap,tr(T_about_release),version,build+7);
  } else snprintf(release,cap,"%s",product_release);
}
static void about_draw(int w,int h) {
  struct utsname info={0};
  char kernel[112],release[144],memory[48];
  if (uname(&info)) snprintf(kernel,sizeof kernel,"—");
  else snprintf(kernel,sizeof kernel,"%.38s %.68s",info.sysname,info.release);
  uint64_t pages=memory_pages(false);
  if (pages) snprintf(memory,sizeof memory,"%llu MiB RAM",(unsigned long long)(pages/256));
  else snprintf(memory,sizeof memory,"—");

  const char *architecture=hal.arch;
  if (!strcmp(architecture,"aarch64") || !strcmp(architecture,"arm64")) architecture="ARM64";
  struct DisplayInfo display=linux_display_info();
  const char *device=display.device;
  if (!device) device=tr(T_software_renderer);
  settings_release(release,sizeof release);
  int hero=h>=340 ? 134 : 98;
  int mark_size=h>=340 ? 91 : 68;
  int text_x=w>=480 ? 132 : 100;
  int mark_y=(hero-mark_size)/2;
  rounded(20,mark_y,mark_size,mark_size,19,TINT);
  linux_icon(IC_MARK,25,mark_y+5,mark_size-10,ACCENT,0);
  row_label_pixels(text_x,hero/2-39,w-text_x-15,46,"AgenticOS",INK,w>=480 ? 43 : 33,false);
  int badge_w=text_width_pixels(release,14)+20;
  if (badge_w>w-text_x-14) badge_w=w-text_x-14;
  rounded(text_x,hero/2+10,badge_w,25,7,ROW_SURFACE);
  row_label_pixels(text_x+9,hero/2+10,badge_w-17,25,release,INK,14,false);
  rect(14,hero,w-28,1,LINE);

  int top=hero+14,row=(h-top-81)/4;
  if (row>39) row=39;
  if (row<20) row=20;
  control_card(14,top,w-28,4*row);
  static const unsigned titles[]={T_about_kernel,T_about_arch,T_hw_memory,T_about_graphics};
  static const enum Icon icons[]={IC_INFO,IC_SETTINGS,IC_USAGE,IC_COLORS};
  const char *values[]={kernel,architecture,memory,device};
  int label_w=(w-28)*2/5;
  for (int i=0;i<4;++i) {
    int y=top+i*row;
    if (i) rect(24,y,w-48,1,LINE);
    linux_icon(icons[i],25,y+(row-17)/2,17,ACCENT,0);
    row_label_pixels(49,y,label_w-36,row,tr(titles[i]),INK,14,false);
    int left=14+label_w, right=w-24;
    int width=text_width_pixels(values[i],14);
    int x=right-width>left ? right-width : left;
    row_label_pixels(x,y,right-x,row,values[i],INK,14,false);
  }
  if (top+4*row+18<=h-51)
    row_label_pixels(14,top+4*row+4,w-28,h-51-top-4*row-4,"© AgenticOS",DIM,12,true);

  static const unsigned actions[]={T_about_system_report,T_ota_title,T_vault_confirm};
  for (int i=0;i<ABOUT_ACTIONS;++i) {
    struct ControlRect r=about_button(i,w,h);
    bool primary=i==ABOUT_OK;
    if (window_focus()==WIN_ABOUT && (int)about_focus==i) control_focus_outline(r);
    control_face(r.x,r.y,r.w,r.h,primary);
    row_label_pixels(r.x+5,r.y,r.w-10,r.h,tr(actions[i]),primary ? ON_ACCENT : INK,w>=480 ? 14 : 12,true);
    control_hint(r,actions[i]);
  }
}
static const char *settings_dock_name(void);
#include "../monitor/ram-cache-view.inc"
static const char *settings_summary(const struct SettingsEntry *entry,int policy,struct DesktopIndicators state,
                                    char *out,size_t cap) {
  switch (entry->panel.id) {
  case WIN_NONE: {
    if (entry->key && !strcmp(entry->key,"airdrop")) return drop_text(drop.mode);
    if (entry->title==T_settings_ram_cache) {
      unsigned limit = ram_usage().limit;
      if (!limit) return tr(T_ram_cache_missing);
      snprintf(out,cap,"%u MiB",limit);
      return out;
    }
    unsigned port = bmc_requested_port(policy,entry);
    if (!port) return tr(T_settings_listener_invalid);
    snprintf(out,cap,tr(T_settings_port_detail),port);
    return out;
  }
  case WIN_WIFI: {
    const char *name = linux_status_wifi_name();
    if (!state.connected) return tr(T_disconnected);
    if (!state.wireless || !name || !*name) return tr(T_connected);
    snprintf(out,cap,"%s (%s)",tr(T_connected),name);
    return out;
  }
  case WIN_BLUETOOTH:
    switch (bluetooth_indicator()) {
    case BT_CONNECTED: return tr(T_connected);
    case BT_SEARCHING: return tr(T_bt_searching);
    case BT_ON: return tr(T_settings_switch_on);
    case BT_OFF: return tr(T_settings_switch_off);
    default: return "—";
    }
  case WIN_PROVIDER: return desktop_provider_name();
  case WIN_LANGUAGE: return desktop_locale_name(desktop_locale());
  case WIN_INPUT: return desktop_input_name(desktop_input_option());
  case WIN_VOICE: return desktop_voice_follows_system()?tr(T_follow_system):desktop_locale_name(desktop_voice_locale());
  case WIN_MOUSE: return tr(T_settings_mouse_detail);
  case WIN_TOUCHPAD: return tr(T_settings_touchpad_detail);
  case WIN_MOUSE_KEYS: return tr(T_settings_mouse_keys_detail);
  case WIN_DISPLAY: {
    if (entry->title == T_theme_title) return tr(theme_preset_title(theme_drawing()));
    struct DisplayInfo d = linux_display_info();
    uint64_t rate = d.refresh_millihertz;
    snprintf(out,cap,"%u × %u",d.width ? d.width : (unsigned)windows_width(),
             d.height ? d.height : (unsigned)windows_height()+LINUX_STATUS_HEIGHT);
    size_t n = strlen(out);
    if (rate) snprintf(out+n,cap-n," · %" PRIu64 " Hz",(rate+500)/1000);
    return out;
  }
  case WIN_AUDIO_DEVICES:
    if (state.volume < 0) return tr(T_settings_audio_detail);
    snprintf(out,cap,"%d%%",state.volume);
    return out;
  case WIN_POWER:
    if (state.charge < 0) return tr(T_battery_empty);
    snprintf(out,cap,"%d%%",state.charge);
    return out;
  case WIN_POWER_PROFILE: return tr(T_settings_energy_detail);
  case WIN_POWER_ACTIONS: return tr(T_settings_power_detail);
  case WIN_DOCK: return settings_dock_name();
  case WIN_PRINT: return tr(T_settings_print_detail);
  case WIN_ACCOUNT: return desktop_account_label();
  case WIN_VAULT: return tr(T_settings_vault_detail);
  case WIN_USAGE: return tr(T_settings_usage_detail);
  case WIN_MEMORY: return tr(T_settings_memory_detail);
  case WIN_TIME: {
    const char *clock,*date;
    linux_desktop_clock_text(&clock,&date);
    return clock;
  }
  case WIN_DEVELOPMENT: return tr(T_settings_dev_detail);
  case WIN_STARTUP_APPS: {
    int count = startup_apps_enabled_count();
    if (count < 0) return "—";
    snprintf(out,cap,tr(T_settings_startup_detail),count);
    return out;
  }
  case WIN_FILES: return tr(T_settings_file_detail);
  default: return "";
  }
}
static void settings_footer(int w,int h,struct DesktopIndicators state) {
  char version[96],status[160];
  settings_release(version,sizeof version);
  int width = text_width_pixels(version,13), available = w-2*GRID_LEFT;
  if (width > available) width = available;
  control_ellipsis((struct ControlRect){w-GRID_LEFT-width,h-GRID_FOOT,width,GRID_FOOT},version,DIM,13);
  if (available-width > 180) {
    snprintf(status,sizeof status,"%s · AgenticOS · %s %s",tr(T_settings_status_label),window_title(WIN_WIFI),
             tr(state.connected ? T_connected : T_disconnected));
    control_ellipsis((struct ControlRect){GRID_LEFT,h-GRID_FOOT,available-width-16,GRID_FOOT},status,DIM,13);
  }
}
void shell_settings_draw(enum WinId id,int w,int h) {
  if (id==WIN_ABOUT) { about_draw(w,h); return; }
  if (drop.page) {drop_draw(w);return;}
  if (cache_page) { cache_draw(w); return; }
  if (port_entry) {
    control_detail_title(12,w-12,setting_title(port_entry),T_back);
    struct SettingsLayout layout = bmc_detail_layout(w,h);
    if (!layout.pane.h) return;
    const struct Window *p = window_get(WIN_SETTINGS);
    int x = p->x+2, y = p->y+36;
    int offset = (int)port_scope_offset;
    int body_w = layout.cards_width;
    linux_viewport(x,y,x,y+layout.pane.y,body_w,layout.pane.h);
    control_card(10,50-offset,body_w-20,125);
    label(21,62-offset,tr(T_settings_listen_port),DIM,1,body_w-20);
    bool focused = window_focus() == WIN_SETTINGS && port_focus;
    control_field(21,86-offset,body_w-42,36,focused);
    if (focused && port_replace) rect(29,95-offset,text_width(port_text)+2,18,TINT);
    input_draw_line(30,96-offset,body_w-27,port_text,NULL,focused);
    unsigned notice = port_error ? port_error : port_saved ? T_settings_listener_saved : T_settings_port_range;
    label(21,133-offset,tr(notice),port_error ? DANGER_INK : DIM,1,body_w-20);
    control_action(body_w-140,185-offset,130,IC_CHECK,tr(T_settings_port_save),true);
    control_card(10,231-offset,body_w-20,64);
    bool applying = port_health.label == T_settings_listener_applying;
    if (applying) linux_activity(21,241-offset,ACCENT);
    label(applying ? 48 : 21,243-offset,tr(port_health.label),INK,1,body_w-20);
    if (*port_health.address) label(21,267-offset,port_health.address,DIM,1,body_w-20);
    else if (port_health.missing_ipmi) label(21,267-offset,tr(T_settings_listener_ipmi_package),DIM,1,body_w-20);
    const struct BmcScope *scope = &port_health.scope;
    if (scope->count) {
      control_card(10,302-offset,body_w-20,BMC_SOURCE_TOP-296+BMC_SOURCE_ROW*(int)scope->count);
      label(21,311-offset,tr(T_settings_listener_bind),INK,1,body_w-20);
      label(21,333-offset,scope->bind,DIM,1,body_w-20);
      label(21,357-offset,tr(T_settings_listener_sources),INK,1,body_w-20);
      struct ListView clients = list_view((struct ControlRect){17,BMC_SOURCE_TOP-offset,
          body_w-34,BMC_SOURCE_ROW*(int)scope->count},BMC_SOURCE_ROW);
      for (unsigned i=0; i<scope->count; ++i) {
        struct ControlRect row = list_view_row(clients,(int)i);
        if (row.y+row.h <= layout.pane.y || row.y >= h) continue;
        list_view_row_draw(row,false,(i & 1) != 0);
        label(row.x+6,row.y+5,scope->sources[i],DIM,1,row.x+row.w-5);
      }
    } else if (port_health.label == T_settings_listener_unconfigured) {
      control_card(10,302-offset,body_w-20,89);
      label(21,311-offset,tr(T_settings_listener_local_ip),INK,1,body_w-20);
      label(21,333-offset,*port_local_ip ? port_local_ip : "—",DIM,1,body_w-20);
      label(21,357-offset,tr(T_settings_listener_setup),DIM,1,body_w-20);
    }
    linux_viewport(x,y,x,y,w,h);
    scroll_bar_draw(layout.bar,&settings_scroll);
    return;
  }
  struct ControlRect search = settings_search_button(w);
  control_field(search.x,search.y,search.w,search.h,false);
  linux_icon(IC_SEARCH,search.x+11,search.y+9,18,DIM,0);
  row_label_pixels(search.x+36,search.y,search.w-44,search.h,tr(T_settings_search),DIM,16,false);
  struct DesktopIndicators state = linux_desktop_indicators();
  settings_footer(w,h,state);
  control_hint(search,T_settings_search);
  struct SettingsLayout layout = settings_layout(w,h);
  if (!layout.pane.h) return;
  int row_height = layout.grid.row;
  const struct Window *p = window_get(WIN_SETTINGS);
  int x = p->x+2, y = p->y+36;
  int bottom = layout.pane.y+layout.pane.h;
  linux_viewport(x,y,x,y+layout.pane.y,w,layout.pane.h);
  int policy = open(BMC_SETTINGS_DIR,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  bool default_policy = policy < 0 && errno == ENOENT;
  for (int i = 0; i < LENGTH(settings); ++i) {
    struct ControlRect r = settings_card(layout,i);
    if (r.y+r.h <= layout.pane.y || r.y >= bottom) continue;
    static const int icons[] = {IC_WIFI,IC_GLOBE,IC_DISPLAY,IC_ACCOUNT};
    rounded(r.x,r.y+2,r.w,r.h,9,LINE);
    control_card(r.x,r.y,r.w,r.h);
    int header = layout.grid.header;
    linux_icon(icons[i],r.x+12,r.y+(header-20)/2,20,INK,i==SETTINGS_CONNECTIONS ? 3 : 0);
    row_label_pixels_weight(r.x+40,r.y,r.w-50,header,tr(settings[i].title),INK,17,false,true);
    for (int j = 0; j < settings[i].count; ++j) {
      const struct SettingsEntry *entry = &settings[i].rows[j];
      struct Panel p = entry->panel;
      if (p.id == WIN_LANGUAGE) p.icon = linux_locale_icon(desktop_locale());
      int y = r.y + layout.grid.header + j * row_height;
      if (y+row_height <= layout.pane.y || y >= bottom) continue;
      if (j) rect(r.x + 42, y, r.w - 54, 1, LINE);
      bool focus = window_focus() == WIN_SETTINGS && i == settings_focus_group && j == settings_focus_row;
      struct ControlRect row = {r.x+6,y,r.w-12,row_height};
      const char *flag = bmc_disabled_flag(entry);
      if (focus) list_view_row_draw(row,true,false);
      linux_icon(p.icon,r.x+13,y+(row_height-18)/2,18,INK,
                 p.id == WIN_WIFI ? 3 : 0);
      int end = r.x + r.w - 10;
      if (flag) {
        bool enabled = policy < 0 ? default_policy : bmc_enabled(policy,flag);
        struct ControlRect toggle = {end-47,y,46,row_height};
        control_switch(toggle,enabled,focus);
        control_hint(toggle,settings_switch_error == entry->title ? T_settings_switch_save_failed :
                         enabled ? T_settings_switch_on : T_settings_switch_off);
        struct ControlRect details = {end-80,y,30,row_height};
        linux_icon(IC_SETTINGS,details.x+7,y+(row_height-16)/2,16,ACCENT,0);
        control_hint(details,T_settings_listener_details);
        end -= 84;
      } else {
        linux_icon(IC_FORWARD,end-17,y+(row_height-14)/2,14,DIM,0);
        end -= 25;
      }
      const char *title = setting_title(entry);
      int left = r.x+40, room = end-left-text_width_pixels(title,15)-18;
      if (room > 40) {
        char out[192];
        const char *value = settings_summary(entry,policy,state,out,sizeof out);
        if (!value || !*value) value = "—";
        int width = text_width_pixels(value,14);
        if (width > room) width = room;
        control_ellipsis((struct ControlRect){end-width,y,width,row_height},value,DIM,14);
        end -= width+10;
      }
      row_label_pixels_weight(left,y,end-left,row_height,title,
          settings_switch_error && settings_switch_error == entry->title ? DANGER_INK : INK,15,false,true);
    }
  }
  if (policy >= 0) close(policy);
  scroll_bar_draw(layout.bar,&settings_scroll);
  linux_viewport(x,y,x,y,w,h);
}
static bool open_setting(int group,int row) {
  port_entry = NULL;
  drop.page=false;
  cache_page = false;
  settings_focus_group = group;
  settings_focus_row = row < settings[group].count ? row : 0;
  const struct SettingsEntry *entry = setting_entry(group,row);
  if(entry->key && !strcmp(entry->key,"airdrop")) {
    linux_open_panel(WIN_SETTINGS);shell_settings_cancel_scroll();
    drop.page=true;drop.choice=drop.mode;desktop_invalidate();return true;
  }
  if (entry->title==T_settings_ram_cache) {
    linux_open_panel(WIN_SETTINGS);
    shell_settings_cancel_scroll();
    settings_reveal_focus();
    cache_page=true;
    cache_choose(ram_usage().limit);
    return true;
  }
  if (group == SETTINGS_INTERACTION && entry->panel.id == WIN_INPUT) {
    int page = row-settings[group].count;
    return linux_open_keyboard(page < 0 ? KEYBOARD_INPUT : (enum KeyboardPage)page);
  }
  if (bmc_disabled_flag(entry)) {
    linux_open_panel(WIN_SETTINGS);
    settings_reveal_focus();
    return true;
  }
  if (entry->open) return entry->open();
  linux_open_panel(entry->panel.id);
  return true;
}
static void activate_setting(int group,int row) {
  const struct SettingsEntry *entry = setting_entry(group,row);
  const char *flag = bmc_disabled_flag(entry);
  if (!flag) { open_setting(group,row); return; }
  settings_focus_group = group;
  settings_focus_row = row;
  bmc_toggle(entry,flag);
}
static void settings_activate_point(struct SettingsLayout layout,int x,int y) {
  for (int group = 0; group < LENGTH(settings); ++group) {
    struct ControlRect card = settings_card(layout,group);
    int offset = y-card.y-layout.grid.header;
    if (x < card.x || x >= card.x+card.w || offset < 0 ||
        offset >= settings[group].count*layout.grid.row) continue;
    int row = offset/layout.grid.row;
    const struct SettingsEntry *entry = &settings[group].rows[row];
    if (bmc_disabled_flag(entry) && x < card.x+card.w-57) {
      open_setting(group,row);
      bmc_port_open(entry);
    } else activate_setting(group,row);
    return;
  }
}
static void bmc_activate_point(struct SettingsLayout layout,int x,int y) {
  int width = layout.cards_width;
  y += (int)port_scope_offset;
  if (control_contains((struct ControlRect){width-140,185,130,36},x,y)) bmc_port_save();
  else if (control_contains((struct ControlRect){21,86,width-42,36},x,y)) {
    port_focus = true;
    input_caret_reset();
  }
  desktop_invalidate();
}
void shell_settings_tap(int x,int y,int w,int h) {
  if (drop.page) {drop_tap(x,y,w);return;}
  if (cache_page) { cache_tap(x,y,w); return; }
  if (port_entry) {
    if (control_contains(control_detail_back(12),x,y)) {
      shell_settings_cancel_scroll();
      port_entry = NULL;
      desktop_invalidate();
      return;
    }
  } else if (control_contains(settings_search_button(w),x,y)) { linux_open_settings_search(); return; }
  struct SettingsLayout layout = port_entry ? bmc_detail_layout(w,h) : settings_layout(w,h);
  if (!control_contains(layout.pane,x,y)) return;
  if (!layout.bar.last) {
    if (port_entry) bmc_activate_point(layout,x,y);
    else settings_activate_point(layout,x,y);
    return;
  }
  size_t *first = port_entry ? &port_scope_offset : &settings_offset;
  if (scroll_bar_press(layout.bar,&settings_scroll,x,y,hal.millis(),first)) {
    desktop_invalidate();
    return;
  }
  settings_press.offset = *first;
  settings_press.x = x;
  settings_press.y = y;
  settings_press.active = true;
  settings_press.moved = false;
}
void shell_settings_cancel_scroll(void) {
  if (settings_scroll.dragging) desktop_invalidate();
  settings_scroll.dragging = false;
  settings_press.active = false;
}
bool shell_settings_motion(int x,int y,int w,int h,bool down) {
  if (!settings_press.active && !settings_scroll.dragging) return false;
  if (window_focus() != WIN_SETTINGS) {
    shell_settings_cancel_scroll();
    return false;
  }
  struct SettingsLayout layout = port_entry ? bmc_detail_layout(w,h) : settings_layout(w,h);
  size_t *first = port_entry ? &port_scope_offset : &settings_offset;
  if (settings_scroll.dragging) {
    if (scroll_bar_motion(layout.bar,&settings_scroll,y,down,hal.millis(),first) || !down)
      desktop_invalidate();
    return true;
  }
  int travel = settings_press.y-y;
  if (abs(travel) >= MENU_DRAG_THRESHOLD || abs(settings_press.x-x) >= MENU_DRAG_THRESHOLD)
    settings_press.moved = true;
  if (settings_press.moved)
    settings_scroll_to(scroll_step(settings_press.offset,layout.bar.last,travel));
  if (!down) {
    settings_press.active = false;
    if (!settings_press.moved && control_contains(layout.pane,x,y)) {
      if (port_entry) bmc_activate_point(layout,settings_press.x,settings_press.y);
      else settings_activate_point(layout,settings_press.x,settings_press.y);
    }
  }
  return true;
}
void shell_settings_scroll(int x,int y,int w,int h,int lines) {
  if (cache_page || drop.page) return;
  if (settings_press.active || settings_scroll.dragging) return;
  struct SettingsLayout layout = port_entry ? bmc_detail_layout(w,h) : settings_layout(w,h);
  size_t first = port_entry ? port_scope_offset : settings_offset;
  if (layout.bar.last && lines && control_contains(layout.pane,x,y))
    settings_scroll_to(scroll_step(first,layout.bar.last,lines*layout.grid.row));
}
void shell_settings_hover(int x,int y,int w,int h) {
  if (cache_page || drop.page) return;
  struct SettingsLayout layout = port_entry ? bmc_detail_layout(w,h) : settings_layout(w,h);
  if (scroll_bar_hover(layout.bar,&settings_scroll,x,y,hal.millis()))
    desktop_invalidate();
}
static void settings_scroll_tick(uint64_t now) {
  if (window_focus() != WIN_SETTINGS || screen_guard_active() || power_waiting())
    shell_settings_cancel_scroll();
  if (scroll_bar_tick(&settings_scroll,now) && window_content_visible(WIN_SETTINGS))
    desktop_invalidate();
}
bool shell_settings_key(unsigned key,bool down,bool reverse) {
  if (drop.page) {
    if (!down) return true;
    if (key==KEY_ESCAPE) {drop_answer(false,hal.millis());drop.page=false;}
    else if (!drop.question) {
      if (key==KEY_LEFT && drop.choice>0) --drop.choice;
      if (key==KEY_RIGHT && drop.choice<2) ++drop.choice;
      if (key==KEY_ENTER) drop_mode(drop.choice,hal.millis());
    }
    desktop_invalidate();return true;
  }
  if (cache_page) { if (down) cache_key(key); return true; }
  if (port_entry) {
    if (!down) return true;
    static const unsigned pad[] = {KEY_KP_0,KEY_KP_1,KEY_KP_2,KEY_KP_3,KEY_KP_4,
                                   KEY_KP_5,KEY_KP_6,KEY_KP_7,KEY_KP_8,KEY_KP_9};
    if (key >= KEY_1 && key <= KEY_0) shell_settings_port_character("1234567890"[key-KEY_1]);
    else if (key == KEY_BACKSPACE || key == KEY_DELETE) shell_settings_port_character('\b');
    else if (key == KEY_ENTER || key == KEY_KP_ENTER) bmc_port_save();
    else if (key == KEY_ESCAPE) { shell_settings_cancel_scroll(); port_entry = NULL; }
    else if (key == KEY_UP || key == KEY_DOWN || key == KEY_PAGEUP || key == KEY_PAGEDOWN) {
      const struct Window *p = window_get(WIN_SETTINGS);
      struct SettingsLayout layout = bmc_detail_layout(p->w-4,p->h-40);
      int step = key == KEY_PAGEUP || key == KEY_PAGEDOWN ? layout.pane.h : BMC_SOURCE_ROW;
      settings_scroll_to(scroll_step(port_scope_offset,layout.bar.last,
                                     key == KEY_UP || key == KEY_PAGEUP ? -step : step));
    }
    else if (key == KEY_TAB || key == KEY_RIGHT) {
      port_focus = true;
      port_scope_offset = 0;
      input_caret_reset();
    }
    else for (int i = 0; i < LENGTH(pad); ++i) if (key == pad[i]) shell_settings_port_character('0'+i);
    desktop_invalidate();
    return true;
  }
  int group = settings_focus_group, row = settings_focus_row;
  int step = settings_columns(window_get(WIN_SETTINGS)->w-4);
  switch (key) {
  case KEY_ESCAPE:
    if (down) window_close(WIN_SETTINGS);
    return true;
  case KEY_ENTER: case KEY_KP_ENTER: case KEY_SPACE:
    if (down) activate_setting(group,row);
    return true;
  case KEY_TAB:
    row += reverse ? -1 : 1;
    if (row < 0) {
      group = (group+LENGTH(settings)-1)%LENGTH(settings);
      row = settings[group].count-1;
    } else if (row == settings[group].count) {
      group = (group+1)%LENGTH(settings);
      row = 0;
    }
    break;
  case KEY_UP:
    if (row > 0) --row;
    else if (group >= step) { group -= step; row = settings[group].count-1; }
    break;
  case KEY_DOWN:
    if (row+1 < settings[group].count) ++row;
    else if (group+step < LENGTH(settings)) { group += step; row = 0; }
    break;
  case KEY_LEFT: if (group%step) --group; break;
  case KEY_RIGHT: {
    const struct SettingsEntry *entry = setting_entry(group,row);
    if (bmc_disabled_flag(entry)) {
      if (down) bmc_port_open(entry);
      return true;
    }
    if (group%step+1 < step) ++group;
    break;
  }
  case KEY_HOME: group = row = 0; break;
  case KEY_END: group = LENGTH(settings)-1; row = settings[group].count-1; break;
  default: return false;
  }
  if (down) {
    settings_focus_group = group;
    settings_focus_row = row < settings[group].count ? row : settings[group].count-1;
    settings_reveal_focus();
    desktop_invalidate();
  }
  return true;
}

static const char *open_setting_page(const char *id) {
  if (!strcmp(id,window_key(WIN_SETTINGS))) {
    drop.page=false;
    cache_page=false;
    port_entry = NULL;
    linux_open_panel(WIN_SETTINGS);
    return "ok\n";
  }
  for (int group=0; group<LENGTH(settings); ++group) {
    const struct SettingsEntry *entry;
    for (int row=0; (entry=setting_entry(group,row)); ++row)
      if (!strcmp(id,setting_key(entry))) return open_setting(group,row) ? "ok\n" : "E\tlimit\n";
  }
  return "E\tunknown\n";
}
bool shell_settings_open_page(const char *id) { return !strcmp(open_setting_page(id),"ok\n"); }

size_t shell_settings_request(const char *request,char *reply,size_t capacity) {
  if (!strncmp(request,"open\t",5)) {
    if (capacity < sizeof "E\tunknown\n") return 0;
    bool busy = window_get(WIN_INSTALL)->open || window_get(WIN_FILE_PICKER)->open;
    const char *result = busy ? "E\tbusy\n" : open_setting_page(request+5);
    size_t length = strlen(result);
    memcpy(reply,result,length+1);
    return length;
  }
  bool search = !strncmp(request,"search\t",7);
  if (capacity < 4 || (!search && strcmp(request,"list"))) return 0;
  struct SettingsMatch matches[LENGTH(settings)*LENGTH(settings[0].rows)];
  size_t count = 0;
  if (search) count = shell_settings_find(request+7,matches,SETTINGS_MATCH_LIMIT);
  else for (int group=0; group<LENGTH(settings); ++group)
    for (int row=0; row<settings[group].count; ++row) {
      const struct SettingsEntry *entry = setting_entry(group,row);
      matches[count++] = (struct SettingsMatch){setting_key(entry),setting_title(entry),settings[group].key,
                                               tr(settings[group].title),entry->panel.icon};
    }
  memcpy(reply,"v1\n",4);
  size_t length = 3;
  for (size_t i=0; i<count; ++i) {
    int n = snprintf(reply+length,capacity-length,"%s\t%s\t%s\n",matches[i].group,matches[i].id,matches[i].title);
    if (n < 0 || (size_t)n >= capacity-length) return 0;
    length += (size_t)n;
  }
  return length;
}

static const struct Panel dock[]={{WIN_FILES,IC_FOLDER},{WIN_APPS,IC_APPS},{WIN_BROWSER,IC_BROWSER},{WIN_TERMINAL,IC_CONSOLE},{WIN_PLANS,IC_PLAN}};
enum { DOCK_APP_LIMIT = 6, DOCK_DEFAULT_SIZE = 44,
       DOCK_MIN_SIZE = 16, DOCK_MAX_SIZE = 64, DOCK_MIN_PITCH = 34, DOCK_MARGIN = 8, DOCK_PAD = 5 };
enum DockPosition { DOCK_LEFT, DOCK_TOP, DOCK_RIGHT, DOCK_BOTTOM, DOCK_THEME, DOCK_POSITIONS };
enum { DOCK_NO_HIT = -1, DOCK_PREVIOUS = -2, DOCK_NEXT = -3, DOCK_SETTINGS_ITEM = -4 };
#ifndef DOCK_CONFIG_DIR
#define DOCK_CONFIG_DIR "/etc/agenticos"
#endif
#define DOCK_CONFIG DOCK_CONFIG_DIR "/dock.conf"
static const struct { const char *name; unsigned caption; enum Icon icon; } dock_sides[] = {
  [DOCK_LEFT] = {"left",T_dock_left,IC_BACK}, [DOCK_TOP] = {"top",T_dock_top,IC_UP},
  [DOCK_RIGHT] = {"right",T_dock_right,IC_FORWARD}, [DOCK_BOTTOM] = {"bottom",T_dock_bottom,IC_DOWN},
  [DOCK_THEME] = {"theme",T_dock_theme,IC_SETTINGS},
};
static enum DockPosition dock_position = DOCK_THEME;
static int dock_size = DOCK_DEFAULT_SIZE;
static bool dock_loaded, dock_save_error, dock_resizing;
static int dock_size_before, dock_input = DOCK_POSITIONS;
static struct DockApp { char id[DOCK_APP_ID], title[161]; } dock_apps[DOCK_APP_LIMIT];
static char dock_content[DOCK_APP_ID], dock_library[DOCK_APP_ID], dock_launch[DOCK_APP_ID];
static bool dock_available, dock_library_content;
static int dock_count, dock_hover = DOCK_NO_HIT, dock_w, dock_h, dock_first;
static struct { int source, hit, x, y; bool moved; } dock_drag = {.source=-1,.hit=DOCK_NO_HIT};

bool shell_dock_drag_cancel(void) {
  if (dock_drag.source < 0) return false;
  dock_drag.source = -1;
  dock_drag.hit = DOCK_NO_HIT;
  dock_drag.moved = false;
  desktop_invalidate();
  return true;
}

static void dock_load(void) {
  if (dock_loaded) return;
  dock_loaded = true;
  int fd = open(DOCK_CONFIG,O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);
  if (fd < 0) return;
  char text[40], side[8];
  ssize_t bytes = read(fd,text,sizeof text-1);
  close(fd);
  if (bytes <= 0 || bytes >= (ssize_t)sizeof text-1) return;
  text[bytes] = 0;
  int size, end = 0;
  if (sscanf(text,"v1\t%7[^\t]\t%d\n%n",side,&size,&end) != 2 || end != bytes ||
      size < DOCK_MIN_SIZE || size > DOCK_MAX_SIZE) return;
  for (int i = 0; i < DOCK_POSITIONS; ++i) {
    if (!strcmp(side,dock_sides[i].name)) {
      dock_position = (enum DockPosition)i;
      dock_size = size;
      return;
    }
  }
}
int shell_icon_size(void) {
  dock_load();
  return dock_size;
}
static bool dock_save(void) {
  int dir = open(DOCK_CONFIG_DIR,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  if (dir < 0) return false;
  char staging[] = DOCK_CONFIG_DIR "/.dock.XXXXXX";
  int fd = mkstemp(staging);
  bool renamed = false;
  if (fd >= 0) {
    bool synced = dprintf(fd,"v1\t%s\t%d\n",dock_sides[dock_position].name,dock_size) > 0 && !fsync(fd);
    renamed = !close(fd) && synced && !rename(staging,DOCK_CONFIG);
    if (!renamed) unlink(staging);
  }
  if (renamed && fsync(dir)) perror("dock config directory");
  close(dir);
  return renamed;
}
static void dock_changed(void) {
  shell_dock_drag_cancel();
  dock_hover = DOCK_NO_HIT;
  desktop_invalidate();
}

bool shell_dock_available(void) { return dock_available; }
bool shell_dock_full(void) { return dock_count >= DOCK_APP_LIMIT; }
static int dock_app_index(const char *id) {
  for (int i = 0; i < dock_count; ++i)
    if (!strcmp(dock_apps[i].id,id)) return i;
  return -1;
}
bool shell_dock_pinned(const char *id) { return dock_app_index(id) >= 0; }
static bool dock_move_request(int from,int anchor,bool after) {
  if (!dock_available || desktop_waiting("\x18") ||
      from < 0 || from >= dock_count || anchor < 0 || anchor >= dock_count || from == anchor) return false;
  if (from == anchor+(after ? 1 : -1)) return true;
  char request[2*DOCK_APP_ID+8];
  snprintf(request,sizeof request,"%s\t%s\t%s",after ? "after" : "before",
           dock_apps[from].id,dock_apps[anchor].id);
  send_frame(APP_DOCK_FRAME,request);
  return true;
}
void shell_dock_shift(const char *id,int direction) {
  int from = dock_app_index(id);
  dock_move_request(from,from+direction,direction > 0);
}
size_t shell_dock_order_request(const char *request,char *reply,size_t capacity) {
  if (!dock_available || !capacity) return 0;
  if (*request) {
    bool after = *request == '>';
    if (!after && *request != '<') return 0;
    const char *id = request+1, *separator = strchr(id,'\t');
    if (!separator || separator == id || separator-id >= DOCK_APP_ID) return 0;
    char name[DOCK_APP_ID];
    memcpy(name,id,(size_t)(separator-id));
    name[separator-id] = 0;
    if (!dock_move_request(dock_app_index(name),dock_app_index(separator+1),after)) return 0;
    reply[0] = '\n';
    return 1;
  }
  if (capacity < 3) return 0;
  memcpy(reply,"v1\n",3);
  size_t used = 3;
  for (int i = 0; i < dock_count; ++i) {
    int n = snprintf(reply+used,capacity-used,"%s\t%s\n",dock_apps[i].id,dock_apps[i].title);
    if (n < 0 || (size_t)n >= capacity-used) return 0;
    used += (size_t)n;
  }
  return used;
}
void shell_dock_pin_request(const char *id) {
  bool pinned = shell_dock_pinned(id);
  if (!dock_available || desktop_waiting("\x18") || (!pinned && shell_dock_full())) return;
  char request[DOCK_APP_ID+8];
  snprintf(request,sizeof request,"%s\t%s",pinned ? "unpin" : "pin",id);
  send_frame(APP_DOCK_FRAME,request);
}

void shell_dock_frame(const char *text) {
  if (!strncmp(text,"view\t",5)) {
    char target = text[5];
    if ((target != 'a' && target != 'c' && target != 's') || text[6] != '\t' || !text[7] ||
        strlen(text+7) >= sizeof dock_library) return;
    app_library_view(target == 'a');
    if (target == 's') {
      if (!strcmp(dock_launch,text+7)) dock_launch[0] = 0;
      return;
    }
    snprintf(dock_library,sizeof dock_library,"%s",text+7);
    dock_library_content = target == 'c';
    if (dock_library_content) snprintf(dock_content,sizeof dock_content,"%s",dock_library);
    if (!strcmp(dock_launch,dock_library)) {
      dock_launch[0] = 0;
      if (!dock_library_content) window_open(WIN_APPS);
    }
    return;
  }
  if (strncmp(text,"list\n",5)) return;
  struct DockApp next[DOCK_APP_LIMIT] = {0};
  int count = 0;
  for (text += 5; *text && count < DOCK_APP_LIMIT; ++count) {
    const char *end = strchr(text,'\n');
    const char *tab = strchr(text,'\t');
    if (!end || !tab || tab <= text || tab >= end || tab-text >= DOCK_APP_ID ||
        end-tab-1 >= (int)sizeof next[0].title) return;
    snprintf(next[count].id,sizeof next[count].id,"%.*s",(int)(tab-text),text);
    snprintf(next[count].title,sizeof next[count].title,"%.*s",(int)(end-tab-1),tab+1);
    text = end+1;
  }
  if (*text) return;
  shell_dock_drag_cancel();
  memcpy(dock_apps,next,sizeof dock_apps);
  dock_available = true;
  dock_count = count;
  dock_hover = -1;
}

enum { DOCK_QUICK_ASK = -5 };
struct DockLayout {
  struct ControlRect box, start_box;
  enum DockPosition position;
  int pitch, visible, lead;
  bool vertical, paged, taskbar;
};
static struct DockLayout dock_layout(int w,int h) {
  dock_load();
  static const enum DockPosition defaults[] = {
    [THEME_CLASSIC]=DOCK_BOTTOM, [THEME_WORKBENCH]=DOCK_BOTTOM,
    [THEME_STUDIO]=DOCK_BOTTOM, [THEME_MIDNIGHT]=DOCK_RIGHT,
  };
  enum ThemePreset style = theme_drawing();
  enum DockPosition side = dock_position == DOCK_THEME ? defaults[style] : dock_position;
  struct DockLayout layout = {.position=side,.vertical=side == DOCK_LEFT || side == DOCK_RIGHT};
  int along = layout.vertical ? h : w;
  int across = layout.vertical ? w : h;
  int extra = (!layout.vertical && style == THEME_CLASSIC && w >= 780) ? 108 : 0;
  int room = along-2*(DOCK_MARGIN+DOCK_PAD)-extra;
  int count = LENGTH(dock)+dock_count;
  if (room < 4*18 || across < 2*(DOCK_MARGIN+DOCK_PAD)+18) return layout;
  int pitch = dock_size+10;
  int min_pitch = pitch < DOCK_MIN_PITCH ? pitch : DOCK_MIN_PITCH;
  int fit = room/(count+1);
  if (fit < min_pitch) {
    int pages = room/4;
    pitch = pages < min_pitch ? pages : min_pitch;
  } else if (fit < pitch) pitch = fit;
  int limit = across-2*(DOCK_MARGIN+DOCK_PAD);
  if (pitch > limit) pitch = limit;
  int slots = room/pitch;
  layout.paged = slots < count+1;
  layout.visible = layout.paged ? slots-3 : count;
  layout.pitch = pitch;
  layout.lead = extra;
  int length = (layout.visible+(layout.paged ? 3 : 1))*pitch+2*DOCK_PAD+extra;
  int depth = pitch+2*DOCK_PAD;
  layout.taskbar = !layout.vertical && style == THEME_WORKBENCH &&
                   desktop_mode() == HOME_DESKTOP && w-length >= 2*pitch;
  if (layout.taskbar) length = w-2*DOCK_MARGIN;
  if (layout.vertical)
    layout.box = (struct ControlRect){side == DOCK_LEFT ? DOCK_MARGIN : w-depth-DOCK_MARGIN,
                                      (h-length)/2,depth,length};
  else
    layout.box = (struct ControlRect){(w-length)/2,
                                      side == DOCK_TOP ? DOCK_MARGIN : h-depth-DOCK_MARGIN,length,depth};
  if (extra)
    layout.start_box = (struct ControlRect){layout.box.x+DOCK_PAD+2,layout.box.y+DOCK_PAD+4,96,pitch-8};
  int last = count-layout.visible;
  if (dock_first > last) dock_first = last;
  return layout;
}
struct DockWorkspace shell_dock_workspace(int w,int h) {
  struct DockWorkspace area = {0,0,w,h};
  if (desktop_simple() && !windows_desktop_showing()) return area;
  struct DockLayout layout = dock_layout(w,h);
  if (!layout.pitch) return area;
  int reserved = layout.pitch+2*(DOCK_MARGIN+DOCK_PAD);
  if (layout.vertical) {
    area.w -= reserved;
    if (layout.position == DOCK_LEFT) area.x = reserved;
  } else {
    area.h -= reserved;
    if (layout.position == DOCK_TOP) area.y = reserved;
  }
  return area;
}
static int dock_item(struct DockLayout layout,int slot) {
  if (layout.paged && slot == 0) return DOCK_PREVIOUS;
  slot -= layout.paged;
  if (slot < layout.visible) return dock_first+slot;
  if (layout.paged && slot == layout.visible) return DOCK_NEXT;
  return DOCK_SETTINGS_ITEM;
}
static struct ControlRect dock_cell(struct DockLayout layout,int slot) {
  int pitch = layout.pitch;
  int x = layout.box.x+DOCK_PAD+layout.lead+(layout.vertical ? 0 : slot*pitch);
  int y = layout.box.y+DOCK_PAD+(layout.vertical ? slot*pitch : 0);
  if (layout.taskbar && dock_item(layout,slot) == DOCK_SETTINGS_ITEM)
    x = layout.box.x+layout.box.w-DOCK_PAD-pitch;
  return (struct ControlRect){x,y,pitch,pitch};
}
static int dock_hit(struct DockLayout layout,int x,int y) {
  if (!layout.pitch || !control_contains(layout.box,x,y)) return DOCK_NO_HIT;
  if (layout.start_box.w && control_contains(layout.start_box,x,y)) return DOCK_QUICK_ASK;
  int slots = layout.visible+(layout.paged ? 3 : 1);
  for (int slot=0; slot<slots; ++slot)
    if (control_contains(dock_cell(layout,slot),x,y)) return dock_item(layout,slot);
  return DOCK_NO_HIT;
}
static int dock_drop_target(struct DockLayout layout,int hit) {
  if (hit == DOCK_PREVIOUS) hit = dock_first-1;
  else if (hit == DOCK_NEXT) hit = dock_first+layout.visible;
  return hit >= LENGTH(dock) && hit < LENGTH(dock)+dock_count ? hit-LENGTH(dock) : -1;
}
bool shell_dock_drag_press(int x,int y,int w,int h) {
  if (desktop_simple() && !windows_desktop_showing()) return false;
  int item = dock_hit(dock_layout(w,h),x,y);
  if (item < LENGTH(dock) || item >= LENGTH(dock)+dock_count) return false;
  dock_drag.source = item-LENGTH(dock);
  dock_drag.x = x;
  dock_drag.y = y;
  return true;
}
bool shell_dock_drag_motion(int x,int y,bool down,int w,int h) {
  int from = dock_drag.source;
  if (from < 0) return false;
  struct DockLayout layout = dock_layout(w,h);
  int hit = dock_hit(layout,x,y);
  int target = dock_drop_target(layout,hit);
  bool moved = dock_drag.moved || x < dock_drag.x-7 || x > dock_drag.x+7 ||
                y < dock_drag.y-7 || y > dock_drag.y+7;
  if (down) {
    if (!moved || (dock_drag.moved && dock_drag.hit == hit)) return true;
    dock_drag.moved = true;
    dock_drag.hit = hit;
    desktop_invalidate();
  } else {
    shell_dock_drag_cancel();
    if (!moved && hit == from+LENGTH(dock)) shell_launch_app(dock_apps[from].id);
    else if (moved) dock_move_request(from,target,target > from);
  }
  return true;
}
static const char *media_dock_id(void) {
  return media_host_spotify() ? SPOTIFY_APP_ID : media_host_streaming() ? NETFLIX_APP_ID : MEDIA_APP_ID;
}
static enum WinId dock_window(const char *id) {
  if (!strcmp(id,browser_streaming_id()) && browser_streaming() && window_get(WIN_BROWSER)->open)
    return WIN_BROWSER;
  if (!strcmp(id,H3_VIDEO_APP_ID) && window_get(WIN_VIDEO)->open) return WIN_VIDEO;
  if (!strcmp(id,media_dock_id()) && window_get(WIN_MEDIA)->open) return WIN_MEDIA;
  if (!strcmp(id,VNC_SHARE_APP_ID) && window_get(WIN_VNC_SHARE)->open) return WIN_VNC_SHARE;
  if (!strcmp(id,YOURDESK_APP_ID) && window_get(WIN_YOURDESK)->open) return WIN_YOURDESK;
  if (!strcmp(id,VNC_VIEWER_APP_ID) && window_get(WIN_VNC_VIEWER)->open) return WIN_VNC_VIEWER;
  for (unsigned i=0;i<CONTENT_LIMIT;++i) {
    enum WinId win=content_window(i);
    if (window_get(win)->open && !strcmp(id,app_window_id(win))) return win;
  }
  if (!strcmp(id,dock_content) && window_get(WIN_CONTENT)->open && !*app_window_id(WIN_CONTENT)) return WIN_CONTENT;
  if (!dock_library_content && !strcmp(id,dock_library) && window_get(WIN_APPS)->open &&
      app_opened() && !desktop_waiting("F")) return WIN_APPS;
  return WIN_NONE;
}
const char *shell_window_app_id(enum WinId id) {
  switch (id) {
  case WIN_BROWSER: return browser_streaming() ? browser_streaming_id() : "";
  case WIN_VIDEO: return H3_VIDEO_APP_ID;
  case WIN_MEDIA: return media_dock_id();
  case WIN_VNC_SHARE: return VNC_SHARE_APP_ID;
  case WIN_YOURDESK: return YOURDESK_APP_ID;
  case WIN_VNC_VIEWER: return VNC_VIEWER_APP_ID;
  case WIN_CONTENT: case WIN_CONTENT_2: case WIN_CONTENT_3: case WIN_CONTENT_4:
    return *app_window_id(id) ? app_window_id(id) : dock_content;
  case WIN_APPS: return !dock_library_content && app_opened() ? dock_library : "";
  default: return "";
  }
}
bool shell_dock_restores(enum WinId id) {
  if (id == WIN_BROWSER && browser_streaming()) return shell_dock_pinned(browser_streaming_id());
  for (int i = 0; i < LENGTH(dock); ++i)
    if (id != WIN_APPS && id == dock[i].id) return true;
  if (id == WIN_VIDEO) return shell_dock_pinned(H3_VIDEO_APP_ID);
  if (id == WIN_MEDIA) return shell_dock_pinned(media_dock_id());
  if (id == WIN_VNC_SHARE) return shell_dock_pinned(VNC_SHARE_APP_ID);
  if (id == WIN_YOURDESK) return shell_dock_pinned(YOURDESK_APP_ID);
  if (id == WIN_VNC_VIEWER) return shell_dock_pinned(VNC_VIEWER_APP_ID);
  if (window_is_content(id)) return shell_dock_pinned(*app_window_id(id) ? app_window_id(id) : dock_content);
  return id == WIN_APPS && !dock_library_content && app_opened() && shell_dock_pinned(dock_library);
}
void shell_dock_hover(int x,int y) {
  int hover = dock_hit(dock_layout(dock_w,dock_h),x,y);
  if (hover != dock_hover) { dock_hover = hover; desktop_invalidate(); }
}
bool shell_dock_contains(int x,int y,int w,int h) {
  return control_contains(dock_layout(w,h).box,x,y);
}
static const char *dock_title(int item,struct DockLayout layout) {
  if (item == DOCK_QUICK_ASK) return tr(T_quick_ask);
  if (item == DOCK_SETTINGS_ITEM) return tr(T_dock_settings);
  if (item == DOCK_PREVIOUS && dock_first > 0)
    return tr(layout.vertical ? T_hint_scroll_up : T_previous);
  if (item == DOCK_NEXT && dock_first+layout.visible < LENGTH(dock)+dock_count)
    return tr(layout.vertical ? T_hint_scroll_down : T_next);
  if (item < 0) return NULL;
  if (item >= LENGTH(dock)) return dock_apps[item-LENGTH(dock)].title;
  return dock[item].id == WIN_BROWSER ? tr(T_browser) : window_title(dock[item].id);
}
static void dock_draw_title(struct DockLayout layout,struct ControlRect cell,const char *title,int w,int h) {
  int width = text_width(title)+22;
  int room = layout.vertical ? w-layout.box.w-3*DOCK_MARGIN : w-2*DOCK_MARGIN;
  if (width > room) width = room;
  if (width <= 12) return;
  int x = cell.x+(cell.w-width)/2, y = cell.y+(cell.h-30)/2;
  if (layout.vertical)
    x = layout.position == DOCK_LEFT ? layout.box.x+layout.box.w+6 : layout.box.x-width-6;
  else y = layout.position == DOCK_TOP ? layout.box.y+layout.box.h+6 : layout.box.y-36;
  if (x < DOCK_MARGIN) x = DOCK_MARGIN;
  if (x+width > w-DOCK_MARGIN) x = w-width-DOCK_MARGIN;
  if (y < 0) y = 0;
  if (y+30 > h) y = h-30;
  linux_protect_retained_rect(x,y,width,30);
  control_hint_label(x,y,width,title);
}
void shell_draw_dock(int w,int h,bool show_hint) {
  static const unsigned colors[]={0x285e93,0x275768,0x176f79,0x354149,0x695895};
  dock_w = w;
  dock_h = h;
  struct DockLayout layout = dock_layout(w,h);
  if (!layout.pitch) return;
  struct ControlRect box = layout.box, hovered = {0};
  linux_protect_retained_rect(box.x,box.y,box.w,box.h+2);
  int radius = (int)theme_drawing_spec(theme_drawing()).dock_radius;
  theme_panel_surface(box.x,box.y,box.w,box.h,radius,DOCK_BORDER,DOCK_SURFACE);
  if (theme_drawing() == THEME_MIDNIGHT) {
    ds_hud_corners(box.x,box.y,box.w,box.h,8,ACCENT);
    if (layout.vertical)
      rect(layout.position == DOCK_RIGHT ? box.x+1 : box.x+box.w-2,box.y+12,1,box.h-24,ACCENT);
    else
      rect(box.x+12,box.y+1,box.w-24,1,ACCENT);
  }
  if (layout.start_box.w) {
    struct ControlRect sb = layout.start_box;
    rounded(sb.x,sb.y,sb.w,sb.h,sb.h/2,DOCK_BORDER);
    rounded(sb.x+1,sb.y+1,sb.w-2,sb.h-2,sb.h/2-1,PAPER);
    linux_icon(IC_CHAT,sb.x+8,sb.y+(sb.h-18)/2,18,ACCENT,0);
    row_label_pixels(sb.x+31,sb.y,sb.w-35,sb.h,tr(T_quick_ask),INK,linux_font_pixels(12),false);
    rect(sb.x+sb.w+5,box.y+DOCK_PAD+6,1,layout.pitch-12,LINE);
  }
  int pitch = layout.pitch, slots = layout.visible+(layout.paged ? 3 : 1);
  if (layout.taskbar) {
    int right = box.x+box.w-DOCK_PAD-pitch;
    rect(right-4,box.y+DOCK_PAD+5,1,pitch-10,LINE);
  }
  int size = pitch-10, inset = (pitch-size)/2;
  for (int slot = 0; slot < slots; ++slot) {
    int i = dock_item(layout,slot);
    struct ControlRect cell = dock_cell(layout,slot);
    if (show_hint && !dock_drag.moved && i == dock_hover) {
      hovered = cell;
      rounded(cell.x,cell.y,cell.w,cell.h,10,TINT);
    }
    if (dock_drag.moved && dock_drag.source >= 0) {
      int target = dock_drop_target(layout,i);
      if (i == dock_drag.source+LENGTH(dock)) rounded(cell.x,cell.y,cell.w,cell.h,10,TINT);
      if (i == dock_drag.hit && target >= 0 && target != dock_drag.source) {
        bool after = target > dock_drag.source;
        if (layout.vertical) rect(cell.x+5,cell.y+(after ? cell.h-3 : 1),cell.w-10,2,ACCENT);
        else rect(cell.x+(after ? cell.w-3 : 1),cell.y+5,2,cell.h-10,ACCENT);
      }
    }
    int x = cell.x+inset, y = cell.y+inset;
    if (i < 0) {
      bool enabled = i == DOCK_SETTINGS_ITEM || (i == DOCK_PREVIOUS ? dock_first > 0 :
                     dock_first+layout.visible < LENGTH(dock)+dock_count);
      enum Icon icon = i == DOCK_SETTINGS_ITEM ? IC_SETTINGS :
          i == DOCK_PREVIOUS ? (layout.vertical ? IC_UP : IC_BACK) : (layout.vertical ? IC_DOWN : IC_FORWARD);
      int span = pitch > 36 ? 20 : pitch-12;
      linux_icon(icon,cell.x+(pitch-span)/2,cell.y+(pitch-span)/2,span,enabled ? ACCENT : DIM,0);
      continue;
    }
    bool builtin = i < LENGTH(dock);
    if (!builtin && i == LENGTH(dock) && i != dock_first) {
      if (layout.vertical) rect(cell.x+6,cell.y,cell.w-12,1,LINE);
      else rect(cell.x,cell.y+6,1,cell.h-12,LINE);
    }
    enum WinId id;
    if (builtin) {
      theme_symbol_icon(x,y,size,dock[i].icon,colors[i]);
      id = dock[i].id;
      if (id == WIN_BROWSER && browser_streaming()) id = WIN_NONE;
    } else {
      const struct DockApp *app = &dock_apps[i-LENGTH(dock)];
      theme_app_icon(x,y,size,app->id,app->title);
      id = dock_window(app->id);
      if (size >= 24 && !strcmp(dock_launch,app->id) && desktop_waiting("L"))
        linux_activity(x+(size-22)/2,y+(size-22)/2,ACCENT);
    }
    unsigned desktop = window_desktop(id);
    if (id != WIN_NONE && window_get(id)->open && (!desktop || desktop == windows_desktop_current())) {
      if (layout.vertical)
        rounded(cell.x+(layout.position == DOCK_LEFT ? 1 : pitch-4),cell.y+(pitch-7)/2,3,7,1,ACCENT);
      else
        rounded(cell.x+(pitch-7)/2,cell.y+(layout.position == DOCK_TOP ? 1 : pitch-4),7,3,1,ACCENT);
    }
  }
  const char *title = dock_title(dock_hover,layout);
  if (hovered.w && title && *title) dock_draw_title(layout,hovered,title,w,h);
}
void shell_launch_app(const char *id) {
  enum WinId target = dock_window(id);
  if (target != WIN_NONE) {
    dock_launch[0] = 0;
    window_open(target);
  } else if (strcmp(dock_launch,id) || !desktop_waiting("L")) {
    snprintf(dock_launch,sizeof dock_launch,"%s",id);
    app_open_id(id);
  }
}

bool shell_workbench_focus_prompt(int x,int y,int width,int height) {
  return desktop_design_focus_prompt(x,y,width,height);
}
bool shell_workbench_editing(void) {
  return desktop_design_editing();
}
void shell_workbench_blur(void) {
  desktop_design_blur();
}
void shell_draw_desktop(int width,int height) {
  desktop_design_draw(width,height);
}
void shell_desktop_tap(int x,int y,int width,int height,bool mouse) {
  desktop_design_tap(x,y,width,height,mouse);
}
bool shell_desktop_key(unsigned key,bool down,bool reverse,int width,int height) {
  return desktop_design_key(key,down,reverse,width,height);
}

bool shell_dock_tap(int x,int y,int w,int h) {
  if (desktop_simple() && !windows_desktop_showing()) return false;
  struct DockLayout layout = dock_layout(w,h);
  if (!layout.pitch || !control_contains(layout.box,x,y)) return false;
  int item = dock_hit(layout,x,y);
  if (item == DOCK_QUICK_ASK) desktop_quick_ask();
  else if (item == DOCK_PREVIOUS || item == DOCK_NEXT) {
    int last = LENGTH(dock)+dock_count-layout.visible;
    dock_first = (int)scroll_step((size_t)dock_first,(size_t)last,item == DOCK_NEXT ? layout.visible : -layout.visible);
    dock_changed();
  } else if (item == DOCK_SETTINGS_ITEM) linux_open_panel(WIN_DOCK);
  else if (item >= LENGTH(dock)) shell_launch_app(dock_apps[item-LENGTH(dock)].id);
  else if (item >= 0) {
    enum WinId id = dock[item].id;
    if (id != WIN_APPS && !(id == WIN_BROWSER && browser_streaming()) && window_get(id)->open)
      window_open(id);
    else linux_open_panel(id);
  }
  return true;
}
bool shell_dock_scroll(int x,int y,int lines,int w,int h) {
  if (desktop_simple() && !windows_desktop_showing()) return false;
  struct DockLayout layout = dock_layout(w,h);
  if (!layout.pitch || !control_contains(layout.box,x,y)) return false;
  if (layout.paged) {
    int last = LENGTH(dock)+dock_count-layout.visible;
    dock_first = (int)scroll_step((size_t)dock_first,(size_t)last,lines);
    dock_changed();
  }
  return true;
}

static struct ControlRect dock_position_button(int i,int w) {
  int pitch = (w-24)/DOCK_POSITIONS;
  if (pitch > 48) pitch = 48;
  return (struct ControlRect){(w-DOCK_POSITIONS*pitch)/2+i*pitch+4,48,pitch-8,36};
}
static struct ControlRect dock_slider(int w) {
  return (struct ControlRect){25,168,w-50,36};
}
static void select_dock_side(int choice) {
  enum DockPosition before = dock_position;
  dock_position = (enum DockPosition)choice;
  if (dock_position != before) {
    dock_save_error = !dock_save();
    if (dock_save_error) dock_position = before;
    dock_first = 0;
  }
  dock_changed();
}
static void change_dock_size(int size) {
  if (size < DOCK_MIN_SIZE) size = DOCK_MIN_SIZE;
  if (size > DOCK_MAX_SIZE) size = DOCK_MAX_SIZE;
  if (size == dock_size) return;
  dock_size = size;
  dock_changed();
}
static void save_dock_size(int before) {
  if (dock_size == before) return;
  dock_save_error = !dock_save();
  if (dock_save_error) dock_size = before;
  dock_changed();
}
static const char *settings_dock_name(void) {
  return tr(dock_sides[dock_layout(windows_width(),windows_height()).position].caption);
}
void shell_dock_settings_draw(int w,int h) {
  dock_load();
  control_card(10,10,w-20,94);
  label(20,20,tr(T_dock_position),DIM,1,w-18);
  const char *position = tr(dock_sides[dock_position].caption);
  label(w-20-text_width(position),20,position,INK,1,w-18);
  for (int i = 0; i < DOCK_POSITIONS; ++i) {
    struct ControlRect box = dock_position_button(i,w);
    if (dock_input == i) control_focus_outline(box);
    control_icon_action(box,dock_sides[i].icon,dock_sides[i].caption,dock_position == (enum DockPosition)i);
  }
  control_card(10,118,w-20,103);
  label(20,132,tr(T_dock_size),DIM,1,w-85);
  char pixels[12];
  snprintf(pixels,sizeof pixels,"%d px",dock_size);
  row_label(w-84,124,61,32,pixels,INK,1,true);
  struct ControlRect slider = dock_slider(w);
  int left = slider.x+8, length = slider.w-16;
  int at = left+length*(dock_size-DOCK_MIN_SIZE)/(DOCK_MAX_SIZE-DOCK_MIN_SIZE);
  int y = slider.y+16;
  rounded(left,y,length,5,2,LINE);
  if (at > left) rounded(left,y,at-left,5,2,ACCENT);
  if (dock_input == DOCK_POSITIONS) rounded(at-10,y-8,20,20,10,TINT);
  rounded(at-7,y-5,14,14,7,ACCENT);
  if (dock_save_error) label(20,h-23,tr(T_dock_save_error),INK,1,w-18);
}
static void resize_dock_at(int x,int w) {
  struct ControlRect slider = dock_slider(w);
  int length = slider.w-16;
  if (length <= 0) return;
  int delta = x-slider.x-8;
  if (delta < 0) delta = 0;
  if (delta > length) delta = length;
  change_dock_size(DOCK_MIN_SIZE+(delta*(DOCK_MAX_SIZE-DOCK_MIN_SIZE)+length/2)/length);
}
void shell_dock_settings_tap(int x,int y,int w) {
  dock_load();
  for (int i = 0; i < DOCK_POSITIONS; ++i) {
    if (!control_contains(dock_position_button(i,w),x,y)) continue;
    dock_input = i;
    select_dock_side(i);
    return;
  }
  if (control_contains(dock_slider(w),x,y)) {
    dock_input = DOCK_POSITIONS;
    dock_size_before = dock_size;
    dock_resizing = true;
    resize_dock_at(x,w);
    desktop_invalidate();
  }
}
bool shell_dock_settings_motion(int x,bool down,int w) {
  if (!dock_resizing) return false;
  if (down) resize_dock_at(x,w);
  else {
    dock_resizing = false;
    save_dock_size(dock_size_before);
  }
  return true;
}
bool shell_dock_settings_key(unsigned key,bool down,bool reverse) {
  dock_load();
  switch (key) {
  case KEY_ESCAPE:
    if (down) window_close(WIN_DOCK);
    break;
  case KEY_TAB:
    if (down) dock_input = (dock_input+(reverse ? DOCK_POSITIONS : 1))%(DOCK_POSITIONS+1);
    break;
  case KEY_ENTER: case KEY_KP_ENTER:
    if (down && dock_input < DOCK_POSITIONS) select_dock_side(dock_input);
    break;
  case KEY_LEFT: case KEY_RIGHT: case KEY_UP: case KEY_DOWN:
    if (down && dock_input == DOCK_POSITIONS) {
      int before = dock_size;
      change_dock_size(before+(key == KEY_LEFT || key == KEY_DOWN ? -2 : 2));
      save_dock_size(before);
    } else if (down) {
      int delta = key == KEY_UP || key == KEY_DOWN ? 2 : 1;
      dock_input = (dock_input+delta)%DOCK_POSITIONS;
    }
    break;
  default: return false;
  }
  if (down) desktop_invalidate();
  return true;
}
