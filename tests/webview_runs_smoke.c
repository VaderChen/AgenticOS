#undef NDEBUG
#include "../linux/webview/protocol.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static uint32_t run_color(uint32_t index) {
  return index % 2 ? 0xff123456 : 0x007a29ed;
}

static void check_runs(const uint32_t *lengths, uint32_t runs) {
  uint32_t count = 0;
  for (uint32_t i = 0; i < runs; i++)
    count += lengths[i];
  size_t bytes = (size_t)count * sizeof(uint32_t);
  for (size_t offset = 0; offset < sizeof(uint32_t); offset++) {
    // 像素剛好結束在配置邊界，讓 sanitizer 能發現分組比較讀過尾端。
    uint8_t *allocation = malloc(offset + bytes);
    uint32_t *encoded = malloc((count / 2 + 1) * sizeof *encoded);
    uint32_t *resumed = malloc((count / 2 + 1) * sizeof *resumed);
    uint32_t *decoded = malloc(bytes);
    assert(allocation && encoded && resumed && decoded);
    uint8_t *pixels = allocation + offset;
    uint32_t pos = 0;
    for (uint32_t i = 0; i < runs; i++) {
      uint32_t color = run_color(i);
      for (uint32_t j = 0; j < lengths[i]; j++, pos++)
        memcpy(pixels + (size_t)pos * sizeof color, &color, sizeof color);
    }
    encoded[count / 2] = 0xabcddcba;
    uint32_t words = web_pack_runs(encoded, pixels, count);
    assert(encoded[count / 2] == 0xabcddcba);
    assert(words == (runs * 4 <= count ? runs * 2 : 0));
    struct WebRunPack staged = {0};
    for (uint32_t capacity = 0; capacity <= count / 2; ++capacity) {
      resumed[capacity] = 0xbaadfeedu;
      int complete = web_pack_into(resumed, pixels, count, capacity, &staged);
      assert(resumed[capacity] == 0xbaadfeedu);
      assert(!(staged.words & 1) && staged.words <= capacity);
      if (complete) {
        assert(words == staged.words && !memcmp(encoded, resumed, words * sizeof *encoded));
        break;
      }
      assert(staged.pixel < count && (capacity < count / 2 || !words));
    }
    struct WebPacket packet = {WEB_FRAME, count, 1, (uint32_t)bytes};
    if (words) {
      packet.type |= WEB_RLE_FLAG;
      packet.bytes = words * sizeof *encoded;
      for (uint32_t i = 0; i < runs; i++) {
        assert(encoded[2 * i] == lengths[i]);
        assert(encoded[2 * i + 1] == run_color(i));
      }
      assert(web_unpack_runs(decoded, count, encoded, words));
      assert(memcmp(decoded, pixels, bytes) == 0);
    }
    assert(web_valid_frame(&packet));
    free(decoded);
    free(resumed);
    free(encoded);
    free(allocation);
  }
}

