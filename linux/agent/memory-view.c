#define _GNU_SOURCE
#include "memory-view.h"
#include "../ui/collection.h"
#include "../shell/desktop-open.h"
#include "../ui/input-text.h"
#include "../input/keyboard.h"
#include "strings.h"
#include "../ui/surface.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ENTRIES = 24, KEY_BYTES = 32, TEXT_BYTES = 768, REVISION_BYTES = 64, SNAPSHOT_BYTES = 7000 };
enum { TOP = 52, ROW = 36, SEARCH_HEIGHT = 44 };
enum Request { IDLE, LIST, SAVE, REMOVE, PLANS, CHATS, BACKUP };
enum Field { KEY, NOTE };
struct Entry { const char *key, *revision, *note; };
static struct {
  char *snapshot;
  char *backup_path;
  size_t bytes, count, first, selected;
  struct Entry entries[ENTRIES];
  struct ScrollBarInput scroll;
  char key[DESKTOP_EDIT_BYTES], note[DESKTOP_EDIT_BYTES], revision[REVISION_BYTES+1];
  char query[DESKTOP_EDIT_BYTES], filter[TEXT_BYTES+1];
  uint64_t started;
  unsigned notice;
  int note_scroll, note_limit;
  enum Request pending;
  enum Field field;
  bool loaded, refresh, editing, adding, confirm, reload_required, can_save_copy;
  bool plans_enabled, chats_enabled;
  bool search_open, search_focus;
  enum Request switch_focus;
} view;
static bool available, supports_plans, supports_chats, supports_backup, supports_filter;
static unsigned serial;

static void clear_snapshot(void) {
  if (view.snapshot) explicit_bzero(view.snapshot,view.bytes);
  free(view.snapshot);
  view.snapshot = NULL;
  view.bytes = view.count = 0;
}

void memory_view_close(void) {
  if (window_focus()==WIN_MEMORY && memory_view_editor()) desktop_discard_input();
  clear_snapshot();
  free(view.backup_path);
  explicit_bzero(&view,sizeof view);
}

void memory_view_reset(void) {
  available = supports_plans = supports_chats = supports_backup = supports_filter = false;
  memory_view_close();
  view.refresh = window_get(WIN_MEMORY)->open;
}

void memory_view_changed(void) {
  if (window_get(WIN_MEMORY)->open) view.refresh = true;
}

static void send_request(enum Request action) {
  if (!available || view.pending) return;
  if (desktop_reply_busy()) {
    view.notice = T_busy;
    desktop_invalidate();
    return;
  }
  if (!++serial) ++serial;
  char request[KEY_BYTES+REVISION_BYTES+2*TEXT_BYTES+96];
  int size;
  const char *version = supports_chats ? "v3" : supports_plans ? "v2" : "v1";
  int prefix = snprintf(request,sizeof request,"%s\t%u\t",version,serial);
  if (supports_filter && supports_chats && action!=BACKUP && *view.filter)
    prefix += snprintf(request+prefix,sizeof request-(size_t)prefix,"filter\t%s\t",view.filter);
  char *body = request+prefix;
  size_t capacity = sizeof request-(size_t)prefix;
  if (action == LIST || action == BACKUP)
    size = snprintf(body,capacity,"%s",action==LIST ? "list" : "backup");
  else if (action == PLANS || action == CHATS)
    size = snprintf(body,capacity,"%s\t%d",
                    action==PLANS ? "plans" : "chats",!(action==PLANS ? view.plans_enabled : view.chats_enabled));
  else
    size = snprintf(body,capacity,"%s\t%s\t%s%s%s",
                    action==SAVE ? "set" : "remove",view.key,view.revision,
                    action==SAVE ? "\t" : "",action==SAVE ? view.note : "");
  if (size < 0 || (size_t)size >= capacity) {
    view.notice = T_memory_form_invalid;
  } else {
    view.pending = action;
    view.started = hal.millis();
    view.notice = 0;
    view.refresh = false;
    send_frame(MEMORY_PANEL_FRAME,request);
  }
  explicit_bzero(request,sizeof request);
  desktop_invalidate();
}

