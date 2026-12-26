#define _GNU_SOURCE
#include "clipboard-view.h"
#include "clipboard.h"
#include "../ui/collection.h"
#include "../ui/control-text.h"
#include "../ui/input-text.h"
#include "strings.h"
#include "../ui/surface.h"
#include <stdio.h>
#include <string.h>

enum { TOP = 96, ROW = 43, ROW_ACTION = 38 };
static struct {
  char query[DESKTOP_EDIT_BYTES];
  char matched_query[DESKTOP_EDIT_BYTES];
  struct { size_t index, offset; } matches[CLIPBOARD_HISTORY_LIMIT];
  size_t count, top, selected;
  size_t picks[CLIPBOARD_HISTORY_LIMIT], picked, bytes;
  bool copy_failed;
  uint64_t revision;
  struct ClipboardPauseState pause;
  uint64_t next_check;
  enum ClipboardScope scope, matched_scope;
  enum ClipboardSeparator separator;
  struct ScrollBarInput scroll;
} view;

void clipboard_view_close(void) { explicit_bzero(&view,sizeof view); }
char *clipboard_view_editor(void) { return clipboard_history_enabled() ? view.query : NULL; }
enum ClipboardAction { DISABLE_HISTORY, PAUSE_HISTORY, CLEAR_UNPINNED, CLEAR_HISTORY };
static bool can_clear_unpinned(void);
static struct ControlRect history_action(int w,enum ClipboardAction action) {
  int slot=action==CLEAR_HISTORY && !can_clear_unpinned() ? CLEAR_UNPINNED : (int)action;
  return control_quick_button(w-14-CONTROL_QUICK_WIDTH-slot*(CONTROL_QUICK_WIDTH+CONTROL_QUICK_GAP),10);
}
static struct ControlRect search_box(int w) {
  return (struct ControlRect){14,9,history_action(w,view.scope==CLIP_ALL && clipboard_history_count() ? CLEAR_HISTORY : PAUSE_HISTORY).x-22,38};
}
bool clipboard_view_input_hit(int x,int y,int w) {
  struct ControlRect field=search_box(w);
  return clipboard_history_enabled() && control_contains(field,x,y) &&
         (!*view.query || !control_contains(control_search_clear_box(field),x,y));
}

