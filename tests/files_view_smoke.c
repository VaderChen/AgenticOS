/* 用正式畫布和非特權子程序測試檔案視窗。測試容器需有自己的 agenticos 帳號及示範目錄。 */
#undef NDEBUG
#include "../linux/files-view.c"
#include "../linux/font.h"
#include <assert.h>
#include <poll.h>
#include <sys/stat.h>
#include <time.h>

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t screen[WIDTH * HEIGHT], resolved[WIDTH * HEIGHT];
void occlusion_begin(uint32_t *, int, int);
void occlusion_finish(uint32_t *);

static uint64_t milliseconds(void) {
  struct timespec time;
  assert(!clock_gettime(CLOCK_MONOTONIC, &time));
  return (uint64_t)time.tv_sec * 1000 + (uint64_t)time.tv_nsec / 1000000;
}
const Hardware hal = {.millis = milliseconds};
void hardware_close(void) {}
void bluetooth_close(void) {}
void app_view_close(void) {}
void browser_close(void) {}
void terminal_close(bool vault) { assert(!vault); }
void vault_view_close(void) {}
void process_view_reset(void) {}
bool provider_close(void) { return true; }
bool power_waiting(void) { return false; }
const char *app_view_title(void) { return ""; }
bool app_view_prepare_web(int w, int h) { (void)w; (void)h; return false; }
bool keyboard_visible(void) { return false; }
char *plan_editor(void) { return NULL; }
int linux_edit_target(void) { return 0; }
bool app_opened(void) { return false; }
char *app_input(void) { return NULL; }
char *console_input(void) { return NULL; }
void app_language_changed(void) {}

static void finish(void) {
  uint64_t until = milliseconds() + 6000;
  while (child > 0 && milliseconds() < until) {
    struct pollfd event = {files_fd(), POLLIN, 0};
    poll(&event, 1, 20);
    files_poll();
  }
  assert(child == 0 && files_fd() == -1);
}

static void draw(enum WinId id, int w, int h) {
  assert(id == WIN_FILES);
  files_draw(w, h);
}

static void render(const char *name) {
  occlusion_begin(screen, WIDTH, HEIGHT);
  windows_draw(draw);
  occlusion_finish(resolved);
  if (!name) return;
  FILE *output = fopen(name, "wb");
  assert(output);
  fprintf(output, "P6\n%d %d\n255\n", WIDTH, HEIGHT);
  for (size_t i=0; i<WIDTH*HEIGHT; i++) {
    unsigned rgb=resolved[i];
    fputc(rgb>>16&255,output); fputc(rgb>>8&255,output); fputc(rgb&255,output);
  }
  assert(!fclose(output));
}

static void select_name(const char *name) {
  const struct Window *w = window_get(WIN_FILES);
  for (int i = 0; i < files->count; i++) {
    if (strcmp(name, files->view == TRASH ? files->entries[i].label : files->entries[i].name)) continue;
    if (i < files->top || i >= files->top+files->visible) {
      int next = i < files->top ? i : i-files->visible+1;
      assert(next <= last_row());
      files_scroll(next-files->top);
      render(NULL);
    }
    files_tap(200, TOP + (i - files->top) * ROW + 12, w->w - 4, w->h - 40);
    assert(files->selection == i);
    return;
  }
  assert(!"找不到測試檔案");
}

static void verify_streaming_search(void) {
  int pair[2], gate[2];
  assert(socketpair(AF_UNIX,SOCK_STREAM,0,pair) == 0 && pipe(gate) == 0);
  pid_t writer = fork();
  assert(writer >= 0);
  if (!writer) {
    close(pair[0]); close(gate[1]);
    const char header[] = "R\tf\t2f746d702f6d61746368\t";
    const char tail[] = "match\t/tmp\n";
    char next;
    assert(write(pair[1],header,sizeof header-1) == sizeof header-1);
    assert(read(gate[0],&next,1) == 1);
    assert(write(pair[1],tail,sizeof tail-1) == sizeof tail-1);
    assert(read(gate[0],&next,1) == 1);
    _exit(0);
  }
  close(pair[1]); close(gate[0]);
  assert(child <= 0 && fcntl(pair[0],F_SETFL,O_NONBLOCK) == 0);
  child = writer;
  stream = pair[0];
  files->request = SEARCH_FILES;
  files->view = SEARCH_RESULTS;
  files->bytes = 0;
  files->search_done = files->search_stopped = false;
  for (int part = 0; part < 2; part++) {
    struct pollfd event = {stream, POLLIN, 0};
    assert(poll(&event,1,3000) == 1);
    files_poll();
    assert(child == writer && !files->search_done);
    assert(files->match_count == part);
    if (!part) assert(write(gate[1],"1",1) == 1);
  }
  assert(!strcmp(files->matches[0].path,"/tmp/match"));
  search_action(SEARCH_STAY);
  finish();
  close(gate[1]);
  assert(files->search_stopped && files->match_count == 1);
  search_action(SEARCH_BACK);
  finish();
  assert(files->view == BROWSER && files->match_count == 0);
}