static void check_span_budget(void) {
  enum { PIXELS = 192 * 128 };
  uint32_t *old = calloc(PIXELS,sizeof *old);
  uint8_t *storage = calloc(1,1+PIXELS*sizeof *old);
  assert(old && storage);
  uint8_t *next = storage+1;
  uint32_t color = 0xffaa3377;
  struct WebPixelSpan spans[WEB_RAW_MAX_SPANS];
  uint32_t words = 0;
  memcpy(next,&color,sizeof color);
  memcpy(next+(PIXELS-1)*sizeof color,&color,sizeof color);
  struct WebPixelSpan outer = web_changed_pixels(old,next,PIXELS);
  assert(outer.start==0 && outer.count==PIXELS);
  assert(!web_split_pixels(old,next,outer,5,spans,&words));
  assert(web_split_pixels(old,next,outer,6,spans,&words)==2 && words==6);
  assert(spans[0].start==0 && spans[0].count==1 &&
         spans[1].start==PIXELS-1 && spans[1].count==1);
  // 未對齊、非零起點、最後不足一個區塊，並以正式接收器還原。
  for (unsigned x=0;x<64;x++) {
    memset(next,0,PIXELS*sizeof color);
    struct WebPixelSpan range={3,PIXELS-11},extent;
    uint32_t patch[WEB_RAW_MAX_SPANS*4];
    for (unsigned i=0;i<WEB_RAW_MAX_SPANS;i++) {
      unsigned at=range.start+i*192+x;
      memcpy(next+at*4,&color,4);
      memcpy(next+(at+1)*4,&color,4);
    }
    unsigned budget=WEB_RAW_MAX_SPANS*4;
    assert(!web_split_pixels(old,next,range,budget-1,spans,&words));
    assert(web_split_pixels(old,next,range,budget,spans,&words)==WEB_RAW_MAX_SPANS);
    assert(words==budget);
    for (unsigned i=0;i<WEB_RAW_MAX_SPANS;i++) {
      assert(spans[i].start==range.start+i*192+x && spans[i].count==2);
      patch[i*4]=spans[i].start;
      patch[i*4+1]=spans[i].count;
      memcpy(patch+i*4+2,next+spans[i].start*4,8);
    }
    assert(web_apply_raw_spans(old,PIXELS,patch,words,&extent)==WEB_SPANS_CHANGED);
    assert(!memcmp(old,next,PIXELS*4));
    memset(old,0,PIXELS*4);
  }
  memset(next,0xff,PIXELS*sizeof color);
  assert(!web_split_pixels(old,next,outer,1536,spans,&words));
  memset(next,0,PIXELS*sizeof color);
  for (unsigned i=0; i<PIXELS; i+=128)
    memcpy(next+i*sizeof color,&color,sizeof color);
  assert(!web_split_pixels(old,next,outer,PIXELS,spans,&words));
  free(storage);
  free(old);
}

// 首尾跨過 64 像素邊界、分區達上限，或最後一段損毀時都不能漏畫。
static void check_exact_regions(void) {
  enum { WIDTH=129, N=WEB_RAW_MAX_SPANS*WIDTH };
  uint32_t *a=calloc(N,sizeof *a), *b=calloc(N,sizeof *b);
  uint32_t *patch=calloc(N+2*WEB_RAW_MAX_SPANS,sizeof *patch);
  assert(a && b && patch);
  struct WebPixelSpan spans[WEB_RAW_MAX_SPANS],extent;
  unsigned changed=0, words=0;
  for (unsigned i=0;i<WEB_RAW_MAX_SPANS;i++) {
    patch[words++]=i*WIDTH;
    patch[words++]=WIDTH;
    unsigned skip=i%65;
    for (unsigned j=skip;j<WIDTH-skip;j++)
      patch[words+j]=b[i*WIDTH+j]=i+1;
    words+=WIDTH;
  }
  assert(web_apply_raw_regions(a,N,patch,words-1,&extent,spans,&changed)==WEB_SPANS_INVALID);
  for (unsigned i=0;i<N;i++) assert(!a[i]);
  assert(web_apply_raw_regions(a,N,patch,words,&extent,spans,&changed)==WEB_SPANS_CHANGED);
  assert(changed==WEB_RAW_MAX_SPANS && !memcmp(a,b,N*sizeof *a));
  for (unsigned i=0;i<changed;i++) {
    assert(spans[i].start==i*WIDTH+i%65);
    assert(spans[i].count==WIDTH-2*(i%65));
  }
  assert(extent.start==0 && extent.count==N-(changed-1)%65);
  assert(web_apply_raw_regions(a,N,patch,words,&extent,spans,&changed)==WEB_SPANS_SAME);
  assert(!extent.count && !changed);
  free(patch);
  free(b);
  free(a);
}

