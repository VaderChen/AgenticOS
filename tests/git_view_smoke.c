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
  puts("Git 工作樹、提交紀錄與變更檔案的背景載入、切換、捲動與複製均通過。");
}
