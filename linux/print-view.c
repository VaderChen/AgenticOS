#define _GNU_SOURCE
#include "print-view.h"
#include "collection.h"
#include "file-picker.h"
#include "files-wire.h"
#include "keyboard.h"
#include "monitor-view.h"
#include "power.h"
#include "shell-menu.h"
#include "strings.h"
#include "surface.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum Page { PRINTERS, JOBS, HISTORY, PAGES };
enum Work { READ, READ_HISTORY, SEND, CANCEL };
enum Focus { TABS, LIST, FILE_PICK, REFRESH, ACTION, FOCUSES };
enum { ROWS=96, WIRE_LIMIT=32768, PRINT_TOOLS_Y=96, LIST_Y=146, LIST_FOOT=15,
       ROW_HEIGHT=38, DRAFT_LIMIT=64*1024 };
static const char print_extensions[]="pdf,txt,png,jpg,jpeg,ps";
struct Row { const char *name; uint64_t value; bool preferred; };
struct Snapshot {
  char *wire;
  unsigned state;
  bool more[HISTORY];
  size_t count[HISTORY];
  struct Row rows[HISTORY][ROWS];
};
struct HistoryRow { const char *name, *completed_at; uint64_t bytes; unsigned outcome; };
struct History {
  char *wire;
  unsigned state;
  bool more;
  size_t count;
  struct HistoryRow rows[ROWS];
};
static const unsigned outcomes[]={
  T_print_unknown, T_print_history_completed, T_print_history_warned, T_print_history_failed,
  T_print_history_cancelled, T_print_history_aborted, T_print_history_forwarded,
};
static struct {
  struct Snapshot *snapshot;
  struct History *history;
  char *reply;
  size_t bytes;
  pid_t child;
  enum Work work;
  enum Page page;
  enum Focus focus;
  bool complete, discard, confirm, confirm_ok;
  unsigned status, history_status, result;
  int draft;
  char path[PATH_MAX], draft_title[768], job[140];
  size_t first[PAGES], selected[PAGES];
  struct ScrollBarInput scroll;
} view={.draft=-1};
static int channel=-1;

static void free_snapshot(struct Snapshot *snapshot) {
  if (!snapshot) return;
  free(snapshot->wire);
  free(snapshot);
}
static void free_history(struct History *history) {
  if (!history) return;
  free(history->wire);
  free(history);
}

static bool reading(enum Work work) { return work==READ || work==READ_HISTORY; }
static void close_channel(void) {
  if (channel>=0) close(channel);
  channel=-1;
}

static void clear_document(void) {
  if (view.draft>=0) close(view.draft);
  view.draft=-1;
  view.path[0]=view.draft_title[0]=0;
}

bool print_view_path_supported(const char *name) {
  const char *suffix=strrchr(name,'.');
  if (!suffix || !suffix[1]) return false;
  size_t length=strlen(++suffix);
  for (const char *ext=print_extensions; *ext;) {
    size_t size=strcspn(ext,",");
    if (size==length && !strncasecmp(ext,suffix,size)) return true;
    ext+=size+(ext[size]==',');
  }
  return false;
}

static bool launch(enum Work work,const char *one,const char *two) {
  if (view.child>0) return false;
  bool draft=work==SEND && view.draft>=0;
  if (draft && lseek(view.draft,0,SEEK_SET)!=0) return false;
  const char *operation = work==READ ? "--list-ui" : work==READ_HISTORY ? "--history-ui" :
                          work==SEND ? (draft ? "--submit-draft" : "submit") : "cancel";
  char *args[]={"agenticos","--print",(char *)operation,(char *)one,(char *)two,NULL};
  view.work=work;
  view.complete=view.discard=false;
  view.bytes=0;
  view.reply=malloc(WIRE_LIMIT+1);
  if (!view.reply) return false;
  view.child=draft ? desktop_start_file_input("/opt/agenticos/agenticos",args,view.draft,&channel) :
                     desktop_start_helper("/opt/agenticos/agenticos",args,&channel,false);
  if (view.child>0 && fcntl(channel,F_SETFL,O_NONBLOCK)==0) {
    shutdown(channel,SHUT_WR);
    desktop_invalidate();
    return true;
  }
  close_channel();
  if (view.child>0) kill(view.child,SIGTERM);
  free(view.reply);
  view.reply=NULL;
  return false;
}

