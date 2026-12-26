#pragma once
#include "share-event.h"

// 與檔案總管共用桌面指標事件，只有最上層視窗可收到放開事件。
static struct {
  bool active;
  enum WinId source;
  char path[PATH_MAX];
  char text[CLIPBOARD_CAPACITY+4];
} share_drag;

static const char *share_source(enum WinId source) {
  if (source==WIN_MEDIA) return media_share_source();
  if (source==WIN_TEXT_EDITOR) return text_editor_share_source();
  return files_share_source(source);
}
static void share_start(enum WinId source) {
  share_drag.active=true;
  share_drag.source=source;
  files_share_cursor(POINTER_NO_DROP);
}
static bool share_begin(enum WinId source) {
  if (source==WIN_TERMINAL || (source==WIN_TEXT_EDITOR && text_editor_has_selection())) {
    bool ok=source==WIN_TERMINAL ? terminal_share_selection(share_drag.text,sizeof share_drag.text)
                                : text_editor_share_selection(share_drag.text,CLIPBOARD_CAPACITY);
    if (!ok) { share_drag.text[0]=0; return false; }
    share_start(source);
    return true;
  }
  const char *path=share_source(source);
  if (!path || *path!='/' || strlen(path)>=sizeof share_drag.path) return false;
  strcpy(share_drag.path,path);
  share_start(source);
  return true;
}
void linux_share_cancel(void) {
  share_drag.active=false;
  share_drag.path[0]=0;
  if (*share_drag.text) memset(share_drag.text,0,sizeof share_drag.text);
  files_share_cursor(POINTER_ARROW);
}
// 終端機與官方命令列介面只接收單行文字，避免貼上時送出命令。
static bool share_single_line(const char *text) {
  for (const unsigned char *p=(const unsigned char *)text;*p;p++)
    if (*p<32 || *p==127 || (*p==0xc2 && p[1]>=0x80 && p[1]<=0x9f)) return false;
  return *text!=0;
}
static bool share_dispatch(const struct ShareEvent *event,enum WinId target,int x,int y) {
  bool drop=event->phase==SHARE_DROP;
  if (event->source==(unsigned)target) return false;
  if (event->text) {
    if (target==WIN_NONE)
      return (!desktop_official_agent() || share_single_line(event->text)) &&
             desktop_share_text(x,y,event->text,drop);
    if (window_is_content(target)) {
      const struct Window *win=window_get(target);
      return app_view_share_text(target,x-win->x-2,y-win->y-36,event->text,drop);
    }
    if (target!=WIN_TERMINAL && target!=WIN_TEXT_EDITOR) return false;
    const struct Window *win=window_get(target);
    if (x<win->x+2 || x>=win->x+win->w-2 || y<win->y+36 || y>=win->y+win->h-4) return false;
    if (target==WIN_TEXT_EDITOR) {
      if (!text_editor_receive_text(event->text,drop)) return false;
      if (drop) window_open(target);
    } else {
      if (!share_single_line(event->text)) return false;
      if (drop) { window_open(target); terminal_paste(event->text); }
    }
    return true;
  }
  if (!event->count) return false;
  const char *path=event->paths[0];
  if (target==WIN_NONE) {
    if (!desktop_official_agent()) return event->count==1 && desktop_share_attach(x,y,path,drop);
    if (windows_desktop_showing()) return false;
    char text[CLIPBOARD_CAPACITY];
    if (!share_quote(event,text,sizeof text) || !desktop_share_attach(x,y,path,false)) return false;
    if (drop) { windows_reveal_conversation(); terminal_agent_text(text,true); }
    return true;
  }
  const struct Window *win=window_get(target);
  if (x<win->x+2 || x>=win->x+win->w-2 || y<win->y+36 || y>=win->y+win->h-4) return false;
  if (target==WIN_TERMINAL) {
    char text[CLIPBOARD_CAPACITY];
    if (!share_quote(event,text,sizeof text)) return false;
    if (drop) { window_open(target); terminal_paste(text); }
    return true;
  }
  if (target==WIN_MEDIA) {
    for (size_t i=0;i<event->count;i++) if (share_kind(event->paths[i])!=SHARE_MEDIA) return false;
    if (!media_share_receive(event->paths,event->count,drop)) return false;
    if (drop) window_open(target);
    return true;
  }
  if (window_is_content(target)) return app_view_share_files(target,event->paths,event->count,drop);
  if (event->count!=1) return false;
  enum ShareKind kind=share_kind(path);
  if (target==WIN_FILES) return !drop || files_reveal(path);
  if (target==WIN_IMAGE_VIEWER && kind==SHARE_IMAGE) return !drop || files_open_preview(path);
  if (target==WIN_PDF_READER && kind==SHARE_PDF) return !drop || files_open_preview(path);
  if (target==WIN_TEXT_EDITOR && (kind==SHARE_TEXT || kind==SHARE_TABLE || kind==SHARE_FILE))
    return !drop || text_editor_open(path);
  return false;
}
static bool share_motion(int x,int y,bool down,int width,int height) {
  const char *dir=NULL;
  const char *const *names=NULL;
  int count=share_drag.active ? 1 : files_share_selection(&dir,&names);
  if (!count) return false;
  enum WinId target=window_at(x,y);
  if (!share_drag.active && target==WIN_FILES) {
    files_share_cursor(POINTER_ARROW);
    return false;
  }
  enum WinId source=share_drag.active ? share_drag.source : WIN_FILES;
  bool is_text=share_drag.active && *share_drag.text;
  const char *current=share_drag.active && !is_text ? share_source(source) : NULL;
  bool valid=count<=FILE_PICKER_CHOICE_LIMIT && window_focus()==source &&
    (!share_drag.active || is_text || (current && !strcmp(current,share_drag.path))) &&
    !notification_banner_contains(x,y,width) &&
    (!keyboard_visible() || !control_contains(keyboard_frame(width,height),x,y));
  const char *paths[FILE_PICKER_CHOICE_LIMIT];
  // 在指標移動時重用緩衝區，放開前不做磁碟存取。
  static char buffer[FILE_PICKER_CHOICE_LIMIT][PATH_MAX];
  for (int i=0;valid && !is_text && i<count;i++) {
    int n=share_drag.active ? snprintf(buffer[i],PATH_MAX,"%s",share_drag.path) :
      snprintf(buffer[i],PATH_MAX,"%s%s%s",dir,strcmp(dir,"/")?"/":"",names[i]);
    valid=n>0 && n<PATH_MAX && buffer[i][0]=='/';
    paths[i]=buffer[i];
  }
  struct ShareEvent ev={down?SHARE_OFFER:SHARE_DROP,source,is_text?NULL:paths,
                        is_text?0:(size_t)count,is_text?share_drag.text:NULL};
  if (!down && !is_text) {
    linux_share_cancel();
    files_drag_cancel();
  }
  bool accepted=valid && share_dispatch(&ev,target,x,y);
  if (!down && is_text) linux_share_cancel();
  if (down) files_share_cursor(accepted ? POINTER_COPY : POINTER_NO_DROP);
  return true;
}
