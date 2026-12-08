/* 以實際共享頁、工作程序與 Vulkan 驗證批次輸出及提交時間。 */
#undef NDEBUG
#include "../linux/graphics/client.c"
#include <assert.h>
#include <time.h>

enum { W = 960, H = 600, FRAMES = 32 };
static uint32_t source[W * H], layer[W * H], full[4 * W * H];

static void check_layer_copy(void) {
  size_t page = (size_t)sysconf(_SC_PAGESIZE);
  uint8_t *memory = mmap(NULL, 2 * page, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  assert(memory != MAP_FAILED && !mprotect(memory + page, page, PROT_NONE));
  uint32_t colors[128], output[97], expected[97];
  struct DamageHistory history = {0};
  for (unsigned i = 0; i < 128; ++i)
    colors[i] = i * UINT32_C(0x5e917f);
  for (unsigned size = 1; size <= 97; ++size) {
    uint32_t *row = (uint32_t *)(memory + page) - size;
    for (unsigned mode = 0; mode < 5; ++mode) {
      unsigned first = size / 4, end = size - first;
      for (unsigned i = 0; i < size; ++i) {
        if (mode == 4)
          row[i] = GFX_LAYER_TAG + i + 108;
        else if (mode == 1 || (mode == 2 && i >= first && i < end))
          row[i] = UINT32_C(0xfe000000) | (i + 31);
        else if (mode == 3 && i % 3)
          row[i] = UINT32_C(0xfe000000) | ((i * 73) % 139);
        else
          row[i] = i % 2 ? UINT32_C(0xfeffffff) : GFX_ORB_PIXEL;
      }
      for (unsigned rgba = 0; rgba < 2; ++rgba) {
        struct FrameSpec frame = {.sw = size, .sh = 1, .dw = size, .dh = 1,
                                  .layer_pixels = 128, .layer_rgba = rgba | (COLOR_FILTER_INVERT<<GFX_COLOR_FILTER_SHIFT)};
        struct Region tile = {0, 0, size, 1};
        for (unsigned i = 0; i < size; ++i) {
          uint32_t pixel = row[i], index = pixel & 0xffffffu;
          if (pixel >> 24 == 254 && index < frame.layer_pixels) {
            uint32_t c = colors[index];
            pixel = rgba ? ((c & 255) << 16) | (c & 0xff00) | ((c >> 16) & 255) : c & 0xffffffu;
          }
          expected[i] = pixel;
        }
        copy_layer_tile(&frame, &tile, row, colors, NULL, output);
        assert(!memcmp(output, expected, size * sizeof *output));
        graphics_damage(&history, &frame, row, colors);
        const struct LayerRow *rows = graphics_layer_rows(&history, &frame);
        assert(rows);
        copy_layer_tile(&frame, &tile, row, colors, rows, output);
        assert(!memcmp(output, expected, size * sizeof *output));
        tile.x = size / 3;
        tile.w = size - tile.x;
        copy_layer_tile(&frame, &tile, row, colors, rows, output);
        assert(!memcmp(output, expected + tile.x, tile.w * sizeof *output));
        frame.bar_height = 1;
        copy_layer_tile(&frame, &tile, row, colors, rows, output);
        assert(!memcmp(output, row + tile.x, tile.w * sizeof *output));
      }
    }
  }
  free(history.screen);
  free(history.layer);
  assert(!munmap(memory, 2 * page));
  puts("單列裁切、圖層索引邊界、RGB 與 RGBA、狀態列及光球標記通過。");
}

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
    bool occluded = y % 4 >= 2 && x % 13 == 0;
    source[i] = y < 28 ? 0x80203041u : (occluded ? rgb : GFX_LAYER_TAG | i);
    layer[i] = i * 6361u;
  }
}

