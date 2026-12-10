/* 用頁面模型檢查工作範圍跨越多個統計週期時，繪圖迴圈送給核心的實際回收指令。 */
#define _GNU_SOURCE
#undef NDEBUG
#include <assert.h>
#include <sys/mman.h>
#include <unistd.h>
static int test_madvise(void *, size_t, int);
static int test_pagesize(void);
#define madvise test_madvise
#define getpagesize test_pagesize
#include "../linux/graphics/client.c"
#undef madvise
#undef getpagesize

enum { MIB = 1024 * 1024, CAPACITY = 96 * MIB };
static unsigned page_size, per_tick, failures;
static size_t protected_end;
static unsigned char pages[CAPACITY / 4096];

static int test_pagesize(void) { return (int)page_size; }
static int test_madvise(void *address, size_t length, int advice) {
  size_t offset = (uint8_t *)address - shared;
  assert(advice == MADV_REMOVE && ++per_tick == 1 && length <= MIB);
  assert(offset % page_size == 0 && length % page_size == 0);
  assert(offset >= protected_end && offset + length <= CAPACITY);
  if (failures) {
    failures--;
    errno = EAGAIN;
    return -1;
  }
  memset(pages + offset / page_size, 0, length / page_size);
  return 0;
}

static void submit_region(size_t input) {
  struct GraphicsRequest request = {.op = GFX_COMPOSE, .frame = {.w = 4096, .h = 2048}};
  protected_end = input + 32 * MIB;
  memset(pages, 1, (protected_end + page_size - 1) / page_size);
  record_transfer(&request, input, 0);
  transfer_used = true;
  transfer_deadline = 0;
}

static void check(unsigned page, bool fail_first) {
  page_size = page;
  failures = fail_first;
  /* 第一張使用 96 MiB。下一工作集約 32 MiB，最後一頁只含少量輸出。 */
  tmpfs_transfer = 0;
  shared = mmap(NULL, CAPACITY, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  assert(shared != MAP_FAILED);
  capacity = CAPACITY;
  submit_region(64 * MIB);
  for (unsigned tick = 0; tick < 160; tick++) {
    /* 多個局部更新共用一次主迴圈，遠超過一個 60 次請求的統計週期。 */
    for (unsigned i = 0; i < 4; i++) submit_region(48);
    per_tick = 0;
    graphics_idle(20000 + tick * 32);
  }
  assert(!failures && !keep.end);
  for (size_t i = 0; i < CAPACITY / page_size; i++)
    assert(pages[i] == (i * page_size < protected_end));
  tmpfs_transfer = -1;
  graphics_stop();
  printf("%u KiB 頁面，首次回收%s，96 MiB 轉為 32 MiB 加一頁通過。\n",
         page / 1024, fail_first ? "暫時失敗" : "成功");
}

int main(void) {
  check(4096, false);
  check(65536, false);
  check(4096, true);
  check(65536, true);
  struct GraphicsRequest request = {.op = GFX_UI_TILE, .frame = {.w = 321, .h = 205}};
  tmpfs_transfer = 0;
  for (unsigned bytes = 2; bytes <= 3; ++bytes) {
    request.frame.layer_rgba = bytes << GFX_OUTPUT_PACK_SHIFT;
    retained = (struct ByteRange){0};
    record_transfer(&request, 4096, 0);
    assert(retained.end == 4096 + 321 * 205 * bytes);
    size_t rejected = retained.end + 4096;
    struct GraphicsTransfer before = graphics_transfer_totals();
    record_transfer(&request, 4096, rejected);
    assert(retained.end == rejected);
    struct GraphicsTransfer after = graphics_transfer_totals();
    assert(after.requests - before.requests == 1);
    assert(after.input_bytes - before.input_bytes == 4096);
    assert(after.output_bytes - before.output_bytes == 321 * 205 * bytes);
  }
}
