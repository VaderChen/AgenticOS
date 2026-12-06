#define _POSIX_C_SOURCE 200809L
#include "quick-launch.h"
#include "collection.h"
#include "desktop-open.h"
#include "file-wire.h"
#include "input-text.h"
#include "monitor-view.h"
#include "shell-menu.h"
#include "strings.h"
#include "surface.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { SEARCH_TOP = 70, ROW_H = 42, FOOT_H = 40, APP_RESULTS = 12, FILE_RESULTS = 16,
       CHAT_PAGE = 24, CHAT_LIMIT = 240, DELAY_MS = 100, REPLY_MS = 10000 };
static const struct {
  enum WinId window;
  enum Icon icon;
  const char *keywords;
} tools[] = {
  {WIN_APPS, IC_APPS, "apps applications install store 應用程式 安裝"},
  {WIN_FILES, IC_FOLDER, "files finder explorer folders 檔案總管 資料夾"},
  {WIN_SETTINGS, IC_SETTINGS, "system settings preferences 設定"},
  {WIN_BROWSER, IC_BROWSER, "web internet browser google chrome 瀏覽器"},
  {WIN_TERMINAL, IC_CONSOLE, "terminal shell cli bash 終端命令"},
  {WIN_MONITOR, IC_MONITOR, "task manager resource cpu ram gpu processes 工作管理員 程序列表"},
  {WIN_TEXT_EDITOR, IC_FILE, "text editor notepad notes 文字編輯器 記事本"},
  {WIN_WIFI, IC_WIFI, "wifi wi-fi internet network ethernet 網路 無線 有線"},
  {WIN_BLUETOOTH, IC_BLUETOOTH, "bluetooth pair 藍牙 藍芽 配對"},
  {WIN_PLANS, IC_PLAN, "plans tasks 計畫"},
  {WIN_HARDWARE, IC_INFO, "hardware devices drivers 硬體 驅動"},
  {WIN_DISPLAY, IC_DISPLAY, "display brightness resolution 螢幕 亮度 解析度"},
  {WIN_VOLUME, IC_VOLUME, "sound audio volume mute 音量 靜音"},
  {WIN_PROVIDER, IC_CHAT, "ai provider model openai claude llm 供應商 模型"},
  {WIN_VAULT, IC_LOCK, "vault credentials password 金庫 憑證"},
  {WIN_ACCOUNT, IC_ACCOUNT, "system account user 帳號"},
  {WIN_POWER, IC_BATTERY, "battery charge 電池"},
  {WIN_POWER_ACTIONS, IC_POWER, "power shutdown reboot lock 電源 關機 重新啟動"},
  {WIN_LANGUAGE, IC_LANG_EN, "language locale localization 語言"},
  {WIN_VOICE, IC_VOICE, "voice speech microphone tts 語音 麥克風"},
  {WIN_INPUT, IC_KEYBOARD, "keyboard ime input 輸入法 注音"},
  {WIN_CLIPBOARD_HISTORY, IC_PASTE, "clipboard copy paste history 剪貼簿 複製 貼上 クリップボード 클립보드"},
  {WIN_CHARACTERS, IC_CHARACTERS, "unicode character map symbols math 碼位 特殊符號 數學符號 文字ビューア 문자 뷰어"},
  {WIN_CALCULATOR, IC_CALCULATOR, "calculator arithmetic math 計算機 計算器 四則運算 電卓 계산기"},
  {WIN_TIME, IC_TIME, "date time clock timezone timer countdown 日期 時間 時區 計時器 倒數 タイマー 타이머"},
  {WIN_DOCK, IC_SETTINGS, "dock position icon size 工具列 圖示大小 位置 アイコンサイズ 아이콘 크기"},
  {WIN_DEVELOPMENT, IC_CONSOLE, "developer gcc rust sdk 開發工具"},
  {WIN_OTA, IC_RELOAD, "update software ota 更新"},
  {WIN_CONSOLE, IC_CONSOLE, "agent console 主控台"},
  {WIN_USAGE, IC_USAGE, "usage quota 使用量"},
  {WIN_SCREENSHOT, IC_DISPLAY, "screenshot capture 截圖"},
  {WIN_COLOR_METER, IC_COLOR_METER, "color meter color picker rgb hex 取色 測色 色碼 カラーピッカー 색상 선택"},
  {WIN_ABOUT, IC_INFO, "about version operating system 關於 版本"},
};
enum { TOOL_COUNT = sizeof tools/sizeof *tools };
struct AppHit { char id[49], title[161]; };
struct FileHit { char *path; char title[769], folder[512]; bool directory; };
struct ChatHit { char id[24], title[161], snippet[241]; size_t message; };
static struct {
  char query[DESKTOP_EDIT_BYTES], saved_query[DESKTOP_EDIT_BYTES];
  struct AppHit apps[APP_RESULTS];
  struct FileHit files[FILE_RESULTS];
  struct ChatHit *chats;
  struct ScrollBarInput scroll;
  unsigned serial, locale;
  uint64_t due, deadline;
  int systems[TOOL_COUNT], n_systems, n_apps, n_files;
  size_t top, selected;
  size_t n_chats, next_chat, requested_chat;
  bool waiting, failed, conversations;
  bool file_pending, file_partial, file_failed;
} search;
static struct {
  pid_t child;
  int fd;
  size_t used;
  uint64_t deadline;
  char line[2*PATH_MAX + sizeof search.files[0].title + sizeof search.files[0].folder + 12];
} file_worker = {.fd = -1};
static unsigned serial;

