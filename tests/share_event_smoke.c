// 使用桌面路由器原始實作，以假視窗記錄收到的操作。
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <limits.h>
#include <string.h>
#include "../linux/shell/windows.h"
#include "../linux/files/file-picker.h"
#include "../linux/input/clipboard.h"
static enum WinId focus=WIN_FILES, target;
static enum CursorShape cursor;
static bool official,blocked;
static char pasted[CLIPBOARD_CAPACITY];
static int opened,queued;
static const char *items[2];
static int count;
const struct Window *window_get(enum WinId id) {
  static const struct Window window={.w=400,.h=300,.open=true};
  (void)id;
  return &window;
}
enum WinId window_at(int x,int y) { (void)x;(void)y;return target; }
enum WinId window_focus(void) { return focus; }
void window_open(enum WinId id) { assert(id==target); }
bool windows_desktop_showing(void) { return false; }
void windows_reveal_conversation(void) {}
static bool desktop_official_agent(void) { return official; }
static bool desktop_share_attach(int x,int y,const char *path,bool drop) {
  (void)x;(void)y;assert(path[0]=='/');opened+=drop;return true;
}
static const char *selection;
static bool text_editor_has_selection(void) { return selection!=NULL; }
static bool text_editor_share_selection(char *out,size_t capacity) {
  return selection && snprintf(out,capacity,"%s",selection)<(int)capacity;
}
static bool terminal_share_selection(char *out,size_t capacity) { return text_editor_share_selection(out,capacity); }
static bool text_editor_receive_text(const char *text,bool drop) {
  if (drop) strcpy(pasted,text);
  return true;
}
static bool desktop_share_text(int x,int y,const char *text,bool drop) {
  assert(x==90 && y==80);
  return text_editor_receive_text(text,drop);
}
static const char *media_share_source(void) { return "/影片/a.mp4"; }
static const char *text_editor_share_source(void) { return "/資料/1.txt"; }
static const char *files_share_source(unsigned id) { return id==WIN_IMAGE_VIEWER?"/圖/a.png":NULL; }
static void files_share_cursor(enum CursorShape shape) { cursor=shape; }
static void terminal_paste(const char *s) { strcpy(pasted,s); }
static void terminal_agent_text(const char *s,bool paste) { assert(paste);terminal_paste(s); }
static bool media_share_receive(const char *const *paths,size_t n,bool drop) {
  assert(paths[0][0]=='/');if (drop) queued+=(int)n;return true;
}
#include "../linux/files/archive-drop.h"
static struct ArchiveDrop batch;
static bool app_view_share_text(enum WinId id,int x,int y,const char *text,bool drop) {
  assert(id==WIN_CONTENT_2 && x==88 && y==44);
  return text_editor_receive_text(text,drop);
}
static bool app_view_share_files(enum WinId id,const char *const *paths,size_t total,bool drop) {
  if (id==WIN_CONTENT_3) return archive_drop_prepare(&batch,"/資料/備份.zip",paths,total,drop);
  const char *path=paths[0];
  assert(id==WIN_CONTENT_2 && path[0]=='/');opened+=drop;return true;
}
static bool files_open_preview(const char *path) { assert(path[0]=='/');opened++;return true; }
static bool files_reveal(const char *path) { return files_open_preview(path); }
static bool text_editor_open(const char *path) { return files_open_preview(path); }
static int files_share_selection(const char **dir,const char *const **names) {
  *dir="/資料";*names=items;return count;
}
static void files_drag_cancel(void) { count=0; }
static bool notification_banner_contains(int x,int y,int w) { (void)x;(void)y;(void)w;return blocked; }
#define keyboard_visible() false
#define keyboard_frame(w,h) (h)
#define control_contains(r,x,y) ((r)<0)
#include "../linux/sharing/share-router.h"
static void drag(enum WinId id,bool accept) {
  target=id;
  int n=opened+queued;
  assert(share_motion(90,80,true,800,600));
  assert(cursor==(accept?POINTER_COPY:POINTER_NO_DROP) && opened+queued==n);
  assert(share_motion(90,80,false,800,600) && cursor==POINTER_ARROW);
  assert(!share_drag.active);
}
int main(void) {
  assert(share_kind("foo.TAR.XZ")==SHARE_ARCHIVE && share_kind("xyz.png.txt")==SHARE_TEXT);
  items[0]="照片.PNG"; count=1;drag(WIN_IMAGE_VIEWER,true);assert(opened==1);
  count=1;drag(WIN_PDF_READER,false);assert(opened==1);
  blocked=true;count=1;drag(WIN_IMAGE_VIEWER,false);blocked=false;assert(opened==1);
  items[0]="music.flac";items[1]="movie.MKV";count=2;drag(WIN_MEDIA,true);assert(queued==2);
  items[1]="data";count=2;drag(WIN_MEDIA,false);assert(queued==2);
  items[0]="a'b";count=1;drag(WIN_TERMINAL,true);assert(!strcmp(pasted,"'/資料/a'\\''b'"));
  pasted[0]=0;items[0]="a\nb";count=1;drag(WIN_TERMINAL,false);assert(!*pasted);
  focus=WIN_IMAGE_VIEWER;assert(share_begin(focus));drag(WIN_CONTENT_2,true);assert(opened==2);
  assert(share_begin(focus));drag(WIN_NONE,true);assert(opened==3);
  focus=WIN_MEDIA;official=true;assert(share_begin(focus));drag(WIN_NONE,true);assert(!strcmp(pasted,"'/影片/a.mp4'"));
  focus=WIN_TEXT_EDITOR;assert(share_begin(focus));drag(WIN_FILES,true);assert(opened==4);
  assert(share_begin(focus));linux_share_cancel();assert(!share_drag.active);
  selection="傳給網頁工具";
  assert(share_begin(focus));drag(WIN_CONTENT_2,true);assert(!strcmp(pasted,selection));
  selection="在地 中文";
  assert(share_begin(focus));drag(WIN_TERMINAL,true);assert(!strcmp(pasted,selection));
  selection="多行\n文字";
  assert(share_begin(focus));drag(WIN_TERMINAL,false);
  assert(share_begin(focus));drag(WIN_NONE,false);assert(!strcmp(pasted,"在地 中文"));
  official=false;
  assert(share_begin(focus));drag(WIN_NONE,true);assert(!strcmp(pasted,selection));
  assert(share_begin(focus));drag(WIN_FILES,false);
  focus=WIN_TERMINAL;
  selection="命令輸出";
  assert(share_begin(focus));selection="更新後";
  drag(WIN_TEXT_EDITOR,true);assert(!strcmp(pasted,"命令輸出") && !*share_drag.text);
  assert(share_begin(focus));linux_share_cancel();assert(!*share_drag.text);
  focus=WIN_FILES;
  items[0]="說明 1.txt";items[1]="照片.png";count=2;drag(WIN_CONTENT_3,true);
  char summary[512];
  archive_drop_describe(&batch,summary,sizeof summary);
  assert(!strcmp(summary,"D\t1\n說明 1.txt\n照片.png"));
  const char *request="drop 1\n123";
  assert(archive_drop_matches(&batch,request,strchr(request,'\n')));
  items[0]="其他.txt";count=1;drag(WIN_CONTENT_3,true);
  assert(!archive_drop_matches(&batch,request,strchr(request,'\n')));
  assert(!strcmp(batch.paths[0],"/資料/其他.txt"));
  archive_drop_clear(&batch);
  items[0]="備份.zip";count=1;drag(WIN_CONTENT_3,false);
  assert(!batch.count);
  puts("跨應用程式拖放事件與壓縮檔批次測試通過");
}
