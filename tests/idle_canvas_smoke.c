/* 在 Linux 以實體頁和逐像素比較驗證背景畫布。可加傳寬高及 RGBA 原始畫格。 */
#define _GNU_SOURCE
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>
#include <string.h>
#include <unistd.h>
static int refuse;
/* 預設按 Linux 原生頁驗證。相容層的映射開頭對齊宿主頁，可指定其實際頁大小，
   逐次核對完全涵蓋的宿主頁，頭尾共用頁仍須計入常駐量。 */
static size_t physical_page, returned_bytes;
static size_t minimum_pages=1;
static uintptr_t mapping_base;
static int release_pages(void *p, size_t n, int how) {
  assert((uintptr_t)p % sysconf(_SC_PAGESIZE) == 0 && n % sysconf(_SC_PAGESIZE) == 0);
  assert(how == MADV_DONTNEED);
  if (refuse || madvise(p,n,how)) return -1;
  size_t offset = (uintptr_t)p - mapping_base;
  size_t first = (offset+physical_page-1)/physical_page, end = (offset+n)/physical_page;
  if (end>=first+minimum_pages) returned_bytes += (end-first)*physical_page;
  return 0;
}
#define madvise release_pages
#include "../linux/graphics/idle-canvas.h"
#undef madvise

static unsigned next_random(void) {
  static unsigned r = 192007;
  r ^= r << 13;
  r ^= r >> 17;
  return r ^= r << 5;
}
static double micros(void) {
  struct timespec ts;
  assert(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&ts)==0);
  return ts.tv_sec * 1e6 + ts.tv_nsec / 1000.;
}
static size_t resident(void *p,size_t bytes) {
  unsigned char pages[IDLE_CANVAS_LIMIT / 1024 + 16];
  unsigned page = sysconf(_SC_PAGESIZE);
  size_t count = (bytes+page-1)/page, sum=0;
  assert(count <= sizeof pages && !mincore(p,bytes,pages));
  for (unsigned i=0;i<count;i++) sum += pages[i]&1;
  return sum*page;
}
static int compare(const void *a,const void *b) {
  double d=*(const double*)a-*(const double*)b;
  return (d>0)-(d<0);
}