static unsigned fold(unsigned char byte) {
  return byte >= 'A' && byte <= 'Z' ? (unsigned)(byte-'A'+'a') : byte;
}
static int match_at(const char *text,const char *word,size_t length) {
  for (int i = 0; text[i]; ++i) {
    size_t n = 0;
    while (n < length && text[i+n] && fold(text[i+n]) == fold(word[n])) ++n;
    if (n == length) return i ? 2 : text[i+n] ? 1 : 0;
  }
  return -1;
}
static bool whitespace(char c) {
  return c == ' ' || c == '\r' || c == '\n' || c == '\t';
}
static int tool_rank(int index) {
  const char *title = window_title(tools[index].window), *word = search.query;
  int rank = 0;
  while (*word) {
    while (whitespace(*word)) ++word;
    if (!*word) break;
    const char *end = word;
    while (*end && !whitespace(*end)) ++end;
    int match = match_at(title,word,(size_t)(end-word));
    if (match < 0) {
      if (match_at(tools[index].keywords,word,(size_t)(end-word)) < 0) return -1;
      match = 3;
    }
    rank += match;
    word = end;
  }
  return rank;
}
static void match_systems(void) {
  int ranks[TOOL_COUNT];
  search.n_systems = 0;
  for (int i = 0; i < TOOL_COUNT; ++i) {
    int rank = tool_rank(i);
    if (rank < 0) continue;
    int j = search.n_systems++;
    while (j && ranks[j-1] > rank) {
      ranks[j] = ranks[j-1];
      search.systems[j] = search.systems[j-1];
      --j;
    }
    ranks[j] = rank;
    search.systems[j] = i;
  }
}
static void close_file_stream(void) {
  if (file_worker.fd >= 0) close(file_worker.fd);
  file_worker.fd = -1;
  file_worker.used = 0;
}
static void cancel_file_query(void) {
  close_file_stream();
  if (file_worker.child > 0) kill(file_worker.child,SIGKILL);
  search.file_pending = false;
}
static void clear_files(void) {
  cancel_file_query();
  for (int i = 0; i < search.n_files; ++i) free(search.files[i].path);
  search.n_files = 0;
  search.file_partial = search.file_failed = false;
}
static void clear_chats(void) {
  free(search.chats);
  search.chats = NULL;
  search.n_chats = search.next_chat = search.requested_chat = 0;
}
static bool update_query(uint64_t now) {
  unsigned locale = desktop_locale();
  if (search.locale == locale && !strcmp(search.saved_query,search.query)) return false;
  search.locale = locale;
  memcpy(search.saved_query,search.query,sizeof search.saved_query);
  clear_files();
  clear_chats();
  search.n_apps = 0;
  search.top = search.selected = 0;
  search.scroll = (struct ScrollBarInput){0};
  search.failed = search.waiting = false;
  search.due = now+DELAY_MS;
  if (!search.conversations) match_systems();
  return true;
}
static void request(uint64_t now) {
  if (++serial == 0) ++serial;
  search.serial = serial;
  search.waiting = true;
  search.failed = false;
  search.due = 0;
  search.deadline = now+REPLY_MS;
  char message[sizeof search.saved_query+64];
  if (search.conversations) {
    search.requested_chat = search.next_chat;
    snprintf(message,sizeof message,"chats\t%u\t%zu\t%s",serial,search.requested_chat,search.saved_query);
    send_frame(APP_LAUNCHER_FRAME,message);
    desktop_invalidate();
    return;
  }
  clear_files();
  if (search.selected >= (size_t)(search.n_systems+search.n_apps)) {
    search.selected = 0;
    search.top = 0;
  }
  const char *word = search.saved_query;
  while (whitespace(*word)) ++word;
  search.file_pending = *word != 0;
  snprintf(message,sizeof message,"%u\t%s",serial,search.saved_query);
  send_frame(APP_LAUNCHER_FRAME,message);
  desktop_invalidate();
}
static bool file_label(const char *text,size_t capacity) {
  size_t length = strlen(text);
  if (!length || length >= capacity) return false;
  for (const unsigned char *p = (const unsigned char *)text; *p; ++p)
    if (*p < 32 || *p == 127) return false;
  return true;
}
static bool file_record(char *line) {
  if (!strncmp(line,"S\t",2)) {
    size_t skipped;
    unsigned limited, timed_out;
    char extra;
    if (sscanf(line+2,"%zu\t%u\t%u%c",&skipped,&limited,&timed_out,&extra) != 3 ||
        limited > 1 || timed_out > 1) return false;
    search.file_partial = skipped || limited || timed_out;
    close_file_stream();
    return true;
  }
  if (search.n_files == FILE_RESULTS || strncmp(line,"R\t",2) || !line[2] ||
      !strchr("dfl",line[2]) || line[3] != '\t') return false;
  char *encoded = line+4, *title = strchr(encoded,'\t');
  if (!title) return false;
  *title++ = 0;
  char *folder = strchr(title,'\t');
  if (!folder) return false;
  *folder++ = 0;
  struct FileHit *hit = &search.files[search.n_files];
  char path[PATH_MAX];
  if (!file_wire_decode_path(encoded,path,sizeof path) || path[0] != '/' ||
      !file_label(title,sizeof hit->title) || !file_label(folder,sizeof hit->folder)) return false;
  char *copy = strdup(path);
  if (!copy) return false;
  hit->path = copy;
  hit->directory = line[2] == 'd';
  strcpy(hit->title,title);
  strcpy(hit->folder,folder);
  ++search.n_files;
  return true;
}
static bool poll_files(uint64_t now) {
  bool changed = false;
  for (int batch = 0; batch < 4 && file_worker.fd >= 0; ++batch) {
    char bytes[4096];
    ssize_t count = read(file_worker.fd,bytes,sizeof bytes);
    if (count < 0 && errno == EINTR) continue;
    if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
    if (count <= 0) { search.file_failed = true; cancel_file_query(); changed = true; break; }
    for (ssize_t i = 0; i < count && file_worker.fd >= 0; ++i) {
      if (bytes[i] == '\n') {
        file_worker.line[file_worker.used] = 0;
        file_worker.used = 0;
        changed = true;
        if (file_record(file_worker.line)) continue;
      } else if (bytes[i] && file_worker.used+1 < sizeof file_worker.line) {
        file_worker.line[file_worker.used++] = bytes[i];
        continue;
      }
      search.file_failed = true;
      cancel_file_query();
      changed = true;
    }
  }
  if (file_worker.fd >= 0 && now >= file_worker.deadline) {
    cancel_file_query();
    search.file_partial = true;
    changed = true;
  }
  if (file_worker.child > 0) {
    pid_t waited = waitpid(file_worker.child,NULL,WNOHANG);
    if (waited > 0 || (waited < 0 && errno == ECHILD)) file_worker.child = 0;
  }
  return changed;
}
static void start_files(uint64_t now) {
  if (!search.file_pending || file_worker.child > 0 || file_worker.fd >= 0) return;
  search.file_pending = false;
  char *args[] = {"agenticos","--files","--ui","search-home",search.saved_query,NULL};
  file_worker.child = desktop_start_helper("/opt/agenticos/agenticos",args,&file_worker.fd,false);
  if (file_worker.child <= 0 || shutdown(file_worker.fd,SHUT_WR) < 0 ||
      fcntl(file_worker.fd,F_SETFL,O_NONBLOCK) < 0) {
    cancel_file_query();
    search.file_failed = true;
  }
  file_worker.deadline = now+REPLY_MS;
  desktop_invalidate();
}
static bool app_id(const char *id,const char *end) {
  if (id == end || *id < 'a' || *id > 'z') return false;
  for (; id < end; ++id) {
    char c = *id;
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
      return false;
  }
  return true;
}

