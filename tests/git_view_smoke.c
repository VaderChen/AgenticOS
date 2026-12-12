#undef NDEBUG
#include "../linux/git-view.c"
#include "../kernel/hal.h"
#include "../linux/activity.h"
#include "../linux/font.h"
#include <assert.h>
#include <poll.h>

void occlusion_begin(uint32_t *panel,int w,int h);
void occlusion_draw_scene(void);
struct ControlRect occlusion_hint_box(enum WinId owner,unsigned title);

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t screen[WIDTH*HEIGHT];

static void wait_for_listing(void) {
  uint64_t deadline = hal.millis()+5000;
  do {
    struct pollfd wake = {.fd=files_fd(),.events=POLLIN};
    assert(hal.millis() < deadline && poll(&wake,1,10) >= 0);
    files_poll();
  } while (files_fd() >= 0 || !files_can_transfer(FILE_GIT_STATUS));
}

static void wait_for_git(void) {
  uint64_t deadline = hal.millis()+5000;
  while (git.worker > 0) {
    struct pollfd wake = {.fd=git_view_fd(),.events=POLLIN};
    assert(hal.millis() < deadline && poll(&wake,1,10) >= 0);
    git_view_poll();
  }
}

static void expect_editor(const char *path,unsigned line) {
  assert(window_focus()==WIN_TEXT_EDITOR);
  uint64_t deadline=hal.millis()+6000;
  while (text_editor_pending()) {
    struct pollfd wake={.fd=text_editor_fd(),.events=POLLIN};
    assert(hal.millis()<deadline && poll(&wake,1,10)>=0);
    text_editor_poll();
  }
  char state[2*PATH_MAX+80], prefix[64], decoded[PATH_MAX];
  assert(text_editor_position(state,sizeof state));
  int start=snprintf(prefix,sizeof prefix,"v1\t1\t0\t0\t0\t%u\t1\t",line);
  assert(start>0 && !strncmp(state,prefix,(size_t)start));
  char *end=strchr(state+start,'\n');
  assert(end && !end[1]);
  *end=0;
  assert(file_wire_decode_path(state+start,decoded,sizeof decoded) && !strcmp(path,decoded));
}

