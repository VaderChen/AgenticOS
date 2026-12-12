#define _GNU_SOURCE
#include "git-view.h"
#include "clipboard.h"
#include "collection.h"
#include "file-wire.h"
#include "files-wire.h"
#include "files-view.h"
#include "monitor-view.h"
#include "strings.h"
#include "surface.h"
#include "text-editor.h"
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { MAX_ROWS = 256, MAX_RESPONSE = 5 * 1024 * 1024, ROW = 40, LIST_Y = 196, HISTORY_Y = 102, STATUS_WIDTH = 104, DIFF_LINES = 64, DIFF_Y = 112, DIFF_ROW = 25 };
enum Count { STAGED, UNSTAGED, UNTRACKED, CONFLICTS, COUNTS };
enum Flag { DETACHED = 1, UNBORN = 2, FILTERS = 4, SYNC = 8 };
enum GitState { IDLE, LOADING, READY, ERROR };
enum GitPage { WORKTREE, HISTORY, COMMIT, DIFF };
enum DiffScope { DIFF_STAGED, DIFF_UNSTAGED, DIFF_UNTRACKED, DIFF_COMMIT };
struct GitRow { char *status, *path, *original, *path_hex, *original_hex; };
struct DiffLine {
  char style;
  uint64_t old_line, new_line;
  const char *text;
};
struct DiffPage {
  uint64_t start,total,additions,deletions,hunks,before;
  uint64_t previous,next;  // 區塊位置加一，零為無。
  bool filters;
  unsigned notice;
  size_t count, selected, mark;
  const char *version;
  struct DiffLine lines[DIFF_LINES];
};
struct GitSnapshot {
  char root[PATH_MAX], *label, *branch, *commit, *upstream;
  uint64_t counts[COUNTS], omitted, flags, ahead, behind;
  size_t count;
  struct GitRow rows[MAX_ROWS];
};
struct CommitRow { char *id, *date, *author, *subject; };
struct GitHistory {
  char root[PATH_MAX], *label;
  bool more;
  size_t count;
  struct CommitRow rows[MAX_ROWS];
};
struct CommitChanges {
  uint64_t total;
  size_t count;
  struct GitRow rows[MAX_ROWS];
};
static struct {
  char query[PATH_MAX], *wire, *history_wire, *list_wire;
  struct GitSnapshot *snapshot;
  struct GitHistory *history;
  struct CommitChanges *detail;
  struct DiffPage *diff;
  struct ScrollBarInput scroll;
  pid_t worker;
  size_t used, capacity, first, selected, history_first;
  enum GitState state;
  enum GitPage page, diff_origin;
  enum DiffScope diff_scope;
  size_t file_selected, diff_list_first;
  int context_index;
  uint64_t diff_start,diff_jump;
  char diff_anchor[65];
  bool queued, complete;
} git;
static int channel = -1;
static const char *const context_values[]={"0","3","10"};

static void release_wire(void) {
  free(git.wire);
  git.wire = NULL;
  git.used = git.capacity = git.first = 0;
  git.scroll = (struct ScrollBarInput){0};
}
static void release_diff(void) {
  release_wire();
  free(git.diff);
  git.diff = NULL;
}
static void release_response(void) {
  release_diff();
  free(git.list_wire);
  git.list_wire = NULL;
  free(git.snapshot);
  free(git.detail);
  git.snapshot = NULL;
  git.detail = NULL;
  git.file_selected = 0;
}
static void release_history(void) {
  free(git.history_wire);
  free(git.history);
  git.history_wire = NULL;
  git.history = NULL;
  git.selected = git.history_first = 0;
}
static const struct CommitRow *selected_commit(void) {
  return git.history && git.selected < git.history->count ? &git.history->rows[git.selected] : NULL;
}
static size_t file_count(void) {
  return git.detail ? git.detail->count : git.snapshot ? git.snapshot->count : 0;
}
static const struct GitRow *selected_file(void) {
  if (git.file_selected >= file_count()) return NULL;
  return git.detail ? &git.detail->rows[git.file_selected] : &git.snapshot->rows[git.file_selected];
}
static bool diff_selectable(void) {
  const struct GitRow *row = selected_file();
  if (!row) return false;
  size_t n = strlen(row->path_hex);
  // Git 狀態以斜線結尾的未追蹤項目是彙整的目錄。
  return n >= 2 && strcmp(row->path_hex+n-2,"2f");
}
static bool diff_switchable(void) {
  const struct GitRow *row = selected_file();
  return git.diff_origin == WORKTREE && row && row->status[2]!='!' &&
         row->status[0]!='.' && row->status[1]!='.';
}
static void stop_reader(void) {
  if (channel >= 0) close(channel);
  channel = -1;
}
static void cancel(void) {
  stop_reader();
  if (git.worker > 0) kill(git.worker,SIGTERM);
  git.complete = false;
}
static void launch(void) {
  const struct CommitRow *commit = (git.page==COMMIT || (git.page==DIFF && git.diff_scope==DIFF_COMMIT))
      ? selected_commit() : NULL;
  char number[32];
  char *args[15] = {"agenticos",
                   commit ? "--git-commit-ui" : git.page==HISTORY ? "--git-history-ui" : "--git-status-ui",
                   commit ? git.history->root : git.query,commit ? commit->id : NULL};
  if (git.page==DIFF) {
    static const char *const scopes[] = {"staged","unstaged","untracked","commit"};
    const struct GitRow *file = selected_file();
    args[1]="--git-diff-ui";
    args[2]=commit ? git.history->root : git.snapshot->root;
    args[3]=(char *)scopes[git.diff_scope];
    args[4]=file->path_hex;
    size_t n=5;
    args[n++]="--context";
    args[n++]=(char *)context_values[git.context_index];
    if (commit) { args[n++]="--commit"; args[n++]=commit->id; }
    if ((commit || git.diff_scope==DIFF_STAGED) && *file->original_hex) {
      args[n++]="--from";
      args[n++]=file->original_hex;
    }
    if (*git.diff_anchor) {
      snprintf(number,sizeof number,"%" PRIu64,git.diff_start);
      args[n++]="--page";
      args[n++]=number;
      args[n++]=git.diff_anchor;
    }
    args[n]=NULL;
  }
  git.queued = false;
  git.worker = desktop_start_helper("/opt/agenticos/agenticos",args,&channel,false);
  if (git.worker > 0) {
    shutdown(channel,SHUT_WR);
    if (fcntl(channel,F_SETFL,O_NONBLOCK) == 0) return;
    cancel();
  }
  git.state = ERROR;
}
static void refresh(void) {
  if (!*git.query) return;
  cancel();
  if (git.page==DIFF) release_diff();
  else {
    release_response();
    if (git.page!=COMMIT) release_history();
  }
  git.state = LOADING;
  git.queued = git.worker > 0;
  if (!git.queued) launch();
  desktop_invalidate();
}
void git_view_open(const char *path) {
  if (path[0] != '/' || strlen(path) >= sizeof git.query) return;
  bool same = window_get(WIN_GIT_STATUS)->open && !strcmp(path,git.query);
  window_open(WIN_GIT_STATUS);
  if (same && git.state == LOADING && git.page==WORKTREE) return;
  git.page = WORKTREE;
  strcpy(git.query,path);
  refresh();
}
void git_view_close(void) {
  git.queued = false;
  git.state = IDLE;
  git.page = WORKTREE;
  git.query[0] = 0;
  cancel();
  release_response();
  release_history();
}
int git_view_fd(void) { return channel; }
bool git_view_reaping(void) { return channel < 0 && git.worker > 0; }