void memory_view_open(void) {
  bool already_open = window_get(WIN_MEMORY)->open;
  window_open(WIN_MEMORY);
  if (!already_open || (!view.editing && !view.loaded)) view.refresh = true;
  memory_view_tick(hal.millis());
}

void memory_view_tick(uint64_t now) {
  if (!window_get(WIN_MEMORY)->open) return;
  if (view.pending && now-view.started >= (view.pending==BACKUP ? 30000u : 8000u)) {
    view.reload_required = view.pending != LIST && view.pending != BACKUP;
    if (view.pending == PLANS || view.pending == CHATS) view.refresh = true;
    view.pending = IDLE;
    view.confirm = false;
    view.notice = T_memory_panel_timeout;
    desktop_invalidate();
  }
  if (view.refresh && !view.editing && !view.pending && available && !desktop_reply_busy())
    send_request(LIST);
  if (scroll_bar_tick(&view.scroll,now)) desktop_invalidate();
}

static bool snapshot(const char *wire) {
  size_t bytes = strlen(wire);
  if (bytes > SNAPSHOT_BYTES) return false;
  char *data = strdup(wire);
  if (!data) return false;
  struct Entry rows[ENTRIES];
  size_t count = 0;
  char *p = data, *end = data+bytes;
  while (p < end) {
    char *revision = strchr(p,'\t');
    if (!revision || revision==p || revision-p > KEY_BYTES || count==ENTRIES) break;
    char *length = revision+1+strspn(revision+1,"0123456789abcdef");
    if (length-revision != REVISION_BYTES+1 || *length!='\t') break;
    char *note = length+1+strspn(length+1,"0123456789");
    if (*note!='\n' || note-length < 2 || note-length > 4) break;
    size_t size = (size_t)atoi(length+1);
    ++note;
    if (!size || size>TEXT_BYTES || end-note <= (ptrdiff_t)size || note[size]!='\n') break;
    *revision++ = *length = note[size] = 0;
    rows[count++] = (struct Entry){p,revision,note};
    p = note+size+1;
  }
  if (p != end) {
    explicit_bzero(data,bytes);
    free(data);
    return false;
  }
  clear_snapshot();
  memcpy(view.entries,rows,count*sizeof rows[0]);
  view.snapshot = data;
  view.bytes = bytes;
  view.count = count;
  if (view.selected >= count) view.selected = count ? count-1 : 0;
  view.loaded = true;
  return true;
}

static void finish_edit(void) {
  if (window_focus()==WIN_MEMORY) desktop_discard_input();
  explicit_bzero(view.key,sizeof view.key);
  explicit_bzero(view.note,sizeof view.note);
  view.editing = view.confirm = view.reload_required = view.can_save_copy = false;
}

