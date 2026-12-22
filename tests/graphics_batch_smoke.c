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
    for (unsigned mode = 0; mode < 6; ++mode) {
      unsigned first = size / 4, end = size - first;
      for (unsigned i = 0; i < size; ++i) {
        if (mode == 4)
          row[i] = GFX_LAYER_TAG + i + 108;
        else if (mode == 5 && i >= first && i < end) {
          unsigned x = i - first;
          row[i] = GFX_LAYER_TAG + 47 + (x / 3) * 7 + (x % 3 == 2);
        }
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

/* 視窗被遮住時，混合列仍可能包含多段連續圖層。依原始索引分別驗證兩種色序。 */
static void check_layer_runs(void) {
  enum { WIDTH=769, HEIGHT=11, N=WIDTH*HEIGHT };
  uint32_t input[N], colors[N], output[N+2];
  for (unsigned i=0;i<N;++i) {
    unsigned x=i%WIDTH,y=i/WIDTH;
    colors[i]=0x532701bu*(i+9);
    input[i]=GFX_LAYER_TAG+i;
    if (y==1 && x>=192 && x<431) input[i]=i;
    if (y==2 && x==319) input[i]=GFX_ORB_PIXEL;
    if (y==3 && x%64==35) input[i]=GFX_LAYER_TAG+(i^3);
    if (y==4 && x>=300) input[i]=GFX_LAYER_TAG+i-279;
    if (y==5 && x%5==0) input[i]=GFX_LAYER_TAG+N;
    /* 混合列外側留白、兩端失效、裁切後純桌面，以及裁掉遮擋後只剩連續引用。 */
    if (y==6 && (x<150 || x>=610 || x==330)) input[i]=i;
    if (y==7 && (x<32 || x>=WIDTH-32)) input[i]=i;
    if (y==7 && (x==32 || x==WIDTH-33)) input[i]=GFX_LAYER_TAG+N;
    if (y==8 && x>20 && x<WIDTH-21) input[i]=GFX_ORB_PIXEL;
    if (y==9 && x==33) input[i]=i;
  }
  for (unsigned rgba=0;rgba<2;++rgba) {
    struct FrameSpec f={.sw=WIDTH,.sh=HEIGHT,.dw=WIDTH,.dh=HEIGHT,.bar_height=1,
                        .layer_pixels=N-41,.layer_rgba=rgba};
    struct DamageHistory history={0};
    graphics_damage(&history,&f,input,colors);
    const struct LayerRow *rows=graphics_layer_rows(&history,&f);
    assert(rows);
    for (unsigned crop=0;crop<=66;++crop) {
      struct Region tile={crop,0,WIDTH-2*crop,HEIGHT};
      unsigned n=tile.w*tile.h;
      for (unsigned known=0;known<2;++known) {
        output[0]=output[n+1]=0xbad01234;
        copy_layer_tile(&f,&tile,input,colors,known?rows:NULL,output+1);
        assert(output[0]==0xbad01234 && output[n+1]==0xbad01234);
        for (unsigned i=0;i<n;++i) {
          unsigned y=i/tile.w;
          uint32_t pixel=input[y*WIDTH+crop+i%tile.w],index=pixel-GFX_LAYER_TAG;
          if (y && index<f.layer_pixels) {
            uint32_t c=colors[index];
            pixel=rgba ? (c&255)<<16 | (c&0xff00) | (c>>16&255) : c&0xffffff;
          }
          assert(output[i+1]==pixel);
        }
      }
    }
    free(history.screen);
    free(history.layer);
  }
  puts("視窗遮擋、單點圖層例外、跳接與越界索引，268 組裁切及色序逐像素通過。");
}

/* 以逐像素結果比對整列、跨狀態列與左右裁切的混合來源。 */
static void check_mixed_tiles(void) {
  enum { WIDTH = 257, HEIGHT = 13, COLORS = 71 };
  uint32_t input[WIDTH * HEIGHT], colors[COLORS], output[WIDTH * HEIGHT + 2];
  for (unsigned i = 0; i < COLORS; ++i) colors[i] = i * 0x1030507u;
  for (unsigned i = 0; i < WIDTH * HEIGHT; ++i) {
    unsigned x = i % WIDTH, y = i / WIDTH;
    input[i] = x == 10 ? GFX_ORB_PIXEL : x >= 90 && x <= 90 + y * 9 ?
        GFX_LAYER_TAG + (i * 19 % (COLORS + 9)) : i;
  }
  for (unsigned mode = 0; mode < 3; ++mode) {
    struct FrameSpec f = {.sw=WIDTH, .sh=HEIGHT, .bar_height=4,
                          .layer_pixels=mode ? COLORS : 0, .layer_rgba=mode == 2};
    for (unsigned top = 0; top < HEIGHT; ++top) {
      for (unsigned h = 1; h <= HEIGHT - top; ++h) {
        for (unsigned crop = 0; crop < 128; crop += 7) {
          struct Region tile = {crop, top, WIDTH - 2 * crop, h};
          unsigned n = tile.w * h;
          output[0] = output[n+1] = 0x12345678;
          copy_layer_tile(&f, &tile, input, mode ? colors : NULL, NULL, output + 1);
          assert(output[0] == 0x12345678 && output[n+1] == 0x12345678);
          for (unsigned i = 0; i < n; ++i) {
            unsigned y = top + i / tile.w;
            uint32_t pixel = input[y * WIDTH + crop + i % tile.w];
            unsigned index = pixel - GFX_LAYER_TAG;
            if (y >= f.bar_height && index < f.layer_pixels) {
              uint32_t c = colors[index];
              pixel = mode == 2 ? (c & 255) << 16 | (c & 0xff00) | (c >> 16 & 255) : c & 0xffffff;
            }
            assert(output[1+i] == pixel);
          }
        }
      }
    }
  }
  puts("整寬、左右裁切與跨狀態列圖層逐像素核對通過。");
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
  assert(shared != MAP_FAILED && launch_worker(path, memory, NULL) &&
         receive(&reply, sizeof reply, STARTUP_TIMEOUT_MS) && accept_worker(&reply));
  tmpfs_transfer = memory;
  printf("Vulkan %s，批次支援 %u，擴充批次 %u\n", graphics_device(), supports_batch,supports_large_batch);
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
                                                  source, layer, rows, result, NULL, NULL) : 0;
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

static struct DamageRegions adjacent_status(const struct FrameSpec *frame, unsigned width) {
  struct DamageRegions updates = {.count = GFX_DAMAGE_MAX_REGIONS};
  for (unsigned i = 0; i < updates.count; ++i) {
    unsigned x = 80 + i * (width + 2);
    updates.areas[i] = graphics_project(frame,x,2,x+width,26);
  }
  return updates;
}

static void check_batch_after_idle(void) {
  struct FrameSpec frame = spec(90,true,2);
  const uint32_t *reference = graphics_frame(&frame,source,layer,NULL,false);
  assert(reference);
  memcpy(full,reference,(size_t)frame.dw*frame.dh*sizeof *full);
  struct DamageRegions four = regions(&frame,4);
  struct DamageRegions two = {.count=2,.areas={four.areas[2],four.areas[0]}};
  unsigned checksum = 0;
  assert(draw(frame,four,true,NULL,full,0,&checksum) == 1);
  graphics_release_transfer();
  /* 等候工作程序的回收期限，接著換用不同的區塊數與順序。 */
  const struct timespec delay = {.tv_sec=3};
  assert(!nanosleep(&delay,NULL));
  assert(draw(frame,two,true,NULL,full,0,&checksum) == 1);
  assert(draw(frame,four,false,NULL,full,0,&checksum) == 4);
  assert(draw(frame,four,true,NULL,full,0,&checksum) == 1);
  puts("回收後切換批次區塊數、順序及單區塊繪製，像素一致。");
}

static void check_shared_sources(void) {
  const bool shared = supports_batch_shared;
  for (unsigned rotation = 0; rotation < 360; rotation += 90) {
    for (unsigned scale = 0; scale < 2; ++scale) {
      struct FrameSpec frame = spec(rotation,scale,scale ? 2 : 1);
      frame.layer_rgba |= graphics_color_flags(COLOR_FILTER_INVERT,33);
      struct DamageRegions update = adjacent_status(&frame,62);
      struct BatchLayout old, packed;
      assert(graphics_batch_layout(&frame,update.areas,update.count,GFX_BATCH_MAX_BYTES,&old));
      assert(graphics_batch_shared_layout(&frame,update.areas,update.count,GFX_BATCH_MAX_BYTES,&packed));
      struct BatchLayout reused = old;
      assert(graphics_batch_share_sources(&reused,update.count,GFX_BATCH_MAX_BYTES));
      assert(reused.source_copies == packed.source_copies && reused.input_bytes == packed.input_bytes);
      assert(reused.output_bytes == packed.output_bytes);
      assert(packed.source_copies == 1 && packed.input_bytes < old.input_bytes);
      assert(packed.output_bytes == old.output_bytes);
      for (unsigned i = 0; i < update.count; ++i) {
        assert(packed.tiles[i].input_offset == packed.tiles[0].input_offset);
        assert(packed.tiles[i].output_offset == old.tiles[i].output_offset);
        assert(!memcmp(&reused.tiles[i].source,&packed.tiles[i].source,sizeof(struct Region)));
        assert(reused.tiles[i].input_offset == packed.tiles[i].input_offset);
        assert(reused.tiles[i].output_offset == packed.tiles[i].output_offset);
      }
      compare(&frame,&update,1);
      supports_batch_shared = false;
      compare(&frame,&update,1);
      supports_batch_shared = shared;
      if (rotation == 0 && scale == 0)
        printf("狀態列四塊來源 %zu → %zu 位元組\n",old.input_bytes,packed.input_bytes);
    }
  }
  struct FrameSpec frame = spec(90,true,1);
  struct DamageRegions large = adjacent_status(&frame,123);
  struct BatchLayout old, packed;
  assert(!graphics_batch_layout(&frame,large.areas,large.count,GFX_BATCH_MAX_BYTES,&old) &&
         graphics_batch_shared_layout(&frame,large.areas,large.count,GFX_BATCH_MAX_BYTES,&packed));
  assert(old.input_bytes+old.output_bytes > GFX_BATCH_MAX_BYTES &&
         packed.input_bytes+packed.output_bytes <= GFX_BATCH_MAX_BYTES);
  const uint32_t *pixels[GFX_DAMAGE_MAX_REGIONS];
  supports_batch_shared = false;
  struct DamageRegions ordinary = large;
  unsigned batched = graphics_frame_batch(&frame,ordinary.areas,ordinary.count,source,layer,NULL,pixels,NULL,NULL);
  assert(batched < large.count);
  supports_batch_shared = shared;
  if (shared) {
    compare(&frame,&large,1);
    printf("整批 %zu → %zu 位元組，%u → 1 次提交\n",old.input_bytes+old.output_bytes,
           packed.input_bytes+packed.output_bytes,large.count-batched+(batched != 0));
  }
  struct DamageRegions apart = regions(&frame,4);
  assert(!graphics_batch_shared_layout(&frame,apart.areas,apart.count,GFX_BATCH_MAX_BYTES,&packed));
  assert(graphics_batch_layout(&frame,apart.areas,apart.count,GFX_BATCH_MAX_BYTES,&old));
  packed = old;
  assert(!graphics_batch_share_sources(&packed,apart.count,GFX_BATCH_MAX_BYTES));
  assert(packed.source_copies == old.source_copies && packed.input_bytes == old.input_bytes);
  for (unsigned i = 0; i < apart.count; ++i)
    assert(packed.tiles[i].input_offset == old.tiles[i].input_offset);
  puts("四個旋轉、兩種縮放、外部圖層、色彩濾鏡與獨立輸出範圍核對通過。");
}

static void check_exact_source(bool batch) {
  const bool supported = supports_exact_source;
  const struct Region logical[] = {{0,0,20,9},{W-19,27,19,4},{W/2,H/2,16,18},{W-1,H-1,1,1}};
  for (unsigned rotation = 0; rotation < 360; rotation += 90) {
    for (unsigned variant = 1; variant <= 2; ++variant) {
      struct FrameSpec f = spec(rotation,false,variant);
      f.dw = f.w = rotation % 180 ? H : W;
      f.dh = f.h = rotation % 180 ? W : H;
      if (supports_color_filters && supports_warmth)
        f.layer_rgba |= graphics_color_flags(COLOR_FILTER_GRAYSCALE_INVERT,35);
      struct DamageRegions update = {.count = sizeof logical / sizeof *logical};
      for (unsigned i = 0; i < update.count; ++i) {
        struct Region a = logical[i];
        update.areas[i] = graphics_project(&f,a.x,a.y,a.x+a.w,a.y+a.h);
      }
      struct BatchLayout padded, exact;
      assert(graphics_batch_layout(&f,update.areas,update.count,GFX_BATCH_MAX_BYTES,&padded));
      f.layer_rgba |= GFX_EXACT_SOURCE;
      assert(graphics_batch_layout(&f,update.areas,update.count,GFX_BATCH_MAX_BYTES,&exact));
      f.layer_rgba &= ~GFX_EXACT_SOURCE;
      assert(exact.input_bytes < padded.input_bytes && exact.output_bytes == padded.output_bytes);
      assert(!memcmp(&exact.tiles[2].source,&logical[2],sizeof(struct Region)));
      assert(exact.tiles[0].source.h > logical[0].h);
      for (unsigned enabled = 0; enabled <= supported; ++enabled) {
        supports_exact_source = enabled;
        compare(&f,&update,batch ? 1 : update.count);
        struct DamageRegions adjacent = adjacent_status(&f,26);
        compare(&f,&adjacent,batch ? 1 : adjacent.count);
        struct Region a = update.areas[2];
        f.x = a.x; f.y = a.y; f.w = a.w; f.h = a.h;
        const struct Region tile = (enabled ? exact : padded).tiles[2].source;
        const uint32_t *pixels = graphics_frame(&f,source,layer,NULL,false);
        assert((const void *)pixels == shared + (size_t)tile.w * tile.h * sizeof *pixels);
        f.x = f.y = 0; f.w = f.dw; f.h = f.dh;
      }
      if (!rotation && variant == 1 && supported)
        printf("原尺寸的四區塊輸入 %zu → %zu 位元組。\n",padded.input_bytes,exact.input_bytes);
    }
  }
  supports_exact_source = supported;
  puts("原尺寸的四種方向、RGB/RGBA 圖層、RGB565 與半透明狀態列逐像素一致。");
}

static void check_adjacent_window_updates(bool batch) {
  for (unsigned rotation = 0; rotation < 360; rotation += 90) {
    struct FrameSpec frame = spec(rotation, false, 1);
    struct DamageHistory history = {0};
    struct DamageRegions updates;
    fill();
    for (unsigned y = 80; y < 132; ++y)
      for (unsigned x = 0; x < W; ++x)
        source[y * W + x] = x < 160 || x >= 800 ? 0x203040u : GFX_LAYER_TAG + y * W + x;
    graphics_damage_from(&history, &frame, source, layer, &updates, NULL, 1);
    for (unsigned change = 0; change < 4; ++change) {
      for (unsigned y = 90; y < 112; ++y) {
        source[y * W + 30] = change == 1 || change == 2 ? GFX_LAYER_TAG + 161 : 0x204060u + change;
        if (change != 2) source[y * W + 875] ^= 0x241502u;
      }
      if (change == 2) layer[161] ^= 0x445588u;
      graphics_damage_from(&history, &frame, source, layer, &updates, NULL, change < 2 ? 1 : 2);
      assert(updates.count);
      const uint32_t *ref = graphics_frame(&frame, source, layer, NULL, false);
      assert(ref);
      memcpy(full, ref, (size_t)frame.dw * frame.dh * sizeof *ref);
      unsigned checksum = 0;
      draw(frame, updates, batch, graphics_layer_rows(&history, &frame), full, 0, &checksum);
    }
    free(history.screen);
    free(history.layer);
  }
  fill();
  puts("16 組原生視窗與外部圖層共同更新，局部 Vulkan 輸出與全幅逐像素一致。");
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
  assert(!graphics_batch_layout(frame, update.areas, update.count, GFX_BATCH_MAX_BYTES,&layout));
  compare(frame, &update, expected ? update.count - expected + 1 : update.count);
  struct DamageRegions first = update;
  const uint32_t *pixels[GFX_DAMAGE_MAX_REGIONS];
  assert(graphics_frame_batch(frame, first.areas, first.count, source, layer, NULL, pixels,NULL,NULL) == expected);
  if (!expected) {
    assert(!memcmp(first.areas, update.areas, sizeof update.areas));
    return;
  }
  assert(graphics_batch_layout(frame, first.areas, expected, GFX_BATCH_MAX_BYTES,&layout));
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

static void check_scaled_layer_tile(void) {
  enum { BAR=28, IMAGE_W=128 };
  fill();
  for (unsigned y=BAR;y<H;y++) for (unsigned x=0;x<W;x++)
    source[y*W+x] = GFX_LAYER_TAG+(y-BAR)*IMAGE_W+x*IMAGE_W/W;
  for (unsigned rotate=0;rotate<360;rotate+=90) {
    struct FrameSpec f = spec(rotate,true,2);
    f.layer_pixels = (H-BAR)*IMAGE_W;
    const uint32_t *p = graphics_frame(&f,source,layer,NULL,false);
    assert(p);
    memcpy(full,p,(size_t)f.dw*f.dh*sizeof *p);
    struct DamageHistory history = {0};
    graphics_damage(&history,&f,source,layer);
    const struct LayerRow *rows = graphics_layer_rows(&history,&f);
    assert(rows && rows[BAR].ordered && !rows[BAR].sequential);
    struct Region update = graphics_project(&f,15,45,850,420);
    f.x=update.x; f.y=update.y; f.w=update.w; f.h=update.h;
    struct Region tile = graphics_source_tile(&f);
    size_t canvas = (size_t)tile.w*tile.h;
    unsigned last_y = tile.y+tile.h-1, last_x = tile.x+tile.w-1;
    unsigned expected = (last_y-BAR)*IMAGE_W + last_x*IMAGE_W/W + 1;
    assert(canvas > W*H/2 && expected < rows[last_y].end_index);
    p = graphics_frame(&f,source,layer,rows,false);
    assert((const void *)p == shared+(canvas+expected)*sizeof *p);
    for (unsigned y=0;y<f.h;y++)
      assert(!memcmp(p+(size_t)y*f.w, full+(size_t)(f.y+y)*f.dw+f.x, f.w*sizeof *p));
    if (supports_batch) {
      struct Region areas[] = {{38,18,35,23},{101,111,43,36},{226,247,39,27}};
      const uint32_t *pixels[3];
      assert(graphics_frame_batch(&f,areas,3,source,layer,rows,pixels,NULL,NULL) == 3);
      for (unsigned i=0;i<3;++i) {
        struct Region r = areas[i];
        for (unsigned y=0;y<r.h;++y)
          assert(!memcmp(pixels[i]+(size_t)y*r.w,full+(size_t)(r.y+y)*f.dw+r.x,r.w*sizeof *p));
      }
    }
    free(history.screen);
    free(history.layer);
  }
  fill();
  puts("縮放圖層依區塊裁切上傳，四個方向與全幅合成逐像素一致。");
}

static void check_layer_range_tiles(void) {
  enum { BAR=28, IMAGE_W=384, LEADING=2*GFX_LAYER_BLOCK_PIXELS };
  const unsigned count = LEADING + (H-BAR)*IMAGE_W;
  const bool range = supports_layer_range;
  for (unsigned y=BAR;y<H;y++) for (unsigned x=0;x<W;x++)
    source[y*W+x] = GFX_LAYER_TAG+LEADING+(y-BAR)*IMAGE_W+x*IMAGE_W/W;
  // 其他原生像素與超出圖層長度的編碼仍要保持原色。
  source[300*W+100] = GFX_LAYER_TAG+count+7;
  source[301*W+104] = 0x113376u;
  for (unsigned rotation=0;rotation<360;rotation+=90) {
    for (unsigned scale=0;scale<2;++scale) {
      struct FrameSpec f = spec(rotation,scale,scale ? 2 : 1);
      f.layer_pixels = count;
      if (scale) f.layer_rgba |= graphics_color_flags(COLOR_FILTER_GRAYSCALE,35);
      const uint32_t *pixels = graphics_frame(&f,source,layer,NULL,false);
      assert(pixels);
      memcpy(full,pixels,(size_t)f.dw*f.dh*sizeof *pixels);
      struct DamageHistory history = {0};
      graphics_damage(&history,&f,source,layer);
      const struct LayerRow *rows = graphics_layer_rows(&history,&f);
      assert(rows);
      struct Region panel = graphics_project(&f,25,235,W-30,H-11);
      f.x=panel.x; f.y=panel.y; f.w=panel.w; f.h=panel.h;
      struct Region tile = graphics_source_tile(&f);
      struct LayerTransfer transfer = layer_transfer_for_tile(&f,tile,source,rows,true);
      unsigned start = transfer.first/GFX_LAYER_BLOCK_PIXELS*GFX_LAYER_BLOCK_PIXELS;
      assert((size_t)tile.w*tile.h > W*H/2 && transfer.referenced && start==3*GFX_LAYER_BLOCK_PIXELS);
      for (unsigned enabled=0;enabled<=range;++enabled) {
        supports_layer_range = enabled;
        pixels = graphics_frame(&f,source,layer,rows,false);
        size_t input = ((size_t)tile.w*tile.h + transfer.end - (enabled ? start : 0))*sizeof *pixels;
        assert((const void *)pixels == shared+input);
        for (unsigned y=0;y<f.h;y++)
          assert(!memcmp(pixels+(size_t)y*f.w,full+(size_t)(f.y+y)*f.dw+f.x,f.w*sizeof *pixels));
      }
      free(history.screen);
      free(history.layer);
    }
  }
  supports_layer_range = range;
  fill();
  printf("四個方向、兩種縮放與新舊圖層範圍逐像素一致。省略 %u KiB 圖層前段。\n",
         range ? (unsigned)(3*GFX_LAYER_BLOCK_PIXELS*sizeof(uint32_t)/1024) : 0);
}

static unsigned fill_test_edges(const struct FrameSpec *f, struct GraphicsEdgePatch *patches,
                                unsigned limit) {
  struct Region tile = graphics_source_bounds(f);
  unsigned used = 0;
  for (unsigned y = tile.y; y < tile.y + tile.h; ++y)
    for (unsigned x = tile.x; x < tile.x + tile.w; ++x) {
      if ((x+2*y)%4) continue;
      if (used == limit) return limit + 1;
      uint32_t rgb = (x*8179u+y*313u) & 0xffffffu;
      patches[used++] = (struct GraphicsEdgePatch){x | y<<16,
          {rgb,rgb^0x123456u,rgb^0x6789abu,rgb^0xcdef01u}};
    }
  return used;
}

static unsigned edge_probes;
static unsigned probe_empty_edges(const struct FrameSpec *f, struct GraphicsEdgePatch *patches,
                                  unsigned limit) {
  assert(f->w && f->h && limit);
  ++edge_probes;
  memset(patches,0x5a,sizeof *patches);
  return 0;
}

/* 以與正式合成器相同的共享區偏移檢查整幅 Chrome / WebView 上傳。 */
static void check_full_layer_upload(void) {
  int sockets[2];
  assert(!socketpair(AF_UNIX,SOCK_SEQPACKET,0,sockets));
  connection=sockets[0];
  capacity=3*sizeof source;
  shared=mmap(NULL,capacity,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
  assert(shared!=MAP_FAILED);
  struct GraphicsReply reply={.abi=GRAPHICS_ABI,.device="layer"};
  assert(accept_worker(&reply));
  struct DamageHistory history={0};
  uint32_t status=GFX_OK;
  for (unsigned mode=0;mode<6;mode++) {
    struct FrameSpec f={.sw=W,.sh=H,.dw=W,.dh=H,.w=W,.h=H,.bar_height=28,
                        .format={264,136,8,392},.layer_pixels=mode==4?W*H/4:W*H,.layer_rgba=mode&1};
    fill();
    if (mode!=3) for(unsigned i=28*W;i<W*H;i++) source[i]=GFX_LAYER_TAG+i%f.layer_pixels;
    source[29*W+6]=GFX_ORB_PIXEL;
    source[43*W+10]=0xfeffffffu;
    source[3]=GFX_LAYER_TAG+1;
    graphics_damage(&history,&f,source,layer);
    const struct LayerRow *rows=mode==2?NULL:graphics_layer_rows(&history,&f);
    bool compact=mode<2 || mode==5;
    assert(compact_layer_upload(&f,rows)==compact);
    assert(send(sockets[1],&status,sizeof status,0)==sizeof status);
    struct GraphicsTransfer before=graphics_transfer_totals();
    const uint32_t *out=graphics_frame(&f,source,layer,rows,false);
    size_t bytes=sizeof source+(compact?0:f.layer_pixels*sizeof *layer);
    assert((const void*)out==shared+bytes && graphics_transfer_totals().input_bytes-before.input_bytes==bytes);
    struct GraphicsRequest sent;
    assert(recv(sockets[1],&sent,sizeof sent,0)==sizeof sent && sent.op==GFX_COMPOSE);
    assert(sent.frame.layer_pixels==(compact?0:f.layer_pixels));
    if (!compact) {
      assert(!memcmp(shared,source,sizeof source));
      assert(!memcmp(shared+sizeof source,layer,bytes-sizeof source));
    } else for (unsigned i=0;i<W*H;i++) {
      unsigned index=source[i]-GFX_LAYER_TAG;
      uint32_t expected=source[i];
      if (i>=28*W && index<f.layer_pixels)
        expected=(mode&1) ? __builtin_bswap32(layer[index])>>8 : layer[index]&0xffffffu;
      assert(((const uint32_t*)shared)[i]==expected);
    }
  }
  free(history.screen);
  free(history.layer);
  close(sockets[1]);
  graphics_stop();
  puts("整幅圖層的輸入位元組、色序、遮擋、狀態列與非連續索引回退通過。");
}

/* 分區同時涵蓋桌面和部分視窗。以共享區位置核對實際上傳量。 */
static void check_partial_layer_upload(void) {
  int sockets[2];
  assert(!socketpair(AF_UNIX,SOCK_SEQPACKET,0,sockets));
  connection=sockets[0];
  capacity=3*sizeof source;
  shared=mmap(NULL,capacity,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
  assert(shared!=MAP_FAILED);
  struct GraphicsReply reply={.abi=GRAPHICS_ABI,.device="partial"};
  assert(accept_worker(&reply));
  uint32_t status=GFX_OK;
  for (unsigned mode=0;mode<6;++mode) {
    unsigned width=mode==4?240:448, start=GFX_LAYER_BLOCK_PIXELS;
    struct FrameSpec f={.sw=W,.sh=H,.dw=W,.dh=H,.x=30,.y=10,.w=900,.h=540,.bar_height=28,
                        .format={264,136,8,392},.layer_pixels=start+width*480,.layer_rgba=mode&1};
    supports_exact_source=mode!=2;
    supports_layer_range=mode!=3;
    fill();
    for (unsigned i=0;i<W*H;++i) {
      unsigned x=i%W, y=i/W;
      source[i]&=0xffffffu;
      if (y>=40 && y<520 && x>=100 && x<100+width)
        source[i]=GFX_LAYER_TAG+start+(y-40)*width+(mode==5?(x-100)*73%width:x-100);
    }
    source[15*W+42]=GFX_LAYER_TAG+start;
    source[103*W+150]=GFX_ORB_PIXEL;
    source[104*W+160]=GFX_LAYER_TAG+f.layer_pixels;
    struct DamageHistory history={0};
    graphics_damage(&history,&f,source,layer);
    const struct LayerRow *rows=graphics_layer_rows(&history,&f);
    assert(rows);
    struct FrameSpec sampling=f;
    if (supports_exact_source) sampling.layer_rgba|=GFX_EXACT_SOURCE;
    struct Region tile=graphics_source_tile(&sampling);
    assert(!prefer_large_layer_tile(&f,&tile,source));
    assert(compact_layer_region(&f,rows,tile,supports_layer_range?start:0)==(mode<4));
    assert(send(sockets[1],&status,sizeof status,0)==sizeof status);
    struct GraphicsTransfer before=graphics_transfer_totals();
    const uint32_t *out=graphics_frame(&f,source,layer,rows,false);
    struct GraphicsRequest sent;
    assert(out && recv(sockets[1],&sent,sizeof sent,0)==sizeof sent);
    size_t bytes=graphics_transfer_totals().input_bytes-before.input_bytes;
    assert((const void *)out==shared+bytes);
    if (mode<4) {
      assert(sent.op==GFX_UI_TILE && !sent.frame.layer_pixels && !graphics_layer_start(sent.frame.layer_rgba));
      assert(bytes==(size_t)tile.w*tile.h*4);
      for (unsigned y=0;y<tile.h;++y) for (unsigned x=0;x<tile.w;++x) {
        uint32_t pixel=source[(tile.y+y)*W+tile.x+x], index=pixel-GFX_LAYER_TAG;
        if (tile.y+y>=f.bar_height && index<f.layer_pixels)
          pixel=(mode&1)?__builtin_bswap32(layer[index])>>8:layer[index]&0xffffffu;
        assert(((uint32_t *)shared)[y*tile.w+x]==pixel);
      }
      printf("局部圖層模式 %u，輸入 %zu 位元組。\n",mode,bytes);
    } else {
      assert(sent.frame.layer_pixels && bytes>(size_t)tile.w*tile.h*4);
    }
    free(history.screen);
    free(history.layer);
  }
  close(sockets[1]);
  graphics_stop();
}

static void check_ui_panel_packet(void) {
  int sockets[2];
  assert(!socketpair(AF_UNIX,SOCK_SEQPACKET,0,sockets));
  connection=sockets[0];
  capacity=3*sizeof source;
  shared=mmap(NULL,capacity,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
  assert(shared!=MAP_FAILED);
  struct GraphicsReply reply={.abi=GRAPHICS_ABI,.device="ui"};
  struct FrameSpec f={.sw=W,.sh=H,.dw=W,.dh=H,.w=W,.h=H,.bar_height=28,.format={264,136,8,0}};
  assert(accept_worker(&reply) && !graphics_frame_ui_panel(&f,source,NULL,NULL));
  reply.device[GFX_UI_PANEL_BYTE]=(char)GFX_EXTENSION_UI_PANEL;
  reply.device[GFX_EXACT_SOURCE_BYTE]=(char)GFX_EXTENSION_EXACT_SOURCE;
  reply.device[GFX_UI_PANEL_BYTE-1]='x';
  assert(accept_worker(&reply) && !graphics_supports_ui_panel());
  reply.device[GFX_UI_PANEL_BYTE-1]=0;
  assert(accept_worker(&reply) && graphics_supports_ui_panel());
  fill();
  struct Region pair[]={{96,50,32,3},{96,53,32,3}};
  struct BatchLayout layout;
  assert(!graphics_supports_ui_panel_batch());
  reply.device[GFX_UI_PANEL_BATCH_BYTE]=(char)GFX_EXTENSION_UI_PANEL_BATCH;
  assert(accept_worker(&reply) && !graphics_supports_ui_panel_batch());
  reply.device[GFX_CAPABILITIES_BYTE]=GFX_CAP_UI_BATCH;
  reply.device[GFX_UI_PANEL_BATCH_BYTE-1]='x';
  assert(accept_worker(&reply) && !graphics_supports_ui_panel_batch());
  reply.device[GFX_UI_PANEL_BATCH_BYTE-1]=0;
  assert(accept_worker(&reply) && graphics_supports_ui_panel_batch());
  assert(!graphics_frame_ui_panel_batch(&f,pair,1,source,NULL,NULL));
  pair[1].y=52;
  assert(!graphics_frame_ui_panel_batch(&f,pair,2,source,NULL,NULL));
  pair[1].y=53;
  struct FrameSpec p=f;
  p.layer_pixels=W*H;
  p.layer_rgba=GFX_EXACT_SOURCE;
  source[51*W+99]=GFX_LAYER_TAG+7;
  assert(graphics_panel_batch_layout(&p,pair,2,SIZE_MAX,&layout));
  size_t limit=capacity;
  capacity=layout.input_bytes-1;
  assert(!graphics_frame_ui_panel_batch(&p,pair,2,source,layer,NULL));
  capacity++;
  for(unsigned i=0;i<2;++i) {
    uint32_t status=i ? GFX_RETRY_TILES : GFX_OK;
    assert(send(sockets[1],&status,sizeof status,0)==sizeof status);
    struct GraphicsTransfer before=graphics_transfer_totals();
    assert(graphics_frame_ui_panel_batch(&p,pair,2,source,layer,NULL)==!i);
    struct GraphicsRequest sent;
    assert(recv(sockets[1],&sent,sizeof sent,0)==sizeof sent && sent.op==GFX_UI_PANEL_BATCH);
    assert(sent.count==2 && !sent.frame.layer_pixels && !memcmp(shared,pair,sizeof pair));
    struct BatchTile tile=layout.tiles[0];
    size_t index=(51-tile.source.y)*tile.source.w+99-tile.source.x;
    assert(((uint32_t *)(shared+tile.input_offset))[index]==(layer[7]&0xffffff));
    struct GraphicsTransfer after=graphics_transfer_totals();
    assert(after.input_bytes==before.input_bytes+(i ? 0 : layout.input_bytes));
    assert(after.output_bytes==before.output_bytes);
  }
  capacity=limit;
  assert(!graphics_supports_ui_panel_batch() && graphics_supports_ui_panel() && supports_batch);
  fill();
  for (unsigned i=0;i<4;++i) {
    if (i==1) {
      f.layer_pixels=W*H;
      source[51*W+99]=GFX_LAYER_TAG+7;
    }
    if (i==2) { f.x=99; f.y=51; f.w=1; f.h=1; }
    uint32_t status=i==3 ? GFX_DMA_UNSUPPORTED : GFX_OK;
    assert(send(sockets[1],&status,sizeof status,0)==sizeof status);
    struct GraphicsTransfer before=graphics_transfer_totals();
    assert(graphics_frame_ui_panel(&f,source,i?layer:NULL,NULL)==(status==GFX_OK));
    struct GraphicsRequest sent;
    assert(recv(sockets[1],&sent,sizeof sent,0)==sizeof sent && sent.op==GFX_UI_PANEL);
    assert(sent.frame.layer_pixels==(i==1 ? W*H : 0));
    size_t n=i<2 ? sizeof source*(i+1) : 4;
    if (i<2) assert(!memcmp(shared,source,sizeof source));
    if (i==1) assert(!memcmp(shared+sizeof source,layer,sizeof layer));
    if (i>=2) assert(((uint32_t *)shared)[0]==(layer[7]&0xffffff));
    struct GraphicsTransfer after=graphics_transfer_totals();
    assert(after.input_bytes-before.input_bytes==(status ? 0 : n));
    assert(after.output_bytes==before.output_bytes);
  }
  assert(!graphics_supports_ui_panel() && graphics_supports_tiles());
  uint32_t ok=GFX_OK;
  assert(send(sockets[1],&ok,sizeof ok,0)==sizeof ok);
  assert(graphics_frame(&f,source,layer,NULL,false));
  struct GraphicsRequest retry;
  assert(recv(sockets[1],&retry,sizeof retry,0)==sizeof retry && retry.op==GFX_UI_TILE);
  close(sockets[1]);
  graphics_stop();
  puts("桌面直寫能力協商、整幅與單點上傳、獨立圖層、零輸出與讀回重試通過。");
}

static void check_scanout_packet(void) {
  struct GraphicsReply reply = {.abi=GRAPHICS_ABI,.device="scanout"};
  reply.device[GFX_SCANOUT_BYTE] = (char)GFX_EXTENSION_SCANOUT;
  reply.device[GFX_EXACT_SOURCE_BYTE] = (char)GFX_EXTENSION_EXACT_SOURCE;
  reply.device[GFX_CAPABILITIES_BYTE] = GFX_CAP_EDGE_PATCHES;
  int sockets[2];
  assert(!socketpair(AF_UNIX,SOCK_SEQPACKET,0,sockets));
  connection = sockets[0];
  capacity = 1024 * 1024;
  shared = mmap(NULL,capacity,PROT_READ | PROT_WRITE,MAP_PRIVATE | MAP_ANONYMOUS,-1,0);
  assert(shared != MAP_FAILED && accept_worker(&reply) && !supports_scanout_batch);
  const struct FrameSpec frame = {.sw=64,.sh=48,.dw=128,.dh=96};
  const struct Region areas[] = {{6,4,27,20},{75,57,19,17}};
  const unsigned count = sizeof areas / sizeof areas[0];
  uint32_t source_pixels[64*48];
  for (unsigned i=0; i<64*48; ++i) source_pixels[i] = i ^ 0x91837u;
  assert(!graphics_scanout_batch(0,&frame,areas,count,source_pixels,NULL,NULL,fill_test_edges));

  reply.device[GFX_SCANOUT_BATCH_BYTE] = (char)GFX_EXTENSION_SCANOUT_BATCH;
  assert(accept_worker(&reply) && supports_scanout_batch);
  struct GraphicsTransfer previous = graphics_transfer_totals();
  uint32_t status = GFX_OK;
  assert(send(sockets[1],&status,sizeof status,0) == sizeof status);
  assert(graphics_scanout_batch(0,&frame,areas,count,source_pixels,NULL,NULL,fill_test_edges));
  struct GraphicsScanoutRequest packet;
  assert(recv(sockets[1],&packet,sizeof packet,0) == sizeof packet);
  assert(packet.request.op == GFX_SCANOUT_BATCH && packet.request.count == count && !packet.slot && !packet.flags);
  const struct FrameSpec *sent = &packet.request.frame;
  assert(sent->format.red == 264 && sent->format.green == 136 && sent->format.blue == 8 &&
         !sent->format.alpha && sent->layer_rgba == GFX_EXACT_SOURCE);
  assert(!memcmp(shared,areas,sizeof areas));
  uint32_t counts[2];
  memcpy(counts,shared+sizeof areas,sizeof counts);
  assert(counts[0] && counts[1]);
  struct BatchLayout layout;
  assert(graphics_scanout_batch_layout(sent,areas,count,counts,capacity,&layout));
  for (unsigned i=0; i<count; ++i) {
    const struct BatchTile *tile = &layout.tiles[i];
    const uint8_t *input = shared+tile->input_offset;
    for (unsigned y=0; y<tile->source.h; ++y)
      assert(!memcmp(input+(size_t)y*tile->source.w*sizeof(uint32_t),
                     source_pixels+(tile->source.y+y)*frame.sw+tile->source.x,tile->source.w*sizeof(uint32_t)));
    struct FrameSpec region = *sent;
    region.x=areas[i].x; region.y=areas[i].y; region.w=areas[i].w; region.h=areas[i].h;
    struct GraphicsEdgePatch edges[256];
    unsigned expected = fill_test_edges(&region,edges,256);
    assert(expected == counts[i]);
    assert(!memcmp(input+(size_t)tile->source.w*tile->source.h*sizeof(uint32_t),edges,expected*sizeof *edges));
  }
  struct GraphicsTransfer current = graphics_transfer_totals();
  assert(current.requests == previous.requests+1 && current.input_bytes == previous.input_bytes+layout.input_bytes &&
         current.output_bytes == previous.output_bytes);
  status = GFX_RETRY_TILES;
  assert(send(sockets[1],&status,sizeof status,0) == sizeof status);
  assert(!graphics_scanout_batch(0,&frame,areas,count,source_pixels,NULL,NULL,fill_test_edges));
  assert(recv(sockets[1],&packet,sizeof packet,0) == sizeof packet && connection == sockets[0]);
  assert(graphics_transfer_totals().requests == current.requests);
  assert(!graphics_scanout_patches(1,&frame,&areas[1],1,source_pixels,NULL,NULL,fill_test_edges,true));
  reply.device[GFX_SCANOUT_PATCH_BYTE] = (char)GFX_EXTENSION_SCANOUT_PATCH;
  assert(accept_worker(&reply) && supports_scanout_patches);
  status = GFX_OK;
  assert(send(sockets[1],&status,sizeof status,0) == sizeof status);
  assert(graphics_scanout_patches(1,&frame,&areas[1],1,source_pixels,NULL,NULL,fill_test_edges,true));
  assert(recv(sockets[1],&packet,sizeof packet,0) == sizeof packet);
  assert(packet.request.op == GFX_SCANOUT_PATCHES && packet.request.count == 1 &&
         packet.slot == 1 && packet.flags == GFX_SCANOUT_REUSE);
  assert(!memcmp(shared,&areas[1],sizeof areas[1]));
  struct GraphicsTransfer patched = graphics_transfer_totals();
  assert(patched.input_bytes-current.input_bytes < layout.input_bytes && patched.output_bytes == current.output_bytes);
  status = GFX_RETRY_TILES;
  assert(send(sockets[1],&status,sizeof status,0) == sizeof status);
  assert(!graphics_scanout_patches(0,&frame,areas,count,source_pixels,NULL,NULL,fill_test_edges,true));
  assert(recv(sockets[1],&packet,sizeof packet,0) == sizeof packet && connection == sockets[0]);
  // 兩條不相交的狀態列更新需要同一片背景。舊服務仍收到完整獨立來源。
  assert(graphics_transfer_totals().requests == patched.requests);
  struct FrameSpec bar = {.sw=W,.sh=H,.dw=W,.dh=H,.bar_height=32};
  struct DamageHistory history={0};
  struct DamageRegions changes={0};
  memset(source,0,sizeof source);
  graphics_damage_regions(&history,&bar,source,NULL,&changes);
  for (unsigned y=0;y<32;++y)
    if (y<9 || y>=21)
      for (unsigned x=0;x<W;++x) source[y*W+x]=0x80000000u | (y*W+x+1);
  graphics_damage_regions(&history,&bar,source,NULL,&changes);
  free(history.screen);
  free(history.layer);
  assert(changes.count==2);
  const struct Region *bands=changes.areas;
  size_t header=changes.count*sizeof *bands;
  size_t original=0, reduced=0;
  for (unsigned mode=0;mode<3;++mode) {
    reply.device[GFX_SCANOUT_SHARED_BYTE] = mode ? (char)GFX_EXTENSION_SCANOUT_SHARED : 0;
    assert(accept_worker(&reply) && supports_scanout_shared == (mode!=0));
    previous=graphics_transfer_totals();
    status=GFX_OK;
    assert(send(sockets[1],&status,sizeof status,0)==sizeof status);
    if (mode==2)
      assert(graphics_scanout_patches(0,&bar,bands,2,source,NULL,NULL,fill_test_edges,true));
    else assert(graphics_scanout_batch(0,&bar,bands,2,source,NULL,NULL,fill_test_edges));
    assert(recv(sockets[1],&packet,sizeof packet,0)==sizeof packet);
    assert(packet.flags==((mode ? GFX_SCANOUT_SHARED : 0u)|(mode==2 ? GFX_SCANOUT_REUSE : 0u)));
    assert(!memcmp(shared,bands,header));
    memcpy(counts,shared+header,sizeof counts);
    assert(!counts[0] && !counts[1]);
    assert(graphics_scanout_batch_layout(sent,bands,2,counts,SIZE_MAX,&layout));
    if (mode) assert(graphics_scanout_share_sources(&layout,2) && layout.source_copies==1);
    for (unsigned i=0;i<2;++i) {
      struct BatchTile *tile=&layout.tiles[i];
      assert(tile->source.w==W);
      assert(!memcmp(shared+tile->input_offset,source+W*tile->source.y,4*W*tile->source.h));
    }
    current=graphics_transfer_totals();
    assert(current.input_bytes-previous.input_bytes==layout.input_bytes);
    if (mode) reduced=layout.input_bytes; else original=layout.input_bytes;
  }
  assert(reduced<original);
  printf("狀態列雙區塊傳輸量 %zu → %zu bytes。\n",original,reduced);
  // 即使服務支援共用，輪廓區塊仍要維持各自的尾端資料。
  const struct Region twins[] = {{0,0,64,8},{0,9,64,7}};
  // 縮放時輪廓探測可能寫入暫存資料後回傳零。以每一列的實際來源像素驗證位址。
  for (unsigned scale=2;scale<=4;scale+=2) {
    struct FrameSpec scaled=frame;
    scaled.dw=scale*scaled.sw; scaled.dh=scale*scaled.sh;
    scaled.bar_height=8;
    struct Region stripes[]={{0,0,scaled.dw,2*scale},{0,4*scale,scaled.dw,3*scale}};
    for (unsigned mode=0;mode<3;++mode) {
      reply.device[GFX_SCANOUT_SHARED_BYTE]=mode ? (char)GFX_EXTENSION_SCANOUT_SHARED : 0;
      assert(accept_worker(&reply));
      edge_probes=0;
      previous=graphics_transfer_totals();
      assert(send(sockets[1],&status,sizeof status,0)==sizeof status);
      if (mode==2)
        assert(graphics_scanout_patches(0,&scaled,stripes,2,source_pixels,NULL,NULL,probe_empty_edges,true));
      else assert(graphics_scanout_batch(0,&scaled,stripes,2,source_pixels,NULL,NULL,probe_empty_edges));
      assert(recv(sockets[1],&packet,sizeof packet,0)==sizeof packet && edge_probes==2);
      assert(packet.flags==((mode ? GFX_SCANOUT_SHARED : 0u)|(mode==2 ? GFX_SCANOUT_REUSE : 0u)));
      assert(!memcmp(shared,stripes,sizeof stripes));
      memcpy(counts,shared+sizeof stripes,sizeof counts);
      assert(!counts[0] && !counts[1]);
      assert(graphics_scanout_batch_layout(sent,stripes,2,counts,capacity,&layout));
      if (mode) assert(graphics_scanout_share_sources(&layout,2) && layout.source_copies==1);
      for (unsigned i=0;i<2;++i) {
        const struct BatchTile *tile=&layout.tiles[i];
        assert(tile->source.w==64);
        assert(!memcmp(shared+tile->input_offset,source_pixels+64*tile->source.y,256*tile->source.h));
      }
      assert(graphics_transfer_totals().input_bytes-previous.input_bytes==layout.input_bytes);
      if (mode) reduced=layout.input_bytes; else original=layout.input_bytes;
    }
    assert(reduced<original);
    printf("%u 倍縮放空輪廓雙區塊傳輸量 %zu → %zu bytes。\n",scale,original,reduced);
  }
  assert(send(sockets[1],&status,sizeof status,0)==sizeof status);
  assert(graphics_scanout_batch(0,&frame,twins,2,source_pixels,NULL,NULL,fill_test_edges));
  assert(recv(sockets[1],&packet,sizeof packet,0)==sizeof packet && !packet.flags);
  memcpy(counts,shared+sizeof twins,sizeof counts);
  assert(graphics_scanout_batch_layout(sent,twins,2,counts,capacity,&layout));
  assert(!graphics_scanout_share_sources(&layout,2));
  close(sockets[1]);
  graphics_stop();
  puts("掃描批次及保留像素的功能協商、來源與輪廓位址，以及逐區重試均通過。");
}

static unsigned batch_test_edges(const struct FrameSpec *f, struct GraphicsEdgePatch *patches,
                                 unsigned limit) {
  /* 中間的區域無輪廓，確認桌面知道哪些區塊仍須補畫。 */
  return f->x == 138 ? 0 : fill_test_edges(f, patches, limit);
}

static unsigned batch_reject_first_edges(const struct FrameSpec *f,
                                         struct GraphicsEdgePatch *patches,unsigned limit) {
  if (f->x != 13) return batch_test_edges(f,patches,limit);
  memset(patches,0xa5,limit*sizeof *patches);
  return limit+1;
}

static void assert_packed_pixels(const void *pixels, const uint32_t *expected,
                                 size_t count, unsigned bytes) {
  const uint8_t *actual = pixels;
  assert(actual);
  for (size_t i = 0; i < count; ++i)
    for (unsigned b = 0; b < bytes; ++b)
      assert(*actual++ == (uint8_t)(expected[i] >> (b * 8)));
}

static size_t discarded_edge_end;
static unsigned discard_single_edges(const struct FrameSpec *f,
                                     struct GraphicsEdgePatch *patches, unsigned limit) {
  (void)f;
  memset(patches, 0xa5, limit * sizeof *patches);
  discarded_edge_end = (const uint8_t *)(patches + limit) - shared;
  return 0;
}

static void check_packed_output(void) {
  const bool enabled = graphics_supports_packed_output();
  const struct Region regions[] = {{5,8,39,17}, {163,159,37,31}, {333,291,49,35}};
  for (unsigned bytes = 2; bytes <= 3; ++bytes) {
    unsigned output = enabled ? bytes : sizeof(uint32_t);
    for (unsigned rotation = 0; rotation < 360; rotation += 90) {
      for (unsigned doubled = 0; doubled < 2; ++doubled) {
        struct FrameSpec f = spec(rotation,doubled,2);
        if (!doubled) {
          f.w = f.dw = rotation % 180 ? H : W;
          f.h = f.dh = rotation % 180 ? W : H;
        }
        if (bytes == 3) f.format = (struct PixelFormat){264,136,8,0};
        f.layer_rgba |= graphics_color_flags(COLOR_FILTER_GRAYSCALE_INVERT,42);
        size_t count = (size_t)f.w * f.h;
        const uint32_t *pixels = graphics_frame(&f,source,layer,NULL,false);
        assert(pixels);
        memcpy(full,pixels,count * sizeof *full);
        f.layer_rgba |= bytes << GFX_OUTPUT_PACK_SHIFT;
        pixels = graphics_frame(&f,source,layer,NULL,false);
        assert_packed_pixels(pixels,full,count,output);
        struct Region areas[3];
        const uint32_t *batch[3];
        memcpy(areas,regions,sizeof areas);
        unsigned batched = graphics_frame_batch(&f,areas,3,source,layer,NULL,batch,NULL,NULL);
        assert(batched == (supports_batch ? 3u : 0u));
        for (unsigned i = 0; i < batched; ++i) {
          struct Region a = areas[i];
          for (unsigned y = 0; y < a.h; ++y)
            assert_packed_pixels((const uint8_t *)batch[i] + y * a.w * output,
                                 full + (size_t)(a.y + y) * f.dw + a.x, a.w, output);
        }
        for (unsigned i = 0; i < 3; ++i) {
          struct Region a = areas[i];
          struct FrameSpec tile = f;
          tile.x = a.x; tile.y = a.y; tile.w = a.w; tile.h = a.h;
          pixels = graphics_frame(&tile,source,layer,NULL,false);
          assert(pixels);
          for (unsigned y = 0; y < a.h; ++y)
            assert_packed_pixels((const uint8_t *)pixels + y * a.w * output,
                                 full + (size_t)(a.y + y) * f.dw + a.x, a.w, output);
        }
      }
    }
    if (!enabled || !supports_batch) continue;
    struct FrameSpec f = spec(0,false,0);
    f.w = f.dw = W;
    f.h = f.dh = H;
    struct Region areas[] = {{81,100,132,132}, {700,350,132,132}};
    const uint32_t *outputs[2];
    unsigned expected = supports_large_batch ? 2 : 0;
    assert(graphics_frame_batch(&f,areas,2,source,NULL,NULL,outputs,NULL,NULL) == expected);
    f.layer_rgba |= bytes << GFX_OUTPUT_PACK_SHIFT;
    assert(graphics_frame_batch(&f,areas,2,source,NULL,NULL,outputs,NULL,NULL) == 2);
  }
  if (enabled && supports_edges) {
    struct FrameSpec tile = spec(0,true,0);
    tile.format = (struct PixelFormat){181,86,5,0};
    tile.x = 12; tile.y = 89; tile.w = 109; tile.h = 93;
    size_t count = (size_t)tile.w * tile.h;
    const uint32_t *pixels = graphics_frame(&tile,source,NULL,NULL,false);
    assert(pixels);
    memcpy(full,pixels,count * sizeof *full);
    tile.layer_rgba |= 2 << GFX_OUTPUT_PACK_SHIFT;
    retained = (struct ByteRange){0};
    bool applied = true;
    pixels = graphics_frame_edges(&tile,source,NULL,NULL,discard_single_edges,&applied);
    assert(pixels && !applied && discarded_edge_end > (const uint8_t *)pixels - shared + count * 2);
    assert(retained.end == discarded_edge_end);
    assert_packed_pixels(pixels,full,count,2);
  }
  puts(enabled ? "16／24 位元共享畫格的四方向、全幅、區塊與批次逐像素一致。" :
                 "舊工作程序沿用 32 位元共享畫格，全幅、區塊及可用批次逐像素一致。");
}

static void check_batch_edges(void) {
  enum { REGIONS=3, WIDTH=95, HEIGHT=81 };
  const struct Region original[REGIONS] = {{13,9,WIDTH,HEIGHT},
      {138,131,WIDTH,HEIGHT},{285,363,WIDTH,HEIGHT}};
  uint32_t expected[GFX_DAMAGE_MAX_REGIONS][WIDTH*HEIGHT];
  unsigned checked = 0;
  for (unsigned rotation = 0; rotation < 360; rotation += 90) {
    for (unsigned scale = 2; scale <= 4; scale += 2) {
      for (unsigned variant = 0; variant < 3; ++variant) {
        struct FrameSpec f = spec(rotation,true,variant);
        if (scale == 4) {
          f.sw /= 2; f.sh /= 2;
          if (f.layer_pixels) f.layer_pixels = f.sw*f.sh;
        }
        f.layer_rgba |= graphics_color_flags(COLOR_FILTER_GRAYSCALE,42);
        for (unsigned i = 0; i < REGIONS; ++i) {
          struct Region a = original[i];
          struct FrameSpec region = f;
          region.x=a.x; region.y=a.y; region.w=a.w; region.h=a.h;
          bool applied;
          const uint32_t *pixels = graphics_frame_edges(&region,source,layer,NULL,batch_test_edges,&applied);
          assert(pixels && applied == (i != 1));
          memcpy(expected[i],pixels,sizeof expected[i]);
        }
        struct Region areas[REGIONS];
        memcpy(areas,original,sizeof areas);
        const uint32_t *pixels[REGIONS];
        bool applied[REGIONS] = {false};
        assert(graphics_frame_batch(&f,areas,REGIONS,source,layer,NULL,pixels,batch_test_edges,applied) == REGIONS);
        for (unsigned i = 0; i < REGIONS; ++i) {
          assert(applied[i] == (i != 1));
          assert(!memcmp(pixels[i],expected[i],sizeof expected[i]));
        }
        if (graphics_supports_packed_output()) {
          unsigned bytes = variant == 2 ? 2 : 3;
          f.layer_rgba |= bytes << GFX_OUTPUT_PACK_SHIFT;
          assert(graphics_frame_batch(&f,areas,REGIONS,source,layer,NULL,pixels,batch_test_edges,applied) == REGIONS);
          for (unsigned i = 0; i < REGIONS; ++i) {
            assert(applied[i] == (i != 1));
            assert_packed_pixels(pixels[i],expected[i],WIDTH*HEIGHT,bytes);
          }
        }
        ++checked;
      }
    }
  }
  struct FrameSpec f = spec(0,true,0);
  struct BatchLayout layout;
  const uint32_t too_many[REGIONS] = {GFX_MAX_EDGE_PATCHES+1,0,0};
  assert(!graphics_batch_edge_layout(&f,original,REGIONS,too_many,GFX_BATCH_MAX_BYTES,&layout));
  const uint32_t counts[REGIONS] = {0,2,0};
  f.dw--;
  assert(!graphics_batch_edge_layout(&f,original,REGIONS,counts,GFX_BATCH_MAX_BYTES,&layout));
  f.dw++;
  struct Region areas[REGIONS];
  memcpy(areas,original,sizeof areas);
  const uint32_t *pixels[REGIONS];
  bool applied[REGIONS] = {true,true,true};
  for (unsigned i = 0; i < REGIONS; ++i) {
    struct FrameSpec region = f;
    region.x=areas[i].x; region.y=areas[i].y; region.w=areas[i].w; region.h=areas[i].h;
    const uint32_t *pixels = graphics_frame_edges(&region,source,NULL,NULL,batch_reject_first_edges,&applied[i]);
    assert(pixels && applied[i] == (i == 2));
    memcpy(expected[i],pixels,sizeof expected[i]);
  }
  assert(graphics_frame_batch(&f,areas,REGIONS,source,NULL,NULL,pixels,batch_reject_first_edges,applied) == REGIONS);
  for (unsigned i = 0; i < REGIONS; ++i) {
    assert(applied[i] == (i == 2));
    assert(!memcmp(pixels[i],expected[i],sizeof expected[i]));
  }
  supports_batch_edges = false;
  assert(graphics_frame_batch(&f,areas,REGIONS,source,NULL,NULL,pixels,batch_test_edges,applied) == REGIONS);
  assert(!applied[0] && !applied[1] && !applied[2]);
  supports_batch_edges = true;
  struct Region all[GFX_DAMAGE_MAX_REGIONS] = {
      original[0], original[1], original[2], {407,213,WIDTH,HEIGHT}};
  const uint32_t *all_pixels[GFX_DAMAGE_MAX_REGIONS];
  bool all_applied[GFX_DAMAGE_MAX_REGIONS];
  for (unsigned i = 0; i < GFX_DAMAGE_MAX_REGIONS; ++i) {
    struct FrameSpec region = f;
    region.x = all[i].x; region.y = all[i].y; region.w = all[i].w; region.h = all[i].h;
    const uint32_t *rendered = graphics_frame_edges(&region,source,NULL,NULL,fill_test_edges,&all_applied[i]);
    assert(rendered && all_applied[i]);
    memcpy(expected[i],rendered,sizeof expected[i]);
  }
  assert(graphics_frame_batch(&f,all,GFX_DAMAGE_MAX_REGIONS,source,NULL,NULL,all_pixels,
                              fill_test_edges,all_applied) == GFX_DAMAGE_MAX_REGIONS);
  for (unsigned i = 0; i < GFX_DAMAGE_MAX_REGIONS; ++i)
    assert(all_applied[i] && !memcmp(all_pixels[i],expected[i],sizeof expected[i]));
  ++checked;
  printf("%u 組批次反鋸齒與逐區 Vulkan 逐像素一致，舊工作程序仍可使用一般批次。\n",checked);
}

static unsigned large_batch_probe_edge(const struct FrameSpec *f,struct GraphicsEdgePatch *patches,
                                       unsigned limit) {
  if (!limit) return 0;
  struct Region bounds = graphics_source_bounds(f);
  patches[0] = (struct GraphicsEdgePatch){
    .position=(bounds.x+bounds.w/2) | ((bounds.y+bounds.h/2)<<16),
    .rgb={0xa9453c,0x34827e,0x456bf1,0xce8a51}
  };
  return 1;
}

static void check_large_batch(void) {
  const bool enabled = supports_large_batch;
  for (unsigned rotation = 0; rotation < 360; rotation += 90) {
    struct FrameSpec f = spec(rotation,true,1);
    if (supports_color_filters && supports_warmth)
      f.layer_rgba |= graphics_color_flags(COLOR_FILTER_GRAYSCALE,22);
    struct DamageRegions update = {.count=2,.areas={
      graphics_project(&f,25,50,175,125),graphics_project(&f,440,310,610,382)
    }};
    struct BatchLayout layout;
    assert(!graphics_batch_layout(&f,update.areas,2,GFX_BATCH_MAX_BYTES,&layout));
    assert(graphics_batch_layout(&f,update.areas,2,GFX_LARGE_BATCH_MAX_BYTES,&layout));
    size_t bytes = layout.input_bytes+layout.output_bytes;
    assert(!graphics_batch_layout(&f,update.areas,2,bytes-1,&layout));
    const uint32_t *reference = graphics_frame(&f,source,layer,NULL,false);
    assert(reference);
    memcpy(full,reference,(size_t)f.dw*f.dh*sizeof *full);
    unsigned checksum = 0;
    supports_large_batch = false;
    assert(draw(f,update,true,NULL,full,0,&checksum) == 2);
    supports_large_batch = enabled;
    assert(draw(f,update,true,NULL,full,0,&checksum) == (enabled ? 1 : 2));
    const uint32_t *pixels[GFX_DAMAGE_MAX_REGIONS];
    assert(graphics_frame_batch(&f,update.areas,2,source,layer,NULL,pixels,NULL,NULL) == (enabled ? 2u : 0u));
    if (enabled && supports_packed_output) {
      struct FrameSpec packed = f;
      packed.layer_rgba |= 3u << GFX_OUTPUT_PACK_SHIFT;
      assert(graphics_frame_batch(&packed,update.areas,2,source,layer,NULL,pixels,NULL,NULL) == 2);
      for (unsigned i = 0; i < update.count; ++i) {
        struct Region a = update.areas[i];
        for (unsigned y = 0; y < a.h; ++y)
          assert_packed_pixels((const uint8_t *)pixels[i]+(size_t)y*a.w*3,
                               full+(size_t)(a.y+y)*f.dw+a.x,a.w,3);
      }
    }
    if (enabled && supports_batch_edges) {
      bool applied[GFX_DAMAGE_MAX_REGIONS] = {0};
      assert(graphics_frame_batch(&f,update.areas,2,source,layer,NULL,pixels,large_batch_probe_edge,applied) == 2);
      assert(applied[0] && applied[1]);
      for (unsigned i = 0; i < update.count; ++i) {
        struct Region a = update.areas[i];
        memcpy(full + (size_t)i * W * H,pixels[i],(size_t)a.w * a.h * sizeof *full);
      }
      for (unsigned i = 0; i < update.count; ++i) {
        struct Region a = update.areas[i];
        f.x=a.x; f.y=a.y; f.w=a.w; f.h=a.h;
        bool patched = false;
        const uint32_t *single = graphics_frame_edges(&f,source,layer,NULL,large_batch_probe_edge,&patched);
        assert(patched && single &&
               !memcmp(single,full + (size_t)i * W * H,(size_t)a.w * a.h * sizeof *single));
      }
    }
    f.x=f.y=0; f.w=f.dw; f.h=f.dh;
    update.areas[1] = graphics_project(&f,440,310,740,490);
    assert(!graphics_batch_layout(&f,update.areas,2,GFX_LARGE_BATCH_MAX_BYTES,&layout));
    assert(!graphics_frame_batch(&f,update.areas,2,source,layer,NULL,pixels,NULL,NULL));
  }
  puts("中型雙區域的四種旋轉、色彩調整、反鋸齒、額度及單區塊回退通過。");
}

static void bench_large_batch(void) {
  struct FrameSpec f = spec(90,true,1);
  struct DamageRegions update = {.count=2,.areas={
    graphics_project(&f,25,50,175,125),graphics_project(&f,440,310,610,382)
  }};
  for (unsigned round = 0; round < 7; ++round)
    for (unsigned side = 0; side < 2; ++side) {
      supports_large_batch = (round+side)%2;
      benchmark(f,&update,true,supports_large_batch ? 1 : 2,
                supports_large_batch ? "512KiB" : "256KiB");
    }
}

static void check_large_batch_declined(void) {
  int peer[2];
  assert(!socketpair(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0,peer));
  struct GraphicsReply hello = {.abi=GRAPHICS_ABI,.device="test"};
  hello.device[GFX_CAPABILITIES_BYTE] = GFX_CAP_UI_BATCH;
  hello.device[GFX_LARGE_BATCH_BYTE] = (char)GFX_EXTENSION_LARGE_BATCH;
  assert(accept_worker(&hello) && supports_large_batch);
  connection = peer[0];
  capacity = GFX_LARGE_BATCH_MAX_BYTES;
  shared = mmap(NULL,capacity,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
  assert(shared != MAP_FAILED);
  pid_t responder = fork();
  assert(responder >= 0);
  if (!responder) {
    close(peer[0]);
    const uint32_t statuses[] = {GFX_RETRY_TILES,GFX_OK};
    for (unsigned i=0;i<sizeof statuses/sizeof *statuses;i++) {
      struct GraphicsRequest request;
      assert(recv(peer[1],&request,sizeof request,0) == sizeof request);
      assert(request.op == GFX_UI_BATCH && request.count == 2);
      assert(send(peer[1],&statuses[i],sizeof statuses[i],MSG_NOSIGNAL) == sizeof statuses[i]);
    }
    _exit(0);
  }
  close(peer[1]);
  struct FrameSpec f = spec(90,true,0);
  struct Region medium[] = {graphics_project(&f,25,50,175,125),graphics_project(&f,440,310,610,382)};
  const uint32_t *pixels[GFX_DAMAGE_MAX_REGIONS];
  assert(!graphics_frame_batch(&f,medium,2,source,NULL,NULL,pixels,NULL,NULL));
  assert(!supports_large_batch && supports_batch && connection >= 0);
  assert(!graphics_frame_batch(&f,medium,2,source,NULL,NULL,pixels,NULL,NULL));
  struct DamageRegions small = regions(&f,2);
  assert(graphics_frame_batch(&f,small.areas,2,source,NULL,NULL,pixels,NULL,NULL) == 2);
  int status;
  assert(waitpid(responder,&status,0) == responder && WIFEXITED(status) && !WEXITSTATUS(status));
  graphics_stop();
  puts("擴充配置被拒絕後，合成器仍可使用原有的小區域批次。");
}

/* 以逐組配置為基準，核對部分批次的優先順序及對齊邊界。 */
static void check_batch_selection(void) {
  for (unsigned rotation = 0; rotation < 360; rotation += 90)
    for (unsigned scale = 0; scale < 2; ++scale) {
      struct FrameSpec f = spec(rotation,scale,0);
      for (unsigned count = 2; count <= GFX_DAMAGE_MAX_REGIONS; ++count) {
        struct DamageRegions r = regions(&f,count);
        for (unsigned i = 0; i < count; ++i) {
          struct Region saved = r.areas[i];
          r.areas[i] = (struct Region){80,80,400,400};
          for (size_t limit = 511; limit <= GFX_BATCH_MAX_BYTES; limit = limit % 256 ? limit+1 : limit+255) {
            struct Region selected[GFX_DAMAGE_MAX_REGIONS], expected[GFX_DAMAGE_MAX_REGIONS];
            struct BatchLayout layout, reference;
            unsigned best = 0, used = 1;
            for (unsigned mask = 1; mask < (1u << count); ++mask) {
              unsigned size = (unsigned)__builtin_popcount(mask);
              if (size <= used) continue;
              select_areas(r.areas,count,mask,expected);
              size_t cap = size == count || limit < 128*1024 ? limit : 128*1024;
              if (graphics_batch_layout(&f,expected,size,cap,&reference)) {
                used = size;
                best = mask;
              }
            }
            assert(select_batch(&f,r.areas,count,limit,selected,&layout) == best);
            if (!best) continue;
            select_areas(r.areas,count,best,expected);
            assert(!memcmp(selected,expected,used*sizeof *selected));
            assert(graphics_batch_layout(&f,expected,used,limit,&reference));
            assert(layout.input_bytes == reference.input_bytes && layout.output_bytes == reference.output_bytes);
            for (unsigned j = 0; j < used; ++j) {
              assert(layout.tiles[j].input_offset == reference.tiles[j].input_offset);
              assert(layout.tiles[j].output_offset == reference.tiles[j].output_offset);
            }
          }
          r.areas[i] = saved;
        }
      }
    }
}

int main(int argc, char **argv) {
  assert(argc == 2 || (argc == 3 && (!strcmp(argv[2], "--legacy") || !strcmp(argv[2], "--packed-only") ||
                                    !strcmp(argv[2], "--large-only"))));
  check_batch_selection();
  check_layer_copy();
  check_mixed_tiles();
  check_layer_runs();
  check_full_layer_upload();
  check_partial_layer_upload();
  check_ui_panel_packet();
  check_scanout_packet();
  check_large_batch_declined();
  if (argc == 2 && !strcmp(argv[1],"--protocol-only")) return 0;
  bool batch = argc == 2 || strcmp(argv[2], "--legacy");
  open_worker(argv[1]);
  assert(graphics_supports_tiles() && supports_batch == batch);
  fill();
  if (argc == 3 && !strcmp(argv[2],"--large-only")) {
    struct FrameSpec f = spec(90,true,1);
    struct DamageRegions small = regions(&f,2);
    compare(&f,&small,1);
    check_large_batch();
    if (supports_large_batch) bench_large_batch();
    graphics_stop();
    return 0;
  }
  check_packed_output();
  if (batch) check_large_batch();
  if (argc == 3 && batch) {
    if (supports_batch_edges) check_batch_edges();
    graphics_stop();
    assert(!graphics_supports_packed_output());
    return 0;
  }
  check_exact_source(batch);
  check_large_native_tiles();
  check_large_tile_outside_layer();
  check_scaled_layer_tile();
  check_layer_range_tiles();
  check_adjacent_window_updates(batch);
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
    /* 下列案例專測原有小批次的拆分與共用規則。 */
    supports_large_batch = false;
    check_shared_sources();
    if (supports_batch_edges) check_batch_edges();
    check_batch_after_idle();
    struct FrameSpec frame = spec(90, true, 1);
    struct DamageRegions update = regions(&frame, 4);
    struct BatchLayout layout;
    assert(graphics_batch_layout(&frame, update.areas, update.count, GFX_BATCH_MAX_BYTES,&layout));
    for (unsigned i = 0; i < update.count; i++)
      assert(!(layout.tiles[i].input_offset % GFX_BATCH_ALIGNMENT) &&
             !(layout.tiles[i].output_offset % GFX_BATCH_ALIGNMENT));
    update.areas[0].x = frame.dw;
    const uint32_t *invalid[GFX_DAMAGE_MAX_REGIONS];
    struct DamageRegions original = update;
    assert(!graphics_frame_batch(&frame,update.areas,update.count,source,layer,NULL,invalid,NULL,NULL));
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