/* 跨列差分要與完整畫格相同。測試未對齊、空白列、邊界、預算及故障時不修改基底。 */
static void check_rows(void) {
  enum { W=257,H=584,N=W*H };
  uint32_t *base=calloc(N,4), *decoded=calloc(N,4), *patch=malloc(N*4);
  uint8_t *raw=calloc(1,N*4+3);
  assert(base && decoded && patch && raw);
  struct WebPixelSpan parts[WEB_RAW_MAX_SPANS],extent;
  uint16_t rows[WEB_RAW_MAX_SPANS];
  for (unsigned skip=0;skip<4;++skip) {
    uint8_t *source=raw+skip;
    memset(source,0,N*4); memset(base,0,N*4); memset(decoded,0,N*4);
    for (unsigned y=0;y<H;++y) {
      if (y>=230 && y<336) continue;
      unsigned pos=y*W+(y<230 ? 0 : W-7);
      memset(source+pos*4,17,7*4);
    }
    struct WebPixelSpan outer=web_changed_pixels(base,source,N);
    unsigned words, budget=(230+H-336)*7+6;
    assert(!web_find_rows(base,source,outer,W,W,budget-1,parts,rows,&words));
    unsigned count=web_find_rows(base,source,outer,W,W,budget,parts,rows,&words);
    assert(count==2 && words==budget && rows[0]==230 && rows[1]==H-336);
    web_pack_rows(patch,base,source,W,parts,rows,count);
    assert(!memcmp(source,base,N*4));
    assert(web_apply_rows(decoded,W,H,patch,words-1,0,&extent,parts,rows,&count)==WEB_SPANS_INVALID);
    assert(!decoded[0]);
    assert(web_apply_rows(decoded,W,H,patch,words,0,&extent,parts,rows,&count)==WEB_SPANS_CHANGED);
    assert(count==2 && !extent.start && extent.count==N && !memcmp(decoded,base,N*4));
    assert(web_apply_rows(decoded,W,H,patch,words,0,&extent,parts,rows,&count)==WEB_SPANS_SAME);
    assert(!count && !extent.count);
  }
  uint32_t bad[][8]={{0,1,1,0,0,1,1,0},{0,1,1,0,N,1,1,0},{W-1,2,1,0},{0,0,1},{0,1,0},
                     {0,1,UINT32_MAX},{0,UINT32_MAX,1},{N-1,1,2},{0,1,2,1,1,0,1,1}};
  for (unsigned i=0;i<sizeof bad/sizeof *bad;++i) {
    unsigned count;
    assert(web_apply_rows(decoded,W,H,bad[i],8,0,&extent,parts,rows,&count)==WEB_SPANS_INVALID);
    assert(!memcmp(base,decoded,N*4));
  }
  struct WebPacket packet={WEB_FRAME|WEB_RAW_ROWS_FLAG,W,H,16};
  assert(web_valid_frame(&packet));
  packet.type|=WEB_RAW_DELTA_FLAG;
  assert(!web_valid_frame(&packet));
  packet.type=WEB_FRAME|WEB_RAW_ROWS_FLAG|WEB_RLE_FLAG;
  assert(!web_valid_frame(&packet));
  free(base);free(raw);free(decoded);free(patch);
}

/* 同一帶的矩形可以左右並列，但不可覆蓋已驗證的格子。
   上下空白列被去掉後，整體範圍須涵蓋所有矩形。 */