static void reset_picks(void) {
  view.picked=view.bytes=0;
  view.copy_failed=false;
}
static size_t pick_number(size_t index) {
  for (size_t i=0;i<view.picked;++i)
    if (view.picks[i]==index) return i+1;
  return 0;
}
static void change_separator(bool previous) {
  size_t gaps=view.picked ? view.picked-1 : 0;
  view.bytes-=gaps*strlen(clipboard_separator(view.separator));
  view.separator=(view.separator+(previous ? CLIP_SEPARATOR_COUNT-1 : 1))%CLIP_SEPARATOR_COUNT;
  view.bytes+=gaps*strlen(clipboard_separator(view.separator));
  view.copy_failed=false;
  desktop_invalidate();
}
static void reverse_picks(void) {
  for (size_t i=0;i<view.picked/2;++i) {
    size_t j=view.picked-1-i, tmp=view.picks[i];
    view.picks[i]=view.picks[j];
    view.picks[j]=tmp;
  }
  desktop_invalidate();
}
static void toggle_pick(size_t row) {
  if (row>=view.count) return;
  size_t index=view.matches[row].index, n=pick_number(index);
  size_t length=strlen(clipboard_history_text(index));
  if (n) {
    memmove(view.picks+n-1,view.picks+n,(view.picked-n)*sizeof *view.picks);
    --view.picked;
    view.bytes-=length+(view.picked ? strlen(clipboard_separator(view.separator)) : 0);
  } else {
    view.bytes+=length+(view.picked ? strlen(clipboard_separator(view.separator)) : 0);
    view.picks[view.picked++]=index;
  }
  view.selected=row;
  view.copy_failed=false;
  desktop_invalidate();
}
static void copy_picks(void) {
  if (clipboard_history_join(view.picks,view.picked,view.revision,view.separator)) {
    reset_picks();
    window_close(WIN_CLIPBOARD_HISTORY);
  } else {
    view.copy_failed=true;
    desktop_invalidate();
  }
}
static struct ControlRect pick_button(int w,bool copy) {
  return control_quick_button(w-14-CONTROL_QUICK_WIDTH-(copy ? CONTROL_QUICK_WIDTH+CONTROL_QUICK_GAP : 0),53);
}
static struct ControlRect reverse_button(int w) {
  return control_quick_button(pick_button(w,true).x-CONTROL_QUICK_WIDTH-CONTROL_QUICK_GAP,53);
}
static struct ControlRect separator_button(int w) {
  int width=w>=400 ? 110 : 76;
  return (struct ControlRect){reverse_button(w).x-CONTROL_QUICK_GAP-width,53,width,CONTROL_QUICK_HEIGHT};
}
static bool update_results(void) {
  uint64_t revision = clipboard_history_revision();
  if (view.revision == revision && view.matched_scope==view.scope &&
      !strcmp(view.query,view.matched_query)) return false;
  view.matched_scope=view.scope;
  if (view.revision!=revision) reset_picks();
  view.revision = revision;
  memcpy(view.matched_query,view.query,sizeof view.query);
  view.count = view.top = view.selected = 0;
  view.scroll = (struct ScrollBarInput){0};
  size_t pinned=clipboard_history_pinned_count();
  size_t first=view.scope==CLIP_UNPINNED ? pinned : 0;
  size_t end=view.scope==CLIP_PINNED ? pinned : clipboard_history_count();
  for (size_t i = first; i < end; ++i) {
    const char *text = clipboard_history_text(i);
    const char *match = *view.query ? strcasestr(text,view.query) : text;
    if (!match) continue;
    view.matches[view.count].index = i;
    view.matches[view.count++].offset = (size_t)(match-text);
  }
  return true;
}
static struct ControlRect scope_bar(int w) {
  return (struct ControlRect){14,54,w>398 ? 300 : w-98,34};
}
void clipboard_view_filter(enum ClipboardScope scope) {
  if (!clipboard_history_enabled() || (unsigned)scope>=CLIP_SCOPE_COUNT) return;
  if (view.scope!=scope) reset_picks();
  view.scope=scope;
  update_results();
  desktop_invalidate();
}
bool clipboard_view_prepare(const char *scope,const char *separator) {
  static const char *const scopes[CLIP_SCOPE_COUNT]={"all","pinned","unpinned"};
  if (!scope || !separator || view.picked) return false;
  unsigned s=0,i=0;
  while (s<CLIP_SCOPE_COUNT && strcmp(scope,scopes[s])) ++s;
  while (i<CLIP_SEPARATOR_COUNT && strcmp(separator,clipboard_separator_id(i))) ++i;
  if (s==CLIP_SCOPE_COUNT || i==CLIP_SEPARATOR_COUNT) return false;
  // 只指定檢視與分隔方式。記錄關閉時仍須使用者自行啟用。
  view.scope=s;
  view.separator=i;
  desktop_invalidate();
  return true;
}
// 時長列位於清單下方，倒數結束時上方的項目不會換位置。
static int pause_height(int h) {
  return view.pause.mode!=CLIP_RUNNING && h>=TOP+ROW+56 ? 46 : 0;
}
static struct ControlRect pause_bar(int w,int h) {
  if (!pause_height(h)) return (struct ControlRect){0};
  int width=w>406 ? 268 : w-104;
  return (struct ControlRect){w-14-width,h-46,width,36};
}
static struct ListView rows(int w,int h) {
  return list_view((struct ControlRect){14,TOP,w-46,h-TOP-10-pause_height(h)},ROW);
}
static struct ScrollBar scrollbar(int w,int h) {
  struct ListView list = rows(w,h);
  return scroll_bar((struct ControlRect){w-29,TOP,18,list.area.h},
                    view.count,(size_t)list.rows,view.top);
}
static struct ControlRect enable_button(int w,int h) {
  int width = text_width(tr(T_clipboard_history_enable))+44;
  if (width < 126) width = 126;
  if (width>w-28) width=w-28;
  return (struct ControlRect){(w-width)/2,h-46,width,36};
}
static bool can_clear_unpinned(void) {
  size_t pinned = clipboard_history_pinned_count();
  return view.scope==CLIP_ALL && pinned && pinned < clipboard_history_count();
}
static struct ControlRect row_action(struct ControlRect row,int slot) {
  return (struct ControlRect){row.x+row.w-ROW_ACTION*(slot+1),row.y,ROW_ACTION,row.h};
}
static void enable(bool enabled) {
  clipboard_history_enable(enabled);
  if (!enabled) {
    desktop_discard_input();
    clipboard_view_close();
  }
  input_caret_reset();
  desktop_invalidate();
}
static void restore(size_t row) {
  if (row < view.count && clipboard_history_restore(view.matches[row].index))
    window_close(WIN_CLIPBOARD_HISTORY);
}
static void remove_at(size_t row) {
  if (row >= view.count) return;
  size_t selected = view.selected, top = view.top;
  clipboard_history_remove(view.matches[row].index);
  update_results();
  if (view.count) {
    view.selected = selected < view.count ? selected : view.count-1;
    view.top = top <= view.selected ? top : view.selected;
  }
  desktop_invalidate();
}
static void select_at(size_t index,int h) {
  if (index >= view.count) return;
  size_t visible = (size_t)rows(0,h).rows;
  if (!visible) return;
  view.selected = index;
  if (index < view.top) view.top = index;
  else if (index-view.top >= visible) view.top = index-visible+1;
  scroll_bar_show(&view.scroll,hal.millis());
  desktop_invalidate();
}
static void set_pause(enum ClipboardPause mode,int h) {
  if (!clipboard_history_pause(mode)) return;
  view.pause=clipboard_history_pause_state();
  view.next_check=0;
  view.scroll=(struct ScrollBarInput){0};
  select_at(view.selected,h);
  desktop_invalidate();
}
static void toggle_pause(bool cycle,int h) {
  enum ClipboardPause current=clipboard_history_pause_state().mode;
  if (cycle) set_pause(current==CLIP_RUNNING ? CLIP_PAUSE_5 :
                       current==CLIP_PAUSE_60 ? CLIP_PAUSE_MANUAL : current+1,h);
  else set_pause(current==CLIP_RUNNING ? CLIP_PAUSE_MANUAL : CLIP_RUNNING,h);
}
static void draw_pause(int w,int h) {
  const bool paused=view.pause.mode!=CLIP_RUNNING;
  control_icon_action(history_action(w,PAUSE_HISTORY),paused ? IC_PLAY : IC_PAUSE,
                      paused ? T_clipboard_pause_resume : T_clipboard_pause_start,paused);
  struct ControlRect bar=pause_bar(w,h);
  if (!bar.w) return;
  const unsigned titles[]={T_clipboard_pause_manual,T_clipboard_pause_5,T_clipboard_pause_15,T_clipboard_pause_60};
  control_segments(bar,titles,CLIP_PAUSE_COUNT-1,view.pause.mode-1);
  control_hint(bar,T_clipboard_pause_hint);
  struct ControlRect status={14,bar.y,bar.x-22,bar.h};
  unsigned remaining=view.pause.seconds;
  const char *title=tr(T_clipboard_pause_label);
  if (remaining) {
    char time[20];
    snprintf(time,sizeof time,"%02u:%02u",remaining/60,remaining%60);
    control_fit_caption((struct ControlRect){status.x,status.y,status.w,17},title,DIM,14,true);
    control_fit_caption((struct ControlRect){status.x,status.y+17,status.w,19},time,ACCENT,16,true);
  } else control_fit_caption(status,title,ACCENT,15,true);
  control_hint(status,T_clipboard_pause_help);
}
static void pin_at(size_t row,int h) {
  if (row >= view.count) return;
  size_t index = view.matches[row].index;
  const char *text = clipboard_history_text(index);
  if (!clipboard_history_set_pinned(index,index >= clipboard_history_pinned_count())) return;
  size_t top = view.top;
  update_results();
  if (view.scope!=CLIP_ALL) {
    if (view.count) select_at(row<view.count ? row : view.count-1,h);
    desktop_invalidate();
    return;
  }
  view.top = top;
  for (size_t i = 0; i < view.count; ++i)
    if (clipboard_history_text(view.matches[i].index) == text) {
      select_at(i,h);
      break;
    }
}
static void preview(char out[384],const char *text,size_t match) {
  size_t prefix = 0;
  if (match > 28) {
    size_t start = match-20;
    while (((unsigned char)text[start] & 0xc0) == 0x80) --start;
    prefix = sizeof "…"-1;
    memcpy(out,"…",prefix);
    text += start;
  }
  size_t end = strnlen(text,380-prefix);
  while (end && ((unsigned char)text[end] & 0xc0) == 0x80) --end;
  for (size_t i = 0; i < end; ++i) out[prefix+i] = text[i] == '\n' || text[i] == '\t' ? ' ' : text[i];
  memcpy(out+prefix+end,text[end] ? "…" : "",text[end] ? sizeof "…" : 1);
}
void clipboard_view_draw(int w,int h) {
  if (!clipboard_history_enabled()) {
    struct ControlRect button = enable_button(w,h);
    control_status_card((struct ControlRect){14,10,w-28,button.y-22},IC_PASTE,
                        T_clipboard_history_disabled,T_clipboard_history_memory,false);
    control_action(button.x,button.y,button.w,IC_CHECK,tr(T_clipboard_history_enable),true);
    return;
  }
  update_results();
  struct ClipboardPauseState pause=clipboard_history_pause_state();
  if (pause.mode!=view.pause.mode) {
    view.pause=pause;
    view.scroll=(struct ScrollBarInput){0};
    size_t visible=(size_t)rows(w,h).rows;
    if (visible && view.selected>=view.top+visible) view.top=view.selected-visible+1;
  } else view.pause=pause;
  struct ControlRect field = search_box(w);
  bool focused = window_focus() == WIN_CLIPBOARD_HISTORY;
  control_field(field.x,field.y,field.w,field.h,focused);
  linux_icon(IC_SEARCH,field.x+10,field.y+10,18,DIM,0);
  input_draw_line(field.x+34,field.y+11,control_search_end(field,*view.query,T_hint_clear_search),view.query,tr(T_clipboard_history_search),focused);
  if (view.scope==CLIP_ALL && clipboard_history_count())
    control_icon_action(history_action(w,CLEAR_HISTORY),IC_DELETE,T_clipboard_history_clear,false);
  if (can_clear_unpinned())
    control_icon_action(history_action(w,CLEAR_UNPINNED),IC_TIME,T_clipboard_history_clear_unpinned,false);
  control_icon_action(history_action(w,DISABLE_HISTORY),IC_CLOSE,T_clipboard_history_disable,false);
  draw_pause(w,h);
  const size_t pinned = clipboard_history_pinned_count();
  size_t total=view.scope==CLIP_PINNED ? pinned : clipboard_history_count();
  if (view.scope==CLIP_UNPINNED) total-=pinned;
  const unsigned formats[]={T_clipboard_separator_line,T_clipboard_separator_paragraph,
    T_clipboard_separator_tab,T_clipboard_separator_space,T_clipboard_separator_comma,T_clipboard_separator_none};
  if (view.picked) {
    struct ControlRect copy=pick_button(w,true), reverse=reverse_button(w), format=separator_button(w);
    struct ControlRect summary={14,53,format.x-22,36};
    bool over=view.bytes>=CLIPBOARD_CAPACITY;
    char caption[64];
    uint32_t ink=over || view.copy_failed ? DANGER_INK : ACCENT;
    unsigned message=over ? T_text_clipboard_limit : view.copy_failed ? T_clipboard_join_failed : T_clipboard_join_copy;
    snprintf(caption,sizeof caption,"%zu / %d",view.picked,CLIPBOARD_HISTORY_LIMIT);
    control_fit_caption((struct ControlRect){14,53,summary.w,18},caption,ink,14,false);
    if (summary.w>=144) snprintf(caption,sizeof caption,"%zu / %d B",view.bytes,CLIPBOARD_CAPACITY-1);
    else snprintf(caption,sizeof caption,"%zu B",view.bytes);
    control_fit_caption((struct ControlRect){14,71,summary.w,18},caption,ink,14,false);
    control_hint(summary,message);
    control_card(format.x,format.y,format.w,format.h);
    if (format.w>=100) {
      linux_icon(IC_RELOAD,format.x+8,format.y+9,18,ACCENT,0);
      format.x+=24;
      format.w-=24;
    }
    control_fit_caption(format,tr(formats[view.separator]),INK,14,true);
    control_hint(separator_button(w),T_clipboard_separator_hint);
    if (view.picked>1) {
      control_card(reverse.x,reverse.y,reverse.w,reverse.h);
      linux_icon(IC_UP,reverse.x+3,reverse.y+9,18,ACCENT,0);
      linux_icon(IC_DOWN,reverse.x+19,reverse.y+9,18,ACCENT,0);
      control_hint(reverse,T_clipboard_join_reverse);
    }
    if (!over) control_icon_action(copy,IC_COPY,T_clipboard_join_copy,true);
    control_icon_action(pick_button(w,false),IC_CLOSE,T_cancel_action,false);
  } else {
    const unsigned titles[]={T_clipboard_scope_all,T_clipboard_scope_pinned,T_clipboard_scope_unpinned};
    struct ControlRect scope=scope_bar(w);
    control_segments(scope,titles,CLIP_SCOPE_COUNT,view.scope);
    control_hint(scope,T_clipboard_scope_hint);
    char counter[32];
    snprintf(counter,sizeof counter,"%zu / %zu",view.count,*view.query ? total : (size_t)CLIPBOARD_HISTORY_LIMIT);
    control_fit_caption((struct ControlRect){w-80,54,66,34},counter,DIM,14,true);
    int hint_x=scope.x+scope.w+10;
    if (view.separator!=CLIP_LINE && w-90-hint_x>=68) {
      control_fit_caption((struct ControlRect){hint_x,54,w-90-hint_x,34},tr(formats[view.separator]),ACCENT,14,true);
    } else if (w-90-hint_x>=150) {
      unsigned hint=pinned==CLIPBOARD_HISTORY_LIMIT ? T_clipboard_history_full : T_clipboard_history_reuse;
      control_fit_caption((struct ControlRect){hint_x,54,w-90-hint_x,34},tr(hint),DIM,14,false);
    }
  }
  if (!view.count) {
    bool searching=*view.query && total;
    unsigned title=searching ? T_clipboard_history_no_match :
                   view.scope==CLIP_PINNED ? T_clipboard_pinned_empty :
                   view.scope==CLIP_UNPINNED ? T_clipboard_unpinned_empty : T_clipboard_history_empty;
    unsigned help=searching ? T_search_try_shorter :
                  view.scope==CLIP_PINNED ? T_clipboard_pin_help : T_clipboard_history_memory;
    bool paused=view.pause.mode!=CLIP_RUNNING && !searching && view.scope==CLIP_ALL;
    control_status_card((struct ControlRect){14,TOP,w-28,h-TOP-10-pause_height(h)},
                        paused ? IC_PAUSE : searching ? IC_SEARCH : view.scope ? IC_PIN : IC_PASTE,
                        paused ? T_clipboard_pause_label : title,paused ? T_clipboard_pause_help : help,false);
    return;
  }
  struct ListView list = rows(w,h);
  size_t last = scroll_last(view.count,(size_t)list.rows);
  if (view.top > last) view.top = last;
  for (int i = 0; i < list.rows && view.top+(size_t)i < view.count; ++i) {
    size_t index = view.top+(size_t)i;
    struct ControlRect r = list_view_row(list,i);
    list_view_row_draw(r,index == view.selected,index%2 != 0);
    size_t order=pick_number(view.matches[index].index);
    struct ControlRect pick=row_action(r,2);
    if (order) {
      char number[8];
      snprintf(number,sizeof number,"%u",(unsigned)order);
      control_fit_caption((struct ControlRect){r.x,r.y,36,r.h},number,ACCENT,16,true);
    } else linux_icon(view.picked ? IC_ADD : IC_COPY,r.x+9,r.y+13,18,ACCENT,0);
    control_hint((struct ControlRect){r.x,r.y,36,r.h},view.picked ? T_clipboard_join_pick : T_clipboard_copy);
    linux_icon(order ? IC_CHECK : IC_SELECT_FILES,pick.x+10,pick.y+13,18,order ? ACCENT : DIM,0);
    control_hint(pick,T_clipboard_join_pick);
    struct ControlRect remove = row_action(r,0), pin = row_action(r,1);
    bool is_pinned = view.matches[index].index < pinned;
    linux_icon(IC_PIN,pin.x+10,pin.y+13,18,is_pinned ? ACCENT : DIM,0);
    control_hint(pin,is_pinned ? T_clipboard_history_unpin : T_clipboard_history_pin);
    linux_icon(IC_DELETE,remove.x+10,remove.y+13,18,DIM,0);
    control_hint(remove,T_hint_remove_item);
    char text[384];
    preview(text,clipboard_history_text(view.matches[index].index),view.matches[index].offset);
    int x = r.x+36, width = pick.x-x-5;
    int tail = text_width(text) > width ? text_width("…") : 0;
    row_label(x,r.y,width-tail,r.h,text,INK,1,false);
    if (tail) row_label(x+width-tail,r.y,tail,r.h,"…",DIM,1,false);
    explicit_bzero(text,sizeof text);
  }
  scroll_bar_draw(scrollbar(w,h),&view.scroll);
}
// 拖曳已勾選的列時依勾選順序分享，保留原剪貼簿與歷史記錄。
bool clipboard_view_share(int x,int y,int w,int h,char out[CLIPBOARD_CAPACITY]) {
  if (!clipboard_history_enabled() || update_results()) return false;
  struct ListView list=rows(w,h);
  int row=list_view_hit(list,x,y);
  if (row<0 || view.top+(size_t)row>=view.count || x>=row_action(list_view_row(list,row),2).x)
    return false;
  size_t index=view.matches[view.top+(size_t)row].index;
  if (pick_number(index)) return clipboard_history_snapshot(view.picks,view.picked,view.revision,view.separator,out);
  return clipboard_history_snapshot(&index,1,view.revision,CLIP_LINE,out);
}