static void refresh(void) {
  if (view.child>0 || view.confirm) return;
  if (view.page==HISTORY)
    view.history_status=launch(READ_HISTORY,NULL,NULL) ? 0 : T_print_history_error;
  else view.status=launch(READ,NULL,NULL) ? 0 : T_print_read_error;
  desktop_invalidate();
}
void print_view_open(void) {
  bool open=window_get(WIN_PRINT)->open;
  window_open(WIN_PRINT);
  if (!open) refresh();
}

static bool can_stage(void) {
  return !view.confirm && (view.child<=0 || reading(view.work)) &&
         !screen_guard_active() && !file_picker_belongs_to(WIN_PRINT);
}

static void reveal_document(void) {
  view.page=PRINTERS;
  view.focus=LIST;
  view.result=0;
  view.scroll=(struct ScrollBarInput){0};
  linux_open_panel(WIN_PRINT);
  desktop_invalidate();
}

bool print_view_open_path(const char *path) {
  if (!can_stage() || path[0]!='/' || strlen(path)>=sizeof view.path || !print_view_path_supported(path)) return false;
  clear_document();
  strcpy(view.path,path);
  reveal_document();
  return true;
}

bool print_view_open_text(const char *title,const char *text,size_t length) {
  if (!can_stage() || !*title || strlen(title)>=sizeof view.draft_title || !length || length>DRAFT_LIMIT) return false;
  int fd=memfd_create("agenticos-print-draft",MFD_CLOEXEC|MFD_ALLOW_SEALING);
  if (fd<0) return false;
  size_t used=0;
  while (used<length) {
    ssize_t n=write(fd,text+used,length-used);
    if (n>0) used+=(size_t)n;
    else if (n<0 && errno==EINTR) continue;
    else break;
  }
  if (used!=length || fcntl(fd,F_ADD_SEALS,F_SEAL_WRITE|F_SEAL_GROW|F_SEAL_SHRINK|F_SEAL_SEAL)<0) {
    close(fd);
    return false;
  }
  clear_document();
  view.draft=fd;
  strcpy(view.draft_title,title);
  reveal_document();
  return true;
}

void print_view_close(void) {
  if (view.child>0) view.discard=true;
  if (view.child>0 && reading(view.work)) {
    close_channel();
    kill(view.child,SIGTERM);
  }
  free_snapshot(view.snapshot);
  view.snapshot=NULL;
  free_history(view.history);
  view.history=NULL;
  clear_document();
  view.job[0]=0;
  view.status=view.history_status=view.result=0;
  view.page=PRINTERS;
  view.focus=TABS;
  view.confirm=false;
  view.scroll=(struct ScrollBarInput){0};
  for (int i=0;i<PAGES;i++) view.first[i]=view.selected[i]=0;
}

int print_view_fd(void) { return channel; }
bool print_view_reaping(void) { return channel<0 && view.child>0; }

static bool read_state(const char *state,unsigned *status) {
  if (!strcmp(state,"ready")) *status=0;
  else if (!strcmp(state,"client_missing")) *status=T_print_missing;
  else if (!strcmp(state,"unavailable")) *status=T_print_offline;
  else return false;
  return true;
}