static void check_row_groups(void) {
  enum { W=257,H=351,N=W*H };
  uint32_t *base=calloc(N,4),*copy=calloc(N,4),*patch=malloc(N*4);
  uint8_t *raw=calloc(1,N*4+3);
  assert(base && copy && patch && raw);
  struct WebPixelSpan parts[WEB_RAW_MAX_SPANS], extent;
  uint16_t rows[WEB_RAW_MAX_SPANS];
  unsigned changed,words;
  const uint32_t pair[]={0,1,3,0,0,1, W-1,1,3,2,0,0};
  assert(web_apply_rows(copy,W,H,pair,12,0,&extent,parts,rows,&changed)==WEB_SPANS_INVALID);
  assert(!memcmp(base,copy,N*4));
  for (unsigned i=0;i<12;i++) {
    assert(web_apply_rows(copy,W,H,pair,i,1,&extent,parts,rows,&changed)==
           (i==6 ? WEB_SPANS_CHANGED : WEB_SPANS_INVALID));
    if (i==6) copy[W*2]=0;
    assert(!memcmp(base,copy,N*4));
  }
  uint32_t bad[12];
  for (unsigned i=0;i<4;++i) {
    memcpy(bad,pair,sizeof pair);
    if (i==0) bad[6]=0;         /* 重疊 */
    if (i==1) bad[6]=W+1;       /* 起始列不同 */
    if (i==2) bad[8]=2;         /* 高度不同 */
    if (i==3) bad[7]=2;         /* 最後一欄跨界 */
    assert(web_apply_rows(copy,W,H,bad,12,1,&extent,parts,rows,&changed)==WEB_SPANS_INVALID);
    assert(!memcmp(base,copy,N*4));
  }
  assert(web_apply_rows(copy,W,H,pair,12,1,&extent,parts,rows,&changed)==WEB_SPANS_CHANGED);
  assert(changed==2 && extent.start==W-1 && extent.count==W+2);
  assert(parts[0].start==W*2 && parts[1].start==W-1 && rows[0]==1 && rows[1]==1);
  memset(copy,0,N*4);
  for (unsigned skip=0;skip<4;++skip) {
    uint8_t *source=raw+skip;
    for (unsigned step=0;step<20;++step) {
      memset(source,0,N*4);
      for (unsigned y=step;y<H-step;y++) {
        if (step && y>=70 && y<145) continue;
        unsigned x=step ? (y+step*17)%85 : 0;
        memset(source+4*(y*W+x),step+1,4);
        memset(source+4*(y*W+W-1-x),step+2,4);
      }
      struct WebPixelSpan outer=web_changed_pixels(base,source,N);
      if (!step) {
        unsigned budget=2*H+6;
        assert(!web_find_row_groups(base,source,outer,W,budget-1,parts,rows,&words));
        assert(!memcmp(base,copy,N*4));
        assert(web_find_row_groups(base,source,outer,W,budget,parts,rows,&words)==2);
        assert(words==budget && rows[0]==H && rows[1]==H);
      }
      unsigned count=web_find_row_groups(base,source,outer,W,N/2,parts,rows,&words);
      assert(count && count<=WEB_RAW_MAX_SPANS && words<=N/2);
      web_pack_rows(patch,base,source,W,parts,rows,count);
      assert(!memcmp(base,source,N*4));
      assert(web_apply_rows(copy,W,H,patch,words,1,&extent,parts,rows,&changed)==WEB_SPANS_CHANGED);
      assert(extent.start<=outer.start && extent.start+extent.count>=outer.start+outer.count);
      assert(!memcmp(copy,source,N*4));
      assert(web_apply_rows(copy,W,H,patch,words,1,&extent,parts,rows,&changed)==WEB_SPANS_SAME);
      assert(!changed && !extent.count);
    }
    memset(copy,0,N*4);
    memset(base,0,N*4);
  }
  /* 密集畫面及分區數量過多時，未完成的分區不得套用到基底。 */
  memset(raw,1,N*4);
  assert(!web_find_row_groups(base,raw,(struct WebPixelSpan){0,N},W,N/4,parts,rows,&words));
  assert(!memcmp(base,copy,N*4));
  free(raw);free(patch);free(copy);free(base);

  /* 每帶八組，增加一列就超出分區上限。位移一點時應能合併，位移太大時則放棄。 */
  enum { WIDTH=512, LIMIT=16*(WEB_RAW_MAX_SPANS/8), SIZE=WIDTH*(LIMIT+1) };
  uint32_t *blank=calloc(SIZE,sizeof *blank), *dots=calloc(SIZE,sizeof *dots);
  assert(blank && dots);
  for (unsigned y=0;y<=LIMIT;++y)
    for (unsigned x=(y/16)%2;x<WIDTH;x+=64) dots[y*WIDTH+x]=1;
  assert(web_find_row_groups(blank,dots,web_changed_pixels(blank,dots,WIDTH*LIMIT),
                             WIDTH,SIZE,parts,rows,&words)==WEB_RAW_MAX_SPANS);
  struct WebPixelSpan all=web_changed_pixels(blank,dots,SIZE);
  unsigned budget=words+8*(1+3);
  assert(!web_find_row_groups(blank,dots,all,WIDTH,budget,parts,rows,&words));
  unsigned n=web_find_row_groups(blank,dots,all,WIDTH,SIZE,parts,rows,&words);
  assert(n==WEB_RAW_MAX_SPANS/2+8 && words==2*WIDTH*LIMIT/64+8+3*n);
  uint32_t *packed=malloc(words*sizeof *packed);
  assert(packed);
  web_pack_rows(packed,NULL,dots,WIDTH,parts,rows,n);
  for (unsigned i=0;i<SIZE;++i) assert(!blank[i]);
  assert(web_apply_rows(blank,WIDTH,LIMIT+1,packed,words,1,&extent,parts,rows,&changed)==WEB_SPANS_CHANGED);
  assert(!memcmp(blank,dots,SIZE*sizeof *blank));
  free(packed);
  memset(blank,0,SIZE*sizeof *blank);
  memset(dots,0,SIZE*sizeof *dots);
  for (unsigned y=0;y<=LIMIT;++y)
    for (unsigned x=16*((y/16)%2);x<WIDTH;x+=64) dots[y*WIDTH+x]=1;
  assert(!web_find_row_groups(blank,dots,web_changed_pixels(blank,dots,SIZE),
                              WIDTH,SIZE,parts,rows,&words));
  for (unsigned i=0;i<SIZE;++i) assert(!blank[i]);
  free(blank);free(dots);
}