static bool parse_file_row(char *row,struct GitRow *out) {
  char *status = strsep(&row,"\t"), *hex = strsep(&row,"\t"), *old = strsep(&row,"\t");
  char *label = strsep(&row,"\t"), decoded[PATH_MAX];
  if (!hex || !old || !label || !*label || !row || strchr(row,'\t') ||
      !file_wire_decode_path(hex,decoded,sizeof decoded) ||
      (*old && !file_wire_decode_path(old,decoded,sizeof decoded)) || (!!*old != !!*row)) return false;
  *out = (struct GitRow){status,label,row,hex,old};
  return true;
}
static bool parse_status(char *lines) {
  char *header = strsep(&lines,"\n");
  uint64_t info[COUNTS+4];
  if (strncmp(header,"v2\t",3) || !file_wire_numbers(header+3,info,COUNTS+4) || info[COUNTS+1] > 15)
    return false;
  char *root = strsep(&lines,"\n"), *refs = strsep(&lines,"\n");
  char *hex = strsep(&root,"\t"), *branch = strsep(&refs,"\t"), *commit = strsep(&refs,"\t");
  if (!hex || !root || strchr(root,'\t') || !branch || !commit || !refs || strchr(refs,'\t'))
    return false;
  struct GitSnapshot *s = calloc(1,sizeof *s);
  if (!s) return false;
  git.snapshot = s;
  if (!file_wire_decode_path(hex,s->root,sizeof s->root) || s->root[0] != '/') return false;
  s->label = root;
  s->branch = branch;
  s->commit = commit;
  s->upstream = refs;
  memcpy(s->counts,info,sizeof s->counts);
  s->omitted = info[COUNTS];
  s->flags = info[COUNTS+1];
  s->ahead = info[COUNTS+2];
  s->behind = info[COUNTS+3];
  while (lines && *lines) {
    struct GitRow row;
    if (s->count == MAX_ROWS || !parse_file_row(strsep(&lines,"\n"),&row) ||
        strlen(row.status) != 3 || !strchr(".!",row.status[2]) ||
        !strchr(".MADRCUT",row.status[0]) || !strchr(".MADRCUT?",row.status[1])) return false;
    s->rows[s->count++] = row;
  }
  return true;
}

static bool parse_history(char *lines) {
  char *header=strsep(&lines,"\n");
  if (strcmp(header,"g1\t0") && strcmp(header,"g1\t1")) return false;
  char *label=strsep(&lines,"\n"), *hex=strsep(&label,"\t");
  if (!hex || !label || strchr(label,'\t')) return false;
  struct GitHistory *history=calloc(1,sizeof *history);
  if (!history) return false;
  git.history=history;
  if (!file_wire_decode_path(hex,history->root,sizeof history->root) || history->root[0]!='/') return false;
  history->label=label;
  history->more=header[3]=='1';
  while (lines && *lines) {
    char *subject=strsep(&lines,"\n");
    char *id=strsep(&subject,"\t"), *date=strsep(&subject,"\t"), *author=strsep(&subject,"\t");
    size_t size=strlen(id);
    if (history->count==MAX_ROWS || (size!=40 && size!=64) || strspn(id,"0123456789abcdefABCDEF")!=size ||
        !date || !author || !subject || strchr(subject,'\t')) return false;
    history->rows[history->count++]=(struct CommitRow){id,date,author,subject};
  }
  return true;
}

static bool parse_commit(char *lines) {
  const struct CommitRow *commit = selected_commit();
  char *header = strsep(&lines,"\n");
  char *version = strsep(&header,"\t"), *id = strsep(&header,"\t");
  uint64_t total;
  if (!commit || strcmp(version,"d2") || !id || strcasecmp(id,commit->id) ||
      !header || !file_wire_numbers(header,&total,1)) return false;
  struct CommitChanges *detail = calloc(1,sizeof *detail);
  if (!detail) return false;
  git.detail = detail;
  detail->total = total;
  while (lines && *lines) {
    struct GitRow row;
    if (detail->count==MAX_ROWS || !parse_file_row(strsep(&lines,"\n"),&row) ||
        strlen(row.status)!=1 || !strchr("ADMTRC",*row.status) ||
        (!!*row.original != (*row.status=='R' || *row.status=='C'))) return false;
    detail->rows[detail->count++] = row;
  }
  return detail->count == (total < MAX_ROWS ? total : MAX_ROWS);
}