static struct Snapshot *parse_snapshot(char *wire) {
  char *lines=wire, *header=strsep(&lines,"\n"), *state=strsep(&lines,"\n");
  uint64_t more[HISTORY];
  if (!header || strncmp(header,"v1\t",3) || !file_wire_numbers(header+3,more,HISTORY) ||
      more[0]>1 || more[1]>1 || !state || strncmp(state,"state\t",6)) return NULL;
  unsigned status=0;
  if (!read_state(state+6,&status)) return NULL;
  struct Snapshot *snapshot=calloc(1,sizeof *snapshot);
  if (!snapshot) return NULL;
  snapshot->state=status;
  for (int i=0;i<HISTORY;i++) snapshot->more[i]=more[i];
  while (lines && *lines) {
    char *line=strsep(&lines,"\n");
    char *kind=strsep(&line,"\t"), *name=strsep(&line,"\t");
    enum Page page;
    if (!strcmp(kind,"printer")) page=PRINTERS;
    else if (!strcmp(kind,"job")) page=JOBS;
    else goto invalid;
    uint64_t fields[2]={0};
    if (!name || !*name || strlen(name)>=sizeof view.job || !line ||
        snapshot->count[page]>=ROWS || !file_wire_numbers(line,fields,page==PRINTERS ? 2 : 1) ||
        (page==PRINTERS && (fields[0]>3 || fields[1]>1))) goto invalid;
    snapshot->rows[page][snapshot->count[page]++]=(struct Row){name,fields[0],fields[1]};
  }
  snapshot->wire=wire;
  return snapshot;
invalid:
  free(snapshot);
  return NULL;
}

static bool valid_print_date(const char *date) {
  if (!strcmp(date,"-")) return true;
  if (strlen(date)!=19) return false;
  for (unsigned i=0;i<19;i++) {
    char expected=i==4 || i==7 ? '-' : i==10 ? ' ' : i==13 || i==16 ? ':' : 0;
    if (expected ? date[i]!=expected : (date[i]<'0' || date[i]>'9')) return false;
  }
  return true;
}

static struct History *parse_history(char *wire) {
  char *lines=wire, *header=strsep(&lines,"\n");
  char *version=strsep(&header,"\t"), *state=strsep(&header,"\t");
  uint64_t more;
  unsigned status;
  if (!version || strcmp(version,"h1") || !state || !read_state(state,&status) ||
      !header || !file_wire_numbers(header,&more,1) || more>1) return NULL;
  struct History *history=calloc(1,sizeof *history);
  if (!history) return NULL;
  history->state=status;
  history->more=more!=0;
  while (lines && *lines) {
    char *line=strsep(&lines,"\n");
    char *name=strsep(&line,"\t"), *size=strsep(&line,"\t"), *outcome=strsep(&line,"\t");
    uint64_t bytes, code;
    if (status || !name || !*name || strlen(name)>=sizeof view.job || !size || !outcome || !line ||
        history->count>=ROWS || !file_wire_numbers(size,&bytes,1) || !file_wire_numbers(outcome,&code,1) ||
        code>=sizeof outcomes/sizeof *outcomes || !valid_print_date(line)) {
      free(history);
      return NULL;
    }
    history->rows[history->count++]=(struct HistoryRow){name,!strcmp(line,"-") ? NULL : line,bytes,(unsigned)code};
  }
  history->wire=wire;
  return history;
}

static const struct Row *selected(enum Page page) {
  const struct Snapshot *snapshot=view.snapshot;
  return page<HISTORY && snapshot && view.selected[page]<snapshot->count[page] ?
      &snapshot->rows[page][view.selected[page]] : NULL;
}
static void reveal_selected(enum Page page,int visible) {
  size_t current=view.selected[page], *first=&view.first[page];
  if (current<*first) *first=current;
  else if (visible>0 && current-*first>=(size_t)visible) *first=current-(size_t)visible+1;
}
static void install_snapshot(struct Snapshot *next) {
  const int visible=(window_get(WIN_PRINT)->h-40-LIST_Y-LIST_FOOT)/ROW_HEIGHT;
  for (int page=0;page<HISTORY;page++) {
    const struct Row *prior=selected((enum Page)page);
    const char *wanted=prior ? prior->name : NULL;
    if (page==JOBS && view.result==T_print_sent) wanted=view.job;
    size_t found=0;
    for (size_t i=0;i<next->count[page];i++) {
      const struct Row *candidate=&next->rows[page][i];
      if (!wanted && candidate->preferred) found=i;
      if (wanted && !strcmp(wanted,candidate->name)) { found=i; break; }
    }
    view.selected[page]=found;
    reveal_selected((enum Page)page,visible);
  }
  free_snapshot(view.snapshot);
  view.snapshot=next;
  view.reply=NULL;
  view.status=next->state;
}

