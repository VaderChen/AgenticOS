#define _GNU_SOURCE
#include "git-view.h"
#include "../ui/input-text.h"
#include "../input/clipboard.h"
#include "../ui/collection.h"
#include "../ui/control-text.h"
#include "../files/file-wire.h"
#include "../files/files-wire.h"
#include "../files/files-view.h"
#include "../monitor/monitor-view.h"
#include "strings.h"
#include "../ui/surface.h"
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
enum HistoryFilter { ALL_COMMITS, FIRST_PARENT, MERGES_ONLY, NON_MERGES, HISTORY_ROOTS, LOCAL_BRANCHES, REMOTE_BRANCHES, VERSION_TAGS, STASHES, COMMITS_AHEAD, COMMITS_BEHIND, HISTORY_FILTERS };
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
  bool tracing;
  size_t origin_size;
  char origin[2370], *source, *origin_id;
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
struct CommitRow { char *id, *date, *author, *subject, *index_id, *untracked_id; };
struct GitHistory {
  char root[PATH_MAX], *label;
  bool more, capped;
  size_t count;
  struct CommitRow rows[MAX_ROWS];
};
struct CommitChanges {
  uint64_t total;
  size_t count;
  struct GitRow rows[MAX_ROWS];
};
struct HistoryTerms { char text[2][DESKTOP_EDIT_BYTES]; };
static struct GitView {
  struct HistoryTerms terms, draft;
  bool search_open, git_unavailable;
  int editing; /* 0 表示未編輯，1 為訊息，2 為作者。 */
  struct GitView *previous;
  char history_file[PATH_MAX], query[PATH_MAX], *wire, *history_wire, *list_wire;
  struct GitSnapshot *snapshot;
  struct GitHistory *history;
  struct CommitChanges *detail;
  struct DiffPage *diff;
  struct ScrollBarInput scroll;
  pid_t worker;
  size_t used, capacity, first, selected, history_first;
  enum GitState state;
  enum Count status_filter;
  enum HistoryFilter history_filter;
  int stash_part;
  enum GitPage page, diff_origin;
  enum DiffScope diff_scope;
  size_t file_selected, diff_list_first;
  int context_index;
  bool ignore_space_change;
  uint64_t diff_start,diff_jump;
  char diff_anchor[65], history_anchor[65], status_anchor[65];
  size_t history_start, commit_start, status_start;
  bool queued, complete;
} git={.status_filter=COUNTS};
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
static char *commit_id(const struct CommitRow *row) {
  if (git.page==COMMIT || git.page==DIFF) {
    if (git.stash_part==1 && row->index_id) return row->index_id;
    if (git.stash_part==2 && row->untracked_id) return row->untracked_id;
  }
  return row->id;
}
static int stash_parts(void) {
  const struct CommitRow *row=selected_commit();
  return git.page==COMMIT && row && row->index_id ? (row->untracked_id ? 3 : 2) : 0;
}
static struct ControlRect stash_buttons(int w) {
  return (struct ControlRect){24,43,w-48,27};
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
  char number[32],index[24];
  char *args[18] = {"agenticos",
                   commit ? "--git-commit-ui" : git.page==HISTORY ? "--git-history-ui" : "--git-status-ui",
                   commit ? git.history->root : git.query,commit ? commit_id(commit) : NULL};
  if (git.page==COMMIT && git.commit_start) {
    snprintf(number,sizeof number,"%zu",git.commit_start);
    args[4]=number;
  }
  if (git.page==WORKTREE || git.page==HISTORY) {
    static const char *const filters[COUNTS]={"staged","unstaged","untracked","conflicts"};
    size_t n=3;
    if (git.page==WORKTREE && git.status_filter!=COUNTS) {
      args[n++]="--filter";
      args[n++]=(char *)filters[git.status_filter];
    }
    if (git.page==HISTORY && git.history_filter!=ALL_COMMITS) {
      args[n++]="--filter";
      static const char *const kinds[HISTORY_FILTERS]={"all","first-parent","merges","no-merges","roots","branches","remotes","tags","stashes","ahead","behind"};
      args[n++]=(char *)kinds[git.history_filter];
    }
    if (git.page==HISTORY && *git.history_file) {
      args[n++]="--file";
      args[n++]=git.history_file;
    }
    if (git.page==HISTORY) {
      for (int i=0;i<2;++i) if (*git.terms.text[i]) {
        args[n++]=i ? "--author" : "--message";
        args[n++]=git.terms.text[i];
      }
    }
    char *anchor=git.page==HISTORY ? git.history_anchor : git.status_anchor;
    if (*anchor) {
      snprintf(number,sizeof number,"%zu",git.page==HISTORY ? git.history_start : git.status_start);
      args[n++]=number;
      args[n++]=anchor;
    }
    args[n]=NULL;
  }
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
    if (git.ignore_space_change) args[n++]="--ignore-space-change";
    if (commit) { args[n++]="--commit"; args[n++]=commit_id(commit); }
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
    if (git.diff && git.diff->tracing) {
      snprintf(index,sizeof index,"%zu",git.diff->selected);
      args[n++]="--origin";
      args[n++]=index;
    }
    args[n]=NULL;
  }
  git.queued = false;
  git.git_unavailable = false;
  git.worker = desktop_start_helper("/opt/agenticos/agenticos",args,&channel,false);
  if (git.worker > 0) {
    shutdown(channel,SHUT_WR);
    if (fcntl(channel,F_SETFL,O_NONBLOCK) == 0) return;
    cancel();
  }
  if (git.diff && git.diff->tracing) {
    git.diff->tracing=false;
    git.diff->notice=T_git_origin_failed;
  } else git.state = ERROR;
}
static void reload_page(void) {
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
static void refresh(void) {
  if (git.page==HISTORY || git.page==WORKTREE) {
    git.status_start=0;
    git.status_anchor[0]=0;
    git.history_start=0;
    git.history_anchor[0]=0;
  }
  reload_page();
}
static void page_history(int direction) {
  if (git.state!=READY || git.page!=HISTORY || !git.history) return;
  if (direction<0) {
    if (git.history_start<MAX_ROWS) return;
    git.history_start-=MAX_ROWS;
  } else {
    if (!git.history->more || git.history->count!=MAX_ROWS) return;
    if (!*git.history_anchor) strcpy(git.history_anchor,git.history->rows[0].id);
    git.history_start+=MAX_ROWS;
  }
  reload_page();
}
// 只有已完成查詢的差異頁能留在上一層，背景工作始終由目前頁面負責回收。
static void restore_diff(void) {
  struct GitView *saved=git.previous;
  cancel();
  pid_t worker=git.worker;
  release_response();
  release_history();
  git=*saved;
  git.worker=worker;
  free(saved);
}
static bool can_open_origin(void) {
  if (git.page!=DIFF || !git.diff || !git.diff->origin_id || git.worker>0) return false;
  // 限制保留的差異頁數，避免在相同提交間不斷堆疊。
  unsigned depth=0;
  for (struct GitView *v=git.previous;v;v=v->previous)
    if (++depth>=4 || !strcmp(v->diff->origin_id,git.diff->origin_id)) return false;
  return true;
}
static void open_origin(void) {
  if (!can_open_origin()) return;
  struct GitView *saved=malloc(sizeof *saved);
  struct GitHistory *history=calloc(1,sizeof *history);
  if (!saved || !history) {
    free(saved);
    free(history);
    git.diff->notice=T_git_origin_failed;
    desktop_invalidate();
    return;
  }
  *saved=git;
  // 此提交可能不在目前的歷史分頁。摘要、原始路徑與識別碼由上一頁持有。
  strcpy(history->root,git.history ? git.history->root : git.snapshot->root);
  history->count=1;
  history->rows[0]=(struct CommitRow){.id=git.diff->origin_id,.subject=git.diff->origin};
  git=(struct GitView){.previous=saved,.history=history,.page=COMMIT,.status_filter=COUNTS};
  strcpy(git.query,saved->query);
  refresh();
}
static bool supports_search(enum HistoryFilter kind) {
  return kind<=HISTORY_ROOTS || kind==COMMITS_AHEAD || kind==COMMITS_BEHIND;
}
static bool has_terms(void) {
  return *git.terms.text[0] || *git.terms.text[1];
}
char *git_view_editor(void) {
  return git.page==HISTORY && git.editing ? git.draft.text[git.editing-1] : NULL;
}
static void end_edit(void) {
  if (git.editing && window_focus()==WIN_GIT_STATUS) desktop_discard_input();
  git.editing=0;
  git.draft=git.terms;
}
static void reset_search(void) {
  git.terms=(struct HistoryTerms){0};
  git.search_open=false;
  end_edit();
}
static void close_search(void) {
  bool applied=has_terms();
  reset_search();
  if (applied) refresh();
  else desktop_invalidate();
}
static void focus_term(int index) {
  if (git.editing) desktop_commit_input();
  git.editing=index+1;
  git.search_open=true;
  input_caret_reset();
  desktop_invalidate();
}
void git_view_find(void) {
  if (git.page==COMMIT || git.page==DIFF || !*git.query) return;
  if (git.page!=HISTORY || *git.history_file || !supports_search(git.history_filter)) {
    git.page=HISTORY;
    git.history_file[0]=0;
    git.history_filter=ALL_COMMITS;
    refresh();
  }
  focus_term(0);
}
void git_view_submit(void) {
  if (!git.search_open || git.page!=HISTORY) return;
  if (git.editing && desktop_commit_input()) return;
  for (int i=0;i<2;++i) {
    char *text=git.draft.text[i];
    if (!text[strspn(text," ")]) text[0]=0;
  }
  bool changed=strcmp(git.draft.text[0],git.terms.text[0]) || strcmp(git.draft.text[1],git.terms.text[1]);
  git.terms=git.draft;
  end_edit();
  if (changed || git.state==ERROR) refresh();
  else desktop_invalidate();
}
void git_view_open(const char *path) {
  if (path[0] != '/' || strlen(path) >= sizeof git.query) return;
  bool same = window_get(WIN_GIT_STATUS)->open && !strcmp(path,git.query);
  window_open(WIN_GIT_STATUS);
  if (same && git.state == LOADING && git.page==WORKTREE) return;
  while (git.previous) restore_diff();
  reset_search();
  git.page = WORKTREE;
  git.history_file[0]=0;
  git.history_filter=ALL_COMMITS;
  git.status_filter=COUNTS;
  strcpy(git.query,path);
  refresh();
}
void git_view_close(void) {
  git.queued = false;
  while (git.previous) restore_diff();
  reset_search();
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
  char *version=strsep(&header,"\t"), *anchor=strsep(&header,"\t"), *offset=strsep(&header,"\t");
  uint64_t start;
  if (strcmp(version,"v3") || !anchor || strlen(anchor)!=64 ||
      strspn(anchor,"0123456789abcdef")!=64 || (*git.status_anchor && strcmp(anchor,git.status_anchor)) ||
      !offset || !file_wire_numbers(offset,&start,1) || start!=git.status_start ||
      !header || !file_wire_numbers(header,info,COUNTS+4) || info[COUNTS+1] > 15) return false;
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
  if ((s->omitted && s->count!=MAX_ROWS) || (start && !s->count) ||
      s->omitted>SIZE_MAX-start-s->count) return false;
  if (git.status_filter!=COUNTS &&
      start+s->count+s->omitted!=s->counts[git.status_filter]) return false;
  memcpy(git.status_anchor,anchor,sizeof git.status_anchor);
  return true;
}

static bool parse_history(char *lines) {
  char *header=strsep(&lines,"\n");
  if (*git.history_file || git.history_filter!=ALL_COMMITS || has_terms()) {
    if (strncmp(header,"g2\t",3) || !header[3] || header[4]!='\t') return false;
    char *id=header+5;
    size_t n=strlen(id);
    if ((n && n!=40 && n!=64) || strspn(id,"0123456789abcdef")!=n ||
        (*git.history_anchor && strcmp(id,git.history_anchor))) return false;
    strcpy(git.history_anchor,id);
    header[4]=0;
    header[1]='1';
  }
  if (strcmp(header,"g1\t0") && strcmp(header,"g1\t1") && strcmp(header,"g1\t2")) return false;
  char *label=strsep(&lines,"\n"), *hex=strsep(&label,"\t");
  if (!hex || !label || strchr(label,'\t')) return false;
  struct GitHistory *history=calloc(1,sizeof *history);
  if (!history) return false;
  git.history=history;
  if (!file_wire_decode_path(hex,history->root,sizeof history->root) || history->root[0]!='/') return false;
  history->label=label;
  history->more=header[3]=='1';
  history->capped=header[3]=='2';
  while (lines && *lines) {
    char *subject=strsep(&lines,"\n");
    char *id=strsep(&subject,"\t"), *date=strsep(&subject,"\t"), *author=strsep(&subject,"\t");
    size_t size=strlen(id);
    char *index_id=NULL,*untracked_id=NULL;
    if (git.history_filter==STASHES) {
      index_id=strsep(&subject,"\t");
      untracked_id=strsep(&subject,"\t");
      if (!index_id || !untracked_id || strlen(index_id)!=size ||
          strspn(index_id,"0123456789abcdef")!=size) return false;
      if (!*untracked_id) untracked_id=NULL;
      else if (strlen(untracked_id)!=size || strspn(untracked_id,"0123456789abcdef")!=size) return false;
    }
    if (history->count==MAX_ROWS || (size!=40 && size!=64) || strspn(id,"0123456789abcdefABCDEF")!=size ||
        !date || !author || !subject || strchr(subject,'\t')) return false;
    history->rows[history->count++]=(struct CommitRow){id,date,author,subject,index_id,untracked_id};
  }
  if ((history->more || history->capped) && history->count!=MAX_ROWS) return false;
  if (git.history_start && !history->count) return false;
  return true;
}

static bool parse_commit(char *lines) {
  const struct CommitRow *commit = selected_commit();
  char *header = strsep(&lines,"\n");
  char *version = strsep(&header,"\t"), *id = strsep(&header,"\t");
  uint64_t bounds[2]={0};
  bool paged=git.commit_start!=0;
  if (!commit || strcmp(version,paged ? "d3" : "d2") || !id || strcasecmp(id,commit_id(commit)) ||
      !header || !file_wire_numbers(header,bounds,paged ? 2 : 1) ||
      bounds[1]!=git.commit_start || (paged && bounds[1]>=bounds[0])) return false;
  uint64_t total=bounds[0], remaining=total-bounds[1];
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
  return detail->count == (remaining < MAX_ROWS ? remaining : MAX_ROWS);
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
      if (git.diff && git.diff->tracing) {
        struct DiffPage *page=git.diff;
        if (page->origin_size+(size_t)n>=sizeof page->origin) { cancel(); return; }
        memcpy(page->origin+page->origin_size,chunk,(size_t)n);
        page->origin_size+=(size_t)n;
        continue;
      }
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
  else if (git.diff && git.diff->tracing) {
    struct DiffPage *page=git.diff;
    page->tracing=false;
    size_t size=page->origin_size;
    if (ended>0 && WIFEXITED(status) && !WEXITSTATUS(status) && git.complete && size>1 &&
        page->origin[size-1]=='\n' && !memchr(page->origin,0,size) && !memchr(page->origin,'\n',size-1)) {
      page->origin[size-1]=0;
      char *tab=strchr(page->origin,'\t');
      if (tab && tab[1] && strspn(page->origin,"0123456789abcdef")==12) {
        *tab=0;
        char *id=strchr(tab+1,'\t');
        // 舊版只傳摘要和檔名，仍可顯示，但沒有完整編號可複製。
        if (!id) page->source=tab+1;
        else {
          *id++=0;
          size_t n=strlen(id);
          if (tab[1] && (n==40 || n==64) && strspn(id,"0123456789abcdef")==n &&
              !strncmp(id,page->origin,12)) {
            page->source=tab+1;
            page->origin_id=id;
          }
        }
      }
    }
    if (!page->source) page->notice=T_git_origin_failed;
  }
  else if (git.state == LOADING) {
    if (ended > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0 && git.complete && take_snapshot())
      git.state = READY;
    else {
      git.git_unavailable=ended>0 && WIFEXITED(status) && WEXITSTATUS(status)==127;
      if (git.page==DIFF) release_diff();
      else release_response();
      if (git.page==HISTORY) release_history();
      git.state = ERROR;
    }
  }
  if (window_content_visible(WIN_GIT_STATUS)) desktop_invalidate();
}

static struct ControlRect toolbar_action(int w,int slot) {
  return (struct ControlRect){w-56-42*slot,14,36,30};
}
static struct ControlRect refresh_button(int w) { return toolbar_action(w,0); }
static struct ControlRect root_button(int w) { return toolbar_action(w,1); }
static struct ControlRect history_button(int w) { return toolbar_action(w,2); }
static struct ControlRect copy_button(int w) { return toolbar_action(w,git.page==COMMIT ? 1 : 3); }
static struct ControlRect commit_button(int w) { return toolbar_action(w,git.page==COMMIT ? 2 : 4); }
static struct ControlRect back_button(void) { return (struct ControlRect){20,14,36,30}; }
static int first_filter_count(int w) {
  return w<1040 ? LOCAL_BRANCHES : HISTORY_FILTERS;
}
static int history_top(int w) {
  return HISTORY_Y+(!*git.history_file && first_filter_count(w)<HISTORY_FILTERS ? 32 : 0);
}
static struct ControlRect find_button(int w) { return toolbar_action(w,5); }
static struct ControlRect term_field(int w,int index) {
  int width=(w-100)/2;
  return (struct ControlRect){24+index*(width+8),history_top(w)-8,width,34};
}
static struct ControlRect submit_button(int w) {
  return (struct ControlRect){w-60,history_top(w)-8,36,34};
}
static void draw_search(int w) {
  if (*git.history_file || !supports_search(git.history_filter)) return;
  control_icon_action(find_button(w),git.search_open ? IC_CLOSE : IC_SEARCH,
                      git.search_open ? T_git_search_close : T_git_search,git.search_open);
  if (!git.search_open) return;
  for (int i=0;i<2;++i) {
    struct ControlRect box=term_field(w,i);
    bool focus=git.editing==i+1 && window_focus()==WIN_GIT_STATUS;
    control_field(box.x,box.y,box.w,box.h,focus);
    const char *value=git.draft.text[i];
    int end=control_search_end(box,*value,T_hint_clear_search);
    linux_icon(i ? IC_ACCOUNT : IC_CHAT,box.x+9,box.y+9,16,focus ? ACCENT : DIM,0);
    input_draw_line(box.x+32,box.y+9,end,value,tr(i ? T_git_search_author : T_git_search_message),focus);
  }
  control_icon_action(submit_button(w),IC_SEARCH,T_git_search,false);
}
static struct ListView rows(int w,int h) {
  if (git.page==DIFF) return list_view((struct ControlRect){12,DIFF_Y,w-44,h-DIFF_Y-40},DIFF_ROW);
  if (git.page!=WORKTREE) {
    int top=git.page==HISTORY ? history_top(w)+(git.search_open ? 42 : 0) : HISTORY_Y;
    return list_view((struct ControlRect){12,top,w-44,h-top-36},ROW);
  }
  const struct GitSnapshot *s = git.snapshot;
  int footer = s && s->count && (s->flags & FILTERS) ? 60 : 36;
  return list_view((struct ControlRect){12,LIST_Y,w-44,h-LIST_Y-footer},ROW);
}
static struct ScrollBar bar(int w,int h) {
  struct ListView list = rows(w,h);
  size_t count = git.page==DIFF ? (git.diff ? git.diff->count : 0) :
      git.page==HISTORY ? (git.history ? git.history->count : 0) : file_count();
  return scroll_bar((struct ControlRect){w-32,list.area.y,20,list.area.h},count,(size_t)list.rows,git.first);
}
static struct ControlRect filter_card(int w,int i) {
  struct ControlRect card=control_segment((struct ControlRect){12,100,w-18,54},i,COUNTS);
  card.w-=6;
  return card;
}
static void select_filter(enum Count filter) {
  if (git.page!=WORKTREE || git.status_filter==filter) return;
  git.status_filter=filter;
  refresh();
}
static void summary(const struct GitSnapshot *s,int w) {
  const unsigned captions[] = {T_git_staged,T_git_unstaged,T_git_untracked,T_git_conflicts};
  int pixels=linux_font_pixels(15);
  for (unsigned i=0;i<COUNTS;++i) {
    int width=filter_card(w,i).w-8;
    while (pixels>12 && text_width_pixels(tr(captions[i]),pixels)>width) --pixels;
  }
  for (unsigned i=0;i<COUNTS;++i) {
    struct ControlRect r=filter_card(w,i);
    bool active=git.status_filter==i;
    if (active) control_face(r.x,r.y,r.w,r.h,true);
    else control_card(r.x,r.y,r.w,r.h);
    control_hint(r,active ? T_git_filter_clear : T_git_filter_show);
    row_label_pixels(r.x+4,r.y+4,r.w-8,20,tr(captions[i]),active ? ON_ACCENT : DIM,pixels,true);
    char number[32];
    snprintf(number,sizeof number,"%" PRIu64,s->counts[i]);
    control_fit_caption((struct ControlRect){r.x+4,r.y+25,r.w-8,24},number,
                        active ? ON_ACCENT : INK,linux_font_pixels(16),true);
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
static struct ControlRect page_button(int w,int h,int direction) {
  return (struct ControlRect){w-(direction<0 ? 98 : 56),h-34,36,28};
}
static void page_actions(int w,int h,bool previous,bool next,unsigned previous_hint,unsigned next_hint) {
  if (previous) control_icon_action(page_button(w,h,-1),IC_BACK,previous_hint,false);
  if (next) control_icon_action(page_button(w,h,1),IC_FORWARD,next_hint,false);
}
static void commit_metadata(char *out,size_t size,const struct CommitRow *row,bool compact) {
  const char *date=row->date;
  if (strlen(date)==25 && date[10]=='T') {
    snprintf(out,size,"%.12s  ·  %.10s %.*s  ·  %s",row->id,date,compact ? 5 : 14,date+11,row->author);
  } else {
    snprintf(out,size,"%.12s  ·  %s  ·  %s",row->id,date,row->author);
  }
}
static struct ControlRect history_filters(int w) {
  int width=w-48<1034 ? w-48 : 1034;
  return (struct ControlRect){w-24-width,49,width,30};
}
static struct ControlRect history_filter_row(int w,int start) {
  struct ControlRect bar=history_filters(w);
  if (start) bar.y+=36;
  return bar;
}
static struct ControlRect history_filter_button(int w,int index) {
  int first=first_filter_count(w), start=index<first ? 0 : first;
  return control_segment(history_filter_row(w,start),index-start,start ? HISTORY_FILTERS-first : first);
}
static void filter_history(enum HistoryFilter filter) {
  if (git.page!=HISTORY || *git.history_file || git.history_filter==filter) return;
  if (!supports_search(filter)) reset_search();
  git.history_filter=filter;
  refresh();
}
static void draw_history(int w,int h) {
  const struct GitHistory *history=git.history;
  control_icon_action(root_button(w),IC_FOLDER,T_git_open_root,false);
  if (history->count) {
    control_icon_action(copy_button(w),IC_COPY,T_git_copy_commit,false);
    control_icon_action(commit_button(w),IC_FORWARD,T_git_commit_changes,false);
  }
  control_ellipsis((struct ControlRect){24,15,w-296,26},tr(*git.history_file ? T_git_file_history : T_git_history),INK,16);
  int label_width=*git.history_file ? w-48 : history_filters(w).x-34;
  if (label_width>32)
    control_ellipsis((struct ControlRect){24,49,label_width,30},history->label,DIM,15);
  struct ListView list=rows(w,h);
  struct ScrollBar scroll=bar(w,h);
  if (git.first>scroll.last) git.first=scroll.last;
  for (int i=0; i<list.rows && git.first+(size_t)i<history->count; ++i) {
    size_t index=git.first+(size_t)i;
    const struct CommitRow *row=&history->rows[index];
    struct ControlRect r=list_view_row(list,i);
    list_view_row_draw(r,index==git.selected,(i&1)!=0);
    control_ellipsis((struct ControlRect){r.x+10,r.y+1,r.w-20,21},*row->subject ? row->subject : tr(T_git_history_no_subject),INK,15);
    char details[768];
    commit_metadata(details,sizeof details,row,true);
    control_ellipsis((struct ControlRect){r.x+10,r.y+21,r.w-20,18},details,DIM,13);
  }
  scroll_bar_draw(scroll,&git.scroll);
  unsigned empty=T_git_unborn, range=T_git_history_range;
  unsigned previous=T_git_history_previous, next=T_git_history_next;
  if (*git.history_file) empty=T_git_file_no_history;
  else if (git.history_filter==MERGES_ONLY) empty=T_git_no_merges;
  else if (git.history_filter==LOCAL_BRANCHES || git.history_filter==REMOTE_BRANCHES) {
    empty=git.history_filter==REMOTE_BRANCHES ? T_git_no_remotes : T_git_no_branches; range=T_git_branch_range;
    previous=T_git_branch_previous; next=T_git_branch_next;
  } else if (git.history_filter==STASHES) {
    empty=T_git_no_stashes; range=T_git_stash_range;
    previous=T_git_stash_previous; next=T_git_stash_next;
  } else if (git.history_filter==COMMITS_AHEAD || git.history_filter==COMMITS_BEHIND) {
    empty=!*git.history_anchor ? T_git_no_upstream :
          git.history_filter==COMMITS_AHEAD ? T_git_no_ahead : T_git_no_behind;
  } else if (git.history_filter==VERSION_TAGS) {
    empty=T_git_no_tags; range=T_git_tag_range;
    previous=T_git_tag_previous; next=T_git_tag_next;
  }
  if (has_terms() && *git.history_anchor) empty=T_git_search_empty;
  if (!history->count) row_label(20,list.area.y,w-40,36,tr(empty),DIM,1,false);
  else {
    char message[128];
    snprintf(message,sizeof message,tr(history->capped ? T_git_history_cap : range),
             (unsigned long long)git.history_start+1,(unsigned long long)(git.history_start+history->count));
    control_ellipsis((struct ControlRect){20,h-34,w-130,28},message,DIM,14);
    page_actions(w,h,git.history_start,history->more,previous,next);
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
static void clear_origin(void) {
  if (git.diff->tracing) cancel();
  git.diff->tracing=false;
  git.diff->source=NULL;
  git.diff->origin_id=NULL;
  git.diff->origin_size=0;
}
static void trace_line(void) {
  struct DiffPage *page=git.diff;
  if (!page || page->selected>=page->count || git.worker>0) return;
  const struct DiffLine *line=&page->lines[page->selected];
  bool close=page->source!=NULL;
  clear_origin();
  page->notice=0;
  if (!close) {
    if (git.diff_scope==DIFF_UNTRACKED || (!line->old_line && !(git.diff_scope==DIFF_COMMIT && line->new_line)))
      page->notice=T_git_origin_new;
    else {
      page->tracing=true;
      git.complete=false;
      launch();
    }
  }
  desktop_invalidate();
}
static void select_diff_line(size_t line,bool extend) {
  clear_origin();
  git.diff->selected=line;
  if (!extend) git.diff->mark=line;
  git.diff->notice=0;
}
static void diff_range(size_t *first,size_t *last) {
  size_t a=git.diff->mark, b=git.diff->selected;
  *first=a<b ? a : b;
  *last=a<b ? b : a;
}
static struct ControlRect origin_open_button(int w) {
  return (struct ControlRect){w-224,77,36,30};
}
static struct ControlRect origin_copy_button(int w) {
  return (struct ControlRect){w-182,77,36,30};
}
static struct ControlRect origin_button(int w) {
  return (struct ControlRect){w-140,77,36,30};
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
    int width=w-148-x;
    if (can_open_origin()) {
      width-=42;
      control_icon_action(origin_open_button(w),IC_FORWARD,T_git_open_origin,false);
    }
    if (page->origin_id) {
      width-=42;
      control_icon_action(origin_copy_button(w),IC_COPY,T_git_copy_commit,false);
    }
    control_icon_action(origin_button(w),IC_TIME,T_git_origin,page->tracing || page->source);
    if (page->source || page->tracing)
      control_ellipsis((struct ControlRect){x,77,width,30},page->tracing ? tr(T_git_origin_loading) : page->origin,ACCENT,14);
    else {
      snprintf(text,sizeof text,"%s  %" PRIu64 " / %" PRIu64,tr(T_git_hunk),current,page->hunks);
      if (text_width_pixels(text,14)>width)
        snprintf(text,sizeof text,"%" PRIu64 "/%" PRIu64,current,page->hunks);
      control_fit_caption((struct ControlRect){x,77,width,30},text,DIM,14,false);
    }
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
static struct ControlRect space_button(int w) {
  return (struct ControlRect){context_bar(w).x-38,14,32,30};
}
static void draw_context(int w,unsigned scope) {
  const unsigned labels[]={T_git_diff_context_0,T_git_diff_context_3,T_git_diff_context_10};
  const unsigned hints[]={T_git_diff_context_none,T_git_diff_context_default,T_git_diff_context_more};
  struct ControlRect bar=context_bar(w);
  struct ControlRect toggle=space_button(w);
  control_icon_action(toggle,IC_VISIBILITY,git.ignore_space_change ? T_git_show_space : T_git_ignore_space,git.ignore_space_change);
  int width=toggle.x-72;
  int label=text_width_pixels(tr(T_git_diff_context),14);
  if (width>=text_width_pixels(tr(scope),16)+label+16) {
    control_fit_caption((struct ControlRect){toggle.x-8-label,14,label,30},tr(T_git_diff_context),DIM,14,true);
    width-=label+16;
  }
  if (width>0) control_ellipsis((struct ControlRect){64,15,width,26},tr(scope),INK,16);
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
    unsigned id = git.diff ? (git.ignore_space_change ? T_git_space_empty : T_git_diff_empty) : git.state==LOADING ? T_git_diff_loading : T_git_diff_failed;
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
  page_actions(w,h,git.diff->start,git.diff->start+git.diff->count<git.diff->total,
               T_git_diff_previous,T_git_diff_next);
  char footer[96];
  snprintf(footer,sizeof footer,"%" PRIu64 "–%" PRIu64 " / %" PRIu64,git.diff->start+1,
           git.diff->start+git.diff->count,git.diff->total);
  row_label(24,h-34,151,28,footer,DIM,1,false);
  if (git.diff->source && !git.diff->notice)
    control_ellipsis((struct ControlRect){178,h-34,w-290,28},git.diff->source,ACCENT,14);
  else if (git.diff->notice || git.diff->filters) {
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
static void file_page_footer(int w,int h,size_t start,size_t count,uint64_t total) {
  size_t end=start+count;
  char range[128];
  snprintf(range,sizeof range,tr(T_git_commit_range),(unsigned long long)start+1,
           (unsigned long long)end,(unsigned long long)total);
  control_ellipsis((struct ControlRect){20,h-34,w-130,28},range,DIM,14);
  page_actions(w,h,start,end<total,T_git_commit_previous,T_git_commit_next);
}
static void draw_commit(int w,int h) {
  const struct CommitRow *commit = selected_commit();
  if (!commit) return;
  control_icon_action(back_button(),IC_BACK,git.previous ? T_git_diff : T_git_history,false);
  control_icon_action(copy_button(w),IC_COPY,T_git_copy_commit,false);
  if (diff_selectable()) control_icon_action(commit_button(w),IC_CODE,T_git_diff,false);
  int right=diff_selectable() ? commit_button(w).x : copy_button(w).x;
  control_ellipsis((struct ControlRect){64,15,right-72,26},
                   *commit->subject ? commit->subject : tr(T_git_history_no_subject),INK,16);
  char metadata[768];
  if (git.previous) snprintf(metadata,sizeof metadata,"%s",git.previous->diff->source);
  else {
    commit_metadata(metadata,sizeof metadata,commit,false);
    if (text_width_pixels(metadata,14)>w-48) commit_metadata(metadata,sizeof metadata,commit,true);
  }
  if (stash_parts()) {
    static const unsigned labels[]={T_git_worktree,T_git_index,T_git_untracked};
    control_segments(stash_buttons(w),labels,stash_parts(),git.stash_part);
  } else control_ellipsis((struct ControlRect){24,44,w-48,24},metadata,DIM,14);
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
  file_page_footer(w,h,git.commit_start,detail->count,detail->total);
}
void git_view_draw(int w,int h) {
  if (git.state == IDLE) return;
  struct GitSnapshot *s = git.snapshot;
  int card_height=git.page==DIFF || git.page==COMMIT ? 64 : 78;
  if (git.page==HISTORY) card_height=history_top(w)-22+(git.search_open ? 42 : 0);
  control_card(12,10,w-24,card_height);
  if (git.state != LOADING && *git.query)
    control_icon_action(refresh_button(w),IC_RELOAD,T_hardware_refresh,false);
  if (git.page==DIFF) { draw_diff(w,h); return; }
  if (git.page==COMMIT) { draw_commit(w,h); return; }
  if (*git.query)
    control_icon_action(history_button(w),git.page==HISTORY ? IC_BRANCH : IC_TIME,
                        git.page==HISTORY ? T_git_status : T_git_history,git.page==HISTORY);
  if (git.page==HISTORY && !*git.history_file) {
    draw_search(w);
    static const unsigned labels[]={T_git_all_commits,T_git_first_parent,T_git_merges,T_git_non_merges,T_git_roots,T_git_branches,T_git_remotes,T_git_tags,T_git_stashes,T_git_ahead,T_git_behind};
    int first=first_filter_count(w);
    control_segments(history_filter_row(w,0),labels,first,git.history_filter);
    if (first<HISTORY_FILTERS)
      control_segments(history_filter_row(w,first),labels+first,HISTORY_FILTERS-first,(int)git.history_filter-first);
  }
  if (git.history) { draw_history(w,h); return; }
  if (!s) {
    bool loading = git.state == LOADING;
    if (loading) linux_activity(24,19,ACCENT);
    unsigned message=git.page==HISTORY ? (loading ? T_git_history_loading : T_git_history_failed) :
                                       (loading ? T_git_loading : T_git_failed);
    bool searchable=git.page==HISTORY && !*git.history_file && supports_search(git.history_filter);
    if (!loading && git.git_unavailable) message=T_git_unavailable;
    int left=loading ? 54 : 24, right=searchable ? find_button(w).x : history_button(w).x;
    control_ellipsis((struct ControlRect){left,16,right-left-8,30},tr(message),INK,15);
    if (!loading && git.page==WORKTREE && *git.status_anchor)
      control_ellipsis((struct ControlRect){24,48,w-48,24},tr(T_git_status_retry),DIM,14);
    return;
  }
  control_icon_action(root_button(w),IC_FOLDER,T_git_open_root,false);
  if (diff_selectable()) {
    control_icon_action(copy_button(w),IC_CODE,T_git_diff,false);
    control_icon_action(commit_button(w),IC_FILE,T_git_file_history,false);
  }
  const char *branch = s->flags & DETACHED ? tr(T_git_detached) : s->branch;
  char headline[704];
  const char *detail = *s->commit ? s->commit : s->flags & UNBORN ? tr(T_git_unborn) : "";
  snprintf(headline,sizeof headline,"%s%s%s",branch,*detail ? "  ·  " : "",detail);
  control_ellipsis((struct ControlRect){24,15,w-255,26},headline,INK,15);
  control_ellipsis((struct ControlRect){24,44,w-48,19},s->label,DIM,14);
  if (*s->upstream) {
    if (s->flags & SYNC)
      snprintf(headline,sizeof headline,"%s  ↑%" PRIu64 "  ↓%" PRIu64,s->upstream,s->ahead,s->behind);
    else snprintf(headline,sizeof headline,"%s",s->upstream);
    control_ellipsis((struct ControlRect){24,63,w-48,19},headline,DIM,14);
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
  if (!s->count) {
    bool filtered=git.status_filter!=COUNTS;
    control_status_card((struct ControlRect){12,LIST_Y+4,w-24,h-LIST_Y-44},IC_BRANCH,
                        filtered ? T_git_filter_empty : T_git_clean,filtered ? T_git_filter_clear : 0,false);
  }
  int foot = h-32;
  if (s->count) {
    file_page_footer(w,h,git.status_start,s->count,git.status_start+s->count+s->omitted);
    foot -= 24;
  }
  if (s->flags & FILTERS)
    row_label(18,foot,w-36,24,tr(T_git_filters),DIM,1,false);
}
static void reset_diff_position(void) {
  git.diff_start=git.diff_jump=0;
  git.diff_anchor[0]=0;
}
static void toggle_space_change(void) {
  if (git.state==LOADING) return;
  git.ignore_space_change=!git.ignore_space_change;
  reset_diff_position();
  refresh();
}
static void enter_diff(bool staged) {
  if ((git.page!=WORKTREE && git.page!=COMMIT) || !diff_selectable()) return;
  const struct GitRow *row = selected_file();
  git.diff_origin=git.page;
  git.context_index=1;
  git.ignore_space_change=false;
  if (git.page==COMMIT) git.diff_scope=DIFF_COMMIT;
  else if (row->status[1]=='?') git.diff_scope=DIFF_UNTRACKED;
  else if (row->status[2]=='!' || row->status[0]=='.') git.diff_scope=DIFF_UNSTAGED;
  else git.diff_scope=staged || git.status_filter==STAGED || row->status[1]=='.' ? DIFF_STAGED : DIFF_UNSTAGED;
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
static void change_page(int direction) {
  if (git.state!=READY) return;
  if (git.page==HISTORY) page_history(direction);
  else if (git.page==DIFF) next_diff(direction);
  else if (git.detail || git.snapshot) {
    size_t *start=git.detail ? &git.commit_start : &git.status_start;
    bool more=git.detail ? *start+git.detail->count<git.detail->total : git.snapshot->omitted!=0;
    if (direction<0 && *start>=MAX_ROWS) *start-=MAX_ROWS;
    else if (direction>0 && more) *start+=file_count();
    else return;
    reload_page();
  }
}
static void select_stash_part(int part) {
  if (part==git.stash_part || part<0 || part>=stash_parts()) return;
  git.stash_part=part;
  git.commit_start=0;
  refresh();
}
static void enter_commit(void) {
  if (git.page!=HISTORY || !selected_commit()) return;
  git.stash_part = 0;
  git.commit_start = 0;
  git.history_first = git.first;
  git.page = COMMIT;
  refresh();
}
static void back_to_history(void) {
  if (git.previous) {
    restore_diff();
    desktop_invalidate();
    return;
  }
  git.queued = false;
  cancel();
  release_response();
  git.first = git.history_first;
  git.page = HISTORY;
  git.state = READY;
  desktop_invalidate();
}
static void file_history(void) {
  if (git.page!=WORKTREE || !diff_selectable()) return;
  const struct GitRow *row=selected_file();
  const char *hex=*row->original_hex ? row->original_hex : row->path_hex;
  if (!file_wire_decode_path(hex,git.history_file,sizeof git.history_file)) return;
  git.page=HISTORY;
  refresh();
}
static void toggle_history(void) {
  if (git.page==DIFF) { back_from_diff(); return; }
  if (git.page==COMMIT) { back_to_history(); return; }
  git.history_file[0]=0;
  git.history_filter=ALL_COMMITS;
  reset_search();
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
    return commit && clipboard_copy(commit_id(commit));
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
  if (git.page==HISTORY && !*git.history_file && supports_search(git.history_filter)) {
    if (control_contains(find_button(w),x,y)) {
      if (git.search_open) close_search(); else git_view_find();
      return;
    }
    if (git.search_open) {
      for (int i=0;i<2;++i) {
        struct ControlRect box=term_field(w,i);
        if (!control_contains(box,x,y)) continue;
        if (*git.draft.text[i] && control_contains(control_search_clear_box(box),x,y)) {
          desktop_discard_input();
          git.draft.text[i][0]=0;
          git_view_submit();
        } else focus_term(i);
        return;
      }
      if (control_contains(submit_button(w),x,y)) { git_view_submit(); return; }
      if (git.editing) end_edit();
    }
  }
  if (git.page==WORKTREE && git.snapshot) {
    for (unsigned i=0;i<COUNTS;++i) {
      if (control_contains(filter_card(w,i),x,y)) {
        select_filter(git.status_filter==i ? COUNTS : i);
        return;
      }
    }
  }
  for (int direction=-1;direction<=1;direction+=2) {
    if (control_contains(page_button(w,h,direction),x,y)) {
      change_page(direction);
      return;
    }
  }
  if (git.page==DIFF) {
    if (control_contains(back_button(),x,y)) back_from_diff();
    else if (control_contains(space_button(w),x,y)) toggle_space_change();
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
    else if (can_open_origin() && control_contains(origin_open_button(w),x,y)) open_origin();
    else if (git.diff && git.diff->origin_id && control_contains(origin_copy_button(w),x,y)) {
      git.diff->notice=clipboard_copy(git.diff->origin_id) ? T_git_origin_copied : T_git_diff_copy_failed;
      desktop_invalidate();
    }
    else if (git.diff && git.diff->hunks && control_contains(origin_button(w),x,y)) trace_line();
    else if (control_contains(hunk_button(w,-1),x,y)) jump_hunk(-1,w,h);
    else if (control_contains(hunk_button(w,1),x,y)) jump_hunk(1,w,h);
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
  if (git.page==HISTORY && !*git.history_file) {
    for (int i=0;i<HISTORY_FILTERS;++i)
      if (control_contains(history_filter_button(w,i),x,y)) {
        filter_history((enum HistoryFilter)i);
        return;
      }
  }
  for (int i=0;i<stash_parts();++i)
    if (control_contains(control_segment(stash_buttons(w),i,stash_parts()),x,y)) {
      select_stash_part(i);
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
  else if (git.page==WORKTREE && control_contains(commit_button(w),x,y)) file_history();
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
  if (git_view_editor()) {
    if (key!=KEY_ESCAPE && key!=KEY_TAB && key!=KEY_ENTER && key!=KEY_KP_ENTER) return false;
    if (down) {
      if (key==KEY_ESCAPE) { end_edit(); if (!has_terms()) close_search(); else desktop_invalidate(); }
      else if (key==KEY_TAB) focus_term(2-git.editing);
      else git_view_submit();
    }
    return true;
  }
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
      else if (git.page==HISTORY && git.search_open) close_search();
      else if (git.page==HISTORY && *git.history_file) toggle_history();
      else if (git.page==WORKTREE && git.status_filter!=COUNTS) select_filter(COUNTS);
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
  case KEY_G:
    if (git.page!=DIFF && git.page!=COMMIT) return false;
    if (down) open_origin();
    return true;
  case KEY_B:
    if (git.page!=DIFF) return false;
    if (down) trace_line();
    return true;
  case KEY_W:
    if (git.page!=DIFF || extend) return false;
    if (down) toggle_space_change();
    return true;
  case KEY_N: case KEY_P:
    if (git.page!=DIFF) return false;
    if (down) jump_hunk(key==KEY_N ? 1 : -1,w,h);
    return true;
  case KEY_TAB:
    if (stash_parts()) {
      int count=stash_parts();
      if (down) select_stash_part((git.stash_part+(extend ? count-1 : 1))%count);
      return true;
    }
    if (git.page==HISTORY && !*git.history_file) {
      if (down) filter_history((git.history_filter+(extend ? HISTORY_FILTERS-1 : 1))%HISTORY_FILTERS);
      return true;
    }
    if (git.page==WORKTREE) {
      if (down) select_filter((git.status_filter+(extend ? COUNTS : 1))%(COUNTS+1));
      return true;
    }
    if (git.page!=DIFF) return false;
    if (down) switch_diff();
    return true;
  case KEY_LEFT: case KEY_RIGHT:
    if (down) change_page(key==KEY_LEFT ? -1 : 1);
    return true;
  case KEY_F5:
    if (down && git.state!=LOADING) { if (git.page==DIFF) reset_diff_position(); refresh(); }
    return true;
  case KEY_F7: if (down) file_history(); return true;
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