static bool parse_diff(char *lines) {
  char *header = strsep(&lines,"\n");
  char *protocol = strsep(&header,"\t"), *hash = strsep(&header,"\t");
  char *version = header ? strrchr(header,'\t') : NULL;
  if (!version) return false;
  *version++=0;
  uint64_t values[9];
  if (strcmp(protocol,"p3") || !hash || strlen(hash)!=64 || strspn(hash,"0123456789abcdef")!=64 ||
      !file_wire_numbers(header,values,9) || values[0]!=git.diff_start || values[0]>values[1] || values[2]>1 ||
      strlen(version)>=160 || strspn(version,"0123456789abcdef:")!=strlen(version) ||
      (*git.diff_anchor && strcmp(git.diff_anchor,hash))) return false;
  if (values[1]>4*1024*1024 || values[3]>values[1] || values[4]>values[1]-values[3] ||
      values[5]>values[1] || values[6]>values[5] || values[7]>values[0] ||
      (!!values[6]!=!!values[7]) || values[8]>values[1] ||
      (values[8] && values[8]<=values[0]+DIFF_LINES)) return false;
  struct DiffPage *page = calloc(1,sizeof *page);
  if (!page) return false;
  git.diff=page;
  page->start=values[0];
  page->total=values[1];
  page->filters=values[2]!=0;
  page->version=version;
  page->additions=values[3];
  page->deletions=values[4];
  page->hunks=values[5];
  page->before=values[6];
  page->previous=values[7];
  page->next=values[8];
  uint64_t seen=page->before;
  size_t first_number=DIFF_LINES, first_addition=DIFF_LINES;
  while (lines && *lines) {
    char *row=strsep(&lines,"\n");
    char *style=strsep(&row,"\t"), *text=row ? strrchr(row,'\t') : NULL;
    uint64_t positions[2];
    if (page->count==DIFF_LINES || strlen(style)!=1 || !strchr("h+- =",*style) || !text) return false;
    *text++=0;
    if (!file_wire_numbers(row,positions,2)) return false;
    if (*style=='h') ++seen;
    size_t index=page->count++;
    page->lines[index]=(struct DiffLine){*style,positions[0],positions[1],text};
    if (positions[1] && first_number==DIFF_LINES) first_number=index;
    if (positions[1] && *style=='+' && first_addition==DIFF_LINES) first_addition=index;
  }
  size_t expected=page->total-page->start < DIFF_LINES ? page->total-page->start : DIFF_LINES;
  if (page->count!=expected || seen>page->hunks || (seen<page->hunks)!=!!page->next) return false;
  page->selected=first_addition<page->count ? first_addition : first_number<page->count ? first_number : 0;
  if (git.diff_jump) {
    if (git.diff_jump<=page->start || git.diff_jump>page->start+page->count) return false;
    page->selected=git.diff_jump-page->start-1;
    if (page->lines[page->selected].style!='h') return false;
    git.first=page->selected;
    git.diff_jump=0;
  }
  page->mark=page->selected;
  memcpy(git.diff_anchor,hash,sizeof git.diff_anchor);
  return true;
}
static bool take_snapshot(void) {
  if (!git.used || git.wire[git.used-1] != '\n' || memchr(git.wire,0,git.used)) return false;
  git.wire[git.used] = 0;
  if (git.page==DIFF) return parse_diff(git.wire);
  if (git.page==COMMIT) return parse_commit(git.wire);
  if (git.page==WORKTREE) return parse_status(git.wire);
  if (!parse_history(git.wire)) return false;
  git.history_wire = git.wire;
  git.wire = NULL;
  git.used = git.capacity = 0;
  return true;
}

static void receive(void) {
  char chunk[8192];
  for (unsigned part = 0; part < 4 && channel >= 0; ++part) {
    ssize_t n = read(channel,chunk,sizeof chunk);
    if (n > 0) {
      size_t end = git.used+(size_t)n;
      if (end > MAX_RESPONSE) { cancel(); return; }
      if (end+1 > git.capacity) {
        size_t cap = git.capacity ? git.capacity*2 : sizeof chunk+1;
        if (cap < end+1) cap = end+1;
        if (cap > MAX_RESPONSE+1) cap = MAX_RESPONSE+1;
        char *wire = realloc(git.wire,cap);
        if (!wire) { cancel(); return; }
        git.wire = wire;
        git.capacity = cap;
      }
      memcpy(git.wire+git.used,chunk,(size_t)n);
      git.used = end;
    } else if (!n) {
      git.complete = true;
      stop_reader();
    } else if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return;
    else cancel();
  }
}
void git_view_poll(void) {
  if (git.worker <= 0) return;
  receive();
  if (channel >= 0) return;
  int status;
  pid_t ended = waitpid(git.worker,&status,WNOHANG);
  if (!ended || (ended < 0 && errno == EINTR)) return;
  git.worker = 0;
  if (git.queued) launch();
  else if (git.state == LOADING) {
    if (ended > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0 && git.complete && take_snapshot())
      git.state = READY;
    else {
      if (git.page==DIFF) release_diff();
      else release_response();
      if (git.page==HISTORY) release_history();
      git.state = ERROR;
    }
  }
  if (window_content_visible(WIN_GIT_STATUS)) desktop_invalidate();
}