static void install_history(struct History *next) {
  size_t index=view.selected[HISTORY];
  const char *name=view.history && index<view.history->count ? view.history->rows[index].name : NULL;
  view.selected[HISTORY]=0;
  for (size_t i=0;name && i<next->count;i++)
    if (!strcmp(next->rows[i].name,name)) { view.selected[HISTORY]=i; break; }
  const int visible=(window_get(WIN_PRINT)->h-40-LIST_Y-LIST_FOOT)/ROW_HEIGHT;
  reveal_selected(HISTORY,visible);
  free_history(view.history);
  view.history=next;
  view.reply=NULL;
  view.history_status=next->state;
}
static void receive(void) {
  if (!view.reply) return;
  for (unsigned i=0;i<4 && channel>=0;i++) {
    ssize_t n=read(channel,view.reply+view.bytes,WIRE_LIMIT+1-view.bytes);
    if (n>0) {
      view.bytes+=(size_t)n;
      if (view.bytes>WIRE_LIMIT) { close_channel(); kill(view.child,SIGTERM); }
    } else if (!n) {
      view.complete=true;
      close_channel();
    } else if (errno==EAGAIN || errno==EWOULDBLOCK || errno==EINTR) return;
    else { close_channel(); kill(view.child,SIGTERM); }
  }
}

void print_view_poll(void) {
  if (view.child<=0) return;
  receive();
  if (channel>=0) return;
  int status;
  pid_t ended=waitpid(view.child,&status,WNOHANG);
  if (!ended || (ended<0 && errno==EINTR)) return;
  view.child=0;
  bool open=window_get(WIN_PRINT)->open, again=open && view.discard;
  bool valid=view.complete && view.bytes<=WIRE_LIMIT && ended>0 && WIFEXITED(status) && !WEXITSTATUS(status);
  if (view.reply && view.bytes<=WIRE_LIMIT) view.reply[view.bytes]=0;
  if (open && !view.discard && reading(view.work)) {
    bool complete=valid && view.reply && view.bytes && !memchr(view.reply,0,view.bytes) &&
                  view.reply[view.bytes-1]=='\n';
    if (view.work==READ) {
      struct Snapshot *snapshot=complete ? parse_snapshot(view.reply) : NULL;
      if (snapshot) install_snapshot(snapshot);
      else view.status=T_print_read_error;
      again=view.page==HISTORY;
    } else {
      struct History *history=complete ? parse_history(view.reply) : NULL;
      if (history) install_history(history);
      else view.history_status=T_print_history_error;
      again=view.page!=HISTORY;
    }
  } else if (open && !view.discard) {
    again=true;
    view.result=valid ? T_print_cancelled : T_print_unconfirmed;
    if (view.work==SEND && valid) {
      size_t len=view.bytes ? view.bytes-1 : 0;
      bool id=len && len<sizeof view.job && view.reply[len]=='\n' &&
          !memchr(view.reply,0,len) && !memchr(view.reply,'\n',len) && !memchr(view.reply,'\t',len);
      if (id) {
        memcpy(view.job,view.reply,len);
        view.job[len]=0;
        view.result=T_print_sent;
        clear_document();
        view.page=JOBS;
      } else view.result=T_print_unconfirmed;
    }
  }
  free(view.reply);
  view.reply=NULL;
  if (again) refresh();
  if (open) desktop_invalidate();
}

