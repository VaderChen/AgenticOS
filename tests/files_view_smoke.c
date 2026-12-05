/* 用正式畫布和非特權子程序測試檔案視窗。測試容器需有自己的 agenticos 帳號及示範目錄。 */
#undef NDEBUG
#include "../linux/files-view.c"
#include "../linux/clipboard.h"
#include "../linux/font.h"
#include "../linux/installer/development.h"
#include "../linux/shell-menu.h"
#include <assert.h>
#include <poll.h>
#include <sys/mount.h>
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

static void finish(void) {
  uint64_t until = milliseconds() + 6000;
  while (files->child > 0 && milliseconds() < until) {
    struct pollfd event = {files_fd(), POLLIN, 0};
    poll(&event, 1, 20);
    files_poll();
  }
  assert(files->child == 0 && files_fd() == -1);
}

static void draw(enum WinId id, int w, int h) {
  assert(id == WIN_FILES);
  files_draw(w, h, false);
}

static void save_frame_size(const char *name, int height) {
  occlusion_finish(resolved);
  if (!name) return;
  FILE *output = fopen(name, "wb");
  assert(output);
  fprintf(output, "P6\n%d %d\n255\n", WIDTH, height);
  for (size_t i=0; i<(size_t)WIDTH*height; i++) {
    unsigned rgb=resolved[i];
    fputc(rgb>>16&255,output); fputc(rgb>>8&255,output); fputc(rgb&255,output);
  }
  assert(!fclose(output));
}
static void save_frame(const char *name) { save_frame_size(name,HEIGHT); }
static void render(const char *name) {
  occlusion_begin(screen, WIDTH, HEIGHT);
  windows_draw(draw);
  save_frame(name);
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
    int width = w->w-4, height = w->h-40-FILES_TAB_STRIP;
    struct ListView list = file_rows(width,height);
    files_tap(list.area.x+40,list.area.y+(i-files->top)*ROW+12,width,height);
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
  assert(files->child <= 0 && fcntl(pair[0],F_SETFL,O_NONBLOCK) == 0);
  files->child = writer;
  files->stream = pair[0];
  files->request = SEARCH_FILES;
  files->view = SEARCH_RESULTS;
  files->bytes = 0;
  files->search_done = files->search_stopped = false;
  for (int part = 0; part < 2; part++) {
    struct pollfd event = {files->stream, POLLIN, 0};
    assert(poll(&event,1,3000) == 1);
    files_poll();
    assert(files->child == writer && !files->search_done);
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
  assert(files->child > 0 && files->request == ADJACENT_PAGE && strstr(files->text,"#23"));
  render(NULL);
  finish();
  assert(files_image_visible() && files->start == PAGE && !strcmp(files->preview_label,"24-item.txt"));
  files_key(KEY_SPACE,true);
  assert(files->view == BROWSER && !strcmp(files->entries[files->selection].name,"24-item.txt"));
  render(NULL);

  files_key(KEY_SPACE,true);
  finish();
  const struct Window *window = window_get(WIN_FILES);
  int w = window->w - 4, h = window->h - 40-FILES_TAB_STRIP;
  files_tap(preview_button_x(w,-1)+14,24,w,h);
  assert(files_image_visible() && files->child > 0 && files->request == ADJACENT_PAGE);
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
  assert(files->child > 0 && files->view == PREVIEW_ITEM);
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
  files_tap(search_window->w-52,search_window->h-66-FILES_TAB_STRIP,search_window->w-4,search_window->h-40-FILES_TAB_STRIP);
  assert(!files->top && files->child <= 0);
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
  for (int i = 0; i < workspace.tree_count; i++)
    if (workspace.tree[i].name && !strcmp(workspace.tree[i].name,name)) return i;
  return -1;
}

static struct ControlRect visible_sidebar_row(int index, int w, int h) {
  struct ListView rows = folder_rows(h);
  int row = index-workspace.tree_top;
  if (row < 0 || row >= rows.rows) {
    int lines = row < 0 ? row : row-rows.rows+1;
    files_scroll_at(rows.area.x+8,rows.area.y+8,w,h,lines);
    row = index-workspace.tree_top;
  }
  assert(index >= 0 && row >= 0 && row < rows.rows);
  return list_view_row(rows,row);
}

static void pick_folder(int index, bool disclosure, int w, int h) {
  assert(index >= 0);
  struct ControlRect r = visible_sidebar_row(index+tree_start(),w,h);
  int x = r.x+tree_view_indent(r,workspace.tree[index].depth)+(disclosure ? 10 : 56);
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
  int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
  assert(workspace.tree_count == 2 && !strcmp(files->dir,home));
  pick_folder(0,true,w,h);
  assert(files->child > 0 && files->request == FOLDERS);
  render(NULL);
  finish();
  assert(workspace.tree[0].expanded && folder_index("Documents") > 0);
  pick_folder(folder_index("Documents"),true,w,h);
  finish();
  int subfolder = folder_index("新資料夾");
  assert(subfolder > 0 && workspace.tree[subfolder].depth == 2);
  pick_folder(subfolder,false,w,h);
  finish();
  assert(!files->notice && strstr(files->dir,"/Documents/新資料夾") && workspace.tree[0].expanded);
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
  assert(workspace.tree_top == (int)tree.last && files->top == 0);
  int more = 0;
  while (more < workspace.tree_count && !workspace.tree[more].next) more++;
  assert(more < workspace.tree_count && workspace.tree[more].next == PAGE);
  pick_folder(more,false,w,h);
  finish();
  assert(!files->notice && folder_index("24-資料夾") >= 0 && folder_index("link") < 0);
  files_scroll_at(x,folders.area.y,w,h,-TREE_LIMIT);
  assert(workspace.tree_top == 0 && files->top == 0);
  pick_folder(0,true,w,h);
  assert(workspace.tree_count == 2 && !workspace.tree[0].expanded);

  struct ScrollBar main = file_bar(w,h);
  assert(main.last > (size_t)last_row());
  files_scroll_tick(hal.millis()+SCROLLBAR_IDLE_MS);
  assert(!scroll_bar_visible(&files->main_scroll) && !scroll_bar_visible(&workspace.tree_scroll));
  x = main.track.x+main.track.w/2;
  y = main.thumb.y+4;
  files_scroll_hover(x,y,w,h);
  assert(scroll_bar_visible(&files->main_scroll) && !scroll_bar_visible(&workspace.tree_scroll));
  files_tap(x,y,w,h);
  assert(files->scroll_target == SCROLL_FILES);
  files_scroll_tick(hal.millis()+SCROLLBAR_IDLE_MS);
  assert(files->main_scroll.dragging && scroll_bar_visible(&files->main_scroll));
  assert(files_scroll_motion(main.track.y+main.track.h+1,true,w,h));
  assert(files->request == LIST && files->child > 0);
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
  assert(files->child <= 0 && !files->top && !files->start);

  int right = window->x+window->w-3, bottom = window->y+window->h-3;
  int old_rows = files->visible;
  assert(windows_press(right,bottom,NULL) && windows_move(right-400,bottom-280,false));
  render(NULL);
  w = window->w-4;
  h = window->h-40-FILES_TAB_STRIP;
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

static void verify_properties(const char *home) {
  char original[PATH_MAX], path[PATH_MAX], moved[PATH_MAX], large[PATH_MAX], payload[PATH_MAX];
  assert(snprintf(original,sizeof original,"%s/Inspect",home)>0);
  assert(mkdir(original,0755)==0);
  assert(snprintf(path,sizeof path,"%s/使用量.txt",original)>0);
  int fd = open(path,O_CREAT|O_RDWR|O_EXCL,0640);
  assert(fd>=0 && ftruncate(fd,4*1024*1024)==0 && pwrite(fd,"used",4,0)==4 && !close(fd));
  struct stat sparse, dir, target;
  assert(!lstat(path,&sparse));
  char linked[PATH_MAX], symlink_path[PATH_MAX];
  assert(snprintf(linked,sizeof linked,"%s/hard-link",original)>0 && !link(path,linked));
  assert(snprintf(symlink_path,sizeof symlink_path,"%s/missing-link",original)>0);
  assert(!symlink("不存在\n測試",symlink_path) && !lstat(symlink_path,&target));
  assert(snprintf(large,sizeof large,"%s/最大的\t資料夾",original)>0 && !mkdir(large,0755));
  assert(snprintf(payload,sizeof payload,"%s/內容",large)>0);
  fd = open(payload,O_CREAT|O_WRONLY|O_EXCL,0644);
  char chunk[4096];
  memset(chunk,'x',sizeof chunk);
  assert(fd >= 0);
  for (int i = 0; i < 16; ++i) assert(write(fd,chunk,sizeof chunk) == (ssize_t)sizeof chunk);
  assert(!fsync(fd) && !close(fd));
  for (int i = 0; i < 15; ++i) {
    char empty[PATH_MAX];
    assert(snprintf(empty,sizeof empty,"%s/空白-%02d",original,i)>0);
    assert((fd=open(empty,O_CREAT|O_WRONLY|O_EXCL,0644)) >= 0 && !close(fd));
  }
  struct stat large_dir, large_file;
  assert(!stat(original,&dir) && !stat(large,&large_dir) && !stat(payload,&large_file));
  uint64_t dir_bytes = ((uint64_t)large_dir.st_blocks+(uint64_t)large_file.st_blocks)*512;
  uint64_t expected = ((uint64_t)sparse.st_blocks+(uint64_t)dir.st_blocks+(uint64_t)target.st_blocks)*512+dir_bytes;
  list(original,0);
  finish();
  render(NULL);
  select_name("使用量.txt");
  int index = files->selection;
  files_show_info();
  assert(files->view==PROPERTIES && files->info && files->child>0);
  finish();
  assert(!files->notice && files->info->kind=='f');
  assert(strtoull(files->info->values[INFO_SIZE],NULL,10)==4*1024*1024);
  assert(strtoull(files->info->values[INFO_ALLOCATED],NULL,10)==(uint64_t)sparse.st_blocks*512);
  assert(!strcmp(files->info->values[INFO_LINKS],"2") && strstr(files->info->values[INFO_MODE],"(0640)"));
  assert(!strcmp(files->info->values[INFO_LOCATION],path) && *files->info->values[INFO_MODIFIED]);
  render(getenv("AOS_FILES_INFO_SCREENSHOT"));
  const struct Window *window = window_get(WIN_FILES);
  int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
  files_tap(22,h-28,w,h);
  char clipboard_value[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(clipboard_value) && !strcmp(clipboard_value,path));
  files_key(KEY_END,true);
  assert(files->info->top > 0);
  files_key(KEY_ESCAPE,true);
  assert(files->view==BROWSER && files->selection==index && !files->info);
  select_name("missing-link");
  files_transfer(FILE_INFO);
  finish();
  assert(files->info->kind=='l' && !strcmp(files->info->values[INFO_TARGET],"不存在�測試"));
  files_key(KEY_ESCAPE,true);

  files_find();
  snprintf(files_editor(),PATH_MAX,"使用量");
  files_accept();
  finish();
  assert(files->view==SEARCH_RESULTS && files->match_count==1);
  render(NULL);
  assert(files_context(150,TOP+8,w,h));
  files_show_info();
  finish();
  assert(files->info->kind=='f' && !strcmp(files->info->values[INFO_LOCATION],path));
  files_key(KEY_ESCAPE,true);
  assert(files->view==SEARCH_RESULTS && files->selection==0);
  files_key(KEY_ESCAPE,true);
  finish();

  list(".",0);
  finish();
  render(NULL);
  select_name("Inspect");
  files_show_info();
  finish();
  assert(can_measure_folder());
  struct ControlRect button = measure_button(w,h);
  files_tap(button.x+8,button.y+8,w,h);
  assert(files->request==INFO_USAGE && files->child>0);
  finish();
  assert(!files->notice && files->info->measured && files->info->usage[USAGE_BYTES]==expected);
  assert(files->info->usage[USAGE_ITEMS]==19 && !files->info->usage[USAGE_ERRORS]);
  bool summary_only = getenv("AOS_FILES_USAGE_SUMMARY_ONLY") != NULL;
  if (summary_only) assert(!files->info->rank && !files->info->show_rank);
  else {
    assert(files->info->show_rank && files->info->rank && files->info->rank->count == USAGE_RANK_LIMIT);
    struct UsageRank *rank = files->info->rank;
    assert(rank->items[0].kind == 'd' && rank->items[0].bytes == dir_bytes);
    assert(!strcmp(rank->items[0].name,"最大的\t資料夾") && !strcmp(rank->items[0].label,"最大的�資料夾"));
    char invalid_header[] = "U\t12\t1\t0\t0\t0";
    assert(!read_usage(invalid_header,"R\nd\t12\t2e2e\t..\n"));
    assert(files->info->rank == rank && files->info->usage[USAGE_BYTES] == expected);
    render(getenv("AOS_FILES_USAGE_RANK_SCREENSHOT"));
    files_key(KEY_END,true);
    assert(rank->top > 0);
    files_key(KEY_HOME,true);
    assert(rank->top == 0);
    struct ListView ranked = info_list(w,h);
    struct ControlRect row = list_view_row(ranked,0);
    files_tap(row.x+14,row.y+10,w,h);
    finish();
    assert(tab_count == 2 && files->view == BROWSER && !strcmp(files->dir,large));
    files_tab_key(KEY_W,true,false);
    assert(files->view == PROPERTIES && files->info->rank == rank && files->info->show_rank);
    int file = 1;
    while (file < rank->count && rank->items[file].kind != 'f') ++file;
    assert(file < rank->count && file < ranked.rows);
    struct ControlRect copy = rank_action(list_view_row(ranked,file));
    files_tap(copy.x+8,copy.y+8,w,h);
    assert(clipboard_paste(clipboard_value));
    char copied[PATH_MAX];
    assert(snprintf(copied,sizeof copied,"%s/%s",original,rank->items[file].name)>0);
    assert(!strcmp(clipboard_value,copied));
    while (rank->selected > 0) files_key(KEY_UP,true);
    files_key(KEY_ENTER,true);
    finish();
    assert(tab_count == 2 && !strcmp(files->dir,large));
    files_tab_key(KEY_W,true,false);
    files_key(KEY_ESCAPE,true);
    assert(files->view == PROPERTIES && !files->info->show_rank && files->info->rank == rank);
    button = measure_button(w,h);
    files_tap(button.x+8,button.y+8,w,h);
    assert(files->info->show_rank && files->child <= 0);
  }
  measure_folder();
  assert(files->child>0 && files->request==INFO_USAGE);
  struct ControlRect cancel = measure_button(w,h);
  files_tap(cancel.x+8,cancel.y+8,w,h);
  assert(files->request_cancelled);
  finish();
  assert(files->view==PROPERTIES && files->info->measured && !files->notice);
  assert(snprintf(moved,sizeof moved,"%s/RenamedInspect",home)>0);
  assert(!rename(original,moved) && !mkdir(original,0755));
  measure_folder();
  finish();
  assert(files->notice==T_files_info_changed && files->info->usage[USAGE_BYTES]==expected);
  if (!summary_only) {
    assert(files->info->show_rank && files->info->rank->items[0].bytes == dir_bytes);
    files_key(KEY_ESCAPE,true);
    assert(files->view == PROPERTIES && !files->info->show_rank);
  }
  files_key(KEY_ESCAPE,true);
  files_show_info();
  assert(files->child>0 && files->info);
  files_key(KEY_ESCAPE,true);
  finish();
  assert(files->view==BROWSER && !files->info);
  assert(!rmdir(original));
}

static void verify_zip_ui(const char *home) {
  char projects[PATH_MAX], folder[PATH_MAX], path[PATH_MAX];
  assert(snprintf(projects,sizeof projects,"%s/Projects",home)>0);
  assert(snprintf(folder,sizeof folder,"%s/ArchiveSource",projects)>0 && !mkdir(folder,0755));
  for (int i = 0; i < 35; ++i) {
    assert(snprintf(path,sizeof path,"%s/item-%02d.txt",folder,i)>0);
    FILE *file = fopen(path,"w");
    assert(file && fputs("ZIP 測試內容\n",file)>=0 && !fclose(file));
  }
  list(projects,0);
  finish();
  render(NULL);
  select_name("ArchiveSource");
  assert(files_can_transfer(FILE_ZIP_PACK) && !files_can_transfer(FILE_ZIP_UNPACK));
  files_transfer(FILE_ZIP_PACK);
  assert(files->request==ZIP_PACK && files->child>0);
  finish();
  assert(files->notice==T_files_zip_created && make_path("ArchiveSource.zip",path,sizeof path));
  struct stat entry;
  assert(!stat(path,&entry) && S_ISREG(entry.st_mode));
  render(NULL);
  select_name("ArchiveSource.zip");
  int selected = files->selection;
  files_key(KEY_ENTER,true);
  assert(files->view==ZIP_CONTENT && files->request==ZIP_LIST && files->child>0);
  finish();
  assert(!files->notice && files->zip->total==36 && files->zip->count==PAGE);
  assert(files->zip->rows[0].kind=='d');
  render(getenv("AOS_FILES_ZIP_SCREENSHOT"));
  files_key(KEY_END,true);
  finish();
  assert(files->zip->first+(size_t)files->zip->top==36-(size_t)files->zip->visible);
  files_key(KEY_ESCAPE,true);
  assert(!files->zip && files->view==BROWSER && files->selection==selected);
  files_key(KEY_ENTER,true);
  finish();
  const struct Window *window = window_get(WIN_FILES);
  int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
  struct ControlRect button = zip_unpack_button(w,h);
  files_tap(button.x+8,button.y+8,w,h);
  assert(files->request==ZIP_UNPACK && files->child>0);
  finish();
  assert(files->view==BROWSER && files->notice==T_files_zip_extracted && strstr(files->dir,"/ArchiveSource 2"));
  assert(!stat(folder,&entry) && S_ISDIR(entry.st_mode));
  assert(make_path("item-00.txt",path,sizeof path));
  FILE *copied = fopen(path,"r");
  char line[72];
  assert(copied && fgets(line,sizeof line,copied) && !strcmp(line,"ZIP 測試內容\n") && !fclose(copied));
  render(NULL);
  select_name("item-00.txt");
  files_transfer(FILE_ZIP_PACK);
  finish();
  render(NULL);
  select_name("item-00.txt.zip");
  files_transfer(FILE_ZIP_UNPACK);
  finish();
  assert(files->notice==T_files_zip_extracted && make_path("item-00 2.txt",path,sizeof path));
  assert(!stat(path,&entry) && S_ISREG(entry.st_mode));
}

static void open_sidebar_menu(int index, int h) {
  const struct Window *window = window_get(WIN_FILES);
  struct ControlRect position = visible_sidebar_row(index,window->w-4,h);
  linux_pointer(window->x+2+position.x+55,
                LINUX_STATUS_HEIGHT+window->y+36+FILES_TAB_STRIP+position.y+12,false,true);
  linux_pointer_context();
  assert(*files_folder_path());
}
static void open_tree_menu(int index, int h) {
  assert(index >= 0);
  open_sidebar_menu(index+tree_start(),h);
}

static void menu_key(unsigned key) {
  assert(linux_surface_key(key,true));
  linux_surface_key(key,false);
}
static void files_shortcut(unsigned modifier,unsigned key);

static int menu_y(int anchor, int screen_height, int height) {
  int bottom = screen_height-height-2;
  return anchor < 2 ? 2 : anchor > bottom ? bottom : anchor;
}

static void choose_tree_action(enum FolderAction action) {
  assert(files_folder_can(action));
  struct FolderMenu menu;
  files_folder_menu(&menu);
  for (int row = 0; row < menu.count; ++row) {
    struct FolderMenuEntry entry = menu.rows[row];
    if (!entry.group) {
      if (!files_folder_can(entry.action)) continue;
      menu_key(KEY_DOWN);
      if (entry.action != action) continue;
      menu_key(KEY_ENTER);
      return;
    }
    int step = 0, select = 0;
    for (int i = 0; i < menu.group_count[entry.group]; ++i) {
      enum FolderAction child = menu.actions[entry.group][i];
      if (!files_folder_can(child)) continue;
      ++step;
      if (child == action) select = step;
    }
    if (!step) continue;
    menu_key(KEY_DOWN);
    if (!select) continue;
    menu_key(KEY_RIGHT);
    while (select--) menu_key(KEY_DOWN);
    menu_key(KEY_ENTER);
    return;
  }
  assert(!"右鍵選單未提供操作");
}

static void pick_sort_header(enum SortColumn column) {
  const struct Window *window = window_get(WIN_FILES);
  struct ControlRect rect = sort_column(window->w-4,column);
  int x = window->x+2+rect.x+rect.w/2;
  int y = LINUX_STATUS_HEIGHT+window->y+36+FILES_TAB_STRIP+rect.y+rect.h/2;
  linux_pointer(x,y,false,true);
  linux_pointer(x,y,true,true);
  linux_pointer(x,y,false,true);
  finish();
  render(NULL);
}

static void verify_file_order(const char *home) {
  const struct Window *window = window_get(WIN_FILES);
  assert(windows_press(window->x+window->w-100,window->y+18,NULL) && window->placement == WINDOW_MAXIMIZED);
  char directory[PATH_MAX], path[PATH_MAX];
  struct stat status;
  assert(!stat(home,&status));
  assert(snprintf(directory,sizeof directory,"%s/排序測試",home)>0 && !mkdir(directory,0755));
  assert(snprintf(path,sizeof path,"%s/文件",directory)>0 && !mkdir(path,0755));
  for (int index = 0; index < 40; ++index) {
    assert(snprintf(path,sizeof path,"%s/項目-%02d.txt",directory,index)>0);
    FILE *file = fopen(path,"wb");
    assert(file);
    for (int c = 0; c <= index; ++c) assert(fputc('a',file) == 'a');
    assert(!fclose(file) && !chown(path,status.st_uid,status.st_gid));
    struct timespec date[] = {{.tv_nsec=UTIME_OMIT},{.tv_sec=1733011200+60*((index+13)%40)}};
    assert(!utimensat(AT_FDCWD,path,date,0));
  }
  list(directory,0);
  finish();
  render(NULL);
  assert(files->entries[0].kind == 'd' && !strcmp(files->entries[1].name,"項目-00.txt"));
  pick_sort_header(SORT_SIZE);
  assert(files->order.column == SORT_SIZE && files->order.descending && files->start == 0);
  assert(files->entries[0].kind == 'd' && !strcmp(files->entries[1].name,"項目-39.txt"));
  assert(files->entries[1].size == 40 && *files->entries[1].date);
  scroll_to(PAGE);
  finish();
  assert(files->start == PAGE && !strcmp(files->entries[0].name,"項目-16.txt"));
  page(0);
  finish();
  render(NULL);
  select_name("項目-17.txt");
  files_key(KEY_SPACE,true);
  finish();
  assert(files->view == TEXT);
  files_key(KEY_RIGHT,true);
  finish();
  assert(files->view == TEXT && !strcmp(files->preview_label,"項目-16.txt"));
  assert(files->start == PAGE);
  files_key(KEY_ESCAPE,true);
  pick_sort_header(SORT_SIZE);
  assert(!files->order.descending && !strcmp(files->entries[1].name,"項目-00.txt"));
  struct Files *original = files;
  assert(files_tab_key(KEY_T,true,false));
  finish();
  assert(files != original && files->order.column == SORT_SIZE && !files->order.descending);
  pick_sort_header(SORT_MODIFIED);
  assert(files->order.column == SORT_MODIFIED && files->order.descending);
  assert(!strcmp(files->entries[1].name,"項目-26.txt"));
  render(getenv("AOS_FILES_ORDER_SCREENSHOT"));
  pick_sort_header(SORT_MODIFIED);
  assert(!files->order.descending && !strcmp(files->entries[1].name,"項目-27.txt"));
  assert(files_tab_key(KEY_W,true,false));
  assert(files == original && files->order.column == SORT_SIZE && !files->order.descending);
}

static void verify_tabs_and_folder_menu(const char *home) {
  const struct Window *window = window_get(WIN_FILES);
  int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
  list(".",0);
  finish();
  render(NULL);
  assert(tab_count == 1);
  struct Files *initial = files;
  int initial_history = files->history_count;
  files_key(KEY_PAGEDOWN,true);
  finish();
  size_t location = files->start+(size_t)files->top;
  assert(location > 0);

  open_tree_menu(1,h);
  assert(!strcmp(files_folder_path(),"/") && !files_folder_offered(FOLDER_PARENT));
  menu_key(KEY_ESCAPE);
  open_tree_menu(0,h);
  assert(!strcmp(files_folder_path(),home) && files_folder_can(FOLDER_TAB));
  assert(!files_folder_offered(FOLDER_RENAME) && !files_folder_offered(FOLDER_TRASH));
  assert(files_folder_offered(FOLDER_SEARCH) && files_folder_offered(FOLDER_REFRESH));
  assert(!files_folder_expanded());
  choose_tree_action(FOLDER_TOGGLE);
  assert(initial->child > 0 && workspace.tree_reader == initial);
  struct TabStrip strip = tabs_layout(w);
  files_window_tap(strip.add.x+8,strip.add.y+8,w,h+FILES_TAB_STRIP);
  assert(tab_count == 2 && files != initial && initial->child > 0 && files->child > 0);
  finish();
  struct Files *second = files;
  char project[PATH_MAX];
  assert(snprintf(project,sizeof project,"%s/Projects",home)>0);
  list(project,0);
  finish();
  files_tab_key(KEY_TAB,true,false);
  finish();
  assert(files == initial && !workspace.tree_reader && workspace.tree[0].expanded);
  assert(files->start+(size_t)files->top == location);

  int documents = folder_index("Documents");
  char pending_child[PATH_MAX];
  assert(snprintf(pending_child,sizeof pending_child,"%s/Documents/背景載入的子目錄",home) > 0);
  assert(!mkdir(pending_child,0755));
  assert(files_tab_key(KEY_TAB,true,false) && files == second);
  folder_toggle(documents);
  assert(workspace.tree_reader == second);
  assert(files_tab_key(KEY_TAB,true,false) && files == initial);
  int downloads = folder_index("Downloads");
  open_tree_menu(downloads,h);
  assert(!files_folder_can(FOLDER_TOGGLE));
  uint64_t tree_deadline = milliseconds()+6000;
  while (workspace.tree_reader && milliseconds() < tree_deadline) {
    struct pollfd event = {second->stream,POLLIN,0};
    poll(&event,1,20);
    files_poll();
  }
  assert(!workspace.tree_reader && folder_index("Downloads") > downloads);
  assert(strstr(files_folder_path(),"/Downloads") && files_folder_can(FOLDER_REFRESH));
  choose_tree_action(FOLDER_TOGGLE);
  finish();
  assert(workspace.tree[folder_index("Downloads")].expanded && workspace.tree[documents].expanded);
  folder_toggle(folder_index("Downloads"));
  folder_toggle(documents);
  assert(!rmdir(pending_child));

  open_tree_menu(documents,h);
  assert(strstr(files_folder_path(),"/Documents") && files_folder_can(FOLDER_COPY_PATH));
  assert(!strcmp(files_folder_label(),"Documents"));
  assert(!files_folder_expanded());
  choose_tree_action(FOLDER_TOGGLE);
  finish();
  assert(files == initial && !strcmp(files->dir,home) && workspace.tree[documents].expanded);
  open_tree_menu(documents,h);
  assert(files_folder_expanded());
  choose_tree_action(FOLDER_TOGGLE);
  assert(files == initial && !strcmp(files->dir,home) && !workspace.tree[documents].expanded);
  open_tree_menu(documents,h);
  const struct ControlRect target = list_view_row(folder_rows(h),documents+tree_start()-workspace.tree_top);
  int screen_y = LINUX_STATUS_HEIGHT+window->y+36+FILES_TAB_STRIP+target.y+12;
  occlusion_begin(screen,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  save_frame(NULL);
  int screen_x = window->x+2+target.x+8;
  assert(resolved[screen_y*WIDTH+screen_x] == TINT);
  /* 選單開啟後，目標列的右側也保留反白。 */
  assert(resolved[screen_y*WIDTH+window->x+2+target.x+target.w-12] == TINT);
  char clipboard_value[CLIPBOARD_CAPACITY];
  struct FolderMenu menu;
  files_folder_menu(&menu);
  int clipboard_row = 0;
  while (clipboard_row < menu.count && menu.rows[clipboard_row].group != FOLDER_MENU_CLIPBOARD) ++clipboard_row;
  assert(clipboard_row < menu.count && menu.count <= 10);
  enum { MENU_PAD = 5, MENU_TITLE = 29, MENU_ROW = 32 };
  int screen_height = HEIGHT-LINUX_STATUS_HEIGHT;
  int root_height = MENU_PAD*2+MENU_TITLE+MENU_ROW*menu.count;
  int y = menu_y(screen_y-LINUX_STATUS_HEIGHT,screen_height,root_height);
  int x = window->x+2+content_left(w);
  int anchor = y+MENU_PAD+MENU_TITLE+clipboard_row*MENU_ROW;
  assert(linux_surface_tap(x+24,anchor+MENU_ROW/2,WIDTH,screen_height));
  menu_key(KEY_ESCAPE);
  assert(linux_surface_tap(x+24,anchor+MENU_ROW/2,WIDTH,screen_height));
  occlusion_begin(screen,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,screen_height);
  save_frame(getenv("AOS_FILES_SUBMENU_SCREENSHOT"));
  int clipboard_rows = menu.group_count[FOLDER_MENU_CLIPBOARD];
  int copy_row = 0;
  while (copy_row < clipboard_rows && menu.actions[FOLDER_MENU_CLIPBOARD][copy_row] != FOLDER_COPY_PATH) ++copy_row;
  assert(copy_row < clipboard_rows);
  int child_y = menu_y(anchor-MENU_PAD,screen_height,MENU_PAD*2+MENU_ROW*clipboard_rows);
  assert(linux_surface_tap(x+235,child_y+MENU_PAD+copy_row*MENU_ROW+MENU_ROW/2,WIDTH,screen_height));
  assert(clipboard_paste(clipboard_value) && !strcmp(clipboard_value,files_folder_path()));
  assert(files == initial && !strcmp(files->dir,home));
  occlusion_begin(screen,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  save_frame(NULL);
  assert(resolved[screen_y*WIDTH+screen_x] == NAV);
  char local_match[PATH_MAX], other_match[PATH_MAX];
  assert(snprintf(local_match,sizeof local_match,"%s/Documents/右鍵搜尋範圍.txt",home) > 0);
  assert(snprintf(other_match,sizeof other_match,"%s/Downloads/右鍵搜尋範圍.txt",home) > 0);
  FILE *local = fopen(local_match,"w");
  FILE *other = fopen(other_match,"w");
  assert(local && other && !fclose(local) && !fclose(other));
  open_tree_menu(documents,h);
  choose_tree_action(FOLDER_SEARCH);
  assert(files->view == SEARCH_FORM && !strcmp(files->search_folder,"Documents"));
  assert(strstr(files->search_path,"/Documents") && !strcmp(files->dir,home));
  snprintf(files_editor(),PATH_MAX,"右鍵搜尋範圍");
  files_accept();
  finish();
  assert(files->view == SEARCH_RESULTS && files->match_count == 1);
  assert(!strcmp(files->matches[0].path,local_match) && !unlink(local_match) && !unlink(other_match));
  files_find();
  assert(files_editor() && !strcmp(files_editor(),"右鍵搜尋範圍") && strstr(files->search_path,"/Documents"));
  files_key(KEY_ESCAPE,true);
  files_key(KEY_ESCAPE,true);
  finish();
  assert(files == initial && !strcmp(files->dir,home) && files->history_count == initial_history);
  assert(files->start+(size_t)files->top == location);

  char new_child[PATH_MAX];
  assert(snprintf(new_child,sizeof new_child,"%s/Documents/右鍵重新整理",home) > 0);
  assert(!mkdir(new_child,0755));
  open_tree_menu(documents,h);
  choose_tree_action(FOLDER_REFRESH);
  finish();
  assert(workspace.tree[documents].expanded && folder_index("右鍵重新整理") > documents);
  assert(files == initial && !strcmp(files->dir,home) && !rmdir(new_child));
  assert(files_tab_key(KEY_TAB,true,false) && files == second);
  folder_load(documents,documents+1,0,true);
  assert(workspace.tree_reader == second);
  assert(files_tab_key(KEY_TAB,true,false) && files == initial);
  open_tree_menu(folder_index("右鍵重新整理"),h);
  assert(files_folder_can(FOLDER_COPY_PATH));
  tree_deadline = milliseconds()+6000;
  while (workspace.tree_reader && milliseconds() < tree_deadline) {
    struct pollfd event = {second->stream,POLLIN,0};
    poll(&event,1,20);
    files_poll();
  }
  assert(!workspace.tree_reader);
  assert(!files_folder_can(FOLDER_OPEN) && !files_folder_can(FOLDER_COPY_PATH) && !files_folder_can(FOLDER_TRASH));
  menu_key(KEY_ESCAPE);
  for (int node = 0; node < workspace.tree_count; ++node)
    assert(!workspace.tree[node].name || strcmp(workspace.tree[node].name,"右鍵重新整理"));

  open_tree_menu(documents,h);
  menu_key(KEY_DOWN);
  menu_key(KEY_DOWN);
  occlusion_begin(screen,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  save_frame(getenv("AOS_FILES_FOLDER_MENU_SCREENSHOT"));
  menu_key(KEY_ENTER);
  finish();
  assert(tab_count == 3 && files!=second && files!=initial && strstr(files->dir,"/Documents"));
  struct Files *document_tab = files;
  render(getenv("AOS_FILES_TABS_SCREENSHOT"));
  files_tab_key(KEY_TAB,true,true);
  assert(files == second);
  list(document_tab->dir,0);
  finish();
  files_tab_key(KEY_TAB,true,false);
  assert(files == document_tab);
  assert(!mkdir(new_child,0755));
  open_tree_menu(documents,h);
  choose_tree_action(FOLDER_REFRESH);
  finish();
  render(NULL);
  select_name("右鍵重新整理");
  assert(document_tab == files && document_tab->history_count == 1);
  files_tab_key(KEY_TAB,true,true);
  assert(files == second);
  files_poll();
  finish();
  render(NULL);
  select_name("右鍵重新整理");
  files_tab_key(KEY_TAB,true,false);
  assert(files == document_tab && !rmdir(new_child));

  open_tree_menu(folder_index("Downloads"),h);
  choose_tree_action(FOLDER_NEW);
  assert(files_editor() && strstr(files->selected_path,"/Downloads"));
  snprintf(files_editor(),PATH_MAX,"從右鍵建立");
  files_accept();
  finish();
  assert(!files->notice && strstr(files->dir,"/Documents"));
  char created[PATH_MAX], renamed[PATH_MAX];
  struct stat status;
  assert(snprintf(created,sizeof created,"%s/Downloads/從右鍵建立",home) > 0 && !stat(created,&status));
  render(NULL);
  pick_folder(0,true,w,h);
  finish();
  pick_folder(folder_index("Downloads"),true,w,h);
  finish();
  open_tree_menu(folder_index("從右鍵建立"),h);
  choose_tree_action(FOLDER_OPEN);
  finish();
  assert(!strcmp(files->dir,created));
  open_tree_menu(folder_index("Downloads"),h);
  choose_tree_action(FOLDER_PARENT);
  finish();
  assert(files == document_tab && !strcmp(files->dir,home));
  visit_history(-1);
  finish();
  assert(!strcmp(files->dir,created));
  open_tree_menu(folder_index("從右鍵建立"),h);
  choose_tree_action(FOLDER_RENAME);
  assert(files_editor());
  snprintf(files_editor(),PATH_MAX,"重新命名");
  files_accept();
  finish();
  assert(!files->notice && stat(created,&status)<0 && errno==ENOENT);
  assert(snprintf(renamed,sizeof renamed,"%s/Downloads/重新命名",home) > 0 && !stat(renamed,&status));
  assert(!strcmp(files->dir,renamed));
  render(NULL);
  pick_folder(0,true,w,h);
  finish();
  pick_folder(folder_index("Downloads"),true,w,h);
  finish();
  open_tree_menu(folder_index("重新命名"),h);
  files_shortcut(KEY_LEFT_CTRL,KEY_COPY);
  assert(!strcmp(workspace.transfer_path,renamed) && !workspace.cut);
  char nested[PATH_MAX];
  assert(path_in(renamed,"子資料夾",nested,sizeof nested) && !mkdir(nested,0755));
  open_tree_menu(folder_index("重新命名"),h);
  assert(files_folder_offered(FOLDER_PASTE) && !files_folder_can(FOLDER_PASTE));
  choose_tree_action(FOLDER_TOGGLE);
  finish();
  open_tree_menu(folder_index("子資料夾"),h);
  assert(!strcmp(files_folder_path(),nested) && !files_folder_can(FOLDER_PASTE));
  menu_key(KEY_ESCAPE);
  open_tree_menu(folder_index("Documents"),h);
  files_shortcut(KEY_LEFT_CTRL,KEY_PASTE);
  finish();
  assert(snprintf(created,sizeof created,"%s/Documents/重新命名",home)>0 && !stat(created,&status));
  render(NULL);
  pick_folder(0,true,w,h);
  finish();
  pick_folder(folder_index("Downloads"),true,w,h);
  finish();
  open_tree_menu(folder_index("重新命名"),h);
  choose_tree_action(FOLDER_TRASH);
  finish();
  assert(!files->notice && strstr(files->dir,"/Downloads") && stat(renamed,&status)<0 && errno==ENOENT);

  files_find();
  assert(files_editor());
  snprintf(files_editor(),PATH_MAX,"重新命名");
  files_accept();
  assert(document_tab->child > 0);
  files_tab_key(KEY_W,true,false);
  assert(tab_count == 2 && files == second && closed_tabs);
  uint64_t deadline = milliseconds()+3000;
  while (closed_tabs && milliseconds()<deadline) files_poll();
  assert(!closed_tabs);
  files_tab_key(KEY_W,true,false);
  assert(tab_count == 1 && files == initial && files->start+(size_t)files->top == location);
}

static void verify_create_and_edit(const char *home) {
  char downloads[PATH_MAX], path[PATH_MAX];
  const char name[] = "!筆記 $(pwd).txt";
  assert(path_in(home,"Downloads",downloads,sizeof downloads));
  assert(path_in(downloads,name,path,sizeof path));
  list(home,0);
  finish();
  struct Files *home_tab = files;
  new_tab(downloads);
  finish();
  struct Files *directory_tab = files;
  select_tab(0);
  assert(files == home_tab);
  render(NULL);
  const struct Window *window = window_get(WIN_FILES);
  int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
  if (!workspace.tree[0].expanded) {
    pick_folder(0,true,w,h);
    finish();
  }
  open_tree_menu(folder_index("Downloads"),h);
  choose_tree_action(FOLDER_NEW_FILE);
  assert(files->view == NEW_FILE && !strcmp(files->selected_path,downloads));
  snprintf(files_editor(),PATH_MAX,"%s",name);
  files_accept();
  finish();
  assert(files == home_tab && files->view == BROWSER && !strcmp(files->dir,home));
  struct stat info;
  assert(!stat(path,&info) && S_ISREG(info.st_mode) && info.st_size == 0);

  select_tab(1);
  finish();
  assert(files == directory_tab && !strcmp(files->dir,downloads));
  render(NULL);
  select_name(name);
  files_key(KEY_ENTER,true);
  finish();
  assert(files->view == TEXT && !*files->text && !strcmp(files->preview_path,path));
  render(getenv("AOS_FILES_EDIT_SCREENSHOT"));
  terminal_open(false,NULL);
  int shell = terminal_fd(false);
  assert(shell >= 0);
  window_open(WIN_FILES);
  struct ControlRect edit = text_edit_button(w,h);
  files_tap(edit.x+6,edit.y+6,w,h);
  uint64_t session = files->editor_session;
  assert(session && terminal_editor_running(session) && window_focus() == WIN_TERMINAL);
  struct pollfd event = {terminal_fd(false),POLLIN,0};
  assert(event.fd >= 0 && poll(&event,1,5000) > 0 && (event.revents & POLLIN));
  terminal_poll();
  terminal_bytes(false,"iEdited in vi 中文\x1b");
  /* 比照實際輸入，讓 vi 先辨識單獨的 Esc，再送出儲存命令。 */
  const struct timespec escape_delay = {.tv_nsec=170000000};
  assert(!nanosleep(&escape_delay,NULL));
  terminal_bytes(false,":wq\r");
  uint64_t deadline = milliseconds()+6500;
  while (terminal_editor_running(session) && milliseconds() < deadline) {
    poll(&event,1,20);
    terminal_poll();
  }
  assert(!terminal_editor_running(session) && window_focus() == WIN_FILES && terminal_fd(false) == shell);
  files_poll();
  finish();
  assert(files->view == TEXT && strstr(files->text,"Edited in vi 中文"));
  window_close(WIN_TERMINAL);
  files_key(KEY_ESCAPE,true);
  files_transfer(FILE_NEW_FILE);
  assert(files->view == NEW_FILE);
  snprintf(files_editor(),PATH_MAX,"%s",name);
  files_accept();
  finish();
  assert(files->view == NEW_FILE && files->notice == T_files_exists);
  FILE *saved = fopen(path,"r");
  char text[64];
  assert(saved && fgets(text,sizeof text,saved) && !strcmp(text,"Edited in vi 中文\n") && !fclose(saved));
  files_key(KEY_ESCAPE,true);
  assert(!unlink(path));
  close_tab(1);
  assert(files == home_tab && tab_count == 1);
  tree_changed();
  render(NULL);
  puts("目錄樹新增檔案、跨分頁整理、終端機編輯與同名保護驗證通過。");
}

static void verify_favorites(const char *home) {
  const struct Window *window = window_get(WIN_FILES);
  if (window->placement != WINDOW_MAXIMIZED)
    assert(windows_press(window->x+window->w-100,window->y+18,NULL) && window->placement == WINDOW_MAXIMIZED);
  int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
  char docs[PATH_MAX], downloads[PATH_MAX], moved[PATH_MAX];
  assert(snprintf(docs,sizeof docs,"%s/Documents",home)>0);
  assert(snprintf(downloads,sizeof downloads,"%s/Downloads",home)>0);
  assert(snprintf(moved,sizeof moved,"%s/Downloads-moved",home)>0);
  list(".",0);
  finish();
  render(NULL);
  assert(workspace.favorites_usable && !workspace.favorite_count);

  tree_changed();
  render(NULL);
  pick_folder(0,true,w,h);
  finish();
  open_tree_menu(folder_index("Documents"),h);
  assert(!strcmp(files_folder_path(),docs) && files_favorite_caption(true)==T_files_favorites_add);
  choose_tree_action(FOLDER_FAVORITE);
  finish();
  assert(workspace.favorite_count == 1 && favorite_index(docs)==0 && !strcmp(files->dir,home));

  new_tab(downloads);
  finish();
  struct ControlRect button = favorite_button(w);
  files_tap(button.x+10,button.y+10,w,h);
  assert(files->child > 0 && files->request == FAVORITES);
  files_tab_key(KEY_W,true,false);
  assert(tab_count==1 && closed_tabs);
  uint64_t deadline = milliseconds()+5000;
  while ((closed_tabs || files->child>0) && milliseconds()<deadline) files_poll();
  assert(!closed_tabs && files->child==0);
  assert(workspace.favorite_count == 2 && favorite_index(downloads)==1);

  window_close(WIN_FILES);
  assert(!files && !workspace.favorite_count);
  window_open(WIN_FILES);
  files_open();
  finish();
  render(NULL);
  w = window->w-4;
  h = window->h-40-FILES_TAB_STRIP;
  assert(workspace.favorite_count == 2 && favorite_index(docs)==0 && favorite_index(downloads)==1);
  struct ControlRect row = list_view_row(folder_rows(h),1);
  files_tap(row.x+45,row.y+14,w,h);
  finish();
  assert(!strcmp(files->dir,docs));
  render(getenv("AOS_FILES_FAVORITES_SCREENSHOT"));
  open_sidebar_menu(2,h);
  assert(workspace.menu_shortcut && !files_folder_can(FOLDER_TRASH) &&
         files_favorite_caption(true)==T_files_favorites_remove);
  assert(files_folder_offered(FOLDER_SEARCH) && !files_folder_can(FOLDER_REFRESH));
  assert(files_folder_can(FOLDER_NEW) && files_folder_offered(FOLDER_PASTE));
  choose_tree_action(FOLDER_TAB);
  finish();
  assert(tab_count==2 && !strcmp(files->dir,downloads));
  struct Files *downloads_tab = files;
  files_tab_key(KEY_TAB,true,false);
  int history = files->history_count;
  int previous_count = downloads_tab->count;
  char added[PATH_MAX];
  assert(path_in(downloads,"捷徑刷新.txt",added,sizeof added));
  FILE *created = fopen(added,"w");
  assert(created && !fclose(created));
  open_sidebar_menu(2,h);
  choose_tree_action(FOLDER_REFRESH);
  assert(downloads_tab->refresh_listing && !files->refresh_listing);
  files_poll();
  files_tab_key(KEY_TAB,true,false);
  finish();
  assert(files == downloads_tab && files->count == previous_count+1);
  assert(!unlink(added));
  files_tab_key(KEY_W,true,false);
  assert(tab_count == 1 && !strcmp(files->dir,docs) && files->history_count == history);

  open_sidebar_menu(2,h);
  choose_tree_action(FOLDER_COPY);
  assert(!strcmp(workspace.transfer_path,downloads) && !workspace.cut && !strcmp(files->dir,docs));
  open_sidebar_menu(2,h);
  assert(!files_folder_can(FOLDER_PASTE));
  open_sidebar_menu(1,h);
  assert(files_folder_can(FOLDER_PASTE));
  menu_key(KEY_ESCAPE);

  render(NULL);
  select_name("03-已存在.txt");
  files_transfer(FILE_COPY);
  trash_page(0);
  finish();
  assert(files->view == TRASH && files->count > 0);
  files_key(KEY_DOWN,true);
  int trash_selection = files->selection;
  int trash_count = files->count;
  assert(trash_selection >= 0);

  open_sidebar_menu(2,h);
  assert(files_folder_can(FOLDER_NEW) && files_folder_can(FOLDER_PASTE));
  occlusion_begin(screen,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  save_frame(getenv("AOS_FILES_FAVORITE_MENU_SCREENSHOT"));
  choose_tree_action(FOLDER_NEW);
  assert(files_editor() && !strcmp(files->selected_path,downloads));
  files_key(KEY_ESCAPE,true);
  assert(files->view == TRASH && files->selection == trash_selection);

  open_sidebar_menu(2,h);
  choose_tree_action(FOLDER_NEW);
  snprintf(files_editor(),PATH_MAX,"從常用資料夾建立");
  files_accept();
  finish();
  char child[PATH_MAX], copy[PATH_MAX];
  assert(path_in(downloads,"從常用資料夾建立",child,sizeof child));
  struct stat new_dir;
  assert(!stat(child,&new_dir) && S_ISDIR(new_dir.st_mode));
  assert(!files->notice && files->view == TRASH && files->selection == trash_selection);

  open_sidebar_menu(2,h);
  choose_tree_action(FOLDER_PASTE);
  finish();
  assert(path_in(downloads,"03-已存在.txt",copy,sizeof copy));
  assert(!access(copy,R_OK) && !rmdir(child) && !unlink(copy));
  assert(!files->notice && files->view == TRASH && files->count == trash_count &&
         files->selection == trash_selection);
  files_key(KEY_ESCAPE,true);
  finish();
  assert(files->view == BROWSER && !strcmp(files->dir,docs));

  assert(!rename(downloads,moved));
  row = list_view_row(folder_rows(h),2);
  files_tap(row.x+45,row.y+14,w,h);
  finish();
  assert(files->notice == T_files_missing && !strcmp(files->dir,docs));
  open_sidebar_menu(2,h);
  assert(files_folder_can(FOLDER_FAVORITE));
  menu_key(KEY_UP);
  menu_key(KEY_ENTER);
  finish();
  assert(workspace.favorite_count == 1 && favorite_index(downloads)<0);
  assert(!rename(moved,downloads));

  list(".",0);
  finish();
  render(NULL);
  select_name("Documents");
  int cursor = files->selection-files->top;
  row = list_view_row(file_rows(w,h),cursor);
  linux_pointer(window->x+2+row.x+60,
                LINUX_STATUS_HEIGHT+window->y+36+FILES_TAB_STRIP+row.y+12,false,true);
  linux_pointer_context();
  assert(files_can_transfer(FILE_FAVORITE) && files_favorite_caption(false)==T_files_favorites_remove);
  for (int i = 0; i < FILE_ACTIONS; ++i)
    if (files_can_transfer((enum FileAction)i)) menu_key(KEY_DOWN);
  menu_key(KEY_ENTER);
  finish();
  assert(!workspace.favorite_count && !access(docs,F_OK) && !access(downloads,F_OK));
}

static void files_shortcut(unsigned modifier,unsigned key) {
  linux_surface_key(modifier,true);
  menu_key(key);
  linux_surface_key(modifier,false);
}

static void tap_browser(struct ControlRect button) {
  const struct Window *w = window_get(WIN_FILES);
  assert(linux_surface_tap(w->x+2+button.x+button.w/2,
                           w->y+36+FILES_TAB_STRIP+button.y+button.h/2,
                           WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
}

static void go_to(const char *path) {
  if (!files_editor()) files_shortcut(KEY_LEFT_CTRL,KEY_L);
  assert(files_editor() && files->view == LOCATION_FORM);
  clipboard_copy(path);
  files_shortcut(KEY_LEFT_CTRL,KEY_PASTE);
  assert(!strcmp(files_editor(),path));
  menu_key(KEY_ENTER);
  finish();
}

static bool has_entry(const char *name) {
  for (int i = 0; i < files->count; ++i)
    if (!strcmp(files->entries[i].name,name)) return true;
  return false;
}

static void verify_file_checksum(void) {
  static const char hash[] = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
  char path[PATH_MAX], previous[PATH_MAX];
  assert(make_path("校驗 sample.iso",path,sizeof path) && make_path("校驗 previous.iso",previous,sizeof previous));
  int fd = open(path,O_CREAT|O_WRONLY|O_EXCL,0644);
  assert(fd >= 0 && write(fd,"abc",3) == 3 && !close(fd));
  open_properties(path,"校驗 sample.iso",false);
  finish();
  assert(can_checksum());
  const struct Window *window = window_get(WIN_FILES);
  struct ControlRect button = checksum_button(window->w-4,window->h-40-FILES_TAB_STRIP);
  tap_browser(button);
  assert(files->info->checksum_open && files->request == INFO_CHECKSUM && files->child > 0);
  tap_browser(button);
  finish();
  assert(!checksum_ready() && files->notice == T_files_checksum_cancelled);
  tap_browser(button);
  finish();
  assert(checksum_ready() && files->info->checksum_progress == 100 && !strcmp(files->info->checksum,hash));
  files_shortcut(KEY_LEFT_CTRL,KEY_COPY);
  char copied[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(copied) && !strcmp(copied,hash));
  struct ControlRect field = checksum_field(window->w-4);
  tap_browser(field);
  assert(files_editor() == files->input);
  const char *uppercase = "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD";
  clipboard_copy(uppercase);
  files_shortcut(KEY_LEFT_CTRL,KEY_PASTE);
  assert(!strcmp(files_editor(),uppercase));
  assert(checksum_comparison(files->input,hash) == T_files_checksum_match);
  files->input[0] = '1';
  assert(checksum_comparison(files->input,hash) == T_files_checksum_mismatch);
  assert(checksum_comparison("bad value",hash) == T_files_checksum_invalid);
  files->input[0] = 'B';
  render(getenv("AOS_FILES_CHECKSUM_SCREENSHOT"));
  menu_key(KEY_ENTER);
  assert(!files_editor() && files->info->checksum_open);
  assert(!rename(path,previous));
  fd = open(path,O_CREAT|O_WRONLY|O_EXCL,0644);
  assert(fd >= 0 && write(fd,"abc",3) == 3 && !close(fd));
  tap_browser(button);
  finish();
  assert(!checksum_ready() && files->notice == T_files_checksum_changed);
  menu_key(KEY_ESCAPE);
  assert(files->view == PROPERTIES && !files->info->checksum_open);
  menu_key(KEY_ESCAPE);
  assert(files->view == BROWSER && !files->info);
  assert(!unlink(path) && !unlink(previous));
  puts("檔案校驗的進度、取消、Ctrl+C/V、比對與過期項目保護均通過。");
}

static void find_dotfile(int matches) {
  files_find();
  assert(files_editor());
  snprintf(files_editor(),PATH_MAX,"隱藏測試");
  files_accept();
  finish();
  assert(files->view == SEARCH_RESULTS && files->match_count == matches && !files->notice);
  files_key(KEY_ESCAPE,true);
  finish();
  assert(files->view == BROWSER);
}

static void verify_hidden_listing(const char *home) {
  const char directory[] = ".測試設定", hidden[] = ".隱藏測試.txt";
  char folder[PATH_MAX], child[PATH_MAX], dotfile[PATH_MAX];
  struct stat owner;
  assert(!stat(home,&owner));
  assert(path_in(home,directory,folder,sizeof folder) && !mkdir(folder,0755));
  assert(path_in(folder,"隱藏測試.txt",child,sizeof child));
  assert(path_in(home,hidden,dotfile,sizeof dotfile));
  int fd = open(child,O_CREAT|O_WRONLY|O_EXCL,0644);
  assert(fd >= 0 && !close(fd));
  fd = open(dotfile,O_CREAT|O_WRONLY|O_EXCL,0644);
  assert(fd >= 0 && !close(fd));
  assert(!chown(folder,owner.st_uid,owner.st_gid) && !chown(child,owner.st_uid,owner.st_gid) &&
         !chown(dotfile,owner.st_uid,owner.st_gid));

  list(home,0);
  finish();
  render(NULL);
  assert(!files->show_hidden && !has_entry(directory) && !has_entry(hidden));
  const struct Window *window = window_get(WIN_FILES);
  int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
  if (!workspace.tree[0].expanded) {
    pick_folder(0,true,w,h);
    finish();
  }
  assert(folder_index(directory) < 0);
  find_dotfile(0);
  go_to(folder);
  assert(!strcmp(files->dir,folder) && has_entry("隱藏測試.txt"));
  list(home,0);
  finish();

  tap_browser(hidden_button(w,favorite_current()));
  finish();
  assert(files->show_hidden && !strcmp(files->dir,home) && has_entry(directory) && has_entry(hidden));
  render(NULL);
  pick_folder(0,true,w,h);
  finish();
  assert(folder_index(directory) > 0);
  render(getenv("AOS_FILES_HIDDEN_SCREENSHOT"));
  find_dotfile(2);

  struct Files *shown = files;
  files_shortcut(KEY_LEFT_CTRL,KEY_T);
  finish();
  assert(files != shown && files->show_hidden && has_entry(hidden));
  struct Files *other = files;
  files_shortcut(KEY_LEFT_CTRL,KEY_H);
  finish();
  assert(!other->show_hidden && shown->show_hidden && !has_entry(hidden));
  render(NULL);
  pick_folder(0,true,w,h);
  assert(workspace.tree_reader == other && other->child > 0);
  files_shortcut(KEY_LEFT_CTRL,KEY_TAB);
  assert(files == shown && files->show_hidden && has_entry(hidden));
  assert(!workspace.tree_reader && other->request_cancelled && !workspace.tree);
  uint64_t deadline = milliseconds()+5000;
  while (other->child > 0 && milliseconds()<deadline) files_poll();
  assert(!other->child && !other->request_cancelled);

  assert(linux_surface_key(KEY_LEFT_SUPER,true));
  assert(linux_surface_key(KEY_LEFT_SHIFT,true));
  menu_key(KEY_PERIOD);
  assert(linux_surface_key(KEY_LEFT_SHIFT,false));
  assert(linux_surface_key(KEY_LEFT_SUPER,false));
  finish();
  assert(!shown->show_hidden && !has_entry(hidden));
  files_shortcut(KEY_LEFT_CTRL,KEY_TAB);
  files_shortcut(KEY_LEFT_CTRL,KEY_W);
  assert(files == shown && tab_count == 1 && !files->show_hidden);
}

static void verify_directory_navigation(const char *home) {
  char docs[PATH_MAX], downloads[PATH_MAX], temporary[PATH_MAX];
  assert(snprintf(docs,sizeof docs,"%s/Documents",home)>0);
  assert(snprintf(downloads,sizeof downloads,"%s/Downloads",home)>0);
  assert(snprintf(temporary,sizeof temporary,"%s/暫存 導覽",home)>0 && !mkdir(temporary,0755));
  window_close(WIN_FILES);
  window_open(WIN_FILES);
  files_open();
  finish();
  render(NULL);
  assert(files->history_count == 1 && !can_visit(-1) && !can_visit(1));
  files_key(KEY_PAGEDOWN,true);
  finish();
  size_t home_top = files->start+(size_t)files->top;
  assert(home_top > 0 && files->history_count == 1);

  go_to("Documents");
  assert(!strcmp(files->dir,docs) && can_visit(-1) && !can_visit(1));
  files_shortcut(KEY_LEFT_ALT,KEY_LEFT);
  finish();
  assert(!strcmp(files->dir,home) && files->start+(size_t)files->top == home_top && can_visit(1));
  int w = window_get(WIN_FILES)->w-4, left = content_left(w);
  occlusion_begin(screen,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  save_frame(getenv("AOS_FILES_NAVIGATION_SCREENSHOT"));
  tap_browser(navigation_button(left,NAV_FORWARD));
  finish();
  assert(!strcmp(files->dir,docs) && can_visit(-1) && !can_visit(1));

  files_shortcut(KEY_LEFT_CTRL,KEY_T);
  finish();
  assert(tab_count == 2 && files->history_count == 1 && !can_visit(-1));
  go_to("~/Downloads");
  assert(!strcmp(files->dir,downloads) && files->history_count == 2);
  files_shortcut(KEY_LEFT_CTRL,KEY_TAB);
  assert(!strcmp(files->dir,docs));
  files_shortcut(KEY_LEFT_CTRL,KEY_TAB);
  files_shortcut(KEY_LEFT_CTRL,KEY_W);
  assert(tab_count == 1 && !strcmp(files->dir,docs));

  tap_browser(location_button(w,left,favorite_current()));
  go_to("~/不存在的路徑");
  assert(files->notice == T_files_missing && !strcmp(files->dir,docs));
  assert(files_editor() && !strcmp(files_editor(),"~/不存在的路徑"));
  menu_key(KEY_ESCAPE);
  assert(!files_editor() && files->view == BROWSER && files->history_count == 2);
  files_shortcut(KEY_LEFT_CTRL,KEY_L);
  assert(files_editor());
  snprintf(files_editor(),PATH_MAX,"%s",downloads);
  files_accept();
  assert(files->child > 0 && files->request == LIST);
  menu_key(KEY_ESCAPE);
  finish();
  assert(!files->notice && files->view == BROWSER && !strcmp(files->dir,docs) && files->history_count == 2);

  go_to(temporary);
  go_to(downloads);
  assert(!strcmp(files->dir,downloads) && files->history_count == 4 && !rmdir(temporary));
  files_shortcut(KEY_LEFT_ALT,KEY_LEFT);
  finish();
  assert(files->notice == T_files_missing && !strcmp(files->dir,downloads) && files->history_count == 3);
  files_shortcut(KEY_LEFT_ALT,KEY_LEFT);
  finish();
  assert(!strcmp(files->dir,docs) && can_visit(1));
  files_shortcut(KEY_LEFT_SUPER,KEY_LEFTBRACE);
  finish();
  assert(!strcmp(files->dir,home) && files->start+(size_t)files->top == home_top);

  go_to(downloads);
  assert(!strcmp(files->dir,downloads) && files->history_count == 2 && !can_visit(1));
  tap_browser(navigation_button(left,NAV_PARENT));
  finish();
  assert(!strcmp(files->dir,home) && files->history_count == 3);
  for (int i = 0; i < HISTORY_LIMIT; ++i) {
    list(i%2 ? home : docs,0);
    finish();
  }
  assert(files->history_count == HISTORY_LIMIT && files->history_index == HISTORY_LIMIT-1 && can_visit(-1));
}

static void verify_short_folder_menu(const char *home) {
  enum { SHORT_HEIGHT = 420 };
  const int height = SHORT_HEIGHT-LINUX_STATUS_HEIGHT;
  const char name[] = "!資料夾 $(pwd)";
  char directory[PATH_MAX];
  assert(snprintf(directory,sizeof directory,"%s/%s",home,name) > 0);
  assert(!mkdir(directory,0755));
  struct stat owner;
  assert(!stat(home,&owner) && !chown(directory,owner.st_uid,owner.st_gid));

  window_close(WIN_FILES);
  windows_size(WIDTH,height);
  window_open(WIN_FILES);
  files_open();
  finish();
  const struct Window *window = window_get(WIN_FILES);
  assert(windows_press(window->x+window->w-100,window->y+18,NULL) && window->placement == WINDOW_MAXIMIZED);
  occlusion_begin(screen,WIDTH,SHORT_HEIGHT);
  linux_surface_draw(WIDTH,height);
  save_frame_size(NULL,SHORT_HEIGHT);
  int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
  pick_folder(0,true,w,h);
  finish();

  terminal_open(false,NULL);
  int original = terminal_fd(false);
  assert(original >= 0);
  open_tree_menu(folder_index(name),h);
  assert(!strcmp(files_folder_path(),directory));
  choose_tree_action(FOLDER_TERMINAL);
  assert(window_focus() == WIN_TERMINAL);
  int opened = terminal_fd(false);
  assert(opened >= 0 && opened != original);
  terminal_bytes(false,"/bin/pwd -P\n");
  char output[4096] = "";
  size_t used = 0;
  uint64_t deadline = milliseconds()+5000;
  while (!strstr(output,directory) && milliseconds()<deadline && used<sizeof output-1) {
    struct pollfd event = {opened,POLLIN,0};
    if (poll(&event,1,20) <= 0) continue;
    ssize_t count = read(opened,output+used,sizeof output-1-used);
    if (count <= 0) break;
    used += (size_t)count;
    output[used] = 0;
  }
  assert(strstr(output,directory));
  assert(terminal_tab_key(KEY_PAGEUP,false,true) && terminal_fd(false)==original);
  window_close(WIN_TERMINAL);
  assert(!strcmp(files->dir,home));

  int index = folder_index(name);
  open_tree_menu(index,h);
  menu_key(KEY_UP);
  occlusion_begin(screen,WIDTH,SHORT_HEIGHT);
  linux_surface_draw(WIDTH,height);
  save_frame_size(getenv("AOS_FILES_SHORT_MENU_SCREENSHOT"),SHORT_HEIGHT);
  menu_key(KEY_ESCAPE);
  assert(!access(directory,F_OK) && window_focus() == WIN_FILES);

  open_tree_menu(index,h);
  int x = window->x+2+content_left(w)+24, y = SHORT_HEIGHT-24;
  linux_pointer(x,y,false,true);
  linux_pointer_wheel(-100);
  linux_pointer(x,y,true,true);
  linux_pointer(x,y,false,true);
  assert(files->child > 0 && files->request == TRASH_ITEM);
  finish();
  assert(!files->notice && access(directory,F_OK)<0 && errno==ENOENT);
  assert(!strcmp(files->dir,home));
  deadline = milliseconds()+3000;
  while (terminal_reap_pending() && milliseconds()<deadline) terminal_poll();
  assert(!terminal_reap_pending());
}

static void tap_monitor_at(int x, int y) {
  const struct Window *window = window_get(WIN_MONITOR);
  assert(linux_surface_tap(window->x+2+x,window->y+36+y,WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
}

static void verify_mount_actions(const char *home) {
  windows_size(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  linux_open_panel(WIN_MONITOR);
  tap_monitor_at(42,130);
  uint64_t deadline = milliseconds()+5000;
  while (window_focus() == WIN_MONITOR && milliseconds()<deadline) {
    struct pollfd event = {monitor_fd(),POLLIN,0};
    poll(&event,1,20);
    monitor_poll();
    tap_monitor_at(210,135);
    tap_monitor_at(210,90);
  }
  assert(window_focus() == WIN_FILES && tab_count == 2 && files->request == MOUNT_LOCATION);
  finish();
  assert(files->view == BROWSER && !files->notice && !strcmp(files->dir,"/"));
  struct Files *mount = files;

  window_open(WIN_MONITOR);
  menu_key(KEY_RIGHT);
  occlusion_begin(screen,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  save_frame(getenv("AOS_MOUNT_ACTIONS_SCREENSHOT"));
  menu_key(KEY_ENTER);
  assert(window_focus() == WIN_FILES && tab_count == 3 && files->request == MOUNT_LOCATION);
  finish();
  assert(!files->notice && files->view == PROPERTIES && files->info->show_rank);
  assert(!strcmp(files->info->path,"/") && files->info->rank->count > 0);
  occlusion_begin(screen,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  save_frame(getenv("AOS_MOUNT_USAGE_SCREENSHOT"));
  files_key(KEY_ESCAPE,true);
  assert(files->view == PROPERTIES && !files->info->show_rank);
  files_key(KEY_ESCAPE,true);
  assert(files->view == BROWSER && !strcmp(files->dir,"/"));
  assert(files_tab_key(KEY_W,true,false) && files == mount && tab_count == 2);

  files_open_mount("18446744073709551615",true);
  finish();
  assert(files->notice == T_io_gone && files->view == BROWSER && !files->info);
  assert(files_tab_key(KEY_W,true,false) && files == mount);
  assert(files_tab_key(KEY_W,true,false) && tab_count == 1);
  finish();
  assert(workspace.home && !strcmp(workspace.home,home) && !strcmp(files->dir,home));
  window_close(WIN_MONITOR);
  assert(window_focus() == WIN_FILES);
}

static void open_trash_menu(void) {
  const struct Window *window = window_get(WIN_FILES);
  struct ControlRect button = trash_navigation(window->w-4,window->h-40-FILES_TAB_STRIP);
  linux_pointer(window->x+2+button.x+button.w/2,
                LINUX_STATUS_HEIGHT+window->y+36+FILES_TAB_STRIP+button.y+button.h/2,false,true);
  linux_pointer_context();
  assert(workspace.menu_trash && !*files_folder_path() && !strcmp(files_folder_label(),tr(T_files_trash)));
  assert(files_folder_offered(FOLDER_EMPTY_TRASH) && !files_folder_offered(FOLDER_PARENT));
  assert(!files_folder_offered(FOLDER_RENAME) && !files_folder_offered(FOLDER_PASTE));
}

static int volume_index(const char *path) {
  for (int i = 0; i < volumes.count; ++i)
    if (!strcmp(volumes.items[i].path,path)) return i;
  return -1;
}

static int wait_for_volume(const char *path,bool present) {
  uint64_t until = milliseconds()+4500;
  int index;
  do {
    files_poll();
    index = volume_index(path);
    if ((index >= 0) == present && volumes.child <= 0) return index;
    poll(NULL,0,20);
  } while (milliseconds() < until);
  assert(!"掛載項目未依事件更新");
  return -1;
}

static void verify_sidebar_volumes(const char *home) {
  const char path[] = "/media/AgenticOS 磁碟區";
  char payload[PATH_MAX];
  window_open(WIN_FILES);
  files_open();
  list(home,0);
  finish();
  const struct Window *window = window_get(WIN_FILES);
  assert(window->w >= 704);
  int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
  wait_for_volume(path,false);
  assert(volumes.watch >= 0 && !mkdir(path,0755));
  assert(!mount("agenticos-test",path,"tmpfs",MS_NOSUID | MS_NODEV,"size=64k"));
  assert(path_in(path,"在磁碟區的檔案.txt",payload,sizeof payload));
  FILE *entry = fopen(payload,"w");
  assert(entry && !fclose(entry));
  int index = wait_for_volume(path,true);
  uint64_t id = volumes.items[index].id;
  int sidebar = shortcut_rows()+1+index;
  assert(!volumes.items[index].network && id);
  workspace.tree_top = sidebar >= folder_rows(h).rows ? sidebar-folder_rows(h).rows+1 : 0;
  render(getenv("AOS_FILES_VOLUME_SCREENSHOT"));
  struct ControlRect row = list_view_row(folder_rows(h),sidebar-workspace.tree_top);
  files_tap(row.x+44,row.y+12,w,h);
  finish();
  assert(!strcmp(files->dir,path) && files->count == 1 && !strcmp(files->entries[0].name,"在磁碟區的檔案.txt"));

  open_sidebar_menu(sidebar,h);
  assert(workspace.menu_volume == id && files_folder_can(FOLDER_TAB) && !files_folder_offered(FOLDER_TRASH));
  choose_tree_action(FOLDER_COPY_PATH);
  char clipboard[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(clipboard) && !strcmp(clipboard,path));
  int tabs_before = tab_count;
  struct Files *original = files;
  open_sidebar_menu(sidebar,h);
  choose_tree_action(FOLDER_TAB);
  finish();
  assert(tab_count == tabs_before+1 && !strcmp(files->dir,path));
  char second_payload[PATH_MAX];
  assert(path_in(path,"磁碟區刷新.txt",second_payload,sizeof second_payload));
  entry = fopen(second_payload,"w");
  assert(entry && !fclose(entry));
  open_sidebar_menu(sidebar,h);
  choose_tree_action(FOLDER_REFRESH);
  assert(files->refresh_listing && original->refresh_listing);
  files_poll();
  finish();
  assert(files->count == 2 && !unlink(second_payload));
  int open_payload = open(payload,O_RDONLY|O_CLOEXEC);
  assert(open_payload >= 0);
  open_sidebar_menu(sidebar,h);
  assert(files_folder_can(FOLDER_UNMOUNT));
  choose_tree_action(FOLDER_UNMOUNT);
  assert(files->confirmation == CONFIRM_UNMOUNT && !files->confirm_accept);
  render(getenv("AOS_FILES_UNMOUNT_SCREENSHOT"));
  menu_key(KEY_ENTER);
  assert(!files->confirmation && !files->child && !access(payload,F_OK));
  open_sidebar_menu(sidebar,h);
  choose_tree_action(FOLDER_UNMOUNT);
  menu_key(KEY_RIGHT);
  menu_key(KEY_ENTER);
  finish();
  assert(files->notice == T_files_mount_busy && !strcmp(files->dir,path) && !access(payload,F_OK));
  assert(!close(open_payload));

  struct ControlRect eject = volume_eject(list_view_row(folder_rows(h),sidebar-workspace.tree_top));
  files_tap(eject.x+12,eject.y+12,w,h);
  assert(files->confirmation == CONFIRM_UNMOUNT && !files->confirm_accept);
  menu_key(KEY_RIGHT);
  menu_key(KEY_ENTER);
  finish();
  wait_for_volume(path,false);
  assert(files->notice == T_files_unmounted && !strcmp(files->dir,home) && access(payload,F_OK) != 0);
  assert(files_tab_key(KEY_W,true,false));
  finish();
  assert(files == original && !strcmp(files->dir,home));

  assert(!mount("agenticos-test",path,"tmpfs",MS_NOSUID | MS_NODEV,"size=64k"));
  index = wait_for_volume(path,true);
  id = volumes.items[index].id;
  sidebar = shortcut_rows()+1+index;

  list(home,0);
  finish();
  render(NULL);
  open_sidebar_menu(sidebar,h);
  assert(!umount(path));
  wait_for_volume(path,false);
  assert(!files_folder_can(FOLDER_OPEN) && !files_folder_can(FOLDER_COPY_PATH) && !files_folder_can(FOLDER_REFRESH));
  menu_key(KEY_ESCAPE);
  open_volume(id,path,false);
  finish();
  assert(files->notice == T_io_gone && !strcmp(files->dir,home) && !rmdir(path));
  puts("磁碟區側欄的掛載事件、開啟、新分頁、複製路徑、卸載確認及忙碌保護驗證通過。");
}

static void verify_empty_trash(const char *home) {
  windows_size(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  window_open(WIN_FILES);
  files_open();
  finish();
  char folder[PATH_MAX], target[PATH_MAX], link[PATH_MAX];
  assert(snprintf(folder,sizeof folder,"%s/清空測試",home)>0);
  assert(snprintf(target,sizeof target,"%s/垃圾桶外保留.txt",home)>0);
  assert(snprintf(link,sizeof link,"%s/外部連結",folder)>0);
  FILE *kept = fopen(target,"w");
  assert(kept && fputs("保留外部資料",kept)>=0 && !fclose(kept));
  struct stat owner;
  assert(!stat(home,&owner));
  assert(!mkdir(folder,0755) && !chown(folder,owner.st_uid,owner.st_gid));
  assert(!symlink(target,link));
  list(home,0);
  finish();
  render(NULL);
  select_name("清空測試");
  files_transfer(FILE_TRASH);
  finish();
  assert(!files->notice && access(folder,F_OK)<0 && errno==ENOENT);
  open_trash_menu();
  assert(files_folder_can(FOLDER_OPEN) && !files_folder_offered(FOLDER_REFRESH));
  occlusion_begin(screen,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  save_frame(getenv("AOS_FILES_TRASH_MENU_SCREENSHOT"));
  choose_tree_action(FOLDER_EMPTY_TRASH);
  assert(files->child > 0 && files->request == TRASH_LIST_FOR_EMPTY && !files->confirmation);
  finish();
  size_t total = files->total;
  assert(total > 0 && can_empty_trash() && files->confirmation == CONFIRM_TRASH && !files->confirm_accept);
  menu_key(KEY_ENTER);
  assert(!files->confirmation && !files->child && files->total == total);
  open_trash_menu();
  assert(files_folder_can(FOLDER_REFRESH) && !files_folder_offered(FOLDER_OPEN));
  choose_tree_action(FOLDER_REFRESH);
  finish();
  assert(files->total == total && !files->confirmation);
  struct Files *main_tab = files;

  new_tab(home);
  finish();
  trash_page(0);
  finish();
  struct Files *other_tab = files;
  assert(other_tab->total == total);
  select_tab(0);
  render(NULL);
  const struct Window *window = window_get(WIN_FILES);
  struct ControlRect button = empty_trash_button(window->w-4);
  tap_browser(button);
  assert(files->confirmation == CONFIRM_TRASH && !files->confirm_accept && !files->child);
  render(getenv("AOS_EMPTY_TRASH_CONFIRM_SCREENSHOT"));
  menu_key(KEY_ENTER);
  assert(!files->confirmation && !files->child && files->total == total);
  tap_browser(button);
  menu_key(KEY_ESCAPE);
  assert(!files->confirmation && !files->child && files->total == total);
  tap_browser(button);
  menu_key(KEY_RIGHT);
  assert(files->confirm_accept && !files->child);
  menu_key(KEY_ENTER);
  assert(!files->confirmation && files->request == TRASH_EMPTY && files->child > 0);
  finish();
  assert(files == main_tab && !files->notice && !files->total && !can_empty_trash());
  assert(files->trash_report && files->trash_removed == total && !files->trash_errors);
  assert(!access(target,F_OK));
  render(getenv("AOS_EMPTY_TRASH_RESULT_SCREENSHOT"));
  open_trash_menu();
  assert(files_folder_offered(FOLDER_EMPTY_TRASH) && !files_folder_can(FOLDER_EMPTY_TRASH));
  menu_key(KEY_ESCAPE);
  select_tab(1);
  finish();
  assert(files == other_tab && !files->notice && !files->total);
}

static struct ControlRect group_row(const char *name) {
  const struct Window *p = window_get(WIN_FILES);
  int w = p->w-4, h = p->h-40-FILES_TAB_STRIP;
  for (int i = 0; i < files->count; ++i) {
    if (strcmp(files->entries[i].name,name)) continue;
    if (i < files->top || i >= files->top+files->visible) {
      int next = i < files->top ? i : i-files->visible+1;
      files_scroll(next-files->top);
      render(NULL);
    }
    return list_view_row(file_rows(w,h),i-files->top);
  }
  assert(!"找不到批次操作測試項目");
  return (struct ControlRect){0};
}

static void file_pointer(struct ControlRect row, bool tab, bool down) {
  const struct Window *p = window_get(WIN_FILES);
  linux_pointer(p->x+2+row.x+row.w/2,
                LINUX_STATUS_HEIGHT+p->y+36+(tab ? 0 : FILES_TAB_STRIP)+row.y+row.h/2,down,true);
}

static void group_click(const char *name, unsigned modifier, bool context_menu) {
  struct ControlRect row = group_row(name);
  const struct Window *p = window_get(WIN_FILES);
  if (modifier) linux_surface_key(modifier,true);
  if (context_menu) {
    assert(linux_context_menu(p->x+2+row.x+52,p->y+36+FILES_TAB_STRIP+row.y+12,WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
  } else {
    file_pointer(row,false,true);
    file_pointer(row,false,false);
  }
  if (modifier) linux_surface_key(modifier,false);
}

static void group_fixture(const char *directory, const char *name, const char *text, const struct stat *owner) {
  char path[PATH_MAX];
  assert(path_in(directory,name,path,sizeof path));
  FILE *file = fopen(path,"w");
  assert(file && fputs(text,file) >= 0 && !fclose(file));
  assert(!chown(path,owner->st_uid,owner->st_gid));
}

static void verify_duplicate(const char *home) {
  window_open(WIN_FILES);
  files_open();
  finish();
  struct stat owner;
  assert(!stat(home,&owner));
  char folder[PATH_MAX], original[PATH_MAX], copy[PATH_MAX], locked[PATH_MAX];
  assert(path_in(home,"副本測試.資料",folder,sizeof folder));
  assert(!mkdir(folder,0755) && !chown(folder,owner.st_uid,owner.st_gid));
  group_fixture(folder,"筆記.md","original",&owner);
  group_fixture(folder,"筆記 (copy).md","existing",&owner);
  group_fixture(folder,"受限.txt","locked",&owner);
  assert(path_in(folder,"筆記.md",original,sizeof original));
  assert(path_in(folder,"受限.txt",locked,sizeof locked));
  assert(!chown(locked,0,0) && !chmod(locked,0600));
  list(folder,0);
  finish();
  render(NULL);
  group_click("筆記.md",0,false);
  files_transfer(FILE_COPY);
  group_click("筆記.md",0,true);
  for (enum FileAction row = FILE_COPY; row <= FILE_DUPLICATE; ++row)
    if (files_can_transfer(row)) menu_key(KEY_DOWN);
  occlusion_begin(screen,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  save_frame(getenv("AOS_FILES_DUPLICATE_SCREENSHOT"));
  menu_key(KEY_ENTER);
  assert(files->request == BATCH_DUPLICATE && files->child > 0);
  finish();
  assert(files->batch_report && files->batch_done == 1 && !files->batch_failed);
  assert(path_in(folder,"筆記 (copy 2).md",copy,sizeof copy));
  FILE *saved = fopen(copy,"r");
  assert(saved && fgetc(saved) == 'o' && !fclose(saved));
  assert(path_in(folder,"筆記 (copy).md",copy,sizeof copy));
  saved = fopen(copy,"r");
  assert(saved && fgetc(saved) == 'e' && !fclose(saved));
  assert(!strcmp(workspace.transfer_path,original));

  linux_surface_key(KEY_LEFT_CTRL,true);
  assert(linux_surface_key(KEY_D,true));
  finish();
  assert(linux_surface_key(KEY_D,true) && files->child <= 0);
  linux_surface_key(KEY_D,false);
  linux_surface_key(KEY_LEFT_CTRL,false);
  assert(path_in(folder,"筆記 (copy 3).md",copy,sizeof copy) && !access(copy,F_OK));

  render(NULL);
  group_click("受限.txt",KEY_LEFT_CTRL,false);
  assert(files->picked.count == 2);
  files_shortcut(KEY_LEFT_SUPER,KEY_D);
  finish();
  assert(files->batch_done == 1 && files->batch_failed == 1 && files->batch_error == T_files_permission);
  assert(files->picked.count == 1 && !strcmp(files->picked.names[0],"受限.txt"));
  assert(!chmod(locked,0644));
  files_shortcut(KEY_LEFT_SUPER,KEY_D);
  finish();
  assert(files->batch_done == 1 && !files->batch_failed);
  assert(path_in(folder,"受限 (copy).txt",copy,sizeof copy) && !access(copy,F_OK));
  assert(path_in(folder,"筆記 (copy 5).md",copy,sizeof copy) && access(copy,F_OK) < 0 && errno == ENOENT);

  render(NULL);
  const struct Window *p = window_get(WIN_FILES);
  assert(windows_press(p->x+p->w-100,p->y+18,NULL) && p->placement == WINDOW_MAXIMIZED);
  int h = p->h-40-FILES_TAB_STRIP;
  render(NULL);
  open_tree_menu(0,h);
  assert(!files_folder_offered(FOLDER_DUPLICATE));
  choose_tree_action(FOLDER_TOGGLE);
  finish();
  open_tree_menu(folder_index("副本測試.資料"),h);
  choose_tree_action(FOLDER_DUPLICATE);
  finish();
  assert(files->batch_done == 1 && !files->batch_failed && !strcmp(files->dir,folder));
  assert(path_in(home,"副本測試.資料 (copy)/筆記.md",copy,sizeof copy) && !access(copy,F_OK));
  assert(!strcmp(workspace.transfer_path,original));
  window_close(WIN_FILES);
  puts("右鍵、快捷鍵、批次失敗重試、同名保護及目錄樹副本驗證通過。");
}

static void verify_symlink(const char *home) {
  window_open(WIN_FILES);
  files_open();
  finish();
  struct stat owner, status;
  assert(!stat(home,&owner));
  char folder[PATH_MAX], source[PATH_MAX], missing[PATH_MAX], link[PATH_MAX], target[PATH_MAX];
  assert(path_in(home,"!符號連結測試.v1",folder,sizeof folder));
  assert(!mkdir(folder,0755) && !chown(folder,owner.st_uid,owner.st_gid));
  group_fixture(folder,"原文.txt","link target",&owner);
  group_fixture(folder,"原文 (link).txt","existing",&owner);
  group_fixture(folder,"稍後移除.txt","missing",&owner);
  assert(path_in(folder,"原文.txt",source,sizeof source));
  assert(path_in(folder,"稍後移除.txt",missing,sizeof missing));
  list(folder,0);
  finish();
  render(NULL);
  group_click("原文.txt",0,false);
  files_transfer(FILE_COPY);
  group_click("稍後移除.txt",KEY_LEFT_CTRL,false);
  assert(files->picked.count == 2 && !unlink(missing));
  group_click("原文.txt",0,true);
  for (enum FileAction row = FILE_COPY; row <= FILE_SYMLINK; ++row)
    if (files_can_transfer(row)) menu_key(KEY_DOWN);
  menu_key(KEY_ENTER);
  assert(files->request == BATCH_SYMLINK && files->child > 0);
  finish();
  assert(files->batch_done == 1 && files->batch_failed == 1 && files->batch_error == T_files_missing);
  assert(files->picked.count == 1 && !strcmp(files->picked.names[0],"稍後移除.txt"));
  assert(!strcmp(workspace.transfer_path,source));
  assert(path_in(folder,"原文 (link).txt",link,sizeof link) && !lstat(link,&status) && S_ISREG(status.st_mode));
  assert(path_in(folder,"原文 (link 2).txt",link,sizeof link));
  ssize_t length = readlink(link,target,sizeof target-1);
  assert(length > 0);
  target[length] = 0;
  assert(!strcmp(target,source));
  render(NULL);
  select_name("原文 (link 2).txt");
  files_key(KEY_ENTER,true);
  finish();
  assert(files->view == TEXT && strstr(files->text,"link target"));
  files_key(KEY_ESCAPE,true);
  assert(files->view == BROWSER);

  const struct Window *window = window_get(WIN_FILES);
  assert(windows_press(window->x+window->w-100,window->y+18,NULL) && window->placement == WINDOW_MAXIMIZED);
  int h = window->h-40-FILES_TAB_STRIP;
  render(NULL);
  open_tree_menu(0,h);
  assert(!files_folder_offered(FOLDER_SYMLINK));
  choose_tree_action(FOLDER_TOGGLE);
  finish();
  open_tree_menu(folder_index("!符號連結測試.v1"),h);
  choose_tree_action(FOLDER_SYMLINK);
  finish();
  assert(files->batch_done == 1 && !files->batch_failed && !strcmp(files->dir,folder));
  assert(workspace.tree[0].expanded && folder_index("!符號連結測試.v1") > 0);
  assert(path_in(home,"!符號連結測試.v1 (link)",link,sizeof link));
  length = readlink(link,target,sizeof target-1);
  assert(length > 0);
  target[length] = 0;
  assert(!strcmp(target,folder));
  list(home,0);
  finish();
  render(NULL);
  select_name("!符號連結測試.v1 (link)");
  files_key(KEY_ENTER,true);
  finish();
  assert(files->view == BROWSER && !strcmp(files->dir,folder));
  window_close(WIN_FILES);
  puts("檔案與目錄樹的符號連結、批次部分失敗及開啟目標驗證通過。");
}

static void verify_permission_editor(const char *home) {
  window_open(WIN_FILES);
  files_open();
  finish();
  struct stat owner, status;
  assert(!stat(home,&owner));
  char folder[PATH_MAX], document[PATH_MAX], replacement[PATH_MAX], held[PATH_MAX];
  assert(path_in(home,"權限測試",folder,sizeof folder));
  assert(!mkdir(folder,0755) && !chown(folder,owner.st_uid,owner.st_gid) && !chmod(folder,03750));
  group_fixture(folder,"記事.txt","original",&owner);
  group_fixture(folder,"替代.txt","replacement",&owner);
  assert(path_in(folder,"記事.txt",document,sizeof document) && !chmod(document,0640));
  assert(path_in(folder,"替代.txt",replacement,sizeof replacement) && !chmod(replacement,0600));
  assert(path_in(folder,"暫存.txt",held,sizeof held));
  list(folder,0);
  finish();
  render(NULL);
  select_name("記事.txt");
  files_shortcut(KEY_LEFT_CTRL,KEY_I);
  finish();
  assert(files->view == PROPERTIES && can_edit_info_mode() && files->info->mode == 0640);
  const struct Window *p = window_get(WIN_FILES);
  int w = p->w-4, h = p->h-40-FILES_TAB_STRIP;
  struct ControlRect grid = permission_grid(w);
  tap_browser(info_edit_button(w));
  assert(files->info->editing_mode && !can_apply_mode());
  tap_browser(permission_cell(grid,6));
  assert(files->info->draft_mode == 0644 && can_apply_mode());
  menu_key(KEY_ESCAPE);
  assert(!files->info->editing_mode && !stat(document,&status) && (status.st_mode & 0777) == 0640);

  tap_browser(info_edit_button(w));
  tap_browser(permission_cell(grid,6));
  menu_key(KEY_UP);
  menu_key(KEY_RIGHT);
  menu_key(KEY_SPACE);
  assert(files->info->draft_mode == 0664);
  occlusion_begin(screen,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  save_frame(getenv("AOS_FILE_PERMISSIONS_SCREENSHOT"));
  tap_browser(permission_footer(w,h,true));
  assert(files->request == INFO_MODE_CHANGE && files->child > 0);
  finish();
  assert(!files->info->editing_mode && files->info->mode == 0664 && files->notice == T_files_permissions_saved);
  assert(!stat(document,&status) && (status.st_mode & 0777) == 0664);
  assert(strstr(files->info->values[INFO_MODE],"(0664)"));

  tap_browser(info_edit_button(w));
  tap_browser(permission_cell(grid,8));
  assert(!chmod(document,0));
  menu_key(KEY_ENTER);
  finish();
  assert(!files->info->editing_mode && !can_edit_info_mode() && files->notice == T_files_permissions_stale);
  assert(!stat(document,&status) && !(status.st_mode & 0777));
  menu_key(KEY_ESCAPE);
  files_shortcut(KEY_LEFT_SUPER,KEY_I);
  finish();
  assert(can_edit_info_mode() && !files->info->mode);
  tap_browser(info_edit_button(w));
  menu_key(KEY_TAB);
  menu_key(KEY_SPACE);
  menu_key(KEY_ENTER);
  finish();
  assert(files->info->mode == 0400 && !stat(document,&status) && (status.st_mode & 0777) == 0400);

  tap_browser(info_edit_button(w));
  tap_browser(permission_cell(grid,1));
  assert(!rename(document,held) && !symlink("替代.txt",document));
  menu_key(KEY_ENTER);
  finish();
  assert(files->notice == T_files_permissions_stale && !can_edit_info_mode());
  assert(!stat(replacement,&status) && (status.st_mode & 0777) == 0600);
  menu_key(KEY_ESCAPE);
  files_shortcut(KEY_LEFT_CTRL,KEY_I);
  finish();
  assert(files->info->kind == 'l' && !can_edit_info_mode());
  menu_key(KEY_ESCAPE);

  open_properties(folder,"權限測試",false);
  finish();
  assert(can_edit_info_mode() && files->info->kind == 'd');
  tap_browser(info_edit_button(w));
  tap_browser(permission_cell(grid,8));
  menu_key(KEY_ENTER);
  finish();
  assert(!stat(folder,&status) && (status.st_mode & 07777) == 03751);
  assert(!stat(replacement,&status) && (status.st_mode & 0777) == 0600);
  menu_key(KEY_ESCAPE);

  assert(!chown(replacement,0,0));
  open_properties(replacement,"替代.txt",false);
  finish();
  assert(files->info->kind == 'f' && !can_edit_info_mode());
  window_close(WIN_FILES);
  puts("權限編輯、取消、零權限還原、過期更改、符號連結及資料夾權限驗證通過。");
}

static void verify_group_operations(const char *home) {
  windows_size(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  window_open(WIN_FILES);
  files_open();
  finish();
  char source[PATH_MAX], destination[PATH_MAX], retry[PATH_MAX];
  assert(path_in(home,"批次來源",source,sizeof source) && path_in(home,"批次目的地",destination,sizeof destination) &&
         path_in(home,"批次重試",retry,sizeof retry));
  struct stat owner;
  assert(!stat(home,&owner));
  const char *dirs[] = {source,destination,retry};
  for (size_t i = 0; i < sizeof dirs/sizeof *dirs; ++i)
    assert(!mkdir(dirs[i],0755) && !chown(dirs[i],owner.st_uid,owner.st_gid));
  for (int i = 1; i <= 40; ++i) {
    char name[32];
    snprintf(name,sizeof name,"%02d-group.txt",i);
    group_fixture(source,name,"source",&owner);
  }
  group_fixture(source,".hidden","hidden",&owner);
  list(source,0);
  finish();
  render(NULL);
  group_click("02-group.txt",0,false);
  group_click("03-group.txt",KEY_LEFT_CTRL,false);
  assert(files->picked.count == 2 && !files_can_transfer(FILE_INFO));
  group_click("03-group.txt",KEY_LEFT_SUPER,false);
  assert(files->picked.count == 1 && pick_index(&files->picked,"02-group.txt") >= 0);
  page(PAGE);
  finish();
  assert(files->picked.count == 1 && files->selection == -1);
  render(NULL);
  group_click("28-group.txt",KEY_LEFT_SHIFT,false);
  finish();
  assert(files->picked.count == 27 && pick_index(&files->picked,"02-group.txt") >= 0 &&
         pick_index(&files->picked,"28-group.txt") >= 0 && pick_index(&files->picked,"29-group.txt") < 0);
  files_shortcut(KEY_LEFT_CTRL,KEY_A);
  finish();
  assert(files->picked.count == 40 && pick_index(&files->picked,".hidden") < 0);
  group_click("28-group.txt",0,true);
  assert(files->picked.count == 40);
  menu_key(KEY_ESCAPE);
  menu_key(KEY_ESCAPE);
  assert(files && !files->picked.count);
  page(0);
  finish();
  render(NULL);
  group_click("02-group.txt",0,false);
  group_click("03-group.txt",KEY_RIGHT_CTRL,false);
  render(getenv("AOS_FILES_GROUP_SCREENSHOT"));
  files_shortcut(KEY_LEFT_CTRL,KEY_COPY);
  assert(workspace.transfer_group.count == 2 && !workspace.cut);

  new_tab(destination);
  finish();
  files_shortcut(KEY_LEFT_CTRL,KEY_PASTE);
  finish();
  assert(files->batch_report && files->batch_done == 2 && !files->batch_failed && workspace.transfer_group.count == 2);
  char from[PATH_MAX], conflict[PATH_MAX], moved[PATH_MAX];
  assert(path_in(source,"02-group.txt",from,sizeof from) && path_in(destination,"02-group.txt",conflict,sizeof conflict) &&
         path_in(destination,"03-group.txt",moved,sizeof moved));
  assert(!access(from,F_OK) && !access(conflict,F_OK) && !unlink(moved));
  group_fixture(destination,"02-group.txt","existing",&owner);

  select_tab(0);
  assert(files->picked.count == 2);
  files_shortcut(KEY_LEFT_CTRL,KEY_CUT);
  select_tab(1);
  files_shortcut(KEY_LEFT_CTRL,KEY_PASTE);
  finish();
  assert(files->batch_report && files->batch_done == 1 && files->batch_failed == 1 && files->batch_error == T_files_exists);
  assert(workspace.cut && workspace.transfer_group.count == 1 && !strcmp(workspace.transfer_group.names[0],"02-group.txt"));
  FILE *file = fopen(conflict,"r");
  assert(file && fgetc(file) == 'e' && !fclose(file));
  assert(!access(from,F_OK) && !access(moved,F_OK));
  assert(path_in(source,"03-group.txt",moved,sizeof moved) && access(moved,F_OK) < 0 && errno == ENOENT);
  select_tab(0);
  files_poll();
  finish();
  assert(files->total == 39 && !files->picked.count);

  new_tab(retry);
  finish();
  files_transfer(FILE_PASTE);
  assert(files->request == BATCH_MOVE && files->child > 0);
  close_tab(active_tab);
  uint64_t deadline = milliseconds()+6000;
  while (closed_tabs && milliseconds() < deadline) {
    usleep(20000);
    files_poll();
  }
  assert(!closed_tabs && !workspace.cut && !files_can_transfer(FILE_PASTE));
  assert(path_in(retry,"02-group.txt",moved,sizeof moved) && !access(moved,F_OK) && access(from,F_OK) < 0);

  select_tab(0);
  files_poll();
  finish();
  assert(files->total == 38);
  render(NULL);
  group_click("01-group.txt",0,false);
  group_click("04-group.txt",KEY_LEFT_CTRL,false);
  menu_key(KEY_DELETE);
  finish();
  assert(files->batch_report && files->batch_done == 2 && !files->batch_failed && files->picked.count == 0);
  assert(path_in(source,"01-group.txt",from,sizeof from) && access(from,F_OK) < 0 && errno == ENOENT);
  assert(path_in(source,"04-group.txt",from,sizeof from) && access(from,F_OK) < 0 && errno == ENOENT);
  trash_page(0);
  finish();
  assert(files->view == TRASH && files->total >= 2);

  char large[PATH_MAX], name[160];
  assert(path_in(home,"跨頁全選",large,sizeof large));
  assert(!mkdir(large,0755) && !chown(large,owner.st_uid,owner.st_gid));
  for (int i = 0; i <= SELECTION_LIMIT; ++i) {
    snprintf(name,sizeof name,"%04d-%0140d.txt",i,0);
    group_fixture(large,name,"",&owner);
  }
  list(large,0);
  finish();
  render(NULL);
  menu_key(KEY_DOWN);
  assert(files->picked.count == 1);
  files_shortcut(KEY_LEFT_CTRL,KEY_A);
  finish();
  assert(files->notice == T_files_selection_limit && files->picked.count == 1);
  assert(path_in(large,name,from,sizeof from) && !unlink(from));
  list(large,0);
  finish();
  files_shortcut(KEY_LEFT_CTRL,KEY_A);
  finish();
  assert(!files->notice && files->picked.count == SELECTION_LIMIT);
  window_close(WIN_FILES);
  puts("跨頁多選、全選、剪貼與批次垃圾桶，以及部分失敗後重試驗證通過。");
}

static void verify_drag_and_drop(const char *home) {
  window_open(WIN_FILES);
  files_open();
  finish();
  struct stat owner, shared;
  assert(!stat(home,&owner) && !stat("/dev/shm",&shared) && owner.st_dev != shared.st_dev);
  char from[PATH_MAX], to[PATH_MAX], source[PATH_MAX], folder[PATH_MAX];
  assert(path_in(home,"拖放來源",source,sizeof source));
  assert(path_in(source,"目的資料夾",folder,sizeof folder));
  assert(!mkdir(source,0755) && !mkdir(folder,0755));
  assert(!chown(source,owner.st_uid,owner.st_gid) && !chown(folder,owner.st_uid,owner.st_gid));
  group_fixture(source,"a.txt","搬到分頁",&owner);
  group_fixture(source,"b.txt","保留來源",&owner);
  group_fixture(source,"c.txt","跨磁碟",&owner);
  group_fixture(folder,"b.txt","既有檔案",&owner);
  list(source,0);
  finish();
  new_tab(folder);
  finish();
  select_tab(0);
  render(NULL);
  int w = window_get(WIN_FILES)->w-4;
  group_click("a.txt",0,false);
  group_click("b.txt",KEY_LEFT_CTRL,false);
  assert(files->picked.count == 2);
  files_transfer(FILE_COPY);
  uint64_t clipboard_revision = workspace.transfer_revision;

  struct ControlRect a = group_row("a.txt"), subdirectory = group_row("目的資料夾");
  file_pointer(a,false,true);
  file_pointer(subdirectory,false,true);
  assert(transfer_drag.active && transfer_drag.target.w && files->picked.count == 2);
  menu_key(KEY_ESCAPE);
  file_pointer(subdirectory,false,false);
  assert(!transfer_drag.tab && !files->child && files->picked.count == 2);

  file_pointer(a,false,true);
  file_pointer(subdirectory,false,true);
  desktop_release_pointer();
  assert(!transfer_drag.tab && !files->child);

  struct TabStrip strip = tabs_layout(w);
  struct ControlRect tab = tab_rect(strip,1-strip.first);
  file_pointer(a,false,true);
  file_pointer(tab,true,true);
  assert(transfer_drag.active && transfer_drag.target.x == tab.x);
  occlusion_begin(screen,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  save_frame(getenv("AOS_FILES_DRAG_SCREENSHOT"));
  file_pointer(tab,true,false);
  assert(files->child > 0 && files->request == BATCH_DROP);
  finish();
  assert(files->batch_done == 1 && files->batch_failed == 1 && files->batch_error == T_files_exists);
  assert(files->picked.count == 1 && !strcmp(files->picked.names[0],"b.txt"));
  assert(workspace.transfer_revision == clipboard_revision && workspace.transfer_group.count == 2);
  assert(path_in(source,"a.txt",from,sizeof from) && path_in(folder,"a.txt",to,sizeof to));
  assert(access(from,F_OK)<0 && errno==ENOENT && !access(to,F_OK));
  assert(path_in(folder,"b.txt",to,sizeof to));
  FILE *existing = fopen(to,"r");
  char text[32];
  assert(existing && fgets(text,sizeof text,existing) && !strcmp(text,"既有檔案") && !fclose(existing));
  select_tab(1);
  finish();
  assert(files->total == 2);

  select_tab(0);
  render(NULL);
  struct ControlRect c = group_row("c.txt");
  file_pointer(c,false,true);
  file_pointer(subdirectory,false,true);
  assert(transfer_drag.active && !transfer_drag.copy);
  linux_surface_key(KEY_LEFT_ALT,true);
  assert(transfer_drag.copy);
  file_pointer(subdirectory,false,false);
  linux_surface_key(KEY_LEFT_ALT,false);
  assert(files->request == BATCH_COPY);
  finish();
  assert(path_in(source,"c.txt",from,sizeof from) && path_in(folder,"c.txt",to,sizeof to));
  assert(!access(from,F_OK) && !access(to,F_OK));

  int h = window_get(WIN_FILES)->h-40-FILES_TAB_STRIP;
  render(NULL);
  pick_folder(0,true,w,h);
  finish();
  int downloads = folder_index("Downloads") + tree_start() - workspace.tree_top;
  struct ControlRect branch = list_view_row(folder_rows(h),downloads);
  c = group_row("c.txt");
  file_pointer(c,false,true);
  file_pointer(branch,false,true);
  assert(transfer_drag.active && transfer_drag.target.x == branch.x);
  file_pointer(branch,false,false);
  finish();
  assert(path_in(home,"Downloads/c.txt",to,sizeof to));
  assert(!access(to,F_OK) && access(from,F_OK)<0 && errno==ENOENT);

  new_tab("/dev/shm");
  finish();
  select_tab(0);
  render(NULL);
  strip = tabs_layout(w);
  tab = tab_rect(strip,2-strip.first);
  struct ControlRect b = group_row("b.txt");
  file_pointer(b,false,true);
  file_pointer(tab,true,true);
  file_pointer(tab,true,false);
  finish();
  assert(files->batch_report && files->batch_done == 1 && !files->batch_failed);
  assert(path_in(source,"b.txt",from,sizeof from) && !access(from,F_OK) && !access("/dev/shm/b.txt",F_OK));
  select_tab(2);
  finish();
  assert(files->total == 1);

  select_tab(0);
  change_favorite(folder);
  finish();
  int pin = favorite_index(folder);
  assert(pin >= 0);
  group_fixture(source,"捷徑拖放.txt","常用資料夾",&owner);
  list(source,0);
  finish();
  render(NULL);
  struct ControlRect favorite = list_view_row(folder_rows(h),pin+1-workspace.tree_top);
  file_pointer(group_row("捷徑拖放.txt"),false,true);
  file_pointer(favorite,false,true);
  assert(transfer_drag.active && transfer_drag.target.y == favorite.y+FILES_TAB_STRIP);
  file_pointer(favorite,false,false);
  finish();
  assert(path_in(folder,"捷徑拖放.txt",to,sizeof to) && !access(to,F_OK));
  assert(path_in(source,"捷徑拖放.txt",from,sizeof from) && access(from,F_OK)<0 && errno==ENOENT);
  window_close(WIN_FILES);
  puts("資料夾、目錄樹、常用資料夾和分頁的拖放、取消、同名保護與跨磁碟複製驗證通過。");
}

static void verify_batch_rename(const char *home) {
  const int reports = 30;
  char dir[PATH_MAX], source[PATH_MAX], target[PATH_MAX], parked[PATH_MAX];
  struct stat owner;
  assert(!stat(home,&owner) && path_in(home,"批次更名測試",dir,sizeof dir));
  assert(!mkdir(dir,0755) && !chown(dir,owner.st_uid,owner.st_gid));
  for (int i = 0; i < reports; ++i) {
    assert(snprintf(source,sizeof source,"%s/report-%02d.txt",dir,i) > 0);
    FILE *entry = fopen(source,"w");
    assert(entry && !fclose(entry));
  }
  assert(path_in(dir,"保留.log",parked,sizeof parked));
  FILE *unchanged = fopen(parked,"w");
  assert(unchanged && !fclose(unchanged));
  window_open(WIN_FILES);
  files_open();
  finish();
  list(dir,0);
  finish();
  render(NULL);
  files_transfer(FILE_SELECT_ALL);
  finish();
  assert(files->picked.count == reports+1);
  const struct Window *window = window_get(WIN_FILES);
  int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;

  menu_key(KEY_F2);
  assert(files->view == RENAME_FORM && files_editor());
  snprintf(files_editor(),PATH_MAX,"新-");
  assert(path_in(dir,"新-report-00.txt",target,sizeof target));
  FILE *occupied = fopen(target,"w");
  assert(occupied && !fclose(occupied));
  files_accept();
  finish();
  assert(files->view == RENAME_RESULTS && files->rename_draft->ready);
  assert(files->rename_draft->count == reports+1 && files->rename_draft->blocked == 1 && !rename_can_apply());
  assert(!unlink(target));
  menu_key(KEY_ESCAPE);
  assert(files->view == RENAME_FORM && !strcmp(files_editor(),"新-"));
  files_accept();
  finish();
  assert(rename_can_apply());
  assert(path_in(dir,"report-00.txt",source,sizeof source) && path_in(dir,"外部保留.txt",parked,sizeof parked));
  assert(!rename(source,parked));
  FILE *replacement = fopen(source,"w");
  assert(replacement && !fclose(replacement));
  struct ControlRect apply = rename_button(w,h,true);
  files_tap(apply.x+10,apply.y+10,w,h);
  finish();
  assert(files->notice == T_files_rename_stale && !rename_can_apply() && access(target,F_OK) != 0);

  menu_key(KEY_ESCAPE);
  struct ControlRect replace = rename_mode_rect(w,RENAME_REPLACE);
  files_tap(replace.x+10,replace.y+10,w,h);
  snprintf(files_editor(),PATH_MAX,"report");
  menu_key(KEY_TAB);
  assert(files->rename_draft->focus == 1);
  snprintf(files_editor(),PATH_MAX,"備份");
  files_accept();
  finish();
  assert(rename_can_apply() && files->rename_draft->changes == reports);
  render(getenv("AOS_FILES_RENAME_SCREENSHOT"));
  files_scroll(100);
  assert(files->rename_draft->top > 0 && !access(source,F_OK));
  menu_key(KEY_ENTER);
  assert(!files->child && files->view == RENAME_RESULTS);
  menu_key(KEY_TAB);
  menu_key(KEY_ENTER);
  finish();
  assert(files->view == BROWSER && !files->rename_draft && files->batch_report);
  assert(files->batch_done == reports && !files->batch_failed && access(source,F_OK) != 0);
  assert(path_in(dir,"備份-29.txt",target,sizeof target) && !access(target,F_OK));
  assert(path_in(dir,"保留.log",target,sizeof target) && !access(target,F_OK));
  puts("批次更名的預覽捲動、同名保護、來源替換檢查及副檔名保留驗證通過。");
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
  occlusion_begin(screen,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  save_frame(NULL);
  window_close(WIN_WIFI);
  window_open(WIN_FILES);
  files_open();
  assert(files_fd() >= 0);
  finish();
  assert(!files->notice && !strcmp(files->dir, home) && files->total > PAGE);
  bool legacy = getenv("AOS_FILES_LEGACY_SMOKE") != NULL;
  bool supports_visibility = !legacy && !getenv("AOS_FILES_SORTED_WITHOUT_HIDDEN");
  assert(workspace.listing_api == (legacy ? LISTING_LEGACY :
                                  supports_visibility ? LISTING_VISIBILITY : LISTING_SORTED));
  assert(files->entries[0].kind == 'd');
  render(getenv("AOS_FILES_SCREENSHOT"));
  if (getenv("AOS_FILES_CHECKSUM_SMOKE")) verify_file_checksum();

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
  files_tap(content_left(w->w-4)+212,w->h-70-FILES_TAB_STRIP,w->w-4,w->h-40-FILES_TAB_STRIP);
  assert(files->view == NEW_FOLDER && files_editor());
  snprintf(files_editor(), PATH_MAX, "新資料夾");
  files_accept();
  finish();
  assert(make_path("新資料夾", path, sizeof path));
  assert(!stat(path, &entry) && S_ISDIR(entry.st_mode) && entry.st_uid != 0);

  render(NULL);
  select_name("中文檔名.txt");
  int row = files->selection - files->top;
  int top = file_rows(w->w-4,w->h-40-FILES_TAB_STRIP).area.y;
  assert(files_context(200,top+row*ROW+12,w->w-4,w->h-40-FILES_TAB_STRIP));
  files_transfer(FILE_COPY);
  assert(files_can_transfer(FILE_PASTE) && !workspace.cut);
  render(getenv("AOS_FILES_TRANSFER_SCREENSHOT"));
  select_name("新資料夾");
  files_key(KEY_ENTER, true);
  finish();
  files_tap(transfer_x(content_left(w->w-4),FILE_PASTE)+8,22,w->w-4,w->h-40-FILES_TAB_STRIP);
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
  assert(files->notice == T_files_exists && workspace.cut && !stat(original, &entry) && !stat(copied, &entry));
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
  files_tap(62,70,w->w-4,w->h-40-FILES_TAB_STRIP);
  finish();
  assert(files->view == TRASH && files->count == 1);
  render(NULL);
  select_name("中文檔名.txt");
  assert(!strcmp(files->entries[files->selection].original, copied));
  files_show_info();
  finish();
  assert(files->info->trashed && files->info->kind=='f' && *files->info->values[INFO_TRASHED]);
  assert(!strcmp(files->info->values[INFO_LOCATION],copied));
  files_key(KEY_ESCAPE,true);
  assert(files->view==TRASH && can_restore());
  render(getenv("AOS_FILES_TRASH_SCREENSHOT"));

  FILE *replacement = fopen(copied, "w");
  assert(replacement && fputs("new", replacement) >= 0 && fclose(replacement) == 0);
  files_key(KEY_ENTER, true);
  finish();
  assert(files->notice == T_files_exists && files->count == 1);
  replacement = fopen(copied, "r");
  assert(replacement && fgetc(replacement) == 'n' && fclose(replacement) == 0);
  assert(!unlink(copied));
  files_tap(content_left(w->w-4)+18,w->h-70-FILES_TAB_STRIP,w->w-4,w->h-40-FILES_TAB_STRIP);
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
  files_tap(140,w->h-70-FILES_TAB_STRIP,w->w-4,w->h-40-FILES_TAB_STRIP);
  finish();
  assert(files->view == BROWSER && strstr(files->dir,"/Documents/新資料夾"));
  verify_streaming_search();
  verify_image_preview();
  verify_quick_preview();
  verify_properties(home);
  verify_zip_ui(home);
  verify_tabs_and_folder_menu(home);
  if (!legacy) verify_create_and_edit(home);
  verify_collections(home);
  if (!legacy) verify_file_order(home);
  if (getenv("AOS_FILES_NO_FAVORITES")) assert(!workspace.favorites_usable);
  else verify_favorites(home);
  verify_directory_navigation(home);
  if (supports_visibility) verify_hidden_listing(home);
  verify_short_folder_menu(home);
  files_key(KEY_ESCAPE, true);
  assert(!files && !window_get(WIN_FILES)->open);
  if (getenv("AOS_FILES_MOUNT_SMOKE")) {
    verify_mount_actions(home);
    files_key(KEY_ESCAPE,true);
    assert(!files && !window_get(WIN_FILES)->open);
    puts("磁碟狀態的掛載位置、用量排行、失效掛載與個人資料夾驗證通過。");
  }
  if (getenv("AOS_FILES_EMPTY_TRASH_SMOKE")) {
    verify_empty_trash(home);
    files_key(KEY_ESCAPE,true);
    finish();
    window_close(WIN_FILES);
    puts("垃圾桶清空的取消優先、跨分頁刷新與符號連結保護驗證通過。");
  }
  if (supports_visibility) verify_group_operations(home);
  if (getenv("AOS_FILES_DRAG_SMOKE")) verify_drag_and_drop(home);
  if (!legacy) {
    verify_duplicate(home);
    verify_symlink(home);
    verify_permission_editor(home);
  }
  if (getenv("AOS_FILES_VOLUME_SMOKE")) verify_sidebar_volumes(home);
  if (getenv("AOS_FILES_RENAME_SMOKE")) verify_batch_rename(home);
  if (getenv("AOS_SDK_SAMPLE_SMOKE")) {
    static const char *const samples[] = {"hello-world","webview","system-ai","cli-skill"};
    window_close(WIN_FILES);
    window_open(WIN_DEVELOPMENT);
    development_key(KEY_RIGHT,true);
    for (int i = 0; i < 4; ++i) {
      window_open(WIN_DEVELOPMENT);
      if (i) development_key(KEY_DOWN,true);
      development_key(KEY_ENTER,true);
      assert(files && window_focus() == WIN_FILES);
      finish();
      assert(!files->notice && files->count && !strcmp(strrchr(files->dir,'/')+1,samples[i]));
    }
    window_close(WIN_FILES);
    window_close(WIN_DEVELOPMENT);
    puts("開發工具的四組範例可直接開啟檔案資料夾。");
  }
  puts(legacy ? "舊版檔案服務相容性及檔案視窗煙霧測試通過。" :
                 "檔案視窗的路徑與歷程、常用資料夾、排序、右鍵操作、ZIP、資訊、分頁、搜尋、預覽與縮放驗證通過。");
}