void clipboard_view_tap(int x,int y,int w,int h) {
  if (!clipboard_history_enabled()) {
    if (control_contains(enable_button(w,h),x,y)) enable(true);
    return;
  }
  bool picking=view.picked!=0;
  update_results();
  if (picking && !view.picked) return;
  struct ControlRect scope=scope_bar(w);
  struct ControlRect bar=pause_bar(w,h);
  if (control_contains(history_action(w,PAUSE_HISTORY),x,y) || control_contains(bar,x,y)) {
    // 外部工具或期限已改變按鈕意義時，先更新畫面，避免反向操作。
    if (clipboard_history_pause_state().mode!=view.pause.mode) { desktop_invalidate(); return; }
    if (control_contains(bar,x,y)) {
      for (int i=0;i<CLIP_PAUSE_COUNT-1;++i)
        if (control_contains(control_segment(bar,i,CLIP_PAUSE_COUNT-1),x,y)) {
          set_pause((enum ClipboardPause)(i+1),h);
          break;
        }
    } else toggle_pause(false,h);
  } else if (view.picked && control_contains(pick_button(w,false),x,y)) {
    reset_picks();
    desktop_invalidate();
  } else if (view.picked && control_contains(pick_button(w,true),x,y)) {
    if (view.bytes<CLIPBOARD_CAPACITY) copy_picks();
  } else if (view.picked>1 && control_contains(reverse_button(w),x,y)) {
    reverse_picks();
  } else if (view.picked && control_contains(separator_button(w),x,y)) {
    change_separator(false);
  } else if (!view.picked && control_contains(scope,x,y)) {
    for (int i=0;i<CLIP_SCOPE_COUNT;++i)
      if (control_contains(control_segment(scope,i,CLIP_SCOPE_COUNT),x,y)) {
        clipboard_view_filter((enum ClipboardScope)i);
        break;
      }
  } else if (*view.query && control_contains(control_search_clear_box(search_box(w)),x,y)) {
    desktop_discard_input();
    explicit_bzero(view.query,sizeof view.query);
    update_results();
    input_caret_reset();
    desktop_invalidate();
  } else if (control_contains(history_action(w,DISABLE_HISTORY),x,y)) enable(false);
  else if (view.scope==CLIP_ALL && control_contains(history_action(w,CLEAR_HISTORY),x,y) && clipboard_history_count()) {
    clipboard_history_clear();
    desktop_invalidate();
  } else if (can_clear_unpinned() && control_contains(history_action(w,CLEAR_UNPINNED),x,y)) {
    clipboard_history_clear_unpinned();
    desktop_invalidate();
  } else if (scroll_bar_press(scrollbar(w,h),&view.scroll,x,y,hal.millis(),&view.top)) {
    desktop_invalidate();
  } else {
    struct ListView list = rows(w,h);
    int row = list_view_hit(list,x,y);
    if (row < 0) return;
    struct ControlRect r = list_view_row(list,row);
    if (control_contains(row_action(r,0),x,y)) remove_at(view.top+(size_t)row);
    else if (control_contains(row_action(r,1),x,y)) pin_at(view.top+(size_t)row,h);
    else if (view.picked || control_contains(row_action(r,2),x,y)) toggle_pick(view.top+(size_t)row);
    else restore(view.top+(size_t)row);
  }
}
bool clipboard_view_key(unsigned key,bool down,bool shift,int h) {
  if (!down) return true;
  if (key == KEY_ESCAPE) {
    if (view.picked) { reset_picks(); desktop_invalidate(); }
    else window_close(WIN_CLIPBOARD_HISTORY);
    return true;
  }
  if (!clipboard_history_enabled()) {
    if (key == KEY_ENTER || key == KEY_KP_ENTER) enable(true);
    return true;
  }
  bool picking=view.picked!=0;
  update_results();
  if (picking && !view.picked) return true;
  size_t last = view.count ? view.count-1 : 0;
  switch (key) {
    case KEY_ENTER: case KEY_KP_ENTER:
      if (!desktop_commit_input()) {
        if (view.picked) copy_picks();
        else restore(view.selected);
      }
      break;
    case KEY_UP: case KEY_DOWN: case KEY_TAB:
      select_at(scroll_step(view.selected,last,key == KEY_UP || (key == KEY_TAB && shift) ? -1 : 1),h);
      break;
    case KEY_PAGEUP: case KEY_PAGEDOWN: {
      int count = rows(0,h).rows;
      select_at(scroll_step(view.selected,last,key == KEY_PAGEUP ? -count : count),h);
      break;
    }
    case KEY_DELETE: remove_at(view.selected); break;
    case KEY_F8:
      if (shift) reverse_picks();
      else toggle_pick(view.selected);
      break;
    case KEY_F9: if (view.picked) change_separator(shift); break;
    case KEY_F5: toggle_pause(shift,h); break;
    case KEY_F6: pin_at(view.selected,h); break;
    case KEY_F7:
      clipboard_view_filter((view.scope+(shift ? CLIP_SCOPE_COUNT-1 : 1))%CLIP_SCOPE_COUNT);
      break;
    default: return !(key == KEY_BACKSPACE || key == KEY_F2 || key == KEY_CAPSLOCK || text_key(key,shift) >= 32);
  }
  return true;
}
void clipboard_view_scroll(int lines,int h) {
  update_results();
  view.top = scroll_step(view.top,scroll_last(view.count,(size_t)rows(0,h).rows),lines);
  scroll_bar_show(&view.scroll,hal.millis());
  desktop_invalidate();
}
bool clipboard_view_motion(int y,bool down,int w,int h) {
  if (!view.scroll.dragging) return false;
  if (scroll_bar_motion(scrollbar(w,h),&view.scroll,y,down,hal.millis(),&view.top))
    desktop_invalidate();
  return true;
}
void clipboard_view_hover(int x,int y,int w,int h) {
  if (scroll_bar_hover(scrollbar(w,h),&view.scroll,x,y,hal.millis())) desktop_invalidate();
}
void clipboard_view_receive_message(uint32_t topic,uint64_t changed) {
  (void)topic;
  (void)changed;
  if (window_content_visible(WIN_CLIPBOARD_HISTORY)) desktop_invalidate();
}

void clipboard_view_tick(uint64_t now) {
  if (!window_content_visible(WIN_CLIPBOARD_HISTORY)) return;
  if (view.pause.seconds && now>=view.next_check) {
    view.next_check=now+1000;
    if (clipboard_history_pause_state().seconds!=view.pause.seconds) desktop_invalidate();
  }
  if (scroll_bar_tick(&view.scroll,now)) desktop_invalidate();
}