static struct ControlRect refresh_button(int w) { return (struct ControlRect){w-56,14,36,30}; }
static struct ControlRect root_button(int w) { return (struct ControlRect){w-98,14,36,30}; }
static struct ControlRect history_button(int w) { return (struct ControlRect){w-140,14,36,30}; }
static struct ControlRect copy_button(int w) { return (struct ControlRect){w-182,14,36,30}; }
static struct ControlRect commit_button(int w) { return (struct ControlRect){w-224,14,36,30}; }
static struct ControlRect back_button(void) { return (struct ControlRect){20,14,36,30}; }
static struct ListView rows(int w,int h) {
  if (git.page==DIFF) return list_view((struct ControlRect){12,DIFF_Y,w-44,h-DIFF_Y-40},DIFF_ROW);
  if (git.page!=WORKTREE) return list_view((struct ControlRect){12,HISTORY_Y,w-44,h-HISTORY_Y-36},ROW);
  const struct GitSnapshot *s = git.snapshot;
  int footer = s && s->omitted && (s->flags & FILTERS) ? 60 : 36;
  return list_view((struct ControlRect){12,LIST_Y,w-44,h-LIST_Y-footer},ROW);
}
static struct ScrollBar bar(int w,int h) {
  struct ListView list = rows(w,h);
  size_t count = git.page==DIFF ? (git.diff ? git.diff->count : 0) :
      git.page==HISTORY ? (git.history ? git.history->count : 0) : file_count();
  return scroll_bar((struct ControlRect){w-32,list.area.y,20,list.area.h},count,(size_t)list.rows,git.first);
}
static void summary(const struct GitSnapshot *s,int w) {
  const unsigned captions[] = {T_git_staged,T_git_unstaged,T_git_untracked,T_git_conflicts};
  int pitch = (w-18)/COUNTS;
  for (unsigned i = 0; i < COUNTS; ++i) {
    int x = 12+(int)i*pitch;
    control_card(x,100,pitch-6,54);
    row_label(x+4,104,pitch-14,20,tr(captions[i]),DIM,1,true);
    char number[32];
    snprintf(number,sizeof number,"%" PRIu64,s->counts[i]);
    row_label(x+4,125,pitch-14,24,number,INK,1,true);
  }
}
static const char *change_status(char code) {
  switch (code) {
  case 'A': return tr(T_git_added);
  case 'M': return tr(T_git_modified);
  case 'D': return tr(T_git_deleted);
  case 'R': return tr(T_git_renamed);
  case 'C': return tr(T_git_copied);
  case 'T': return tr(T_git_type_changed);
  case 'U': return tr(T_git_conflicts);
  case '?': return tr(T_git_untracked);
  default: return "—";
  }
}
static void draw_history(int w,int h) {
  const struct GitHistory *history=git.history;
  control_icon_action(root_button(w),IC_FOLDER,T_git_open_root,false);
  if (history->count) {
    control_icon_action(copy_button(w),IC_COPY,T_git_copy_commit,false);
    control_icon_action(commit_button(w),IC_FORWARD,T_git_commit_changes,false);
  }
  row_label(24,15,w-255,26,tr(T_git_history),INK,1,false);
  row_label(24,44,w-48,24,history->label,DIM,1,false);
  struct ListView list=rows(w,h);
  struct ScrollBar scroll=bar(w,h);
  if (git.first>scroll.last) git.first=scroll.last;
  for (int i=0; i<list.rows && git.first+(size_t)i<history->count; ++i) {
    size_t index=git.first+(size_t)i;
    const struct CommitRow *row=&history->rows[index];
    struct ControlRect r=list_view_row(list,i);
    list_view_row_draw(r,index==git.selected,(i&1)!=0);
    row_label(r.x+8,r.y+1,r.w-16,21,*row->subject ? row->subject : tr(T_git_history_no_subject),INK,1,false);
    char details[768];
    snprintf(details,sizeof details,"%.12s  ·  %s  ·  %s",row->id,row->date,row->author);
    row_label(r.x+8,r.y+21,r.w-16,18,details,DIM,1,false);
  }
  scroll_bar_draw(scroll,&git.scroll);
  if (!history->count) row_label(20,HISTORY_Y,w-40,36,tr(T_git_unborn),DIM,1,false);
  if (history->more) {
    char message[128];
    snprintf(message,sizeof message,tr(T_git_history_more),(unsigned long long)history->count);
    row_label(18,h-32,w-36,24,message,DIM,1,false);
  }
}
static bool diff_has_target(void) {
  return git.diff && *git.diff->version && git.diff->selected<git.diff->count &&
         git.diff->lines[git.diff->selected].new_line>0 &&
         git.diff->lines[git.diff->selected].new_line<=65537;
}
static void diff_open_line(void) {
  if (!diff_has_target()) return;
  const struct GitRow *file=selected_file();
  const char *root=git.diff_origin==COMMIT ? git.history->root : git.snapshot->root;
  char path[PATH_MAX];
  size_t size=strlen(root);
  if (!file || size>=sizeof path-1) return;
  memcpy(path,root,size);
  if (path[size-1]!='/') path[size++]='/';
  if (!file_wire_decode_path(file->path_hex,path+size,sizeof path-size)) return;
  git.diff->notice=text_editor_open_version(path,(unsigned)git.diff->lines[git.diff->selected].new_line,
                                             git.diff->version) ? 0 : T_files_diff_open_busy;
  desktop_invalidate();
}
static struct ControlRect diff_copy_button(int w) {
  return diff_switchable() ? copy_button(w) : history_button(w);
}
static void select_diff_line(size_t line,bool extend) {
  git.diff->selected=line;
  if (!extend) git.diff->mark=line;
  git.diff->notice=0;
}
static void diff_range(size_t *first,size_t *last) {
  size_t a=git.diff->mark, b=git.diff->selected;
  *first=a<b ? a : b;
  *last=a<b ? b : a;
}
static struct ControlRect hunk_button(int w,int direction) {
  return (struct ControlRect){w-(direction<0 ? 98 : 56),77,36,30};
}

static uint64_t hunk_target(int direction) {
  const struct DiffPage *page=git.diff;
  if (!page || !page->count) return 0;
  for (int i=(int)page->selected+direction;i>=0 && i<(int)page->count;i+=direction)
    if (page->lines[i].style=='h') return page->start+(size_t)i+1;
  return direction<0 ? page->previous : page->next;
}

static void jump_hunk(int direction,int w,int h) {
  uint64_t target=hunk_target(direction);
  if (!target) return;
  uint64_t start=((target-1)/DIFF_LINES)*DIFF_LINES;
  if (start!=git.diff_start) {
    git.diff_start=start;
    git.diff_jump=target;
    refresh();
    return;
  }
  select_diff_line(target-start-1,false);
  size_t last=bar(w,h).last;
  git.first=git.diff->selected<last ? git.diff->selected : last;
  scroll_bar_show(&git.scroll,hal.millis());
  desktop_invalidate();
}

