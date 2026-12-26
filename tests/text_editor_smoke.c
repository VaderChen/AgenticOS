/* 以一般 Linux 帳號經原生桌面編輯檔案，並核對衝突與磁碟格式。 */
#undef NDEBUG
#include "../linux/apps/text-editor.c"
#include "../linux/shell/shell-menu.c"
#include "../linux/ui/font.h"
#include "../linux/shell/quick-launch.h"
#include "../linux/apps/print-view.h"
#include "../linux/shell/desktop-open.h"
#include <assert.h>
#include <sys/stat.h>
#include <sys/xattr.h>

enum { WIDTH=960, HEIGHT=600, DESKTOP_HEIGHT=HEIGHT-LINUX_STATUS_HEIGHT };
static uint32_t frame[WIDTH*HEIGHT], pixels[WIDTH*HEIGHT];
void occlusion_begin(uint32_t *,int,int);
void occlusion_finish(uint32_t *);
void occlusion_draw_scene(void);
struct ControlRect occlusion_hint_box(enum WinId owner,unsigned title);

static void draw(const char *capture) {
  occlusion_begin(frame,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,DESKTOP_HEIGHT);
  occlusion_finish(pixels);
  if (!capture) return;
  FILE *out = fopen(capture,"wb");
  assert(out);
  fprintf(out,"P6\n%d %d\n255\n",WIDTH,HEIGHT);
  for (size_t i = 0; i < WIDTH*HEIGHT; ++i) {
    fputc(pixels[i]>>16&255,out);
    fputc(pixels[i]>>8&255,out);
    fputc(pixels[i]&255,out);
  }
  assert(!fclose(out));
}
static void press(unsigned key) {
  on_key(key,true);
  on_key(key,false);
}
static void ctrl(unsigned key) {
  on_key(KEY_LEFT_CTRL,true);
  press(key);
  on_key(KEY_LEFT_CTRL,false);
}
static void ctrl_shift(unsigned key) {
  on_key(KEY_LEFT_CTRL,true);
  on_key(KEY_LEFT_SHIFT,true);
  press(key);
  on_key(KEY_LEFT_SHIFT,false);
  on_key(KEY_LEFT_CTRL,false);
}
static void tap(enum WinId target,int x,int y) {
  const struct Window *w = window_get(target);
  assert(linux_surface_tap(w->x+2+x,w->y+36+y,WIDTH,DESKTOP_HEIGHT));
}
static void settle(void) {
  uint64_t deadline = hal.millis()+5000;
  while ((text_editor_pending() || files_fd() >= 0 || file_picker_fd() >= 0 ||
          file_picker_reap_pending()) && hal.millis()<deadline) {
    struct pollfd input[] = {{text_editor_fd(),text_editor_events(),0},{files_fd(),POLLIN,0},
                             {file_picker_fd(),POLLIN,0}};
    poll(input,3,15);
    text_editor_poll();
    files_poll();
    file_picker_poll();
  }
  assert(!text_editor_pending() && files_fd() < 0 && file_picker_fd() < 0 && !file_picker_reap_pending());
  for (int extra = 0; extra < 4; ++extra) {
    usleep(10000);
    files_poll();
  }
  draw(NULL);
}
static void position_event(void) {
  struct pollfd input[DESKTOP_OPEN_FDS+1];
  desktop_open_waiters(input);
  input[DESKTOP_OPEN_FDS] = (struct pollfd){text_editor_fd(),text_editor_events(),0};
  assert(poll(input,DESKTOP_OPEN_FDS+1,15) >= 0);
  desktop_open_poll(input,hal.millis(),true);
  text_editor_poll();
}
static void position_cli(char *const command[],const char *expected) {
  int output[2];
  assert(!pipe(output));
  pid_t child = fork();
  assert(child >= 0);
  if (!child) {
    close(output[0]);
    assert(dup2(output[1],STDOUT_FILENO) >= 0);
    close(output[1]);
    execv("/opt/agenticos/agenticos",command);
    _exit(127);
  }
  close(output[1]);
  int status = 0;
  pid_t stopped = 0;
  for (unsigned i = 0; i < 350 && !stopped; ++i) {
    position_event();
    stopped = waitpid(child,&status,WNOHANG);
  }
  assert(stopped == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
  char reply[1024];
  FILE *reader = fdopen(output[0],"r");
  assert(reader && fgets(reply,sizeof reply,reader) && !fclose(reader));
  assert(strstr(reply,expected));
  if (!strcmp(command[1],"--editor-position"))
    assert(!strstr(reply,"尚未儲存") && !strstr(reply,"Line 37") && !strstr(reply,"😀"));
}
static void expect_position(size_t line,size_t column) {
  assert(edit.cursor == edit.anchor && row_at(edit.cursor)+1 == line && column_at(edit.cursor)+1 == column);
}
static void verify_location(char *original) {
  char folder[] = "/tmp/editor-position-XXXXXX";
  assert(mkdtemp(folder));
  char path[128];
  snprintf(path,sizeof path,"%s/notes: 左\t右.txt",folder);
  FILE *source = fopen(path,"w");
  assert(source);
  for (unsigned i = 1; i <= 48; ++i) {
    if (i == 38) assert(fputs("欄\t😀字\r\n",source) >= 0);
    else assert(fprintf(source,"Line %u\r\n",i) > 0);
  }
  assert(!fclose(source));
  assert(text_editor_open(path));
  settle();
  ctrl(KEY_G);
  assert(search.locating && search.focus == LOCATION_TEXT && !keyboard_visible());
  clipboard_copy("38:4");
  ctrl(KEY_PASTE);
  press(KEY_ENTER);
  expect_position(38,4);
  assert(!strncmp(edit.text+edit.cursor,"字",strlen("字")));
  draw(getenv("AOS_POSITION_SCREENSHOT"));
  assert(edit.top > 0 && !edit.dirty && !history.count);
  desktop_select_input(1);
  ctrl(KEY_G);
  press(KEY_3);
  press(KEY_ENTER);
  expect_position(3,1);
  desktop_select_input(0);
  ctrl(KEY_G);
  clipboard_copy("38:4");
  ctrl(KEY_PASTE);
  press(KEY_ENTER);
  expect_position(38,4);
  ctrl(KEY_L);
  clipboard_copy("38:9");
  ctrl(KEY_PASTE);
  press(KEY_ENTER);
  assert(search.notice == T_text_location_range && search.locating);
  expect_position(38,4);
  press(KEY_ESCAPE);
  assert(!search.locating);

  ctrl(KEY_L);
  press(KEY_3); press(KEY_7); press(KEY_MINUS); press(KEY_3); press(KEY_8);
  press(KEY_ENTER);
  assert(!search.locating && edit.anchor == row_start(36) && edit.cursor == line_end(row_start(37)));
  const char *expected = "Line 37\n欄\t😀字";
  assert(selection_end()-selection_begin() == strlen(expected));
  assert(!memcmp(edit.text+selection_begin(),expected,strlen(expected)));
  assert(!edit.dirty && !history.count);
  struct EditorStats stats = editor_stats();
  assert(stats.lines == 2 && stats.chars == 12 && stats.row == 38 && stats.column == 5);
  for (int language = 0; language < 4; ++language) {
    desktop_set_language(language);
    struct EditorFooter wide = editor_footer(1024,600);
    assert(wide.box.w && strstr(wide.value,tr(T_text_selection_lines)) &&
           strstr(wide.value,tr(T_text_selection_chars)) && strstr(wide.value,"12"));
    for (int width = 190; width <= 900; width += 20) {
      struct EditorFooter f = editor_footer(width,400);
      if (f.box.w) assert(f.box.x >= 16 && f.box.x+text_width(f.value) <= width-16);
    }
  }
  desktop_set_language(1);
  assert(!strcmp(editor_footer(1024,600).value,"選取行數 2  字元數 12  ·  行 38  欄 5"));
  size_t anchor = edit.anchor, cursor = edit.cursor;
  assert(!text_editor_open_at(path,"38-37") && !text_editor_open_at(path,"1-50"));
  assert(edit.anchor == anchor && edit.cursor == cursor);
  assert(text_editor_open_at(path,"38-38"));
  assert(edit.anchor == row_start(37) && edit.cursor == line_end(edit.anchor));
  assert(text_editor_open_at(path,"49-49"));
  expect_position(49,1);
  assert(text_editor_open_at(path,"38:4"));
  expect_position(38,4);

  occlusion_begin(frame,WIDTH,HEIGHT);
  occlusion_draw_scene();
  struct ControlRect go = occlusion_hint_box(WIN_TEXT_EDITOR,T_text_location);
  const struct Window *w = window_get(WIN_TEXT_EDITOR);
  struct ControlRect jump = occlusion_hint_box(WIN_TEXT_EDITOR,T_text_caret_jump);
  assert(jump.w && jump.h && jump.y > go.y);
  tap(WIN_TEXT_EDITOR,jump.x-w->x-2+jump.w/2,jump.y-w->y-36+jump.h/2);
  assert(search.locating);
  press(KEY_ESCAPE);
  assert(go.w && go.h);
  tap(WIN_TEXT_EDITOR,go.x-w->x-2+go.w/2,go.y-w->y-36+go.h/2);
  assert(search.locating);
  press(KEY_ESCAPE);
  text_editor_insert("尚未儲存");
  struct EditorFooter dirty = editor_footer(320,400);
  assert(dirty.notice == T_text_unsaved && dirty.box.x >= 32+text_width(tr(dirty.notice)));
  assert(!editor_footer(32+text_width(tr(dirty.notice)),400).box.w);
  assert(editor_stats().chars == 0 && editor_stats().column == 8);
  assert(edit.dirty && history.count == 1);

  desktop_open_start();
  position_cli((char *const[]){"agenticos","--open-result","text-editor",path,"--at","0037-38",NULL},
               "\"location\":\"37-38\"");
  assert(edit.anchor == row_start(36) && edit.cursor == line_end(row_start(37)));
  assert(edit.dirty && history.count == 1);
  position_cli((char *const[]){"agenticos","--editor-position","--json",NULL},"\"anchor_line\":37");
  position_cli((char *const[]){"agenticos","--editor-position","--json",NULL},"\"selected\":true");
  position_cli((char *const[]){"agenticos","--editor-position",NULL},"37:1 → 38:9");
  position_cli((char *const[]){"agenticos","--editor-position","--json",NULL},"\"document_lines\":49");
  position_cli((char *const[]){"agenticos","--editor-position","--json",NULL},"\"selected_lines\":2");
  position_cli((char *const[]){"agenticos","--editor-position","--json",NULL},"\"selected_characters\":16");
  position_cli((char *const[]){"agenticos","--editor-position","--json",NULL},"\"selected_bytes\":31");
  edit.anchor = row_start(37);
  move_to(row_start(36),true);
  assert(editor_stats().lines == 1 && editor_stats().chars == 8);
  position_cli((char *const[]){"agenticos","--editor-position",NULL},"已選取 1 行，8 個字元，8 位元組");
  char legacy[TEXT_EDITOR_POSITION_REPLY];
  assert(text_editor_position_reply(legacy,sizeof legacy,2) && !strncmp(legacy,"v2\t38\t1\t",8));
  assert(!text_editor_position_reply(legacy,8,3));
  assert(text_editor_position(legacy,sizeof legacy) && !strncmp(legacy,"v1\t",3));
  position_cli((char *const[]){"agenticos","--open-result","text-editor",path,"--at","38:2",NULL},
               "\"desktop_acknowledged\":true");
  expect_position(38,2);
  assert(!edit.prompt && edit.dirty && strstr(edit.text,"尚未儲存"));
  position_cli((char *const[]){"agenticos","--editor-position","--json",NULL},"\"column\":2");
  assert(edit.dirty && history.count == 1);
  position_cli((char *const[]){"agenticos","--open-result","text-editor",original,"--at","2:2",NULL},
               "\"desktop_acknowledged\":true");
  assert(edit.prompt && !strcmp(edit.origin,path) && edit.dirty);
  position_cli((char *const[]){"agenticos","--editor-position","--json",NULL},"\"awaiting_confirmation\":true");
  press(KEY_ESCAPE);
  assert(!edit.prompt && edit.dirty && !strcmp(edit.origin,path));
  position_cli((char *const[]){"agenticos","--open-result","text-editor",original,"--at","2:2",NULL},
               "\"location\":\"2:2\"");
  press(KEY_RIGHT);
  press(KEY_ENTER);
  settle();
  expect_position(2,2);
  assert(!strcmp(edit.origin,original) && !edit.dirty && !history.count);
  position_cli((char *const[]){"agenticos","--editor-position","--json",NULL},"\"selected_lines\":0");
  position_cli((char *const[]){"agenticos","--editor-position","--json",NULL},"\"selected_characters\":0");
  position_cli((char *const[]){"agenticos","--editor-position","--json",NULL},"\"selected\":false");
  position_cli((char *const[]){"agenticos","--open-result","text-editor",path,"--at","37-38",NULL},
               "\"desktop_acknowledged\":true");
  settle();
  assert(edit.anchor == row_start(36) && edit.cursor == line_end(row_start(37)));
  text_editor_insert("替換");
  assert(strstr(edit.text,"Line 36\n替換\nLine 39\n"));
  ctrl(KEY_Z);
  assert(!edit.dirty && edit.anchor == row_start(36) && edit.cursor == line_end(row_start(37)));
  assert(text_editor_open_at(original,"2:2"));
  settle();
  expect_position(2,2);
  assert(!unlink(path) && !rmdir(folder));
  puts("文字編輯器行欄定位通過原生鍵鼠、UTF-8、CLI、未儲存提示與位置查閱驗證。");
  if (!getenv("AOS_POSITION_AGENT_FIXTURE")) return;
  FILE *ready = fopen("/tmp/editor-position-ready","w");
  assert(ready && !fclose(ready));
  uint64_t deadline = hal.millis()+50000;
  while (hal.millis() < deadline && access("/tmp/editor-position-done",F_OK)) position_event();
  assert(!access("/tmp/editor-position-done",F_OK));
  expect_position(2,1);
}
static void contents(const char *path,const char *expected) {
  size_t length = strlen(expected);
  char *bytes = malloc(length+1);
  FILE *file = fopen(path,"rb");
  assert(bytes && file && fread(bytes,1,length+1,file) == length);
  assert(!fclose(file) && !memcmp(bytes,expected,length));
  free(bytes);
}
static char picked[PATH_MAX];
static void selected_file(const char *path,void *context) {
  (void)context;
  snprintf(picked,sizeof picked,"%s",path);
}
static void verify_open_picker(const char *directory,const char *expected) {
  file_picker_open(WIN_FILES,directory,"txt",selected_file,NULL);
  settle();
  assert(window_focus() == WIN_FILE_PICKER);
  press(KEY_DOWN);
  press(KEY_ENTER);
  settle();
  assert(window_focus() == WIN_FILES && !strcmp(picked,expected));
  const char *packages = getenv("AOS_TEST_PACKAGES");
  if (!packages) return;
  file_picker_open_app(WIN_FILES,packages);
  settle();
  press(KEY_DOWN);
  press(KEY_ENTER);
  settle();
  assert(window_focus() == WIN_APP_REVIEW);
  press(KEY_ESCAPE);
  assert(window_focus() == WIN_FILES);
}

static void selected_many(const char *directory,const char *const *names,size_t count,void *context) {
  assert(!strcmp(directory,context));
  assert(count == 2 && !strcmp(names[0],"01.txt") && !strcmp(names[1],"02.txt"));
  strcpy(picked,directory);
}

static void reverse_tab(void) {
  on_key(KEY_LEFT_SHIFT,true);
  press(KEY_TAB);
  on_key(KEY_LEFT_SHIFT,false);
}

static void verify_picker_keyboard(void) {
  char folder[]="/tmp/agenticos-picker-XXXXXX";
  assert(mkdtemp(folder));
  const char names[][16]={".隱藏","01.txt","02.txt"};
  char paths[3][sizeof folder+sizeof names[0]];
  for (size_t i=0; i<3; ++i) {
    snprintf(paths[i],sizeof paths[i],"%s/%s",folder,names[i]);
    if (!i) assert(!mkdir(paths[i],0700));
    else {
      FILE *file=fopen(paths[i],"w");
      assert(file && !fclose(file));
    }
  }
  picked[0]=0;
  file_picker_open(WIN_FILES,folder,NULL,selected_file,NULL);
  settle();
  reverse_tab();
  assert(file_picker_editor() && !strcmp(file_picker_editor(),folder));
  press(KEY_TAB);
  assert(!file_picker_editor() && !keyboard_visible());
  press(KEY_TAB);
  on_key(KEY_SPACE,true);
  settle();
  on_key(KEY_SPACE,true);
  on_key(KEY_SPACE,false);
  settle();
  reverse_tab();
  press(KEY_HOME);
  press(KEY_TAB);
  press(KEY_TAB);
  press(KEY_TAB);
  draw(getenv("AOS_PICKER_FOCUS_SCREENSHOT"));
  press(KEY_SPACE);
  settle();
  assert(window_focus() == WIN_FILES && !strcmp(picked,paths[0]));

  picked[0]=0;
  file_picker_open_many(WIN_FILES,folder,"txt",2,selected_many,folder);
  settle();
  press(KEY_HOME);
  press(KEY_SPACE);
  press(KEY_DOWN);
  press(KEY_SPACE);
  press(KEY_TAB);
  press(KEY_TAB);
  press(KEY_TAB);
  press(KEY_ENTER);
  settle();
  assert(window_focus() == WIN_FILES && !strcmp(picked,folder));

  picked[0]=0;
  file_picker_open(WIN_FILES,folder,"txt",selected_file,NULL);
  settle();
  press(KEY_TAB);
  press(KEY_TAB);
  press(KEY_ENTER);
  assert(window_focus() == WIN_FILES && !*picked);

  file_picker_open(WIN_FILES,folder,NULL,selected_file,NULL);
  settle();
  reverse_tab();
  reverse_tab();
  press(KEY_SPACE);
  settle();
  press(KEY_SPACE);
  settle();
  press(KEY_TAB);
  assert(file_picker_editor() && !strcmp(file_picker_editor(),"/"));
  press(KEY_ESCAPE);
  assert(window_focus() == WIN_FILE_PICKER && !file_picker_editor());
  press(KEY_ESCAPE);
  assert(window_focus() == WIN_FILES);
  assert(!rmdir(paths[0]) && !unlink(paths[1]) && !unlink(paths[2]) && !rmdir(folder));
  puts("檔案選擇器以鍵盤切換隱藏檔、選取資料夾與多個檔案，取消後回到原視窗。");
}

static void launch_from_menu(void) {
  press(KEY_F10);
  for (int i=0; i<LENGTH(system_items); ++i) {
    if (menu.selection >= 0 && system_items[menu.selection].id == WIN_TEXT_EDITOR) break;
    press(KEY_DOWN);
  }
  assert(menu.selection >= 0 && system_items[menu.selection].id == WIN_TEXT_EDITOR);
  press(KEY_ENTER);
  assert(window_focus() == WIN_TEXT_EDITOR);
}
static void browse_to(const char *directory) {
  settle();
  assert(window_focus() == WIN_FILE_PICKER);
  ctrl(KEY_L);
  const char *input = file_picker_editor();
  assert(input);
  size_t length = strlen(input);
  for (size_t i = 0; i < length; ++i) press(KEY_BACKSPACE);
  assert(!*file_picker_editor());
  clipboard_copy(directory);
  ctrl(KEY_PASTE);
  occlusion_begin(frame,WIDTH,HEIGHT);
  occlusion_draw_scene();
  struct ControlRect go = occlusion_hint_box(WIN_FILE_PICKER,T_picker_go);
  const struct Window *picker = window_get(WIN_FILE_PICKER);
  assert(go.w == 40 && go.h == 36);
  tap(WIN_FILE_PICKER,go.x-picker->x-2+go.w/2,go.y-picker->y-36+go.h/2);
  settle();
  assert(window_focus() == WIN_FILE_PICKER && !file_picker_editor());
  press(KEY_DOWN);
  press(KEY_ENTER);
  settle();
  assert(window_focus() == WIN_TEXT_EDITOR);
}
static void verify_independent_editor(const char *path,const char *directory) {
  launch_from_menu();
  assert(edit.text && !*edit.text && !*edit.path && !edit.dirty);
  const char draft[] = "開會筆記\n確認開機流程與更新狀態。\n";
  clipboard_copy(draft);
  ctrl(KEY_PASTE);
  launch_from_menu();
  assert(edit.dirty && !strcmp(edit.text,draft));
  draw(getenv("AOS_EDITOR_LAUNCH_SCREENSHOT"));

  desktop_select_input(2);
  press(KEY_1);
  char preview[80] = "", state[WINDOWS_REPLY_LIMIT];
  desktop_input_preview(preview,sizeof preview);
  assert(*preview);
  assert(windows_request("minimize\ttext-editor",state,sizeof state));
  preview[0] = 0;
  desktop_input_preview(preview,sizeof preview);
  assert(window_get(WIN_TEXT_EDITOR)->minimized && !*preview);
  assert(!strcmp(edit.text,draft));
  assert(windows_request("focus\ttext-editor",state,sizeof state));
  assert(window_focus() == WIN_TEXT_EDITOR && !window_get(WIN_TEXT_EDITOR)->minimized);
  desktop_select_input(0);

  on_key(KEY_LEFT_ALT,true);
  press(KEY_F4);
  on_key(KEY_LEFT_ALT,false);
  assert(edit.prompt && edit.next_document == CLOSE_DOCUMENT && !strcmp(edit.text,draft));
  press(KEY_ESCAPE);
  assert(window_focus() == WIN_TEXT_EDITOR && !edit.prompt && edit.dirty && !strcmp(edit.text,draft));

  const struct Window *editor = window_get(WIN_TEXT_EDITOR);
  struct ControlRect button = toolbar_box(TOOL_NEW,editor->w-4);
  tap(WIN_TEXT_EDITOR,button.x+15,button.y+15);
  assert(edit.prompt && edit.next_document == NEW_DOCUMENT);
  press(KEY_ENTER);
  assert(!edit.prompt && !strcmp(edit.text,draft));

  ctrl(KEY_N);
  assert(edit.prompt && edit.next_document == NEW_DOCUMENT);
  press(KEY_LEFT);
  press(KEY_ENTER);
  settle();
  assert(window_focus() == WIN_FILE_PICKER && !strcmp(window_title(WIN_FILE_PICKER),tr(T_picker_save_document)));
  clipboard_copy("開會筆記.txt");
  ctrl(KEY_PASTE);
  press(KEY_ENTER);
  settle();
  assert(window_focus() == WIN_TEXT_EDITOR && edit.text && !*edit.text && !*edit.path && !edit.dirty);

  const char *home = getenv("HOME");
  assert(home);
  char saved[PATH_MAX], invalid[PATH_MAX], binary[PATH_MAX];
  assert(snprintf(saved,sizeof saved,"%s/開會筆記.txt",home) < (int)sizeof saved);
  contents(saved,draft);
  assert(snprintf(invalid,sizeof invalid,"%s/InvalidText",home) < (int)sizeof invalid);
  assert(!mkdir(invalid,0700));
  assert(snprintf(binary,sizeof binary,"%s/bad.bin",invalid) < (int)sizeof binary);
  FILE *bad = fopen(binary,"wb");
  assert(bad && fputc(0,bad) == 0 && !fclose(bad));

  press(KEY_A);
  button = toolbar_box(TOOL_OPEN,editor->w-4);
  tap(WIN_TEXT_EDITOR,button.x+12,button.y+15);
  browse_to(invalid);
  assert(edit.prompt && edit.next_document == OPEN_DOCUMENT);
  press(KEY_RIGHT);
  press(KEY_ENTER);
  settle();
  assert(edit.dirty && !strcmp(edit.text,"a") && !*edit.path && edit.status == T_text_plain_only);

  ctrl(KEY_O);
  browse_to(directory);
  assert(edit.prompt && edit.next_document == OPEN_DOCUMENT);
  press(KEY_ENTER);
  assert(!edit.prompt && edit.dirty && !strcmp(edit.text,"a"));

  ctrl(KEY_O);
  browse_to(directory);
  assert(edit.prompt && edit.next_document == OPEN_DOCUMENT);
  press(KEY_RIGHT);
  press(KEY_ENTER);
  settle();
  assert(!edit.prompt && !edit.dirty && !strcmp(edit.path,path) && !strcmp(edit.text,"external\n"));

  int original = editor->w, y = editor->y+120;
  assert(windows_press(editor->x+original-1,y,NULL));
  assert(windows_move(editor->x+editor->min_w-1,y,false));
  assert(editor->w == editor->min_w);
  int right = 0;
  unsigned labels[] = {T_text_new,T_open,T_text_find,T_print_send,T_picker_save_title,T_files_confirm};
  for (enum ToolbarAction action = TOOL_NEW; action < TOOL_ACTIONS; ++action) {
    struct ControlRect box = toolbar_box(action,editor->w-4);
    assert(box.x >= right && box.x+box.w <= editor->w-4);
    right = box.x+box.w;
    for (unsigned language = 0; language < UI_LANGUAGE_COUNT; ++language) {
      desktop_set_language(language);
      occlusion_begin(frame,WIDTH,HEIGHT);
      occlusion_draw_scene();
      struct ControlRect hint = occlusion_hint_box(WIN_TEXT_EDITOR,labels[action]);
      assert(box.w >= 36 && hint.x == editor->x+2+box.x && hint.y == editor->y+36+box.y);
      assert(hint.w == box.w && hint.h == box.h && *tr(labels[action]));
    }
  }
  desktop_set_language(1);
  contents(saved,draft);
  ctrl(KEY_W);
  assert(!window_get(WIN_TEXT_EDITOR)->open);
}

static void verify_search_position(const char *path) {
  text_editor_open_match(path,"^CAF[É]",TEXT_MATCH_CASE | TEXT_MATCH_REGEX);
  settle();
  assert(window_focus() == WIN_TEXT_EDITOR && edit.text && !edit.status && row_at(edit.cursor) == 1);
  FILE *file = fopen(path,"w");
  assert(file && fputs("上方\r\n新增一行\r\nCAFÉ 位於第三行\r\n",file) >= 0 && !fclose(file));
  text_editor_open_match(path,"^CAF[É]",TEXT_MATCH_CASE | TEXT_MATCH_REGEX);
  settle();
  assert(window_focus() == WIN_TEXT_EDITOR && edit.text && !edit.status);
  assert(row_at(edit.cursor) == 2 && edit.anchor == edit.cursor);
  assert(!strcmp(edit.text+edit.cursor,"CAFÉ 位於第三行\n"));

  text_editor_insert("測試 ");
  size_t saved_cursor = edit.cursor;
  text_editor_open_match(path,"café",0);
  assert(edit.dirty && !text_editor_pending() && edit.cursor == saved_cursor);
  assert(edit.status == T_text_search_dirty && strstr(edit.text,"測試 CAFÉ"));
  puts("搜尋結果的原生編輯定位、讀取前重新比對與未儲存內容保護通過。");
}

static void outdent_selection(void) {
  on_key(KEY_LEFT_SHIFT,true);
  press(KEY_TAB);
  on_key(KEY_LEFT_SHIFT,false);
}
static void line_key(unsigned key,bool duplicate) {
  on_key(KEY_LEFT_ALT,true);
  if (duplicate) on_key(KEY_LEFT_SHIFT,true);
  press(key);
  if (duplicate) on_key(KEY_LEFT_SHIFT,false);
  on_key(KEY_LEFT_ALT,false);
}
static void verify_agent_lines(void) {
  desktop_open_start();
  text_editor_show();
  bool ordering=getenv("AOS_EDITOR_ORDER_SMOKE")!=NULL;
  const char *draft = ordering ? "z\na\nz\nb" : "測試草稿  \t\n  第二行\n末行";
  text_editor_insert(draft);
  move_to(0,false);
  char stale[64], reply[TEXT_EDITOR_POSITION_REPLY];
  snprintf(stale,sizeof stale,"%s\tdelete",line_token());
  move_to(row_start(1),false);
  assert(!text_editor_line_request(stale,reply,sizeof reply));
  move_to(0,false);
  assert(!text_editor_line_request(stale,reply,sizeof reply));
  ctrl(KEY_F);
  assert(!strcmp(line_token(),"-"));
  press(KEY_ESCAPE);
  assert(!strcmp(edit.text,draft));
  if (ordering) ctrl(KEY_A);
  pid_t child=fork();
  assert(child>=0);
  if (!child) {
    execlp("python3","python3","/tests/editor_lines_mcp_smoke.py",(char *)NULL);
    _exit(127);
  }
  int status=0;
  pid_t stopped=0;
  for (unsigned i=0;i<1600 && !stopped;++i) {
    position_event();
    stopped=waitpid(child,&status,WNOHANG);
  }
  assert(stopped==child && WIFEXITED(status) && WEXITSTATUS(status)==0);
  assert(!strcmp(edit.text,draft) && edit.dirty && !edit.operation && !*edit.path);
  assert(text_editor_position_reply(reply,sizeof reply,3) && !strncmp(reply,"v3\t",3));
  assert(text_editor_position_reply(reply,sizeof reply,2) && !strncmp(reply,"v2\t",3));
  assert(text_editor_position(reply,sizeof reply) && !strncmp(reply,"v1\t",3));
  puts("前景草稿、位置核對、過期代碼及舊版位置協定通過。");
}

static void verify_line_actions(void) {
  char reply[SHORTCUT_REPLY_LIMIT];
  for (unsigned lang=0;lang<4;++lang) {
    desktop_set_language(lang);
    assert(quick_launch_shortcuts_request("list",reply,sizeof reply)>3);
    assert(strstr(reply,"document-insert-above\ttext-editor\t") && strstr(reply,"document-insert-below\ttext-editor\t"));
    assert(strstr(reply,"document-comment\ttext-editor\t") && strstr(reply,"document-trim-end\ttext-editor\t"));
    assert(strstr(reply,"document-indent\ttext-editor\t") && strstr(reply,"document-outdent\ttext-editor\t"));
    assert(strstr(reply,"document-join-lines\ttext-editor\t") && strstr(reply,"document-delete-lines\ttext-editor\t"));
  }
  desktop_set_language(1);
  assert(quick_launch_shortcuts_request("search\t合併行",reply,sizeof reply)>3 && strstr(reply,"Ctrl+J"));
  assert(quick_launch_shortcuts_request("search\t刪除整行",reply,sizeof reply)>3 && strstr(reply,"Ctrl+Shift+K"));
  text_editor_show();
  clipboard_copy("剪貼簿保留");
  const char *numbers="檔案10\r\n檔案02\n檔案2\n檔案100000000000000000000\n檔案0";
  text_editor_insert(numbers);
  ctrl(KEY_A);
  ctrl_shift(KEY_1);
  assert(!strcmp(edit.text,"檔案0\r\n檔案02\n檔案2\n檔案10\n檔案100000000000000000000"));
  ctrl_shift(KEY_2);
  assert(!strcmp(edit.text,"檔案100000000000000000000\r\n檔案10\n檔案02\n檔案2\n檔案0"));
  ctrl(KEY_Z);
  ctrl(KEY_Z);
  assert(!strcmp(edit.text,numbers));
  ctrl(KEY_A);
  const char *sample="頭\nb\r\na\n甲\r\nb\n尾";
  text_editor_insert(sample);
  ctrl_shift(KEY_R);
  assert(!strcmp(edit.text,sample) && edit.status==T_text_select_multiple_lines);
  edit.anchor=row_start(5);
  move_to(row_start(1),true);
  assert(!edit.status);
  ctrl_shift(KEY_U);
  assert(!strcmp(edit.text,"頭\na\r\nb\nb\r\n甲\n尾"));
  assert(edit.anchor==row_start(5) && edit.cursor==row_start(1));
  ctrl_shift(KEY_D);
  assert(!strcmp(edit.text,"頭\n甲\r\nb\nb\r\na\n尾"));
  ctrl_shift(KEY_R);
  assert(!strcmp(edit.text,"頭\na\r\nb\nb\r\n甲\n尾"));
  ctrl(KEY_Z);
  ctrl(KEY_Z);
  ctrl(KEY_Z);
  assert(!strcmp(edit.text,sample));
  ctrl_shift(KEY_B);
  assert(!strcmp(edit.text,"頭\nb\r\na\n甲\n尾"));
  assert(edit.anchor==row_start(4) && edit.cursor==row_start(1));
  ctrl(KEY_Z);
  assert(!strcmp(edit.text,sample));
  ctrl(KEY_A);
  text_editor_insert("a\n\na\nA\na ");
  ctrl(KEY_A);
  ctrl_shift(KEY_B);
  assert(!strcmp(edit.text,"a\n\nA\na "));
  ctrl_shift(KEY_U);
  assert(!strcmp(edit.text,"\nA\na\na "));
  ctrl(KEY_A);
  text_editor_insert("x\r\nx\r\n");
  ctrl(KEY_A);
  ctrl_shift(KEY_B);
  assert(!strcmp(edit.text,"x\r\n") && edit.cursor==3);
  ctrl(KEY_Z);
  assert(!strcmp(edit.text,"x\r\nx\r\n"));
  ctrl(KEY_A);
  const char original[] = "  甲 \t\n\t乙二\n   \n丙\n尾";
  text_editor_insert(original);
  edit.anchor=row_start(2);
  move_to(2,true);
  ctrl(KEY_SLASH);
  assert(!strcmp(edit.text,"  // 甲 \t\n\t// 乙二\n   \n丙\n尾"));
  assert(edit.cursor==2 && edit.anchor==row_start(2));
  ctrl(KEY_SLASH);
  assert(!strcmp(edit.text,original) && edit.anchor==row_start(2));
  ctrl_shift(KEY_J);
  assert(!strcmp(edit.text,"  甲\n\t乙二\n   \n丙\n尾"));
  assert(edit.cursor==2 && edit.anchor==row_start(2));
  ctrl(KEY_Z);
  assert(!strcmp(edit.text,original) && edit.cursor==2 && edit.anchor==row_start(2));
  move_to(row_start(1)-1,false);
  ctrl_shift(KEY_J);
  assert(edit.cursor==strlen("  甲") && edit.cursor==edit.anchor);
  ctrl(KEY_Z);
  ctrl(KEY_A);
  const char *script="#!/bin/sh\n  echo 1  \n\t# 說明\n  \n";
  text_editor_insert(script);
  strcpy(edit.name,"test.SH");
  ctrl(KEY_A);
  ctrl(KEY_SLASH);
  assert(!strcmp(edit.text,"#!/bin/sh\n  # echo 1  \n\t# # 說明\n  \n"));
  ctrl(KEY_SLASH);
  assert(!strcmp(edit.text,script));
  ctrl_shift(KEY_J);
  assert(!strcmp(edit.text,"#!/bin/sh\n  echo 1\n\t# 說明\n\n"));
  ctrl(KEY_Z);
  assert(!strcmp(edit.text,script));
  strcpy(edit.name,"statement.sql");
  move_to(row_start(1)+4,false);
  ctrl(KEY_SLASH);
  assert(!strncmp(edit.text+row_start(1),"  -- echo",9) && edit.cursor==row_start(1)+7);
  ctrl(KEY_Z);
  strcpy(edit.name,"settings.json");
  ctrl(KEY_SLASH);
  assert(!strcmp(edit.text,script) && edit.status==T_text_comment_unknown);
  edit.name[0]=0;
  ctrl(KEY_A);
  text_editor_insert("甲 \t\r\n  乙\t\r\n");
  ctrl(KEY_A);
  ctrl_shift(KEY_J);
  assert(!strcmp(edit.text,"甲\r\n  乙\r\n"));
  static char large[LIMIT+1];
  memset(large,'a',LIMIT);
  large[1]='\n';
  ctrl(KEY_A);
  text_editor_insert(large);
  ctrl(KEY_A);
  uint64_t before=history.revision;
  ctrl(KEY_SLASH);
  assert(edit.status==T_text_limit && history.revision==before && !strcmp(edit.text,large));
  ctrl(KEY_A);
  text_editor_insert(original);
  edit.anchor=row_start(2);
  move_to(2,true);
  ctrl(KEY_ENTER);
  assert(!strcmp(edit.text,"  甲 \t\n\t乙二\n\t\n   \n丙\n尾"));
  assert(edit.cursor==row_start(2)+1 && edit.anchor==edit.cursor);
  ctrl(KEY_Z);
  assert(!strcmp(edit.text,original) && edit.anchor==row_start(2) && edit.cursor==2);
  ctrl_shift(KEY_ENTER);
  assert(!strcmp(edit.text,"  \n  甲 \t\n\t乙二\n   \n丙\n尾") && edit.cursor==2);
  ctrl(KEY_Z);
  move_to(edit.length,false);
  ctrl(KEY_ENTER);
  assert(edit.cursor==edit.length && edit.text[edit.length-1]=='\n');
  ctrl(KEY_Z);
  assert(!strcmp(edit.text,original));
  move_to(2,false);
  ctrl(KEY_J);
  assert(!strcmp(edit.text,"  甲 乙二\n   \n丙\n尾") && edit.cursor==strlen("  甲"));
  ctrl(KEY_Z);
  assert(!strcmp(edit.text,original) && edit.cursor==2);
  edit.anchor=row_start(4);
  move_to(2,true);
  ctrl(KEY_J);
  assert(!strcmp(edit.text,"  甲 乙二 丙\n尾") && !edit.cursor && edit.anchor==line_end(0));
  ctrl(KEY_Z);
  assert(!strcmp(edit.text,original) && edit.cursor==2 && edit.anchor==row_start(4));
  ctrl_shift(KEY_K);
  assert(!strcmp(edit.text,"尾") && edit.cursor==edit.length && edit.cursor==edit.anchor);
  ctrl_shift(KEY_K);
  assert(!edit.length && !edit.cursor && !edit.anchor);
  ctrl(KEY_Z);
  ctrl(KEY_Z);
  assert(!strcmp(edit.text,original));
  ctrl(KEY_A);
  text_editor_insert("甲乙\n丙丁\n戊己\n");
  move_to(row_start(1)+strlen("丙"),false);
  ctrl_shift(KEY_K);
  assert(!strcmp(edit.text,"甲乙\n戊己\n") && edit.cursor==strlen("甲乙\n戊"));
  move_to(edit.length,false);
  ctrl_shift(KEY_K);
  assert(!strcmp(edit.text,"甲乙\n戊己") && edit.cursor==row_start(1));
  ctrl(KEY_J);
  ctrl(KEY_Z);
  assert(!strcmp(edit.text,"甲乙\n戊己\n"));
  ctrl_shift(KEY_Z);
  ctrl(KEY_F);
  ctrl(KEY_ENTER);
  ctrl_shift(KEY_ENTER);
  ctrl(KEY_J);
  ctrl_shift(KEY_K);
  assert(!strcmp(edit.text,"甲乙\n戊己"));
  press(KEY_ESCAPE);
  char clipboard[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(clipboard) && !strcmp(clipboard,"剪貼簿保留"));
  ctrl(KEY_W);
  press(KEY_RIGHT);
  press(KEY_ENTER);
  assert(!window_get(WIN_TEXT_EDITOR)->open);
  puts("切換註解、行尾清理、容量邊界、整行編輯、復原重做及四語快捷鍵查詢通過。");
}

static void verify_move_lines(void) {
  text_editor_show();
  clipboard_copy("剪貼簿保留");
  const char original[] = "甲\n乙二\n丙\n尾";
  text_editor_insert(original);
  edit.anchor = row_start(3);
  move_to(strlen("甲\n乙"),true);
  line_key(KEY_UP,false);
  assert(!strcmp(edit.text,"乙二\n丙\n甲\n尾") && edit.cursor == strlen("乙") && edit.anchor == row_start(2));
  line_key(KEY_UP,false);
  ctrl(KEY_Z);
  assert(!strcmp(edit.text,original) && edit.anchor == row_start(3));
  ctrl_shift(KEY_Z);
  assert(edit.cursor == strlen("乙") && edit.anchor == row_start(2));
  line_key(KEY_DOWN,false);
  line_key(KEY_DOWN,false);
  assert(!strcmp(edit.text,"甲\n尾\n乙二\n丙") && edit.anchor == edit.length);
  line_key(KEY_DOWN,true);
  assert(!strcmp(edit.text,"甲\n尾\n乙二\n丙\n乙二\n丙") && edit.anchor == edit.length);
  assert(edit.cursor == row_start(4)+strlen("乙"));
  ctrl(KEY_Z);
  line_key(KEY_UP,true);
  assert(edit.cursor == row_start(2)+strlen("乙") && edit.anchor == row_start(3)+strlen("丙"));
  assert(!strcmp(edit.text,"甲\n尾\n乙二\n丙\n乙二\n丙"));
  ctrl(KEY_A);
  text_editor_insert("a\na\n");
  move_to(0,false);
  line_key(KEY_DOWN,false);
  assert(edit.cursor == 2 && edit.anchor == 2);
  line_key(KEY_DOWN,false);
  assert(!strcmp(edit.text,"a\n\na") && edit.cursor == 3);
  move_to(2,false);
  line_key(KEY_UP,true);
  assert(!strcmp(edit.text,"a\n\n\na") && edit.cursor == 2);
  ctrl(KEY_F);
  line_key(KEY_DOWN,true);
  assert(!strcmp(edit.text,"a\n\n\na"));
  press(KEY_ESCAPE);
  char clipboard[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(clipboard) && !strcmp(clipboard,"剪貼簿保留"));
  ctrl(KEY_W);
  press(KEY_RIGHT);
  press(KEY_ENTER);
  assert(!window_get(WIN_TEXT_EDITOR)->open);
  puts("多行搬移與複製、檔尾、空行、反向選取和剪貼簿保護通過。");
}

static void verify_indent(void) {
  text_editor_show();
  const char original[] = "甲\n\n  乙\n丙";
  text_editor_insert(original);
  edit.anchor = row_start(3);
  move_to(0,true);
  press(KEY_TAB);
  assert(!strcmp(edit.text,"\t甲\n\n\t  乙\n丙") && !edit.cursor && edit.anchor == row_start(3));
  ctrl(KEY_Z);
  assert(!strcmp(edit.text,original) && !edit.cursor && edit.anchor == row_start(3));
  ctrl_shift(KEY_Z);
  assert(!strcmp(edit.text,"\t甲\n\n\t  乙\n丙") && !edit.cursor && edit.anchor == row_start(3));
  outdent_selection();
  assert(!strcmp(edit.text,original));
  outdent_selection();
  assert(!strcmp(edit.text,"甲\n\n乙\n丙") && !edit.cursor && edit.anchor == row_start(3));
  ctrl(KEY_A);
  text_editor_insert("     甲乙");
  move_to(2,false);
  ctrl(KEY_LEFTBRACE);
  assert(!strcmp(edit.text," 甲乙") && !edit.cursor && !edit.anchor);
  ctrl(KEY_RIGHTBRACE);
  assert(!strcmp(edit.text,"\t 甲乙") && edit.cursor == 1 && edit.anchor == 1);
  move_to(strlen("\t 甲"),false);
  press(KEY_TAB);
  assert(!strcmp(edit.text,"\t 甲\t乙"));
  ctrl(KEY_A);
  text_editor_insert("甲乙\n丙丁");
  edit.anchor = strlen("甲");
  move_to(strlen("甲乙\n丙"),true);
  press(KEY_TAB);
  assert(edit.anchor == strlen("\t甲") && edit.cursor == strlen("\t甲乙\n\t丙"));
  ctrl(KEY_Z);
  outdent_selection();
  ctrl_shift(KEY_Z);
  assert(!strcmp(edit.text,"\t甲乙\n\t丙丁"));
  char *full = malloc(LIMIT+1);
  assert(full);
  memset(full,'x',LIMIT);
  full[LIMIT] = 0;
  ctrl(KEY_A);
  text_editor_insert(full);
  ctrl(KEY_A);
  press(KEY_TAB);
  assert(edit.status == T_text_limit && edit.cursor == LIMIT && !edit.anchor && !strcmp(full,edit.text));
  line_key(KEY_DOWN,true);
  assert(edit.status == T_text_limit && !strcmp(full,edit.text));
  free(full);
  ctrl(KEY_Z);
  assert(!strcmp(edit.text,"\t甲乙\n\t丙丁"));
  ctrl(KEY_W);
  press(KEY_RIGHT);
  press(KEY_ENTER);
  assert(!window_get(WIN_TEXT_EDITOR)->open);
  puts("多行縮排、反向選取、復原重做及超限保護通過。");
}

static void verify_find_replace(void) {
  text_editor_show();
  const char original[] = "臺北\n臺北 101\nTAIPEI\n臺北車站\n台北\n日\n";
  clipboard_copy(original);
  ctrl(KEY_PASTE);
  ctrl(KEY_Z);
  assert(!edit.length && !edit.dirty);
  ctrl_shift(KEY_Z);
  assert(edit.dirty && !strcmp(edit.text,original));
  ctrl(KEY_F);
  assert(search.open && search.focus == FIND_TEXT && !keyboard_visible());
  clipboard_copy("臺北");
  ctrl(KEY_PASTE);
  assert(search.count == 3 && search.current == 1 && edit.anchor == 0);
  press(KEY_F3);
  assert(search.current == 2 && row_at(edit.anchor) == 1);
  ctrl_shift(KEY_G);
  assert(search.current == 1);
  ctrl_shift(KEY_G);
  assert(search.current == 3 && row_at(edit.anchor) == 3);
  const struct Window *editor = window_get(WIN_TEXT_EDITOR);
  struct ControlRect next = find_box(FIND_NEXT,editor->w-4);
  tap(WIN_TEXT_EDITOR,next.x+12,next.y+12);
  assert(search.current == 1);
  ctrl(KEY_A);
  ctrl(KEY_COPY);
  char clipboard[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(clipboard) && !strcmp(clipboard,"臺北"));
  press(KEY_BACKSPACE);
  desktop_select_input(1);
  press(KEY_A);
  press(KEY_ENTER);
  assert(!strcmp(search.query.text,"日") && search.count == 1);
  desktop_select_input(0);
  ctrl(KEY_A);
  clipboard_copy("taipei");
  ctrl(KEY_PASTE);
  assert(!search.count && !search.current);

  ctrl(KEY_H);
  clipboard_copy("臺北");
  ctrl(KEY_PASTE);
  press(KEY_TAB);
  assert(search.replacing && search.focus == REPLACE_TEXT);
  clipboard_copy("台北");
  ctrl(KEY_PASTE);
  draw(getenv("AOS_EDITOR_FIND_SCREENSHOT"));
  assert(windows_press(editor->x+editor->w-1,editor->y+120,NULL));
  assert(windows_move(editor->x+editor->min_w-1,editor->y+120,false));
  assert(editor->w == editor->min_w);
  int width = editor->w-4;
  assert(field_box(FIND_TEXT,width).w > 120 && field_box(REPLACE_TEXT,width).w > 140);
  for (unsigned language = 0; language < UI_LANGUAGE_COUNT; ++language) {
    desktop_set_language(language);
    assert(text_width(tr(T_text_replace_all))+8 <= find_box(REPLACE_ALL,width).w);
    draw(NULL);
  }
  desktop_set_language(1);
  struct ControlRect replace_one = find_box(REPLACE_ONE,editor->w-4);
  size_t previous_count = search.count;
  tap(WIN_TEXT_EDITOR,replace_one.x+20,replace_one.y+12);
  assert(search.count == previous_count-1 && search.focus == DOCUMENT);
  char intermediate[sizeof original];
  strcpy(intermediate,edit.text);
  ctrl_shift(KEY_ENTER);
  assert(!search.count && !strcmp(edit.text,"台北\n台北 101\nTAIPEI\n台北車站\n台北\n日\n"));
  ctrl(KEY_Z);
  assert(!strcmp(edit.text,intermediate) && search.count == 2);
  ctrl(KEY_Z);
  assert(!strcmp(edit.text,original));
  ctrl_shift(KEY_Z);
  ctrl_shift(KEY_Z);
  assert(!strstr(edit.text,"臺北"));
  press(KEY_ESCAPE);
  assert(!search.open && !text_editor_find_focused());
  ctrl(KEY_A);
  char *at_limit = malloc(LIMIT+1);
  assert(at_limit);
  memset(at_limit,'x',LIMIT);
  at_limit[LIMIT] = 0;
  text_editor_insert(at_limit);
  ctrl(KEY_H);
  clipboard_copy("x");
  ctrl(KEY_PASTE);
  press(KEY_TAB);
  ctrl(KEY_A);
  clipboard_copy("yy");
  ctrl(KEY_PASTE);
  ctrl_shift(KEY_ENTER);
  assert(edit.length == LIMIT && search.notice == T_text_limit && !strcmp(edit.text,at_limit));
  ctrl(KEY_A);
  press(KEY_BACKSPACE);
  ctrl_shift(KEY_ENTER);
  assert(!edit.length && !search.count);
  ctrl(KEY_Z);
  assert(!strcmp(edit.text,at_limit) && history.bytes <= HISTORY_BYTES);
  free(at_limit);
  ctrl(KEY_W);
  assert(edit.prompt);
  press(KEY_RIGHT);
  press(KEY_ENTER);
  assert(!window_get(WIN_TEXT_EDITOR)->open && !history.count);
  puts("文件內搜尋、輸入法、單筆與全部取代、復原重做，以及超限保護均通過。");
}

int main(int argc,char **argv) {
  assert(argc == 3 && getuid() != 0 && linux_font_load("/fonts") >= 2);
  char path[PATH_MAX];
  assert(realpath(argv[1],path));
  int attr = setxattr(path,"user.editor-test","ok",2,0);
  assert(!attr || errno == ENOTSUP);
  desktop_set_language(1);
  draw(NULL);
  window_close(WIN_WIFI);
  if (getenv("AOS_EDITOR_AGENT_SMOKE")) {
    verify_agent_lines();
    return 0;
  }
  if (getenv("AOS_LINE_ACTIONS_SMOKE")) {
    verify_line_actions();
    return 0;
  }
  if (getenv("AOS_POSITION_SMOKE")) {
    verify_location(path);
    window_close(WIN_TEXT_EDITOR);
    verify_find_replace();
    verify_indent();
    verify_move_lines();
    return 0;
  }
  if (getenv("AOS_TEXT_PRINT_SMOKE")) {
    assert(text_editor_open(path));
    settle();
    text_editor_insert("未儲存的列印內容");
    assert(edit.dirty && strstr(edit.text,"未儲存的列印內容"));
    occlusion_begin(frame,WIDTH,HEIGHT);
    occlusion_draw_scene();
    struct ControlRect icon=occlusion_hint_box(WIN_TEXT_EDITOR,T_print_send);
    assert(icon.w>0 && icon.h>0);
    ctrl(KEY_P);
    assert(window_focus()==WIN_PRINT);
    window_close(WIN_PRINT);
    print_view_poll();
    assert(window_focus()==WIN_TEXT_EDITOR && edit.dirty && strstr(edit.text,"未儲存的列印內容"));
    contents(path,"original\n臺北\n");
    const struct Window *editor=window_get(WIN_TEXT_EDITOR);
    tap(WIN_TEXT_EDITOR,icon.x-editor->x-2+icon.w/2,icon.y-editor->y-36+icon.h/2);
    assert(window_focus()==WIN_PRINT);
    keyboard_reset();
    assert(!window_get(WIN_PRINT)->open && edit.dirty);
    puts("編輯器列印快捷鍵、工具列、未儲存內容與鎖定清除通過。");
    return 0;
  }
  if (getenv("AOS_SEARCH_EDITOR_SMOKE")) {
    verify_search_position(path);
    return 0;
  }
  char folder[PATH_MAX];
  strcpy(folder,path);
  *strrchr(folder,'/') = 0;
  files_open_directory(folder);
  settle();
  press(KEY_DOWN);
  assert(files_can_transfer(FILE_INFO));
  press(KEY_ENTER);
  settle();
  const struct Window *files = window_get(WIN_FILES);
  occlusion_begin(frame,WIDTH,HEIGHT);
  occlusion_draw_scene();
  struct ControlRect edit_file=occlusion_hint_box(WIN_FILES,T_text_edit);
  assert(edit_file.w > 0 && edit_file.h > 0);
  tap(WIN_FILES,edit_file.x-files->x-2+edit_file.w/2,edit_file.y-files->y-36+edit_file.h/2);
  settle();
  assert(window_focus() == WIN_TEXT_EDITOR && !strcmp(edit.text,"original\n臺北\n"));
  assert(!keyboard_visible());

  ctrl(KEY_A);
  clipboard_copy("第一行\r\n臺北\n");
  ctrl(KEY_PASTE);
  assert(!strcmp(edit.text,"第一行\n臺北\n"));
  desktop_select_input(1);
  press(KEY_A);
  press(KEY_ENTER);
  assert(!strcmp(edit.text,"第一行\n臺北\n日"));
  desktop_select_input(0);
  on_key(KEY_LEFT_SHIFT,true);
  press(KEY_LEFT);
  on_key(KEY_LEFT_SHIFT,false);
  ctrl(KEY_COPY);
  char copied[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(copied) && !strcmp(copied,"日"));
  press(KEY_END);
  press(KEY_ENTER);
  draw(argv[2]);
  ctrl(KEY_S);
  settle();
  assert(!edit.dirty && edit.status == T_text_saved);
  contents(path,"\xef\xbb\xbf" "第一行\r\n臺北\r\n日\r\n");
  ctrl(KEY_Z);
  assert(edit.dirty && !strcmp(edit.text,"第一行\n臺北\n日"));
  ctrl_shift(KEY_Z);
  assert(!edit.dirty && !strcmp(edit.text,"第一行\n臺北\n日\n"));
  struct stat saved;
  assert(!stat(path,&saved) && (saved.st_mode&0777) == 0640);
  if (!attr) {
    char value[2];
    assert(getxattr(path,"user.editor-test",value,sizeof value) == 2 && !memcmp(value,"ok",2));
  }

  press(KEY_A);
  FILE *external = fopen(path,"wb");
  assert(external && fputs("external\n",external) >= 0 && !fclose(external));
  ctrl(KEY_S);
  settle();
  assert(edit.dirty && edit.status == T_text_changed && strstr(edit.text,"日\na"));
  contents(path,"external\n");

  char draft[CLIPBOARD_CAPACITY+257];
  memset(draft,'z',sizeof draft-1);
  draft[sizeof draft-1] = 0;
  text_editor_insert(draft);
  ctrl_shift(KEY_S);
  settle();
  assert(window_focus() == WIN_FILE_PICKER && file_picker_editor());
  window_close(WIN_FILE_PICKER);
  assert(window_focus() == WIN_TEXT_EDITOR && edit.dirty && edit.length > CLIPBOARD_CAPACITY);
  ctrl(KEY_S);
  settle();
  assert(window_focus() == WIN_FILE_PICKER && file_picker_editor());

  const char *original_name = strrchr(path,'/')+1;
  clipboard_copy(original_name);
  ctrl(KEY_PASTE);
  press(KEY_ENTER);
  settle();
  assert(window_focus() == WIN_FILE_PICKER && file_picker_editor() &&
         !strcmp(file_picker_editor(),original_name));
  const char *copy_folder = getenv("AOS_TEST_COPY_DIR");
  if (copy_folder) {
    ctrl(KEY_L);
    assert(file_picker_editor() && !strcmp(file_picker_editor(),folder));
    while (*file_picker_editor()) press(KEY_BACKSPACE);
    clipboard_copy(copy_folder);
    ctrl(KEY_PASTE);
    press(KEY_ENTER);
    settle();
    assert(window_focus() == WIN_FILE_PICKER);
    tap(WIN_FILE_PICKER,150,118);
    assert(file_picker_editor() && !strcmp(file_picker_editor(),original_name));
  } else copy_folder = folder;
  for (size_t i = 0; i < strlen(original_name); ++i) press(KEY_BACKSPACE);
  assert(!*file_picker_editor());
  clipboard_copy("復原副本.txt");
  ctrl(KEY_PASTE);
  draw(getenv("AOS_COPY_PICKER_SCREENSHOT"));
  press(KEY_TAB);
  assert(!file_picker_editor() && !keyboard_visible());
  for (int i=0; i<3; ++i) press(KEY_TAB);
  press(KEY_SPACE);
  settle();
  assert(window_focus() == WIN_TEXT_EDITOR && !edit.dirty && !edit.conflict && edit.status == T_text_saved);
  char copy[PATH_MAX], expected[sizeof draft+128];
  int count = snprintf(copy,sizeof copy,"%s/復原副本.txt",copy_folder);
  assert(count > 0 && (size_t)count < sizeof copy && !strcmp(edit.path,copy));
  snprintf(expected,sizeof expected,"\xef\xbb\xbf" "第一行\r\n臺北\r\n日\r\na%s",draft);
  contents(copy,expected);
  contents(path,"external\n");
  assert(!stat(copy,&saved) && (saved.st_mode&0777) == 0600);
  press(KEY_A);
  ctrl(KEY_S);
  settle();
  size_t length = strlen(expected);
  expected[length++] = 'a';
  expected[length] = 0;
  contents(copy,expected);
  contents(path,"external\n");

  press(KEY_A);
  ctrl(KEY_W);
  assert(edit.prompt && window_get(WIN_TEXT_EDITOR)->open);
  press(KEY_ENTER);
  assert(!edit.prompt && edit.dirty);
  ctrl(KEY_W);
  const struct Window *editor = window_get(WIN_TEXT_EDITOR);
  struct ControlRect discard = prompt_button(editor->w-4,editor->h-40,1);
  tap(WIN_TEXT_EDITOR,discard.x+16,discard.y+15);
  assert(!window_get(WIN_TEXT_EDITOR)->open && !edit.text);
  contents(copy,expected);
  contents(path,"external\n");
  verify_open_picker(folder,path);
  verify_picker_keyboard();
  verify_independent_editor(path,folder);
  verify_find_replace();
  verify_indent();
  verify_move_lines();
  verify_line_actions();
  puts("系統選單、新建與開啟、首次儲存、無效檔案草稿保護及另存副本均通過。");
}