static void le32(unsigned char *out, unsigned value) {
  for (unsigned i = 0; i < 4; ++i) out[i] = (unsigned char)(value >> (8 * i));
}

static void verify_image_preview(void) {
  enum { SW = 1200, SH = 750, STRIDE = SW * 3 };
  char name[PATH_MAX];
  assert(make_path("風景照片",name,sizeof name));
  unsigned char bmp[54] = {'B','M',[10]=54,[14]=40,[26]=1,[28]=24};
  le32(bmp+2,sizeof bmp+SH*STRIDE);
  le32(bmp+18,SW);
  le32(bmp+22,SH);
  le32(bmp+34,SH*STRIDE);
  FILE *asset = fopen(name,"wb");
  assert(asset && fwrite(bmp,1,sizeof bmp,asset) == sizeof bmp);
  for (int y = 0; y < SH; ++y) {
    unsigned char row[STRIDE];
    for (int x = 0; x < SW; ++x) {
      row[x*3] = y < SH/3 ? 92 : 194;
      row[x*3+1] = x < SW/3 ? 185 : 124;
      row[x*3+2] = y < SH/2 ? 78 : 33;
    }
    assert(fwrite(row,1,sizeof row,asset) == sizeof row);
  }
  assert(fclose(asset) == 0);
  char link[PATH_MAX];
  assert(make_path("圖片捷徑",link,sizeof link));
  assert(symlink("風景照片",link) == 0);
  page(0);
  finish();
  render(NULL);
  select_name("風景照片");
  files_key(KEY_SPACE,true);
  finish();
  assert(files_image_visible() && !files->notice && !strcmp(files->preview_label,"風景照片"));
  assert(files->image.source_width == SW && files->image.source_height == SH);
  assert(files->image.width <= (unsigned)files->preview_w && files->image.height <= (unsigned)files->preview_h);
  assert(files->image.used == files->image.length && files->image.length > OUTPUT_BYTES);
  render(getenv("AOS_FILES_IMAGE_SCREENSHOT"));
  unsigned pixels, alpha;
  uint64_t revision;
  assert(linux_layer_info(&pixels,&alpha,&revision) == files->image.pixels);
  assert(pixels * sizeof(uint32_t) == files->image.length && !alpha && revision);
  files_key(KEY_SPACE,true);
  assert(!files->image.pixels && files->view == BROWSER);
  render(NULL);

  select_name("圖片捷徑");
  files_key(KEY_ENTER,true);
  finish();
  assert(files_image_visible() && !strcmp(files->preview_label,"圖片捷徑"));
  files_key(KEY_ESCAPE,true);
  files_find();
  assert(files_editor());
  snprintf(files_editor(),PATH_MAX,"風景照片");
  files_accept();
  finish();
  assert(files->view == SEARCH_RESULTS && files->match_count == 1);
  render(NULL);
  files_key(KEY_DOWN,true);
  files_key(KEY_ENTER,true);
  finish();
  assert(files_image_visible() && !strcmp(files->preview_label,"風景照片"));
  files_key(KEY_BACKSPACE,true);
  assert(!files->image.pixels && files->view == SEARCH_RESULTS && files->match_count == 1);
  files_key(KEY_ESCAPE,true);
  finish();
  assert(files->view == BROWSER);
}