static bool chat_field(char *out,size_t capacity,const char *begin,const char *end) {
  size_t bytes = (size_t)(end-begin);
  if (bytes >= capacity) return false;
  for (const char *p = begin; p < end; ++p)
    if ((unsigned char)*p < 32 || *p == 127) return false;
  memcpy(out,begin,bytes);
  out[bytes] = 0;
  return true;
}

static bool chat_row(const char *line,const char *end,struct ChatHit *hit) {
  const char *id_end = memchr(line,'\t',(size_t)(end-line));
  if (!id_end || id_end == line || !chat_field(hit->id,sizeof hit->id,line,id_end)) return false;
  const char *number = id_end+1;
  if (*number < '0' || *number > '9') return false;
  char *tail;
  errno = 0;
  unsigned long message = strtoul(number,&tail,10);
  if (errno || tail >= end || *tail != '\t') return false;
  const char *title = tail+1;
  const char *title_end = memchr(title,'\t',(size_t)(end-title));
  if (!title_end || !chat_field(hit->title,sizeof hit->title,title,title_end) ||
      !chat_field(hit->snippet,sizeof hit->snippet,title_end+1,end)) return false;
  hit->message = (size_t)message;
  return true;
}

static void chat_frame(const char *text) {
  unsigned reply;
  size_t next;
  int used = 0;
  if (sscanf(text,"chat-results\t%u\t%zu%n",&reply,&next,&used) != 2 || !used ||
      text[used] != '\n' || reply != search.serial || (next && next <= search.requested_chat)) return;
  struct ChatHit page[CHAT_PAGE];
  size_t count = 0;
  for (text += used+1; *text; ++count) {
    const char *end = strchr(text,'\n');
    if (!end || count >= CHAT_PAGE || !chat_row(text,end,&page[count])) return;
    text = end+1;
  }
  if (count) {
    size_t total = search.n_chats+count;
    if (total > CHAT_LIMIT) return;
    struct ChatHit *rows = realloc(search.chats,total*sizeof *rows);
    if (!rows) {
      search.failed = true;
      search.waiting = false;
      desktop_invalidate();
      return;
    }
    search.chats = rows;
    memcpy(rows+search.n_chats,page,count*sizeof *rows);
    search.n_chats = total;
  }
  search.next_chat = next;
  search.waiting = false;
  desktop_invalidate();
}

