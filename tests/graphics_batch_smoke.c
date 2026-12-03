/* 以實際共享頁、工作程序與 Vulkan 驗證批次輸出及提交時間。 */
#undef NDEBUG
#include "../linux/graphics/client.c"
#include <assert.h>
#include <time.h>

enum { W = 960, H = 600, FRAMES = 32 };
static uint32_t source[W * H], layer[W * H], full[4 * W * H];

static void open_worker(const char *path) {
  int memory = memfd_create("agenticos-frame-batch-test", MFD_CLOEXEC);
  assert(memory >= 0);
  capacity = (size_t)6 * W * H * sizeof(uint32_t);
  assert(!ftruncate(memory, capacity));
  shared = mmap(NULL, capacity, PROT_READ | PROT_WRITE, MAP_SHARED, memory, 0);
  assert(shared != MAP_FAILED && attach(path, memory));
  tmpfs_transfer = memory;
  printf("Vulkan %s，批次支援 %u\n", graphics_device(), supports_batch);
}

static struct FrameSpec spec(unsigned rotation, bool double_scale, unsigned variant) {
  bool quarter = rotation == 90 || rotation == 270;
  unsigned pw = quarter ? H : W, ph = quarter ? W : H;
  unsigned dw = double_scale ? pw * 2 : pw + 23;
  unsigned dh = double_scale ? ph * 2 : ph - 11;
  struct PixelFormat format = variant == 2 ? (struct PixelFormat){181, 86, 5, 0}
                                         : (struct PixelFormat){264, 136, 8, 392};
  return (struct FrameSpec){.sw = W, .sh = H, .dw = dw, .dh = dh,
                            .rotation = rotation, .format = format,
                            .bar_height = 28, .layer_pixels = variant ? W * H : 0,
                            .layer_rgba = variant == 2, .w = dw, .h = dh};
}

static struct DamageRegions regions(const struct FrameSpec *frame, unsigned count) {
  const struct Region in[] = {{8, 4, 37, 13}, {W - 71, H - 41, 43, 25},
                              {W / 2, H / 2, 35, 23}, {2, H - 38, 29, 33}};
  struct DamageRegions r = {.count = count};
  for (unsigned i = 0; i < count; ++i)
    r.areas[i] = graphics_project(frame, in[i].x, in[i].y,
                                   in[i].x + in[i].w, in[i].y + in[i].h);
  return r;
}

static void fill(void) {
  for (unsigned i = 0; i < W * H; ++i) {
    unsigned y = i / W, x = i % W;
    uint32_t rgb = (i * 8831u) & 0xffffff;
    source[i] = y < 28 ? 0x80203041u : (x % 13 == 0 ? rgb : 0xfe000000u | i);
    layer[i] = i * 6361u;
  }
}

static void compare(const struct FrameSpec *frame, const struct DamageRegions *r, bool batch) {
  const uint32_t *ref = graphics_frame(frame, source, layer, false);
  assert(ref);
  memcpy(full, ref, (size_t)frame->dw * frame->dh * sizeof *ref);
  graphics_release_transfer();
  const uint32_t *result[GFX_DAMAGE_MAX_REGIONS];
  assert(graphics_frame_batch(frame, r, source, layer, result) == batch);
  struct FrameSpec tile = *frame;
  for (unsigned i = 0; i < r->count; ++i) {
    struct Region area = r->areas[i];
    tile.x = area.x; tile.y = area.y; tile.w = area.w; tile.h = area.h;
    const uint32_t *pixels = batch ? result[i] : graphics_frame(&tile, source, layer, false);
    assert(pixels);
    for (unsigned y = 0; y < area.h; ++y)
      assert(!memcmp(pixels + y * area.w, full + (area.y + y) * frame->dw + area.x,
                     area.w * sizeof *pixels));
  }
}

static uint64_t ns(void) {
  struct timespec time;
  assert(!clock_gettime(CLOCK_MONOTONIC, &time));
  return (uint64_t)time.tv_sec * 1000000000 + time.tv_nsec;
}

static void benchmark(struct FrameSpec frame, const struct DamageRegions *r, bool batch) {
  uint64_t start = ns();
  unsigned checksum = 0;
  for (unsigned n = 0; n < FRAMES; ++n) {
    const uint32_t *result[GFX_DAMAGE_MAX_REGIONS];
    if (batch) assert(graphics_frame_batch(&frame, r, source, layer, result));
    for (unsigned i = 0; i < r->count; ++i) {
      struct Region area = r->areas[i];
      frame.x = area.x; frame.y = area.y; frame.w = area.w; frame.h = area.h;
      const uint32_t *pixels = batch ? result[i] : graphics_frame(&frame, source, layer, false);
      assert(pixels);
      checksum ^= pixels[n % (area.w * area.h)];
    }
  }
  printf("%u 區塊 %s %.3f 微秒/幀，校驗碼 %x\n", r->count,
         batch ? "batch" : "single", (ns() - start) / (1000.0 * FRAMES), checksum);
}

int main(int argc, char **argv) {
  assert(argc == 2 || (argc == 3 && !strcmp(argv[2], "--legacy")));
  bool batch = argc == 2;
  open_worker(argv[1]);
  assert(graphics_supports_tiles() && supports_batch == batch);
  fill();
  unsigned cases = 0;
  for (unsigned rotation = 0; rotation < 360; rotation += 90) {
    for (unsigned variant = 0; variant < 3; ++variant) {
      for (unsigned scale = 0; scale < 2; ++scale) {
        struct FrameSpec frame = spec(rotation, scale, variant);
        if (!scale && variant == 2)
          frame.orb = (struct OrbSpec){.cx = 480, .cy = 300, .span = 160,
                                     .tick = 170, .left = 0x20bedd, .middle = 0x9933ad, .right = 0x50ae68};
        if (frame.orb.span) source[300 * W + 480] = GFX_ORB_PIXEL;
        struct DamageRegions update = regions(&frame, variant + 2);
        compare(&frame, &update, batch);
        if (frame.orb.span) fill();
        ++cases;
      }
    }
  }
  printf("%u 組旋轉、縮放、狀態列及圖層的更新和全幅逐像素一致。\n", cases);
  if (batch) {
    struct FrameSpec frame = spec(90, true, 1);
    struct DamageRegions update = regions(&frame, 4);
    struct BatchLayout layout;
    assert(graphics_batch_layout(&frame, update.areas, update.count, &layout));
    for (unsigned i = 0; i < update.count; i++)
      assert(!(layout.tiles[i].input_offset % GFX_BATCH_ALIGNMENT) &&
             !(layout.tiles[i].output_offset % GFX_BATCH_ALIGNMENT));
    update.areas[0].x = frame.dw;
    const uint32_t *invalid[GFX_DAMAGE_MAX_REGIONS];
    assert(!graphics_frame_batch(&frame, &update, source, layer, invalid));
    update.areas[0] = (struct Region){0, 0, frame.dw, frame.dh};
    assert(!graphics_frame_batch(&frame, &update, source, layer, invalid));
    update = regions(&frame, 4);
    compare(&frame, &update, true);
    for (unsigned count = 2; count <= 4; count += 2) {
      update = regions(&frame, count);
      for (unsigned r = 0; r < 6; r++) {
        benchmark(frame, &update, r % 2 == 1);
        benchmark(frame, &update, r % 2 == 0);
      }
    }
  }
  graphics_stop();
}