void memory_view_frame(const char *text) {
  if (!strcmp(text,"backup-v1")) {
    supports_backup = true;
    desktop_invalidate();
    return;
  }
  if (!strcmp(text,"filter-v1")) {
    supports_filter = true;
    desktop_invalidate();
    return;
  }
  if (!strcmp(text,"v1") || !strcmp(text,"v2") || !strcmp(text,"v3")) {
    if ((!supports_chats && !strcmp(text,"v3")) || (!supports_plans && !strcmp(text,"v2")))
      view.refresh = window_get(WIN_MEMORY)->open;
    if (!strcmp(text,"v3")) supports_chats = true;
    if (strcmp(text,"v1")) supports_plans = true;
    available = true;
    memory_view_tick(hal.millis());
    return;
  }
  unsigned tag;
  char status[32];
  int used = 0;
  if (!view.pending) return;
  if (view.pending==BACKUP) {
    if (sscanf(text,"%u%n",&tag,&used)!=1 || tag!=serial || text[used]!='\t') return;
    const char *result=text+used+1;
    view.pending=IDLE;
    view.notice=T_conversation_export_failed;
    if (!strncmp(result,"s\t/",3)) {
      const char *path=result+2;
      size_t n=strlen(path);
      if (n>5 && n<4096 && !strpbrk(path,"\n\r\t") && !strcmp(path+n-5,".json")) {
        char *saved=strdup(path);
        if (saved) {
          free(view.backup_path);
          view.backup_path=saved;
          view.notice=T_memory_backup_saved;
        }
      }
    }
    desktop_invalidate();
    return;
  }
  char enabled[2], chats[2];
  bool both = sscanf(text,"v3\t%u\tok\t%1[01]\t%1[01]%n",&tag,enabled,chats,&used)==3;
  bool settings = both || sscanf(text,"v2\t%u\tok\t%1[01]%n",&tag,enabled,&used)==2;
  if (settings) strcpy(status,"ok");
  else if (sscanf(text,"v1\t%u\t%31[a-z_]%n",&tag,status,&used)!=2) return;
  if (tag!=serial || !used || text[used]!='\n') return;
  enum Request action = view.pending;
  view.pending = IDLE;
  if (!strcmp(status,"ok") && snapshot(text+used+1)) {
    if (settings) view.plans_enabled = enabled[0]=='1';
    if (both) view.chats_enabled = chats[0]=='1';
    if (action == CHATS || action == SAVE || action == REMOVE) linux_usage_resync();
    if (action == SAVE || action == REMOVE) finish_edit();
    view.notice = action==SAVE ? T_memory_saved : action==REMOVE ? T_memory_removed : 0;
  } else {
    view.confirm = false;
    if (!strcmp(status,"memory_changed")) {
      view.reload_required = view.refresh = true;
      view.can_save_copy = action == SAVE;
      view.notice = view.can_save_copy ? T_memory_copy_conflict : T_memory_changed;
    } else if (!strcmp(status,"memory_full")) view.notice = T_memory_full;
    else if (!strcmp(status,"memory_invalid")) view.notice = T_memory_form_invalid;
    else if (!strcmp(status,"memory_query_invalid")) view.notice = T_memory_search_invalid;
    else view.notice = T_memory_io;
  }
  desktop_invalidate();
}

char *memory_view_editor(void) {
  if (view.confirm || view.pending) return NULL;
  if (!view.editing) return view.search_focus ? view.query : NULL;
  return view.field == KEY && view.adding ? view.key : view.note;
}

