#define _GNU_SOURCE
#include "clipboard-view.h"
#include "clipboard.h"
#include "collection.h"
#include "input-text.h"
#include "strings.h"
#include "surface.h"
#include <string.h>

enum { TOP = 77, ROW = 43, FOOTER = 51, ROW_ACTION = 38 };
static struct {
  char query[DESKTOP_EDIT_BYTES];
  char matched_query[DESKTOP_EDIT_BYTES];
  struct { size_t index, offset; } matches[CLIPBOARD_HISTORY_LIMIT];
  size_t count, top, selected;
  uint64_t revision;
  struct ScrollBarInput scroll;
} view;

void clipboard_view_close(void) { explicit_bzero(&view,sizeof view); }
char *clipboard_view_editor(void) { return clipboard_history_enabled() ? view.query : NULL; }
static struct ControlRect search_box(int w) { return (struct ControlRect){14,9,w-28,38}; }
bool clipboard_view_input_hit(int x,int y,int w) {
  return clipboard_history_enabled() && control_contains(search_box(w),x,y);
}

static bool update_results(void) {
  uint64_t revision = clipboard_history_revision();
  if (view.revision == revision && !strcmp(view.query,view.matched_query)) return false;
  view.revision = revision;
  memcpy(view.matched_query,view.query,sizeof view.query);
  view.count = view.top = view.selected = 0;
  view.scroll = (struct ScrollBarInput){0};
  for (size_t i = 0; i < clipboard_history_count(); ++i) {
    const char *text = clipboard_history_text(i);
    const char *match = *view.query ? strcasestr(text,view.query) : text;
    if (!match) continue;
    view.matches[view.count].index = i;
    view.matches[view.count++].offset = (size_t)(match-text);
  }
  return true;
}
static struct ListView rows(int w,int h) {
  return list_view((struct ControlRect){14,TOP,w-46,h-TOP-FOOTER},ROW);
}
static struct ScrollBar scrollbar(int w,int h) {
  struct ListView list = rows(w,h);
  return scroll_bar((struct ControlRect){w-29,TOP,18,list.area.h},
                    view.count,(size_t)list.rows,view.top);
}
static struct ControlRect action_at(int w,int h,unsigned title,bool right) {
  int width = text_width(tr(title))+44;
  if (width < 126) width = 126;
  return (struct ControlRect){right ? w-14-width : 14,h-44,width,35};
}
static bool can_clear_unpinned(void) {
  size_t pinned = clipboard_history_pinned_count();
  return pinned && pinned < clipboard_history_count();
}
static struct ControlRect clear_action(int w,int h) {
  struct ControlRect button = action_at(w,h,T_clipboard_history_clear,false);
  if (can_clear_unpinned() &&
      button.x+button.w+2*CONTROL_QUICK_GAP+CONTROL_QUICK_WIDTH >
          action_at(w,h,T_clipboard_history_disable,true).x)
    button.w = CONTROL_QUICK_WIDTH;
  return button;
}
static struct ControlRect unpinned_action(struct ControlRect clear) {
  return (struct ControlRect){clear.x+clear.w+CONTROL_QUICK_GAP,clear.y,CONTROL_QUICK_WIDTH,clear.h};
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
static void pin_at(size_t row,int h) {
  if (row >= view.count) return;
  size_t index = view.matches[row].index;
  const char *text = clipboard_history_text(index);
  if (!clipboard_history_set_pinned(index,index >= clipboard_history_pinned_count())) return;
  size_t top = view.top;
  update_results();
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
    linux_icon(IC_PASTE,w/2-16,23,32,ACCENT,0);
    row_label(14,65,w-28,29,tr(T_clipboard_history_disabled),INK,1,true);
    row_label(14,96,w-28,29,tr(T_clipboard_history_memory),DIM,1,true);
    struct ControlRect button = action_at(w,h,T_clipboard_history_enable,true);
    control_action(button.x,button.y,button.w,IC_CHECK,tr(T_clipboard_history_enable),true);
    return;
  }
  update_results();
  struct ControlRect field = search_box(w);
  bool focused = window_focus() == WIN_CLIPBOARD_HISTORY;
  control_field(field.x,field.y,field.w,field.h,focused);
  linux_icon(IC_SEARCH,field.x+10,field.y+10,18,DIM,0);
  input_draw_line(field.x+34,field.y+11,field.x+field.w-8,view.query,tr(T_clipboard_history_search),focused);
  const size_t pinned = clipboard_history_pinned_count();
  unsigned hint = view.count ? (pinned == CLIPBOARD_HISTORY_LIMIT && !*view.query ?
    T_clipboard_history_full : T_clipboard_history_reuse) :
    *view.query ? T_clipboard_history_no_match : T_clipboard_history_empty;
  row_label(14,47,w-28,28,tr(hint),DIM,1,false);
  struct ListView list = rows(w,h);
  size_t last = scroll_last(view.count,(size_t)list.rows);
  if (view.top > last) view.top = last;
  for (int i = 0; i < list.rows && view.top+(size_t)i < view.count; ++i) {
    size_t index = view.top+(size_t)i;
    struct ControlRect r = list_view_row(list,i);
    list_view_row_draw(r,index == view.selected,index%2 != 0);
    linux_icon(IC_COPY,r.x+9,r.y+13,18,ACCENT,0);
    control_hint((struct ControlRect){r.x,r.y,36,r.h},T_clipboard_copy);
    struct ControlRect remove = row_action(r,0), pin = row_action(r,1);
    bool is_pinned = view.matches[index].index < pinned;
    linux_icon(IC_PIN,pin.x+10,pin.y+13,18,is_pinned ? ACCENT : DIM,0);
    control_hint(pin,is_pinned ? T_clipboard_history_unpin : T_clipboard_history_pin);
    linux_icon(IC_DELETE,remove.x+10,remove.y+13,18,DIM,0);
    control_hint(remove,T_hint_remove_item);
    char text[384];
    preview(text,clipboard_history_text(view.matches[index].index),view.matches[index].offset);
    int x = r.x+36, width = pin.x-x-5;
    int tail = text_width(text) > width ? text_width("…") : 0;
    row_label(x,r.y,width-tail,r.h,text,INK,1,false);
    if (tail) row_label(x+width-tail,r.y,tail,r.h,"…",DIM,1,false);
    explicit_bzero(text,sizeof text);
  }
  scroll_bar_draw(scrollbar(w,h),&view.scroll);
  if (clipboard_history_count()) {
    struct ControlRect button = clear_action(w,h);
    if (button.w == CONTROL_QUICK_WIDTH) control_icon_action(button,IC_DELETE,T_clipboard_history_clear,false);
    else control_action(button.x,button.y,button.w,IC_DELETE,tr(T_clipboard_history_clear),false);
    if (can_clear_unpinned())
      control_icon_action(unpinned_action(button),IC_TIME,T_clipboard_history_clear_unpinned,false);
  }
  struct ControlRect button = action_at(w,h,T_clipboard_history_disable,true);
  control_action(button.x,button.y,button.w,IC_CLOSE,tr(T_clipboard_history_disable),false);
}
void clipboard_view_tap(int x,int y,int w,int h) {
  if (!clipboard_history_enabled()) {
    if (control_contains(action_at(w,h,T_clipboard_history_enable,true),x,y)) enable(true);
    return;
  }
  update_results();
  if (control_contains(action_at(w,h,T_clipboard_history_disable,true),x,y)) enable(false);
  else if (control_contains(clear_action(w,h),x,y) && clipboard_history_count()) {
    clipboard_history_clear();
    desktop_invalidate();
  } else if (can_clear_unpinned() && control_contains(unpinned_action(clear_action(w,h)),x,y)) {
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
    else restore(view.top+(size_t)row);
  }
}
bool clipboard_view_key(unsigned key,bool down,bool shift,int h) {
  if (!down) return true;
  if (key == KEY_ESCAPE) {
    window_close(WIN_CLIPBOARD_HISTORY);
    return true;
  }
  if (!clipboard_history_enabled()) {
    if (key == KEY_ENTER || key == KEY_KP_ENTER) enable(true);
    return true;
  }
  update_results();
  size_t last = view.count ? view.count-1 : 0;
  switch (key) {
    case KEY_ENTER: case KEY_KP_ENTER:
      if (!desktop_commit_input()) restore(view.selected);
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
    case KEY_F6: pin_at(view.selected,h); break;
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
void clipboard_view_tick(uint64_t now) {
  if (!window_content_visible(WIN_CLIPBOARD_HISTORY)) return;
  if (update_results() || scroll_bar_tick(&view.scroll,now)) desktop_invalidate();
}