static void diff_summary(int w,int x) {
  const struct DiffPage *page=git.diff;
  char text[96];
  uint64_t current=page->before;
  for (size_t i=0;i<=page->selected;++i) current+=page->lines[i].style=='h';
  if (page->hunks) {
    int width=w-106-x;
    snprintf(text,sizeof text,"%s  %" PRIu64 " / %" PRIu64,tr(T_git_hunk),current,page->hunks);
    if (text_width_pixels(text,14)>width)
      snprintf(text,sizeof text,"%" PRIu64 "/%" PRIu64,current,page->hunks);
    control_fit_caption((struct ControlRect){x,77,width,30},text,DIM,14,false);
    for (int step=-1;step<=1;step+=2) {
      struct ControlRect b=hunk_button(w,step);
      enum Icon icon=step<0 ? IC_UP : IC_DOWN;
      if (hunk_target(step)) control_icon_action(b,icon,step<0 ? T_git_hunk_previous : T_git_hunk_next,false);
      else control_draw_icon(b,icon,false,false);
    }
  }
}

static struct ControlRect context_bar(int w) {
  return (struct ControlRect){diff_copy_button(w).x-122,14,114,30};
}
static void draw_context(int w,unsigned scope) {
  const unsigned labels[]={T_git_diff_context_0,T_git_diff_context_3,T_git_diff_context_10};
  const unsigned hints[]={T_git_diff_context_none,T_git_diff_context_default,T_git_diff_context_more};
  struct ControlRect bar=context_bar(w);
  int width=bar.x-72;
  int label=text_width_pixels(tr(T_git_diff_context),14);
  if (width>=text_width_pixels(tr(scope),16)+label+16) {
    control_fit_caption((struct ControlRect){bar.x-8-label,14,label,30},tr(T_git_diff_context),DIM,14,true);
    width-=label+16;
  }
  control_ellipsis((struct ControlRect){64,15,width,26},tr(scope),INK,16);
  control_segments(bar,labels,3,git.context_index);
  for (int i=0;i<3;++i) control_hint(control_segment(bar,i,3),hints[i]);
}
static void draw_diff(int w,int h) {
  const struct GitRow *file = selected_file();
  if (!file) return;
  control_icon_action(back_button(),IC_BACK,T_git_paths,false);
  if (diff_switchable()) control_icon_action(history_button(w),IC_BRANCH,T_git_diff_switch,false);
  const unsigned scope_titles[] = {T_git_staged,T_git_unstaged,T_git_untracked,T_git_diff_commit};
  const struct ControlRect copy=diff_copy_button(w);
  draw_context(w,scope_titles[git.diff_scope]);
  int right=w-24;
  if (git.diff && (git.diff->additions || git.diff->deletions)) {
    for (int side=0;side<2;++side) {
      char amount[24];
      snprintf(amount,sizeof amount,"%c%" PRIu64,side ? '+' : '-',side ? git.diff->additions : git.diff->deletions);
      int width=text_width_pixels(amount,14)+16;
      right-=width;
      rounded(right,47,width,22,7,side ? TINT : ROW_SURFACE);
      row_label_pixels(right,47,width,22,amount,side ? ACCENT : DANGER_INK,14,true);
      right-=6;
    }
  }
  control_ellipsis((struct ControlRect){24,45,right-24,26},file->path,DIM,15);
  if (!git.diff || !git.diff->count) {
    unsigned id = git.diff ? T_git_diff_empty : git.state==LOADING ? T_git_diff_loading : T_git_diff_failed;
    if (git.state==LOADING) linux_activity(24,DIFF_Y+8,ACCENT);
    row_label(git.state==LOADING ? 54 : 24,DIFF_Y,w-76,36,tr(id),DIM,1,false);
    return;
  }
  control_icon_action(copy,IC_COPY,T_git_diff_copy,false);
  if (diff_has_target()) control_icon_action(root_button(w),IC_LOCATE_FILE,T_git_diff_open_line,false);
  else control_draw_icon(root_button(w),IC_LOCATE_FILE,false,false);
  struct ListView list = rows(w,h);
  struct ScrollBar scroll = bar(w,h);
  if (git.first > scroll.last) git.first=scroll.last;
  int gutter=text_width("0000000")+10;
  size_t first,last;
  diff_range(&first,&last);
  diff_summary(w,list.area.x+9+2*gutter);
  row_label(list.area.x+7,77,gutter,30,tr(T_git_diff_old_line),DIM,1,true);
  row_label(list.area.x+7+gutter,77,gutter,30,tr(T_git_diff_new_line),DIM,1,true);
  for (int i=0;i<list.rows && git.first+(size_t)i<git.diff->count;++i) {
    size_t index=git.first+(size_t)i;
    struct ControlRect r = list_view_row(list,i);
    const struct DiffLine *line=&git.diff->lines[index];
    char style=line->style;
    bool change=style=='+' || style=='-';
    list_view_row_draw(r,index>=first && index<=last,(i&1)!=0);
    if (first!=last && index==git.diff->selected) rect(r.x+r.w-5,r.y+4,3,r.h-8,ACCENT);
    if (change) rect(r.x+1,r.y+2,3,r.h-4,style=='+' ? ACCENT : DANGER_INK);
    const uint64_t positions[] = {line->old_line,line->new_line};
    for (unsigned side=0;side<2;++side) if (positions[side]) {
      char number[24];
      snprintf(number,sizeof number,"%" PRIu64,positions[side]);
      row_label(r.x+7+(int)side*gutter,r.y,gutter,r.h,number,DIM,1,true);
    }
    row_label(r.x+9+2*gutter,r.y,r.w-17-2*gutter,r.h,line->text,
              style=='h' ? ACCENT : style=='=' ? DIM : INK,1,false);
  }
  scroll_bar_draw(scroll,&git.scroll);
  const struct ControlRect prev = {w-98,h-34,36,28}, next = {w-56,h-34,36,28};
  if (git.diff->start) control_icon_action(prev,IC_BACK,T_git_diff_previous,false);
  if (git.diff->start+git.diff->count<git.diff->total) control_icon_action(next,IC_FORWARD,T_git_diff_next,false);
  char footer[96];
  snprintf(footer,sizeof footer,"%" PRIu64 "–%" PRIu64 " / %" PRIu64,git.diff->start+1,
           git.diff->start+git.diff->count,git.diff->total);
  row_label(24,h-34,151,28,footer,DIM,1,false);
  if (git.diff->notice || git.diff->filters) {
    unsigned msg=git.diff->notice ? git.diff->notice : T_git_filters;
    control_ellipsis((struct ControlRect){178,h-34,w-290,28},tr(msg),
                     (msg==T_git_diff_copy_limit || msg==T_git_diff_copy_failed) ? DANGER_INK : DIM,14);
  } else if (first!=last) {
    char count[64];
    snprintf(count,sizeof count,"%s  %zu",tr(T_git_diff_selection),last-first+1);
    control_ellipsis((struct ControlRect){178,h-34,w-290,28},count,ACCENT,14);
  }
}