int main(int argc,char **argv) {
  assert(argc == 5 && linux_font_load(argv[1]) >= 2);
  const char *project = argv[2], *other = argv[3], *outside = argv[4];
  desktop_set_language(1);
  windows_size(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  occlusion_begin(screen,WIDTH,HEIGHT);
  occlusion_draw_scene();
  window_close(WIN_WIFI);
  files_open_directory(project);
  wait_for_listing();
  assert(files_can_transfer(FILE_GIT_STATUS));
  files_transfer(FILE_GIT_STATUS);
  assert(window_focus() == WIN_GIT_STATUS && git.state == LOADING && !strcmp(git.query,project));
  occlusion_draw_scene();
  assert(activity_regions().count);

  /* 查詢尚未處理時切到另一個目錄，確認舊結果不會蓋掉新結果。 */
  git_view_open(other);
  assert(git.queued);
  wait_for_git();
  assert(git.state == READY && !strcmp(git.snapshot->root,other));
  assert(!strcmp(git.snapshot->branch,"另外的分支") && (git.snapshot->flags & UNBORN));

  git_view_open(project);
  wait_for_git();
  assert(git.state == READY && !strcmp(git.snapshot->root,project));
  assert(git.snapshot->counts[STAGED] == 1 && git.snapshot->counts[UNSTAGED] == 1);
  assert(git.snapshot->counts[UNTRACKED] == 260 && git.snapshot->counts[CONFLICTS] == 0);
  assert(git.snapshot->count == MAX_ROWS && git.snapshot->omitted == 5);
  assert(!strcmp(git.snapshot->rows[0].status,"RM.") &&
         !strcmp(git.snapshot->rows[0].path,"新.txt") &&
         !strcmp(git.snapshot->rows[0].original,"舊.txt"));

  occlusion_draw_scene();
  assert(occlusion_hint_box(WIN_GIT_STATUS,T_hardware_refresh).w);
  struct ControlRect root = occlusion_hint_box(WIN_GIT_STATUS,T_git_open_root);
  assert(root.w);
  const struct Window *view = window_get(WIN_GIT_STATUS);
  int w = view->w-4, h = view->h-40;
  assert(git_view_key(KEY_END,true) && git.first == bar(w,h).last && git.first > 0);
  assert(scroll_bar_visible(&git.scroll));
  git_view_tick(git.scroll.expires);
  assert(!scroll_bar_visible(&git.scroll));
  git_view_scroll(22,LIST_Y+10,w,h,-1);
  assert(git.first+1 == bar(w,h).last);
  assert(git_view_key(KEY_HOME,true) && git.first == 0);
  assert(git_view_key(KEY_F5,true) && git.state == LOADING);
  wait_for_git();
  assert(git_view_key(KEY_ENTER,true) && git.page==DIFF && git.diff_scope==DIFF_UNSTAGED);
  wait_for_git();
  assert(git.state==READY && git.diff && git.diff->count==DIFF_LINES && git.diff->total>DIFF_LINES);
  assert(git.diff->lines[0].style=='=' && git.diff->lines[6].style=='+');
  occlusion_draw_scene();
  assert(occlusion_hint_box(WIN_GIT_STATUS,T_git_diff_switch).w);
  assert(occlusion_hint_box(WIN_GIT_STATUS,T_git_diff_next).w);
  const struct ControlRect open_line=occlusion_hint_box(WIN_GIT_STATUS,T_git_diff_open_line);
  assert(open_line.w && git.diff->lines[5].old_line==1 && git.diff->lines[5].new_line==1);
  assert(!git.diff->lines[6].old_line && git.diff->lines[6].new_line==2);
  assert(git_view_key(KEY_DOWN,true) && git_view_key(KEY_DOWN,true) && git.diff->selected==8);
  const struct ControlRect action=root_button(w);
  git_view_tap(action.x+10,action.y+10,w,h);
  char source[PATH_MAX];
  snprintf(source,sizeof source,"%s/新.txt",project);
  expect_editor(source,4);
  window_open(WIN_GIT_STATUS);
  assert(git_view_key(KEY_DOWN,true) && git_view_key(KEY_DOWN,true));
  struct ControlRect row=list_view_row(rows(w,h),(int)(10-git.first));
  assert(control_contains(rows(w,h).area,row.x+15,row.y+8));
  git_view_tap(row.x+15,row.y+8,w,h);
  assert(git.diff->selected==10 && git.diff->lines[10].new_line==6);
  assert(git_view_key(KEY_ENTER,true));
  expect_editor(source,6);
  window_open(WIN_GIT_STATUS);
  FILE *edit=fopen(source,"a");
  assert(edit && fputs("changed after diff\n",edit)>=0 && !fclose(edit));
  assert(git_view_key(KEY_DOWN,true) && git.diff->lines[git.diff->selected].new_line==7);
  assert(git_view_key(KEY_ENTER,true));
  expect_editor(source,6);
  window_close(WIN_TEXT_EDITOR);
  window_open(WIN_GIT_STATUS);
  assert(git_view_key(KEY_F5,true));
  wait_for_git();
  assert(git.state==READY && git.diff->start==0);
  assert(git_view_key(KEY_RIGHT,true) && git.state==LOADING);
  wait_for_git();
  assert(git.state==READY && git.diff->start==DIFF_LINES && git.diff->lines[0].style=='+');
  assert(git_view_key(KEY_LEFT,true));
  wait_for_git();
  assert(git.state==READY && git.diff->start==0);
  assert(git_view_key(KEY_TAB,true) && git.diff_scope==DIFF_STAGED);
  wait_for_git();
  assert(git.state==READY && git.diff->count==4 && !strncmp(git.diff->lines[2].text,"rename from",11));
  assert(git_view_key(KEY_ESCAPE,true) && git.page==WORKTREE && git.state==READY);
  assert(git.file_selected==0 && !git.diff && !git.list_wire);
  const struct ControlRect toggle=history_button(w);
  git_view_tap(toggle.x+10,toggle.y+10,w,h);
  assert(git.state==LOADING && git.page==HISTORY);
  wait_for_git();
  assert(git.state==READY && !git.snapshot && git.history && git.history->count>=2);
  assert(!strcmp(git.history->root,project) && strlen(git.history->rows[0].id)>=40);
  occlusion_draw_scene();
  assert(occlusion_hint_box(WIN_GIT_STATUS,T_git_copy_commit).w);
  assert(git_view_key(KEY_DOWN,true) && git.selected==1);
  assert(git_view_copy_commit());
  char clipboard[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(clipboard) && !strcmp(clipboard,git.history->rows[1].id));
  assert(occlusion_hint_box(WIN_GIT_STATUS,T_git_commit_changes).w);
  assert(git_view_key(KEY_HOME,true) && git.selected==0);
  assert(git_view_key(KEY_ENTER,true) && git.page==COMMIT && git.state==LOADING);
  wait_for_git();
  assert(git.state==READY && git.detail && git.detail->count==1 && git.detail->total==1);
  assert(!strcmp(git.detail->rows[0].status,"R") &&
         !strcmp(git.detail->rows[0].path,"更名完成.txt") &&
         !strcmp(git.detail->rows[0].original,"更名來源.txt"));
  occlusion_draw_scene();
  assert(occlusion_hint_box(WIN_GIT_STATUS,T_git_history).w);
  const struct ControlRect view_diff=commit_button(w);
  git_view_tap(view_diff.x+10,view_diff.y+10,w,h);
  assert(git.page==DIFF && git.state==LOADING && git.diff_scope==DIFF_COMMIT);
  wait_for_git();
  assert(git.state==READY && git.diff->count==4 && !strncmp(git.diff->lines[3].text,"rename to",9));
  assert(git_view_key(KEY_ESCAPE,true) && git.page==COMMIT && git.state==READY);
  assert(git_view_key(KEY_ESCAPE,true) && git.page==HISTORY && git.state==READY && git.selected==0);
  const struct ControlRect details=commit_button(w), back=back_button();
  git_view_tap(details.x+10,details.y+10,w,h);
  assert(git.page==COMMIT && git.state==LOADING);
  git_view_tap(back.x+10,back.y+10,w,h);
  wait_for_git();
  assert(git.page==HISTORY && git.state==READY && !git.detail && git.history->count>=2);
  assert(git_view_key(KEY_F6,true) && git.page==WORKTREE);
  wait_for_git();
  assert(git.state==READY && git.snapshot && !git.history);

  git_view_open(other);
  assert(git_view_key(KEY_F6,true) && git.page==HISTORY && git.queued);
  wait_for_git();
  assert(git.state==READY && git.history && !git.history->count && !git.history->more);
  git_view_open(project);
  wait_for_git();
  occlusion_draw_scene();
  linux_pointer(root.x+root.w/2,root.y+root.h/2+LINUX_STATUS_HEIGHT,true,true);
  linux_pointer(root.x+root.w/2,root.y+root.h/2+LINUX_STATUS_HEIGHT,false,true);
  assert(window_focus() == WIN_FILES);
  wait_for_listing();

  git_view_open(outside);
  wait_for_git();
  assert(git.state == ERROR && !git.snapshot);
  assert(git_view_key(KEY_ESCAPE,true) && !window_get(WIN_GIT_STATUS)->open);
  git_view_open(project);
  window_close(WIN_GIT_STATUS);
  wait_for_git();
  assert(git.state == IDLE && !git.snapshot && !git.history && !git.detail && git_view_fd() < 0);
  puts("Git 工作樹、提交紀錄、逐行差異、分頁及跳到編輯器並拒絕舊版位置均通過。");
}