static struct ListView memory_list(int w,int h) {
  int top = TOP+SEARCH_HEIGHT*view.search_open;
  return list_view((struct ControlRect){10,top,w-20,h-top-30-42*(supports_plans+supports_chats)},ROW);
}
static struct ControlRect plans_switch(int w,int h) { return (struct ControlRect){10,h-67,w-20,36}; }
static struct ControlRect chats_switch(int w,int h) { return plans_switch(w,h-42); }
static struct ScrollBar memory_scrollbar(struct ListView list) {
  return scroll_bar((struct ControlRect){list.area.x+list.area.w-19,list.area.y,19,list.area.h},
                    view.count,(size_t)list.rows,view.first);
}
static struct ControlRect key_box(int w) { return (struct ControlRect){10,71,w-20,32}; }
static struct ControlRect note_box(int w,int h) { return (struct ControlRect){10,126,w-20,h-154}; }
static struct ControlRect clear_note_box(int w) { return (struct ControlRect){w-135,104,30,21}; }
static struct ControlRect toolbar(int w,int slot) {
  return control_quick_button(w-50-slot*(CONTROL_QUICK_WIDTH+CONTROL_QUICK_GAP),7);
}
static struct ControlRect search_toggle(void) {
  return control_quick_button(10+CONTROL_QUICK_WIDTH+CONTROL_QUICK_GAP,7);
}
static struct ControlRect search_button(int w,int slot) {
  return control_quick_button(toolbar(w,slot).x,TOP);
}
static struct ControlRect search_box(int w) {
  return (struct ControlRect){10,TOP,search_button(w,1).x-18,CONTROL_QUICK_HEIGHT};
}
static void focus_search(void) {
  view.search_open = view.search_focus = true;
  view.switch_focus = IDLE;
  input_caret_reset();
}
static void show_matches(void) {
  clear_snapshot();
  view.first = view.selected = 0;
  view.scroll = (struct ScrollBarInput){0};
  view.loaded = false;
  view.notice = 0;
  view.refresh = true;
  memory_view_tick(hal.millis());
}
static void close_search(void) {
  desktop_discard_input();
  view.search_focus = view.search_open = false;
  explicit_bzero(view.query,sizeof view.query);
  if (*view.filter) {
    explicit_bzero(view.filter,sizeof view.filter);
    show_matches();
  } else if (view.notice==T_memory_search_invalid) view.notice=0;
}
bool memory_view_search_accept(void) {
  if (!view.search_focus || view.editing || view.pending) return false;
  if (desktop_commit_input()) return true;
  const char *text = view.query+strspn(view.query," ");
  size_t size = strlen(text);
  while (size && text[size-1]==' ') --size;
  bool valid = size<=TEXT_BYTES;
  for (size_t i=0;valid && i<size;++i) {
    unsigned char byte = (unsigned char)text[i];
    valid = byte>=0x20 && byte!=0x7f &&
        !(byte==0xc2 && i+1<size && (unsigned char)text[i+1]<0xa0);
  }
  if (valid) {
    memcpy(view.filter,text,size);
    view.filter[size] = 0;
    show_matches();
  } else view.notice=T_memory_search_invalid;
  desktop_invalidate();
  return true;
}
static bool valid_key(void) {
  size_t size = strlen(view.key);
  const char *alphabet = "abcdefghijklmnopqrstuvwxyz0123456789";
  return size && size<=KEY_BYTES && strchr(alphabet,view.key[0]) &&
      !view.key[strspn(view.key,"abcdefghijklmnopqrstuvwxyz0123456789-_")];
}
static void edit_entry(bool add) {
  if (!view.loaded || view.pending || (!add && view.selected>=view.count)) return;
  desktop_discard_input();
  view.search_focus = false;
  view.notice = 0;
  view.editing = true;
  view.adding = add;
  view.field = add ? KEY : NOTE;
  view.note_scroll = 0;
  if (add) {
    view.key[0] = view.note[0] = 0;
    strcpy(view.revision,"-");
  } else {
    const struct Entry *entry = &view.entries[view.selected];
    strcpy(view.key,entry->key);
    strcpy(view.revision,entry->revision);
    strcpy(view.note,entry->note);
  }
}
static void save_entry(void) {
  if (view.reload_required) return;
  desktop_commit_input();
  const char *text = view.note+strspn(view.note," \t\r\n");
  if (!valid_key() || !*text || strlen(view.note)>TEXT_BYTES) {
    view.notice = T_memory_form_invalid;
    desktop_invalidate();
  } else send_request(SAVE);
}

static void prepare_copy(void) {
  desktop_commit_input();
  view.field = KEY;
  view.adding = true;
  view.can_save_copy = view.reload_required = false;
  view.key[0] = 0;
  strcpy(view.revision,"-");
  view.notice = T_memory_copy_name;
  input_caret_reset();
}

static void show_notice(int w,int h) {
  if (h<25 || !view.notice) return;
  label(12,h-24,tr(view.notice),DIM,1,w-12);
}

