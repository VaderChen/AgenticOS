/* 傳入測試用 agenticos 執行檔及文件。在隔離的 CUPS 驗證送印、取消及紀錄。 */
#undef NDEBUG
#include "../linux/apps/print-view.c"
#include <assert.h>
#include <poll.h>

enum { W=560,H=400 };
static const char *binary, *document;
static struct Window window={.w=W+4,.h=H+40};
static unsigned activity;
static bool locked;

static uint64_t milliseconds(void) { return 1; }
const Hardware hal={.millis=milliseconds};
const struct Window *window_get(enum WinId id) { assert(id==WIN_PRINT); return &window; }
bool window_content_visible(enum WinId id) { return window_get(id)->open; }
void window_open(enum WinId id) { assert(id==WIN_PRINT); window.open=true; }
void window_close(enum WinId id) { assert(id==WIN_PRINT); window.open=false; print_view_close(); }
void desktop_invalidate(void) {}
void linux_open_panel(enum WinId id) { assert(id==WIN_PRINT); print_view_open(); }
bool screen_guard_active(void) { return locked; }
bool file_picker_belongs_to(enum WinId owner) { assert(owner==WIN_PRINT); return false; }
const char *tr(unsigned id) { return id==T_print_center ? "列印中心" : "列印"; }
void rounded(int x,int y,int w,int h,int radius,unsigned color) {
  (void)radius; (void)color;
  assert(x>=0 && y>=0 && w>0 && h>0 && x+w<=W && y+h<=H);
}
void control_hint(struct ControlRect r,unsigned id) { (void)r; (void)id; }
void linux_icon(enum Icon icon,int x,int y,int size,uint32_t color,int value) {
  (void)icon; (void)color; (void)value; rounded(x,y,size,size,0,0);
}
void row_label(int x,int y,int w,int h,const char *s,uint32_t color,int scale,bool centered) {
  (void)s; (void)scale; (void)centered; rounded(x,y,w,h,0,color);
}
enum ThemePreset theme_drawing(void) { return THEME_CLASSIC; }
struct ThemeDrawing theme_drawing_spec(enum ThemePreset id) {
  (void)id; return (struct ThemeDrawing){.radius=8};
}
int linux_font_pixels(int size) { return size; }
int rich_advance(unsigned cp,int size) { return cp<128 ? size/2 : size; }
int text_width_pixels(const char *text,int size) {
  int width=0;
  while (*text) width+=rich_advance(next_unicode(&text),size);
  return width;
}
void row_label_pixels(int x,int y,int w,int h,const char *s,uint32_t ink,int size,bool centered) {
  row_label(x,y,w,h,s,ink,size,centered);
}
void rect(int x,int y,int w,int h,uint32_t ink) { rounded(x,y,w,h,0,ink); }
void button(int x,int y,int w,const char *label,bool primary) {
  (void)label; (void)primary; rounded(x,y,w,36,0,0);
}
void linux_activity(int x,int y,unsigned tint) { rounded(x,y,16,16,0,tint); activity++; }
void file_picker_open(enum WinId owner,const char *directory,const char *extensions,
                      FilePickerChoice choice,void *context) {
  assert(owner==WIN_PRINT && !strcmp(directory,".") && strstr(extensions,"pdf"));
  choice(document,context);
}
static pid_t start_fixture(const char *path,char *const args[],int input,int *output) {
  assert(!strcmp(path,"/opt/agenticos/agenticos"));
  int fds[2];
  assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,fds));
  pid_t pid=fork();
  assert(pid>=0);
  if (!pid) {
    close(fds[0]);
    if (dup2(input<0 ? fds[1] : input,STDIN_FILENO)<0 || dup2(fds[1],STDOUT_FILENO)<0) _exit(126);
    execv(binary,args);
    _exit(127);
  }
  close(fds[1]);
  *output=fds[0];
  return pid;
}
pid_t desktop_start_helper(const char *path,char *const args[],int *output,bool merge_errors) {
  assert(!merge_errors);
  return start_fixture(path,args,-1,output);
}
pid_t desktop_start_file_input(const char *path,char *const args[],int input,int *output) {
  assert(input>=0 && !strcmp(args[2],"--submit-draft"));
  return start_fixture(path,args,input,output);
}

static void finish(void) {
  while (view.child>0) {
    struct pollfd pe={print_view_fd(),POLLIN,0};
    int n=poll(&pe,1,20);
    assert(n>=0 || errno==EINTR);
    print_view_poll();
  }
  if (view.page==HISTORY) assert(!view.history_status && view.history);
  else assert(!view.status && view.snapshot);
  print_view_draw(W,H);
}
static void start_action(void) {
  print_view_tap(action_button(W).x+20,PRINT_TOOLS_Y+12,W,H);
  assert(view.confirm && !view.confirm_ok && !view.child);
  print_view_draw(W,H);
}