enum { SOLID, LINES, NOISE, TILES, FILE_PIXELS, STRIPES, BLOCKS };
static void exercise(unsigned width,unsigned height,unsigned head,unsigned kind,unsigned rounds,FILE *input) {
  const size_t page=sysconf(_SC_PAGESIZE), n=(size_t)width*height;
  assert(width && height && n<=IDLE_CANVAS_LIMIT);
  const size_t bytes=(head+n)*sizeof(uint32_t)+page;
  uint32_t *copy=malloc(bytes), *storage=mmap(NULL,bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
  assert(copy && storage!=MAP_FAILED);
  mapping_base=(uintptr_t)storage;
  memset(copy,0x56,bytes);
  uint32_t *px=copy+head;
  if(input)assert(fread(px,sizeof *px,n,input)==n && fgetc(input)==EOF);
  else if(kind!=SOLID)for(unsigned i=0;i<n;i++) {
    if(kind==STRIPES) px[i]=((i/IDLE_SLICE)%3)*0x73364821u;
    else if(kind==BLOCKS) px[i]=i%4032<16 ? next_random() : (i/1408%2 ? 0 : 0x814355ff);
    else if(kind==NOISE || (kind==TILES && (i/1147)%3==1))px[i]=next_random();
    else if(kind==LINES || i/width%8)px[i]=i%width;
    else px[i]=i/64;
  }
  memcpy(storage,copy,bytes);
  const size_t before=resident(storage,bytes);
  struct IdleCanvas c={0};
  double encode[15],restore[15],slice[15*IDLE_SLICE_COUNT];
  unsigned released=0,steps=0;
  assert(rounds<=15);
  for(unsigned i=0;i<rounds;i++) {
    returned_bytes=0;
    double total=0;
    bool more;
    do {
      double start=micros();
      more=idle_canvas_step(&c,storage+head,width,height);
      slice[steps]=micros()-start;
      total+=slice[steps++];
      if(rounds==1 && more && (next_random()&3)==0)break;
    }while(more);
    encode[i]=total;
    released=c.released;
    assert(released<=n*sizeof *px && returned_bytes<=released);
    if (minimum_pages==1 && physical_page==page) assert(returned_bytes==released);
    assert(before==resident(storage,bytes)+returned_bytes);
    if(!more)assert(!idle_canvas_step(&c,storage+head,width,height) && c.released==released);
    if(kind==NOISE || refuse)assert(!released);
    /* 對齊的整段單色資料可退還全部頁面，包含尾端不足一段的情況。 */
    if(!more && (kind==SOLID || kind==STRIPES) && !head && !refuse)
      assert(released==n*sizeof *px/page*page);
    if(rounds>1 && kind<=LINES) {
      assert(released>0);
      assert(released+(steps/(i+1))*page>n*3);
    }
    double start=micros();
    idle_canvas_restore(&c);
    restore[i]=micros()-start;
    assert(!c.base && !c.released);
    assert(memcmp(storage,copy,bytes)==0);
    idle_canvas_restore(&c);
  }
  if(rounds>1){
    qsort(encode,rounds,sizeof(double),compare);
    qsort(restore,rounds,sizeof(double),compare);
    qsort(slice,steps,sizeof(double),compare);
    printf("%ux%u %u %zu %zu %.1f %.1f %.1f\n",width,height,kind,n*sizeof *px,returned_bytes,encode[rounds/2],slice[(steps*95+99)/100-1],restore[rounds/2]);
  }
  assert(!munmap(storage,bytes));
  free(copy);
}
/* 每種通道值組合都要精確往返，包含帶透明度的畫素與 0、255 間的環繞。
 * 每次僅改一個通道，確認相鄰通道的借位不會誤判為色差。 */
static void check_channel_pairs(void) {
  uint32_t row[32], original[8];
  for (unsigned old=0;old<256;++old) for (unsigned next=0;next<256;++next) {
    unsigned channel=(next*5+old)%32;
    uint8_t *bytes=(uint8_t *)row;
    memset(row,0x91,sizeof row);
    bytes[channel]=(uint8_t)old;
    memcpy(row+16,row,sizeof original);
    bytes[64+channel]=(uint8_t)next;
    memcpy(original,row+16,sizeof original);
    unsigned kind=idle_half_kind(idle_load(row+16)-idle_load(row),
                                idle_load(row+20)-idle_load(row+4));
    unsigned expected=old==next ? IDLE_HALF_COPY :
        ((next+8-old)&255)<16 ? IDLE_HALF_DELTA : IDLE_HALF_RAW;
    assert(kind==expected);
    uint32_t *start=idle_write_half(row+24,row+16,16,kind);
    assert(start==row+24-kind*4);
    memset(row+16,0x72,(size_t)(start-row-16)*sizeof *row);
    assert(idle_read_half(row+16,start,16,kind)==row+24);
    assert(!memcmp(original,row+16,sizeof original));
  }
}

/* 混合兩半的所有編碼，第一列與跨段處不能回讀已歸還的頁面。 */
static void check_mixed_rows(void) {
  const unsigned n=IDLE_SLICE, bytes=n*sizeof(uint32_t);
  uint32_t *data=mmap(NULL,bytes,PROT_READ|PROT_WRITE,MAP_ANONYMOUS|MAP_PRIVATE,-1,0);
  uint32_t *copy=malloc(bytes);
  assert(data!=MAP_FAILED && copy);
  mapping_base=(uintptr_t)data;
  const unsigned strides[]={16,17,129,509,1024};
  for(unsigned s=0;s<sizeof strides/sizeof strides[0];++s) {
    unsigned w=strides[s];
    for(unsigned i=0;i<n;i++) {
      unsigned choice=(i/16)%9;
      unsigned half=(i&8)?choice/3:choice%3;
      if(i<w || half==2) copy[i]=next_random();
      else if(!half) copy[i]=copy[i-w];
      else {
        uint8_t *dst=(uint8_t *)(copy+i), *src=(uint8_t *)(copy+i-w);
        for(unsigned j=0;j<4;j++) dst[j]=(uint8_t)(src[j]+(next_random()&15)-8);
      }
    }
    for(unsigned page=sysconf(_SC_PAGESIZE);page<=65536;page*=2) {
      for(refuse=0;refuse<=1;refuse++) {
        memcpy(data,copy,bytes);
        uint16_t skip=0;
        uint32_t flat=0;
        returned_bytes=0;
        unsigned dropped=idle_pack(data,n,w,page/4,0,&skip,&flat,&(unsigned){0});
        assert(!dropped || (!refuse && dropped%page==0));
        assert(returned_bytes==(dropped/physical_page>=minimum_pages ? dropped/physical_page*physical_page : 0));
        assert(returned_bytes==bytes-resident(data,bytes));
        if(!refuse && page<=16384) assert(dropped>=bytes/4);
        if(dropped) idle_unpack(data,n,w,skip);
        assert(!memcmp(data,copy,bytes));
      }
    }
  }
  refuse=0;
  free(copy);
  assert(!munmap(data,bytes));
}

/* 覆蓋每一種變動位置、單一透明通道變化，以及緊貼尾端的原地重疊搬移。 */
static void check_sparse_masks(void) {
  uint32_t pixels[33], expected[16];
  for (unsigned mask=0;mask<=UINT16_MAX;++mask) {
    for (unsigned j=0;j<16;++j) {
      pixels[j]=j*UINT32_C(0x41311b59);
      expected[j]=pixels[j]^((mask>>j&1) ? (0x80u<<((j%4)*8)) : 0);
    }
    memcpy(pixels+16,expected,sizeof expected);
    assert(idle_changes(pixels+16,16)==mask);
    if (mask==UINT16_MAX) continue;
    pixels[32]=0xabcd;
    uint32_t *packed=idle_write_changes(pixels+32,pixels+16,mask);
    assert(packed==pixels+31-__builtin_popcount(mask));
    memset(pixels+16,0x72,(size_t)(packed-pixels-16)*sizeof *packed);
    assert(idle_read_changes(pixels+16,packed,16)==pixels+32);
    assert(!memcmp(pixels+16,expected,sizeof expected) && pixels[32]==0xabcd);
  }
}

static void check_sparse_pages(void) {
  unsigned n=IDLE_SLICE,bytes=4*n,w=1024;
  uint32_t *data=mmap(NULL,bytes,PROT_READ|PROT_WRITE,MAP_ANONYMOUS|MAP_PRIVATE,-1,0);
  uint32_t *copy=malloc(bytes);
  assert(data!=MAP_FAILED && copy);
  mapping_base=(uintptr_t)data;
  for(unsigned i=0;i<n;++i)
    copy[i]=i<w ? next_random() : copy[i-w]^((i%8==3) ? 0xd2800048u : 0);
  for(refuse=0;refuse<=1;++refuse) {
    memcpy(data,copy,bytes);
    const size_t before=resident(data,bytes);
    uint16_t skip=0;
    uint32_t color=0;
    returned_bytes=0;
    unsigned dropped=idle_pack(data,n,w,sysconf(_SC_PAGESIZE)/4,0,&skip,&color,&(unsigned){0});
    assert(before==resident(data,bytes)+returned_bytes);
    if(refuse)assert(!dropped && !skip);
    else {
      assert(dropped>=bytes/2 && skip && skip!=IDLE_FLAT_SLICE);
      uint8_t kinds[IDLE_SLICE/IDLE_BLOCK];
      idle_read_kinds(kinds,data+skip,n/IDLE_BLOCK);
      assert(memchr(kinds,IDLE_SPARSE,n/IDLE_BLOCK));
      idle_unpack(data,n,w,skip);
    }
    assert(!memcmp(data,copy,bytes));
  }
  refuse=0;
  free(copy);
  assert(!munmap(data,bytes));
}

/* 原地寫回時，來源和目的區域可能有不同程度的重疊。 */
static void check_packed_blocks(void) {
  uint8_t codes[IDLE_SLICE/IDLE_BLOCK], restored[sizeof codes];
  uint32_t packed[sizeof codes/8];
  for (unsigned i=0;i<sizeof codes;i++) codes[i]=(i+i/16)&15u;
  idle_write_kinds(packed,codes,sizeof codes);
  idle_read_kinds(restored,packed,sizeof codes);
  assert(!memcmp(codes,restored,sizeof codes));
  uint32_t original[16], pixels[48];
  for(unsigned alpha=0;alpha<=255;alpha++){
    for(unsigned i=0;i<16;i++)original[i]=(next_random()&0xffffffu)|(alpha<<24);
    unsigned kind=idle_rgb_kind(original);
    if(alpha!=0 && alpha!=255){assert(kind==IDLE_LITERAL);continue;}
    assert(kind==(alpha?IDLE_OPAQUE:IDLE_RGB));
    for(unsigned i=0;i<16;i++) {
      original[i]^=0x01000000u;
      assert(idle_rgb_kind(original)==IDLE_LITERAL);
      original[i]^=0x01000000u;
    }
    for(unsigned offset=0;offset<=20;offset++){
      memcpy(pixels,original,sizeof original);
      idle_write_rgb(pixels+offset,pixels);
      idle_read_rgb(pixels,pixels+offset,kind);
      assert(!memcmp(pixels,original,sizeof original));
    }
  }
}

/* 非整列對齊的段落，從尾端壓縮至任意位置再喚醒。混合歸還成功和失敗，
   並讓最前段成為後面數段所依賴的參考列。 */
static void check_cross_slice(void) {
  const unsigned width=1031,height=150,words=width*height;
  const size_t bytes=words*sizeof(uint32_t);
  uint32_t *copy=malloc(bytes);
  uint32_t *data=mmap(NULL,bytes,PROT_READ|PROT_WRITE,MAP_ANONYMOUS|MAP_PRIVATE,-1,0);
  assert(copy && data!=MAP_FAILED);
  mapping_base=(uintptr_t)data;
  for(unsigned variant=0;variant<3;variant++){
    for(unsigned i=0;i<words;i++){
      if(i<width)copy[i]=next_random();
      else if(variant==0)copy[i]=copy[i-width];
      else if(variant==1)copy[i]=copy[i-width]^((i%16==4)?0x807f0080u:0u);
      else copy[i]=i%256<80 ? ((next_random()&0xffffffu)|(i&64?0xff000000u:0)) : copy[i-width];
    }
    for(unsigned stop=1;stop<=6;stop++)for(unsigned mode=0;mode<3;mode++){
      struct IdleCanvas c={0};
      returned_bytes=0;
      memcpy(data,copy,bytes);
      size_t before=resident(data,bytes);
      for(unsigned step=0;step<stop;step++){
        refuse=mode && (step%2)==(mode-1);
        if(!idle_canvas_step(&c,data,width,height))break;
      }
      assert(before==resident(data,bytes)+returned_bytes);
      if(!mode && !variant && stop==2) {
        /* 第二次處理的是完整段。第一個區塊也必須能回看前段。 */
        unsigned i=(c.count-c.next)/IDLE_SLICE;
        assert(c.skip[i] && c.skip[i]!=IDLE_FLAT_SLICE);
        uint8_t kinds[IDLE_SLICE/IDLE_BLOCK];
        idle_read_kinds(kinds,data+(c.extra[i]?c.extra[i]:i*IDLE_SLICE+c.skip[i]),sizeof kinds);
        for(unsigned k=0;k<sizeof kinds;k++)assert(kinds[k]==IDLE_PREVIOUS_ROW);
      }
      idle_canvas_restore(&c);
      assert(!memcmp(copy,data,bytes));
    }
  }
  refuse=0;
  free(copy);
  assert(!munmap(data,bytes));
}

/* 一整段重複列只需 1 KiB 的類別表。確認能連續借用同一頁，回收失敗
   不消耗空隙，且還原時一個位元也不遺失。另一種資料讓借出的首段跨過類別表。 */
static void check_shared_pages(void) {
  const unsigned n=6*IDLE_SLICE, bytes=n*sizeof(uint32_t);
  uint32_t *copy=malloc(bytes);
  uint32_t *data=mmap(NULL,bytes,PROT_READ|PROT_WRITE,MAP_ANONYMOUS|MAP_PRIVATE,-1,0);
  assert(copy && data!=MAP_FAILED);
  mapping_base=(uintptr_t)data;
  for(unsigned page=sysconf(_SC_PAGESIZE)/4;page<=16384;page*=2){
    for(unsigned mode=0;mode<2;mode++) {
      for(unsigned i=0;i<n;++i)
        copy[i]=mode && i<IDLE_SLICE*5 && (i%IDLE_SLICE)<page+32 ? next_random() : i%16;
      for(unsigned stop=2;stop<=6;stop++)for(unsigned reject=0;reject<2;reject++){
        memcpy(data,copy,bytes);
        struct IdleCanvas c={.base=data,.page=page,.count=n,.stride=16};
        size_t before=resident(data,bytes);
        returned_bytes=0;
        for(unsigned j=0;j<stop;j++){
          unsigned available=c.spare_end;
          refuse=reject && j==1;
          bool more=idle_canvas_step(&c,data,16,n/16);
          assert(more==(j<5));
          if(refuse)assert(!c.skip[4] && !c.extra[4] && c.spare_end==available);
          else if(j==1 || (reject && j==2)){
            assert(c.extra[5-j]>=5*IDLE_SLICE && c.extra[5-j]<n);
            assert(available-c.spare_end==page-c.skip[5-j]%page);
          }
          if(!mode && j<4 && !reject)assert(c.released==((j+1)*IDLE_SLICE-page)*4);
        }
        assert(before==resident(data,bytes)+returned_bytes);
        idle_canvas_restore(&c);
        assert(!c.spare_end && !memcmp(data,copy,bytes));
      }
    }
  }
  refuse=0;
  free(copy);
  assert(!munmap(data,bytes));
}

int main(int argc,char **argv) {
  physical_page=sysconf(_SC_PAGESIZE);
#ifdef IDLE_HOST_PAGE_BYTES
  assert(IDLE_HOST_PAGE_BYTES>=physical_page && IDLE_HOST_PAGE_BYTES%physical_page==0);
  physical_page=IDLE_HOST_PAGE_BYTES;
  minimum_pages=3; /* Darwin 相容層只對三頁以上的完整範圍使用 vm_copy。 */
#endif
  check_packed_blocks();
  check_shared_pages();
  check_cross_slice();
  check_channel_pairs();
  check_sparse_masks();
  check_sparse_pages();
  check_mixed_rows();
  if(argc==4) {
    FILE *input=fopen(argv[3],"rb");
    assert(input);
    exercise(atoi(argv[1]),atoi(argv[2]),7,FILE_PIXELS,11,input);
    fclose(input);
  }
  for(unsigned i=0;i<85;i++){
    refuse=i%11==3;
    exercise(16+next_random()%1281,31+next_random()%521,next_random()%1024,i%4,1,NULL);
  }
  refuse=0;
  exercise(1920,1200,0,SOLID,11,NULL);
  exercise(1023,731,17,LINES,11,NULL);
  exercise(1280,720,64,TILES,11,NULL);
  exercise(1280,720,31,NOISE,11,NULL);
  exercise(1920,1200,0,STRIPES,11,NULL);
  exercise(1024,515,8,BLOCKS,11,NULL);
  refuse=1;
  exercise(512,360,0,STRIPES,1,NULL);
  exercise(512,360,0,BLOCKS,1,NULL);
  puts("駐留頁、還原、提前喚醒及拒絕回收時的畫格均正確");
}
