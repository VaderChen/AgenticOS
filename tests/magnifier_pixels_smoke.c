/* 不需要顯示裝置，直接核對 GPU 上傳前的資料及軟體放大結果。 */
#undef NDEBUG
#include "../linux/graphics/client.c"
#include <assert.h>

static void upload(unsigned bytes, unsigned width, unsigned height, bool reversed) {
  size_t stride = width*bytes+5;
  size_t length = stride*height-5;
  uint8_t *input = malloc(length+1);
  uint32_t *output = malloc((width*height+1)*sizeof *output);
  assert(input && output);
  struct FrameSpec frame = {.sw=width,.sh=height};
  frame.format = bytes==2 ? (struct PixelFormat){181,86,5,0} : (struct PixelFormat){264,136,8,0};
  if (reversed) {
    unsigned red = frame.format.red;
    frame.format.red = frame.format.blue;
    frame.format.blue = red;
  }
  for (unsigned y=0; y<height; ++y) for (unsigned x=0; x<width; ++x) {
    uint32_t value = (y*width+x)*0xa1b2c3d5u;
    memcpy(input+1+y*stride+x*bytes,&value,bytes);
  }
  output[width*height] = 0x13579bdf;
  shared = (uint8_t *)output;
  stage_panel(&frame,input+1,(struct SourceRows){stride,bytes});
  for (unsigned y=0; y<height; ++y) for (unsigned x=0; x<width; ++x) {
    uint32_t pixel = 0;
    memcpy(&pixel,input+1+y*stride+x*bytes,bytes);
    uint32_t expected = expand_channel(pixel,frame.format.red)<<16 |
                        expand_channel(pixel,frame.format.green)<<8 |
                        expand_channel(pixel,frame.format.blue);
    assert(output[y*width+x]==expected);
  }
  assert(output[width*height]==0x13579bdf);
  free(input);
  free(output);
  shared = NULL;
}

/* 尾列緊貼保護頁，任何超讀或越界寫入都會使測試失敗。 */
static void guarded_rows(void) {
  size_t page = (size_t)sysconf(_SC_PAGESIZE);
  assert(page >= 1024 && page <= 1024*1024);
  uint8_t *mem = mmap(NULL,4*page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
  assert(mem != MAP_FAILED);
  assert(!mprotect(mem+page,page,PROT_NONE));
  assert(!mprotect(mem+3*page,page,PROT_NONE));
  for (size_t i=0;i<page;i++) mem[i]=(uint8_t)(i*179+(i>>3));
  for (unsigned bytes=2;bytes<=3;bytes++) for (unsigned swap=0;swap<2;swap++) {
    for (unsigned width=1;width<=129;width++) {
      const uint8_t *src = mem+page-width*bytes;
      uint32_t *dest = (uint32_t *)(mem+3*page)-width;
      dest[-1]=0x13579bdf;
      if (bytes==2) graphics_expand_panel_565(dest,src,width,swap);
      else graphics_expand_panel_24(dest,src,width,swap);
      assert(dest[-1]==0x13579bdf);
      for (unsigned x=0;x<width;x++) {
        uint32_t pixel=0;
        memcpy(&pixel,src+x*bytes,bytes);
        unsigned high=bytes==2?181:264, mid=bytes==2?86:136, low=bytes==2?5:8;
        uint32_t expected=expand_channel(pixel,swap?low:high)<<16 |
                          expand_channel(pixel,mid)<<8 | expand_channel(pixel,swap?high:low);
        assert(dest[x]==expected);
      }
    }
  }
  assert(!munmap(mem,4*page));
}

static void zoom(unsigned bytes,unsigned sw,unsigned sh,unsigned dw,unsigned dh) {
  uint8_t input[411*70], actual[411*70], expected[411*70], scratch[411];
  assert(dw*bytes<411 && sw<=dw && sh<=dh && dh<=70);
  memset(expected,0xcc,sizeof expected);
  for (unsigned i=0; i<sizeof input; ++i) input[i]=(i*37u)^(i>>3);
  for (unsigned y=0; y<dh; ++y) for (unsigned x=0; x<dw; ++x)
    memcpy(expected+1+y*411+x*bytes,input+1+(y*sh/dh)*411+(x*sw/dw)*bytes,bytes);
  for (unsigned i=0; i<2; ++i) {
    memset(actual,0xcc,sizeof actual);
    graphics_zoom_panel(actual+1,input+1,411,bytes,sw,sh,dw,dh,i?scratch:NULL);
    assert(!memcmp(actual,expected,sizeof actual));
  }
}

int main(void) {
  guarded_rows();
  for (unsigned swap=0; swap<2; ++swap) {
    upload(2,256,256,swap);
    for (unsigned w=1; w<=67; ++w) { upload(2,w,7,swap); upload(3,w,7,swap); }
  }
  for (unsigned bytes=1; bytes<=4; ++bytes) {
    zoom(bytes,1,1,8,8);
    zoom(bytes,23,19,46,38);
    zoom(bytes,31,22,94,67);
    zoom(bytes,25,17,100,68);
  }
  puts("保護頁尾列、RGB565 全色域、24 位元尾列、反向色序、非整數放大及無暫存路徑逐位元組相符");
}
