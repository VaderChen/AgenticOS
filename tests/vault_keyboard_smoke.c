/* 由桌面按鍵進入實際金庫流程。測試帳號的家目錄由容器提供。 */
#undef NDEBUG
#include "../linux/apps/vault-view.c"
#include "../linux/ui/font.h"
#include <assert.h>
#include <poll.h>

enum { WIDTH=960, HEIGHT=600 };
static uint32_t pixels[WIDTH*HEIGHT], composited[WIDTH*HEIGHT];
void occlusion_begin(uint32_t *,int,int);
void occlusion_draw_scene(void);
void occlusion_finish(uint32_t *);

static void key(unsigned code) {
  on_key(code,true);
  on_key(code,false);
}
static void reverse_tab(void) {
  on_key(KEY_LEFT_SHIFT,true);
  key(KEY_TAB);
  on_key(KEY_LEFT_SHIFT,false);
}
static void paste(const char *text) {
  clipboard_copy(text);
  on_key(KEY_LEFT_CTRL,true);
  key(KEY_PASTE);
  on_key(KEY_LEFT_CTRL,false);
  clipboard_clear();
}
static void wait_for(enum Mode expected,enum Field expected_field) {
  uint64_t deadline = hal.millis()+12000;
  while (mode == WAITING && hal.millis() < deadline) {
    struct pollfd p = {vault_view_fd(),POLLIN,0};
    poll(&p,1,20);
    vault_view_poll();
  }
  if (mode != expected) fprintf(stderr,"金庫頁面 %d，預期 %d，狀態 %u\n",mode,expected,status);
  assert(mode == expected);
  if (expected == INPUT || expected == CHOICE || expected == CONFIRM || expected == DETAIL)
    assert(field == expected_field);
}
static void submit_text(enum Field expected,const char *text) {
  wait_for(INPUT,expected);
  paste(text);
  assert(!strcmp(entry,text));
  key(KEY_ENTER);
}
static void begin_entry(const char *name) {
  assert(mode == LIST);
  if (focused_control == FOCUS_ENTRIES) key(KEY_TAB);
  assert(focused_control == FOCUS_ADD);
  key(KEY_SPACE);
  submit_text(ALIAS,name);
  wait_for(CHOICE,KIND);
}
static void render(const char *path) {
  occlusion_begin(pixels,WIDTH,HEIGHT);
  occlusion_draw_scene();
  occlusion_finish(composited);
  if (!path) return;
  FILE *file = fopen(path,"wb");
  assert(file);
  fprintf(file,"P6\n%d %d\n255\n",WIDTH,HEIGHT);
  for (size_t i = 0; i < WIDTH*HEIGHT; ++i) {
    assert(fputc(composited[i]>>16&255,file) != EOF);
    assert(fputc(composited[i]>>8&255,file) != EOF);
    assert(fputc(composited[i]&255,file) != EOF);
  }
  assert(!fclose(file));
}
static void check_focus_ring(void) {
  render(getenv("AOS_VAULT_FOCUS_SCREENSHOT"));
  const struct Window *window = window_get(WIN_VAULT);
  struct ControlRect row = list_view_row(entry_list(window->w-4,window->h-40),active_row);
  size_t pixel = (size_t)(window->y+36+LINUX_STATUS_HEIGHT+row.y-1)*WIDTH+
                 window->x+2+row.x+row.w/2;
  unsigned outline = composited[pixel];
  key(KEY_TAB);
  render(NULL);
  assert(composited[pixel] != outline);
  reverse_tab();
  assert(focused_control == FOCUS_ENTRIES);
}
static void check_real_vault(void) {
  static const char phrase[] = "only a disposable test passphrase";
  window_open(WIN_VAULT);
  vault_view_open(NULL);
  wait_for(INPUT,NEW_PHRASE);
  paste(phrase);
  clipboard_copy("剪貼簿測試");
  on_key(KEY_LEFT_CTRL,true);
  key(KEY_COPY);
  on_key(KEY_LEFT_CTRL,false);
  char copied[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(copied) && !strcmp(copied,"剪貼簿測試"));
  clipboard_clear();
  key(KEY_TAB);
  assert(!vault_view_editing() && focused_control == FOCUS_BACK);
  reverse_tab();
  assert(vault_view_editing());
  key(KEY_ENTER);
  submit_text(REPEAT_PHRASE,phrase);
  wait_for(LIST,0);
  assert(!count);

  begin_entry("Lab-IP");
  key(KEY_END);
  assert(active_choice == 3);
  key(KEY_HOME);
  key(KEY_DOWN);
  assert(active_choice == 1);
  key(KEY_SPACE);
  submit_text(IP,"192.0.2.7");
  wait_for(LIST,0);
  assert(count == 1 && !focusable(FOCUS_ADD+VAULT_AUTHORIZE));

  key(KEY_TAB);
  key(KEY_TAB);
  key(KEY_TAB);
  assert(focused_control == FOCUS_ADD+VAULT_EDIT);
  key(KEY_ENTER);
  wait_for(CONFIRM,REPLACE);
  key(KEY_TAB);
  key(KEY_ENTER);
  wait_for(CHOICE,KIND);
  key(KEY_DOWN);
  key(KEY_ENTER);
  submit_text(IP,"192.0.2.8");
  wait_for(LIST,0);
  assert(count == 1);

  begin_entry("Lab-HTTPS");
  key(KEY_ENTER);
  submit_text(URL,"https://example.test");
  wait_for(CHOICE,HTTPS_AUTH);
  key(KEY_ENTER);
  wait_for(LIST,0);
  assert(count == 2 && !strcmp(rows[active_row].name,"Lab-IP"));
  check_focus_ring();
  key(KEY_ENTER);
  wait_for(DETAIL,DETAILS);
  assert(!strcmp(target.name,"Lab-IP") && !strcmp(endpoint,"192.0.2.8"));
  key(KEY_SPACE);
  wait_for(LIST,0);
  assert(!strcmp(rows[active_row].name,"Lab-IP"));

  key(KEY_HOME);
  assert(!strcmp(rows[active_row].name,"Lab-HTTPS"));
  reverse_tab();
  assert(focused_control == FOCUS_ADD+VAULT_AUTHORIZE);
  on_key(KEY_ENTER,true);
  wait_for(CONFIRM,GRANT);
  on_key(KEY_ENTER,true);
  assert(mode == CONFIRM && focused_control == FOCUS_BACK);
  on_key(KEY_ENTER,false);
  key(KEY_ENTER);
  wait_for(LIST,0);
  key(KEY_END);
  reverse_tab();
  assert(focused_control == FOCUS_ADD+VAULT_REMOVE);
  key(KEY_ENTER);
  wait_for(CONFIRM,DELETE);
  assert(focused_control == FOCUS_BACK);
  key(KEY_SPACE);
  wait_for(LIST,0);
  assert(count == 2);
  reverse_tab();
  key(KEY_ENTER);
  wait_for(CONFIRM,DELETE);
  key(KEY_TAB);
  assert(focused_control == FOCUS_SUBMIT);
  key(KEY_SPACE);
  wait_for(LIST,0);
  assert(count == 1 && !strcmp(rows[active_row].name,"Lab-HTTPS"));

  reverse_tab();
  key(KEY_SPACE);
  wait_for(CONFIRM,GRANT);
  key(KEY_TAB);
  key(KEY_ENTER);
  wait_for(LEASE,0);
  assert(focused_control == FOCUS_REOPEN);
  key(KEY_SPACE);
  wait_for(INPUT,UNLOCK);
  key(KEY_ESCAPE);
  wait_for(DONE,0);
  key(KEY_ESCAPE);
  assert(!window_get(WIN_VAULT)->open);
}
static void expect_request(int peer,const char *wanted) {
  char bytes[128];
  ssize_t got = recv(peer,bytes,sizeof bytes,MSG_DONTWAIT);
  assert(got == (ssize_t)strlen(wanted) && !memcmp(bytes,wanted,(size_t)got));
}
static void simulate_page(int peer,const char *page) {
  size_t length = strlen(page);
  assert(write(peer,page,length) == (ssize_t)length);
  vault_view_poll();
  assert(mode == LIST && active_row == 0);
}
static void check_paging(void) {
  int pair[2];
  assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
  window_open(WIN_VAULT);
  socket_fd = pair[0];
  simulate_page(pair[1],"M\nL\tFirst\tip\nV\t0\t1\n");
  key(KEY_PAGEUP);
  assert(mode == LIST);
  reverse_tab();
  assert(focused_control == FOCUS_NEXT);
  key(KEY_SPACE);
  expect_request(pair[1],"=next\n");
  simulate_page(pair[1],"M\nL\tLast\thttps\nV\t1\t0\n");
  key(KEY_PAGEUP);
  expect_request(pair[1],"=prev\n");
  close(pair[1]);
  window_close(WIN_VAULT);
}
int main(int argc,char **argv) {
  assert(argc == 2 && linux_font_load(argv[1]) >= 2);
  occlusion_begin(pixels,WIDTH,HEIGHT);
  windows_size(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  desktop_set_language(1);
  render(NULL);
  check_real_vault();
  check_paging();
  puts("憑證金庫的鍵盤焦點、保密輸入、新增、編輯、檢視、分頁、取消、刪除及授權全部通過。");
  return 0;
}