int main(int argc,char **argv) {
  assert(argc==3);
  alarm(20);
  binary=argv[1];
  document=argv[2];
  assert(print_view_path_supported("sample.PDF") && !print_view_path_supported("sample.pdf.exe"));
  assert(!print_view_open_path("relative.pdf"));
  locked=true;
  assert(!print_view_open_path(document));
  locked=false;
  assert(print_view_open_path(document) && !strcmp(view.path,document) && view.draft<0);
  print_view_draw(W,H);
  assert(activity==1);
  finish();
  assert(selected(PRINTERS)->preferred && !strcmp(selected(PRINTERS)->name,"QA-One"));
  assert(view.snapshot->count[JOBS]==0 && !view.history);
  print_view_tap(choose_icon().x+12,PRINT_TOOLS_Y+12,W,H);
  assert(!strcmp(view.path,document));

  start_action();
  assert(!print_view_open_path("/tmp/alternate.pdf") && !strcmp(view.path,document));
  assert(print_view_key(KEY_ENTER,true,false) && !view.confirm && !view.child);
  start_action();
  assert(print_view_key(KEY_TAB,true,false) && view.confirm_ok);
  assert(print_view_key(KEY_ENTER,true,false) && view.child>0);
  finish();
  assert(view.result==T_print_sent && view.page==JOBS && view.snapshot->count[JOBS]==1);
  assert(!strcmp(view.job,selected(JOBS)->name));

  start_action();
  print_view_tap(W/2+80,H/2+50,W,H);
  finish();
  assert(view.result==T_print_cancelled && view.snapshot->count[JOBS]==0);
  assert(!view.history);
  char cancelled[sizeof view.job];
  strcpy(cancelled,view.job);
  assert(print_view_key(KEY_F6,true,false) && view.page==HISTORY && view.work==READ_HISTORY && view.child>0);
  finish();
  assert(view.history->count==1 && !strcmp(view.history->rows[0].name,cancelled));
  assert(view.history->rows[0].outcome==4 && view.history->rows[0].completed_at);
  assert(!action_enabled());
  assert(view.history->counts[CANCELLED_JOBS]==1);
  assert(print_view_key(KEY_TAB,true,false) && view.focus==FILTER);
  assert(print_view_key(KEY_RIGHT,true,false) && !total());
  print_view_draw(W,H);
  struct ControlRect slot=control_segment(filter_bar(W),CANCELLED_JOBS,GROUP_COUNT);
  print_view_tap(slot.x+5,slot.y+5,W,H);
  assert(total()==1 && !strcmp(history_row(0)->name,cancelled));
  assert(print_view_key(KEY_F5,true,false));
  finish();
  assert(view.group==CANCELLED_JOBS && total()==1 && !strcmp(history_row(0)->name,cancelled));
  print_view_tap(action_button(W).x+20,PRINT_TOOLS_Y+12,W,H);
  assert(!view.confirm && !view.child);
  assert(print_view_key(KEY_F6,true,true) && view.page==JOBS);
  finish();

  char draft[]="Print only the unsaved draft\n";
  assert(print_view_open_text("待列印的草稿",draft,sizeof draft-1));
  assert(!*view.path && !strcmp(document_label(),"待列印的草稿"));
  int staged=view.draft;
  assert(staged>=0 && write(staged,"x",1)==-1 && errno==EPERM);
  draft[0]='X';
  start_action();
  assert(print_view_key(KEY_ENTER,true,false) && view.draft==staged && !view.child);
  start_action();
  assert(print_view_key(KEY_TAB,true,false) && print_view_key(KEY_ENTER,true,false));
  finish();
  assert(view.result==T_print_sent && view.snapshot->count[JOBS]==1 && view.draft<0);
  strcpy(cancelled,view.job);
  start_action();
  print_view_tap(W/2+80,H/2+50,W,H);
  struct ControlRect history_tab=tab(HISTORY,W);
  print_view_tap(history_tab.x+10,history_tab.y+10,W,H);
  assert(view.page==HISTORY);
  finish();
  assert(view.result==T_print_cancelled && view.history->count==2);
  assert(!strcmp(view.history->rows[0].name,cancelled) && view.history->rows[0].outcome==4);
  assert(print_view_key(KEY_F6,true,true) && view.page==JOBS);
  finish();
  assert(view.snapshot->count[JOBS]==0);
  assert(print_view_open_text("待取消的草稿","draft",5));
  staged=view.draft;
  window_close(WIN_PRINT);
  assert(!view.snapshot && !view.history && !*view.path && view.draft<0 && fcntl(staged,F_GETFD)==-1 && errno==EBADF);
  puts("文件預選、列印確認、記憶體草稿送印、取消與紀錄通過。");
  return 0;
}