static void draw_path(const struct GitRow *row,struct ControlRect rect,int status_x) {
  if (*row->original) {
    row_label(20,rect.y+2,status_x-28,20,row->path,INK,1,false);
    row_label(20,rect.y+20,status_x-28,18,row->original,DIM,1,false);
  } else row_label(20,rect.y,status_x-28,rect.h,row->path,INK,1,false);
}
static void draw_commit(int w,int h) {
  const struct CommitRow *commit = selected_commit();
  if (!commit) return;
  control_icon_action(back_button(),IC_BACK,T_git_history,false);
  control_icon_action(copy_button(w),IC_COPY,T_git_copy_commit,false);
  if (diff_selectable()) control_icon_action(commit_button(w),IC_CODE,T_git_diff,false);
  row_label(64,15,w-254,26,*commit->subject ? commit->subject : tr(T_git_history_no_subject),INK,1,false);
  char metadata[768];
  snprintf(metadata,sizeof metadata,"%.12s  ·  %s  ·  %s",commit->id,commit->date,commit->author);
  row_label(24,44,w-48,24,metadata,DIM,1,false);
  const struct CommitChanges *detail = git.detail;
  if (!detail) {
    bool loading = git.state==LOADING;
    if (loading) linux_activity(24,HISTORY_Y+6,ACCENT);
    row_label(loading ? 54 : 24,HISTORY_Y,w-64,34,
              tr(loading ? T_git_commit_loading : T_git_commit_failed),DIM,1,false);
    return;
  }
  if (!detail->count) {
    row_label(24,HISTORY_Y,w-48,34,tr(T_git_commit_empty),DIM,1,false);
    return;
  }
  int status_x = w-STATUS_WIDTH-36;
  row_label(20,79,status_x-28,22,tr(T_git_paths),DIM,1,false);
  row_label(status_x,79,STATUS_WIDTH,22,tr(T_git_change),DIM,1,true);
  rect(12,100,w-24,1,LINE);
  struct ListView list = rows(w,h);
  struct ScrollBar scroll = bar(w,h);
  if (git.first>scroll.last) git.first=scroll.last;
  for (int i=0;i<list.rows && git.first+(size_t)i<detail->count;++i) {
    const struct GitRow *row = &detail->rows[git.first+(size_t)i];
    struct ControlRect r = list_view_row(list,i);
    list_view_row_draw(r,git.first+(size_t)i==git.file_selected,(i&1)!=0);
    draw_path(row,r,status_x);
    row_label(status_x,r.y,STATUS_WIDTH,r.h,change_status(*row->status),ACCENT,1,true);
  }
  scroll_bar_draw(scroll,&git.scroll);
  if (detail->total>detail->count) {
    snprintf(metadata,sizeof metadata,tr(T_git_omitted),(unsigned long long)(detail->total-detail->count));
    row_label(18,h-32,w-36,24,metadata,DIM,1,false);
  }
}
void git_view_draw(int w,int h) {
  if (git.state == IDLE) return;
  struct GitSnapshot *s = git.snapshot;
  control_card(12,10,w-24,git.page==DIFF ? 64 : 78);
  if (git.state != LOADING && *git.query)
    control_icon_action(refresh_button(w),IC_RELOAD,T_hardware_refresh,false);
  if (git.page==DIFF) { draw_diff(w,h); return; }
  if (git.page==COMMIT) { draw_commit(w,h); return; }
  if (*git.query)
    control_icon_action(history_button(w),git.page==HISTORY ? IC_BRANCH : IC_TIME,
                        git.page==HISTORY ? T_git_status : T_git_history,git.page==HISTORY);
  if (git.history) { draw_history(w,h); return; }
  if (!s) {
    bool loading = git.state == LOADING;
    if (loading) linux_activity(24,19,ACCENT);
    unsigned message=git.page==HISTORY ? (loading ? T_git_history_loading : T_git_history_failed) :
                                       (loading ? T_git_loading : T_git_failed);
    row_label(loading ? 54 : 24,16,w-210,30,tr(message),INK,1,false);
    return;
  }
  control_icon_action(root_button(w),IC_FOLDER,T_git_open_root,false);
  if (diff_selectable()) control_icon_action(copy_button(w),IC_CODE,T_git_diff,false);
  const char *branch = s->flags & DETACHED ? tr(T_git_detached) : s->branch;
  char headline[704];
  const char *detail = *s->commit ? s->commit : s->flags & UNBORN ? tr(T_git_unborn) : "";
  snprintf(headline,sizeof headline,"%s%s%s",branch,*detail ? "  ·  " : "",detail);
  row_label(24,15,w-214,26,headline,INK,1,false);
  row_label(24,44,w-48,19,s->label,DIM,1,false);
  if (*s->upstream) {
    if (s->flags & SYNC)
      snprintf(headline,sizeof headline,"%s  ↑%" PRIu64 "  ↓%" PRIu64,s->upstream,s->ahead,s->behind);
    else snprintf(headline,sizeof headline,"%s",s->upstream);
    row_label(24,63,w-48,19,headline,DIM,1,false);
  }
  summary(s,w);
  int index = w-2*STATUS_WIDTH-32, worktree = index+STATUS_WIDTH;
  row_label(20,163,index-24,31,tr(T_git_paths),DIM,1,false);
  row_label(index,163,STATUS_WIDTH,31,tr(T_git_index),DIM,1,true);
  row_label(worktree,163,STATUS_WIDTH,31,tr(T_git_worktree),DIM,1,true);
  rect(12,194,w-24,1,LINE);
  struct ListView list = rows(w,h);
  struct ScrollBar scroll = bar(w,h);
  if (git.first > scroll.last) git.first = scroll.last;
  for (int i = 0; i < list.rows && git.first+(size_t)i < s->count; ++i) {
    const struct GitRow *row = &s->rows[git.first+(size_t)i];
    struct ControlRect r = list_view_row(list,i);
    list_view_row_draw(r,git.first+(size_t)i==git.file_selected,(i&1)!=0);
    draw_path(row,r,index);
    char ix = row->status[0], wt = row->status[2]=='!' ? 'U' : row->status[1];
    row_label(index,r.y,STATUS_WIDTH,r.h,change_status(ix),ix=='.' ? DIM : ACCENT,1,true);
    row_label(worktree,r.y,STATUS_WIDTH,r.h,change_status(wt),wt=='.' ? DIM : ACCENT,1,true);
  }
  scroll_bar_draw(scroll,&git.scroll);
  if (!s->count) row_label(20,LIST_Y,w-40,36,tr(T_git_clean),DIM,1,false);
  int foot = h-32;
  if (s->omitted) {
    snprintf(headline,sizeof headline,tr(T_git_omitted),(unsigned long long)s->omitted);
    row_label(18,foot,w-36,24,headline,DIM,1,false);
    foot -= 24;
  }
  if (s->flags & FILTERS)
    row_label(18,foot,w-36,24,tr(T_git_filters),DIM,1,false);
}
static void reset_diff_position(void) {
  git.diff_start=git.diff_jump=0;
  git.diff_anchor[0]=0;
}
static void enter_diff(bool staged) {
  if ((git.page!=WORKTREE && git.page!=COMMIT) || !diff_selectable()) return;
  const struct GitRow *row = selected_file();
  git.diff_origin=git.page;
  git.context_index=1;
  if (git.page==COMMIT) git.diff_scope=DIFF_COMMIT;
  else if (row->status[1]=='?') git.diff_scope=DIFF_UNTRACKED;
  else if (row->status[2]=='!' || row->status[0]=='.') git.diff_scope=DIFF_UNSTAGED;
  else git.diff_scope=staged || row->status[1]=='.' ? DIFF_STAGED : DIFF_UNSTAGED;
  git.diff_list_first=git.first;
  git.list_wire=git.wire;
  git.wire=NULL;
  reset_diff_position();
  git.page=DIFF;
  refresh();
}
static void back_from_diff(void) {
  git.queued=false;
  cancel();
  release_diff();
  git.wire=git.list_wire;
  git.list_wire=NULL;
  git.first=git.diff_list_first;
  git.page=git.diff_origin;
  git.state=READY;
  desktop_invalidate();
}
static void switch_diff(void) {
  if (!diff_switchable()) return;
  git.diff_scope=git.diff_scope==DIFF_STAGED ? DIFF_UNSTAGED : DIFF_STAGED;
  reset_diff_position();
  refresh();
}
static void next_diff(int direction) {
  if (!git.diff) return;
  uint64_t offset = git.diff->start;
  if (direction<0 && offset>=DIFF_LINES) git.diff_start=offset-DIFF_LINES;
  else if (direction>0 && offset+git.diff->count<git.diff->total) git.diff_start=offset+git.diff->count;
  else return;
  refresh();
}
static void enter_commit(void) {
  if (git.page!=HISTORY || !selected_commit()) return;
  git.history_first = git.first;
  git.page = COMMIT;
  refresh();
}
static void back_to_history(void) {
  git.queued = false;
  cancel();
  release_response();
  git.first = git.history_first;
  git.page = HISTORY;
  git.state = READY;
  desktop_invalidate();
}
static void toggle_history(void) {
  if (git.page==DIFF) { back_from_diff(); return; }
  if (git.page==COMMIT) { back_to_history(); return; }
  git.page=git.page==HISTORY ? WORKTREE : HISTORY;
  refresh();
}
bool git_view_select_page(void) {
  if (git.page!=DIFF || !git.diff || !git.diff->count) return false;
  git.diff->mark=0;
  return git_view_key(KEY_END,true,true);
}
bool git_view_copy(void) {
  if (git.page!=DIFF) {
    const struct CommitRow *commit=selected_commit();
    return commit && clipboard_copy(commit->id);
  }
  if (!git.diff || !git.diff->count) return false;
  size_t first,last,used=0;
  diff_range(&first,&last);
  char text[CLIPBOARD_CAPACITY];
  // 保留差異前綴，整段超出剪貼簿容量時不覆蓋原有內容。
  for (size_t i=first;i<=last;++i) {
    const char *line=git.diff->lines[i].text;
    size_t n=strlen(line);
    if (n+(i!=first)>=sizeof text-used) {
      git.diff->notice=T_git_diff_copy_limit;
      desktop_invalidate();
      return true;
    }
    if (i!=first) text[used++]='\n';
    memcpy(text+used,line,n);
    used+=n;
  }
  text[used]=0;
  git.diff->notice=clipboard_copy(text) ? T_files_diff_copied : T_git_diff_copy_failed;
  desktop_invalidate();
  return true;
}
void git_view_tap(int x,int y,int w,int h,bool extend) {
  if (git.page==DIFF) {
    const struct ControlRect prev={w-98,h-34,36,28}, next={w-56,h-34,36,28};
    if (control_contains(back_button(),x,y)) back_from_diff();
    else if (control_contains(context_bar(w),x,y)) {
      for (int i=0;i<3;++i) {
        if (i==git.context_index || !control_contains(control_segment(context_bar(w),i,3),x,y)) continue;
        git.context_index=i;
        reset_diff_position();
        refresh();
        break;
      }
    }
    else if (control_contains(diff_copy_button(w),x,y)) git_view_copy();
    else if (control_contains(history_button(w),x,y)) switch_diff();
    else if (control_contains(root_button(w),x,y)) diff_open_line();
    else if (git.state!=LOADING && control_contains(refresh_button(w),x,y)) { reset_diff_position(); refresh(); }
    else if (control_contains(hunk_button(w,-1),x,y)) jump_hunk(-1,w,h);
    else if (control_contains(hunk_button(w,1),x,y)) jump_hunk(1,w,h);
    else if (control_contains(prev,x,y)) next_diff(-1);
    else if (control_contains(next,x,y)) next_diff(1);
    else if (scroll_bar_press(bar(w,h),&git.scroll,x,y,hal.millis(),&git.first)) desktop_invalidate();
    else if (git.diff) {
      int row=list_view_hit(rows(w,h),x,y);
      if (row>=0 && git.first+(size_t)row<git.diff->count) {
        select_diff_line(git.first+(size_t)row,extend);
        desktop_invalidate();
      }
    }
    return;
  }
  if (git.page==COMMIT && control_contains(back_button(),x,y)) back_to_history();
  else if (git.page!=COMMIT && control_contains(history_button(w),x,y)) toggle_history();
  else if (git.state!=LOADING && control_contains(refresh_button(w),x,y)) refresh();
  else if (git.snapshot && control_contains(root_button(w),x,y)) files_open_directory(git.snapshot->root);
  else if (git.page==HISTORY && git.history && control_contains(root_button(w),x,y))
    files_open_directory(git.history->root);
  else if (git.history && control_contains(copy_button(w),x,y)) git_view_copy();
  else if (git.page==HISTORY && control_contains(commit_button(w),x,y)) enter_commit();
  else if (git.page==COMMIT && control_contains(commit_button(w),x,y)) enter_diff(true);
  else if (git.page==WORKTREE && control_contains(copy_button(w),x,y)) enter_diff(false);
  else if (scroll_bar_press(bar(w,h),&git.scroll,x,y,hal.millis(),&git.first)) desktop_invalidate();
  else {
    int row=list_view_hit(rows(w,h),x,y);
    if (row<0) return;
    size_t index=git.first+(size_t)row;
    size_t count=git.page==HISTORY ? (git.history ? git.history->count : 0) : file_count();
    if (index>=count) return;
    if (git.page==HISTORY) git.selected=index;
    else git.file_selected=index;
    desktop_invalidate();
  }
}

