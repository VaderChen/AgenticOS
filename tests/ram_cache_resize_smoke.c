#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include "../linux/monitor/ram-cache.h"

// 僅用於隔離掛載命名空間，測試目錄由 ram_cache_resize_smoke.sh 建立。
int main(void) {
  if (access(RAM_CACHE_DIR "/.isolated-resize-test",F_OK)) return 2;
  assert(ram_usage().limit==64);
  assert(ram_save(63)==RAM_FAILED && ram_save(257)==RAM_FAILED);
  assert(ram_save(256)==RAM_SAVED && ram_usage().limit==256);
  assert(ram_save(97)==RAM_SAVED && ram_usage().limit==97);
  assert(!access(RAM_CACHE_DIR "/.isolated-resize-test",F_OK));
  assert(ram_save(64)==RAM_SAVED && ram_usage().limit==64);
  assert(ram_save(128)==RAM_SAVED && ram_usage().limit==128);
  puts("上限、下限、微調與保留既有檔案通過");
}