static size_t total(void) {
  if (view.page==HISTORY) return view.history ? view.history->count : 0;
  return view.snapshot ? view.snapshot->count[view.page] : 0;
}
static struct ControlRect refresh_icon(int w) { return (struct ControlRect){w-54,12,34,32}; }
static struct ControlRect choose_icon(void) { return control_quick_button(16,PRINT_TOOLS_Y); }
static struct ControlRect action_button(int w) { return (struct ControlRect){w-151,PRINT_TOOLS_Y,131,36}; }
static struct ListView list(int w,int h) {
  return list_view((struct ControlRect){16,LIST_Y,w-48,h-LIST_Y-LIST_FOOT},ROW_HEIGHT);
}
static struct ScrollBar bar(int w,int h) {
  struct ListView rows=list(w,h);
  return scroll_bar((struct ControlRect){w-30,LIST_Y,16,rows.area.h},total(),(size_t)rows.rows,view.first[view.page]);
}
static struct ControlRect tab(enum Page page,int w) {
  int step=(w-78)/PAGES;
  return (struct ControlRect){16+(int)page*step,12,step-6,34};
}
static bool ready(void) { return view.snapshot && !view.status && view.child<=0; }
static bool action_enabled(void) {
  return view.page!=HISTORY && ready() && selected(view.page) && (view.page==JOBS || *view.path || view.draft>=0);
}
static const char *file_name(const char *path) {
  const char *slash=strrchr(path,'/');
  return slash ? slash+1 : path;
}
static const char *document_label(void) { return view.draft>=0 ? view.draft_title : file_name(view.path); }
static unsigned action_title(void) { return view.page==PRINTERS ? T_print_send : T_print_cancel_job; }
static struct ControlRect dismiss(int w,int h) { return (struct ControlRect){w/2-150,h/2+30,136,36}; }
static struct ControlRect confirm(int w,int h) { return (struct ControlRect){w/2+12,h/2+30,136,36}; }
static void focus_ring(struct ControlRect rect,bool active) {
  if (active) control_focus_outline(rect);
}

void print_view_draw(int w,int h) {
  const unsigned tabs[]={T_print_printers,T_print_jobs,T_print_history};
  for (int i=0;i<PAGES;i++) {
    struct ControlRect r=tab((enum Page)i,w);
    focus_ring(r,view.focus==TABS && i==(int)view.page);
    button(r.x,r.y,r.w,tr(tabs[i]),i==(int)view.page);
  }
  if (view.child<=0) {
    struct ControlRect refresh=refresh_icon(w);
    focus_ring(refresh,view.focus==REFRESH);
    control_icon_action(refresh,IC_RELOAD,T_hardware_refresh,false);
  }
  control_card(16,55,w-36,40);
  const bool history=view.page==HISTORY;
  unsigned status=view.child>0 ? (reading(view.work) ? T_print_loading : T_print_working) :
      history ? view.history_status : view.status ? view.status : view.result;
  if (!status && !total())
    status=history ? T_print_history_empty : view.page==PRINTERS ? T_print_no_printers : T_print_no_jobs;
  bool more=history ? view.history && view.history->more : view.snapshot && view.snapshot->more[view.page];
  if (!status && more) status=T_print_limited;
  if (!status) status=history ? T_print_history_account : view.page==PRINTERS ? T_print_choose_printer : T_print_current_account;
  if (view.child>0) linux_activity(25,68,ACCENT);
  int x=view.child>0 ? 52 : 26;
  if (status==T_print_sent) {
    char message[228];
    snprintf(message,sizeof message,"%s · %s",tr(status),view.job);
    row_label(x,56,w-x-29,38,message,INK,1,false);
  } else row_label(x,56,w-x-29,38,tr(status),INK,1,false);

  struct ListView rows=list(w,h);
  struct ScrollBar scrollbar=bar(w,h);
  if (view.first[view.page]>scrollbar.last) view.first[view.page]=scrollbar.last;
  const unsigned printer_status[]={T_print_unknown,T_print_idle,T_print_active,T_print_stopped};
  for (int line=0;line<rows.rows;line++) {
    size_t index=view.first[view.page]+(size_t)line;
    if (index>=total()) break;
    struct ControlRect r=list_view_row(rows,line);
    bool active=index==view.selected[view.page];
    if (active && view.focus==LIST) control_focus_outline((struct ControlRect){r.x+3,r.y+4,r.w-6,r.h-8});
    list_view_row_draw(r,active,(line&1)!=0);
    if (history) {
      const struct HistoryRow *record=&view.history->rows[index];
      char details[112];
      snprintf(details,sizeof details,"%s · %" PRIu64 " B",record->completed_at ? record->completed_at : "—",record->bytes);
      row_label(r.x+8,r.y+1,r.w-174,19,record->name,INK,1,false);
      row_label(r.x+8,r.y+19,r.w-174,17,details,DIM,1,false);
      row_label(r.x+r.w-160,r.y+1,154,r.h-4,tr(outcomes[record->outcome]),DIM,1,true);
      continue;
    }
    const struct Row *row=&view.snapshot->rows[view.page][index];
    row_label(r.x+8,r.y+1,r.w-160,r.h-4,row->name,INK,1,false);
    char detail[96];
    if (view.page==PRINTERS) snprintf(detail,sizeof detail,"%s%s%s",tr(printer_status[row->value]),
        row->preferred ? " · " : "",row->preferred ? tr(T_print_default) : "");
    else snprintf(detail,sizeof detail,"%" PRIu64 " B",row->value);
    row_label(r.x+r.w-146,r.y+1,140,r.h-4,detail,DIM,1,true);
  }
  scroll_bar_draw(scrollbar,&view.scroll);
  if (view.page==PRINTERS) {
    struct ControlRect choose=choose_icon();
    focus_ring(choose,view.focus==FILE_PICK);
    control_icon_action(choose,IC_FOLDER,T_print_choose_file,false);
    const char *document=document_label();
    row_label(choose.x+choose.w+8,choose.y,w-226,choose.h,*document ? document : tr(T_print_no_file),DIM,1,false);
  }
  if (!history) {
    struct ControlRect action=action_button(w);
    focus_ring(action,view.focus==ACTION && action_enabled());
    if (action_enabled()) button(action.x,action.y,action.w,tr(action_title()),true);
    else row_label(action.x,action.y,action.w,action.h,tr(action_title()),DIM,1,true);
  }
  if (!view.confirm) return;
  control_hint_block((struct ControlRect){0,0,w,h});
  control_card(w/2-170,h/2-73,340,158);
  row_label(w/2-150,h/2-63,300,33,tr(view.page==PRINTERS ? T_print_confirm_send : T_print_confirm_cancel),INK,1,false);
  const struct Row *row=selected(view.page);
  if (row) row_label(w/2-150,h/2-33,300,23,row->name,DIM,1,false);
  if (view.page==PRINTERS) row_label(w/2-150,h/2-9,300,24,document_label(),DIM,1,false);
  struct ControlRect no=dismiss(w,h), yes=confirm(w,h);
  focus_ring(view.confirm_ok ? yes : no,true);
  button(no.x,no.y,no.w,tr(T_cancel_action),!view.confirm_ok);
  button(yes.x,yes.y,yes.w,tr(action_title()),view.confirm_ok);
}