void memory_view_draw(int w,int h) {
  if (!available) {
    label(12,17,tr(T_memory_unavailable),DIM,1,w-12);
    return;
  }
  if (view.pending) {
    window_draw_loading(WIN_MEMORY,tr(view.pending==LIST ? (*view.filter ? T_memory_searching : T_memory_loading) :
                                   view.pending==REMOVE ? T_memory_removing : T_memory_saving),
                        view.started,w);
    return;
  }
  if (view.confirm) {
    control_card(10,10,w-20,102);
    label(22,22,tr(T_memory_confirm_remove),INK,1,w-22);
    label(22,53,view.key,ACCENT,1,w-22);
    control_action(10,122,132,IC_CLOSE,tr(T_cancel_action),false);
    control_action(w-142,122,132,IC_DELETE,tr(T_memory_remove),true);
    return;
  }
  if (view.editing) {
    control_icon_action(control_quick_button(10,7),IC_BACK,T_back,false);
    if (view.can_save_copy)
      control_icon_action(toolbar(w,0),IC_COPY,T_picker_save_title,false);
    else {
      control_draw_icon(toolbar(w,0),IC_CHECK,false,!view.reload_required);
      control_hint(toolbar(w,0),T_monitor_save);
    }
    if (!view.adding && !view.reload_required)
      control_icon_action(toolbar(w,1),IC_DELETE,T_memory_remove,false);
    label(58,17,tr(view.adding ? T_memory_add : T_memory_edit),INK,1,toolbar(w,1).x-6);
    bool focus = window_focus()==WIN_MEMORY;
    struct ControlRect key = key_box(w), note = note_box(w,h);
    label(10,51,tr(view.adding ? T_memory_key_rule : T_memory_key),DIM,1,w-12);
    control_field(key.x,key.y,key.w,key.h,focus && view.adding && view.field==KEY);
    input_draw_line(18,key.y+8,w-18,view.key,NULL,focus && view.adding && view.field==KEY);
    if (note.h>=22) {
      bool focused = focus && view.field==NOTE;
      char size[28];
      snprintf(size,sizeof size,"%zu / %u",strlen(view.note),TEXT_BYTES);
      int count_x = w-12-text_width(size);
      struct ControlRect clear = clear_note_box(w);
      label(10,107,tr(T_memory_note),DIM,1,clear.x-5);
      if (*view.note) {
        linux_icon(IC_CLOSE,clear.x+7,clear.y+2,16,DIM,0);
        control_hint(clear,T_hint_reset_field);
      }
      label(count_x,107,size,strlen(view.note)>TEXT_BYTES ? DANGER_INK : DIM,1,w-10);
      control_field(note.x,note.y,note.w,note.h,focused);
      int y = note.y+5, bottom = note.y+note.h-4;
      view.note_limit = wrap(18,0,w-21,view.note,1,0,INK)-(bottom-y);
      if (view.note_limit<0) view.note_limit=0;
      if (view.note_scroll>view.note_limit) view.note_scroll=view.note_limit;
      if (focused && !view.note_scroll)
        desktop_wrap_input(18,y,w-18,view.note,y,bottom,true);
      else
        wrap(18,y-view.note_limit+view.note_scroll,w-21,view.note,y,bottom,INK);
    }
    show_notice(w,h);
    return;
  }
  if (view.loaded) {
    control_icon_action(control_quick_button(10,7),IC_ADD,T_memory_add,false);
    if (supports_backup) control_icon_action(toolbar(w,1),IC_UPLOAD,T_memory_backup,false);
    if (view.backup_path) control_icon_action(toolbar(w,2),IC_FOLDER,T_files_search_locate,false);
    if (!supports_chats) label(59,17,tr(T_memory_panel_help),DIM,1,toolbar(w,0).x-8);
  }
  if (supports_chats && supports_filter)
    control_icon_action(search_toggle(),IC_SEARCH,T_memory_search,view.search_open);
  control_icon_action(toolbar(w,0),IC_RELOAD,T_memory_reload,false);
  if (view.search_open && h>=TOP+CONTROL_QUICK_HEIGHT) {
    struct ControlRect box = search_box(w);
    bool focused = window_focus()==WIN_MEMORY && view.search_focus;
    control_field(box.x,box.y,box.w,box.h,focused);
    input_draw_line(box.x+8,box.y+10,box.x+box.w-8,view.query,tr(T_memory_search),focused);
    if (*view.query || *view.filter)
      control_icon_action(search_button(w,1),IC_CLOSE,T_hint_reset_field,false);
    control_icon_action(search_button(w,0),IC_SEARCH,T_memory_search,false);
  }
  struct ListView list = memory_list(w,h);
  if (list.rows) control_card(list.area.x,list.area.y,list.area.w,list.area.h);
  size_t last = scroll_last(view.count,(size_t)list.rows);
  if (view.first>last) view.first=last;
  if (list.rows && view.loaded && !view.count)
    label(22,list.area.y+13,tr(*view.filter ? T_memory_no_matches : T_memory_empty),DIM,1,w-22);
  if (list.rows && !view.loaded && view.refresh) {
    linux_activity(22,list.area.y+12,ACCENT);
    label(22+ACTIVITY_SIZE+7,list.area.y+13,tr(T_busy),DIM,1,w-22);
  }
  for (int i=0;i<list.rows && view.first+(size_t)i<view.count;++i) {
    size_t index = view.first+(size_t)i;
    struct ControlRect row = list_view_row(list,i);
    row.x += 4;
    row.w -= 24;
    list_view_row_draw(row,index==view.selected,i%2);
    const struct Entry *entry = &view.entries[index];
    int next = row.x+row.w/3;
    row_label(row.x+7,row.y,next-row.x-12,row.h,entry->key,INK,1,false);
    char summary[TEXT_BYTES+1];
    size_t length = strcspn(entry->note,"\r\n\t");
    memcpy(summary,entry->note,length);
    summary[length] = 0;
    row_label(next,row.y,row.x+row.w-next-28,row.h,summary,DIM,1,false);
    linux_icon(IC_FORWARD,row.x+row.w-23,row.y+10,16,ACCENT,0);
  }
  scroll_bar_draw(memory_scrollbar(list),&view.scroll);
  if (supports_chats && view.loaded)
    control_switch_row(chats_switch(w,h),tr(T_memory_panel_help),view.chats_enabled,view.switch_focus==CHATS);
  if (supports_plans && view.loaded)
    control_switch_row(plans_switch(w,h),tr(T_memory_plans),view.plans_enabled,view.switch_focus==PLANS);
  show_notice(w,h);
}