static void scroll(int lines,int w,int h) {
  struct ScrollBar b = bar(w,h);
  if (!b.last) return;
  git.first = scroll_step(git.first,b.last,lines);
  scroll_bar_show(&git.scroll,hal.millis());
  desktop_invalidate();
}
bool git_view_key(unsigned key,bool down,bool extend) {
  const struct Window *p = window_get(WIN_GIT_STATUS);
  int w = p->w-4, h = p->h-40, page = rows(w,h).rows;
  int lines;
  switch (key) {
  case KEY_UP: lines = -1; break;
  case KEY_DOWN: lines = 1; break;
  case KEY_PAGEUP: lines = -page; break;
  case KEY_PAGEDOWN: lines = page; break;
  case KEY_HOME: lines = -MAX_ROWS; break;
  case KEY_END: lines = MAX_ROWS; break;
  case KEY_ESCAPE:
    if (down) {
      if (git.page==DIFF) back_from_diff();
      else if (git.page==COMMIT) back_to_history();
      else window_close(WIN_GIT_STATUS);
    }
    return true;
  case KEY_ENTER: case KEY_KP_ENTER:
    if (down) {
      if (git.page==DIFF) diff_open_line();
      else if (git.page==HISTORY) enter_commit();
      else enter_diff(false);
    }
    return true;
  case KEY_N: case KEY_P:
    if (git.page!=DIFF) return false;
    if (down) jump_hunk(key==KEY_N ? 1 : -1,w,h);
    return true;
  case KEY_TAB: if (git.page!=DIFF) return false; if (down) switch_diff(); return true;
  case KEY_LEFT: case KEY_RIGHT:
    if (git.page!=DIFF) return false;
    if (down) next_diff(key==KEY_LEFT ? -1 : 1);
    return true;
  case KEY_F5:
    if (down && git.state!=LOADING) { if (git.page==DIFF) reset_diff_position(); refresh(); }
    return true;
  case KEY_F6: if (down) toggle_history(); return true;
  default: return false;
  }
  size_t count=git.page==DIFF ? (git.diff ? git.diff->count : 0) :
               git.page==HISTORY ? (git.history ? git.history->count : 0) : file_count();
  if (down && count && page>0) {
    size_t *selected=git.page==DIFF ? &git.diff->selected : git.page==HISTORY ? &git.selected : &git.file_selected;
    size_t target=scroll_step(*selected,count-1,lines);
    if (git.page==DIFF) select_diff_line(target,extend);
    else *selected=target;
    size_t first=*selected<git.first ? *selected :
                 *selected-git.first>=(size_t)page ? *selected-(size_t)page+1 : git.first;
    git.first=first<bar(w,h).last ? first : bar(w,h).last;
    scroll_bar_show(&git.scroll,hal.millis());
    desktop_invalidate();
  } else if (down) scroll(lines,w,h);
  return true;
}
void git_view_scroll(int x,int y,int w,int h,int lines) {
  struct ControlRect list = rows(w,h).area;
  list.w += 20;
  if (control_contains(list,x,y)) scroll(lines,w,h);
}
void git_view_hover(int x,int y,int w,int h) {
  if (scroll_bar_hover(bar(w,h),&git.scroll,x,y,hal.millis())) desktop_invalidate();
}
bool git_view_motion(int y,bool down,int w,int h) {
  if (!git.scroll.dragging) return false;
  if (scroll_bar_motion(bar(w,h),&git.scroll,y,down,hal.millis(),&git.first) || !down)
    desktop_invalidate();
  return true;
}
void git_view_tick(uint64_t now) {
  if (scroll_bar_tick(&git.scroll,now) && window_content_visible(WIN_GIT_STATUS)) desktop_invalidate();
}