static void chosen(const char *path,void *context) {
  (void)context;
  if (path && !print_view_open_path(path)) {
    view.result=T_print_stage_failed;
    desktop_invalidate();
  }
}
static void choose_file(void) {
  if (view.child<=0) file_picker_open(WIN_PRINT,".",print_extensions,chosen,NULL);
}
static void switch_page(enum Page page) {
  enum Page previous=view.page;
  view.page=page;
  view.scroll=(struct ScrollBarInput){0};
  view.focus=TABS;
  if (previous!=page && (page==HISTORY || previous==HISTORY || !view.snapshot)) refresh();
}
static bool tap_tab(int x,int y,int w) {
  for (int i=0;i<PAGES;i++) {
    if (!control_contains(tab((enum Page)i,w),x,y)) continue;
    switch_page((enum Page)i);
    return true;
  }
  return false;
}
static void open_confirm(void) {
  if (!action_enabled()) return;
  view.confirm=true;
  view.confirm_ok=false;
}
static void end_confirm(bool apply) {
  view.confirm=false;
  if (!apply || !action_enabled()) return;
  const struct Row *row=selected(view.page);
  bool printing=view.page==PRINTERS;
  const char *document=view.draft>=0 ? view.draft_title : view.path;
  view.result=0;
  if (!launch(printing ? SEND : CANCEL,row->name,printing ? document : NULL)) view.result=T_print_unconfirmed;
}

