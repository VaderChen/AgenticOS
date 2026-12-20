/* 將真實 Vulkan 掃描結果讀回，核對批次送件、輪廓與未更新區域。 */
#undef NDEBUG
#include <assert.h>
#include "../linux/graphics/gpu.c"

static PFN_vkCmdCopyBufferToImage copy_to_image;
static PFN_vkQueueSubmit queue_submit;
static PFN_vkCmdDispatch dispatch;
static unsigned dispatches;
static unsigned copies, copied_regions, submissions;

static VKAPI_ATTR void VKAPI_CALL count_dispatch(VkCommandBuffer cmd,uint32_t x,uint32_t y,uint32_t z) {
  ++dispatches;
  dispatch(cmd,x,y,z);
}

static VKAPI_ATTR void VKAPI_CALL count_copy(VkCommandBuffer cmd,VkBuffer src,VkImage dst,
                                             VkImageLayout layout,uint32_t count,const VkBufferImageCopy *regions) {
  ++copies;
  copied_regions += count;
  copy_to_image(cmd,src,dst,layout,count,regions);
}

static VKAPI_ATTR VkResult VKAPI_CALL count_submit(VkQueue queue,uint32_t count,
                                                   const VkSubmitInfo *info,VkFence fence) {
  submissions += count;
  return queue_submit(queue,count,info,fence);
}

static void local_scanout(struct Gpu *gpu,unsigned w,unsigned h) {
  /* 測試以同一個佇列家族擁有本機圖像。正式掃描仍由 KMS 匯入 DMA-BUF。 */
  gpu->dma_queue = gpu->family;
  for (unsigned i = 0; i < GFX_SCANOUT_SLOTS; ++i) {
    struct ScanoutImage *slot = &gpu->scanout[i];
    assert(image_create(gpu,&slot->image,w,h,VK_FORMAT_B8G8R8A8_UNORM,
                        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                        VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_IMAGE_ASPECT_COLOR_BIT));
    slot->width = w;
    slot->height = h;
  }
}