void quick_launch_frame(const char *text) {
  if (!window_get(WIN_QUICK_LAUNCH)->open || !search.waiting ||
      update_query(hal.millis())) return;
  if (search.conversations) { chat_frame(text); return; }
  char prefix[16];
  int length = snprintf(prefix,sizeof prefix,"%u\n",search.serial);
  if (strncmp(text,prefix,(size_t)length)) return;
  text += length;
  struct AppHit apps[APP_RESULTS] = {0};
  int count = 0;
  while (*text && count < APP_RESULTS) {
    const char *end = strchr(text,'\n');
    if (!end) return;
    const char *tab = memchr(text,'\t',(size_t)(end-text));
    if (!tab || tab-text >= (int)sizeof apps[0].id || end-tab <= 1 ||
        end-tab-1 >= (int)sizeof apps[0].title || !app_id(text,tab)) return;
    for (const char *p = tab+1; p < end; ++p)
      if ((unsigned char)*p < 32 || *p == 127) return;
    memcpy(apps[count].id,text,(size_t)(tab-text));
    memcpy(apps[count].title,tab+1,(size_t)(end-tab-1));
    text = end+1;
    ++count;
  }
  if (*text) return;
  size_t boundary = (size_t)(search.n_systems+search.n_apps);
  if (search.n_files && search.selected >= boundary)
    search.selected = search.selected-(size_t)search.n_apps+(size_t)count;
  if (search.n_files && search.top >= boundary)
    search.top = search.top-(size_t)search.n_apps+(size_t)count;
  memcpy(search.apps,apps,sizeof apps);
  search.n_apps = count;
  search.waiting = false;
  desktop_invalidate();
}
void quick_launch_close(void) {
  clear_files();
  clear_chats();
  memset(&search,0,sizeof search);
}
static void open_search(bool conversations) {
  quick_launch_close();
  search.conversations = conversations;
  search.locale = UINT_MAX;
  window_open(WIN_QUICK_LAUNCH);
  update_query(hal.millis());
}
void quick_launch_open(void) { open_search(false); }
void quick_launch_open_conversations(void) { open_search(true); }
bool quick_launch_conversations(void) { return search.conversations; }
char *quick_launch_editor(void) { return search.query; }

