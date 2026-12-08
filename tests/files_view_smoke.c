/* 用正式畫布和非特權子程序測試檔案視窗。測試容器需有自己的 agenticos 帳號及示範目錄。 */
#undef NDEBUG
#include "../linux/files-view.c"
#include "../linux/app-view.h"
#include "../linux/app-document.h"
#include "../linux/clipboard.h"
#include "../linux/browser/client.h"
#include "../linux/desktop-open.h"
#include "../linux/font.h"
#include "../linux/installer/development.h"
#include "../linux/quick-launch.h"
#include "../linux/shell-menu.h"
#include <assert.h>
#include <dirent.h>
#include <poll.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <time.h>

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t screen[WIDTH * HEIGHT], resolved[WIDTH * HEIGHT];
void occlusion_begin(uint32_t *, int, int);
void occlusion_finish(uint32_t *);
void occlusion_draw_scene(void);
struct ControlRect occlusion_hint_box(enum WinId owner,unsigned title);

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

static void pick_name(const char *name, bool additive) {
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
    int x = list.area.x+40, y = list.area.y+(i-files->top)*ROW+12;
    if (additive) assert(files_selection_tap(x,y+FILES_TAB_STRIP,width,height+FILES_TAB_STRIP,true,false));
    else files_tap(x,y,width,height);
    assert(files->selection == i);
    return;
  }
  assert(!"找不到測試檔案");
}

static void select_name(const char *name) { pick_name(name,false); }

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

static void finish_export_picker(void) {
  for (int i=0; i<5000 && (file_picker_fd() >= 0 || file_picker_reap_pending()); ++i) {
    file_picker_poll();
    usleep(1000);
  }
  assert(file_picker_fd() < 0 && !file_picker_reap_pending());
}

static void verify_image_export(void) {
  const struct Window *tool = window_get(WIN_FILES);
  int w = tool->w-4, h = tool->h-40-FILES_TAB_STRIP;
  struct ControlRect image_export = image_export_button(w,h);
  files_tap(image_export.x+20,image_export.y+18,w,h);
  assert(files->view == IMAGE_EXPORT);
  const enum ImageExportChoice choices[] = {EXPORT_WEBP,EXPORT_1024,EXPORT_NEXT};
  for (size_t i=0; i<sizeof choices/sizeof *choices; ++i) {
    struct ControlRect box = image_export_choice(choices[i],w,h);
    files_tap(box.x+box.w/2,box.y+box.h/2,w,h);
  }
  assert(file_picker_belongs_to(WIN_FILES) && window_focus() == WIN_FILE_PICKER);
  finish_export_picker();
  assert(file_picker_editor());
  file_picker_submit();
  finish_export_picker();
  assert(files->request == EXPORT_IMAGE);
  finish();
  assert(files->notice == T_files_image_export_saved);
  assert(files->image_export.width == 1024 && files->image_export.height == 640);
  FILE *exported = fopen(files->selected_path,"rb");
  unsigned char magic[12];
  assert(exported && fread(magic,1,sizeof magic,exported) == sizeof magic);
  assert(!memcmp(magic,"RIFF",4) && !memcmp(magic+8,"WEBP",4));
  assert(!fclose(exported) && !unlink(files->selected_path));
  files_key(KEY_ESCAPE,true);
  assert(can_export_image());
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
  if (getenv("AOS_IMAGE_EXPORT_SMOKE")) verify_image_export();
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
    if (i == 25) assert(files->view == HEX_PREVIEW && !files->notice);
    else if (i == 26) assert(files->view == PREVIEW_ITEM && files->notice == T_files_unsupported);
    else assert(files->view == TEXT && !files->notice && strstr(files->text,"#27"));
  }
  files_tap(file_view_back.x+file_view_back.w/2,file_view_back.y+file_view_back.h/2,w,h);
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
    assert(before.w == 40 && after.w == 40 && *tr(T_previous) && *tr(T_next));
    assert(before.x+before.w < after.x && after.x+after.w < 536);
    assert(preview_button_x(536,-1)+PREVIEW_NAV_WIDTH < preview_button_x(536,1));
    assert(preview_button_x(536,1)+PREVIEW_NAV_WIDTH < 536);
    assert(*tr(T_files_preview_previous) && *tr(T_files_preview_next));
  }
  desktop_set_language(locale);
}

static void verify_usage_long_paths(const char *home) {
  char directory[PATH_MAX], path[PATH_MAX], component[184];
  assert(path_in(home,"DeepUsage",directory,sizeof directory) && !mkdir(directory,0755));
  memset(component,'x',sizeof component-1);
  component[sizeof component-1] = 0;
  for (int depth = 0; depth < 12; ++depth) {
    assert(path_in(directory,component,path,sizeof path) && !mkdir(path,0755));
    strcpy(directory,path);
  }
  for (int i = 0; i < USAGE_RANK_LIMIT; ++i) {
    char name[32];
    snprintf(name,sizeof name,"sample-%02d",i);
    assert(path_in(directory,name,path,sizeof path));
    int fd = open(path,O_CREAT|O_WRONLY|O_EXCL,0644);
    assert(fd >= 0 && write(fd,"x",1) == 1 && !close(fd));
  }
  list(home,0);
  finish();
  render(NULL);
  select_name("DeepUsage");
  files_show_info();
  finish();
  measure_folder();
  finish();
  assert(!files->notice && files->info->files_rank && !files->info->scan.output);
  assert(files->info->files_rank->count == USAGE_RANK_LIMIT &&
         strlen(files->info->files_rank->items[0].name) > 2100);
  files_key(KEY_ESCAPE,true);
  files_key(KEY_ESCAPE,true);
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
  assert(snprintf(payload,sizeof payload,"%s/內容.GGUF",large)>0);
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
  struct ControlRect button = info_button(w,h);
  files_tap(button.x+8,button.y+8,w,h);
  assert(files->request==INFO_USAGE && files->child>0);
  finish();
  assert(!files->notice && files->info->measured && files->info->usage[USAGE_BYTES]==expected);
  assert(files->info->usage[USAGE_ITEMS]==19 && !files->info->usage[USAGE_ERRORS]);
  if (getenv("AOS_FILES_USAGE_CATEGORIES"))
    assert(files->info->scan.protocol == USAGE_CATEGORIES && files->info->types);
  if (getenv("AOS_FILES_USAGE_LEGACY_RANKINGS"))
    assert(files->info->scan.protocol == USAGE_RANKINGS && !files->info->types);
  bool summary_only = getenv("AOS_FILES_USAGE_SUMMARY_ONLY") != NULL;
  if (summary_only || getenv("AOS_FILES_USAGE_LEGACY_PROGRESS")) {
    assert(!files->info->scan.received && !files->info->scan.streaming);
  } else {
    assert(files->info->scan.received && files->info->scan.checked == 20 &&
           files->info->scan.allocated == expected);
  }
  if (summary_only) assert(!files->info->rank && !files->info->show_rank);
  else {
    assert(files->info->show_rank && files->info->rank && files->info->rank->count == USAGE_RANK_LIMIT);
    struct UsageRank *rank = files->info->rank;
    assert(rank->items[0].kind == 'd' && rank->items[0].bytes == dir_bytes);
    assert(!strcmp(rank->items[0].name,"最大的\t資料夾") && !strcmp(rank->items[0].label,"最大的�資料夾"));
    char invalid_header[] = "U\t12\t1\t0\t0\t0";
    assert(!read_usage(invalid_header,"R\nd\t12\t2e2e\t..\n"));
    assert(files->info->rank == rank && files->info->usage[USAGE_BYTES] == expected);
    if (files->info->scan.protocol >= USAGE_RANKINGS) {
      struct UsageRank *top_files = files->info->files_rank;
      assert(top_files && top_files->total == 17 && top_files->count == USAGE_RANK_LIMIT);
      assert(top_files->items[0].bytes == (uint64_t)large_file.st_blocks*512 &&
             !strcmp(top_files->items[0].label,"內容.GGUF") &&
             !strcmp(top_files->items[0].parent,"最大的�資料夾"));
      assert(!read_usage(invalid_header,"R\nd\t12\t61\ta\nF\t1\nf\t12\t612f2e2e2f62\ta/../b\n"));
      assert(files->info->rank == rank && files->info->files_rank == top_files);
      struct ControlRect choice = usage_choice(w,USAGE_FILES);
      files_tap(choice.x+choice.w/2,choice.y+choice.h/2,w,h);
      assert(file_info_rank(files->info) == top_files && files->child == 0);
      render(NULL);
      files_key(KEY_DOWN,true);
      files_key(KEY_ENTER,true);
      assert(clipboard_paste(clipboard_value) && !strcmp(clipboard_value,payload));
      files_key(KEY_RIGHT,true);
      finish();
      assert(tab_count == 2 && files->view == BROWSER && !strcmp(files->dir,large));
      files_tab_key(KEY_W,true,false);
      assert(files->info->usage_tab == USAGE_FILES && files->info->files_rank == top_files);
      files_key(KEY_TAB,true);
      if (files->info->scan.protocol == USAGE_CATEGORIES) {
        const struct UsageTypes *types = files->info->types;
        assert(types && types->count == 4 && files->info->usage_tab == USAGE_TYPES);
        assert(types->rows[0].title == T_files_usage_models &&
               types->rows[0].bytes == (uint64_t)large_file.st_blocks*512 && types->rows[0].items == 1);
        uint64_t counted = 0;
        bool hardlinks = false, metadata = false;
        for (int i = 0; i < types->count; ++i) {
          counted += types->rows[i].bytes;
          if (types->rows[i].title == T_files_usage_hard_links)
            hardlinks = types->rows[i].bytes == (uint64_t)sparse.st_blocks*512 && types->rows[i].items == 1;
          if (types->rows[i].title == T_files_usage_metadata)
            metadata = types->rows[i].items == 3;
        }
        assert(hardlinks && metadata && counted == expected);
        assert(!read_usage(invalid_header,"R\nd\t12\t61\ta\nF\t0\nC\nmodels\t12\t1\nmodels\t0\t1\n"));
        assert(files->info->types == types && files->info->usage_tab == USAGE_TYPES);
        unsigned locale = desktop_locale();
        for (unsigned i = 0; i < UI_LANGUAGE_COUNT; ++i) {
          desktop_set_language(i);
          render(NULL);
          assert(text_width(tr(T_files_usage_types)) <= usage_choice(540,USAGE_TYPES).w-8);
        }
        desktop_set_language(locale);
        files_key(KEY_TAB,true);
      } else assert(!files->info->types);
      assert(file_info_rank(files->info) == rank && files->child == 0);
    }
    render(getenv("AOS_FILES_USAGE_RANK_SCREENSHOT"));
    files_key(KEY_END,true);
    assert(rank->top > 0);
    files_key(KEY_HOME,true);
    assert(rank->top == 0);
    struct ListView ranked = info_list(w,h);
    struct ControlRect row = list_view_row(ranked,0);
    struct ControlRect analyze = rank_measure_action(row);
    files_tap(analyze.x+analyze.w/2,analyze.y+analyze.h/2,w,h);
    finish();
    assert(tab_count == 2 && files->view == PROPERTIES && !strcmp(files->info->path,large));
    assert(files->info->show_rank && files->info->usage[USAGE_BYTES] == dir_bytes &&
           files->info->rank->count == 1 && !strcmp(files->info->rank->items[0].name,"內容.GGUF"));
    files_tab_key(KEY_W,true,false);
    assert(files->view == PROPERTIES && files->info->rank == rank && files->info->show_rank);
    files_key(KEY_RIGHT,true);
    finish();
    assert(tab_count == 2 && files->view == PROPERTIES && !strcmp(files->info->path,large));
    files_tab_key(KEY_W,true,false);
    assert(files->view == PROPERTIES && files->info->rank == rank && rank->selected == 0);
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
    button = info_button(w,h);
    files_tap(button.x+8,button.y+8,w,h);
    assert(files->info->show_rank && files->child <= 0);
  }
  measure_folder();
  assert(files->child>0 && files->request==INFO_USAGE);
  struct ControlRect cancel = info_button(w,h);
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

static void pdf_fixture(const char *path) {
  const char *objects[] = {
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 160 200] /Contents 5 0 R >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 160] /Contents 6 0 R >>",
    "<< /Length 25 >>\nstream\n1 0 0 rg 0 0 160 200 re f\nendstream",
    "<< /Length 25 >>\nstream\n0 0 1 rg 0 0 200 160 re f\nendstream",
  };
  enum { OBJECTS = sizeof objects / sizeof *objects };
  FILE *out = fopen(path,"wb");
  assert(out);
  fputs("%PDF-1.4\n",out);
  long offsets[OBJECTS];
  for (size_t i = 0; i < OBJECTS; ++i) {
    offsets[i] = ftell(out);
    fprintf(out,"%zu 0 obj\n%s\nendobj\n",i+1,objects[i]);
  }
  long start = ftell(out);
  fprintf(out,"xref\n0 %d\n0000000000 65535 f \n",OBJECTS+1);
  for (size_t i = 0; i < OBJECTS; ++i) fprintf(out,"%010ld 00000 n \n",offsets[i]);
  fprintf(out,"trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%ld\n%%%%EOF\n",OBJECTS+1,start);
  assert(!fclose(out));
}

static void verify_pdf_preview(const char *home) {
  char path[PATH_MAX], shortcut[PATH_MAX], broken[PATH_MAX];
  assert(path_in(home,"報告 兩頁.pdf",path,sizeof path) &&
         path_in(home,"PDF 捷徑",shortcut,sizeof shortcut) &&
         path_in(home,"損毀.pdf",broken,sizeof broken));
  pdf_fixture(path);
  assert(!symlink(path,shortcut));
  FILE *out = fopen(broken,"wb");
  assert(out && fputs("%PDF-1.4\n損毀的檔案",out) >= 0 && !fclose(out));
  list(home,0);
  finish();
  render(NULL);
  select_name("PDF 捷徑");
  files_key(KEY_SPACE,true);
  assert(files->view == PREVIEW_ITEM && files->child > 0);
  finish();
  assert(files_image_visible() && files->image.pdf.number == 1 && files->image.pdf.count == 2 &&
         files->image.width < files->image.height && !can_step_preview_page(-1) && !can_export_image());
  assert(files->image.pixels[files->image.length/(2*sizeof(uint32_t))] == 0xff0000);
  render(getenv("AOS_PDF_PREVIEW_SCREENSHOT"));
  files_key(KEY_PAGEDOWN,true);
  assert(files->view == PREVIEW_ITEM && files->child > 0);
  finish();
  assert(files_image_visible() && files->image.pdf.number == 2 &&
         files->image.width > files->image.height && !can_step_preview_page(1));
  assert(files->image.pixels[files->image.length/(2*sizeof(uint32_t))] == 0x0000ff);
  const struct Window *window = window_get(WIN_FILES);
  int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
  struct ControlRect back = preview_page_button(h,-1);
  files_tap(back.x+12,back.y+12,w,h);
  finish();
  assert(files_image_visible() && files->image.pdf.number == 1);
  assert(!unlink(shortcut) && !symlink(broken,shortcut));
  files_key(KEY_PAGEDOWN,true);
  finish();
  assert(files->view == PREVIEW_ITEM && files->notice == T_files_info_changed && !files->image.pixels);
  files_key(KEY_ESCAPE,true);
  select_name("損毀.pdf");
  files_key(KEY_SPACE,true);
  finish();
  assert(files->view == PREVIEW_ITEM && files->notice == T_files_pdf_invalid);
  files_key(KEY_ESCAPE,true);
  select_name("報告 兩頁.pdf");
  files_key(KEY_ENTER,true);
  finish();
  assert(files_image_visible() && files->image.pdf.number == 1);
  files_key(KEY_PAGEDOWN,true);
  files_key(KEY_ESCAPE,true);
  finish();
  assert(files->view == BROWSER && !files->image.pixels);
  puts("PDF 預覽、頁次按鍵、圖示、不同頁面、來源變更及取消均通過。");
}