static void check_run_capacity(void) {
  enum { COUNT = 1920 * 1080, SMALL = WEB_RUN_SCRATCH_BYTES / sizeof(uint32_t) };
  struct WebRunHint hint = {COUNT, 36000};
  assert(web_run_capacity(COUNT, hint) == 45000);
  assert(web_run_capacity(COUNT - 1, hint) == SMALL);
  assert(web_run_capacity(9, hint) == 4);
  hint.words = COUNT / 2;
  assert(web_run_capacity(COUNT, hint) == COUNT / 2);
  hint.words = 2;
  assert(web_run_capacity(COUNT, hint) == SMALL);
  struct WebRunPack pack = {SMALL * 50, SMALL};
  assert(web_run_growth(COUNT, SMALL, pack) == 2 * SMALL);
  pack.pixel = SMALL * 10;
  assert(web_run_growth(COUNT, SMALL, pack) == COUNT / 8);
  pack.pixel = SMALL;
  assert(web_run_growth(COUNT, SMALL, pack) == COUNT / 2);
}

static void check_run_budget(void) {
  enum { N = 131072 };
  uint8_t *storage = malloc(4 * N + 1);
  uint32_t *runs = malloc(2 * N);
  assert(storage && runs);
  uint8_t *pixels = storage + 1;
  for (unsigned tail = 0; tail < 8; ++tail) {
    unsigned count = N - tail;
    /* 密集前綴後接大塊純色，涵蓋恰好可編碼以及超過一段。 */
    for (unsigned n = count / 4 - 1; n <= count / 4 + 1; ++n) {
      for (unsigned i = 0; i < count; ++i) {
        uint32_t value = i < n ? i : n - 1;
        memcpy(pixels + 4 * i, &value, sizeof value);
      }
      unsigned expected = web_pack_runs(runs, pixels, count);
      assert(expected == (n > count / 4 ? 0 : 2 * n));
      for (unsigned used = 0; used <= 15360; used += 15360) {
        struct WebRunPack pack = {0};
        assert(!web_pack_into(runs, pixels, count, 2 * used, &pack));
        int rejected = web_runs_over_budget(pixels, count, pack);
        assert(!rejected || !expected);
        if (!tail) assert(rejected == !expected);
      }
    }
  }
  free(storage);
  free(runs);
}

int main(void) {
  check_run_budget();
  check_run_capacity();
  check_rows();
  check_row_groups();
  check_exact_regions();
  assert(web_pack_runs(NULL, NULL, 0) == 0);
  for (uint32_t n = 1; n <= 34; n++) {
    check_runs(&n, 1);
    // 讓每一組八像素的中間或尾端都有機會遇到下一個顏色。
    const uint32_t mixed[] = {n, 1, 2, 7, 8, 9, 16, 17, n};
    check_runs(mixed, sizeof mixed / sizeof *mixed);
  }
  // 兩段打包成四個字。原始七像素應回退，八像素剛好減半，九像素可壓縮。
  for (uint32_t n = 4; n <= 6; n++) {
    const uint32_t boundary[] = {3, n};
    check_runs(boundary, 2);
  }
  const uint32_t noisy[] = {1, 2, 1, 1, 2, 1, 1, 2};
  check_runs(noisy, sizeof noisy / sizeof *noisy);
  check_span_budget();
  puts("WebView 色段、封包邊界與未對齊像素驗證通過");
  return 0;
}
