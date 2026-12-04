#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

static int fail_alloc;
static void *test_malloc(size_t size) { return fail_alloc ? NULL : malloc(size); }
static void *test_calloc(size_t count, size_t size) { return fail_alloc ? NULL : calloc(count, size); }

#define malloc test_malloc
#define calloc test_calloc
#include "../linux/icons.c"
#undef malloc
#undef calloc

#ifdef ICON_REFERENCE
void icon_reference(enum Icon, int, int, int, uint32_t, int);
#endif

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "line %d: %s\n", __LINE__, #expr); exit(1); } } while (0)
enum { EDGE = 100 };
static struct { int x, y; uint64_t mask; } pixels[EDGE * EDGE];
static unsigned length, cursor, cases;
static int comparing;
static uint32_t ink;

void linux_coverage(int x, int y, unsigned color, uint64_t mask) {
  CHECK(color == ink && mask && cursor < EDGE * EDGE);
  if (comparing) {
    CHECK(cursor < length && pixels[cursor].mask == mask);
    CHECK(pixels[cursor].x == x && pixels[cursor].y == y);
  } else {
    pixels[cursor].x = x;
    pixels[cursor].y = y;
    pixels[cursor].mask = mask;
  }
  cursor++;
}

static void match(enum Icon id, int size, int value) {
  int x = (int)(cases % 13) - 6, y = (int)(cases % 17) - 8;
  ink = 0x4281b3u ^ (cases * 59u);
  cursor = 0;
  comparing = 0;
#ifdef ICON_REFERENCE
  icon_reference(id, x, y, size, ink, value);
#else
  int pitch = size + 4;
  static uint64_t dense[EDGE * EDGE];
  CHECK(pitch <= EDGE);
  memset(dense, 0, (size_t)pitch * pitch * sizeof *dense);
  raster((Pen){x,y,size,ink,dense,pitch}, id, icon_level(id, value));
  draw_dense(dense, pitch, x, y, ink);
#endif
  length = cursor;
  cursor = 0;
  comparing = 1;
  linux_icon(id, x, y, size, ink, value);
  CHECK(cursor == length);
  cases++;
}

static void reset_cache(void) {
  for (unsigned i = 0; i < CACHE_COUNT; i++) free(masks[i].samples);
  memset(masks, 0, sizeof masks);
  replace_mask = 0;
}

int main(void) {
  for (int size = 1; size <= 42; size++) {
    for (int id = IC_CHAT; id <= IC_LANG_KO; id++) {
      match(id, size, 0);
      match(id, size, 100);
    }
  }
  const int sizes[] = {1, 12, 22, 27, 40, 41, 64, 96};
  for (unsigned s = 0; s < sizeof sizes / sizeof sizes[0]; s++) {
    int size = sizes[s];
    for (int v = -1; v <= 101; v++) {
      match(IC_BATTERY, size, v);
      match(IC_VOLUME, size, v);
    }
    for (int v = -2; v <= 5; v++) {
      match(IC_WIFI, size, v);
      match(IC_CABLE, size, v);
      match(IC_BLUETOOTH, size, v);
    }
    match(IC_BATTERY, size, 700);
  }
  reset_cache();
  for (int v = 0; v <= 100; v++) {
    match(IC_BATTERY, 22, v);
    match(IC_VOLUME, 22, v);
    match(IC_CHAT, 22, v);
  }
  CHECK(replace_mask == 14 + 4 + 1);
  fail_alloc = 1;
  match(IC_KEYBOARD, 39, 0);
  CHECK(replace_mask == 19);
  match(IC_CHAT, 22, 17);
  cursor = 0;
  linux_icon(IC_CHAT, 0, 0, 41, ink, 0);
  linux_icon(IC_BATTERY, 0, 0, 4097, ink, INT_MAX);
  linux_icon(IC_BATTERY, 0, 0, 0, ink, INT_MIN);
  CHECK(!cursor);
  fail_alloc = 0;
  match(IC_KEYBOARD, 39, 0);
  CHECK(replace_mask == 20);
  reset_cache();
  printf("ICON_CACHE_PASS cases=%u geometry=14+4+1 small_alloc_failure=drawn large_alloc_failure=skipped\n", cases);
  return 0;
}
