/* 使用原生桌面、Rust 檔案選擇器與 libmpv 核對播放佇列。 */
#undef NDEBUG
#include "../linux/files/file-picker.c"
#include "../linux/apps/media-view.c"
#include <assert.h>

enum { WIDTH=960, HEIGHT=600, DESKTOP_HEIGHT=HEIGHT-LINUX_STATUS_HEIGHT };
static uint32_t surface[WIDTH*HEIGHT], result[WIDTH*HEIGHT];
void occlusion_begin(uint32_t *,int,int);
void occlusion_draw_scene(void);
void occlusion_finish(uint32_t *);
struct ControlRect occlusion_hint_box(enum WinId,unsigned);

static void draw(void) {
  occlusion_begin(surface,WIDTH,HEIGHT);
  occlusion_draw_scene();
  occlusion_finish(result);
}
static void tap(enum WinId id,int x,int y) {
  const struct Window *win = window_get(id);
  assert(linux_surface_tap(win->x+2+x,win->y+36+y,WIDTH,DESKTOP_HEIGHT));
  draw();
}
static void picker_tap(struct ControlRect button) {
  tap(WIN_FILE_PICKER,button.x+8,button.y+8);
}
static void wait_picker(void) {
  uint64_t deadline = hal.millis()+5000;
  while (busy() && hal.millis() < deadline) {
    struct pollfd p = {file_picker_fd(),POLLIN,0};
    poll(&p,1,15);
    file_picker_poll();
  }
  assert(!busy());
  draw();
}
static void select_name(const char *name) {
  const struct Window *win = window_get(WIN_FILE_PICKER);
  struct ListView list = rows(win->w-4,win->h-40);
  for (int i = 0; i < list.rows; ++i) {
    struct Item *item = item_at(picker.top+(size_t)i);
    if (item && !strcmp(item->name,name)) {
      struct ControlRect r = list_view_row(list,i);
      tap(WIN_FILE_PICKER,r.x+12,r.y+12);
      return;
    }
  }
  assert(!"missing visible test file");
}
static void choose(void) {
  const struct Window *win = window_get(WIN_FILE_PICKER);
  picker_tap(choose_box(win->w-4,win->h-40));
  wait_picker();
}
static void until_playing(const char *name,unsigned wanted) {
  const uint64_t deadline = hal.millis()+12000;
  do {
    media_view_poll();
    struct pollfd p = {media_view_fd(),media_view_events(),0};
    poll(&p,1,10);
  } while ((strcmp(player.name,name) || (player.status & wanted) != wanted) && hal.millis() < deadline);
  if (strcmp(player.name,name) || (player.status & wanted) != wanted)
    fprintf(stderr,"等待「%s」，目前項目「%s」，播放狀態 %u\n",name,player.name,player.status);
  assert(!strcmp(player.name,name) && (player.status & wanted) == wanted);
  draw();
}
int main(int argc,char **argv) {
  assert(argc == 2 && linux_font_load("/fonts") >= 2);
  const char *const initial[] = {"01 開場.wav","40 主題.wav","02 結尾.wav","03 臨時.wav"};
  assert(snprintf(player.directory,sizeof player.directory,"%s",argv[1]) < (int)sizeof player.directory);
  desktop_set_language(1);
  draw();
  window_close(WIN_WIFI);
  media_view_open();
  draw();
  for (unsigned language = 0; language < UI_LANGUAGE_COUNT; ++language) {
    desktop_set_language(language);
    assert(queue_toggle(506).w == 40 && *tr(T_media_queue));
    assert(queue_add().w == 40 && *tr(T_media_add_files));
  }
  desktop_set_language(1);
  tap(WIN_MEDIA,22,22);
  wait_picker();
  select_name(initial[0]);
  on_key(KEY_END,true);
  on_key(KEY_END,false);
  wait_picker();
  assert(picker.start > 0 && picker.selected == 1);
  select_name(initial[1]);
  assert(picker.selected == 2);
  choose();
  assert(!window_get(WIN_FILE_PICKER)->open && queue.count == 2 && queue.current == 0);
  until_playing(initial[0],MEDIA_READY);
  until_playing(initial[1],MEDIA_READY);
  assert(queue.current == 1);

  const struct Window *win = window_get(WIN_MEDIA);
  struct ControlRect tab = queue_toggle(win->w-4), add = queue_add();
  tap(WIN_MEDIA,tab.x+10,tab.y+10);
  assert(queue.open);
  struct ControlRect add_hint = occlusion_hint_box(WIN_MEDIA,T_media_add_files);
  assert(add_hint.x == win->x+2+add.x && add_hint.y == win->y+36+add.y &&
         add_hint.w == add.w && add_hint.h == add.h);
  tap(WIN_MEDIA,add.x+10,add.y+10);
  wait_picker();
  select_name(initial[2]);
  select_name(initial[3]);
  char disappearing[PATH_MAX];
  assert(snprintf(disappearing,sizeof disappearing,"%s/%s",argv[1],initial[3]) < (int)sizeof disappearing);
  assert(!unlink(disappearing));
  choose();
  assert(window_get(WIN_FILE_PICKER)->open && picker.notice == T_files_missing && queue.count == 2);
  select_name(initial[3]);
  pid_t worker = player.worker;
  choose();
  assert(!window_get(WIN_FILE_PICKER)->open && queue.count == 3 && queue.current == 1);
  assert(player.worker == worker && !strcmp(player.name,initial[1]));

  struct ControlRect first = list_view_row(queue_rows(win->w-4,win->h-40),0);
  tap(WIN_MEDIA,first.x+first.w-12,first.y+12);
  assert(queue.count == 2 && queue.current == 0 && player.worker == worker);
  struct ControlRect next = playback_button(PLAYBACK_NEXT,win->h-40);
  tap(WIN_MEDIA,next.x+next.w/2,next.y+next.h/2);
  until_playing(initial[2],MEDIA_READY|MEDIA_ENDED);
  assert(queue.current == 1 && !has_next());
  window_close(WIN_MEDIA);
  assert(queue.count == 0 && !queue.open);
  puts("跨頁多選、接續播放、追加、移除、清單結束及失敗回復通過");
}