bool memory_view_focus_input(int x,int y,int w,int h) {
  if (view.search_open && !view.editing && !view.pending &&
      h>=TOP+CONTROL_QUICK_HEIGHT && control_contains(search_box(w),x,y)) {
    focus_search();
    return true;
  }
  if (!view.editing || !memory_view_editor()) return false;
  enum Field field;
  if (view.adding && control_contains(key_box(w),x,y)) field=KEY;
  else if (control_contains(note_box(w,h),x,y)) field=NOTE;
  else return false;
  if (view.field!=field) desktop_commit_input();
  view.field=field;
  input_caret_reset();
  return true;
}

void memory_view_tap(int x,int y,int w,int h) {
  if (!available || view.pending) return;
  if (view.confirm) {
    if (control_contains((struct ControlRect){10,122,132,36},x,y)) view.confirm=false;
    else if (control_contains((struct ControlRect){w-142,122,132,36},x,y)) send_request(REMOVE);
  } else if (view.editing) {
    if (control_contains(control_quick_button(10,7),x,y)) {
      if (view.reload_required) view.refresh=true;
      finish_edit();
      view.notice=0;
    } else if (control_contains(toolbar(w,0),x,y)) {
      if (view.can_save_copy) prepare_copy();
      else save_entry();
    }
    else if (!view.adding && !view.reload_required && control_contains(toolbar(w,1),x,y)) {
      desktop_commit_input();
      view.confirm=true;
    } else if (*view.note && note_box(w,h).h>=22 && control_contains(clear_note_box(w),x,y)) {
      desktop_discard_input();
      explicit_bzero(view.note,sizeof view.note);
      view.field=NOTE;
      view.note_scroll=0;
    } else memory_view_focus_input(x,y,w,h);
  } else if (supports_chats && supports_filter && control_contains(search_toggle(),x,y)) {
    if (view.search_open) close_search();
    else focus_search();
  } else if (view.search_open && h>=TOP+CONTROL_QUICK_HEIGHT &&
             control_contains(search_button(w,0),x,y)) {
    focus_search();
    desktop_commit_input();
    memory_view_search_accept();
  } else if (view.search_open && h>=TOP+CONTROL_QUICK_HEIGHT && (*view.query || *view.filter) &&
             control_contains(search_button(w,1),x,y)) {
    desktop_discard_input();
    explicit_bzero(view.query,sizeof view.query);
    focus_search();
    memory_view_search_accept();
  } else if (memory_view_focus_input(x,y,w,h)) {
    desktop_invalidate();
    return;
  } else if (control_contains(toolbar(w,0),x,y)) {
    send_request(LIST);
  } else if (view.loaded && supports_backup && control_contains(toolbar(w,1),x,y)) {
    send_request(BACKUP);
  } else if (view.backup_path && control_contains(toolbar(w,2),x,y)) {
    if (desktop_open_file('v',view.backup_path)) view.notice=T_memory_backup_locate_failed;
  } else if (control_contains(control_quick_button(10,7),x,y)) {
    edit_entry(true);
  } else if (supports_plans && view.loaded && control_contains(plans_switch(w,h),x,y)) {
    desktop_commit_input();
    view.search_focus = false;
    view.switch_focus = PLANS;
    send_request(PLANS);
  } else if (supports_chats && view.loaded && control_contains(chats_switch(w,h),x,y)) {
    desktop_commit_input();
    view.search_focus = false;
    view.switch_focus = CHATS;
    send_request(CHATS);
  } else {
    struct ListView list = memory_list(w,h);
    if (scroll_bar_press(memory_scrollbar(list),&view.scroll,x,y,hal.millis(),&view.first)) {
      desktop_invalidate();
      return;
    }
    int row = list_view_hit(list,x,y);
    if (row>=0 && view.first+(size_t)row<view.count) {
      view.switch_focus=IDLE;
      view.selected=view.first+(size_t)row;
      edit_entry(false);
    }
  }
  desktop_invalidate();
}