static void verify_quick_preview(void) {
  char sandbox[PATH_MAX], file[PATH_MAX], name[32];
  assert(make_path("快速預覽測試",sandbox,sizeof sandbox) && mkdir(sandbox,0755) == 0);
  list(sandbox,0);
  finish();
  for (int i = 0; i < PAGE + 4; ++i) {
    snprintf(name,sizeof name,"%02d-item.txt",i);
    assert(make_path(name,file,sizeof file));
    if (i == 24) {
      assert(symlink("../風景照片",file) == 0);
      continue;
    }
    if (i == 26) {
      assert(symlink(".",file) == 0);
      continue;
    }
    FILE *out = fopen(file,"wb");
    assert(out);
    if (i == 25) assert(fputc(0,out) == 0);
    else assert(fprintf(out,"內容 #%02d\n",i) > 0);
    assert(fclose(out) == 0);
  }
  page(0);
  finish();
  render(NULL);
  select_name("23-item.txt");
  files_key(KEY_SPACE,true);
  finish();
  assert(files->view == TEXT && strstr(files->text,"#23"));
  files_key(KEY_RIGHT,true);
  assert(child > 0 && files->request == ADJACENT_PAGE && strstr(files->text,"#23"));
  render(NULL);
  finish();
  assert(files_image_visible() && files->start == PAGE && !strcmp(files->preview_label,"24-item.txt"));
  files_key(KEY_SPACE,true);
  assert(files->view == BROWSER && !strcmp(files->entries[files->selection].name,"24-item.txt"));
  render(NULL);

  files_key(KEY_SPACE,true);
  finish();
  const struct Window *window = window_get(WIN_FILES);
  int w = window->w - 4, h = window->h - 40;
  files_tap(preview_button_x(w,-1)+14,24,w,h);
  assert(files_image_visible() && child > 0 && files->request == ADJACENT_PAGE);
  render(NULL);
  finish();
  assert(files->view == TEXT && files->start == 0 && strstr(files->text,"#23"));
  files_tap(preview_button_x(w,1)+14,24,w,h);
  finish();
  assert(files_image_visible() && files->start == PAGE && !strcmp(files->preview_label,"24-item.txt"));
  render(getenv("AOS_FILES_QUICK_SCREENSHOT"));
  for (int i = 25; i <= 27; ++i) {
    files_key(KEY_RIGHT,true);
    finish();
    snprintf(name,sizeof name,"%02d-item.txt",i);
    assert(!strcmp(files->preview_label,name));
    if (i < 27) assert(files->view == PREVIEW_ITEM && files->notice == T_files_unsupported);
    else assert(files->view == TEXT && !files->notice && strstr(files->text,"#27"));
  }
  files_key(KEY_ESCAPE,true);
  assert(files->view == BROWSER);
  files_key(KEY_SPACE,true);
  assert(child > 0 && files->view == PREVIEW_ITEM);
  files_key(KEY_SPACE,true);
  finish();
  assert(files->view == BROWSER && !files->text && !files->image.pixels);

  files_find();
  assert(files_editor());
  snprintf(files_editor(),PATH_MAX,"item.txt");
  files_accept();
  finish();
  render(NULL);
  assert(files->view == SEARCH_RESULTS && files->match_count == PAGE + 4);
  const struct Window *search_window = window_get(WIN_FILES);
  files_tap(search_window->w-52,search_window->h-66,search_window->w-4,search_window->h-40);
  assert(!files->top && child <= 0);
  files_key(KEY_PAGEDOWN,true);
  assert(files->top == files->visible);
  files_key(KEY_PAGEUP,true);
  assert(!files->top);
  int index = 0;
  /* 搜尋以回報順序顯示。挑相鄰的兩個一般文字項目驗證切換。 */
  while (index + 1 < files->match_count) {
    int first = atoi(files->matches[index].name), next = atoi(files->matches[index+1].name);
    if ((first < 24 || first > 26) && (next < 24 || next > 26)) break;
    ++index;
  }
  assert(index + 1 < files->match_count);
  select_row(index);
  files_key(KEY_SPACE,true);
  finish();
  assert(files->view == TEXT && !strcmp(files->preview_label,files->matches[index].name));
  files_key(KEY_RIGHT,true);
  finish();
  assert(files->view == TEXT && !strcmp(files->preview_label,files->matches[index+1].name));
  files_key(KEY_ESCAPE,true);
  assert(files->view == SEARCH_RESULTS && files->selection == index + 1);
  files_key(KEY_ESCAPE,true);
  finish();
}

static int folder_index(const char *name) {
  for (int i = 0; i < files->tree_count; i++)
    if (files->tree[i].name && !strcmp(files->tree[i].name,name)) return i;
  return -1;
}

static void pick_folder(int index, bool disclosure, int w, int h) {
  struct ListView rows = folder_rows(h);
  int row = index-files->tree_top;
  assert(index >= 0 && row >= 0 && row < rows.rows);
  struct ControlRect r = list_view_row(rows,row);
  int x = r.x+tree_view_indent(r,files->tree[index].depth)+(disclosure ? 10 : 56);
  files_tap(x,r.y+ROW/2,w,h);
}

