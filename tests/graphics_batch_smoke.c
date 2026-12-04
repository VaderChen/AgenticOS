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
  struct GraphicsReply reply;
  /* 正式啟動流程在派送工作程序前會先預留回收槽。 */
  next_worker = 1;
  assert(shared != MAP_FAILED && launch_worker(path, memory) &&
         receive(&reply, sizeof reply, STARTUP_TIMEOUT_MS) && accept_worker(&reply));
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

static unsigned draw(struct FrameSpec frame, struct DamageRegions regions, bool batch,
                     const uint32_t *reference, unsigned sample, unsigned *checksum) {
  const uint32_t *result[GFX_DAMAGE_MAX_REGIONS];
  unsigned batched = batch ? graphics_frame_batch(&frame, regions.areas, regions.count,
                                                  source, layer, result) : 0;
  unsigned requests = batched != 0;
  for (unsigned i = 0; i < regions.count; ++i) {
    struct Region area = regions.areas[i];
    frame.x = area.x; frame.y = area.y; frame.w = area.w; frame.h = area.h;
    const uint32_t *pixels;
    if (i < batched) pixels = result[i];
    else {
      pixels = graphics_frame(&frame, source, layer, false);
      ++requests;
    }
    assert(pixels);
    if (reference)
      for (unsigned y = 0; y < area.h; ++y)
        assert(!memcmp(pixels + y * area.w, reference + (area.y + y) * frame.dw + area.x,
                       area.w * sizeof *pixels));
    *checksum ^= pixels[sample % (area.w * area.h)];
  }
  return requests;
}

static void compare(const struct FrameSpec *frame, const struct DamageRegions *r, unsigned expected) {
  const uint32_t *ref = graphics_frame(frame, source, layer, false);
  assert(ref);
  memcpy(full, ref, (size_t)frame->dw * frame->dh * sizeof *ref);
  graphics_release_transfer();
  unsigned checksum = 0;
  assert(draw(*frame, *r, true, full, 0, &checksum) == expected);
}

static uint64_t ns(void) {
  struct timespec time;
  assert(!clock_gettime(CLOCK_MONOTONIC, &time));
  return (uint64_t)time.tv_sec * 1000000000 + time.tv_nsec;
}

static void benchmark(struct FrameSpec frame, const struct DamageRegions *r, bool batch,
                      unsigned expected, const char *label) {
  uint64_t start = ns();
  unsigned checksum = 0;
  for (unsigned n = 0; n < FRAMES; ++n)
    assert(draw(frame, *r, batch, NULL, n, &checksum) == (batch ? expected : r->count));
  double elapsed = (ns() - start) / (1000.0 * FRAMES);
  if (label) printf("%s ", label);
  printf("%u 區塊 %s %.3f 微秒/幀，校驗碼 %x\n", r->count,
         batch ? "batch" : "single", elapsed, checksum);
}

static void mixed(const struct FrameSpec *frame, const struct Region logical[], const char *label,
                  unsigned expected) {
  struct DamageRegions update = {.count = 4};
  for (unsigned i = 0; i < update.count; ++i) {
    struct Region a = logical[i];
    update.areas[i] = graphics_project(frame, a.x, a.y, a.x + a.w, a.y + a.h);
  }
  struct BatchLayout layout;
  assert(!graphics_batch_layout(frame, update.areas, update.count, &layout));
  compare(frame, &update, expected ? update.count - expected + 1 : update.count);
  struct DamageRegions first = update;
  const uint32_t *pixels[GFX_DAMAGE_MAX_REGIONS];
  assert(graphics_frame_batch(frame, first.areas, first.count, source, layer, pixels) == expected);
  if (!expected) {
    assert(!memcmp(first.areas, update.areas, sizeof update.areas));
    return;
  }
  assert(graphics_batch_layout(frame, first.areas, expected, &layout));
  assert(first.areas[expected].w == update.areas[1].w && first.areas[expected].h == update.areas[1].h);
  for (unsigned r = 0; r < 7; ++r) {
    benchmark(*frame, &update, r % 2 == 1, 2, label);
    benchmark(*frame, &update, r % 2 == 0, 2, label);
  }
}

static void check_contiguous_transfer(void) {
  for (unsigned rotation = 0; rotation < 360; rotation += 90) {
    struct FrameSpec f = spec(rotation, true, 0);
    const uint32_t *p = graphics_frame(&f, source, NULL, false);
    assert(p);
    memcpy(full, p, (size_t)f.dw * f.dh * sizeof *p);
    const unsigned tops[] = {9, H / 5, H / 10, H / 5};
    const unsigned bottoms[] = {H * 3 / 5, H, H * 9 / 10, H * 4 / 5};
    for (unsigned i = 0; i < sizeof tops / sizeof *tops; ++i) {
      unsigned left = i == 3 ? 20 : 0;
      struct Region panel = graphics_project(&f, left, tops[i], W - left, bottoms[i]);
      f.x = panel.x; f.y = panel.y; f.w = panel.w; f.h = panel.h;
      struct Region tile = graphics_source_tile(&f);
      assert(tile.w * tile.h > W * H / 2);
      size_t expected = (i == 0 ? tile.w * tile.h : W * H) * sizeof *p;
      p = graphics_frame(&f, source, NULL, false);
      assert((const void *)p == shared + expected);
      for (unsigned y = 0; y < f.h; ++y)
        assert(!memcmp(p + (size_t)y * f.w, full + (size_t)(f.y + y) * f.dw + f.x,
                       f.w * sizeof *p));
    }
  }
  puts("四個旋轉的全寬區塊與回退路徑通過畫素及傳輸量核對。");
}

int main(int argc, char **argv) {
  assert(argc == 2 || (argc == 3 && !strcmp(argv[2], "--legacy")));
  bool batch = argc == 2;
  open_worker(argv[1]);
  assert(graphics_supports_tiles() && supports_batch == batch);
  fill();
  check_contiguous_transfer();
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
        compare(&frame, &update, batch ? 1 : update.count);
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
    struct DamageRegions original = update;
    assert(!graphics_frame_batch(&frame, update.areas, update.count, source, layer, invalid));
    assert(!memcmp(update.areas, original.areas, sizeof original.areas));
    update = regions(&frame, 4);
    compare(&frame, &update, 1);
    for (unsigned count = 2; count <= 4; count += 2) {
      update = regions(&frame, count);
      for (unsigned r = 0; r < 6; r++) {
        benchmark(frame, &update, r % 2 == 1, 1, NULL);
        benchmark(frame, &update, r % 2 == 0, 1, NULL);
      }
    }
    const struct Region oversized[] = {{8, 4, 37, 13}, {210, 100, 214, 84},
                                       {W - 71, H - 41, 43, 25}, {2, H - 38, 29, 33}};
    mixed(&frame, oversized, "大型區域加小區域（旋轉及圖層）", 3);
    const struct Region medium[] = {{20, 72, 64, 52}, {180, 86, 84, 64},
                                    {430, 275, 84, 64}, {660, 380, 128, 64}};
    mixed(&frame, medium, NULL, 0);
    struct FrameSpec landscape = spec(0, false, 0);
    landscape.w = landscape.dw = W;
    landscape.h = landscape.dh = H;
    const struct Region landscape_mixed[] = {{8, 4, 37, 13}, {210, 100, 250, 140},
                                             {W - 71, H - 41, 43, 25}, {2, H - 38, 29, 33}};
    mixed(&landscape, landscape_mixed, "大型區域加小區域（原尺寸）", 3);
  }
  graphics_stop();
}