void print_view_tap(int x,int y,int w,int h) {
  if (!view.confirm && tap_tab(x,y,w)) {
    desktop_invalidate();
    return;
  }
  if (view.confirm) {
    if (control_contains(dismiss(w,h),x,y)) end_confirm(false);
    else if (control_contains(confirm(w,h),x,y)) end_confirm(true);
  } else if (control_contains(refresh_icon(w),x,y)) { view.result=0; refresh(); }
  else if (view.page==PRINTERS && control_contains(choose_icon(),x,y)) choose_file();
  else if (control_contains(action_button(w),x,y)) open_confirm();
  else if (!scroll_bar_press(bar(w,h),&view.scroll,x,y,hal.millis(),&view.first[view.page])) {
    const int row=list_view_hit(list(w,h),x,y);
    if (row>=0 && view.first[view.page]+(size_t)row<total()) {
      view.selected[view.page]=view.first[view.page]+(size_t)row;
      view.focus=LIST;
    }
  }
  desktop_invalidate();
}

bool print_view_key(unsigned key,bool down,bool reverse) {
  if (!down) return false;
  bool enter=key==KEY_ENTER || key==KEY_KP_ENTER || key==KEY_SPACE;
  if (view.confirm) {
    if (key==KEY_ESCAPE) end_confirm(false);
    else if (key==KEY_TAB || key==KEY_LEFT || key==KEY_RIGHT) view.confirm_ok=!view.confirm_ok;
    else if (enter) end_confirm(view.confirm_ok);
  } else if (key==KEY_ESCAPE) window_close(WIN_PRINT);
  else if (key==KEY_F5) { view.result=0; refresh(); }
  else if (key==KEY_F6 || (view.focus==TABS && (key==KEY_LEFT || key==KEY_RIGHT))) {
    int step=key==KEY_LEFT || (key==KEY_F6 && reverse) ? PAGES-1 : 1;
    switch_page((enum Page)((view.page+step)%PAGES));
  }
  else if (key==KEY_TAB) {
    do view.focus=(enum Focus)((view.focus+(reverse ? FOCUSES-1 : 1))%FOCUSES);
    while ((view.focus==FILE_PICK && view.page!=PRINTERS) || (view.focus==ACTION && !action_enabled()));
  } else if (enter) {
    if (view.focus==FILE_PICK) choose_file();
    else if (view.focus==REFRESH) { view.result=0; refresh(); }
    else if (view.focus==ACTION || view.focus==LIST) open_confirm();
  } else {
    if (!total()) return false;
    const struct Window *window=window_get(WIN_PRINT);
    const struct ListView rows=list(window->w-4,window->h-40);
    int step;
    switch (key) {
    case KEY_UP: step=-1; break;
    case KEY_DOWN: step=1; break;
    case KEY_PAGEUP: step=-rows.rows; break;
    case KEY_PAGEDOWN: step=rows.rows; break;
    case KEY_HOME: step=-ROWS; break;
    case KEY_END: step=ROWS; break;
    default: return false;
    }
    size_t *current=&view.selected[view.page];
    *current=scroll_step(*current,total()-1,step);
    reveal_selected(view.page,rows.rows);
    scroll_bar_show(&view.scroll,hal.millis());
    view.focus=LIST;
  }
  desktop_invalidate();
  return true;
}

void print_view_scroll(int x,int y,int w,int h,int lines) {
  if (view.confirm || y<LIST_Y || y>=h-LIST_FOOT || x<16 || x>=w-12) return;
  struct ScrollBar scrollbar=bar(w,h);
  view.first[view.page]=scroll_step(view.first[view.page],scrollbar.last,lines);
  scroll_bar_show(&view.scroll,hal.millis());
  desktop_invalidate();
}
void print_view_hover(int x,int y,int w,int h) {
  if (!view.confirm && scroll_bar_hover(bar(w,h),&view.scroll,x,y,hal.millis())) desktop_invalidate();
}
bool print_view_motion(int y,bool down,int w,int h) {
  if (!view.scroll.dragging) return false;
  if (scroll_bar_motion(bar(w,h),&view.scroll,y,down,hal.millis(),&view.first[view.page]) || !down)
    desktop_invalidate();
  return true;
}
void print_view_tick(uint64_t now) {
  if (window_content_visible(WIN_PRINT) && scroll_bar_tick(&view.scroll,now)) desktop_invalidate();
}