static unsigned draw(struct FrameSpec frame, struct DamageRegions regions, bool batch,
                     const struct LayerRow *rows, const uint32_t *reference,
                     unsigned sample, unsigned *checksum) {
  const uint32_t *result[GFX_DAMAGE_MAX_REGIONS];
  unsigned batched = batch ? graphics_frame_batch(&frame, regions.areas, regions.count,
                                                  source, layer, rows, result) : 0;
  unsigned requests = batched != 0;
  for (unsigned i = 0; i < regions.count; ++i) {
    struct Region area = regions.areas[i];
    frame.x = area.x; frame.y = area.y; frame.w = area.w; frame.h = area.h;
    const uint32_t *pixels;
    if (i < batched) pixels = result[i];
    else {
      pixels = graphics_frame(&frame, source, layer, rows, false);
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
  const uint32_t *ref = graphics_frame(frame, source, layer, NULL, false);
  assert(ref);
  memcpy(full, ref, (size_t)frame->dw * frame->dh * sizeof *ref);
  graphics_release_transfer();
  struct DamageHistory history = {0};
  graphics_damage(&history, frame, source, layer);
  const struct LayerRow *rows = graphics_layer_rows(&history, frame);
  unsigned checksum = 0;
  assert(draw(*frame, *r, true, rows, full, 0, &checksum) == expected);
  assert(draw(*frame, *r, false, rows, full, 0, &checksum) == r->count);
  free(history.screen);
  free(history.layer);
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
    assert(draw(frame, *r, batch, NULL, NULL, n, &checksum) == (batch ? expected : r->count));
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
  assert(graphics_frame_batch(frame, first.areas, first.count, source, layer, NULL, pixels) == expected);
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

static void check_large_native_tiles(void) {
  for (unsigned rotation = 0; rotation < 360; rotation += 90) {
    for (unsigned double_scale = 0; double_scale < 2; ++double_scale) {
      struct FrameSpec f = spec(rotation, double_scale, 0);
      const uint32_t *p = graphics_frame(&f, source, NULL, NULL, false);
      assert(p);
      memcpy(full, p, (size_t)f.dw * f.dh * sizeof *p);
      const struct Region inputs[] = {
        {0, 9, W, H * 3 / 5 - 9},
        {49, 9, W - 109, H * 7 / 10 - 9},
        {17, H / 5, W - 34, H * 3 / 5},
        {0, H / 5, W, H * 4 / 5},
        {20, H / 10, W - 40, H * 4 / 5},
      };
      for (unsigned i = 0; i < sizeof inputs / sizeof *inputs; ++i) {
        struct Region a = inputs[i];
        struct Region panel = graphics_project(&f, a.x, a.y, a.x + a.w, a.y + a.h);
        f.x = panel.x; f.y = panel.y; f.w = panel.w; f.h = panel.h;
        struct Region tile = graphics_source_tile(&f);
        assert(tile.w * tile.h > W * H / 2);
        size_t expected = (i < 3 ? tile.w * tile.h : W * H) * sizeof *p;
        p = graphics_frame(&f, source, NULL, NULL, false);
        assert((const void *)p == shared + expected);
        for (unsigned y = 0; y < f.h; ++y)
          assert(!memcmp(p + (size_t)y * f.w, full + (size_t)(f.y + y) * f.dw + f.x,
                         f.w * sizeof *p));
      }
    }
  }
  puts("四個旋轉與兩種縮放的大型原生更新通過畫素及上傳範圍核對。");
}

static void check_large_tile_outside_layer(void) {
  for (unsigned i = 28 * W; i < 480 * W; ++i) source[i] = (i * 8831u) & 0xffffffu;
  struct FrameSpec f = spec(90, true, 2);
  const uint32_t *p = graphics_frame(&f, source, layer, NULL, false);
  assert(p);
  memcpy(full, p, (size_t)f.dw * f.dh * sizeof *p);
  struct DamageHistory history = {0};
  graphics_damage(&history, &f, source, layer);
  const struct LayerRow *rows = graphics_layer_rows(&history, &f);
  assert(rows);
  struct Region panel = graphics_project(&f, 49, 9, W - 60, 430);
  f.x = panel.x; f.y = panel.y; f.w = panel.w; f.h = panel.h;
  struct Region tile = graphics_source_tile(&f);
  assert(tile.w * tile.h > W * H / 2 && tile.y + tile.h < 480);
  p = graphics_frame(&f, source, layer, rows, false);
  assert((const void *)p == shared + (size_t)tile.w * tile.h * sizeof *p);
  for (unsigned y = 0; y < f.h; ++y)
    assert(!memcmp(p + (size_t)y * f.w, full + (size_t)(f.y + y) * f.dw + f.x,
                   f.w * sizeof *p));
  free(history.screen);
  free(history.layer);
  fill();
  puts("局部更新避開外部圖層時，保留狀態列混色並略過圖層上傳。");
}

int main(int argc, char **argv) {
  assert(argc == 2 || (argc == 3 && !strcmp(argv[2], "--legacy")));
  check_layer_copy();
  bool batch = argc == 2;
  open_worker(argv[1]);
  assert(graphics_supports_tiles() && supports_batch == batch);
  fill();
  check_large_native_tiles();
  check_large_tile_outside_layer();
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
  if (supports_color_filters) {
    struct FrameSpec frame = spec(270,true,2);
    struct DamageRegions update = regions(&frame,4);
    for (unsigned filter = 1; filter < COLOR_FILTER_COUNT; ++filter) {
      frame.layer_rgba = GFX_LAYER_RGBA | (filter<<GFX_COLOR_FILTER_SHIFT);
      compare(&frame,&update,batch ? 1 : update.count);
    }
    frame.layer_rgba = GFX_LAYER_RGBA;
    const uint32_t *unfiltered = graphics_frame(&frame,source,layer,NULL,false);
    assert(unfiltered);
    memcpy(full,unfiltered,(size_t)frame.dw*frame.dh*sizeof *full);
    frame.layer_rgba |= COLOR_FILTER_GRAYSCALE_INVERT<<GFX_COLOR_FILTER_SHIFT;
    supports_color_filters = false;
    unsigned checksum = 0;
    assert(draw(frame,update,batch,NULL,full,0,&checksum) == (batch ? 1 : update.count));
    assert(draw(frame,update,false,NULL,full,0,&checksum) == update.count);
    supports_color_filters = true;
    puts("濾鏡批次畫格與相容服務的旗標隔離通過。");
  }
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
    assert(!graphics_frame_batch(&frame, update.areas, update.count, source, layer, NULL, invalid));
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
  return 0;
}