void memory_view_scroll(int lines,int w,int h) {
  if (view.pending || view.confirm) return;
  if (view.editing) {
    view.note_scroll=(int)scroll_step((size_t)view.note_scroll,(size_t)view.note_limit,-lines*22);
  } else {
    struct ListView list=memory_list(w,h);
    size_t last=scroll_last(view.count,(size_t)list.rows);
    if (last) scroll_bar_show(&view.scroll,hal.millis());
    view.first=scroll_step(view.first,last,lines);
  }
  desktop_invalidate();
}
void memory_view_hover(int x,int y,int w,int h) {
  if (!view.editing && !view.pending &&
      scroll_bar_hover(memory_scrollbar(memory_list(w,h)),&view.scroll,x,y,hal.millis()))
    desktop_invalidate();
}
bool memory_view_motion(int y,bool down,int w,int h) {
  if (!view.scroll.dragging) return false;
  scroll_bar_motion(memory_scrollbar(memory_list(w,h)),&view.scroll,y,down,hal.millis(),&view.first);
  desktop_invalidate();
  return true;
}

bool memory_view_key(unsigned key,bool down,bool reverse,bool shortcut,int w,int h) {
  if (shortcut) {
    if (key==KEY_F && !reverse && !view.editing && supports_chats && supports_filter) {
      if (down && !view.pending) { focus_search(); desktop_invalidate(); }
      return true;
    }
    if (key==KEY_E && !view.editing && view.loaded && supports_backup) {
      if (down && !view.pending) send_request(BACKUP);
      return true;
    }
    if (down && key==KEY_S && view.editing && !view.confirm && !view.pending) {
      if (view.can_save_copy && reverse) prepare_copy();
      else save_entry();
    }
    else if (down && key==KEY_N && !view.editing) edit_entry(true);
    else if (key!=KEY_N && key!=KEY_S) return false;
  } else if (key==KEY_ESCAPE) {
    if (down && !view.pending) {
      if (view.confirm) view.confirm=false;
      else if (view.editing) {
        if (view.reload_required) view.refresh=true;
        finish_edit();
        view.notice=0;
      } else if (view.search_open) close_search();
      else window_close(WIN_MEMORY);
    }
  } else if (view.confirm || view.pending) {
    if (view.confirm && down && (key==KEY_ENTER || key==KEY_KP_ENTER)) send_request(REMOVE);
  } else if (view.editing) {
    if (key==KEY_TAB && view.adding) {
      if (down) { desktop_commit_input(); view.field=view.field==KEY ? NOTE : KEY; input_caret_reset(); }
    } else if (key==KEY_ENTER || key==KEY_KP_ENTER) {
      if (down && !desktop_commit_input()) {
        if (view.field==KEY) view.field=NOTE;
        else if (strlen(view.note)<sizeof view.note-1) strcat(view.note,"\n");
        input_caret_reset();
      }
    } else if (key==KEY_PAGEUP || key==KEY_PAGEDOWN) {
      if (down) memory_view_scroll(key==KEY_PAGEUP ? -4 : 4,w,h);
    } else {
      if (down) view.note_scroll=0;
      return false;
    }
  } else if (key==KEY_F5) {
    if (down) send_request(LIST);
  } else if (view.search_focus) {
    if (key==KEY_ENTER || key==KEY_KP_ENTER) {
      if (down) memory_view_search_accept();
    } else if (key==KEY_TAB) {
      if (down) {
        desktop_commit_input();
        view.search_focus = false;
        if (reverse || !view.count) view.switch_focus = reverse ? PLANS : CHATS;
      }
    } else return false;
  } else if (view.search_open && key==KEY_TAB && reverse && !view.switch_focus && !view.selected) {
    if (down) focus_search();
  } else if (supports_plans && view.loaded && key==KEY_TAB &&
             (view.switch_focus || !view.count ||
              (reverse ? view.selected==0 : view.selected+1==view.count))) {
    if (down) {
      enum Request first_switch = supports_chats ? CHATS : PLANS;
      if (view.switch_focus==IDLE) view.switch_focus = reverse ? PLANS : first_switch;
      else if (view.switch_focus==CHATS && !reverse) view.switch_focus = PLANS;
      else if (view.switch_focus==PLANS && reverse && supports_chats) view.switch_focus = CHATS;
      else if (view.search_open && !reverse) focus_search();
      else view.switch_focus = view.count ? IDLE : reverse ? PLANS : first_switch;
      if (view.switch_focus==IDLE && !view.search_focus) {
        view.selected = reverse ? view.count-1 : 0;
        view.first = reverse ? scroll_last(view.count,(size_t)memory_list(w,h).rows) : 0;
      }
    }
  } else if (view.switch_focus && (key==KEY_SPACE || key==KEY_ENTER || key==KEY_KP_ENTER)) {
    if (down) send_request(view.switch_focus);
  } else if (key==KEY_ENTER || key==KEY_KP_ENTER) {
    if (down) edit_entry(false);
  } else if (key==KEY_UP || key==KEY_DOWN || key==KEY_TAB) {
    if (down && view.count) {
      view.switch_focus=IDLE;
      view.selected=scroll_step(view.selected,view.count-1,
                                key==KEY_UP || (key==KEY_TAB && reverse) ? -1 : 1);
      size_t visible=(size_t)memory_list(w,h).rows;
      if (view.selected<view.first) view.first=view.selected;
      if (visible && view.selected>=view.first+visible) view.first=view.selected-visible+1;
    }
  } else return false;
  desktop_invalidate();
  return true;
}