static void verify_collections(const char *home) {
  char path[PATH_MAX];
  for (int i = 0; i < PAGE+3; i++) {
    assert(snprintf(path,sizeof path,"%s/Projects/%02d-資料夾",home,i) > 0);
    assert(mkdir(path,0755) == 0);
  }
  assert(snprintf(path,sizeof path,"%s/Projects/link",home) > 0);
  assert(symlink("00-資料夾",path) == 0);
  list(".",0);
  finish();
  render(NULL);
  const struct Window *window = window_get(WIN_FILES);
  int w = window->w-4, h = window->h-40;
  assert(files->tree_count == 2 && !strcmp(files->dir,home));
  pick_folder(0,true,w,h);
  assert(child > 0 && files->request == FOLDERS);
  render(NULL);
  finish();
  assert(files->tree[0].expanded && folder_index("Documents") > 0);
  pick_folder(folder_index("Documents"),true,w,h);
  finish();
  int subfolder = folder_index("新資料夾");
  assert(subfolder > 0 && files->tree[subfolder].depth == 2);
  pick_folder(subfolder,false,w,h);
  finish();
  assert(!files->notice && strstr(files->dir,"/Documents/新資料夾") && files->tree[0].expanded);
  pick_folder(0,false,w,h);
  finish();
  assert(!strcmp(files->dir,home));
  render(NULL);
  pick_folder(folder_index("Projects"),true,w,h);
  finish();
  render(getenv("AOS_FILES_COLLECTION_SCREENSHOT"));
  struct ListView folders = folder_rows(h);
  struct ScrollBar tree = folder_bar(folders);
  assert(tree.last && folder_index("23-資料夾") >= 0 && folder_index("24-資料夾") < 0);
  int x = tree.track.x+tree.track.w/2, y = tree.thumb.y+4;
  files_tap(x,y,w,h);
  assert(files->scroll_target == SCROLL_TREE);
  assert(files_scroll_motion(tree.track.y+tree.track.h+1,false,w,h));
  assert(files->tree_top == (int)tree.last && files->top == 0);
  int more = 0;
  while (more < files->tree_count && !files->tree[more].next) more++;
  assert(more < files->tree_count && files->tree[more].next == PAGE);
  pick_folder(more,false,w,h);
  finish();
  assert(!files->notice && folder_index("24-資料夾") >= 0 && folder_index("link") < 0);
  files_scroll_at(x,folders.area.y,w,h,-TREE_LIMIT);
  assert(files->tree_top == 0 && files->top == 0);
  pick_folder(0,true,w,h);
  assert(files->tree_count == 2 && !files->tree[0].expanded);

  struct ScrollBar main = file_bar(w,h);
  assert(main.last > (size_t)last_row());
  files_scroll_tick(hal.millis()+SCROLLBAR_IDLE_MS);
  assert(!scroll_bar_visible(&files->main_scroll) && !scroll_bar_visible(&files->tree_scroll));
  x = main.track.x+main.track.w/2;
  y = main.thumb.y+4;
  files_scroll_hover(x,y,w,h);
  assert(scroll_bar_visible(&files->main_scroll) && !scroll_bar_visible(&files->tree_scroll));
  files_tap(x,y,w,h);
  assert(files->scroll_target == SCROLL_FILES);
  files_scroll_tick(hal.millis()+SCROLLBAR_IDLE_MS);
  assert(files->main_scroll.dragging && scroll_bar_visible(&files->main_scroll));
  assert(files_scroll_motion(main.track.y+main.track.h+1,true,w,h));
  assert(files->request == LIST && child > 0);
  int midway = main.track.y+(main.track.h-main.thumb.h)*2/3+4;
  size_t goal = scroll_bar_offset(main,midway,4);
  assert(files_scroll_motion(midway,false,w,h) && files->scroll_pending);
  finish();
  assert(!files->notice && files->start+(size_t)files->top == goal);
  render(NULL);
  main = file_bar(w,h);
  assert(files->scroll_target == SCROLL_NONE);
  files_tap(x,main.track.y,w,h);
  assert(files_scroll_motion(main.track.y,false,w,h));
  finish();
  assert(!files->top && !files->start);
  files_tap(w-52,h-28,w,h);
  assert(child <= 0 && !files->top && !files->start);

  int right = window->x+window->w-3, bottom = window->y+window->h-3;
  int old_rows = files->visible;
  assert(windows_press(right,bottom,NULL) && windows_move(right-400,bottom-280,false));
  render(NULL);
  w = window->w-4;
  h = window->h-40;
  assert(content_left(w) == 12 && files->visible > 0 && files->visible < old_rows && file_bar(w,h).last);
}