static void read_image(struct Gpu *gpu,unsigned slot,struct Buffer *readback,uint32_t *pixels) {
  struct ScanoutImage *target = &gpu->scanout[slot];
  size_t bytes = (size_t)target->width * target->height * sizeof *pixels;
  VkImageMemoryBarrier barrier = {INFO(IMAGE_MEMORY_BARRIER),
    .srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT,
    .oldLayout=VK_IMAGE_LAYOUT_GENERAL,.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
    .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
    .image=target->image.handle,.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
  assert(begin(gpu,gpu->commands));
  gpu->CmdPipelineBarrier(gpu->commands,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                          0,0,NULL,0,NULL,1,&barrier);
  VkBufferImageCopy region = scanout_copy((struct Region){0,0,target->width,target->height},0);
  gpu->CmdCopyImageToBuffer(gpu->commands,target->image.handle,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            readback->handle,1,&region);
  barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  barrier.dstAccessMask = 0;
  barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
  gpu->CmdPipelineBarrier(gpu->commands,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                          0,0,NULL,0,NULL,1,&barrier);
  assert(submit(gpu,gpu->commands,gpu->fence,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT));
  assert(wait_readback(gpu,gpu->fence,readback,0,bytes));
  memcpy(pixels,readback->mapped,bytes);
}

static void crop(const struct FrameSpec *frame,struct Region tile,const uint32_t *full,uint32_t *out) {
  for (unsigned row = 0; row < tile.h; ++row) {
    memcpy(out,full + (size_t)(tile.y+row)*frame->sw + tile.x,tile.w*sizeof *out);
    out += tile.w;
  }
}

static void draw_tile(struct Gpu *gpu,unsigned slot,const struct FrameSpec *frame,
                      const uint32_t *source,uint32_t *input,bool dma) {
  struct Region tile = graphics_source_tile(frame);
  crop(frame,tile,source,input);
  assert(gpu_scanout_tile(gpu,slot,frame,&tile,input,0,dma) == GFX_OK);
}

static void fill_source(struct FrameSpec frame,uint32_t *source,unsigned phase,bool dma) {
  for (unsigned y = 0; y < frame.sh; ++y) {
    for (unsigned x = 0; x < frame.sw; ++x) {
      uint32_t rgb = ((x*9817+y*5137) ^ (phase*0xa3367du)) & 0xffffffu;
      if (y < frame.bar_height) rgb = (rgb >> 2 & 0x3f3f3fu) | 0x80000000u;
      else if (dma && (x+y)%3 != 0) rgb = GFX_LAYER_TAG + (x+y+phase*3)%frame.layer_pixels;
      source[(size_t)y*frame.sw+x] = rgb;
    }
  }
}

static void wait_double_pipeline(struct Gpu *gpu,const struct FrameSpec *frame) {
  for (unsigned i = 0; i < PANEL_STABLE_FRAMES; ++i) prepare_double(gpu,frame,false);
  for (unsigned i = 0; gpu->join_double && i < 5000; ++i) {
    const struct timespec interval = {.tv_nsec=1000000};
    nanosleep(&interval,NULL);
    collect_double(gpu);
  }
  assert(prepare_double(gpu,frame,false) && !gpu->join_double);
}

static void verify_rgb_batch(struct Gpu *gpu,struct FrameSpec frame,struct Buffer *readback,
                             uint32_t *source,uint32_t *packed,uint32_t *shown) {
  const struct Region areas[]={{9,23,79,61},{96,41,123,69},{221,75,73,91},{3,170,96,17}};
  const size_t bytes=(size_t)frame.dw*frame.dh*4;
  fill_source(frame,source,0,false);
  draw_tile(gpu,0,&frame,source,packed,false);
  struct BatchLayout layout;
  assert(graphics_scanout_batch_layout(&frame,areas,4,NULL,bytes,&layout));
  memset(packed,0xcd,layout.input_bytes);
  for(unsigned i=0;i<4;++i){
    struct Region a=areas[i];
    uint32_t *dst=packed+layout.tiles[i].input_offset/4;
    for(unsigned y=0;y<a.h;y++)for(unsigned x=0;x<a.w;x++){
      unsigned at=(y+a.y)*frame.dw+x+a.x;
      source[at]=(at*32771u)&0xffffffu;
      dst[y*a.w+x]=source[at] | (at<<24);
    }
  }
  dispatches=copies=copied_regions=submissions=0;
  assert(gpu_scanout_batch(gpu,0,&frame,areas,4,&layout,(const uint8_t *)packed,false)==GFX_OK);
  assert(!dispatches && !gpu->device_dst.capacity && copies==1 && copied_regions==4 && submissions==1);
  read_image(gpu,0,readback,shown);
  assert(!memcmp(shown,source,bytes));
  /* 任何一塊需要狀態列取樣，即使其他三塊仍可直送，也要整批重走合成。 */
  frame.bar_height=30;
  assert(graphics_scanout_batch_layout(&frame,areas,4,NULL,bytes,&layout));
  for(unsigned i=0;i<4;++i)
    crop(&frame,layout.tiles[i].source,source,packed+layout.tiles[i].input_offset/4);
  assert(gpu_scanout_batch(gpu,0,&frame,areas,4,&layout,(const uint8_t *)packed,false)==GFX_OK);
  assert(dispatches==4 && gpu->device_dst.capacity);
  puts("原尺寸四區 RGB 含高位元組、填充與未更新區均正確，無額外目標配置，跨狀態列時回退合成。");
}

/* 以清除高位元組的原色作參考，取樣邊界故意保留不同內容，核對整張圖像。 */
static void verify_rgb_crops(struct Gpu *gpu,struct FrameSpec frame,struct Buffer *readback,
                             uint32_t *source,uint32_t *packed,uint32_t *shown,uint32_t *expected) {
  const struct Region areas[]={{0,0,1,1},{37,4,39,3},{91,13,117,42},{329,222,55,34}};
  const size_t bytes=(size_t)frame.dw*frame.dh*4;
  /* 用戶端可先解析圖層，保留原本的 RGBA 格式旗標。 */
  const unsigned flags[]={0,GFX_EXACT_SOURCE,GFX_LAYER_RGBA,GFX_LAYER_RGBA|GFX_EXACT_SOURCE};
  for (unsigned i_flag=0;i_flag<sizeof flags/sizeof flags[0];++i_flag) {
    frame.layer_rgba=flags[i_flag];
    frame.bar_height=19;
    fill_source(frame,source,i_flag,false);
    for (size_t i=0;i<bytes/4;i++) {
      expected[i]=source[i]&0xffffffu;
      source[i]=expected[i] | (i < (size_t)frame.bar_height*frame.dw ? 0xff000000u : (uint32_t)i<<24);
    }
    draw_tile(gpu,0,&frame,source,packed,false);
    for (unsigned i=0;i<4;i++) {
      struct Region a=areas[i];
      struct FrameSpec part=frame;
      part.x=a.x;part.y=a.y;part.w=a.w;part.h=a.h;
      for (unsigned y=0;y<a.h;y++) for (unsigned x=0;x<a.w;x++) {
        unsigned pos=(a.y+y)*frame.dw+a.x+x;
        source[pos]^=0x753b21u;
        expected[pos]=source[pos]&0xffffffu;
      }
      free_buffer(gpu,&gpu->src);
      dispatches=copies=submissions=0;
      draw_tile(gpu,0,&part,source,packed,false);
      assert(!dispatches && copies==1 && submissions==1 && gpu->src.capacity==(size_t)a.w*a.h*4);
      read_image(gpu,0,readback,shown);
      assert(!memcmp(shown,expected,bytes));
    }
    struct BatchLayout layout;
    assert(graphics_scanout_batch_layout(&frame,areas,4,NULL,bytes,&layout));
    for (unsigned i=0;i<4;i++) {
      struct Region a=areas[i];
      unsigned pos=a.y*frame.dw+a.x;
      source[pos]^=0xa0a8d3u;
      expected[pos]=source[pos]&0xffffffu;
      crop(&frame,layout.tiles[i].source,source,packed+layout.tiles[i].input_offset/4);
    }
    free_buffer(gpu,&gpu->src);
    dispatches=copies=submissions=0;
    assert(gpu_scanout_batch(gpu,0,&frame,areas,4,&layout,(const uint8_t *)packed,false)==GFX_OK);
    assert(!dispatches && copies==1 && submissions==1 && gpu->src.capacity==layout.gpu_output_bytes);
    read_image(gpu,0,readback,shown);
    assert(!memcmp(shown,expected,bytes));
    /* 狀態列最後一行只要有一個半透明像素，即需重新讀取下方畫面。 */
    source[18*frame.dw+207]=0x7f123456u;
    crop(&frame,layout.tiles[2].source,source,packed+layout.tiles[2].input_offset/4);
    dispatches=0;
    assert(gpu_scanout_batch(gpu,0,&frame,areas,4,&layout,(const uint8_t *)packed,false)==GFX_OK);
    assert(dispatches==4);
    read_image(gpu,0,readback,shown);
    assert(gpu_compose(gpu,&frame,source,expected));
    assert(!memcmp(shown,expected,bytes));
  }
  puts("單點、取樣外框、非零高位元組和不透明狀態列可直接傳輸，單點半透明時整批回退，逐像素一致。");
}

static void verify_retained_patches(struct Gpu *gpu,const struct FrameSpec *full,struct Buffer *readback,
                                    uint32_t *source,uint32_t *packed,uint32_t *expected,uint32_t *shown) {
  const struct Region changes[][2] = {
    {{9,23,76,61}},
    {{36,42,80,38},{181,141,40,29}},
    {{195,152,73,43}},
  };
  const unsigned counts[] = {1,2,1};
  size_t bytes = (size_t)full->dw*full->dh*sizeof *source;
  fill_source(*full,source,0,false);
  for (unsigned slot = 0; slot < GFX_SCANOUT_SLOTS; ++slot) draw_tile(gpu,slot,full,source,packed,false);

  for (unsigned step = 0; step < sizeof counts/sizeof counts[0]; ++step) {
    unsigned slot = step%GFX_SCANOUT_SLOTS, count = counts[step];
    const struct Region *areas = changes[step];
    struct BatchLayout layout;
    assert(graphics_scanout_batch_layout(full,areas,count,NULL,bytes,&layout));
    memset(packed,0,layout.input_bytes);
    for (unsigned i = 0; i < count; ++i) {
      struct Region area = areas[i];
      for (unsigned y = area.y; y < area.y+area.h; ++y)
        for (unsigned x = area.x; x < area.x+area.w; ++x)
          source[(size_t)y*full->sw+x] = 0x1e3d5fu*(step+1);
    }
    for (unsigned i = 0; i < count; ++i) {
      const struct BatchTile *tile = &layout.tiles[i];
      crop(full,tile->source,source,packed+tile->input_offset/sizeof *packed);
    }
    copies = copied_regions = submissions = dispatches = 0;
    assert(gpu_scanout_patches(gpu,slot,full,areas,count,&layout,(const uint8_t *)packed,false,step!=0)==GFX_OK);
    assert(dispatches==(gpu->scanout_patches.pixels[slot].mapped ? 0 : count));
    assert(copies == (step ? 2u : 1u) && copied_regions == count+(step ? counts[step-1] : 0) && submissions == 1);
    assert(gpu_scanout_patches(gpu,slot,full,areas,count,&layout,(const uint8_t *)packed,false,true)==GFX_RETRY_TILES);
    read_image(gpu,slot,readback,shown);
    assert(gpu_compose(gpu,full,source,expected) && !memcmp(expected,shown,bytes));
  }
  struct BatchLayout layout;
  assert(graphics_scanout_batch_layout(full,changes[0],1,NULL,bytes,&layout));
  gpu_idle(gpu);
  for (unsigned i = 0; i < GFX_SCANOUT_SLOTS; ++i)
    assert(!gpu->scanout_patches.pixels[i].capacity && gpu->scanout[i].initialized);
  assert(gpu_scanout_patches(gpu,1,full,changes[0],1,&layout,(const uint8_t *)packed,false,true)==GFX_RETRY_TILES);
  draw_tile(gpu,1,full,source,packed,false);
  read_image(gpu,1,readback,shown);
  assert(!memcmp(expected,shown,bytes));
  puts("保留的掃描區塊可交替重用，重疊處以新畫格為準，閒置回收後可完整補繪。");
}

/* 用真實 Vulkan 緩衝模擬匯入完成後的 WebView。另一個掃描圖像使用先在 CPU
   解出的原色，核對非零起點、非連續列、色序、旋轉、縮放、整批回退及更新區外。 */
static void verify_imported_views(struct Gpu *g,struct Buffer *readback,uint32_t *refs,uint32_t *packed,
                                  uint32_t *rgb,uint32_t *expected,uint32_t *actual) {
  const struct Region areas[] = {{23,15,141,141},{200,43,156,154}};
  const unsigned w=g->scanout[0].width,h=g->scanout[0].height;
  const size_t bytes=(size_t)w*h*4;
  unsigned cases=0;
  for (unsigned rotation=0;rotation<360;rotation+=90) {
    for (unsigned scale=0;scale<3;scale++) {
      unsigned sw=rotation%180?h:w,sh=rotation%180?w:h;
      if (scale==1) { sw=sw*3/5; sh=sh*3/5; }
      if (scale==2) { sw/=2; sh/=2; }
      struct FrameSpec plain={.sw=sw,.sh=sh,.dw=w,.dh=h,.w=w,.h=h,.rotation=rotation,
        .format={264,136,8,0},.layer_rgba=GFX_EXACT_SOURCE};
      struct FrameSpec frame=plain;
      g->dma_count=frame.layer_pixels=sw*sh;
      assert(buffer(g,&g->dma_pixels,sw*sh*4,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT));
      if (scale==2) wait_double_pipeline(g,&plain);
      struct BatchLayout layout;
      assert(graphics_scanout_batch_layout(&frame,areas,2,NULL,bytes,&layout));
      for (unsigned rgba=0;rgba<=1;rgba++) {
        g->dma_rgba=rgba;
        memset(rgb,0,sw*sh*4);
        for (unsigned slot=0;slot<2;slot++) draw_tile(g,slot,&plain,rgb,packed,false);
        for (unsigned i=0;i<sw*sh;i++) {
          refs[i]=GFX_LAYER_TAG+i;
          uint32_t p=(i*0x23705bu) | ((i%7==0)?0xfe000000u:0);
          ((uint32_t *)g->dma_pixels.mapped)[i]=p;
          rgb[i]=rgba ? __builtin_bswap32(p)>>8 : p&0xffffffu;
        }
        assert(sync_memory(g,&g->dma_pixels,sw*sh*4,true));
        for (unsigned covered=0;covered<=1;covered++) {
          if (covered) {
            struct Region a=layout.tiles[1].source;
            unsigned i=(a.y+a.h/2)*sw+a.x+a.w/2;
            refs[i]=rgb[i]=0x102030;
          }
          for (unsigned i=0;i<2;i++) {
            struct FrameSpec part=plain;
            part.x=areas[i].x; part.y=areas[i].y; part.w=areas[i].w; part.h=areas[i].h;
            draw_tile(g,0,&part,rgb,packed,false);
          }
          read_image(g,0,readback,expected);
          for (unsigned i=0;i<2;i++) {
            const struct BatchTile *tile=&layout.tiles[i];
            crop(&frame,tile->source,refs,packed+tile->input_offset/4);
          }
          free_buffer(g,&g->src);
          assert(gpu_scanout_batch(g,1,&frame,areas,2,&layout,(const uint8_t *)packed,true)==GFX_OK);
          assert((g->src.capacity!=0)==covered);
          read_image(g,1,readback,actual);
          assert(!memcmp(actual,expected,bytes));
          cases++;
          for (unsigned i=0;i<2;i++) {
            const struct BatchTile *tile=&layout.tiles[i];
            struct FrameSpec part=frame;
            part.x=areas[i].x; part.y=areas[i].y; part.w=areas[i].w; part.h=areas[i].h;
            free_buffer(g,&g->src);
            assert(gpu_compose_dma(g,&part,&tile->source,packed+tile->input_offset/4,actual,0)==GFX_OK);
            assert((g->src.capacity!=0)==(covered && i==1));
            for (unsigned y=0;y<part.h;y++)
              assert(!memcmp(actual+y*part.w,expected+(y+part.y)*w+part.x,part.w*4));
            cases++;
          }
        }
      }
    }
  }
  printf("WebView 匯入後的局部更新與批次掃描符合原色參考，共 %u 組。\n",cases);
}

int main(void) {
  enum { WIDTH=384, HEIGHT=256, PIXELS=WIDTH*HEIGHT, PALETTE=17 };
  const struct Region areas[] = {{3,1,47,15},{253,17,41,39},{76,94,89,113},{291,218,61,23}};
  const unsigned count = sizeof areas / sizeof areas[0];
  struct Gpu *gpu = gpu_open(true);
  assert(gpu);
  local_scanout(gpu,WIDTH,HEIGHT);
  copy_to_image = gpu->CmdCopyBufferToImage;
  queue_submit = gpu->QueueSubmit;
  gpu->CmdCopyBufferToImage = count_copy;
  gpu->QueueSubmit = count_submit;
  dispatch = gpu->CmdDispatch;
  gpu->CmdDispatch = count_dispatch;

  const size_t bytes = PIXELS*sizeof(uint32_t);
  struct Buffer readback = {0};
  assert(buffer(gpu,&readback,bytes,VK_BUFFER_USAGE_TRANSFER_DST_BIT));
  uint32_t *source = malloc(bytes), *packed = malloc(bytes);
  uint32_t *before = malloc(bytes), *tiles = malloc(bytes), *batched = malloc(bytes);
  assert(source && packed && before && tiles && batched);

  struct FrameSpec rgb = {.sw=WIDTH,.sh=HEIGHT,.dw=WIDTH,.dh=HEIGHT,
    .format={264,136,8,0},.layer_rgba=GFX_EXACT_SOURCE,.w=WIDTH,.h=HEIGHT};
  for (unsigned i=0;i<PIXELS;++i) source[i]=(i*7919u)&0xffffffu;
  draw_tile(gpu,0,&rgb,source,packed,false);
  assert(!gpu->device_dst.capacity);
  read_image(gpu,0,&readback,tiles);
  assert(!memcmp(tiles,source,bytes));
  verify_rgb_batch(gpu,rgb,&readback,source,packed,tiles);
  free_buffer(gpu,&gpu->device_dst);
  source[PIXELS/2] |= 0xfe000000u;
  dispatches=0;
  draw_tile(gpu,0,&rgb,source,packed,false);
  assert(!dispatches && !gpu->device_dst.capacity);
  read_image(gpu,0,&readback,tiles);
  source[PIXELS/2] &= 0xffffffu;
  assert(!memcmp(tiles,source,bytes));
  verify_rgb_crops(gpu,rgb,&readback,before,packed,tiles,batched);
  draw_tile(gpu,0,&rgb,source,packed,false);

  /* 連續圖層允許非零起點。若中間有遮擋，必須重新上傳並保留該像素。 */
  enum { OFFSET=37 };
  struct FrameSpec imported = rgb;
  imported.h = HEIGHT - 1;
  imported.layer_pixels = gpu->dma_count = PIXELS;
  gpu->dma_rgba = false;
  assert(buffer(gpu,&gpu->dma_pixels,bytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT));
  memcpy((uint32_t *)gpu->dma_pixels.mapped+OFFSET,source,bytes-WIDTH*4);
  assert(sync_memory(gpu,&gpu->dma_pixels,bytes,true));
  for (unsigned i=0;i<PIXELS;++i) before[i]=GFX_LAYER_TAG+OFFSET+i;
  free_buffer(gpu,&gpu->src);
  draw_tile(gpu,0,&imported,before,packed,true);
  assert(!gpu->src.capacity);
  read_image(gpu,0,&readback,tiles);
  assert(!memcmp(tiles,source,bytes));
  before[PIXELS/2]=source[PIXELS/2]=0x123456;
  draw_tile(gpu,0,&imported,before,packed,true);
  assert(gpu->src.capacity);
  read_image(gpu,0,&readback,tiles);
  assert(!memcmp(tiles,source,bytes));

  /* 從有遮擋切回直讀，確認來源緩衝在觀察期後釋放，既有掃描結果不變。 */
  free_buffer(gpu,&gpu->src);
  assert(prepare_source(gpu,1600u*900*4,false));
  before[PIXELS/2]=GFX_LAYER_TAG+OFFSET+PIXELS/2;
  struct FrameSpec part=imported;
  part.x=17; part.y=24; part.w=201; part.h=137;
  for (unsigned i=0;i<59;i++) draw_tile(gpu,0,&part,before,packed,true);
  assert(gpu->src.capacity==1600u*900*4);
  draw_tile(gpu,0,&part,before,packed,true);
  assert(!gpu->src.capacity);
  read_image(gpu,0,&readback,tiles);
  /* 上次遮擋在左側第一欄，本次更新未包含該欄。 */
  assert(tiles[PIXELS/2]==0x123456);
  assert(!memcmp(tiles,source,bytes));
  verify_imported_views(gpu,&readback,before,packed,source,tiles,batched);

  assert(buffer(gpu,&gpu->dma_pixels,PALETTE*sizeof(uint32_t),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT));
  for (unsigned i = 0; i < PALETTE; ++i) ((uint32_t *)gpu->dma_pixels.mapped)[i] = i*0xb7281u;
  assert(sync_memory(gpu,&gpu->dma_pixels,PALETTE*sizeof(uint32_t),true));
  gpu->dma_count = PALETTE;
  gpu->dma_rgba = true;
  for (unsigned rotation = 0; rotation < 360; rotation += 90) {
    for (unsigned scale = 0; scale < 3; ++scale) {
      bool quarter = rotation == 90 || rotation == 270;
      struct FrameSpec frame = {.sw=quarter ? HEIGHT : WIDTH,.sh=quarter ? WIDTH : HEIGHT,
        .dw=WIDTH,.dh=HEIGHT,.rotation=rotation,.format={264,136,8,0},.bar_height=11,
        .layer_rgba=GFX_EXACT_SOURCE,.w=WIDTH,.h=HEIGHT};
      uint32_t edge_counts[] = {0,0,0,0};
      if (scale == 1) {
        frame.sw /= 2;
        frame.sh /= 2;
        edge_counts[1] = edge_counts[2] = 1;
        wait_double_pipeline(gpu,&frame);
      } else if (scale == 2) {
        frame.sw = frame.sw * 3 / 5;
        frame.sh = frame.sh * 3 / 5;
      }
      struct BatchLayout layout;
      assert(graphics_scanout_batch_layout(&frame,areas,count,edge_counts,bytes,&layout));
      assert(!graphics_scanout_batch_layout(&frame,areas,count,edge_counts,layout.input_bytes-1,&layout));
      const struct Region overlap[] = {areas[0],{17,3,13,10}};
      assert(!graphics_scanout_batch_layout(&frame,overlap,2,NULL,bytes,&layout));
      assert(graphics_scanout_batch_layout(&frame,areas,count,edge_counts,bytes,&layout));
      for (unsigned dma = 0; dma <= 1; ++dma) {
        frame.layer_pixels = dma ? PALETTE : 0;
        fill_source(frame,source,0,dma);
        for (unsigned slot = 0; slot < GFX_SCANOUT_SLOTS; ++slot)
          draw_tile(gpu,slot,&frame,source,packed,dma);
        read_image(gpu,0,&readback,before);
        fill_source(frame,source,1,dma);

        memset(packed,0,layout.input_bytes);
        copies = copied_regions = submissions = 0;
        for (unsigned i = 0; i < count; ++i) {
          struct FrameSpec region = frame;
          region.x=areas[i].x; region.y=areas[i].y; region.w=areas[i].w; region.h=areas[i].h;
          const struct BatchTile *tile = &layout.tiles[i];
          uint32_t *input = packed + tile->input_offset / sizeof *packed;
          crop(&region,tile->source,source,input);
          if (tile->edges) {
            struct Region logical = graphics_source_bounds(&region);
            unsigned x=logical.x+logical.w/2, y=logical.y+logical.h/2;
            struct GraphicsEdgePatch patch = {x | y<<16,{0x1248ab,0x559a21,0xace03f,0x23d8a6}};
            memcpy(input + (size_t)tile->source.w*tile->source.h,&patch,sizeof patch);
          }
          assert(gpu_scanout_tile(gpu,0,&region,&tile->source,input,tile->edges,dma) == GFX_OK);
        }
        assert(copies == count && copied_regions == count && submissions == count);
        copies = copied_regions = submissions = 0;
        assert(gpu_scanout_batch(gpu,1,&frame,areas,count,&layout,(const uint8_t *)packed,dma) == GFX_OK);
        assert(copies == 1 && copied_regions == count && submissions == 1);

        read_image(gpu,0,&readback,tiles);
        read_image(gpu,1,&readback,batched);
        assert(!memcmp(tiles,batched,bytes));
        assert(tiles[HEIGHT/2*WIDTH+WIDTH/2] == before[HEIGHT/2*WIDTH+WIDTH/2]);
        assert(tiles[(size_t)(areas[2].y+5)*WIDTH+areas[2].x+5] !=
               before[(size_t)(areas[2].y+5)*WIDTH+areas[2].x+5]);
      }
    }
  }
  // 以各自裁切的結果作基準，核對共享來源和保留區塊，涵蓋旋轉、非整數縮放及 DMA。
  unsigned shared_cases=0;
  for (unsigned rotation=0;rotation<360;rotation+=90) {
    bool quarter=rotation%180!=0;
    for (unsigned scaled=0;scaled<4;++scaled) {
      struct FrameSpec frame={.sw=quarter?HEIGHT:WIDTH,.sh=quarter?WIDTH:HEIGHT,
        .dw=WIDTH,.dh=HEIGHT,.rotation=rotation,.format={264,136,8,0},.bar_height=32,
        .layer_rgba=GFX_EXACT_SOURCE,.w=WIDTH,.h=HEIGHT};
      if (scaled==1) { frame.sw=frame.sw*3/5; frame.sh=frame.sh*3/5; }
      // 整數放大時若輪廓探測為空，也會共用來源。
      if (scaled>=2) { frame.sw/=1u<<(scaled-1); frame.sh/=1u<<(scaled-1); }
      struct Region bands[]={graphics_project(&frame,0,0,frame.sw,9),
                             graphics_project(&frame,0,10,frame.sw,20),
                             graphics_project(&frame,0,21,frame.sw,32)};
      struct BatchLayout layout;
      assert(graphics_scanout_batch_layout(&frame,bands,3,NULL,bytes,&layout));
      size_t uncompressed=layout.input_bytes;
      assert(graphics_scanout_share_sources(&layout,3) && layout.input_bytes<uncompressed);
      for (unsigned dma=0;dma<2;++dma) {
        frame.layer_pixels=dma?PALETTE:0;
        fill_source(frame,source,0,dma);
        for (unsigned slot=0;slot<2;++slot) draw_tile(gpu,slot,&frame,source,packed,dma);
        fill_source(frame,source,1,dma);
        for (unsigned i=0;i<3;++i) {
          struct FrameSpec part=frame;
          part.x=bands[i].x; part.y=bands[i].y; part.w=bands[i].w; part.h=bands[i].h;
          draw_tile(gpu,0,&part,source,packed,dma);
        }
        memset(packed,0,layout.input_bytes);
        for (unsigned i=0;i<3;++i) if (layout.source_copies & (1u<<i))
          crop(&frame,layout.tiles[i].source,source,packed+layout.tiles[i].input_offset/4);
        assert(gpu_scanout_patches(gpu,1,&frame,bands,3,&layout,(const uint8_t *)packed,dma,false)==GFX_OK);
        read_image(gpu,0,&readback,tiles);
        read_image(gpu,1,&readback,batched);
        assert(!memcmp(tiles,batched,bytes));
        ++shared_cases;
      }
    }
  }
  printf("共享來源與逐區輸出逐像素一致，共 %u 組。\n",shared_cases);
  struct FrameSpec exact = {.sw=WIDTH,.sh=HEIGHT,.dw=WIDTH,.dh=HEIGHT,
    .format={264,136,8,0},.layer_rgba=GFX_EXACT_SOURCE,.w=WIDTH,.h=HEIGHT};
  verify_retained_patches(gpu,&exact,&readback,source,packed,tiles,batched);
  printf("%s 的掃描圖像逐像素一致，4 次 Vulkan 提交降為 1 次。\n",gpu_name(gpu));
  free(batched); free(tiles); free(before); free(packed); free(source);
  free_buffer(gpu,&readback);
  for (unsigned i = 0; i < GFX_SCANOUT_SLOTS; ++i)
    gpu->DestroyImageView(gpu->device,gpu->scanout[i].image.view,NULL);
  gpu_close(gpu);
  return 0;
}