static void verify_font_preview(const char *home) {
  char directory[PATH_MAX];
  assert(path_in(home,"Projects",directory,sizeof directory));
  list(directory,0);
  finish();
  render(NULL);
  select_name("Preview.ttf");
  files_key(KEY_SPACE,true);
  finish();
  assert(files->view == IMAGE && files->image.font.count == 1 &&
         files->image.font.glyphs > 100 && files->image.font.family[0] && files->image.font.outlines);
  size_t dark = 0, edge = 0;
  for (size_t i = 0; i < files->image.length/sizeof *files->image.pixels; ++i) {
    unsigned pixel = files->image.pixels[i];
    dark += pixel == 0x212834;
    edge += pixel != 0x212834 && pixel != 0xffffff;
  }
  assert(dark > 100 && edge > 100);
  render(getenv("AOS_FONT_PREVIEW_SCREENSHOT"));
  unsigned pixels, alpha;
  uint64_t revision;
  assert(linux_layer_info(&pixels,&alpha,&revision) == files->image.pixels);
  assert(pixels*sizeof(uint32_t) == files->image.length && !alpha && revision);
  files_key(KEY_SPACE,true);
  assert(files->view == BROWSER);

  select_name("Preview.otf");
  files_key(KEY_ENTER,true);
  finish();
  assert(files->view == IMAGE && files->image.font.count == 1 && files->image.font.outlines);
  files_key(KEY_ESCAPE,true);
  select_name("Preview.ttc");
  files_key(KEY_ENTER,true);
  finish();
  assert(files->view == IMAGE && files->image.font.count > 1 && !can_step_preview_page(-1));
  unsigned faces = files->image.font.count;
  char style[sizeof files->image.font.style];
  snprintf(style,sizeof style,"%s",files->image.font.style);
  files_key(KEY_PAGEDOWN,true);
  assert(files->child > 0 && files->view == PREVIEW_ITEM);
  finish();
  assert(files->view == IMAGE && files->image.font.index == 1 &&
         files->image.font.count == faces && files->image.font.family[0] && strcmp(style,files->image.font.style));
  const struct Window *window = window_get(WIN_FILES);
  int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
  struct ControlRect previous = preview_page_button(h,-1);
  files_tap(previous.x+12,previous.y+12,w,h);
  finish();
  assert(files->image.font.index == 0 && !strcmp(style,files->image.font.style));
  struct ControlRect hex = hex_switch_button(w,h);
  files_tap(hex.x+12,hex.y+12,w,h);
  finish();
  assert(files->view == HEX_PREVIEW && files->hex.data[0] == 't');
  files_key(KEY_ESCAPE,true);

  select_name("Text.txt");
  files_key(KEY_SPACE,true);
  finish();
  assert(files->view == TEXT && strstr(files->text,"true or false"));
  files_key(KEY_SPACE,true);
  select_name("Broken.ttf");
  files_key(KEY_SPACE,true);
  finish();
  assert(files->view == HEX_PREVIEW && files->hex.count);
  files_key(KEY_ESCAPE,true);
  verify_image_preview();
  puts("字型預覽、CFF 點陣化、字型集合切換、十六進位與文字辨識均通過。");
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
  assert(files->request==OPEN_ITEM && files->child>0);
  finish();
  assert(files->view==ZIP_CONTENT && !files->notice && files->zip->total==36 && files->zip->count==PAGE);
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
  render(NULL);
  const struct ControlRect folder_row = list_view_row(file_rows(w,h),0);
  files_tap(folder_row.x+12,folder_row.y+12,w,h);
  assert(files->zip->selected==1 && !zip_member_ready());
  files_key(KEY_END,true);
  finish();
  render(NULL);
  assert(zip_member_ready());
  const char *member = files->zip->rows[files->zip->selected-files->zip->first-1].name;
  const char *base = strrchr(member,'/');
  assert(base && make_path(base+1,path,sizeof path) && access(path,F_OK) && errno==ENOENT);
  char output[PATH_MAX];
  assert(snprintf(output,sizeof output,"%s",path)>0);
  struct timespec updated[] = {{0,UTIME_OMIT},{1700000000,0}};
  assert(!utimensat(AT_FDCWD,files->zip->path,updated,0));
  struct ControlRect extract = zip_member_button(w,h);
  files_tap(extract.x+8,extract.y+8,w,h);
  finish();
  assert(files->notice==T_files_zip_changed && !zip_member_ready() && access(output,F_OK));
  struct ControlRect reload = zip_reload_button(w);
  files_tap(reload.x+8,reload.y+8,w,h);
  finish();
  assert(!files->notice && *files->zip->revision);
  files_key(KEY_END,true);
  finish();
  render(getenv("AOS_FILES_ARCHIVE_MEMBER_SCREENSHOT"));
  assert(zip_member_ready());
  files_tap(extract.x+8,extract.y+8,w,h);
  assert(files->request==ZIP_MEMBER && files->child>0);
  finish();
  assert(files->view==ZIP_CONTENT && files->notice==T_files_zip_member_saved);
  FILE *single = fopen(output,"r");
  char content[72];
  assert(single && fgets(content,sizeof content,single) && !strcmp(content,"ZIP 測試內容\n") && !fclose(single));
  assert(!unlink(output));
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

static void verify_zip_selection(const char *home) {
  char directory[PATH_MAX], path[PATH_MAX];
  assert(path_in(home,"ZIPSelection",directory,sizeof directory) && !mkdir(directory,0755));
  struct stat owner;
  assert(!stat(home,&owner) && !chown(directory,owner.st_uid,owner.st_gid));
  assert(path_in(directory,"資料夾",path,sizeof path) && !mkdir(path,0755));
  assert(path_in(directory,"筆記.txt",path,sizeof path));
  FILE *note = fopen(path,"w");
  assert(note && fputs("保留原始檔案\n",note)>=0 && !fclose(note));
  assert(path_in(directory,"Archive.zip",path,sizeof path));
  int previous = open(path,O_WRONLY|O_CREAT|O_EXCL,0644);
  assert(previous>=0 && write(previous,"原始 ZIP",strlen("原始 ZIP"))==(ssize_t)strlen("原始 ZIP") && !close(previous));
  for (int i=0; i<PAGE; ++i) {
    assert(snprintf(path,sizeof path,"%s/filler-%02d.txt",directory,i)<(int)sizeof path);
    int file = open(path,O_WRONLY|O_CREAT|O_EXCL,0644);
    assert(file>=0 && !close(file));
  }

  list(directory,0);
  finish();
  render(NULL);
  select_name("資料夾");
  files_scroll(PAGE*2);
  finish();
  render(NULL);
  assert(files->start>0);
  pick_name("筆記.txt",true);
  assert(files->picked.count==2);
  assert(files_can_transfer(FILE_ZIP_PACK) && !files_can_transfer(FILE_ZIP_UNPACK));
  const struct Window *win = window_get(WIN_FILES);
  int w = win->w-4, h = win->h-40-FILES_TAB_STRIP;
  struct ListView rows = file_rows(w,h);
  assert(files_context(rows.area.x+40,rows.area.y+(files->selection-files->top)*ROW+12,w,h));
  assert(files->picked.count==2);
  struct ControlRect action = zip_action_button(w,h);
  files_tap(action.x+8,action.y+8,w,h);
  assert(files->request==ZIP_PACK && files->child>0);
  finish();
  assert(files->notice==T_files_zip_created);
  assert(path_in(directory,"Archive.zip",path,sizeof path));
  char original[sizeof "原始 ZIP"] = {0};
  previous = open(path,O_RDONLY);
  assert(previous>=0 && read(previous,original,sizeof original)==sizeof "原始 ZIP"-1 &&
         !strcmp(original,"原始 ZIP") && !close(previous));
  files_scroll(-PAGE*2);
  finish();
  render(NULL);
  select_name("Archive 2.zip");
  files_key(KEY_ENTER,true);
  finish();
  assert(files->view==ZIP_CONTENT && files->zip->total==2);
  assert(files->zip->rows[0].kind=='d' && !strcmp(files->zip->rows[0].name,"資料夾/"));
  assert(files->zip->rows[1].kind=='f' && !strcmp(files->zip->rows[1].name,"筆記.txt"));
  files_key(KEY_ESCAPE,true);

  assert(path_in(directory,"取消測試.bin",path,sizeof path));
  int large = open(path,O_WRONLY|O_CREAT|O_EXCL,0644);
  assert(large>=0 && !ftruncate(large,96*1024*1024) && !close(large));
  list(directory,0);
  finish();
  render(NULL);
  files_scroll(PAGE*2);
  finish();
  render(NULL);
  select_name("取消測試.bin");
  pick_name("筆記.txt",true);
  files_transfer(FILE_ZIP_PACK);
  uint64_t deadline = milliseconds()+6000;
  while (files->child > 0 && !transfer_active() && milliseconds() < deadline) {
    struct pollfd event = {files_fd(),POLLIN,0};
    poll(&event,1,20);
    files_poll();
  }
  assert(transfer_active() && files->progress.total==2);
  render(getenv("AOS_ZIP_PROGRESS_SCREENSHOT"));
  struct ControlRect cancel = transfer_cancel_button(w,h);
  files_tap(cancel.x+8,cancel.y+8,w,h);
  assert(files->progress.stopping);
  finish();
  assert(files->notice==T_files_zip_cancelled);
  assert(path_in(directory,"Archive 3.zip",path,sizeof path) && access(path,F_OK) && errno==ENOENT);
  DIR *listing = opendir(directory);
  assert(listing);
  for (struct dirent *item; (item=readdir(listing));)
    assert(strncmp(item->d_name,".agenticos-archive-",sizeof ".agenticos-archive-"-1));
  assert(!closedir(listing));
  puts("檔案管理器多選 ZIP、保留同名檔案、檢視內容和取消均通過。");
}

static void verify_tar_ui(const char *home) {
  char projects[PATH_MAX], source[PATH_MAX], path[PATH_MAX];
  assert(path_in(home,"Projects",projects,sizeof projects));
  assert(path_in(projects,"TarSource",source,sizeof source) && !mkdir(source,0755));
  for (int i = 0; i < 35; ++i) {
    assert(snprintf(path,sizeof path,"%s/項目-%02d.txt",source,i)>0);
    FILE *item = fopen(path,"w");
    assert(item && fputs("TAR 測試內容\n",item)>=0 && !fclose(item));
  }
  static const char *const names[] = {"來源.TAR","下載.TAR.GZ","套件.TGZ"};
  for (size_t i = 0; i < sizeof names/sizeof *names; ++i) {
    assert(path_in(projects,names[i],path,sizeof path));
    pid_t child = fork();
    assert(child>=0);
    if (!child) {
      execlp("tar","tar",i ? "-czf" : "-cf",path,"-C",projects,"TarSource",(char *)NULL);
      _exit(127);
    }
    int status;
    assert(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==0);
    list(projects,0);
    finish();
    render(NULL);
    select_name(names[i]);
    assert(files_can_transfer(FILE_ZIP_UNPACK));
    files_key(i == 1 ? KEY_SPACE : KEY_ENTER,true);
    finish();
    assert(files->view==ZIP_CONTENT && !files->notice && files->zip->total==36 && files->zip->count==PAGE);
    assert(tar_name(files->zip->path) && files->zip->rows[0].kind=='d');
    render(i == 1 ? getenv("AOS_FILES_TAR_SCREENSHOT") : NULL);
    files_key(KEY_END,true);
    finish();
    assert(files->zip->first+(size_t)files->zip->top==36-(size_t)files->zip->visible);
    if (i == 1) {
      files_key(KEY_SPACE,true);
      assert(files->view==BROWSER && !files->zip);
      files_key(KEY_ENTER,true);
      finish();
      assert(files->view==ZIP_CONTENT && files->zip->total==36);
    }
    render(NULL);
    files_key(KEY_END,true);
    finish();
    render(NULL);
    assert(zip_member_ready());
    const char *selected = files->zip->rows[files->zip->selected-files->zip->first-1].name;
    assert(strrchr(selected,'/') && make_path(strrchr(selected,'/')+1,path,sizeof path));
    files_key(KEY_ENTER,true);
    finish();
    assert(files->view==ZIP_CONTENT && files->notice==T_files_zip_member_saved);
    FILE *single = fopen(path,"r");
    char content[64];
    assert(single && fgets(content,sizeof content,single) && !strcmp(content,"TAR 測試內容\n") && !fclose(single));
    assert(!unlink(path));
    const struct Window *window = window_get(WIN_FILES);
    int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
    struct ControlRect button = zip_unpack_button(w,h);
    files_tap(button.x+8,button.y+8,w,h);
    finish();
    assert(files->view==BROWSER && files->notice==T_files_zip_extracted);
    char extracted[PATH_MAX], expected[PATH_MAX];
    assert(snprintf(extracted,sizeof extracted,"TarSource %zu",i+2)>0);
    assert(path_in(projects,extracted,expected,sizeof expected) && !strcmp(files->dir,expected));
    assert(make_path("項目-00.txt",path,sizeof path));
    FILE *copied = fopen(path,"r");
    char line[64];
    assert(copied && fgets(line,sizeof line,copied) && !strcmp(line,"TAR 測試內容\n") && !fclose(copied));
  }
  assert(path_in(source,"large-member.dat",path,sizeof path));
  int fd = open(path,O_WRONLY|O_CREAT|O_EXCL,0644);
  assert(fd>=0 && !ftruncate(fd,64*1024*1024) && !close(fd));
  assert(path_in(projects,"cancel-member.tgz",path,sizeof path));
  pid_t child = fork();
  assert(child>=0);
  if (!child) {
    execlp("tar","tar","-czf",path,"-C",source,"large-member.dat",(char *)NULL);
    _exit(127);
  }
  int status;
  assert(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==0);
  list(projects,0);
  finish();
  render(NULL);
  select_name("cancel-member.tgz");
  files_key(KEY_ENTER,true);
  finish();
  render(NULL);
  files_key(KEY_HOME,true);
  assert(zip_member_ready());
  files_key(KEY_ENTER,true);
  assert(files->request==ZIP_MEMBER && files->child>0);
  for (uint64_t until = milliseconds()+2000; !transfer_active() && files->child>0 && milliseconds()<until;) {
    struct pollfd event = {files_fd(),POLLIN,0};
    poll(&event,1,20);
    files_poll();
  }
  assert(transfer_active());
  files_key(KEY_ESCAPE,true);
  finish();
  assert(files->view==ZIP_CONTENT && files->notice==T_files_zip_member_cancelled);
  assert(path_in(projects,"large-member.dat",path,sizeof path) && access(path,F_OK) && errno==ENOENT);
  DIR *directory = opendir(projects);
  assert(directory);
  for (struct dirent *item; (item = readdir(directory));)
    assert(strncmp(item->d_name,".agenticos-archive-",sizeof ".agenticos-archive-"-1));
  closedir(directory);
  puts("TAR、TAR.GZ、TGZ 的跨頁檢視、單檔與整份解壓以及取消測試通過。");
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
static void focus_file_menu_action(enum FileAction action) {
  assert(files_can_transfer(action));
  if (files_can_transfer(FILE_SHOW_LINK_TARGET)) {
    menu_key(KEY_DOWN);
    if (action == FILE_SHOW_LINK_TARGET) return;
  }
  if (files_can_transfer(FILE_GROUP_SELECTION)) {
    menu_key(KEY_DOWN);
    if (action == FILE_GROUP_SELECTION) return;
  }
  if (files_can_transfer(FILE_OPEN_WITH)) menu_key(KEY_DOWN);
  if (files_can_transfer(FILE_PRINT)) {
    menu_key(KEY_DOWN);
    if (action==FILE_PRINT) return;
  }
  for (enum FileAction row=FILE_COPY; row<=action; ++row)
    if (files_can_transfer(row)) menu_key(KEY_DOWN);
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

static void verify_kind_order(const char *home) {
  char directory[PATH_MAX], path[PATH_MAX];
  assert(path_in(home,"種類排序",directory,sizeof directory) && !mkdir(directory,0755));
  assert(path_in(directory,"資料夾.md",path,sizeof path) && !mkdir(path,0755));
  assert(path_in(directory,"符號連結.md",path,sizeof path) && !symlink("missing.md",path));
  assert(path_in(directory,"管線.txt",path,sizeof path) && !mkfifo(path,0644));
  const char *const sample[] = {"01.txt","02.ZIP","03.md","04.MD","05無副檔名",".secret","06."};
  // 擴充 TXT 群組以驗證第一頁之外的排序及同類項目的檔名順序。
  for (unsigned i=0; i<PAGE; ++i) {
    char name[24];
    snprintf(name,sizeof name,"10-%02u.txt",i);
    assert(path_in(directory,name,path,sizeof path));
    FILE *text = fopen(path,"wb");
    assert(text && fputs("請保留原檔\n",text) >= 0 && !fclose(text));
  }
  for (size_t i=0; i<sizeof sample/sizeof sample[0]; ++i) {
    assert(path_in(directory,sample[i],path,sizeof path));
    FILE *text = fopen(path,"wb");
    assert(text && fputs("範例\n",text) >= 0 && !fclose(text));
  }
  list_ordered(directory,0,(struct FileOrder){SORT_NAME,false});
  finish();
  render(NULL);
  pick_sort_header(SORT_KIND);
  assert(!files->notice && files->start == 0 && files->order.column == SORT_KIND && !files->order.descending);
  assert(files->entries[0].kind == 'd' && !strcmp(files->entries[1].name,"03.md") &&
         !strcmp(files->entries[2].name,"04.MD") && !strcmp(files->entries[3].name,"01.txt"));
  char extension[NAME*3];
  assert(!strcmp(entry_kind_label(&files->entries[1],extension),"MD"));
  scroll_to(PAGE);
  finish();
  assert(files->start == PAGE && !strcmp(files->entries[0].name,"10-20.txt"));
  page(0);
  finish();
  render(NULL);
  select_name("04.MD");
  files_key(KEY_SPACE,true);
  finish();
  assert(files->view == TEXT);
  files_key(KEY_RIGHT,true);
  finish();
  assert(files->view == TEXT && !strcmp(files->preview_label,"01.txt"));
  files_key(KEY_ESCAPE,true);
  assert(linux_surface_key(KEY_F7,true));
  linux_surface_key(KEY_F7,false);
  finish();
  assert(!files->notice && files->order.descending && files->entries[0].kind == 'd' &&
         files->entries[1].kind == 'o' && files->entries[2].kind == 'l' &&
         !strcmp(files->entries[3].name,"02.ZIP"));
  render(getenv("AOS_FILES_KIND_SCREENSHOT"));
  puts("類型欄首、F7、跨頁與相鄰預覽排序通過。");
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
  assert(clipboard_row < menu.count);
  enum { MENU_PAD = 5, MENU_TITLE = 29, MENU_ROW = 32 };
  int screen_height = HEIGHT-LINUX_STATUS_HEIGHT;
  int root_height = MENU_PAD*2+MENU_TITLE+MENU_ROW*menu.count;
  assert(root_height <= screen_height-4);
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
  assert(!strcmp(clipboard_files.path,renamed) && !clipboard_files.cut);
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
  struct ControlRect edit = terminal_edit_button(h);
  files_tap(edit.x+6,edit.y+6,w,h);
  uint64_t session = files->editor_session;
  assert(session && terminal_editor_running(session) && window_focus() == WIN_TERMINAL);
  struct pollfd event = {terminal_fd(false),POLLIN,0};
  assert(event.fd >= 0 && poll(&event,1,5000) > 0 && (event.revents & POLLIN));
  terminal_poll(NULL,0,milliseconds());
  terminal_bytes(false,"iEdited in vi 中文\x1b");
  /* 比照實際輸入，讓 vi 先辨識單獨的 Esc，再送出儲存命令。 */
  const struct timespec escape_delay = {.tv_nsec=170000000};
  assert(!nanosleep(&escape_delay,NULL));
  terminal_bytes(false,":wq\r");
  uint64_t deadline = milliseconds()+6500;
  while (terminal_editor_running(session) && milliseconds() < deadline) {
    poll(&event,1,20);
    terminal_poll(NULL,0,milliseconds());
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
  assert(!strcmp(clipboard_files.path,downloads) && !clipboard_files.cut && !strcmp(files->dir,docs));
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
  focus_file_menu_action(FILE_FAVORITE);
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

static void verify_file_hint(unsigned title,struct ControlRect button) {
  occlusion_draw_scene();
  const struct Window *w = window_get(WIN_FILES);
  struct ControlRect hint = occlusion_hint_box(WIN_FILES,title);
  assert(hint.w == button.w && hint.h == button.h);
  assert(hint.x == w->x+2+button.x && hint.y == w->y+36+FILES_TAB_STRIP+button.y);
}

static void verify_navigation_shortcuts(const char *home) {
  for (unsigned size=0; size<2; ++size) {
    const struct Window *window = window_get(WIN_FILES);
    assert(window->placement == WINDOW_FLOATING);
    if (size) {
      int x = window->x+window->w-1, y = window->y+window->h/2+LINUX_STATUS_HEIGHT;
      int delta = window->w-window->min_w;
      linux_pointer(x,y,true,true);
      linux_pointer(x-delta,y,true,true);
      linux_pointer(x-delta,y,false,true);
    }
    int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
    int left = content_left(w);
    assert((left > 12) == !size);
    struct ControlRect new_file = create_entry_button(left,false);
    struct ControlRect new_folder = create_entry_button(left,true);
    assert(new_file.x == left && new_file.x+new_file.w < new_folder.x);
    assert(new_folder.x+new_folder.w < transfer_button(left,FILE_COPY).x);
    assert(new_folder.y+new_folder.h+8 <= navigation_button(left,NAV_BACK).y);
    assert(path_bar(w,left,favorite_current()).field.y == navigation_button(left,NAV_BACK).y);
    assert(transfer_button(left,FILE_PASTE).x+transfer_button(left,FILE_PASTE).w < recent_navigation(w).x);
    verify_file_hint(T_files_new_file,new_file);
    verify_file_hint(T_files_new,new_folder);
    tap_browser(new_file);
    assert(files->view == NEW_FILE && !strcmp(files->selected_path,home));
    menu_key(KEY_ESCAPE);
    tap_browser(new_folder);
    assert(files->view == NEW_FOLDER && !strcmp(files->selected_path,home));
    menu_key(KEY_ESCAPE);
    struct ControlRect search = search_shortcut(w,h);
    verify_file_hint(T_files_search,search);
    files_tap(search.x+search.w+12,search.y+search.h/2,w,h);
    assert(files->view == BROWSER);
    tap_browser(search);
    assert(files->view == SEARCH_FORM);
    menu_key(KEY_ESCAPE);
    assert(files->view == BROWSER);

    tap_browser(trash_navigation(w,h));
    finish();
    assert(files->view == TRASH);
    struct ControlRect back = trash_back_shortcut(w);
    verify_file_hint(T_back,back);
    tap_browser(back);
    finish();
    assert(files->view == BROWSER && !strcmp(files->dir,home));
  }
  char path[PATH_MAX];
  assert(snprintf(path,sizeof path,"%s/offset.bin",home)>0);
  FILE *binary = fopen(path,"wb");
  unsigned char bytes[512] = {0};
  assert(binary && fwrite(bytes,1,sizeof bytes,binary)==sizeof bytes && !fclose(binary));
  list(home,0);
  finish();
  render(NULL);
  select_name("offset.bin");
  files_key(KEY_SPACE,true);
  finish();
  assert(files->view == HEX_PREVIEW && files->hex.ready);
  const struct Window *window = window_get(WIN_FILES);
  struct ControlRect offset = hex_jump_button(window->w-4,window->h-40-FILES_TAB_STRIP);
  verify_file_hint(T_files_hex_offset,offset);
  tap_browser(offset);
  assert(files->hex.editing && files_editor());
  snprintf(files_editor(),PATH_MAX,"0x100");
  menu_key(KEY_ENTER);
  finish();
  assert(files->hex.ready && files->hex.offset==256);
  assert(!unlink(path));
  puts("寬窄視窗的新增工具列間距、提示與點擊，以及搜尋、垃圾桶和十六進位偏移均通過。");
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

static void finish_directory_update(void) {
  uint64_t until = milliseconds()+6000;
  do {
    struct pollfd events[] = {{files_watch_fd(),POLLIN,0},{files_fd(),POLLIN,0}};
    int wait = files->watch.due || files->child > 0 ? 20 : 0;
    assert(poll(events,2,wait)>=0);
    if (events[0].revents&POLLIN) files_watch_poll();
    files_poll();
  } while ((files->watch.due || files->child > 0) && milliseconds()<until);
  assert(!files->watch.due && files->child<=0);
}

static void write_watch_file(const char *path,const char *contents) {
  FILE *file = fopen(path,"w");
  assert(file && fputs(contents,file)>=0 && !fclose(file));
}

static void verify_directory_watch(const char *home) {
  char dir[PATH_MAX], moved[PATH_MAX], kept[PATH_MAX], replaced[PATH_MAX], staged[PATH_MAX];
  assert(snprintf(dir,sizeof dir,"%s/monitored",home)>0 && !mkdir(dir,0755));
  assert(snprintf(moved,sizeof moved,"%s/renamed-outside",home)>0);
  assert(path_in(dir,"keep.txt",kept,sizeof kept) && path_in(dir,"replace.txt",replaced,sizeof replaced));
  assert(path_in(dir,"replace.tmp",staged,sizeof staged));
  write_watch_file(kept,"original");
  write_watch_file(replaced,"old");
  go_to(dir);
  finish_directory_update();
  assert(files->count==2 && files->watch.id>0);
  render(NULL);
  select_name("keep.txt");
  pick_name("replace.txt",true);

  write_watch_file(kept,"size after editing");
  write_watch_file(staged,"new file");
  assert(!rename(staged,replaced));
  finish_directory_update();
  assert(files->count==2 && files->picked.count==1 && !strcmp(files->picked.names[0],"keep.txt"));
  assert(files->entries[0].size==strlen("size after editing"));

  struct Files *first = files;
  new_tab(dir);
  finish_directory_update();
  assert(tab_count==2 && files->watch.id==first->watch.id);
  write_watch_file(staged,"third file");
  finish_directory_update();
  assert(files->count==3 && first->count==2 && first->watch.due && first->child<=0);
  close_tab(active_tab);
  assert(files==first && files->watch.id>0);
  finish_directory_update();
  assert(files->count==3);
  assert(!rename(dir,moved));
  finish_directory_update();
  assert(files->notice==T_files_missing && !files->count && !files->watch.id);
  window_close(WIN_FILES);
  assert(files_watch_fd()==-1);
  puts("資料夾外部變更會更新目前分頁，保留有效的選取，切換分頁後更新清單。");
}

static bool has_entry(const char *name) {
  for (int i = 0; i < files->count; ++i)
    if (!strcmp(files->entries[i].name,name)) return true;
  return false;
}

static void finish_picker(void) {
  uint64_t until = milliseconds()+6000;
  while (file_picker_reap_pending() || file_picker_fd() >= 0) {
    assert(milliseconds() < until);
    struct pollfd event = {file_picker_fd(),POLLIN,0};
    poll(&event,1,15);
    file_picker_poll();
  }
}

static void verify_file_comparison(void) {
  render(NULL);
  select_name("01-first.bin");
  files_show_info();
  finish();
  assert(files->view == PROPERTIES && can_compare());
  const struct Window *window = window_get(WIN_FILES);
  const int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
  struct ControlRect copy = copy_path_button(h);
  for (unsigned language = 0; language < UI_LANGUAGE_COUNT; ++language) {
    desktop_set_language(language);
    assert(compare_button(536,h).x > copy.x+copy.w);
  }
  desktop_set_language(1);
  struct ControlRect compare = compare_button(w,h);
  files_tap(compare.x+8,compare.y+8,w,h);
  assert(window_focus() == WIN_FILE_PICKER);
  finish_picker();
  assert(file_picker_key(KEY_HOME,true,false,false));
  assert(file_picker_key(KEY_DOWN,true,false,false));
  assert(file_picker_key(KEY_ENTER,true,false,false));
  finish_picker();
  assert(window_focus() == WIN_FILES && files->info->comparison.open);
  finish();
  struct FileComparison *result = &files->info->comparison;
  assert(result->outcome == 'd' && result->byte == 65538 && result->line == 3);
  assert(result->left_size == 65539 && result->right_size == 65539);
  render(getenv("AOS_FILE_COMPARE_SCREENSHOT"));
  assert(files_key(KEY_F7,true));
  finish();
  assert(result->text.open && !result->text.patch && files->notice == T_files_diff_binary);
  assert(files_key(KEY_ESCAPE,true) && result->open && !result->text.open && result->outcome == 'd');

  assert(files_key(KEY_TAB,true) && result->choose_focus);
  assert(files_key(KEY_ENTER,true) && window_focus() == WIN_FILE_PICKER);
  finish_picker();
  assert(file_picker_key(KEY_END,true,false,false) && file_picker_key(KEY_ENTER,true,false,false));
  finish_picker();
  finish();
  assert(result->outcome == 'e' && !result->byte && !result->line);

  assert(files_key(KEY_F5,true) && files->child > 0);
  struct ControlRect cancel = info_button(w,h);
  files_tap(cancel.x+8,cancel.y+8,w,h);
  finish();
  assert(files->notice == T_files_compare_cancelled && !result->outcome);
  assert(files_key(KEY_ESCAPE,true) && files->view == PROPERTIES && !result->open);
  assert(files_key(KEY_ESCAPE,true) && files->view == BROWSER);
  puts("比較入口、選擇檔案、二進位差異、相同與取消驗證通過。");
}

static void verify_text_comparison(void) {
  render(NULL);
  select_name("01-before.txt");
  files_show_info();
  finish();
  assert(files_key(KEY_F6,true) && window_focus() == WIN_FILE_PICKER);
  finish_picker();
  assert(file_picker_key(KEY_HOME,true,false,false) && file_picker_key(KEY_DOWN,true,false,false));
  assert(file_picker_key(KEY_ENTER,true,false,false));
  finish_picker();
  finish();
  assert(can_text_diff() && window_focus() == WIN_FILES);
  const struct Window *window = window_get(WIN_FILES);
  const int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
  struct ControlRect action = text_diff_button(w);
  files_tap(action.x+10,action.y+10,w,h);
  assert(text_comparison() && files->child > 0);
  files_tap(action.x+10,action.y+10,w,h);
  finish();
  assert(text_comparison() && files->notice == T_files_compare_cancelled);
  assert(files_key(KEY_F5,true));
  finish();
  struct TextComparison *text = text_comparison();
  assert(text && text->patch && !text->truncated && text->count > 25);
  assert(strstr(text->patch,"-原始標題\n") && strstr(text->patch,"+更新標題\n"));
  render(getenv("AOS_FILE_TEXT_DIFF_SCREENSHOT"));
  assert(text->top == 0 && text->visible < text->count);
  assert(files_key(KEY_END,true) && text->top == text->count-text->visible);
  files_scroll(-1);
  assert(text->top+1 == text->count-text->visible);
  assert(files_key(KEY_HOME,true) && text->top == 0);
  action = text_diff_copy(w);
  files_tap(action.x+10,action.y+10,w,h);
  char clipboard[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(clipboard) && !strcmp(clipboard,text->patch));
  clipboard_clear();
  files_shortcut(KEY_LEFT_CTRL,KEY_COPY);
  assert(clipboard_paste(clipboard) && !strcmp(clipboard,text->patch));
  for (unsigned language = 0; language < UI_LANGUAGE_COUNT; ++language) {
    desktop_set_language(language);
    render(NULL);
  }
  desktop_set_language(1);
  assert(files_key(KEY_ESCAPE,true) && can_text_diff() && !text_comparison());
  assert(files_key(KEY_ESCAPE,true) && files->view == PROPERTIES);
  puts("逐行差異、取消重試、鍵盤和滾輪捲動、複製與返回原比較均通過。");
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
  int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
  struct ControlRect button = info_button(w,h);
  for (unsigned locale = 0; locale < UI_LANGUAGE_COUNT; ++locale) {
    desktop_set_language(locale);
    verify_file_hint(T_files_checksum,button);
    verify_file_hint(T_files_tags,properties_tags_button(w));
    verify_file_hint(compare_caption(),compare_button(w,h));
  }
  desktop_set_language(1);
  tap_browser(button);
  assert(files->info->checksum_open && files->request == INFO_CHECKSUM && files->child > 0);
  verify_file_hint(T_cancel_action,button);
  tap_browser(button);
  finish();
  assert(!checksum_ready() && files->notice == T_files_checksum_cancelled);
  tap_browser(button);
  finish();
  assert(checksum_ready() && files->info->checksum_progress == 100 && !strcmp(files->info->checksum,hash));
  verify_file_hint(T_hardware_refresh,button);
  verify_file_hint(T_files_checksum_copy,copy_path_button(h));
  tap_browser(copy_path_button(h));
  char copied[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(copied) && !strcmp(copied,hash));
  clipboard_clear();
  files_shortcut(KEY_LEFT_CTRL,KEY_COPY);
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

static void verify_file_shortcuts(void) {
  verify_file_checksum();
  files_find();
  assert(files->view == SEARCH_FORM);
  verify_file_hint(T_files_saved_searches,saved_searches_button());
  verify_file_hint(T_files_tag_search,tag_search_button());
  tap_browser(tag_search_button());
  assert(files->view == TAG_SEARCH);
  menu_key(KEY_ESCAPE);
  if (files->view == SEARCH_FORM) menu_key(KEY_ESCAPE);
  finish();
  assert(files->view == BROWSER);

  char path[PATH_MAX];
  assert(make_path("shortcut-preview.txt",path,sizeof path));
  int fd = open(path,O_CREAT|O_WRONLY|O_EXCL,0644);
  assert(fd >= 0 && write(fd,"preview\n",8) == 8 && !close(fd));
  assert(start_preview(path,"shortcut-preview.txt",'f',false));
  finish();
  const struct Window *window = window_get(WIN_FILES);
  assert(files->view == TEXT && can_edit_preview());
  verify_file_hint(T_text_edit,text_edit_button(window->h-40-FILES_TAB_STRIP));
  assert(!unlink(path));
}

static void verify_print_ipc(const char *path,bool available,bool should_open) {
  char *args[]={"agenticos","--print","open",(char *)path,NULL};
  int output=-1, result;
  pid_t helper=desktop_start_helper("/opt/agenticos/agenticos",args,&output,false);
  assert(helper>0);
  pid_t done=0;
  uint64_t until=milliseconds()+5000;
  while (!done && milliseconds()<until) {
    struct pollfd fds[DESKTOP_OPEN_FDS];
    desktop_open_waiters(fds);
    assert(poll(fds,DESKTOP_OPEN_FDS,15)>=0 || errno==EINTR);
    desktop_open_poll(fds,milliseconds(),available);
    done=waitpid(helper,&result,WNOHANG);
    if (done<0 && errno==EINTR) done=0;
  }
  close(output);
  assert(done==helper && WIFEXITED(result) && (WEXITSTATUS(result)==0)==should_open);
  assert(window_get(WIN_PRINT)->open==should_open);
  if (should_open) window_close(WIN_PRINT);
  print_view_poll();
}

static void verify_print_entries(const char *home) {
  char document[PATH_MAX], folder[PATH_MAX];
  assert(path_in(home,"列印測試.TXT",document,sizeof document) && path_in(home,"資料夾.pdf",folder,sizeof folder));
  int fd=open(document,O_CREAT|O_EXCL|O_WRONLY,0644);
  assert(fd>=0 && write(fd,"document\n",9)==9 && !close(fd) && !mkdir(folder,0755));
  list(home,0);
  finish();
  render(NULL);
  select_name("資料夾.pdf");
  assert(!files_can_transfer(FILE_PRINT));
  select_name("列印測試.TXT");
  pick_name("資料夾.pdf",true);
  assert(!files_can_transfer(FILE_PRINT));
  select_name("列印測試.TXT");
  assert(files_can_transfer(FILE_PRINT));
  files_shortcut(KEY_LEFT_CTRL,KEY_P);
  assert(window_focus()==WIN_PRINT);
  window_close(WIN_PRINT);

  const struct Window *win=window_get(WIN_FILES);
  struct ListView rows=file_rows(win->w-4,win->h-40-FILES_TAB_STRIP);
  linux_pointer(win->x+2+rows.area.x+40,LINUX_STATUS_HEIGHT+win->y+36+FILES_TAB_STRIP+
                rows.area.y+(files->selection-files->top)*ROW+12,false,true);
  linux_pointer_context();
  assert(linux_context_menu_active());
  focus_file_menu_action(FILE_PRINT);
  menu_key(KEY_ENTER);
  assert(window_focus()==WIN_PRINT && !linux_context_menu_active());
  window_close(WIN_PRINT);
  assert(start_preview(document,"列印測試.TXT",'f',true));
  finish();
  assert(files->view==TEXT && files_can_transfer(FILE_PRINT));
  files_shortcut(KEY_LEFT_SUPER,KEY_P);
  assert(window_focus()==WIN_PRINT);
  window_close(WIN_PRINT);

  desktop_open_start();
  verify_print_ipc(document,true,true);
  verify_print_ipc(document,false,false);
  verify_print_ipc(folder,true,false);
  verify_print_ipc(NULL,true,true);
  char shortcuts[4096];
  assert(quick_launch_shortcuts_request("search\tCtrl+P",shortcuts,sizeof shortcuts)>3);
  assert(strstr(shortcuts,"file-print\t") && strstr(shortcuts,"document-print\t"));
  assert(!unlink(document) && !rmdir(folder));
  puts("檔案選取、右鍵列印、預覽快捷鍵與桌面 IPC 通過。");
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

  tap_browser(path_bar(w,left,favorite_current()).editor);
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

static void verify_path_bar(const char *home) {
  char parent[PATH_MAX], child[PATH_MAX], next[PATH_MAX];
  assert(snprintf(parent,sizeof parent,"%s/路徑 測試",home) > 0);
  assert(!mkdir(parent,0755));
  for (int depth = 0; depth < 24; ++depth) {
    assert(snprintf(next,sizeof next,"%s/目錄 %02d",parent,depth) > 0);
    assert(!mkdir(next,0755));
    snprintf(parent,sizeof parent,"%s",next);
  }
  assert(snprintf(next,sizeof next,"%s/位元組-\377",parent) > 0);
  assert(!mkdir(next,0755));
  snprintf(parent,sizeof parent,"%s",next);
  assert(snprintf(child,sizeof child,"%s/目前位置",parent) > 0);
  assert(!mkdir(child,0755));
  list(child,0);
  finish();
  assert(!strcmp(files->dir,child) && files->history_count == 2);

  int w = window_get(WIN_FILES)->w-4, left = content_left(w);
  struct PathBar bar = path_bar(w,left,favorite_current());
  assert(bar.count >= 2 && bar.more.w && bar.buttons[0].end.raw == strlen(child));
  assert(bar.buttons[1].end.raw == strlen(parent));
  char name[NAME*3];
  path_segment_name(bar.buttons[1].end,name,false);
  assert(!strcmp(name,"位元組-�"));
  struct PathBar narrow = path_bar(460,content_left(460),favorite_current());
  assert(narrow.more.w && narrow.count && narrow.buttons[0].end.raw == strlen(child));
  assert(narrow.buttons[0].box.x+narrow.buttons[0].box.w <= narrow.editor.x);
  render(getenv("AOS_FILES_PATH_BAR_SCREENSHOT"));

  tap_browser(bar.buttons[1].box);
  finish();
  assert(!strcmp(files->dir,parent) && can_visit(-1));
  files_shortcut(KEY_LEFT_ALT,KEY_LEFT);
  finish();
  assert(!strcmp(files->dir,child) && can_visit(1));

  tap_browser(bar.more);
  render(getenv("AOS_FILES_PATH_LEVELS_SCREENSHOT"));
  assert(files->view == PATH_LEVELS && files->levels.count > files->levels.visible);
  assert(files->levels.selected == 1);
  files_scroll(3);
  assert(files->levels.top == 3 && scroll_bar_visible(&files->main_scroll));
  menu_key(KEY_END);
  assert(path_level(files->levels.selected).raw == 1 && files->levels.top > 3);
  menu_key(KEY_ESCAPE);
  assert(files->view == BROWSER && !strcmp(files->dir,child));

  files_shortcut(KEY_LEFT_ALT,KEY_DOWN);
  render(NULL);
  assert(files->view == PATH_LEVELS && files->levels.selected == 1 && !files->levels.top);
  menu_key(KEY_ENTER);
  finish();
  assert(!strcmp(files->dir,parent));
  files_shortcut(KEY_LEFT_ALT,KEY_DOWN);
  render(NULL);
  menu_key(KEY_END);
  menu_key(KEY_ENTER);
  finish();
  assert(!strcmp(files->dir,"/") && !path_bar(w,left,favorite_current()).more.w);
  tap_browser(path_bar(w,left,favorite_current()).editor);
  assert(files->view == LOCATION_FORM && files_editor());
  menu_key(KEY_ESCAPE);
  assert(files->view == BROWSER);

  static const char long_name[] = "很長的資料夾名稱用來確認窄視窗的路徑仍能顯示並開啟正確位置";
  assert(snprintf(next,sizeof next,"%s/%s",parent,long_name) > 0 && !mkdir(next,0755));
  list(next,0);
  finish();
  bar = path_bar(w,left,favorite_current());
  assert(bar.count > 1 && bar.buttons[0].box.w-14 < text_width(long_name));
  render(NULL);
  tap_browser(bar.buttons[1].box);
  finish();
  assert(!strcmp(files->dir,parent));
  puts("檔案路徑階層、窄版省略、鍵盤選擇、瀏覽歷程及非 UTF-8 目錄通過。");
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
  while (terminal_reap_pending() && milliseconds()<deadline) terminal_poll(NULL,0,milliseconds());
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

static void verify_external_volume(const char *device,const char *home) {
  if (getenv("AOS_FILES_EXTERNAL_HOTPLUG")) {
    wait_for_volume(device,false);
    puts("EXTERNAL_VOLUME_HOTPLUG_READY");
    fflush(stdout);
  }
  int index = wait_for_volume(device,true);
  assert(!volumes.items[index].id && strlen(volumes.items[index].token) == 64);
  const struct Window *window = window_get(WIN_FILES);
  int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
  int sidebar = shortcut_rows()+1+index;
  struct ControlRect row = list_view_row(folder_rows(h),sidebar-workspace.tree_top);
  files_tap(row.x+22,row.y+12,w,h);
  assert(files->confirmation == CONFIRM_MOUNT && !files->confirm_accept);
  render(getenv("AOS_FILES_EXTERNAL_SCREENSHOT"));
  menu_key(KEY_ENTER);
  assert(!files->confirmation && !files->child && !strcmp(files->dir,home));

  files_tap(row.x+22,row.y+12,w,h);
  files->mount_token[0] = files->mount_token[0] == 'a' ? 'b' : 'a';
  finish_confirmation(true);
  assert(files->notice == T_io_gone && !files->child);
  files_tap(row.x+22,row.y+12,w,h);
  finish_confirmation(true);
  assert(files->child > 0 && files->request == MOUNT_VOLUME);
  finish();
  assert(!files->notice && within_location(files->dir,"/run/media/agenticos-volumes"));
  bool found = false;
  for (int i = 0; i < files->count; ++i)
    if (!strcmp(files->entries[i].name,"marker.txt")) found = true;
  assert(found);
  wait_for_volume(device,false);
  index = wait_for_volume(files->dir,true);
  ask_unmount(&volumes.items[index]);
  finish_confirmation(true);
  finish();
  wait_for_volume(device,true);
  assert(!strcmp(files->dir,home));
  puts("外接磁碟區確認、取消、過期識別保護、掛載、讀取、卸載與側欄更新通過。");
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

static void verify_group_selection(const char *home) {
  enum { ITEMS = 30 };
  struct stat owner, original, moved;
  char directory[PATH_MAX], occupied[PATH_MAX], item[PATH_MAX], group[PATH_MAX], label[32];
  assert(!stat(home,&owner) && path_in(home,"選取項目測試",directory,sizeof directory));
  assert(!mkdir(directory,0755) && !chown(directory,owner.st_uid,owner.st_gid));
  for (int i = 0; i < ITEMS; ++i) {
    snprintf(label,sizeof label,"報告-%02d.txt",i);
    group_fixture(directory,label,"原始內容",&owner);
  }
  assert(path_in(directory,"報告-00.txt",item,sizeof item) && !stat(item,&original));
  list(directory,0);
  finish();
  render(NULL);
  files_transfer(FILE_SELECT_ALL);
  finish();
  assert(files->picked.count == ITEMS && files_can_transfer(FILE_GROUP_SELECTION));
  group_click("報告-00.txt",0,true);
  focus_file_menu_action(FILE_GROUP_SELECTION);
  menu_key(KEY_ENTER);
  assert(files->view == GROUP_FOLDER && files_editor() && files->picked.count == ITEMS);

  assert(path_in(directory,"現有",occupied,sizeof occupied));
  assert(!mkdir(occupied,0755) && !chown(occupied,owner.st_uid,owner.st_gid));
  group_fixture(occupied,"保留.txt","既有內容",&owner);
  strcpy(files_editor(),"現有");
  files_accept();
  finish();
  if (files->view != GROUP_FOLDER || files->notice != T_files_exists || files->picked.count != ITEMS)
    fprintf(stderr,"同名資料夾測試：頁面 %d，提示 %u（預期 %u），選取 %d 項，回報 %s\n",
            files->view,files->notice,T_files_exists,files->picked.count,files->output);
  assert(files->view == GROUP_FOLDER && files->notice == T_files_exists && files->picked.count == ITEMS);
  assert(!access(item,F_OK));

  assert(path_in(directory,"報告-29.txt",item,sizeof item) && !unlink(item));
  strcpy(files_editor(),"收納");
  files_accept();
  finish();
  assert(files->view == BROWSER && files->batch_report && files->batch_done == ITEMS-1 && files->batch_failed == 1);
  assert(files->batch_error == T_files_missing);
  assert(path_in(directory,"收納",group,sizeof group));
  for (int i = 0; i < ITEMS-1; ++i) {
    snprintf(label,sizeof label,"報告-%02d.txt",i);
    assert(path_in(directory,label,item,sizeof item) && access(item,F_OK) && errno == ENOENT);
    assert(path_in(group,label,item,sizeof item) && !stat(item,&moved));
    if (!i) assert(moved.st_ino == original.st_ino && moved.st_size == original.st_size);
  }
  assert(path_in(occupied,"保留.txt",item,sizeof item) && !access(item,F_OK));
  render(NULL);
  select_name("收納");
  linux_surface_key(KEY_LEFT_CTRL,true);
  linux_surface_key(KEY_LEFT_ALT,true);
  menu_key(KEY_N);
  linux_surface_key(KEY_LEFT_ALT,false);
  linux_surface_key(KEY_LEFT_CTRL,false);
  assert(files->view == GROUP_FOLDER);
  menu_key(KEY_ESCAPE);
  assert(files->view == BROWSER && !access(group,F_OK));
  puts("新資料夾收納跨頁選取、保留同名項目、回報部分失敗及鍵盤取消通過。");
}

static void verify_keep_both(const char *home) {
  struct stat owner;
  assert(!stat(home,&owner));
  char source[PATH_MAX], target[PATH_MAX], path[PATH_MAX];
  assert(path_in(home,"來源",source,sizeof source) && path_in(home,"目的",target,sizeof target));
  const char *dirs[] = {source, target};
  for (size_t i=0;i<sizeof dirs/sizeof *dirs;i++) {
    const char *dir=dirs[i];
    assert(!mkdir(dir,0755) && !chown(dir,owner.st_uid,owner.st_gid));
    assert(path_in(dir,"資料.v1",path,sizeof path) && !mkdir(path,0755) && !chown(path,owner.st_uid,owner.st_gid));
    group_fixture(path,"說明.txt",i == 0 ? "source" : "existing",&owner);
  }
  group_fixture(source,"報告.txt","source",&owner);
  group_fixture(source,"會消失.txt","missing",&owner);
  group_fixture(target,"報告.txt","existing",&owner);
  list(source,0);
  finish();
  render(NULL);
  group_click("報告.txt",0,false);
  files_shortcut(KEY_LEFT_CTRL,KEY_COPY);
  new_tab(target);
  finish();
  files_shortcut(KEY_LEFT_CTRL,KEY_PASTE);
  finish();
  assert(files->notice == T_files_exists);
  assert(path_in(target,"報告 (copy).txt",path,sizeof path) && access(path,F_OK) && errno == ENOENT);
  linux_surface_key(KEY_LEFT_SHIFT,true);
  files_shortcut(KEY_LEFT_CTRL,KEY_PASTE);
  linux_surface_key(KEY_LEFT_SHIFT,false);
  finish();
  assert(files->batch_report && files->batch_done == 1 && !files->batch_failed);
  FILE *saved=fopen(path,"r");
  assert(saved && fgetc(saved) == 's' && !fclose(saved));

  render(NULL);
  group_click("報告.txt",0,true);
  focus_file_menu_action(FILE_PASTE_KEEP_BOTH);
  menu_key(KEY_ENTER);
  finish();
  assert(files->batch_done == 1 && !files->batch_failed);
  assert(path_in(target,"報告 (copy 2).txt",path,sizeof path) && !access(path,F_OK));

  select_tab(0);
  finish();
  render(NULL);
  group_click("會消失.txt",0,false);
  files_shortcut(KEY_LEFT_CTRL,KEY_CUT);
  assert(path_in(source,"會消失.txt",path,sizeof path) && !unlink(path));
  select_tab(1);
  files_transfer(FILE_PASTE_KEEP_BOTH);
  finish();
  assert(!files->batch_done && files->batch_failed == 1 && files->batch_error == T_files_missing);
  assert(clipboard_files.cut && !strcmp(clipboard_files.path,path));

  select_tab(0);
  render(NULL);
  group_click("報告.txt",0,false);
  group_click("資料.v1",KEY_LEFT_CTRL,false);
  files_shortcut(KEY_LEFT_CTRL,KEY_CUT);
  assert(clipboard_files.cut && clipboard_files.group.count == 2);
  const struct Window *window=window_get(WIN_FILES);
  int h=window->h-40-FILES_TAB_STRIP;
  render(NULL);
  if (folder_index("目的") < 0) {
    open_tree_menu(0,h);
    choose_tree_action(FOLDER_TOGGLE);
    finish();
  }
  open_tree_menu(folder_index("目的"),h);
  choose_tree_action(FOLDER_PASTE_KEEP_BOTH);
  finish();
  assert(files->batch_done == 2 && !files->batch_failed && !*clipboard_files.path);
  assert(path_in(source,"報告.txt",path,sizeof path) && access(path,F_OK) && errno == ENOENT);
  assert(path_in(source,"資料.v1",path,sizeof path) && access(path,F_OK) && errno == ENOENT);
  const char *names[] = {"報告.txt","報告 (copy 3).txt","資料.v1/說明.txt","資料.v1 (copy)/說明.txt"};
  for (size_t i=0;i<sizeof names/sizeof *names;i++) {
    assert(path_in(target,names[i],path,sizeof path));
    saved=fopen(path,"r");
    assert(saved && fgetc(saved) == (i % 2 ? 's' : 'e') && !fclose(saved));
  }
  select_tab(1);
  files_poll();
  finish();
  assert(files->total == 6);
  puts("一般貼上保留原檔，快捷鍵與右鍵可另存，目錄樹可搬移多選項目，失敗後保留剪貼簿。");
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
  focus_file_menu_action(FILE_DUPLICATE);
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
  assert(!strcmp(clipboard_files.path,original));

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
  assert(!strcmp(clipboard_files.path,original));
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
  focus_file_menu_action(FILE_SYMLINK);
  menu_key(KEY_ENTER);
  assert(files->request == BATCH_SYMLINK && files->child > 0);
  finish();
  assert(files->batch_done == 1 && files->batch_failed == 1 && files->batch_error == T_files_missing);
  assert(files->picked.count == 1 && !strcmp(files->picked.names[0],"稍後移除.txt"));
  assert(!strcmp(clipboard_files.path,source));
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

static void verify_access_control_list(const char *home) {
  char folder[PATH_MAX], document[PATH_MAX], held[PATH_MAX];
  assert(path_in(home,"ACL測試",folder,sizeof folder));
  assert(path_in(folder,"報告.txt",document,sizeof document));
  assert(path_in(folder,"原檔.txt",held,sizeof held));
  list(folder,0);
  finish();
  render(NULL);
  select_name("報告.txt");
  files_shortcut(KEY_LEFT_CTRL,KEY_I);
  finish();
  assert(can_toggle_acl() && !files->info->acl_rows);
  const struct Window *window = window_get(WIN_FILES);
  int h = window->h-40-FILES_TAB_STRIP;
  tap_browser(acl_button(h));
  assert(acl_loading());
  finish();
  assert(!files->notice && files->info->acl_rows == 5);
  const char *entry = files->info->acl;
  bool effective = false;
  for (int i = 0; i < files->info->acl_rows; ++i) {
    effective |= !strcmp(entry,"user:12345:rw-  #effective:r--");
    entry += strlen(entry)+1;
  }
  assert(effective);
  render(getenv("AOS_FILES_ACL_SCREENSHOT"));
  menu_key(KEY_F8);
  assert(!files->info->acl && !files->info->acl_rows);

  assert(!rename(document,held) && !symlink("原檔.txt",document));
  menu_key(KEY_F8);
  finish();
  assert(!files->info->acl && files->notice == T_files_permissions_stale);
  menu_key(KEY_ESCAPE);
  open_properties(folder,"ACL測試",false);
  finish();
  menu_key(KEY_F8);
  finish();
  assert(!files->notice && files->info->acl_rows == 8);
  entry = files->info->acl;
  bool defaults = false;
  for (int i = 0; i < files->info->acl_rows; ++i) {
    defaults |= !strcmp(entry,"default:user:12345:r-x");
    entry += strlen(entry)+1;
  }
  assert(defaults);
  puts("檔案 ACL 的有效權限、資料夾預設 ACL、鍵盤加載及符號連結替換保護通過。");
}

static void verify_xattrs(const char *home) {
  char document[PATH_MAX], held[PATH_MAX];
  assert(path_in(home,"延伸屬性.txt",document,sizeof document));
  assert(path_in(home,"延伸屬性原檔.txt",held,sizeof held));
  FILE *file = fopen(document,"w");
  assert(file && !fclose(file));
  assert(!setxattr(document,"user.comment","private value",13,0));
  assert(!setxattr(document,"user.empty","",0,0));
  open_properties(document,"延伸屬性.txt",false);
  finish();
  assert(can_toggle_xattrs() && !files->info->xattrs.data);
  render(NULL);
  const struct Window *window = window_get(WIN_FILES);
  int h = window->h-40-FILES_TAB_STRIP;
  tap_browser(xattrs_button(h));
  assert(xattrs_loading());
  finish();
  assert(!files->notice && files->info->xattrs.count == 2 && files->info->xattrs.total == 2);
  const char *row = files->info->xattrs.data;
  assert(!strcmp(row,"13") && !strcmp(row+3,"user.comment"));
  row += 3+sizeof "user.comment";
  assert(!strcmp(row,"0") && !strcmp(row+2,"user.empty"));
  assert(files->info->top == file_info_count(files->info)-3);
  render(NULL);
  menu_key(KEY_F9);
  assert(!files->info->xattrs.data);

  assert(!rename(document,held) && !symlink(held,document));
  menu_key(KEY_F9);
  finish();
  assert(!files->info->xattrs.data && files->notice == T_files_info_changed);
  puts("檔案延伸屬性的名稱、大小、快捷鍵、圖示與替換保護通過。");
}

static void verify_file_users(const char *home) {
  struct stat owner;
  char folder[PATH_MAX], path[PATH_MAX], alias[PATH_MAX], mapped[PATH_MAX];
  assert(!stat(home,&owner) && path_in(home,"使用程序",folder,sizeof folder));
  assert(!mkdir(folder,0755) && !chown(folder,owner.st_uid,owner.st_gid));
  group_fixture(folder,"data.txt","file users fixture",&owner);
  group_fixture(folder,"map.txt","memory mapping fixture",&owner);
  assert(path_in(folder,"data.txt",path,sizeof path) && path_in(folder,"map.txt",mapped,sizeof mapped));
  assert(path_in(folder,"hard-\xff.txt",alias,sizeof alias) && !link(path,alias));
  int ready[2];
  assert(!pipe(ready));
  pid_t holder = fork();
  assert(holder >= 0);
  if (!holder) {
    close(ready[0]);
    assert(!setgid(owner.st_gid) && !setuid(owner.st_uid) &&
           !prctl(PR_SET_DUMPABLE,1,0,0,0) && !chdir(folder));
    int fd = open(path,O_RDONLY), map_fd = open(mapped,O_RDONLY);
    assert(fd >= 0 && map_fd >= 0 && dup(fd) >= 0);
    assert(mmap(NULL,1,PROT_READ,MAP_PRIVATE,map_fd,0) != MAP_FAILED && !close(map_fd));
    assert(write(ready[1],"1",1)==1);
    for (;;) pause();
  }
  close(ready[1]);
  char started;
  assert(read(ready[0],&started,1)==1 && started=='1');
  close(ready[0]);
  open_properties(alias,"硬連結.txt",false);
  finish();
  assert(can_find_file_users());
  const struct Window *window = window_get(WIN_FILES);
  int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
  tap_browser(file_users_button(h));
  assert(files->info->users_open && files->request==INFO_USERS);
  finish();
  const struct FileUsers *report = files->info->users;
  assert(report && report->count==1 && report->rows[0].pid==(uint64_t)holder && report->rows[0].descriptors==2);
  menu_key(KEY_DOWN);
  files_shortcut(KEY_LEFT_CTRL,KEY_COPY);
  char copied[CLIPBOARD_CAPACITY], prefix[32];
  snprintf(prefix,sizeof prefix,"%d\t",holder);
  assert(clipboard_paste(copied) && !strncmp(copied,prefix,strlen(prefix)));
  render(getenv("AOS_FILE_USERS_SCREENSHOT"));
  menu_key(KEY_ESCAPE);
  assert(files->view==PROPERTIES && !files->info->users_open);
  menu_key(KEY_U);
  finish();
  assert(files->info->users && files->info->users->count==1);
  menu_key(KEY_ESCAPE);
  menu_key(KEY_ESCAPE);

  open_properties(mapped,"map.txt",false);
  finish();
  menu_key(KEY_U);
  finish();
  report = files->info->users;
  assert(report && report->count==1 && report->rows[0].pid==(uint64_t)holder &&
         !report->rows[0].descriptors && (report->rows[0].roles & FILE_USER_MAP));
  menu_key(KEY_ESCAPE);
  menu_key(KEY_ESCAPE);
  open_properties(folder,"使用程序",false);
  finish();
  menu_key(KEY_U);
  finish();
  report = files->info->users;
  assert(report && report->count==1 && report->rows[0].pid==(uint64_t)holder && (report->rows[0].roles & FILE_USER_CWD));
  assert(!kill(holder,SIGTERM) && waitpid(holder,NULL,0)==holder);
  tap_browser(info_button(w,h));
  finish();
  assert(files->info->users && files->info->users->count==0);
  menu_key(KEY_ESCAPE);
  menu_key(KEY_ESCAPE);

  open_properties(alias,"硬連結.txt",false);
  finish();
  assert(!unlink(alias));
  group_fixture(folder,"hard-\xff.txt","replacement",&owner);
  menu_key(KEY_U);
  finish();
  assert(files->notice==T_files_info_changed && !files->info->users);
  puts("檔案使用程序檢查通過，包含硬連結、非 UTF-8 路徑、記憶體映射、工作目錄、重新整理、剪貼簿與路徑替換。");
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
  on_key(KEY_LEFT_SHIFT,true);
  files_shortcut(KEY_LEFT_CTRL,KEY_I);
  on_key(KEY_LEFT_SHIFT,false);
  finish();
  assert(files->picked.count == 13 && pick_index(&files->picked,"01-group.txt") >= 0 &&
         pick_index(&files->picked,"29-group.txt") >= 0 && pick_index(&files->picked,"02-group.txt") < 0 &&
         pick_index(&files->picked,".hidden") < 0);
  group_click("29-group.txt",0,true);
  focus_file_menu_action(FILE_SELECT_INVERT);
  menu_key(KEY_ENTER);
  finish();
  assert(files->picked.count == 27 && pick_index(&files->picked,"02-group.txt") >= 0 &&
         pick_index(&files->picked,"29-group.txt") < 0);
  on_key(KEY_LEFT_SHIFT,true);
  files_shortcut(KEY_LEFT_CTRL,KEY_A);
  on_key(KEY_LEFT_SHIFT,false);
  assert(!files->picked.count && files->selection == -1 && !files_can_transfer(FILE_SELECT_NONE));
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
  assert(clipboard_files.group.count == 2 && !clipboard_files.cut);

  new_tab(destination);
  finish();
  files_shortcut(KEY_LEFT_CTRL,KEY_PASTE);
  finish();
  assert(files->batch_report && files->batch_done == 2 && !files->batch_failed && clipboard_files.group.count == 2);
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
  assert(clipboard_files.cut && clipboard_files.group.count == 1 && !strcmp(clipboard_files.group.names[0],"02-group.txt"));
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
  assert(!closed_tabs && !clipboard_files.cut && !files_can_transfer(FILE_PASTE));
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
  pick_row(0,false);
  assert(files->picked.count == 1);
  files_transfer(FILE_SELECT_INVERT);
  finish();
  assert(files->picked.count == (int)files->total-1 && pick_index(&files->picked,files->entries[0].name) < 0);
  files_transfer(FILE_SELECT_NONE);
  assert(!files->picked.count && files->selection == -1);

  char large[PATH_MAX], name[160];
  assert(path_in(home,"跨頁全選",large,sizeof large));
  assert(!mkdir(large,0755) && !chown(large,owner.st_uid,owner.st_gid));
  for (int i = 0; i <= SELECTION_LIMIT+1; ++i) {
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
  files_transfer(FILE_SELECT_INVERT);
  finish();
  assert(files->notice == T_files_selection_limit && files->picked.count == 1);
  assert(path_in(large,name,from,sizeof from) && !unlink(from));
  snprintf(name,sizeof name,"%04d-%0140d.txt",SELECTION_LIMIT,0);
  assert(path_in(large,name,from,sizeof from) && !unlink(from));
  list(large,0);
  finish();
  files_shortcut(KEY_LEFT_CTRL,KEY_A);
  finish();
  assert(!files->notice && files->picked.count == SELECTION_LIMIT);
  window_close(WIN_FILES);
  puts("跨頁多選、反向選取、取消選取、剪貼與批次垃圾桶，以及部分失敗後重試驗證通過。");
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
  uint64_t clipboard_revision = clipboard_files.revision;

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
  assert(clipboard_files.revision == clipboard_revision && clipboard_files.group.count == 2);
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

static struct ControlRect drag_edge(struct ListView rows,bool bottom) {
  int y = rows.area.y+(bottom ? rows.area.h-4 : 0);
  return (struct ControlRect){rows.area.x,y,rows.area.w,4};
}

static void drag_until_loading(struct ControlRect row,struct ControlRect edge) {
  file_pointer(row,false,true);
  file_pointer(edge,false,true);
  assert(transfer_drag.active && transfer_drag.scroll_pane == SCROLL_FILES && transfer_drag.scroll_at);
  int top = files->top;
  files_scroll_tick(transfer_drag.scroll_at-1);
  assert(files->top == top && !files->child);
  for (int step = 0; step < PAGE && !files->child; ++step) {
    assert(transfer_drag.scroll_at);
    files_scroll_tick(transfer_drag.scroll_at);
    render(NULL);
  }
  assert(transfer_drag.paging && !transfer_drag.target.w && files->child > 0 && files->request == LIST);
}

static void verify_drag_scroll(const char *home) {
  struct stat owner;
  assert(!stat(home,&owner));
  char folder[PATH_MAX], source[PATH_MAX], item[PATH_MAX];
  assert(path_in(home,"drag-scroll",folder,sizeof folder));
  assert(!mkdir(folder,0755) && !chown(folder,owner.st_uid,owner.st_gid));
  for (int i = 0; i < PAGE+12; ++i) {
    char name[32], directory[PATH_MAX];
    snprintf(name,sizeof name,"%02d-folder",i);
    assert(path_in(folder,name,directory,sizeof directory));
    assert(!mkdir(directory,0755) && !chown(directory,owner.st_uid,owner.st_gid));
  }
  assert(path_in(folder,"00-folder",source,sizeof source));
  assert(path_in(source,"proof.txt",item,sizeof item));
  group_fixture(source,"proof.txt","跨頁拖放",&owner);
  list(folder,0);
  finish();
  render(NULL);
  const struct Window *window = window_get(WIN_FILES);
  int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
  assert(tree_pane(w) && folder_rows(h).rows > 2);
  folder_toggle(0);
  finish();
  int parent = folder_index("drag-scroll");
  assert(parent >= 0);
  folder_toggle(parent);
  finish();
  render(NULL);
  struct ListView sidebar = folder_rows(h);
  int first = workspace.tree_top;
  file_pointer(group_row("00-folder"),false,true);
  file_pointer(drag_edge(sidebar,true),false,true);
  assert(transfer_drag.scroll_pane == SCROLL_TREE);
  files_scroll_tick(transfer_drag.scroll_at);
  assert(workspace.tree_top == first+1 && !files->top && files->picked.count == 1);
  render(NULL);
  file_pointer(drag_edge(sidebar,false),false,true);
  files_scroll_tick(transfer_drag.scroll_at);
  assert(workspace.tree_top == first && !files->top);
  menu_key(KEY_ESCAPE);
  file_pointer(drag_edge(sidebar,false),false,false);
  assert(!transfer_drag.active && !files->child && !access(item,F_OK));

  struct ControlRect edge = drag_edge(file_rows(w,h),true);
  drag_until_loading(group_row("00-folder"),edge);
  file_pointer(edge,false,false);
  finish();
  assert(!transfer_drag.active && files->start > 0 && !access(item,F_OK));

  list(folder,0);
  finish();
  render(NULL);
  drag_until_loading(group_row("00-folder"),edge);
  finish();
  files_scroll_tick(transfer_drag.scroll_at);
  assert(transfer_drag.active && !transfer_drag.paging && files->start > 0 &&
         files->picked.count == 1 && !strcmp(files->picked.names[0],"00-folder"));
  render(NULL);
  int target_row = file_rows(w,h).rows/2;
  struct ControlRect target = list_view_row(file_rows(w,h),target_row);
  char dest[PATH_MAX], moved[PATH_MAX];
  assert(path_in(folder,files->entries[target_row].name,dest,sizeof dest));
  assert(path_in(dest,"00-folder/proof.txt",moved,sizeof moved));
  file_pointer(target,false,true);
  assert(!transfer_drag.scroll_at && !strcmp(transfer_drag.destination,dest));
  size_t start = files->start;
  files_scroll_tick(hal.millis()+DROP_SCROLL_DELAY_MS+DROP_SCROLL_STEP_MS);
  assert(files->start == start && !files->top && !files->child);
  render(getenv("AOS_FILES_DRAG_SCROLL_SCREENSHOT"));
  file_pointer(target,false,false);
  finish();
  assert(files->batch_done == 1 && access(item,F_OK)<0 && !access(moved,F_OK));
  puts("拖放會捲動左右清單，保持跨頁選取，並在換頁未完成時安全取消。");
}

static void verify_drag_volume(const char *home) {
  const char mount_path[] = "/media/AgenticOS 拖放";
  struct stat owner;
  assert(!stat(home,&owner) && !mkdir(mount_path,0755));
  group_fixture(home,"volume-drop.txt","跨磁碟保留來源",&owner);
  char original[PATH_MAX], copy[PATH_MAX];
  assert(path_in(home,"volume-drop.txt",original,sizeof original));
  assert(path_in(mount_path,"volume-drop.txt",copy,sizeof copy));
  list(home,0);
  finish();
  render(NULL);
  int h = window_get(WIN_FILES)->h-40-FILES_TAB_STRIP;
  struct ListView sidebar = folder_rows(h);
  for (int attempt = 0; attempt < 3; ++attempt) {
    assert(!mount("agenticos-drag",mount_path,"tmpfs",MS_NOSUID | MS_NODEV,"size=64k"));
    assert(!chown(mount_path,owner.st_uid,owner.st_gid));
    int index = wait_for_volume(mount_path,true);
    int row = shortcut_rows()+1+index;
    workspace.tree_top = row >= sidebar.rows ? row-sidebar.rows+1 : 0;
    render(NULL);
    struct ControlRect volume = list_view_row(sidebar,row-workspace.tree_top);
    file_pointer(group_row("volume-drop.txt"),false,true);
    file_pointer(volume_eject(volume),false,true);
    assert(transfer_drag.active && !transfer_drag.target.w);
    file_pointer(volume,false,true);
    assert(transfer_drag.active && !strcmp(transfer_drag.destination,mount_path));
    if (attempt < 2) assert(!umount(mount_path));
    if (!attempt) {
      wait_for_volume(mount_path,false);
      assert(!transfer_drag.active);
    }
    file_pointer(volume,false,false);
    if (attempt == 1) assert(files->child > 0 && files->request == BATCH_DROP);
    finish();
    assert(!access(original,F_OK));
    if (attempt < 2) assert(access(copy,F_OK)<0 && errno==ENOENT);
    if (attempt == 1) {
      assert(!files->batch_done && files->batch_error == T_io_gone);
      wait_for_volume(mount_path,false);
    }
  }
  assert(files->batch_done == 1 && !access(copy,F_OK));
  char inside[PATH_MAX], inside_file[PATH_MAX], root_file[PATH_MAX];
  assert(path_in(mount_path,"測試來源",inside,sizeof inside));
  assert(!mkdir(inside,0755) && !chown(inside,owner.st_uid,owner.st_gid));
  assert(path_in(inside,"用 Alt 複製.txt",inside_file,sizeof inside_file));
  assert(path_in(mount_path,"用 Alt 複製.txt",root_file,sizeof root_file));
  group_fixture(inside,"用 Alt 複製.txt","同磁碟複製",&owner);
  list(inside,0);
  finish();
  render(NULL);
  int index = volume_index(mount_path);
  assert(index >= 0);
  int row = shortcut_rows()+1+index-workspace.tree_top;
  assert(row >= 0 && row < sidebar.rows);
  struct ControlRect volume = list_view_row(sidebar,row);
  file_pointer(group_row("用 Alt 複製.txt"),false,true);
  file_pointer(volume,false,true);
  linux_surface_key(KEY_LEFT_ALT,true);
  file_pointer(volume,false,false);
  linux_surface_key(KEY_LEFT_ALT,false);
  assert(files->request == BATCH_COPY);
  finish();
  assert(files->batch_done == 1 && !access(inside_file,F_OK) && !access(root_file,F_OK));
  assert(!umount(mount_path) && !rmdir(mount_path));
  puts("側欄磁碟跨碟複製、Alt 同碟複製與卸載後的目的地保護通過。");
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
  files_shortcut(KEY_LEFT_CTRL,KEY_Z);
  finish();
  assert(files->confirmation == CONFIRM_RENAME_UNDO && files->undo_rename_count == reports);
  FILE *conflict = fopen(source,"wx");
  assert(conflict && !fclose(conflict));
  menu_key(KEY_TAB);
  menu_key(KEY_ENTER);
  finish();
  assert(files->notice == T_files_undo_rename_conflict && !access(target,F_OK));
  assert(!unlink(source));

  files_shortcut(KEY_LEFT_CTRL,KEY_Z);
  finish();
  assert(files->confirmation == CONFIRM_RENAME_UNDO && !files->confirm_accept);
  menu_key(KEY_ESCAPE);
  assert(!files->confirmation && !access(target,F_OK));
  files_shortcut(KEY_LEFT_CTRL,KEY_Z);
  finish();
  assert(files->confirmation == CONFIRM_RENAME_UNDO);
  render(getenv("AOS_FILES_UNDO_RENAME_SCREENSHOT"));
  struct ControlRect undo = confirmation_choice(w,h,true);
  files_tap(undo.x+8,undo.y+8,w,h);
  finish();
  assert(files->view == BROWSER && files->batch_report && files->undo_rename_report &&
         files->batch_done == reports && !files->batch_failed);
  assert(!access(source,F_OK) && access(target,F_OK) != 0);
  files_shortcut(KEY_LEFT_CTRL,KEY_Z);
  finish();
  assert(!files->confirmation && files->notice == T_files_undo_rename_empty);
  assert(path_in(dir,"保留.log",target,sizeof target) && !access(target,F_OK));
  puts("批次更名、Ctrl+Z 確認、衝突後重試、整批復原及重複復原保護通過。");
}

static void verify_trash_batch_restore(const char *home) {
  char directory[PATH_MAX], conflict[PATH_MAX];
  assert(path_in(home,"批次還原",directory,sizeof directory) && !mkdir(directory,0700));
  for (int i = 0; i < PAGE+3; ++i) {
    char name[40], path[PATH_MAX];
    snprintf(name,sizeof name,"項目-%02d.txt",i);
    assert(path_in(directory,name,path,sizeof path));
    FILE *file = fopen(path,"wx");
    assert(file && fputs("原始內容",file) >= 0 && !fclose(file));
  }
  assert(path_in(directory,"項目-07.txt",conflict,sizeof conflict));
  list(directory,0);
  finish();
  render(NULL);
  files_transfer(FILE_SELECT_ALL);
  finish();
  assert(files->picked.count == PAGE+3);
  files_transfer(FILE_TRASH);
  finish();
  assert(!files->total && !files->notice && access(conflict,F_OK));

  FILE *replacement = fopen(conflict,"wx");
  assert(replacement && fputs("保留這份檔案",replacement) >= 0 && !fclose(replacement));
  trash_page(0);
  finish();
  render(NULL);
  assert(files_in_trash() && files->total == PAGE+3);
  if (getenv("AOS_TRASH_RESTORE_LEGACY")) {
    assert(workspace.trash_api == TRASH_SINGLE && !files_can_transfer(FILE_SELECT_ALL));
    const char *sample = files->entries[!strcmp(files->entries[0].label,"項目-07.txt")].label;
    char restored[PATH_MAX];
    assert(path_in(directory,sample,restored,sizeof restored));
    select_name(sample);
    files_key(KEY_ENTER,true);
    finish();
    assert(files->total == PAGE+2 && !files->notice && !access(restored,R_OK));
    return;
  }
  assert(workspace.trash_api == TRASH_MULTIPLE);

  select_name(files->entries[0].label);
  const struct Window *window = window_get(WIN_FILES);
  int width = window->w-4, height = window->h-40-FILES_TAB_STRIP;
  struct ListView rows = file_rows(width,height);
  assert(files_selection_tap(rows.area.x+40,rows.area.y+ROW+12+FILES_TAB_STRIP,
                             width,height+FILES_TAB_STRIP,true,false));
  assert(files->picked.count == 2);
  trash_page(PAGE);
  finish();
  render(NULL);
  assert(files->picked.count == 2);
  rows = file_rows(width,height);
  assert(files_selection_tap(rows.area.x+40,rows.area.y+12+FILES_TAB_STRIP,
                             width,height+FILES_TAB_STRIP,false,true));
  finish();
  assert(files->picked.count > 2);
  on_key(KEY_LEFT_CTRL,true);
  menu_key(KEY_A);
  on_key(KEY_LEFT_CTRL,false);
  finish();
  assert(files->picked.count == PAGE+3);
  assert(!files_can_transfer(FILE_INFO));
  assert(linux_context_menu(window->x+2+rows.area.x+40,
                            window->y+36+FILES_TAB_STRIP+rows.area.y+12,
                            WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
  menu_key(KEY_DOWN);
  menu_key(KEY_ENTER);
  finish();
  assert(files->batch_report && files->batch_done == PAGE+2 && files->batch_failed == 1);
  assert(files->total == 1 && files->picked.count == 1);
  assert(files->batch_error == T_files_exists && strstr(files->entries[0].label,"項目-07"));
  char contents[48];
  replacement = fopen(conflict,"r");
  assert(replacement && fgets(contents,sizeof contents,replacement) && !fclose(replacement));
  assert(!strcmp(contents,"保留這份檔案"));
  assert(!unlink(conflict));
  files_key(KEY_ENTER,true);
  finish();
  assert(files->total == 0 && !files->notice && !files->batch_report);
  replacement = fopen(conflict,"r");
  assert(replacement && fgets(contents,sizeof contents,replacement) && !fclose(replacement));
  assert(!strcmp(contents,"原始內容"));
  puts("垃圾桶跨頁多選、右鍵批次還原、同名保護及重試通過。");
}

static void verify_content_search(const char *home) {
  char folder[PATH_MAX], text[PATH_MAX], binary[PATH_MAX], names[PATH_MAX], hidden[PATH_MAX];
  assert(path_in(home,"內容搜尋",folder,sizeof folder) && !mkdir(folder,0700));
  assert(path_in(folder,"筆記.md",text,sizeof text));
  assert(path_in(folder,"二進位",binary,sizeof binary));
  assert(path_in(folder,"NeEdLe.txt",names,sizeof names));
  assert(path_in(folder,".隱藏.txt",hidden,sizeof hidden));
  FILE *file = fopen(text,"wx");
  assert(file && fputs("第一行",file) >= 0);
  for (int i = 0; i < 9000; ++i) assert(fputc('a',file) == 'a');
  assert(fputs("\r\nNEEDLE 文字\r\nneedle 第二次出現",file) >= 0 && !fclose(file));
  file = fopen(binary,"wx");
  const char bytes[] = "needle\0binary";
  assert(file && fwrite(bytes,1,sizeof bytes,file) == sizeof bytes && !fclose(file));
  file = fopen(names,"wx");
  assert(file && fputs("完全不同的文字",file) >= 0 && !fclose(file));
  file = fopen(hidden,"wx");
  assert(file && fputs("needle",file) >= 0 && !fclose(file));
  list(folder,0);
  finish();
  render(NULL);

  on_key(KEY_LEFT_CTRL,true);
  on_key(KEY_LEFT_SHIFT,true);
  menu_key(KEY_F);
  on_key(KEY_LEFT_SHIFT,false);
  on_key(KEY_LEFT_CTRL,false);
  assert(files->view == SEARCH_FORM && files->search_mode == SEARCH_TEXT);
  snprintf(files_editor(),PATH_MAX,"needle");
  files_accept();
  finish();
  assert(files->result_mode == SEARCH_TEXT && files->search_done && files->match_count == 1 && !files->notice);
  assert(files->matches[0].line == 2 && !strcmp(files->matches[0].path,text));
  render(NULL);
  files_key(KEY_DOWN,true);
  files_key(KEY_ENTER,true);
  finish();
  assert(files->view == TEXT && !strcmp(files->preview_path,text) && files->preview_line == 2);
  assert(!strncmp(files->text,"NEEDLE 文字",strlen("NEEDLE 文字")) && !strstr(files->text,"第一行"));
  files_key(KEY_ESCAPE,true);

  file = fopen(text,"w");
  assert(file && fputs("新開頭\n加一行\nNeedle 已移動\n",file) >= 0 && !fclose(file));
  files_key(KEY_SPACE,true);
  finish();
  assert(files->view == TEXT && files->preview_line == 3 && files->matches[0].line == 3);
  assert(!strcmp(files->text,"Needle 已移動\n"));
  files_key(KEY_ESCAPE,true);

  file = fopen(text,"w");
  assert(file && fputs("這裡已經更新\n",file) >= 0 && !fclose(file));
  files_key(KEY_ENTER,true);
  finish();
  assert(files->view == PREVIEW_ITEM && files->notice == T_files_search_match_gone);
  files_key(KEY_ESCAPE,true);
  files_find();
  assert(files->view == SEARCH_FORM && files->search_mode == SEARCH_TEXT);

  const struct Window *window = window_get(WIN_FILES);
  int width = window->w-4, height = window->h-40-FILES_TAB_STRIP;
  struct ControlRect mode = search_mode_button(width,SEARCH_NAMES);
  files_tap(mode.x+10,mode.y+10,width,height);
  assert(files->search_mode == SEARCH_NAMES);
  files_accept();
  finish();
  assert(files->result_mode == SEARCH_NAMES && files->search_done && files->match_count == 1 && !files->notice);
  assert(!files->matches[0].line && !strcmp(files->matches[0].path,names));
  puts("檔案內容搜尋的快捷鍵、UTF-8 行號、搜尋模式及開啟檔案通過。");
}

static void verify_file_associations(void) {
  select_name("報告.MD");
  files_key(KEY_SPACE,true);
  finish();
  assert(files->view == TEXT && strstr(files->text,"快速預覽"));
  files_key(KEY_ESCAPE,true);
  select_name("報告.MD");
  files_key(KEY_ENTER,true);
  finish();
  assert(files->view == BROWSER && !files->notice);
  app_view_message(APP_DOCUMENT_FRAME,"!");
  assert(window_focus() == WIN_TEXT_EDITOR);
  uint64_t until = milliseconds()+5000;
  while (text_editor_pending() && milliseconds() < until) {
    struct pollfd event = {text_editor_fd(),text_editor_events(),0};
    poll(&event,1,20);
    text_editor_poll();
  }
  assert(!text_editor_pending() && text_editor_editing());
  window_close(WIN_TEXT_EDITOR);
  window_open(WIN_FILES);
  select_name("媒體連結");
  files_key(KEY_ENTER,true);
  finish();
  assert(files->view == BROWSER && !files->notice && window_focus() == WIN_MEDIA);
  puts("檔案視窗的空白鍵預覽、文件編輯器回落與媒體連結開啟通過。");
}

static int launch_desktop_command(const char *program,char *const args[],bool available,
                                  char *reply,size_t capacity) {
  int output, status;
  pid_t child = desktop_start_helper(program,args,&output,false);
  assert(child > 0);
  uint64_t until = milliseconds()+6000;
  for (;;) {
    pid_t finished = waitpid(child,&status,WNOHANG);
    if (finished == child) break;
    assert(!finished && milliseconds() < until);
    struct pollfd waiters[DESKTOP_OPEN_FDS];
    desktop_open_waiters(waiters);
    if (poll(waiters,DESKTOP_OPEN_FDS,20) >= 0)
      desktop_open_poll(waiters,milliseconds(),available);
  }
  if (reply) {
    FILE *stream = fdopen(output,"r");
    assert(stream && fgets(reply,(int)capacity,stream) && fgetc(stream) == EOF && !fclose(stream));
  } else close(output);
  assert(WIFEXITED(status));
  return WEXITSTATUS(status);
}

static int launch_desktop_open(const char *handler,const char *path,bool available) {
  char *standard[] = {"xdg-open","--",(char *)path,NULL};
  char *explicit[] = {"agenticos","--open-with",(char *)handler,(char *)path,NULL};
  return launch_desktop_command(handler ? "/opt/agenticos/agenticos" : "/usr/local/bin/xdg-open",
                                handler ? explicit : standard,available,NULL,0);
}

static int launch_reveal(const char *path,bool available) {
  char *args[] = {"agenticos","--reveal","--",(char *)path,NULL};
  return launch_desktop_command("/opt/agenticos/agenticos",args,available,NULL,0);
}

static int launch_xdg_open(const char *path,bool available) {
  return launch_desktop_open(NULL,path,available);
}

static void verify_file_prefix(const char *home) {
  const char *program = "/opt/agenticos/agenticos";
  char directory[PATH_MAX], reply[1024];
  struct stat owner;
  assert(!stat(home,&owner) && path_in(home,"檔名定位",directory,sizeof directory));
  assert(!mkdir(directory,0755) && !chown(directory,owner.st_uid,owner.st_gid));
  for (int index=0;index<PAGE+3;++index) {
    char name[24];
    snprintf(name,sizeof name,"before-%02d.txt",index);
    group_fixture(directory,name,"fixture",&owner);
  }
  group_fixture(directory,"zÉta[測試].txt","fixture",&owner);
  group_fixture(directory,"zzraw-\xff.txt","fixture",&owner);
  group_fixture(directory,".z-hidden.txt","fixture",&owner);
  list_ordered(directory,0,(struct FileOrder){SORT_NAME,false});
  finish();
  render(NULL);
  desktop_select_input(0);
  on_key(KEY_Z,true);
  on_key(KEY_Z,false);
  assert(files->view==PREFIX_FORM && !strcmp(files_editor(),"z"));
  clipboard_copy("éTA[");
  files_shortcut(KEY_LEFT_CTRL,KEY_PASTE);
  assert(!strcmp(files_editor(),"zéTA["));
  menu_key(KEY_ENTER);
  finish();
  assert(files->view==BROWSER && files->start==PAGE && one_selected());
  assert(!strcmp(files->entries[files->selection].name,"zÉta[測試].txt"));

  menu_key(KEY_F3);
  menu_key(KEY_F3);
  assert(files->view==PREFIX_FORM && !*files_editor());
  snprintf(files_editor(),sizeof files->input,"missing-prefix");
  menu_key(KEY_ENTER);
  finish();
  assert(files->view==PREFIX_FORM && files->notice==T_files_prefix_missing);
  menu_key(KEY_ESCAPE);
  assert(files->view==BROWSER && one_selected() && files->start==PAGE);
  assert(!strcmp(files->entries[files->selection].name,"zÉta[測試].txt"));

  tap_browser(prefix_button(window_get(WIN_FILES)->w-4));
  assert(files->view==PREFIX_FORM);
  snprintf(files_editor(),sizeof files->input,"before-00");
  files_accept();
  assert(files->request==PREFIX_ITEM && files->child>0);
  menu_key(KEY_ESCAPE);
  finish();
  assert(files->view==BROWSER && files->start==PAGE && one_selected());

  char *raw[] = {"agenticos","--files","--sort","name:desc","prefix-json",directory,"ZZRAW",NULL};
  assert(!launch_desktop_command(program,raw,true,reply,sizeof reply));
  assert(strstr(reply,"7a7a7261772dff2e747874") && strstr(reply,"\"position\":2"));
  char *hidden[] = {"agenticos","--files","prefix-json",directory,".z-hidden",NULL};
  assert(!launch_desktop_command(program,hidden,true,reply,sizeof reply) && !strcmp(reply,"null\n"));
  char *visible[] = {"agenticos","--files","prefix-json",directory,".z-hidden","--show-hidden",NULL};
  assert(!launch_desktop_command(program,visible,true,reply,sizeof reply) && strstr(reply,".z-hidden.txt"));
  puts("檔名前綴定位的鍵盤輸入、Unicode、跨頁、取消、非 UTF-8 路徑與 CLI 通過。");
}

static void verify_selection_mode(const char *home) {
  const char *program = "/opt/agenticos/agenticos";
  char directory[PATH_MAX], reply[128];
  struct stat owner;
  assert(!stat(home,&owner) && path_in(home,"勾選測試",directory,sizeof directory));
  assert(!mkdir(directory,0755) && !chown(directory,owner.st_uid,owner.st_gid));
  for (int index=0;index<PAGE+3;++index) {
    char name[24];
    snprintf(name,sizeof name,"test-%02d.txt",index);
    group_fixture(directory,name,"test",&owner);
  }
  list(directory,0);
  finish();
  render(NULL);
  int w = window_get(WIN_FILES)->w-4, h = window_get(WIN_FILES)->h-40-FILES_TAB_STRIP;
  tap_browser(selection_mode_button(w));
  assert(files->selection_mode && window_focus()==WIN_FILES);
  group_click("test-00.txt",0,false);
  group_click("test-01.txt",0,false);
  assert(files->picked.count==2 && !transfer_drag.tab);
  menu_key(KEY_DOWN);
  assert(files->picked.count==2 && files->selection_cursor==2);
  menu_key(KEY_SPACE);
  assert(files->picked.count==3 && pick_index(&files->picked,"test-02.txt")>=0);
  page(PAGE);
  finish();
  render(NULL);
  group_click("test-25.txt",0,false);
  assert(files->start==PAGE && files->picked.count==4);

  desktop_open_start();
  char *status[] = {"agenticos","--file-selection","--json",NULL};
  char *on[] = {"agenticos","--file-selection","on","--json",NULL};
  char *off[] = {"agenticos","--file-selection","off","--json",NULL};
  assert(!launch_desktop_command(program,status,true,reply,sizeof reply));
  assert(strstr(reply,"\"selection_mode\":true") && strstr(reply,"\"selected_count\":4"));
  assert(launch_desktop_command(program,off,false,NULL,0) && files->selection_mode);
  menu_key(KEY_ESCAPE);
  assert(!files->selection_mode && files->picked.count==4 && window_focus()==WIN_FILES);
  assert(!launch_desktop_command(program,on,true,reply,sizeof reply) && files->selection_mode);
  new_tab(home);
  finish();
  assert(!files->selection_mode && !files->picked.count);
  select_tab(0);
  assert(files->selection_mode && files->picked.count==4);
  assert(!launch_desktop_command(program,off,true,reply,sizeof reply));
  assert(strstr(reply,"\"selection_mode\":false") && files->picked.count==4);

  files_transfer(FILE_TRASH);
  finish();
  trash_page(0);
  finish();
  render(NULL);
  assert(files_in_trash() && files->total==4);
  menu_key(KEY_F8);
  assert(files->selection_mode);
  struct ListView rows = file_rows(w,h);
  for (int index=0;index<2;++index) {
    struct ControlRect row = list_view_row(rows,index);
    file_pointer(row,false,true);
    file_pointer(row,false,false);
  }
  assert(files->picked.count==2);
  restore_entry();
  finish();
  assert(files->total==2 && !files->picked.count && files->selection_mode);
  puts("勾選模式的觸控路徑、鍵盤、跨頁、分頁隔離、CLI 與垃圾桶還原通過。");
}

static void verify_file_tabs(const char *home) {
  char first[PATH_MAX], second[PATH_MAX], entry[PATH_MAX], result[4096];
  assert(path_in(home,"tab\t\xff",first,sizeof first) && !mkdir(first,0755));
  assert(path_in(home,"另一個分頁",second,sizeof second) && !mkdir(second,0755));
  for (unsigned i=0; i<40; ++i) {
    char name[20];
    snprintf(name,sizeof name,"f-%02u",i);
    assert(path_in(first,name,entry,sizeof entry));
    write_watch_file(entry,"sample");
  }
  new_tab(first);
  finish_directory_update();
  files_toggle_hidden();
  finish_directory_update();
  list_ordered(first,12,(struct FileOrder){SORT_KIND,true});
  finish_directory_update();
  assert(files->start+(size_t)files->top==12 && files->show_hidden);
  new_tab(second);
  finish_directory_update();
  assert(tab_count==3 && active_tab==2);

  desktop_open_start();
  char *args[]={"agenticos","--file-tabs","--json",NULL};
  const char *program="/opt/agenticos/agenticos";
  assert(!launch_desktop_command(program,args,true,result,sizeof result));
  assert(strstr(result,"\"window_open\":true") && strstr(result,"\"position\":3,\"active\":true") &&
         strstr(result,"\"directory_hex\":") && strstr(result,"74616209ff\"") &&
         strstr(result,"\"sort_by\":\"kind\",\"descending\":true"));
  assert(launch_desktop_command(program,args,false,NULL,0));

  close_tab(1);
  files_shortcut(KEY_LEFT_CTRL,KEY_W);
  assert(tab_count==1 && closed_count==2);
  assert(!launch_desktop_command(program,args,true,result,sizeof result));
  assert(strstr(result,"\"recently_closed\":2") && !strstr(result,"\"position\":2"));
  assert(linux_surface_key(KEY_LEFT_SHIFT,true));
  files_shortcut(KEY_LEFT_CTRL,KEY_T);
  assert(linux_surface_key(KEY_LEFT_SHIFT,false));
  finish_directory_update();
  assert(tab_count==2 && closed_count==1 && !strcmp(files->dir,second));
  const struct Window *window = window_get(WIN_FILES);
  occlusion_draw_scene();
  struct ControlRect reopen = occlusion_hint_box(WIN_FILES,T_files_reopen_tab);
  assert(reopen.w==34 && reopen.h==30 && reopen.y==window->y+39);
  assert(linux_surface_tap(reopen.x+reopen.w/2,reopen.y+reopen.h/2,WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
  finish_directory_update();
  assert(tab_count==3 && !closed_count && !strcmp(files->dir,first) && files->show_hidden &&
         files->order.column==SORT_KIND && files->order.descending && files->start+(size_t)files->top==12);
  occlusion_draw_scene();
  assert(!occlusion_hint_box(WIN_FILES,T_files_reopen_tab).w);

  trash_page(0);
  finish();
  assert(files->view==TRASH);
  files_shortcut(KEY_LEFT_CTRL,KEY_W);
  assert(linux_surface_key(KEY_LEFT_SHIFT,true));
  files_shortcut(KEY_LEFT_SUPER,KEY_T);
  assert(linux_surface_key(KEY_LEFT_SHIFT,false));
  finish();
  assert(files->view==TRASH && !strcmp(files->dir,first));
  files_shortcut(KEY_LEFT_CTRL,KEY_W);
  window_close(WIN_FILES);
  assert(!closed_count && !tab_count);
  assert(!launch_desktop_command(program,args,true,result,sizeof result));
  assert(!strcmp(result,"{\"window_open\":false,\"recently_closed\":0,\"tabs\":[]}\n"));
  puts("分頁依關閉順序復原，保留捲動、排序、隱藏檔與垃圾桶狀態。CLI 核對目前分頁、非 UTF-8 路徑與鎖定狀態通過。");
}

static void verify_tool_catalog(void) {
  char *args[] = {"agenticos","--find-tools","system.file_search","--json",NULL};
  char result[2048];
  desktop_open_start();
  assert(!launch_desktop_command("/opt/agenticos/agenticos",args,false,result,sizeof result));
  assert(strstr(result,"\"matches\":[]") && strstr(result,"\"system_catalog_available\":false"));
  assert(!launch_desktop_command("/opt/agenticos/agenticos",args,true,result,sizeof result));
  assert(strstr(result,"\"system_catalog_available\":true") && strstr(result,"\"namespace\":\"system\"") &&
         strstr(result,"\"name\":\"file_search\"") && strstr(result,"\"required\":[\"path\",\"query\"]"));
  puts("命令列可讀取執行中的核心工具與參數，鎖定桌面時回報目錄不可用。");
}

static void verify_settings_search_cli(void) {
  char reply[4096];
  char *brightness[] = {"agenticos","--settings","search","brightness","--json",NULL};
  char *magnifier[] = {"agenticos","--settings","search","拡大鏡","--json",NULL};
  char *unknown[] = {"agenticos","--settings","search","not-a-setting-keyword","--json",NULL};
  char *open[] = {"agenticos","--settings","magnifier",NULL};
  char *find[] = {"agenticos","--find-tools","搜尋系統設定","--limit","1","--json",NULL};
  const char *program = "/opt/agenticos/agenticos";
  desktop_open_start();
  assert(!launch_desktop_command(program,brightness,true,reply,sizeof reply));
  assert(strstr(reply,"\"id\":\"display\"") && strstr(reply,"\"title\":\"螢幕\""));
  desktop_set_language(2);
  assert(!launch_desktop_command(program,magnifier,true,reply,sizeof reply));
  assert(strstr(reply,"\"id\":\"magnifier\"") && strstr(reply,"\"title\":\"拡大鏡\""));
  assert(!launch_desktop_command(program,unknown,true,reply,sizeof reply) && !strcmp(reply,"{\"pages\":[]}\n"));
  assert(launch_desktop_command(program,magnifier,false,NULL,0));
  assert(window_focus()==WIN_NONE);
  assert(!launch_desktop_command(program,find,true,reply,sizeof reply) && strstr(reply,"\"name\":\"find_settings\""));
  assert(!launch_desktop_command(program,open,true,NULL,0) && window_focus()==WIN_DISPLAY);
  occlusion_draw_scene();
  assert(occlusion_hint_box(WIN_DISPLAY,T_back).w);
  window_close(WIN_DISPLAY);
  puts("CLI 設定搜尋、語系、空結果、桌面鎖定、直接開啟子頁與 Agent 工具查找通過。");
}

static void quick_launch_reveal(const char *name,bool keyboard) {
  linux_open_panel(WIN_QUICK_LAUNCH);
  snprintf(quick_launch_editor(),DESKTOP_EDIT_BYTES,"%s",name);
  uint64_t until = milliseconds()+6000;
  struct ControlRect action;
  do {
    assert(milliseconds() < until);
    quick_launch_tick(hal.millis());
    occlusion_draw_scene();
    action = occlusion_hint_box(WIN_QUICK_LAUNCH,T_files_search_locate);
    if (!action.w) poll(NULL,0,10);
  } while (!action.w);
  assert(action.w == 36 && action.h == 36);
  if (keyboard) {
    linux_surface_key(KEY_LEFT_SHIFT,true);
    menu_key(KEY_ENTER);
    linux_surface_key(KEY_LEFT_SHIFT,false);
  } else {
    int x = action.x+action.w/2, y = action.y+action.h/2;
    linux_pointer(x,y+LINUX_STATUS_HEIGHT,false,true);
    occlusion_draw_scene();
    assert(linux_surface_tap(x,y,WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
  }
  assert(!window_get(WIN_QUICK_LAUNCH)->open && window_focus() == WIN_FILES);
  finish();
  assert(files->view == BROWSER && files->selection >= 0 && files->picked.count == 1);
  assert(!strcmp(files->picked.names[0],name) && !files->preview_path);
}

static void verify_reveal(const char *home) {
  char folder[PATH_MAX], leaf[PATH_MAX], hidden[PATH_MAX];
  const char *item = "zz-末尾.txt", raw_link[] = ".link-\xff";
  assert(path_in(home,"查找位置",folder,sizeof folder) && !mkdir(folder,0755));
  for (int i=0;i<PAGE*2+8;++i) {
    char name[32], path[PATH_MAX];
    snprintf(name,sizeof name,"row-%03d.txt",i);
    assert(path_in(folder,name,path,sizeof path));
    int file = open(path,O_CREAT|O_EXCL|O_WRONLY,0644);
    assert(file>=0 && !close(file));
  }
  assert(path_in(folder,item,leaf,sizeof leaf));
  int file = open(leaf,O_CREAT|O_EXCL|O_WRONLY,0644);
  assert(file>=0 && !close(file));
  assert(path_in(folder,raw_link,hidden,sizeof hidden) && !symlink("找不到目標",hidden));

  files_find();
  assert(files_editor());
  snprintf(files_editor(),PATH_MAX,"%s",item);
  files_accept();
  finish();
  assert(files->view == SEARCH_RESULTS && files->match_count == 1);
  files_key(KEY_DOWN,true);
  open_match(SEARCH_LOCATE);
  finish();
  assert(files->view == BROWSER && !strcmp(files->dir,folder) && files->start == PAGE*2);
  assert(files->selection >= 0 && !strcmp(files->entries[files->selection].name,item));
  assert(files->picked.count == 1 && !strcmp(files->picked.names[0],item));
  assert(!files->preview_path && !files->list_path);
  render(getenv("AOS_FILES_REVEAL_SCREENSHOT"));

  quick_launch_reveal(item,false);
  assert(!strcmp(files->dir,folder) && files->start == PAGE*2);
  quick_launch_reveal("查找位置",true);
  assert(!strcmp(files->dir,home) && files->entries[files->selection].kind == 'd');

  desktop_open_start();
  int before = tab_count;
  assert(launch_reveal(hidden,false) != 0 && tab_count == before);
  assert(launch_reveal(hidden,true) == 0 && tab_count == before+1);
  finish();
  assert(!files->notice && files->show_hidden && !strcmp(files->dir,folder));
  assert(files->selection >= 0 && !strcmp(files->entries[files->selection].name,raw_link));
  assert(files->entries[files->selection].kind == 'l' && !files->preview_path);
  assert(!unlink(hidden));
  assert(launch_reveal(hidden,true) != 0 && tab_count == before+1);
  assert(files_reveal(hidden));
  finish();
  assert(files->notice == T_files_missing && !files->list_path);

  /* 舊版檔案服務會拒絕新要求。桌面仍可開啟上層資料夾並提示。 */
  files->request = REVEAL_ITEM;
  files->list_path = strdup(leaf);
  assert(files->list_path);
  char legacy[] = "E\tinvalid";
  reveal_response(legacy,NULL);
  finish();
  assert(files->view == BROWSER && !strcmp(files->dir,folder) && files->notice == T_files_reveal_unavailable);
  puts("在資料夾中顯示通過跨頁搜尋、快速搜尋、命令列、隱藏連結、遺失項目及舊版服務回退。");
}

static void verify_link_targets(const char *home) {
  window_close(WIN_FILES);
  window_open(WIN_FILES);
  files_open();
  finish();
  char origin[PATH_MAX], destination[PATH_MAX], target[PATH_MAX], link[PATH_MAX], source[PATH_MAX];
  assert(path_in(home,"連結來源",origin,sizeof origin) && !mkdir(origin,0755));
  assert(path_in(home,"連結目的",destination,sizeof destination) && !mkdir(destination,0755));
  assert(path_in(destination,".原始文件",target,sizeof target));
  int fd = open(target,O_CREAT|O_EXCL|O_WRONLY,0644);
  assert(fd >= 0 && !close(fd));
  assert(path_in(origin,"相對捷徑",link,sizeof link) && !symlink("../連結目的/.原始文件",link));
  assert(path_in(origin,"連鎖捷徑",source,sizeof source) && !symlink(link,source));
  assert(path_in(origin,"循環捷徑",link,sizeof link) && !symlink("循環捷徑",link));
  assert(path_in(origin,"失效捷徑",link,sizeof link) && !symlink("遺失的檔案",link));
  assert(path_in(origin,"根目錄捷徑",link,sizeof link) && !symlink("/",link));
  list(origin,0);
  finish();
  render(NULL);
  group_click("連鎖捷徑",0,true);
  focus_file_menu_action(FILE_SHOW_LINK_TARGET);
  menu_key(KEY_ENTER);
  assert(files->request == RESOLVE_LINK_TARGET && files->child > 0);
  finish();
  assert(!files->notice && tab_count == 1 && files->show_hidden && !strcmp(files->dir,destination));
  assert(files->picked.count == 1 && !strcmp(files->picked.names[0],".原始文件"));
  assert(!files_can_transfer(FILE_SHOW_LINK_TARGET));
  assert(files_navigation_key(KEY_LEFT,true,true,false));
  finish();
  assert(!strcmp(files->dir,origin));

  render(NULL);
  select_name("循環捷徑");
  files_shortcut(KEY_LEFT_CTRL,KEY_R);
  finish();
  assert(files->notice == T_files_link_target_loop && !strcmp(files->dir,origin));
  select_name("失效捷徑");
  files_shortcut(KEY_LEFT_CTRL,KEY_R);
  finish();
  assert(files->notice == T_files_link_target_missing && !strcmp(files->dir,origin));
  assert(!chmod(destination,0111));
  select_name("相對捷徑");
  files_shortcut(KEY_LEFT_CTRL,KEY_R);
  finish();
  assert(files->notice == T_files_permission && !strcmp(files->dir,origin));
  assert(!chmod(destination,0755));

  select_name("相對捷徑");
  files_show_info();
  finish();
  assert(files->view == PROPERTIES && files_can_transfer(FILE_SHOW_LINK_TARGET));
  const struct Window *window = window_get(WIN_FILES);
  tap_browser(info_button(window->w-4,window->h-40-FILES_TAB_STRIP));
  finish();
  assert(files->view == BROWSER && !files->info && files->picked.count == 1);
  assert(!strcmp(files->picked.names[0],".原始文件"));

  list(origin,0);
  finish();
  files_find();
  assert(files_editor());
  snprintf(files_editor(),PATH_MAX,"根目錄捷徑");
  files_accept();
  finish();
  assert(files->view == SEARCH_RESULTS && files->match_count == 1);
  files_key(KEY_DOWN,true);
  /* 用已回傳的搜尋結果啟動定位，不必等仍在背景等候的查詢。 */
  int channel[2];
  assert(!socketpair(AF_UNIX,SOCK_STREAM,0,channel));
  pid_t search = fork();
  assert(search >= 0);
  if (!search) {
    close(channel[0]);
    char message;
    read(channel[1],&message,1);
    _exit(0);
  }
  close(channel[1]);
  files->child = search;
  files->stream = channel[0];
  files->request = SEARCH_FILES;
  files->search_done = false;
  files_shortcut(KEY_LEFT_SUPER,KEY_R);
  assert(files->after_search == SEARCH_LINK_TARGET && files->search_stopped);
  finish();
  assert(files->view == BROWSER && !strcmp(files->dir,"/") && !files->notice);

  desktop_open_start();
  char *args[] = {"agenticos","--reveal","--follow-link","--",source,NULL};
  assert(!launch_desktop_command("/opt/agenticos/agenticos",args,true,NULL,0));
  finish();
  assert(tab_count==2 && !strcmp(files->dir,destination));
  assert(files->picked.count == 1 && !strcmp(files->picked.names[0],".原始文件"));
  window_close(WIN_FILES);
  puts("符號連結定位的右鍵、取得資訊、搜尋、命令列、失效及循環通過。");
}

static void verify_recent_files(const char *home) {
  char first[PATH_MAX], second[PATH_MAX], preview[PATH_MAX];
  assert(path_in(home,"01-筆記.txt",first,sizeof first));
  assert(path_in(home,"02-預覽.txt",preview,sizeof preview));
  assert(path_in(home,"03-終端機.txt",second,sizeof second));
  const struct Window *window = window_get(WIN_FILES);
  int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;

  render(NULL);
  select_name("01-筆記.txt");
  files_key(KEY_ENTER,true);
  finish();
  assert(files->view == TEXT);
  files_key(KEY_ESCAPE,true);
  select_name("02-預覽.txt");
  files_key(KEY_SPACE,true);
  finish();
  assert(files->view == TEXT);
  files_key(KEY_ESCAPE,true);

  struct ControlRect shortcut = recent_navigation(w);
  files_tap(shortcut.x+8,shortcut.y+8,w,h);
  finish();
  assert(files->recent_results && files->view == SEARCH_RESULTS && !files->notice);
  assert(files->match_count == 1 && !strcmp(files->matches[0].path,first));
  files_key(KEY_ESCAPE,true);
  finish();
  assert(files->view == BROWSER);

  desktop_open_start();
  assert(launch_desktop_open("preview",second,true) == 0);
  finish();
  assert(files->view == TEXT && !strcmp(files->preview_path,second));
  files_key(KEY_ESCAPE,true);
  on_key(KEY_LEFT_CTRL,true);
  on_key(KEY_LEFT_SHIFT,true);
  on_key(KEY_O,true);
  on_key(KEY_O,false);
  on_key(KEY_LEFT_SHIFT,false);
  on_key(KEY_LEFT_CTRL,false);
  finish();
  assert(files->recent_results && !files->notice && files->match_count == 2);
  assert(!strcmp(files->matches[0].path,second) && !strcmp(files->matches[1].path,first));
  render(getenv("AOS_FILES_RECENTS_SCREENSHOT"));
  files_key(KEY_DOWN,true);
  open_match(SEARCH_LOCATE);
  finish();
  assert(files->view == BROWSER && files->picked.count == 1 &&
         !strcmp(files->picked.names[0],"03-終端機.txt"));
  files_recent();
  finish();
  assert(files->recent_results && files->match_count == 2);

  char *args[] = {"agenticos","--files","recent",NULL};
  int stream, status;
  pid_t cli = desktop_start_helper("/opt/agenticos/agenticos",args,&stream,false);
  assert(cli > 0 && !shutdown(stream,SHUT_WR));
  char text[3*PATH_MAX];
  ssize_t length;
  size_t used = 0;
  while ((length = read(stream,text+used,sizeof text-1-used)) > 0) used += (size_t)length;
  close(stream);
  assert(!length && waitpid(cli,&status,0) == cli && WIFEXITED(status) && WEXITSTATUS(status) == 0);
  text[used] = 0;
  char expected[3*PATH_MAX];
  snprintf(expected,sizeof expected,"%s\n%s\n",second,first);
  assert(!strcmp(text,expected));

  const int previous = active_tab, previous_count = tab_count;
  new_tab(home);
  finish();
  files_recent();
  finish();
  assert(tab_count == previous_count+1 && files->match_count == 2);
  int cleared = active_tab;
  struct ControlRect clear = recent_clear_button(w);
  files_tap(clear.x+8,clear.y+8,w,h);
  finish();
  select_tab(previous);
  finish();
  assert(files->recent_results && !files->notice && !files->match_count && !tabs[cleared]->match_count);
  assert(!access(first,F_OK) && !access(second,F_OK) && !access(preview,F_OK));
  puts("開啟與快速預覽、xdg-open、最近順序及跨分頁清除紀錄通過。");
}

static void open_with_menu(const char *name) {
  select_name(name);
  const struct Window *w = window_get(WIN_FILES);
  const struct ListView list = file_rows(w->w-4,w->h-40-FILES_TAB_STRIP);
  const struct ControlRect item = list_view_row(list,files->selection-files->top);
  assert(linux_context_menu(w->x+2+item.x+40,w->y+36+FILES_TAB_STRIP+item.y+12,
                            WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
  menu_key(KEY_DOWN);
  menu_key(KEY_ENTER);
  assert(files->view == OPEN_WITH && files->request == OPEN_HANDLERS);
}

static void saved_search_keypress(unsigned key) {
  on_key(KEY_LEFT_CTRL,true);
  menu_key(key);
  on_key(KEY_LEFT_CTRL,false);
}

static void write_search_sample(const char *path) {
  FILE *file = fopen(path,"wx");
  assert(file && fputs("開頭\n年度報告\n",file) >= 0 && !fclose(file));
}

static void verify_filtered_search(const char *home) {
  const struct Window *window = window_get(WIN_FILES);
  int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
  char document[PATH_MAX], second[PATH_MAX], text[PATH_MAX], hidden[PATH_MAX], folder[PATH_MAX], link[PATH_MAX], nested[PATH_MAX];
  assert(path_in(home,"季度 季報.PDF",document,sizeof document));
  assert(path_in(home,"追加 季報.pdf",second,sizeof second));
  assert(path_in(home,"同名 季報.txt",text,sizeof text));
  assert(path_in(home,".私有 季報.pdf",hidden,sizeof hidden));
  assert(path_in(home,"資料夾 季報.pdf",folder,sizeof folder));
  assert(path_in(home,"捷徑 季報.pdf",link,sizeof link));
  assert(path_in(folder,"下一層 季報.pdf",nested,sizeof nested));
  char empty[PATH_MAX], older[PATH_MAX];
  assert(path_in(home,"空白 季報.pdf",empty,sizeof empty));
  assert(path_in(home,"早期 季報.pdf",older,sizeof older));
  write_search_sample(document);
  write_search_sample(text);
  write_search_sample(hidden);
  assert(!mkdir(folder,0700) && !symlink(document,link));
  write_search_sample(nested);
  FILE *zero = fopen(empty,"wx");
  assert(zero && !fclose(zero));
  write_search_sample(older);
  const struct timespec january_1999[2] = {{.tv_sec=915148800},{.tv_sec=915148800}};
  assert(!utimensat(AT_FDCWD,older,january_1999,0));

  desktop_select_input(0);
  saved_search_keypress(KEY_F);
  assert(files->view == SEARCH_FORM && files->search_mode == SEARCH_NAMES);
  menu_key(KEY_TAB);
  menu_key(KEY_TAB);
  assert(files->search_mode == SEARCH_CRITERIA);
  struct ControlRect tag=tag_search_button();
  int hint_width=window->min_w-4-28-(tag.x+tag.w+22);
  assert(text_width(search_criteria_examples)<=hint_width);
  assert(text_width(search_metadata_examples)<=hint_width);
  assert(tag.y+72<=window->min_h-40-FILES_TAB_STRIP);
  for (unsigned lang = 0; lang < UI_LANGUAGE_COUNT; ++lang) {
    desktop_set_language(lang);
    for (enum FileSearchMode mode = SEARCH_NAMES; mode < SEARCH_MODES; ++mode)
      assert(text_width(tr(search_modes[mode].title))+36 <= search_mode_button(window->min_w-4,mode).w);
    assert(text_width(tr(T_files_search_criteria_hint))<=hint_width);
    assert(text_width(tr(T_files_search_depth_hint))<=hint_width);
  }
  desktop_set_language(1);
  render(getenv("AOS_FILTERED_SEARCH_SCREENSHOT"));
  snprintf(files_editor(),PATH_MAX,"kind:folder ext:pdf");
  menu_key(KEY_ENTER);
  finish();
  assert(files->notice == T_files_search_criteria_invalid && !files->match_count);
  saved_search_keypress(KEY_F);
  assert(files->view == SEARCH_FORM && files->search_mode == SEARCH_CRITERIA);
  const char *criteria = "scope:volume depth:1 kind:file ext:pdf size:1B.. modified:2000-01-01.. 季報";
  snprintf(files_editor(),PATH_MAX,"%s",criteria);
  menu_key(KEY_ENTER);
  finish();
  assert(!files->notice && files->search_done && files->match_count == 1);
  assert(files->matches[0].kind == 'f' && !strcmp(files->matches[0].path,document));

  saved_search_keypress(KEY_S);
  assert(files->view == SAVE_SEARCH_FORM);
  snprintf(files_editor(),PATH_MAX,"只找 PDF 季報");
  menu_key(KEY_ENTER);
  finish();
  assert(files->notice == T_files_saved_search_saved);
  menu_key(KEY_ESCAPE);
  finish();
  saved_search_keypress(KEY_F);
  saved_search_keypress(KEY_O);
  finish();
  assert(files->view == SAVED_SEARCHES && files->saved_searches->count == 1);
  assert(files->saved_searches->entries[0].mode == SEARCH_CRITERIA);
  write_search_sample(second);
  FILE *expanded = fopen(second,"a");
  assert(expanded && fputs("這是較大的檔案\n",expanded) >= 0 && !fclose(expanded));
  const struct ControlRect row = list_view_row(file_rows(w,h),0);
  files_tap(row.x+42,row.y+10,w,h);
  menu_key(KEY_ENTER);
  finish();
  assert(files->view == SEARCH_RESULTS && !files->notice && files->match_count == 2);
  assert(files->result_mode == SEARCH_CRITERIA && !files->search_show_hidden);
  assert(!strcmp(files->search_query,criteria));
  struct ControlRect sorter = search_sort_button(1);
  files_tap(sorter.x+8,sorter.y+8,w,h);
  finish();
  assert(files->search_sort.column == SORT_SIZE && files->search_sort.descending);
  assert(files->match_count == 2 && !strcmp(files->matches[0].path,second));
  files_tap(sorter.x+8,sorter.y+8,w,h);
  finish();
  assert(files->search_sort.column == SORT_SIZE && !files->search_sort.descending);
  assert(files->match_count == 2 && !strcmp(files->matches[0].path,document));
  puts("條件搜尋的四語配置、鍵盤、大小、日期、掛載、層數、隱藏項目、儲存重開及排序通過。");
}

static void verify_saved_searches(const char *home) {
  const struct Window *window = window_get(WIN_FILES);
  const int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
  char first[PATH_MAX], second[PATH_MAX], third[PATH_MAX], hidden[PATH_MAX];
  assert(path_in(home,"第一份.txt",first,sizeof first));
  assert(path_in(home,"第二份.txt",second,sizeof second));
  assert(path_in(home,"第三份.txt",third,sizeof third));
  assert(path_in(home,".隱藏.txt",hidden,sizeof hidden));
  write_search_sample(first);
  write_search_sample(hidden);
  desktop_select_input(0);
  files_find_content();
  assert(files->view == SEARCH_FORM && files->search_mode == SEARCH_TEXT);
  const struct ControlRect regex = search_option_button(TEXT_MATCH_REGEX);
  files_tap(regex.x+8,regex.y+8,w,h);
  saved_search_keypress(KEY_I);
  assert(files->search_options == (TEXT_MATCH_CASE | TEXT_MATCH_REGEX));
  snprintf(files_editor(),PATH_MAX,"[");
  menu_key(KEY_ENTER);
  finish();
  assert(files->view == SEARCH_RESULTS && files->notice == T_files_search_pattern_invalid);
  saved_search_keypress(KEY_F);
  assert(files->search_options == (TEXT_MATCH_CASE | TEXT_MATCH_REGEX));
  snprintf(files_editor(),PATH_MAX,"^年度報[告]$");
  menu_key(KEY_ENTER);
  finish();
  assert(files->view == SEARCH_RESULTS && !files->notice && files->match_count == 1);
  assert(files->result_mode == SEARCH_TEXT && !files->search_show_hidden);
  assert(files->result_options == (TEXT_MATCH_CASE | TEXT_MATCH_REGEX));
  assert(!strcmp(files->matches[0].path,first));

  files_key(KEY_DOWN,true);
  files_key(KEY_ENTER,true);
  finish();
  assert(files->view == TEXT && files->preview_line == 2 && !strcmp(files->text,"年度報告\n"));
  struct ControlRect edit_file = text_edit_button(h);
  files_tap(edit_file.x+edit_file.w/2,edit_file.y+edit_file.h/2,w,h);
  uint64_t editor_deadline = milliseconds()+5000;
  while (text_editor_pending() && milliseconds() < editor_deadline) {
    struct pollfd editor = {text_editor_fd(),text_editor_events(),0};
    poll(&editor,1,20);
    text_editor_poll();
  }
  assert(window_focus() == WIN_TEXT_EDITOR && !text_editor_pending());
  window_close(WIN_TEXT_EDITOR);
  files_key(KEY_ESCAPE,true);
  assert(files->view == SEARCH_RESULTS);

  saved_search_keypress(KEY_S);
  assert(files->view == SAVE_SEARCH_FORM && files_editor());
  snprintf(files_editor(),PATH_MAX,"年度文件");
  menu_key(KEY_ENTER);
  finish();
  assert(files->view == SEARCH_RESULTS && files->notice == T_files_saved_search_saved);
  menu_key(KEY_ESCAPE);
  finish();
  assert(files->view == BROWSER);

  saved_search_keypress(KEY_F);
  saved_search_keypress(KEY_O);
  finish();
  assert(files->view == SAVED_SEARCHES && !files->notice && files->saved_searches->count == 1);
  assert(!strcmp(files->saved_searches->entries[0].name,"年度文件"));
  assert(files->saved_searches->entries[0].mode == SEARCH_TEXT);
  render(getenv("AOS_SAVED_SEARCH_SCREENSHOT"));
  write_search_sample(second);
  menu_key(KEY_DOWN);
  menu_key(KEY_ENTER);
  finish();
  assert(files->view == SEARCH_RESULTS && !files->notice && files->match_count == 2);
  assert(!strcmp(files->saved_search_name,"年度文件") && !strcmp(files->search_path,home));
  assert(files->result_mode == SEARCH_TEXT && !files->search_show_hidden);
  assert(files->result_options == (TEXT_MATCH_CASE | TEXT_MATCH_REGEX));
  assert(files->matches[0].line == 2 && files->matches[1].line == 2);
  write_search_sample(third);
  menu_key(KEY_F5);
  finish();
  assert(!files->notice && files->match_count == 3);

  menu_key(KEY_ESCAPE);
  finish();
  saved_search_keypress(KEY_F);
  const struct ControlRect saved = saved_searches_button();
  files_tap(saved.x+8,saved.y+8,w,h);
  finish();
  assert(files->view == SAVED_SEARCHES && files->saved_searches->count == 1);
  const struct ControlRect row = list_view_row(file_rows(w,h),0);
  files_tap(row.x+42,row.y+10,w,h);
  assert(files->saved_searches->selected == 0);
  const struct ControlRect remove = saved_search_action(w,h,false);
  files_tap(remove.x+8,remove.y+8,w,h);
  finish();
  assert(!files->notice && !files->saved_searches->count);
  assert(!access(first,R_OK) && !access(second,R_OK) && !access(third,R_OK) && !access(hidden,R_OK));
  puts("儲存名稱、重開即時查詢、隱藏檔設定、重新整理及移除搜尋通過。");
}

static void verify_open_with(const char *home) {
  char document[PATH_MAX], binary[PATH_MAX], restricted[PATH_MAX];
  assert(path_in(home,"報告.MD",document,sizeof document));
  assert(path_in(home,"原始資料.bin",binary,sizeof binary));
  assert(path_in(home,"只能通過/已知.txt",restricted,sizeof restricted));
  open_with_menu("報告.MD");
  files_key(KEY_ESCAPE,true);
  finish();
  assert(files->view == BROWSER && !files->chooser.path);
  open_with_menu("報告.MD");
  finish();
  assert(!strcmp(files->chooser.path,document) && files->chooser.count == 3 &&
         files->chooser.choices[0] == HANDLER_PREVIEW && files->chooser.choices[1] == HANDLER_TEXT &&
         files->chooser.choices[2] == HANDLER_DOCUMENT);
  render(NULL);
  files_key(KEY_ENTER,true);
  finish();
  assert(files->view == TEXT && !strcmp(files->preview_path,document));
  files_key(KEY_ESCAPE,true);
  open_with_menu("原始資料.bin");
  finish();
  assert(files->view == OPEN_WITH && !files->chooser.count && !files->notice);
  files_key(KEY_ESCAPE,true);
  open_with_menu("媒體連結");
  finish();
  assert(files->chooser.count == 1 && files->chooser.choices[0] == HANDLER_MEDIA && !open_with_enabled(0));
  files_key(KEY_ESCAPE,true);
  open_with_menu("報告.MD");
  finish();
  files_key(KEY_DOWN,true);
  files_key(KEY_ENTER,true);
  assert(files->view == BROWSER && window_focus() == WIN_TEXT_EDITOR);
  uint64_t until = milliseconds()+5000;
  while (text_editor_pending() && milliseconds() < until) {
    struct pollfd event = {text_editor_fd(),text_editor_events(),0};
    poll(&event,1,20);
    text_editor_poll();
  }
  assert(!text_editor_pending() && text_editor_editing());
  window_close(WIN_TEXT_EDITOR);
  desktop_open_start();
  assert(launch_desktop_open("preview",document,false) == 4);
  assert(launch_desktop_open("media-player",document,true) == 4);
  assert(launch_desktop_open("text-editor",binary,true) == 4);
  assert(launch_desktop_open("preview",restricted,true) == 0);
  finish();
  finish();
  assert(files->view == TEXT && !strcmp(files->preview_path,restricted));
  assert(launch_desktop_open("text-editor",document,true) == 0);
  assert(window_focus() == WIN_TEXT_EDITOR && text_editor_pending());
  assert(launch_desktop_open("text-editor",restricted,true) == 4);
  until = milliseconds()+5000;
  while (text_editor_pending() && milliseconds() < until) {
    struct pollfd event = {text_editor_fd(),text_editor_events(),0};
    poll(&event,1,20);
    text_editor_poll();
  }
  assert(!text_editor_pending() && text_editor_editing());
  puts("檔案開啟方式的右鍵、選擇與取消、格式限制、命令列及資料夾權限相容性通過。");
}

static void show_default_app(const char *name) {
  select_name(name);
  files_show_info();
  finish();
  assert(files->view == PROPERTIES);
  const struct Window *w = window_get(WIN_FILES);
  const int width = w->w-4, height = w->h-40-FILES_TAB_STRIP;
  struct ControlRect button = default_app_button(width);
  files_tap(button.x+8,button.y+8,width,height);
  assert(files->view == OPEN_WITH && files->chooser.setting_default);
  finish();
  assert(!files->notice && !strcmp(files->chooser.extension,"md"));
}

static void set_open_with_default(enum FileHandler handler) {
  const struct Window *w = window_get(WIN_FILES);
  const int width = w->w-4, height = w->h-40-FILES_TAB_STRIP;
  int row = 0;
  while (row < files->chooser.count && files->chooser.choices[row] != handler) ++row;
  assert(row < files->chooser.count);
  const struct ControlRect option = open_with_row(width,height,row);
  files_tap(option.x+10,option.y+10,width,height);
  assert(files->child > 0 && files->request == SAVE_DEFAULT_APP);
  finish();
  assert(files->view == OPEN_WITH && files->notice == T_files_default_app_saved && files->chooser.current == handler);
}

static void save_default_app(enum FileHandler handler) {
  set_open_with_default(handler);
  files_key(KEY_ESCAPE,true);
  files_key(KEY_ESCAPE,true);
  assert(files->view == BROWSER);
}

static void finish_default_text_editor(void) {
  const uint64_t until = milliseconds()+5000;
  assert(window_focus() == WIN_TEXT_EDITOR);
  while (text_editor_pending() && milliseconds() < until) {
    struct pollfd event = {text_editor_fd(),text_editor_events(),0};
    poll(&event,1,20);
    text_editor_poll();
  }
  assert(!text_editor_pending() && text_editor_editing());
  window_close(WIN_TEXT_EDITOR);
  window_open(WIN_FILES);
}

static void verify_default_app(const char *home) {
  char other[PATH_MAX];
  assert(path_in(home,"另一份.md",other,sizeof other));
  show_default_app("報告.MD");
  assert(files->chooser.count == 4 && files->chooser.current == HANDLER_SYSTEM);
  render(NULL);
  save_default_app(HANDLER_TEXT);
  select_name("另一份.md");
  files_key(KEY_ENTER,true);
  finish();
  finish_default_text_editor();
  desktop_open_start();
  assert(launch_xdg_open(other,true) == 0);
  finish_default_text_editor();
  assert(launch_desktop_open("preview",other,true) == 0);
  finish();
  assert(files->view == TEXT && !strcmp(files->preview_path,other));
  files_key(KEY_ESCAPE,true);
  show_default_app("報告.MD");
  assert(files->chooser.current == HANDLER_TEXT);
  save_default_app(HANDLER_SYSTEM);
  char *prefer_preview[] = {"agenticos","--files","default-app-extension",".MD","preview",NULL};
  assert(!launch_desktop_command("/opt/agenticos/agenticos",prefer_preview,true,NULL,0));
  assert(launch_xdg_open(other,true) == 0);
  finish();
  assert(files->view == TEXT && !strcmp(files->preview_path,other));
  files_key(KEY_ESCAPE,true);
  char *reset_preview[] = {"agenticos","--files","default-app-extension",".MD","system",NULL};
  assert(!launch_desktop_command("/opt/agenticos/agenticos",reset_preview,true,NULL,0));
  select_name("另一份.md");
  files_key(KEY_ENTER,true);
  finish();
  app_view_message(APP_DOCUMENT_FRAME,"!");
  finish_default_text_editor();
  puts("檔案資訊的副檔名預設、跨檔案與 xdg-open 套用、單次覆寫及還原通過。");
}

static void verify_default_app_settings(const char *home) {
  show_default_app("報告.MD");
  save_default_app(HANDLER_TEXT);
  struct Files *browser_before = files;
  int tabs_before = tab_count;
  char reply[2048];
  assert(shell_settings_request("list",reply,sizeof reply) > 0 &&
         strstr(reply,"system\tdefault-apps\t預設開啟程式\n"));
  window_open(WIN_SETTINGS);
  menu_key(KEY_END);
  menu_key(KEY_ENTER);
  assert(window_focus() == WIN_FILES && files->view == DEFAULT_APPS && tab_count == tabs_before+1);
  char *setting[] = {"agenticos","--settings","default-apps",NULL};
  assert(launch_desktop_command("/opt/agenticos/agenticos",setting,true,NULL,0) == 0);
  assert(tab_count == tabs_before+1);
  const struct Window *window = window_get(WIN_FILES);
  const int w = window->w-4, h = window->h-40-FILES_TAB_STRIP;
  clipboard_copy(".MD");
  files_shortcut(KEY_LEFT_CTRL,KEY_PASTE);
  assert(files_editor() && !strcmp(files_editor(),".MD"));
  menu_key(KEY_ENTER);
  finish();
  assert(default_app_result() && files->defaults.handler == HANDLER_TEXT);
  verify_file_hint(T_files_default_lookup,default_app_search(w));
  verify_file_hint(T_files_default_change,default_app_change(w));
  verify_file_hint(T_files_default_reset,default_app_reset(w));

  strcpy(files_editor(),"txt");
  assert(!default_app_can_reset());
  struct ControlRect reset = default_app_reset(w);
  files_tap(reset.x+8,reset.y+8,w,h);
  assert(files->child <= 0);
  strcpy(files_editor(),".MD");
  linux_surface_key(KEY_LEFT_SHIFT,true);
  menu_key(KEY_TAB);
  linux_surface_key(KEY_LEFT_SHIFT,false);
  assert(files->defaults.focus == DEFAULT_RESET);
  menu_key(KEY_ENTER);
  finish();
  assert(default_app_result() && files->defaults.handler == HANDLER_SYSTEM);
  assert(default_app_can_change() && !default_app_can_reset());

  linux_surface_key(KEY_LEFT_SHIFT,true);
  menu_key(KEY_TAB);
  linux_surface_key(KEY_LEFT_SHIFT,false);
  assert(files->defaults.focus == DEFAULT_CHANGE);
  menu_key(KEY_ENTER);
  assert(files->view == OPEN_WITH && files->chooser.by_extension && !files->chooser.path);
  assert(!strcmp(files->chooser.extension,"MD") && files->chooser.count == 4);
  set_open_with_default(HANDLER_DOCUMENT);
  menu_key(KEY_ESCAPE);
  finish();
  assert(default_app_result() && files->defaults.handler == HANDLER_DOCUMENT);

  const struct ControlRect change = default_app_change(w);
  files_tap(change.x+8,change.y+8,w,h);
  assert(files->view == OPEN_WITH && files->chooser.current == HANDLER_DOCUMENT);
  assert(files->chooser.choices[files->chooser.focus] == HANDLER_DOCUMENT);
  set_open_with_default(HANDLER_SYSTEM);
  menu_key(KEY_ESCAPE);
  finish();
  assert(default_app_result() && files->defaults.handler == HANDLER_SYSTEM);

  char sample_dir[PATH_MAX], sample[PATH_MAX];
  assert(path_in(home,"預設程式測試",sample_dir,sizeof sample_dir) && mkdir(sample_dir,0755) == 0);
  assert(path_in(sample_dir,"範例.md",sample,sizeof sample));
  FILE *fixture = fopen(sample,"w");
  assert(fixture && fputs("Test\n",fixture) >= 0 && !fclose(fixture));
  keyboard_toggle();
  assert(keyboard_visible());
  menu_key(KEY_TAB);
  menu_key(KEY_ENTER);
  finish_picker();
  assert(window_focus() == WIN_FILE_PICKER && file_picker_belongs_to(WIN_FILES) && !keyboard_visible());
  assert(file_picker_key(KEY_L,true,true,false));
  strcpy(file_picker_editor(),sample_dir);
  file_picker_submit();
  finish_picker();
  file_picker_key(KEY_HOME,true,false,false);
  file_picker_key(KEY_ENTER,true,false,false);
  finish_picker();
  assert(window_focus() == WIN_FILES && files->view == OPEN_WITH);
  finish();
  assert(!strcmp(files->chooser.path,sample));
  set_open_with_default(HANDLER_PREVIEW);
  menu_key(KEY_ESCAPE);
  finish();
  assert(files->view == DEFAULT_APPS && default_app_result() && files->defaults.handler == HANDLER_PREVIEW);
  files_tap(reset.x+8,reset.y+8,w,h);
  finish();
  assert(files->defaults.handler == HANDLER_SYSTEM);
  menu_key(KEY_ESCAPE);
  assert(window_focus() == WIN_SETTINGS && tab_count == tabs_before && files == browser_before && files->view == BROWSER);
  assert(unlink(sample) == 0 && rmdir(sample_dir) == 0);
  puts("系統設定的副檔名查詢、滑鼠與鍵盤切換、還原、檔案選擇器及原有分頁通過。");
}

static void verify_xdg_open(const char *home) {
  char file[PATH_MAX], directory[PATH_MAX], restricted[PATH_MAX], uri[PATH_MAX];
  char document[PATH_MAX], media[PATH_MAX];
  assert(path_in(home,"開 啟.txt",file,sizeof file));
  assert(path_in(home,"跨程式 資料夾",directory,sizeof directory));
  assert(path_in(home,"只能通過/已知.txt",restricted,sizeof restricted));
  assert(path_in(home,"報告.MD",document,sizeof document));
  assert(path_in(home,"media.MP4",media,sizeof media));
  int length = snprintf(uri,sizeof uri,"file://%s/%%E9%%96%%8B%%20%%E5%%95%%9F.txt",home);
  assert(length > 0 && length < (int)sizeof uri);
  assert(launch_xdg_open(file,true) == 3);
  desktop_open_start();
  assert(launch_xdg_open("/這個檔案不存在",true) == 2);
  assert(launch_xdg_open("file://another-host/private",true) == 1);
  assert(launch_xdg_open(file,false) == 4 && tab_count == 1);
  assert(launch_xdg_open(uri,true) == 0);
  finish();
  finish();
  assert(files->view == TEXT && strstr(files->text,"終端機開啟檔案"));
  assert(!strcmp(files->preview_path,file));
  assert(launch_xdg_open(directory,true) == 0);
  finish();
  assert(files->view == BROWSER && !strcmp(files->dir,directory));
  assert(launch_xdg_open(restricted,true) == 0);
  finish();
  assert(files->view == TEXT && strstr(files->text,"已知檔名"));
  assert(!strcmp(files->preview_path,restricted));
  assert(!media_view_available() && launch_xdg_open(media,true) == 3);
  assert(launch_xdg_open(document,true) == 0);
  app_view_message(APP_DOCUMENT_FRAME,"!");
  assert(window_focus() == WIN_TEXT_EDITOR);

  struct pollfd waiters[DESKTOP_OPEN_FDS];
  desktop_open_waiters(waiters);
  int client = socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
  struct sockaddr_storage address;
  socklen_t size = sizeof address;
  assert(client >= 0 && !getsockname(waiters[0].fd,(struct sockaddr *)&address,&size));
  /* 以 root 行程直接連線仍不能代表桌面帳號送出任務。 */
  assert(!connect(client,(struct sockaddr *)&address,size));
  assert(write(client,"r/",2) == 2 && !shutdown(client,SHUT_WR));
  assert(poll(waiters,DESKTOP_OPEN_FDS,1000) > 0);
  desktop_open_poll(waiters,milliseconds(),true);
  unsigned char reply;
  assert(read(client,&reply,1) == 1 && reply == 4);
  close(client);
  puts("xdg-open 的檔案網址、資料夾、格式關聯、缺失項目、鎖定和帳號隔離通過。");
}

static void verify_chrome_open(const char *record) {
  desktop_open_start();
  const char expected[] =
      "https://example.invalid/%E6%B8%AC%E8%A9%A6?x=1&y=2\n"
      "http://example.invalid/second#tab\n";
  assert(launch_xdg_open("https://example.invalid/測試?x=1&y=2",true) == 0);
  assert(launch_xdg_open("http://example.invalid/locked",false) == 4);
  assert(launch_xdg_open("http://example.invalid/second#tab",true) == 0);
  assert(window_focus() == WIN_BROWSER);
  uint64_t until = milliseconds()+6000;
  while (milliseconds() < until) {
    browser_poll();
    FILE *received = fopen(record,"r");
    if (received) {
      char bytes[sizeof expected];
      size_t length = fread(bytes,1,sizeof bytes,received);
      fclose(received);
      if (length >= sizeof expected-1) {
        assert(length == sizeof expected-1 && !memcmp(bytes,expected,length));
        browser_close();
        puts("xdg-open 保留網址順序、編碼與桌面鎖定規則，並將網址送至 Chrome 的專用通道。");
        return;
      }
    }
    usleep(20000);
  }
  assert(!"Chrome 沒有收到預期的網址");
}

static void verify_transfer_progress(void) {
  int ends[2];
  assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,ends));
  files->child = getpid();
  files->stream = ends[0];
  assert(begin_request(BATCH_COPY));
  char request;
  assert(read(ends[1],&request,1) == 1 && request == 'p');
  snprintf(files->output,sizeof files->output,"P\t0\t2\t0\t0\nP\t1\t2\t1048576");
  files->bytes = strlen(files->output);
  read_transfer_progress();
  assert(files->progress.total == 2 && !files->progress.done && transfer_active());
  const char rest[] = "\t0\nP\t0\t2\t0\t0\nB\t1\t1\n1\tcancelled\n";
  memcpy(files->output+files->bytes,rest,sizeof rest);
  files->bytes += sizeof rest-1;
  read_transfer_progress();
  assert(files->progress.done == 1 && files->progress.copied == 1048576);
  files->output[files->bytes] = 0;
  assert(!strcmp(files->output,"B\t1\t1\n1\tcancelled\n"));
  struct ControlRect cancel = transfer_cancel_button(850,520);
  files_tap(cancel.x+8,cancel.y+8,850,520);
  assert(read(ends[1],&request,1) == 1 && request == 'c' && files->progress.stopping);
  end_stream();
  close(ends[1]);
  files->child = 0;
  puts("檔案視窗辨識逐段進度、捨棄倒退的數值、保留批次結果並送出取消。");
}

static void verify_live_transfer(const char *home) {
  char source[PATH_MAX], target[PATH_MAX], published[PATH_MAX], aborted[PATH_MAX];
  assert(snprintf(source,sizeof source,"%s/source",home) < (int)sizeof source);
  assert(snprintf(target,sizeof target,"%s/target",home) < (int)sizeof target);
  assert(path_in(target,"first",published,sizeof published) && path_in(target,"tree",aborted,sizeof aborted));
  list(target,0);
  finish();
  assert(!strcmp(files->dir,target));
  char *names[] = {"first","tree"};
  struct Picked items = {.names=names,.count=2};
  start_batch(BATCH_COPY,source,target,&items);
  uint64_t deadline = milliseconds()+6000;
  while (files->child > 0 && (files->progress.done != 1 || files->progress.copied <= 4) &&
         milliseconds() < deadline) {
    struct pollfd event = {files_fd(),POLLIN,0};
    poll(&event,1,20);
    files_poll();
  }
  assert(transfer_active() && files->progress.done == 1 && files->progress.copied > 4);
  render(getenv("AOS_TRANSFER_PROGRESS_SCREENSHOT"));
  struct ControlRect cancel = transfer_cancel_button(850,520);
  files_tap(cancel.x+8,cancel.y+8,850,520);
  assert(files->progress.stopping);
  finish();
  assert(!access(published,F_OK) && access(aborted,F_OK));
  assert(files->count == 1 && !strcmp(files->entries[0].name,"first"));
  assert(files->batch_report && files->batch_done == 1 && files->batch_failed == 1 &&
         files->batch_error == T_files_transfer_cancelled);
  puts("桌面取消實際批次複製後保留已完成檔案，未提交的目錄已清除。");
}

static void verify_media_clipboard(const char *home) {
  const char png[] = "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGPgr//4HwAEnwJ/Buc6WAAAAABJRU5ErkJggg==";
  char request[256], first[PATH_MAX], second[PATH_MAX], target[PATH_MAX], pasted[PATH_MAX];
  assert(!strcmp(files->dir,home));
  snprintf(request,sizeof request,"image-begin\n%zu",strlen(png));
  app_document_image_request(1,request);
  snprintf(request,sizeof request,"image-part\n%s",png);
  app_document_image_request(2,request);
  app_document_image_request(3,"image-copy");
  assert(clipboard_image(NULL) && !strcmp(clipboard_image(NULL),png));
  assert(!clipboard_has_text() && files_can_transfer(FILE_PASTE));
  assert(path_in(home,"Clipboard.png",first,sizeof first));
  assert(path_in(home,"Clipboard 2.png",second,sizeof second));
  files_shortcut(KEY_LEFT_CTRL,KEY_PASTE);
  assert(files->child > 0 && files->request == PASTE_IMAGE);
  finish();
  assert(!access(first,F_OK));
  files_transfer(FILE_PASTE);
  finish();
  assert(!access(second,F_OK));
  files_find();
  assert(files_editor());
  snprintf(files_editor(),PATH_MAX,"Clipboard.png");
  files_accept();
  finish();
  assert(files->view == SEARCH_RESULTS && files->match_count == 1);
  files->selection = 0;
  files_shortcut(KEY_LEFT_CTRL,KEY_COPY);
  assert(!clipboard_image(NULL) && !strcmp(clipboard_files.path,first));
  window_close(WIN_FILES);
  assert(!strcmp(clipboard_files.path,first));
  window_open(WIN_FILES);
  files_open();
  finish();
  assert(files_can_transfer(FILE_PASTE));
  struct stat owner;
  assert(!stat(home,&owner) && path_in(home,"接收資料夾",target,sizeof target));
  assert(!mkdir(target,0700) && !chown(target,owner.st_uid,owner.st_gid));
  list(target,0);
  finish();
  files_shortcut(KEY_LEFT_CTRL,KEY_PASTE);
  finish();
  assert(path_in(target,"Clipboard.png",pasted,sizeof pasted) && !access(pasted,F_OK) && !access(first,F_OK));
  clipboard_copy("文字覆蓋檔案剪貼簿");
  assert(!files_can_transfer(FILE_PASTE) && clipboard_has_text());
  clipboard_clear();
  assert(!clipboard_has_text() && !clipboard_image(NULL) && !*clipboard_files.path);
  puts("小畫家圖片橋接、Ctrl+V 另存 PNG、同名保護、搜尋結果 Ctrl+C、跨視窗貼上與格式取代通過。");
}

static void verify_tags(const char *home) {
  const char *name = "標籤測試.txt";
  char path[PATH_MAX], retained[PATH_MAX];
  assert(path_in(home,name,path,sizeof path));
  assert(path_in(home,"保留原檔.txt",retained,sizeof retained));
  assert(workspace.listing_api == LISTING_TAGS);
  pick_name(name,false);
  assert(files_can_transfer(FILE_TAGS));
  files_transfer(FILE_TAGS);
  finish();
  assert(files->view == TAG_EDITOR && *files->tag_token && !files->tag_mask);
  const struct Window *window = window_get(WIN_FILES);
  int width = window->w-4, height = window->h-40-FILES_TAB_STRIP;
  struct ControlRect red = tag_button(width,0), blue = tag_button(width,4);
  files_tap(red.x+10,red.y+10,width,height);
  finish();
  assert(files->tag_mask == 1);
  files_tap(blue.x+10,blue.y+10,width,height);
  finish();
  assert(files->tag_mask == (1|16));
  render(getenv("AOS_FILE_TAGS_SCREENSHOT"));
  files_tap(red.x+10,red.y+10,width,height);
  finish();
  assert(files->tag_mask == 16 && files_key(KEY_ESCAPE,true) && files->view == BROWSER &&
         files->entries[files->selection].tags == 16);
  files_find();
  struct ControlRect search = tag_search_button();
  files_tap(search.x+10,search.y+10,width,height);
  assert(files->view == TAG_SEARCH);
  files_tap(blue.x+10,blue.y+10,width,height);
  finish();
  assert(files->view == SEARCH_RESULTS && files->tag_search_results && files->search_done &&
         files->match_count == 1 && !strcmp(files->matches[0].path,path));
  files->selection = 0;
  files_transfer(FILE_TAGS);
  finish();
  assert(files->tag_mask == 16 && !rename(path,retained));
  int replacement = open(path,O_WRONLY|O_CREAT|O_EXCL,0644);
  assert(replacement >= 0 && !close(replacement));
  files_tap(red.x+10,red.y+10,width,height);
  finish();
  assert(files->notice == T_files_tags_changed && !*files->tag_token);
  puts("彩色標籤視窗、同時保留多色、移除單色、圓點、搜尋和過期項目保護通過。");
}

static void verify_sidebar_keyboard(const char *home) {
  struct stat owner;
  char scope[PATH_MAX], child[PATH_MAX], target[PATH_MAX];
  assert(!stat(home,&owner));
  assert(path_in(home,"sidebar-keyboard",scope,sizeof scope));
  assert(!mkdir(scope,0755) && !chown(scope,owner.st_uid,owner.st_gid));
  for (int i=0; i<PAGE+3; ++i) {
    char name[32];
    snprintf(name,sizeof name,"%02d-folder",i);
    assert(path_in(scope,name,child,sizeof child));
    assert(!mkdir(child,0755) && !chown(child,owner.st_uid,owner.st_gid));
  }
  assert(path_in(scope,"00-folder",target,sizeof target));
  group_fixture(target,"main-selection.txt","檔案清單選取",&owner);
  render(NULL);
  const struct Window *window = window_get(WIN_FILES);
  int w=window->w-4, h=window->h-40-FILES_TAB_STRIP;
  assert(tree_pane(w) && !strcmp(files->dir,home));
  occlusion_draw_scene();
  struct ControlRect expand=occlusion_hint_box(WIN_FILES,T_files_expand_folder);
  assert(expand.w==28 && expand.h==ROW);

  on_key(KEY_F6,true);
  on_key(KEY_F6,false);
  assert(files_sidebar_focused(w) && workspace.sidebar.tree_index == 0);
  menu_key(KEY_RIGHT);
  assert(files->child > 0 && files->request == FOLDERS);
  finish();
  assert(workspace.sidebar.tree_index == 0 && workspace.tree[0].expanded);
  occlusion_draw_scene();
  struct ControlRect fold=occlusion_hint_box(WIN_FILES,T_files_collapse_folder);
  assert(fold.x==expand.x && fold.y==expand.y && fold.w==expand.w);
  int parent=folder_index("sidebar-keyboard");
  assert(parent > 0);
  for (int i=0; i<parent; ++i) menu_key(KEY_DOWN);
  assert(workspace.sidebar.tree_index == parent);
  menu_key(KEY_RIGHT);
  finish();
  menu_key(KEY_RIGHT);
  assert(!strcmp(workspace.tree[workspace.sidebar.tree_index].path,target));
  menu_key(KEY_PAGEDOWN);
  assert(workspace.sidebar.tree_index > parent+1 && workspace.tree_top > 0);
  int visible = sidebar_focus_row()-workspace.tree_top;
  assert(visible >= 0 && visible < folder_rows(h).rows);
  for (int step=0; step<PAGE && workspace.sidebar.tree_index < parent+PAGE+1; ++step)
    menu_key(KEY_DOWN);
  int more=workspace.sidebar.tree_index;
  assert(more == parent+PAGE+1 && workspace.tree[more].next == PAGE);
  menu_key(KEY_ENTER);
  finish();
  assert(workspace.sidebar.tree_index == more && !workspace.tree[more].next &&
         !strcmp(workspace.tree[more].name,"24-folder"));

  menu_key(KEY_LEFT);
  assert(workspace.sidebar.tree_index == parent);
  menu_key(KEY_RIGHT);
  assert(!strcmp(workspace.tree[workspace.sidebar.tree_index].path,target));
  change_favorite(scope);
  finish();
  assert(favorite_index(scope) >= 0 && !strcmp(workspace.tree[workspace.sidebar.tree_index].path,target));
  menu_key(KEY_ENTER);
  finish();
  assert(!strcmp(files->dir,target) && files_sidebar_focused(w));
  select_name("main-selection.txt");
  assert(!files_sidebar_focused(w));
  menu_key(KEY_F6);
  files_shortcut(KEY_LEFT_CTRL,KEY_COPY);
  assert(!strcmp(clipboard_files.path,target));

  linux_surface_key(KEY_LEFT_SHIFT,true);
  menu_key(KEY_F10);
  linux_surface_key(KEY_LEFT_SHIFT,false);
  assert(linux_context_menu_active() && !strcmp(files_folder_path(),target));
  menu_key(KEY_ESCAPE);
  assert(files_sidebar_focused(w) && !linux_context_menu_active());
  render(getenv("AOS_FILES_SIDEBAR_SCREENSHOT"));

  files_shortcut(KEY_LEFT_CTRL,KEY_I);
  finish();
  assert(files->view == PROPERTIES && !strcmp(files->info->path,target));
  menu_key(KEY_ESCAPE);
  menu_key(KEY_F6);
  assert(!files_sidebar_focused(w) && files->view == BROWSER);
  files_shortcut(KEY_LEFT_CTRL,KEY_COPY);
  assert(path_in(target,"main-selection.txt",child,sizeof child) && !strcmp(clipboard_files.path,child));
  menu_key(KEY_F6);
  menu_key(KEY_LEFT);
  assert(workspace.sidebar.tree_index == parent);
  menu_key(KEY_LEFT);
  assert(workspace.sidebar.tree_index == parent && !workspace.tree[parent].expanded);
  menu_key(KEY_HOME);
  assert(sidebar_focus_row() == SIDEBAR_TRASH_ROW);
  menu_key(KEY_ENTER);
  finish();
  assert(files_in_trash());
  menu_key(KEY_ESCAPE);
  assert(!files_sidebar_focused(w) && window_focus() == WIN_FILES);
  puts("目錄樹鍵盤展開、跨頁焦點、常用資料夾新增後的定位、資料夾選單、剪貼簿及垃圾桶通過。");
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
  if (getenv("AOS_TOOL_CATALOG_SMOKE")) {
    verify_tool_catalog();
    return 0;
  }
  if (getenv("AOS_SETTINGS_SEARCH_CLI_SMOKE")) {
    verify_settings_search_cli();
    return 0;
  }
  window_open(WIN_FILES);
  files_open();
  assert(files_fd() >= 0);
  finish();
  if (getenv("AOS_FILES_PREFIX_SMOKE")) {
    verify_file_prefix(home);
    return 0;
  }
  if (getenv("AOS_FILES_SELECTION_MODE_SMOKE")) {
    verify_selection_mode(home);
    return 0;
  }
  if (getenv("AOS_FILES_ACL_SMOKE")) {
    verify_access_control_list(home);
    return 0;
  }
  if (getenv("AOS_FILES_XATTRS_SMOKE")) {
    verify_xattrs(home);
    return 0;
  }
  if (getenv("AOS_FILE_USERS_SMOKE")) {
    verify_file_users(home);
    return 0;
  }
  if (getenv("AOS_FILES_GROUP_SMOKE")) {
    verify_group_selection(home);
    return 0;
  }
  if (getenv("AOS_FILES_USAGE_SMOKE")) {
    verify_properties(home);
    if (!getenv("AOS_FILES_USAGE_SUMMARY_ONLY") && !getenv("AOS_FILES_USAGE_LEGACY_PROGRESS"))
      verify_usage_long_paths(home);
    return 0;
  }
  if (getenv("AOS_FILES_NAVIGATION_SMOKE")) {
    verify_navigation_shortcuts(home);
    return 0;
  }
  if (getenv("AOS_FILES_WATCH_SMOKE")) {
    verify_directory_watch(home);
    return 0;
  }
  if (getenv("AOS_FILE_TABS_SMOKE")) {
    verify_file_tabs(home);
    return 0;
  }
  if (getenv("AOS_FILES_KIND_SMOKE")) {
    verify_file_order(home);
    verify_kind_order(home);
    return 0;
  }
  if (getenv("AOS_FILES_SIDEBAR_KEYS")) {
    verify_sidebar_keyboard(home);
    return 0;
  }
  if (getenv("AOS_IMAGE_EXPORT_SMOKE")) {
    assert(!files->notice && !strcmp(files->dir,home));
    verify_image_preview();
    puts("圖片預覽、圖示入口、檔案選擇器與 WebP 等比例匯出通過。");
    return 0;
  }
  if (getenv("AOS_FONT_PREVIEW_SMOKE")) {
    verify_font_preview(home);
    return 0;
  }
  if (getenv("AOS_PDF_PREVIEW_SMOKE")) {
    verify_pdf_preview(home);
    return 0;
  }
  if (getenv("AOS_FILES_PATH_BAR_SMOKE")) {
    verify_path_bar(home);
    verify_directory_navigation(home);
    return 0;
  }
  if (getenv("AOS_FILES_REVEAL_SMOKE")) {
    verify_reveal(home);
    verify_link_targets(home);
    return 0;
  }
  if (getenv("AOS_FILES_SHORTCUT_SMOKE")) {
    verify_file_shortcuts();
    return 0;
  }
  if (getenv("AOS_PRINT_ENTRY_SMOKE")) {
    verify_print_entries(home);
    return 0;
  }
  if (getenv("AOS_FILE_TAGS_SMOKE")) {
    verify_tags(home);
    return 0;
  }
  if (getenv("AOS_FILE_UNDO_RENAME_SMOKE")) {
    verify_batch_rename(home);
    return 0;
  }
  if (getenv("AOS_FILE_MEDIA_CLIPBOARD_SMOKE")) {
    verify_media_clipboard(home);
    return 0;
  }
  if (getenv("AOS_FILE_KEEP_BOTH_SMOKE")) {
    verify_keep_both(home);
    return 0;
  }
  if (getenv("AOS_FILES_DRAG_SCROLL_SMOKE")) {
    verify_drag_scroll(home);
    window_close(WIN_FILES);
    verify_drag_and_drop(home);
    return 0;
  }
  if (getenv("AOS_FILES_DRAG_VOLUME_SMOKE")) {
    verify_drag_volume(home);
    return 0;
  }
  const char *external_volume = getenv("AOS_FILES_EXTERNAL_SMOKE");
  if (external_volume) {
    verify_external_volume(external_volume,home);
    return 0;
  }
  if (getenv("AOS_TRANSFER_PROGRESS_SMOKE")) {
    assert(!files->notice && !strcmp(files->dir,home));
    verify_transfer_progress();
    verify_live_transfer(home);
    return 0;
  }
  if (getenv("AOS_FILE_ASSOCIATIONS_SMOKE")) {
    verify_file_associations();
    return 0;
  }
  if (getenv("AOS_OPEN_WITH_SMOKE")) {
    verify_open_with(home);
    return 0;
  }
  if (getenv("AOS_DEFAULT_APP_SMOKE")) {
    verify_default_app(home);
    verify_default_app_settings(home);
    return 0;
  }
  if (getenv("AOS_ZIP_SMOKE")) {
    verify_zip_ui(home);
    verify_zip_selection(home);
    return 0;
  }
  if (getenv("AOS_FILES_SELECTION_SMOKE")) {
    verify_group_operations(home);
    return 0;
  }
  if (getenv("AOS_TAR_SMOKE")) {
    verify_tar_ui(home);
    return 0;
  }
  if (getenv("AOS_FILE_COMPARE_SMOKE")) {
    assert(!files->notice && !strcmp(files->dir,home));
    verify_file_comparison();
    return 0;
  }
  if (getenv("AOS_FILE_TEXT_DIFF_SMOKE")) {
    assert(!files->notice && !strcmp(files->dir,home));
    verify_text_comparison();
    return 0;
  }
  if (getenv("AOS_XDG_OPEN_SMOKE")) {
    verify_xdg_open(home);
    return 0;
  }
  if (getenv("AOS_RECENTS_SMOKE")) {
    verify_recent_files(home);
    return 0;
  }
  if (getenv("AOS_FILTERED_SEARCH_SMOKE")) {
    assert(!files->notice && !strcmp(files->dir,home));
    verify_filtered_search(home);
    return 0;
  }
  if (getenv("AOS_SAVED_SEARCH_SMOKE")) {
    assert(!files->notice && !strcmp(files->dir,home));
    verify_saved_searches(home);
    return 0;
  }
  const char *chrome_open_record = getenv("AOS_XDG_CHROME_SMOKE");
  if (chrome_open_record) {
    verify_chrome_open(chrome_open_record);
    return 0;
  }
  if (getenv("AOS_CONTENT_SEARCH_SMOKE")) {
    assert(!files->notice && !strcmp(files->dir,home));
    verify_content_search(home);
    return 0;
  }
  if (getenv("AOS_TRASH_RESTORE_SMOKE")) {
    assert(!files->notice && !strcmp(files->dir,home));
    verify_trash_batch_restore(home);
    return 0;
  }
  assert(!files->notice && !strcmp(files->dir, home) && files->total > PAGE);
  bool legacy = getenv("AOS_FILES_LEGACY_SMOKE") != NULL;
  bool supports_visibility = !legacy && !getenv("AOS_FILES_SORTED_WITHOUT_HIDDEN");
  assert(supports_visibility ? workspace.listing_api >= LISTING_VISIBILITY :
         workspace.listing_api == (legacy ? LISTING_LEGACY : LISTING_SORTED));
  assert(files->entries[0].kind == 'd');
  render(getenv("AOS_FILES_SCREENSHOT"));
  if (getenv("AOS_FILES_CHECKSUM_SMOKE")) verify_file_checksum();

  const struct Window *w = window_get(WIN_FILES);
  int body_w = w->w-4, body_h = w->h-40-FILES_TAB_STRIP;
  struct ControlRect open_button = file_footer_button(content_left(body_w),body_h,0);
  struct ControlRect rename = file_footer_button(content_left(body_w),body_h,1);
  struct ControlRect new_folder = create_entry_button(content_left(body_w),true);
  assert(open_button.x+open_button.w<rename.x && rename.x+rename.w<zip_action_button(body_w,body_h).x);
  select_name("Documents");
  files_tap(open_button.x+20,open_button.y+18,body_w,body_h);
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
  files_tap(rename.x+20,rename.y+18,body_w,body_h);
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

  render(NULL);
  /* 以視窗內的按鈕建立目錄，檢查磁碟上的擁有者。 */
  files_tap(new_folder.x+20,new_folder.y+18,body_w,body_h);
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
  assert(files_can_transfer(FILE_PASTE) && !clipboard_files.cut);
  render(getenv("AOS_FILES_TRANSFER_SCREENSHOT"));
  select_name("新資料夾");
  files_key(KEY_ENTER, true);
  finish();
  tap_browser(transfer_button(content_left(w->w-4),FILE_PASTE));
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
  assert(files->notice == T_files_exists && clipboard_files.cut && !stat(original, &entry) && !stat(copied, &entry));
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
  struct ControlRect locate = file_footer_button(12,body_h,1);
  files_tap(locate.x+20,locate.y+18,body_w,body_h);
  finish();
  assert(files->view == BROWSER && strstr(files->dir,"/Documents/新資料夾"));
  if (!legacy && supports_visibility)
    assert(files->selection >= 0 && files->picked.count == 1 && !strcmp(files->picked.names[0],strrchr(copied,'/')+1));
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
    verify_link_targets(home);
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
