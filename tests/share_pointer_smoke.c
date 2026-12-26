// 在獨立畫布測試正式的滑鼠事件、圖層判定、檔案總管及文字編輯器。
#undef NDEBUG
#include "../linux/files/files-view.c"
#include <assert.h>

enum { TEST_W=1600,TEST_H=900 };
static uint32_t pixels_test[TEST_W*TEST_H];
void occlusion_begin(uint32_t *,int,int);
void occlusion_draw_scene(void);
void share_terminal_fixture(void);

static void pointer_at(int x,int y,bool pressed) {
  linux_pointer(x,y+LINUX_STATUS_HEIGHT,pressed,true);
}

int main(void) {
  char dir[]="/tmp/share-pointer-XXXXXX",path[PATH_MAX];
  assert(geteuid()!=0 && mkdtemp(dir));
  assert(path_in(dir,"拖曳 測試.txt",path,sizeof path));
  FILE *fixture=fopen(path,"w");
  assert(fixture && fputs("分享檔案測試",fixture)>=0 && fclose(fixture)==0);
  linux_font_load("/usr/share/fonts/agenticos");
  windows_size(TEST_W,TEST_H-LINUX_STATUS_HEIGHT);
  occlusion_begin(pixels_test,TEST_W,TEST_H);
  linux_surface_draw(TEST_W,TEST_H-LINUX_STATUS_HEIGHT);
  window_close(WIN_WIFI);
  on_frame('@',"advanced");
  window_open(WIN_TEXT_EDITOR);
  assert(window_place(WIN_TEXT_EDITOR,WINDOW_RIGHT));
  assert(files_open_target(dir,true));
  assert(window_place(WIN_FILES,WINDOW_LEFT));
  for (int i=0; i<500 && files && files->child>0; i++) {
    struct pollfd p={files_fd(),POLLIN,0};
    poll(&p,1,15);
    files_poll();
    usleep(5000);
  }
  if (files) fprintf(stderr,"讀取目錄 %s, 項目 %d, 背景工作 %d, 提示 %d\n",files->dir,files->count,files->child,files->notice);
  assert(files && files->count==1 && !strcmp(files->dir,dir));
  occlusion_draw_scene();
  const struct Window *src=window_get(WIN_FILES),*dest=window_get(WIN_TEXT_EDITOR);
  struct ControlRect item=file_item_rect(file_items(src->w-4,src->h-40-FILES_TAB_STRIP),0);
  int x=src->x+2+item.x+32,y=src->y+36+FILES_TAB_STRIP+item.y+item.h/2;
  int tx=dest->x+dest->w/2,ty=dest->y+dest->h/2;
  int width=src->w-4, left=content_left(width);
  struct ControlRect share=airdrop_button(left,width);
  assert(share.w>0 && share.x>=transfer_button(left,FILE_PASTE).x+40);
  assert(share.x+share.w<=selection_info_button(width,true).x);
  int ax=src->x+2+share.x+10,ay=src->y+36+FILES_TAB_STRIP+share.y+12;
  pointer_at(ax,ay,false);
  pointer_at(ax,ay,true);
  pointer_at(ax,ay,false);
  assert(files->airdrop);
  for (int i=0;i<4;++i) {
    struct ControlRect opt=airdrop_option(left,width,i);
    assert(opt.w>=36);
    assert(opt.x+opt.w<=(i==3 ? selection_button(width-52,0).x : airdrop_option(left,width,i+1).x));
  }
  assert(!terminal_airdrop(NULL,NULL,0,DROP_FILES));
  occlusion_draw_scene();
  int cx=src->x+2+selection_button(width-52,0).x+10;
  pointer_at(cx,ay,true);
  pointer_at(cx,ay,false);
  assert(!files->airdrop && window_focus()==WIN_FILES);
  files->airdrop=true;
  struct ControlRect clip_drop=airdrop_option(left,width,1);
  assert(airdrop_tap(left,width,clip_drop.x+3,clip_drop.y+4));
  assert(files->confirmation==CONFIRM_DROP_CLIP && files->confirm_focus==CONFIRM_CANCEL_BUTTON);
  occlusion_draw_scene();
  finish_confirmation(false);
  assert(!files->confirmation && window_focus()==WIN_FILES);
  assert(shell_settings_open_page("airdrop"));
  assert(window_focus()==WIN_SETTINGS);
  occlusion_draw_scene();
  shell_settings_key(KEY_ESCAPE,true,false);
  window_close(WIN_SETTINGS);
  window_open(WIN_FILES);
  puts("AirDrop 工具列、傳送確認取消及設定頁通過");
  assert(window_at(x,y)==WIN_FILES && window_at(tx,ty)==WIN_TEXT_EDITOR);
  pointer_at(x,y,false);
  pointer_at(x,y,true);
  assert(transfer_drag.tab==files);
  pointer_at(tx,ty,true);
  fprintf(stderr,"跨窗第一個指標事件 %d，預期 %d\n",windows_drag_cursor(),POINTER_COPY);
  assert(windows_drag_cursor()==POINTER_COPY);
  on_key(KEY_ESCAPE,true);
  on_key(KEY_ESCAPE,false);
  pointer_at(tx,ty,false);
  assert(!transfer_drag.active && window_focus()==WIN_FILES && !text_editor_pending());
  pointer_at(x,y,false);
  pointer_at(x,y,true);
  pointer_at(x+18,y,true);
  assert(transfer_drag.active);
  pointer_at(tx,ty,true);
  assert(windows_drag_cursor()==POINTER_COPY);
  pointer_at(tx,ty,false);
  assert(!transfer_drag.active && window_focus()==WIN_TEXT_EDITOR);
  for (int i=0;i<500 && text_editor_pending();i++) { usleep(10000);text_editor_poll(); }
  const char *opened=text_editor_share_source();
  assert(opened && !strcmp(opened,path));
  assert(text_editor_key(KEY_A,true,false,true));
  char selected[128];
  assert(text_editor_share_selection(selected,sizeof selected) && !strcmp(selected,"分享檔案測試"));
  assert(!text_editor_share_selection(selected,5));
  assert(text_editor_receive_text("未儲存的文字",false) && text_editor_share_source());
  assert(text_editor_receive_text("未儲存的文字",true) && !text_editor_share_source());
  assert(text_editor_key(KEY_A,true,false,true));
  window_open(WIN_TERMINAL);
  assert(window_place(WIN_TERMINAL,WINDOW_LEFT));
  window_open(WIN_TEXT_EDITOR);
  occlusion_draw_scene();
  assert(window_at(x,y)==WIN_TERMINAL);
  on_key(KEY_LEFT_ALT,true);
  pointer_at(tx,ty,true);
  pointer_at(x,y,true);
  assert(windows_drag_cursor()==POINTER_COPY);
  on_key(KEY_ESCAPE,true);
  on_key(KEY_ESCAPE,false);
  pointer_at(x,y,false);
  on_key(KEY_LEFT_ALT,false);
  assert(text_editor_share_selection(selected,sizeof selected) && !strcmp(selected,"未儲存的文字"));
  puts("未儲存文字選取、跨窗拖放預覽與取消通過");
  window_open(WIN_TERMINAL);
  share_terminal_fixture();
  on_key(KEY_LEFT_ALT,true);
  pointer_at(x,y,true);
  pointer_at(tx,ty,true);
  assert(windows_drag_cursor()==POINTER_COPY);
  pointer_at(tx,ty,false);
  on_key(KEY_LEFT_ALT,false);
  assert(window_focus()==WIN_TEXT_EDITOR && text_editor_key(KEY_A,true,false,true));
  assert(text_editor_share_selection(selected,sizeof selected) && !strcmp(selected,"A 中"));
  puts("終端機選取文字拖入編輯器、隱藏字元與超長選取測試通過");
  clipboard_history_enable(true);
  assert(clipboard_copy("剪貼簿記錄") && clipboard_copy("保留目前內容"));
  window_open(WIN_CLIPBOARD_HISTORY);
  assert(window_place(WIN_CLIPBOARD_HISTORY,WINDOW_LEFT));
  occlusion_draw_scene();
  const struct Window *history=window_get(WIN_CLIPBOARD_HISTORY);
  x=history->x+80;
  y=history->y+36+96+43+20;
  assert(window_at(x,y)==WIN_CLIPBOARD_HISTORY);
  pointer_at(x,y,false);
  on_key(KEY_LEFT_ALT,true);
  pointer_at(x,y,true);
  pointer_at(tx,ty,true);
  assert(windows_drag_cursor()==POINTER_COPY);
  pointer_at(tx,ty,false);
  on_key(KEY_LEFT_ALT,false);
  assert(window_focus()==WIN_TEXT_EDITOR && text_editor_key(KEY_A,true,false,true));
  assert(text_editor_share_selection(selected,sizeof selected) && !strcmp(selected,"剪貼簿記錄"));
  char saved[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(saved) && !strcmp(saved,"保留目前內容"));
  clipboard_history_enable(false);
  puts("剪貼簿記錄拖入編輯器與原有剪貼簿保留通過");
  assert(!unlink(path) && !rmdir(dir));
  puts("檔案總管 → 文字編輯器，指標按下、拖曳、放開與檔案讀取通過");
}