static struct ControlRect input_box(int w) { return (struct ControlRect){12,8,w-24,38}; }
bool quick_launch_input_hit(int x,int y,int w) { return control_contains(input_box(w),x,y); }
static struct ListView results_view(int w,int h) {
  return list_view((struct ControlRect){12,SEARCH_TOP,w-42,h-SEARCH_TOP-FOOT_H},ROW_H);
}
static size_t count_results(void) {
  return search.conversations ? search.n_chats : (size_t)(search.n_systems+search.n_apps+search.n_files);
}

static bool more_chats(void) {
  return search.conversations && search.next_chat && search.n_chats < CHAT_LIMIT;
}
static struct ScrollBar results_bar(int w,int h) {
  struct ListView list = results_view(w,h);
  return scroll_bar((struct ControlRect){w-27,SEARCH_TOP,20,list.area.h},
                    count_results(),(size_t)list.rows,search.top);
}
static void select_item(size_t index,int h) {
  int rows = results_view(0,h).rows;
  if (!count_results() || !rows) return;
  search.selected = index;
  if (index < search.top) search.top = index;
  if (index-search.top >= (size_t)rows) search.top = index-(size_t)rows+1;
  scroll_bar_show(&search.scroll,hal.millis());
  desktop_invalidate();
}
static bool file_result(size_t index) {
  return !search.conversations && index >= (size_t)(search.n_systems+search.n_apps);
}
static void activate(size_t index,bool reveal) {
  if (index >= count_results()) return;
  if (search.conversations) {
    const struct ChatHit *chat = &search.chats[index];
    char selection[64];
    snprintf(selection,sizeof selection,"open-chat\t%s\t%zu",chat->id,chat->message);
    window_close(WIN_QUICK_LAUNCH);
    send_frame(APP_LAUNCHER_FRAME,selection);
  } else if (index < (size_t)search.n_systems) {
    enum WinId target = tools[search.systems[index]].window;
    window_close(WIN_QUICK_LAUNCH);
    linux_open_panel(target);
  } else if (!file_result(index)) {
    char id[sizeof search.apps[0].id];
    memcpy(id,search.apps[index-search.n_systems].id,sizeof id);
    window_close(WIN_QUICK_LAUNCH);
    shell_launch_app(id);
  } else {
    const struct FileHit *hit = &search.files[index-search.n_systems-search.n_apps];
    char path[PATH_MAX];
    strcpy(path,hit->path);
    unsigned char action = hit->directory || reveal ? 'r' : 'f';
    if (reveal) {
      char *slash = strrchr(path,'/');
      if (slash == path) ++slash;
      *slash = 0;
    }
    window_close(WIN_QUICK_LAUNCH);
    desktop_open_file(action,path);
  }
}
void quick_launch_draw(int w,int h) {
  update_query(hal.millis());
  bool focused = window_focus() == WIN_QUICK_LAUNCH;
  struct ControlRect input = input_box(w);
  control_field(input.x,input.y,input.w,input.h,focused);
  linux_icon(IC_SEARCH,22,17,20,ACCENT,0);
  input_draw_line(49,19,w-22,search.query,
                  tr(search.conversations ? T_chat_search_placeholder : T_quick_launch_placeholder),focused);
  if (focused) {
    char composition[160] = "";
    desktop_input_preview(composition,sizeof composition);
    label(16,49,composition,ACCENT,1,w-16);
  }
  struct ListView list = results_view(w,h);
  size_t last = scroll_last(count_results(),(size_t)list.rows);
  if (search.top > last) search.top = last;
  for (int i = 0; i < list.rows && search.top+(size_t)i < count_results(); ++i) {
    size_t n = search.top+(size_t)i;
    struct ControlRect row = list_view_row(list,i);
    list_view_row_draw(row,n == search.selected,(n&1) != 0);
    if (search.conversations) {
      const struct ChatHit *chat = &search.chats[n];
      linux_icon(IC_CHAT,row.x+8,row.y+10,19,ACCENT,0);
      const char *title = *chat->title ? chat->title : tr(T_newchat);
      if (chat->snippet[0]) {
        row_label(row.x+37,row.y+3,row.w-64,18,title,INK,1,false);
        row_label(row.x+37,row.y+21,row.w-64,18,chat->snippet,DIM,1,false);
      } else row_label(row.x+37,row.y,row.w-64,row.h,title,INK,1,false);
      linux_icon(IC_FORWARD,row.x+row.w-19,row.y+11,16,ACCENT,0);
      continue;
    }
    if (file_result(n)) {
      const struct FileHit *hit = &search.files[n-search.n_systems-search.n_apps];
      linux_icon(hit->directory ? IC_FOLDER : IC_FILE,row.x+8,row.y+10,19,ACCENT,0);
      row_label(row.x+37,row.y+3,row.w-70,18,hit->title,INK,1,false);
      row_label(row.x+37,row.y+21,row.w-70,18,hit->folder,DIM,1,false);
      linux_icon(IC_FOLDER,row.x+row.w-24,row.y+11,16,ACCENT,0);
      continue;
    }
    bool system = n < (size_t)search.n_systems;
    int index = system ? search.systems[n] : (int)n-search.n_systems;
    const char *title = system ? window_title(tools[index].window) : search.apps[index].title;
    enum Icon icon = system ? tools[index].icon : IC_APPS;
    linux_icon(icon,row.x+8,row.y+10,19,ACCENT,icon == IC_WIFI ? 3 : 0);
    row_label(row.x+37,row.y,row.w-159,row.h,title,INK,1,false);
    row_label(row.x+row.w-119,row.y,96,row.h,tr(system ? T_quick_launch_system : T_quick_launch_app),DIM,1,true);
    linux_icon(IC_FORWARD,row.x+row.w-19,row.y+11,16,ACCENT,0);
  }
  scroll_bar_draw(results_bar(w,h),&search.scroll);
  if (h < SEARCH_TOP+FOOT_H) return;
  int y = h-37;
  if (search.waiting || search.due || search.file_pending || file_worker.fd >= 0) {
    linux_activity(17,y+8,ACCENT);
    row_label(43,y,w-60,34,tr(T_quick_launch_loading),DIM,1,false);
  } else if (search.failed || search.file_failed) {
    row_label(18,y,w-161,34,tr(T_quick_launch_failed),DIM,1,false);
    button(w-128,y,114,tr(T_hardware_refresh),false);
  } else if (search.file_partial) {
    row_label(18,y,w-32,34,tr(T_quick_launch_file_partial),DIM,1,false);
  } else if (more_chats()) {
    button(w-128,y,114,tr(T_chat_search_more),false);
  } else if (search.conversations && search.next_chat) {
    row_label(18,y,w-32,34,tr(T_chat_search_limited),DIM,1,false);
  } else if (!count_results() && list.rows) {
    row_label(18,SEARCH_TOP,w-32,36,tr(T_quick_launch_empty),DIM,1,false);
  } else if (search.selected < count_results() && file_result(search.selected)) {
    row_label(18,y,w-32,34,tr(T_quick_launch_file_hint),DIM,1,false);
  }
}
void quick_launch_tap(int x,int y,int w,int h) {
  update_query(hal.millis());
  if ((search.failed || search.file_failed || (more_chats() && !search.waiting)) &&
      control_contains((struct ControlRect){w-128,h-37,114,32},x,y)) {
    request(hal.millis());
    return;
  }
  if (scroll_bar_press(results_bar(w,h),&search.scroll,x,y,hal.millis(),&search.top)) {
    desktop_invalidate();
    return;
  }
  struct ListView list = results_view(w,h);
  int row = list_view_hit(list,x,y);
  if (row >= 0) {
    struct ControlRect rect = list_view_row(list,row);
    activate(search.top+(size_t)row,x >= rect.x+rect.w-32);
  }
}
bool quick_launch_key(unsigned key,bool down,bool shift,int h) {
  if (!down) return true;
  update_query(hal.millis());
  size_t last = count_results() ? count_results()-1 : 0;
  switch (key) {
  case KEY_ESCAPE: window_close(WIN_QUICK_LAUNCH); break;
  case KEY_ENTER: case KEY_KP_ENTER:
    if (!desktop_commit_input()) {
      if (search.selected < count_results()) activate(search.selected,shift);
      else if (search.failed || search.file_failed) request(hal.millis());
    }
    break;
  case KEY_UP: select_item(scroll_step(search.selected,last,-1),h); break;
  case KEY_DOWN: select_item(scroll_step(search.selected,last,1),h); break;
  case KEY_TAB: select_item(scroll_step(search.selected,last,shift ? -1 : 1),h); break;
  case KEY_HOME: select_item(0,h); break;
  case KEY_END: select_item(last,h); break;
  case KEY_PAGEUP: case KEY_PAGEDOWN: {
    int rows = results_view(0,h).rows;
    if (key == KEY_PAGEDOWN && search.selected == last && more_chats() && !search.waiting) {
      request(hal.millis());
      break;
    }
    select_item(scroll_step(search.selected,last,key == KEY_PAGEUP ? -rows : rows),h);
    break;
  }
  default: return !(key == KEY_BACKSPACE || key == KEY_F2 || key == KEY_CAPSLOCK || text_key(key,shift) >= 32);
  }
  return true;
}
void quick_launch_scroll(int lines,int h) {
  search.top = scroll_step(search.top,scroll_last(count_results(),(size_t)results_view(0,h).rows),lines);
  scroll_bar_show(&search.scroll,hal.millis());
  desktop_invalidate();
}
bool quick_launch_motion(int y,bool down,int w,int h) {
  if (!search.scroll.dragging) return false;
  if (scroll_bar_motion(results_bar(w,h),&search.scroll,y,down,hal.millis(),&search.top))
    desktop_invalidate();
  return true;
}
void quick_launch_hover(int x,int y,int w,int h) {
  if (scroll_bar_hover(results_bar(w,h),&search.scroll,x,y,hal.millis()))
    desktop_invalidate();
}
void quick_launch_tick(uint64_t now) {
  const struct Window *window = window_get(WIN_QUICK_LAUNCH);
  bool changed = window->open && update_query(now);
  if (poll_files(now)) changed = true;
  if (!window->open || window->minimized) return;
  if (changed || scroll_bar_tick(&search.scroll,now)) desktop_invalidate();
  if (search.due && now >= search.due) request(now);
  start_files(now);
  if (search.waiting && now >= search.deadline) {
    search.waiting = false;
    search.failed = true;
    desktop_invalidate();
  }
}