static void verify_preview_labels(void) {
  unsigned locale = desktop_locale();
  for (unsigned i = 0; i < UI_LANGUAGE_COUNT; i++) {
    desktop_set_language(i);
    struct ControlRect before = text_page_button(536,280,-1);
    struct ControlRect after = text_page_button(536,280,1);
    assert(before.w-36 >= text_width(tr(T_previous)) && after.w-36 >= text_width(tr(T_next)));
    assert(before.x+before.w < after.x && after.x+after.w < 536);
    int width = preview_button_width(868);
    assert(width-36 >= text_width(tr(T_files_preview_previous)) &&
           width-36 >= text_width(tr(T_files_preview_next)));
  }
  desktop_set_language(locale);
}

int main(int argc, char **argv) {
  assert(argc == 2);
  const char *home = argv[1];
  linux_font_load("/usr/share/fonts/agenticos");
  desktop_set_language(1);
  verify_preview_labels();
  assert(desktop_input_count() == 4 && !strcmp(desktop_input_name(3), "智慧注音"));
  desktop_select_input(3);
  assert(desktop_input_option() == 3);
  windows_size(WIDTH, HEIGHT - LINUX_STATUS_HEIGHT);
  window_open(WIN_FILES);
  files_open();
  assert(files_fd() >= 0);
  finish();
  assert(!files->notice && !strcmp(files->dir, home) && files->total > PAGE);
  assert(files->entries[0].kind == 'd');
  render(getenv("AOS_FILES_SCREENSHOT"));

  select_name("Documents");
  files_key(KEY_ENTER, true);
  finish();
  assert(strstr(files->dir, "/Documents") && files->count == 4);
  render(NULL);
  select_name("01-筆記.txt");
  files_key(KEY_ENTER, true);
  finish();
  assert(files->view == TEXT && strstr(files->text, "測試文字") && !files->truncated);
  render(NULL);
  files_key(KEY_ESCAPE, true);
  select_name("04-連結");
  files_key(KEY_ENTER, true);
  finish();
  assert(files->view == TEXT && strstr(files->text, "測試文字"));
  files_key(KEY_ESCAPE, true);
  select_name("02-受限.txt");
  files_key(KEY_ENTER, true);
  finish();
  assert(files->view == BROWSER && files->notice == T_files_permission);
  select_name("01-筆記.txt");
  files_key(KEY_F2, true);
  assert(files_editor());
  snprintf(files_editor(), PATH_MAX, "03-已存在.txt");
  files_accept();
  finish();
  assert(files->notice == T_files_exists && files_editor());
  snprintf(files_editor(), PATH_MAX, "中文檔名.txt");
  files_accept();
  finish();
  assert(files->view == BROWSER && !files->notice);
  select_name("中文檔名.txt");
  char path[PATH_MAX];
  assert(make_path("中文檔名.txt", path, sizeof path));
  struct stat entry;
  assert(!stat(path, &entry) && entry.st_uid != 0);

  const struct Window *w = window_get(WIN_FILES);
  render(NULL);
  /* 以視窗內的按鈕建立目錄，檢查磁碟上的擁有者。 */
  files_tap(content_left(w->w-4)+212,w->h-70,w->w-4,w->h-40);
  assert(files->view == NEW_FOLDER && files_editor());
  snprintf(files_editor(), PATH_MAX, "新資料夾");
  files_accept();
  finish();
  assert(make_path("新資料夾", path, sizeof path));
  assert(!stat(path, &entry) && S_ISDIR(entry.st_mode) && entry.st_uid != 0);

  render(NULL);
  select_name("中文檔名.txt");
  int row = files->selection - files->top;
  assert(files_context(200, TOP+row*ROW+12,w->w-4,w->h-40));
  files_transfer(FILE_COPY);
  assert(files_can_transfer(FILE_PASTE) && !files->cut);
  render(getenv("AOS_FILES_TRANSFER_SCREENSHOT"));
  select_name("新資料夾");
  files_key(KEY_ENTER, true);
  finish();
  files_tap(transfer_x(content_left(w->w-4),FILE_PASTE)+8,22,w->w-4,w->h-40);
  finish();
  assert(!files->notice && files->count == 1 && files_can_transfer(FILE_PASTE));
  char copied[PATH_MAX], original[PATH_MAX];
  assert(make_path("中文檔名.txt", copied, sizeof copied));
  assert(!stat(copied, &entry) && entry.st_uid != 0);
  files_key(KEY_BACKSPACE, true);
  finish();
  render(NULL);
  select_name("中文檔名.txt");
  assert(make_path("中文檔名.txt", original, sizeof original));
  files_transfer(FILE_CUT);
  select_name("新資料夾");
  files_key(KEY_ENTER, true);
  finish();
  files_transfer(FILE_PASTE);
  finish();
  assert(files->notice == T_files_exists && files->cut && !stat(original, &entry) && !stat(copied, &entry));
  render(NULL);
  select_name("中文檔名.txt");
  files_key(KEY_F2, true);
  snprintf(files_editor(), PATH_MAX, "另存.txt");
  files_accept();
  finish();
  files_transfer(FILE_PASTE);
  finish();
  assert(!files->notice && files->count == 2 && !files_can_transfer(FILE_PASTE));
  assert(stat(original, &entry) < 0 && errno == ENOENT && !stat(copied, &entry));

  render(NULL);
  select_name("中文檔名.txt");
  files_key(KEY_DELETE, true);
  finish();
  assert(stat(copied, &entry) < 0 && errno == ENOENT);
  files_tap(62,70,w->w-4,w->h-40);
  finish();
  assert(files->view == TRASH && files->count == 1);
  render(NULL);
  select_name("中文檔名.txt");
  assert(!strcmp(files->entries[files->selection].original, copied));
  render(getenv("AOS_FILES_TRASH_SCREENSHOT"));

  FILE *replacement = fopen(copied, "w");
  assert(replacement && fputs("new", replacement) >= 0 && fclose(replacement) == 0);
  files_key(KEY_ENTER, true);
  finish();
  assert(files->notice == T_files_exists && files->count == 1);
  replacement = fopen(copied, "r");
  assert(replacement && fgetc(replacement) == 'n' && fclose(replacement) == 0);
  assert(!unlink(copied));
  files_tap(content_left(w->w-4)+18,w->h-70,w->w-4,w->h-40);
  finish();
  assert(!files->notice && files->view == TRASH && files->count == 0);
  replacement = fopen(copied, "r");
  assert(replacement && fgetc(replacement) != 'n' && fclose(replacement) == 0);

  files_key(KEY_HOME, true);
  finish();
  render(NULL);
  int visible = files->visible;
  for (int i = 1; i <= 3; i++) {
    files_key(KEY_PAGEDOWN,true);
    finish();
    assert(files->start+(size_t)files->top == (size_t)i*visible);
  }
  assert(files->start > 0 && files->count > 0);
  files_key(KEY_PAGEUP,true);
  finish();
  assert(files->start+(size_t)files->top == (size_t)2*visible);

  files_find();
  assert(files->view == SEARCH_FORM && files_editor());
  snprintf(files_editor(),PATH_MAX,"中文檔名");
  files_accept();
  finish();
  assert(!files->notice && files->view == SEARCH_RESULTS && files->search_done && files->match_count == 1);
  assert(!strcmp(files->matches[0].path,copied));
  render(NULL);
  files_key(KEY_DOWN,true);
  files_find();
  assert(files->view == SEARCH_FORM);
  snprintf(files_editor(),PATH_MAX,"尚未送出的關鍵字");
  files_key(KEY_ESCAPE,true);
  assert(files->view == SEARCH_RESULTS && !strcmp(files->search_query,"中文檔名"));
  render(getenv("AOS_FILES_SEARCH_SCREENSHOT"));
  files_key(KEY_ENTER,true);
  finish();
  assert(files->view == TEXT && strstr(files->text,"測試文字"));
  files_key(KEY_ESCAPE,true);
  assert(files->view == SEARCH_RESULTS);
  files_tap(140,w->h-70,w->w-4,w->h-40);
  finish();
  assert(files->view == BROWSER && strstr(files->dir,"/Documents/新資料夾"));
  verify_streaming_search();
  verify_image_preview();
  verify_quick_preview();
  verify_collections(home);
  files_key(KEY_ESCAPE, true);
  assert(!files && !window_get(WIN_FILES)->open);
  puts("檔案視窗的操作、逐筆搜尋、快捷預覽、目錄樹、捲軸與縮放驗證通過。");
}
