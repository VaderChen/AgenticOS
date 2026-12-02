#define _POSIX_C_SOURCE 200809L
#define AGENTICOS_LINUX
#include "../linux/installer/view.c"
#undef NDEBUG
#include <assert.h>
void desktop_invalidate(void) {}
void linux_open_panel(enum WinId id) { (void)id; }
void desktop_set_language(unsigned lang) { (void)lang; }
unsigned desktop_locale(void) { return 0; }

int main(void) {
  const int w=760,h=530;
  strcpy(status,"ready");
  count=1;
  strcpy(disks[0],"/dev/vda  16 GiB  #1");
  assert(!tools && !disk_page && !confirm);
  install_view_tap(w-50,h-32,w,h);
  assert(disk_page && !tools && !confirm);
  install_view_key(KEY_ENTER,true);
  assert(confirm);
  install_view_key(KEY_ESCAPE,true);
  install_view_tap(60,h-80,w,h);
  assert(!disk_page && !confirm);
  install_view_tap(70,175,w,h);
  assert(tools);
  install_view_key(KEY_SPACE,true);
  assert(!tools);
  install_view_key(KEY_SPACE,true);
  install_view_key(KEY_ENTER,true);
  assert(disk_page && tools && !confirm);
  install_view_tap(w-50,h-32,w,h);
  assert(confirm);
  install_view_key(KEY_ESCAPE,true);
  install_view_key(KEY_ESCAPE,true);
  assert(!disk_page && tools);
  puts("開發工具預設略過、觸控與鍵盤選取、返回修改、磁碟確認皆通過");
}
