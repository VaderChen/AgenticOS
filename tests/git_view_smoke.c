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
  assert(git_view_key(KEY_END,true,false) && git.first == bar(w,h).last && git.first > 0);
  assert(scroll_bar_visible(&git.scroll));
  git_view_tick(git.scroll.expires);
  assert(!scroll_bar_visible(&git.scroll));
  git_view_scroll(22,LIST_Y+10,w,h,-1);
  assert(git.first+1 == bar(w,h).last);
  assert(git_view_key(KEY_HOME,true,false) && git.first == 0);
  assert(git_view_key(KEY_F5,true,false) && git.state == LOADING);
  wait_for_git();
  assert(git_view_key(KEY_ENTER,true,false) && git.page==DIFF && git.diff_scope==DIFF_UNSTAGED);
  wait_for_git();
  assert(git.state==READY && git.diff && git.diff->count==DIFF_LINES && git.diff->total>DIFF_LINES);
  assert(git.diff->hunks==1 && git.diff->additions==125 && !git.diff->deletions);
  assert(!hunk_target(1) && hunk_target(-1)==5);
  assert(git.diff->lines[0].style=='=' && git.diff->lines[6].style=='+');
  occlusion_draw_scene();
  assert(occlusion_hint_box(WIN_GIT_STATUS,T_git_diff_switch).w);
  assert(occlusion_hint_box(WIN_GIT_STATUS,T_git_diff_next).w);
  char clipboard[CLIPBOARD_CAPACITY];
  const struct ControlRect copy=occlusion_hint_box(WIN_GIT_STATUS,T_git_diff_copy);
  assert(copy.w);
  linux_surface_key(KEY_LEFT_SHIFT,true);
  assert(linux_surface_key(KEY_DOWN,true));
  linux_surface_key(KEY_DOWN,false);
  linux_surface_key(KEY_LEFT_SHIFT,false);
  assert(git.diff->mark==6 && git.diff->selected==7);
  linux_surface_key(KEY_LEFT_CTRL,true);
  assert(linux_surface_key(KEY_COPY,true));
  linux_surface_key(KEY_COPY,false);
  linux_surface_key(KEY_LEFT_CTRL,false);
  assert(clipboard_paste(clipboard) && !strcmp(clipboard,"+line 0\n+line 1"));
  assert(git_view_key(KEY_UP,true,false) && git.diff->mark==6);
  struct ControlRect context=list_view_row(rows(w,h),5);
  git_view_tap(context.x+10,context.y+5,w,h,true);
  assert(git.diff->mark==6 && git.diff->selected==5);
  struct ControlRect button=diff_copy_button(w);
  git_view_tap(button.x+5,button.y+5,w,h,false);
  assert(clipboard_paste(clipboard) && !strcmp(clipboard," base\n+line 0"));
  assert(git_view_key(KEY_DOWN,true,false) && git.diff->mark==6);
  linux_surface_key(KEY_LEFT_SUPER,true);
  assert(linux_surface_key(KEY_A,true));
  linux_surface_key(KEY_A,false);
  linux_surface_key(KEY_LEFT_SUPER,false);
  assert(git.diff->mark==0 && git.diff->selected==DIFF_LINES-1 && git.first==bar(w,h).last);
  assert(git_view_copy() && clipboard_paste(clipboard));
  assert(!strncmp(clipboard,"diff --git ",11) && strstr(clipboard,"\n+line 57"));
  const char *saved=git.diff->lines[0].text;
  static char large[CLIPBOARD_CAPACITY];
  memset(large,'x',sizeof large-1);
  git.diff->lines[0].text=large;
  assert(git_view_copy() && git.diff->notice==T_git_diff_copy_limit);
  assert(clipboard_paste(clipboard) && strstr(clipboard,"\n+line 57"));
  git.diff->lines[0].text=saved;
  assert(git_view_key(KEY_HOME,true,false));
  for (int i=0;i<6;i++) assert(git_view_key(KEY_DOWN,true,false));
  const struct ControlRect open_line=occlusion_hint_box(WIN_GIT_STATUS,T_git_diff_open_line);
  assert(open_line.w && git.diff->lines[5].old_line==1 && git.diff->lines[5].new_line==1);
  assert(!git.diff->lines[6].old_line && git.diff->lines[6].new_line==2);
  assert(git_view_key(KEY_DOWN,true,false) && git_view_key(KEY_DOWN,true,false) && git.diff->selected==8);
  const struct ControlRect action=root_button(w);
  git_view_tap(action.x+10,action.y+10,w,h,false);
  char source[PATH_MAX];
  snprintf(source,sizeof source,"%s/新.txt",project);
  expect_editor(source,4);
  window_open(WIN_GIT_STATUS);
  assert(git_view_key(KEY_DOWN,true,false) && git_view_key(KEY_DOWN,true,false));
  struct ControlRect row=list_view_row(rows(w,h),(int)(10-git.first));
  assert(control_contains(rows(w,h).area,row.x+15,row.y+8));
  git_view_tap(row.x+15,row.y+8,w,h,false);
  assert(git.diff->selected==10 && git.diff->lines[10].new_line==6);
  assert(git_view_key(KEY_ENTER,true,false));
  expect_editor(source,6);
  window_open(WIN_GIT_STATUS);
  FILE *edit=fopen(source,"a");
  assert(edit && fputs("changed after diff\n",edit)>=0 && !fclose(edit));
  assert(git_view_key(KEY_DOWN,true,false) && git.diff->lines[git.diff->selected].new_line==7);
  assert(git_view_key(KEY_ENTER,true,false));
  expect_editor(source,6);
  window_close(WIN_TEXT_EDITOR);
  window_open(WIN_GIT_STATUS);
  assert(git_view_key(KEY_F5,true,false));
  wait_for_git();
  assert(git.state==READY && git.diff->start==0);
  assert(git_view_key(KEY_RIGHT,true,false) && git.state==LOADING);
  wait_for_git();
  assert(git.state==READY && git.diff->start==DIFF_LINES && git.diff->lines[0].style=='+');
  assert(git_view_key(KEY_LEFT,true,false));
  wait_for_git();
  assert(git.state==READY && git.diff->start==0);
  assert(git_view_key(KEY_TAB,true,false) && git.diff_scope==DIFF_STAGED);
  wait_for_git();
  assert(git.state==READY && git.diff->count==4 && !strncmp(git.diff->lines[2].text,"rename from",11));
  assert(git_view_key(KEY_ESCAPE,true,false) && git.page==WORKTREE && git.state==READY);
  assert(git.file_selected==0 && !git.diff && !git.list_wire);
  const struct ControlRect toggle=history_button(w);
  git_view_tap(toggle.x+10,toggle.y+10,w,h,false);
  assert(git.state==LOADING && git.page==HISTORY);
  wait_for_git();
  assert(git.state==READY && !git.snapshot && git.history && git.history->count>=2);
  assert(!strcmp(git.history->root,project) && strlen(git.history->rows[0].id)>=40);
  occlusion_draw_scene();
  assert(occlusion_hint_box(WIN_GIT_STATUS,T_git_copy_commit).w);
  assert(git_view_key(KEY_DOWN,true,false) && git.selected==1);
  assert(git_view_copy());
  assert(clipboard_paste(clipboard) && !strcmp(clipboard,git.history->rows[1].id));
  assert(occlusion_hint_box(WIN_GIT_STATUS,T_git_commit_changes).w);
  assert(git_view_key(KEY_HOME,true,false) && git.selected==0);
  assert(git_view_key(KEY_ENTER,true,false) && git.page==COMMIT && git.state==LOADING);
  wait_for_git();
  assert(git.state==READY && git.detail && git.detail->count==1 && git.detail->total==1);
  assert(!strcmp(git.detail->rows[0].status,"R") &&
         !strcmp(git.detail->rows[0].path,"更名完成.txt") &&
         !strcmp(git.detail->rows[0].original,"更名來源.txt"));
  occlusion_draw_scene();
  assert(occlusion_hint_box(WIN_GIT_STATUS,T_git_history).w);
  const struct ControlRect view_diff=commit_button(w);
  git_view_tap(view_diff.x+10,view_diff.y+10,w,h,false);
  assert(git.page==DIFF && git.state==LOADING && git.diff_scope==DIFF_COMMIT);
  wait_for_git();
  assert(git.state==READY && git.diff->count==4 && !strncmp(git.diff->lines[3].text,"rename to",9));
  assert(git_view_copy() && clipboard_paste(clipboard));
  assert(!strcmp(clipboard,git.diff->lines[git.diff->selected].text));
  assert(git_view_key(KEY_ESCAPE,true,false) && git.page==COMMIT && git.state==READY);
  assert(git_view_key(KEY_ESCAPE,true,false) && git.page==HISTORY && git.state==READY && git.selected==0);
  const struct ControlRect details=commit_button(w), back=back_button();
  git_view_tap(details.x+10,details.y+10,w,h,false);
  assert(git.page==COMMIT && git.state==LOADING);
  git_view_tap(back.x+10,back.y+10,w,h,false);
  wait_for_git();
  assert(git.page==HISTORY && git.state==READY && !git.detail && git.history->count>=2);
  assert(git_view_key(KEY_F6,true,false) && git.page==WORKTREE);
  wait_for_git();
  assert(git.state==READY && git.snapshot && !git.history);

  git_view_open(other);
  assert(git_view_key(KEY_F6,true,false) && git.page==HISTORY && git.queued);
  wait_for_git();
  assert(git.state==READY && git.history && !git.history->count && !git.history->more);
  if (getenv("AOS_GIT_TEST_HUNKS")) {
    assert(git_view_key(KEY_F6,true,false));
    wait_for_git();
    assert(git_view_key(KEY_ENTER,true,false));
    wait_for_git();
    assert(git.diff && git.diff->hunks==4 && git.diff->additions==83 && git.diff->deletions==83);
    assert(git_view_key(KEY_N,true,false) && git.state==READY);
    size_t second=git.diff->selected;
    assert(git.diff->lines[second].style=='h');
    occlusion_draw_scene();
    assert(occlusion_hint_box(WIN_GIT_STATUS,T_git_hunk_next).w);
    const struct ControlRect next=hunk_button(w,1);
    git_view_tap(next.x+4,next.y+4,w,h,false);
    assert(git.state==LOADING);
    wait_for_git();
    assert(git.diff && git.diff->start>=128 && git.diff->before==2);
    assert(git.diff->mark==git.diff->selected);
    assert(git.diff->lines[git.diff->selected].style=='h');
    for (unsigned lang=0;lang<UI_LANGUAGE_COUNT;++lang) {
      desktop_set_language(lang);
      occlusion_draw_scene();
      assert(occlusion_hint_box(WIN_GIT_STATUS,T_git_hunk_previous).w);
      assert(occlusion_hint_box(WIN_GIT_STATUS,T_git_diff_copy).w);
      assert(occlusion_hint_box(WIN_GIT_STATUS,T_git_diff_context_more).w==38);
    }
    desktop_set_language(1);
    assert(git.context_index==1);
    const struct ControlRect compact=control_segment(context_bar(w),0,3);
    git_view_tap(compact.x+5,compact.y+5,w,h,false);
    wait_for_git();
    assert(git.diff && !git.diff->start && git.context_index==0 && git.diff->hunks==4);
    for (size_t i=0;i<git.diff->count;++i) assert(git.diff->lines[i].style!=' ');
    assert(git_view_key(KEY_RIGHT,true,false));
    wait_for_git();
    assert(git.diff && git.diff->start==DIFF_LINES && git.context_index==0);
    const struct ControlRect expanded=control_segment(context_bar(w),2,3);
    git_view_tap(expanded.x+5,expanded.y+5,w,h,false);
    wait_for_git();
    assert(git.diff && !git.diff->start && git.diff->hunks==3 && git.context_index==2);
    const struct ControlRect normal=control_segment(context_bar(w),1,3);
    git_view_tap(normal.x+5,normal.y+5,w,h,false);
    wait_for_git();
    assert(git.diff && git.diff->hunks==4 && git.context_index==1);
    assert(git_view_key(KEY_N,true,false) && git.diff->selected==second);
    assert(git_view_key(KEY_N,true,false));
    wait_for_git();
    assert(git.diff && git.diff->start>=128);
    assert(git_view_key(KEY_P,true,false));
    wait_for_git();
    assert(git.diff && !git.diff->start && git.diff->selected==second);
    assert(git_view_key(KEY_N,true,false));
    wait_for_git();
    assert(git.diff && git.diff->start>=128);
    char path[PATH_MAX];
    snprintf(path,sizeof path,"%s/report.py",other);
    FILE *changed=fopen(path,"a");
    assert(changed && fputs("# changed\n",changed)>=0 && !fclose(changed));
    assert(git_view_key(KEY_P,true,false));
    wait_for_git();
    assert(git.state==ERROR && !git.diff);
    assert(git_view_key(KEY_F5,true,false));
    wait_for_git();
    assert(git.state==READY && git.diff && !git.diff->start);
    assert(git_view_key(KEY_ESCAPE,true,false));
  }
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
  assert(git_view_key(KEY_ESCAPE,true,false) && !window_get(WIN_GIT_STATUS)->open);
  git_view_open(project);
  window_close(WIN_GIT_STATUS);
  wait_for_git();
  assert(git.state == IDLE && !git.snapshot && !git.history && !git.detail && git_view_fd() < 0);
  puts("Git 工作樹、提交紀錄、逐行差異、分頁及跳到編輯器並拒絕舊版位置均通過。");
}
