/* 沿用 browser_framebuffer_smoke.c 的連結選項。量測接收端判定、複製與矩形登記，
 * 不含 Chrome 排版、網路傳輸、桌面合成及顯示。 */
#define main framebuffer_smoke_main
#include "browser_framebuffer_smoke.c"
#undef main
#include <time.h>

static double cpu_us(void) {
  struct timespec t;
  assert(!clock_gettime(CLOCK_PROCESS_CPUTIME_ID,&t));
  return t.tv_sec*1000000.0+t.tv_nsec*0.001;
}

static void replay(const char *name,unsigned w,unsigned h,unsigned mode,unsigned rounds) {
  enum { PITCH=960, HEIGHT=600 };
  static uint32_t screen[PITCH*HEIGHT], input[2][PITCH*HEIGHT];
  memset(screen,0,sizeof screen);
  memset(input,0,sizeof input);
  for (unsigned y=0; y<h; y++) for (unsigned x=0; x<w; x++) {
    if ((mode==1 && x==w/2 && y==h/2) ||
        (mode==2 && x==w/2+1 && y>=2 && y<h-2) ||
        (mode==3 && ((x==17 && y==9) || (x==w-19 && y==h-7))) ||
        (mode==5 && x>=160 && x<w-160 && y>=64 && y<h-40) ||
        (mode==6 && x>=320 && x<w-320) ||
        (mode==7 && y>=96 && y<h-96) ||
        (mode==8 && (x<8 || x>=w-8) && (y<8 || y>=h-8)) ||
        (mode==9 && (x==12 || x==w-13)) ||
        (mode==10 && y%8==7 && x==w-1) ||
        (mode==11 && y%8==0 && x==37*y%w) ||
        (mode==12 && y%64<4 && x>=27 && x<132) ||
        (mode==13 && x<w/5) ||
        mode==4) input[1][y*w+x]=0x112233;
  }
  struct Region box={0,0,w,h};
  uint64_t area=0;
  double start=cpu_us();
  for (unsigned i=0;i<rounds;i++) {
    frame_damage.count=0;
    commit_rectangle(screen,input[1-i%2],NULL,PITCH,HEIGHT,box);
    for (unsigned j=0;j<frame_damage.count;j++)
      area+=frame_damage.areas[j].w*frame_damage.areas[j].h;
  }
  double elapsed=cpu_us()-start;
  for (unsigned i=0;i<PITCH*HEIGHT;i++) assert(!screen[i]);
  printf("%s 每次 %.3f 微秒，登記 %llu 像素\n",name,elapsed/rounds,(unsigned long long)(area/rounds));
}
static void replay_tiles(bool change) {
  enum { PITCH=960, HEIGHT=600, RW=900, RH=560, ROUNDS=500 };
  static uint32_t screen[PITCH*HEIGHT], scratch[RW*RH];
  const struct Region box={7,9,RW,RH};
  height=HEIGHT;
  memset(screen,0,sizeof screen);
  input_end=0;
  for (unsigned y=0;y<RH;y+=16) for (unsigned x=0;x<RW;x+=16) {
    bool bg=x==0 || x==448;
    input_buffer.bytes[input_end++]=bg ? 2 : 0;
    if (bg) {
      uint32_t color=x ? 0x112233 : 0xabcdef;
      memcpy(input_buffer.bytes+input_end,&color,sizeof color);
      input_end+=sizeof color;
    }
  }
  unsigned decoded=0;
  double start=cpu_us();
  for (unsigned i=0;i<ROUNDS;i++) {
    frame_damage.count=0;
    input_start=0;
    if (change) input_buffer.bytes[1]^=1;
    uint32_t color;
    if (buffered_solid_tile(RW,RH,&color))
      commit_solid(screen,PITCH,box,color);
    else if (!commit_buffered_bands(screen,PITCH,box)) {
      ++decoded;
      assert(decode_rectangle(5,scratch,RW,RH,RW));
      commit_rectangle(screen,scratch,NULL,PITCH,HEIGHT,box);
    }
    assert(input_start==input_end);
    assert((frame_damage.count!=0)==(change || !i));
  }
  double elapsed=cpu_us()-start;
  for (unsigned y=0;y<RH;++y) for (unsigned x=0;x<RW;++x)
    assert(screen[(y+box.y)*PITCH+x+box.x]==(x<448 ? 0xabcdefu : 0x112233u));
  printf("雙欄%s 每次 %.3f 微秒，整塊解碼 %u 次\n",change?"局部更新":"重複",elapsed/ROUNDS,decoded);
}

/* 每次上捲一列並補入新的底列。依 kernel/desktop.c 的索引圖層流程同步變動區。 */
static void replay_scroll(unsigned side) {
  enum { SW=960, SH=600, ROUNDS=400 };
  static uint32_t frame[SH][SW],layer_copy[SH][SW];
  for (unsigned y=0;y<SH;y++)
    for (unsigned x=0;x<SW;x++) frame[y][x]=x>=side && x<SW-side ? y+1 : 0;
  memcpy(layer_copy,frame,sizeof frame);
  first_content=true;
  memcpy(input_buffer.bytes,(uint8_t[]){0,0,0,1},4);
  uint64_t area=0;
  double start=cpu_us();
  for (unsigned i=0;i<ROUNDS;i++) {
    input_start=0;
    input_end=4;
    frame_damage.count=0;
    assert(copy_rectangle(&frame[0][0],SW,SH,0,0,SW,SH-1));
    for (unsigned j=0;j<frame_damage.count;j++) {
      struct Region r=frame_damage.areas[j];
      area+=r.w*r.h;
      for(unsigned y=r.y;y<r.y+r.h;y++)
        memcpy(layer_copy[y]+r.x,frame[y]+r.x,r.w*sizeof(uint32_t));
    }
    for (unsigned x=side;x<SW-side;x++) frame[SH-1][x]=layer_copy[SH-1][x]=SH+i+1;
  }
  double elapsed=cpu_us()-start;
  assert(!memcmp(layer_copy,frame,sizeof frame));
  for (unsigned y=0;y<SH;y++) for (unsigned x=0;x<SW;x++)
    assert(frame[y][x]==(x>=side && x<SW-side ? y+1+ROUNDS : 0));
  printf("捲動側欄%u 每次 %.3f 微秒，登記 %llu 像素\n",side,elapsed/ROUNDS,(unsigned long long)(area/ROUNDS));
}

/* 單獨量測固定欄比對及套用相同範圍的成本，避免把前端排版算入。 */
static void replay_edges(unsigned side,unsigned width) {
  enum { SW=1920, SH=600, ROUNDS=400 };
  static uint32_t frame[SW*SH],copy[SW*SH];
  unsigned cols=width-side*2;
  for (unsigned y=0;y<SH;y++)
    for (unsigned x=0;x<width;x++) frame[y*width+x]=x>=side && x<width-side ? y+1 : 0;
  const struct Region box={0,0,width,SH-1};
  double start=cpu_us();
  for (unsigned i=0;i<ROUNDS;i++) {
    struct DamageRegions d=rectangle_damage(frame,width,frame+width,width,box,width*SH);
    assert(d.count==1 && d.areas[0].x==side && d.areas[0].w==cols);
  }
  double compare=cpu_us()-start;
  start=cpu_us();
  for (unsigned i=0;i<ROUNDS;i++) {
    for (unsigned y=0;y<SH-1;y++) {
      unsigned at=y*width+side;
      memmove(frame+at,frame+at+width,cols*sizeof *frame);
    }
    for (unsigned y=0;y<SH-1;y++) {
      unsigned at=y*width+side;
      memcpy(copy+at,frame+at,cols*sizeof *frame);
    }
  }
  double move=cpu_us()-start;
  assert(copy[side]==1+ROUNDS);
  printf("寬%u側欄%u 比對 %.3f 搬移與同步 %.3f 微秒\n",width,side,compare/ROUNDS,move/ROUNDS);
}
/* 一個矩形含固定背景和少量細節，另與純色和密集頁面交錯比對。 */
static void replay_mixed(unsigned detail, unsigned rounds) {
  enum { RW=959, RH=68, STRIDE=960, COLS=(RW+15)/16, ROWS=(RH+15)/16 };
  static uint32_t screen[STRIDE*RH], scratch[RW*RH];
  height=RH;
  memset(screen,0,sizeof screen);
  uint8_t *p=input_buffer.bytes, *first=NULL;
  for (unsigned i=0;i<COLS*ROWS;++i) {
    if (!i) {
      *p++=2;
      memset(p,0,4);
      p+=4;
    } else if (i<=detail) {
      *p++=24;
      *p++=1;
      if (!first) first=p;
      memset(p,0,6);
      p+=6;
    } else *p++=0;
  }
  input_end=p-input_buffer.bytes;
  unsigned decoded=0;
  assert(rounds && !(rounds&1));
  double start=cpu_us();
  for (unsigned i=0;i<rounds;++i) {
    frame_damage.count=0;
    input_start=0;
    if (first) *first^=1;
    uint32_t color;
    if (buffered_solid_tile(RW,RH,&color))
      commit_solid(screen,STRIDE,(struct Region){0,0,RW,RH},color);
    else if (!commit_buffered_bands(screen,STRIDE,(struct Region){0,0,RW,RH})) {
      ++decoded;
      assert(decode_rectangle(5,scratch,RW,RH,RW));
      commit_rectangle(screen,scratch,NULL,STRIDE,RH,(struct Region){0,0,RW,RH});
    }
    assert(input_start==input_end && (frame_damage.count!=0)==(detail!=0));
    assert(screen[16]==(detail && !(i&1)));
  }
  double elapsed=cpu_us()-start;
  for (unsigned i=0;i<STRIDE*RH;++i) assert(!screen[i]);
  printf("細節格 %u 每次 %.3f 微秒，整塊解碼 %u 次\n",detail,elapsed/rounds,decoded);
}

/* 在相同預讀資料上比較原始解碼與色塊路徑，既有暫存重複使用，不計配置成本。 */
static void replay_rre(unsigned width, unsigned rows, unsigned area_w, unsigned area_h) {
  enum { PITCH=960, HEIGHT=600 };
  static uint32_t screen[PITCH*HEIGHT], scratch[PITCH*HEIGHT], expected[PITCH*HEIGHT];
  struct Region box={3,4,width,rows};
  unsigned x=(width-area_w)/2, y=(rows-area_h)/2;
  const uint8_t packet[]={0,0,0,1, 0,0,0,0, 1,0,0,0, x>>8,x,y>>8,y,
                          area_w>>8,area_w,area_h>>8,area_h};
  memcpy(input_buffer.bytes+1,packet,sizeof packet);
  height=HEIGHT;
  unsigned rounds=width*rows>10000 ? 400 : 12000;
  for (unsigned fast=0;fast<2;++fast) {
    memset(screen,0,sizeof screen);
    uint64_t submitted=0;
    double start=cpu_us();
    for (unsigned i=0;i<rounds;++i) {
      frame_damage.count=0;
      input_start=1;
      input_end=1+sizeof packet;
      input_buffer.bytes[9]=1+(i&1);
      if (fast) {
        assert(try_buffered_plan(screen,PITCH,box,true));
      } else {
        assert(decode_rectangle(2,scratch,width,rows,width));
        commit_rectangle(screen,scratch,NULL,PITCH,HEIGHT,box);
      }
      assert(input_start==input_end);
      for (unsigned j=0;j<frame_damage.count;j++)
        submitted+=frame_damage.areas[j].w*frame_damage.areas[j].h;
    }
    double elapsed=cpu_us()-start;
    if (!fast) memcpy(expected,screen,sizeof screen);
    else assert(!memcmp(expected,screen,sizeof screen));
    printf("RRE %ux%u %ux%u %s %.3f us %llu px %u B\n",width,rows,area_w,area_h,
           fast?"bands":"decode",elapsed/rounds,(unsigned long long)(submitted/rounds),
           fast?0:width*rows*4);
  }
}

/* 水平分隔線與垂直捲軸，跨格共用前景色。資料在計時前編好，逐幀改色。 */
static void replay_stripe(unsigned rw, unsigned rh, bool vertical) {
  enum { PITCH=960, HEIGHT=600 };
  static uint32_t screen[PITCH*HEIGHT], scratch[PITCH*HEIGHT];
  const struct Region box={3,4,rw,rh};
  const unsigned line=((vertical?rw:rh)/32)*16+5;
  height=HEIGHT;
  memset(screen,0,sizeof screen);
  uint8_t *p=input_buffer.bytes+1, *color=NULL;
  for (unsigned y=0;y<rh;y+=16) for (unsigned x=0;x<rw;x+=16) {
    unsigned start=vertical?x:y;
    bool hit=start<=line && line<start+16;
    bool first=hit && !color;
    *p++=(!x&&!y?2:0)|(hit?8:0)|(first?4:0);
    if (!x&&!y) {memset(p,0,4);p+=4;}
    if (first) {color=p;memset(p,0,4);p+=4;}
    if (!hit) continue;
    unsigned w=vertical?2:(rw-x<16?rw-x:16);
    unsigned h=vertical?(rh-y<16?rh-y:16):2;
    *p++=1;
    *p++=vertical?0x50:5;
    *p++=((w-1)<<4)|(h-1);
  }
  input_end=p-input_buffer.bytes;
  assert(color && input_end<=sizeof input_buffer.bytes);
  unsigned rounds=rw*rh>100000?500:3000,decoded=0;
  uint64_t submitted=0;
  double begin=cpu_us();
  for (unsigned i=0;i<rounds;++i) {
    *color=1+(i&1);
    frame_damage.count=0;
    input_start=1;
    if (!commit_buffered_bands(screen,PITCH,box)) {
      ++decoded;
      assert(decode_rectangle(5,scratch,rw,rh,rw));
      commit_rectangle(screen,scratch,NULL,PITCH,HEIGHT,box);
    }
    assert(input_start==input_end);
    for (unsigned j=0;j<frame_damage.count;++j)
      submitted+=frame_damage.areas[j].w*frame_damage.areas[j].h;
  }
  double elapsed=cpu_us()-begin;
  for (unsigned y=0;y<HEIGHT;++y) for (unsigned x=0;x<PITCH;++x) {
    unsigned axis=vertical?x-box.x:y-box.y;
    bool hit=x-box.x<rw && y-box.y<rh && axis-line<2;
    assert(screen[y*PITCH+x]==(hit?2u:0u));
  }
  printf("%s %ux%u %.3f us %llu px %u B (%u/%u)\n",vertical?"vertical":"horizontal",
         rw,rh,elapsed/rounds,(unsigned long long)(submitted/rounds),decoded?rw*rh*4:0,decoded,rounds);
}

int main(int argc, char **argv) {
  if (argc==2 && !strcmp(argv[1],"--stripes")) {
    replay_stripe(951,64,false);
    replay_stripe(64,557,true);
    replay_stripe(951,557,false);
    replay_stripe(951,557,true);
    return 0;
  }
  if (argc==2 && !strcmp(argv[1],"--rre")) {
    replay_rre(64,32,1,16);
    replay_rre(900,560,2,480);
    replay_rre(900,560,480,240);
    replay_rre(900,560,900,560);
    return 0;
  }
  if (argc==2 && !strcmp(argv[1],"--mixed")) {
    replay_mixed(0,1000);
    replay_mixed(2,1000);
    replay_mixed(8,1000);
    replay_mixed(240,1000);
    return 0;
  }
  if (argc==2 && !strcmp(argv[1],"--bands")) {
    replay("單欄",960,600,2,240);
    replay("雙欄",960,600,9,240);
    replay("列尾",959,593,10,240);
    replay("斜線",960,600,11,240);
    replay("短列",957,593,12,240);
    replay("側欄",960,600,13,240);
    replay("雙點",960,600,3,240);
    replay("重複",960,600,0,240);
    replay("密集",960,600,4,240);
    return 0;
  }
  assert(argc==1);
  replay_edges(160,960);
  replay_edges(320,960);
  replay_edges(161,961);
  replay_edges(480,1920);
  replay_scroll(0);
  replay_scroll(160);
  replay_scroll(320);
  replay_tiles(false);
  replay_tiles(true);
  replay("視窗雙點",321,221,3,3000);
  replay("視窗四角",321,221,8,3000);
  replay("視窗雙欄",321,221,9,3000);
  replay("視窗密集",321,221,4,3000);
  replay("視窗重複",321,221,0,3000);
  replay("單點",48,16,1,100000);
  replay("直線",96,48,2,30000);
  replay("橫帶兩端",900,44,3,4000);
  replay("直帶兩端",128,560,3,1800);
  replay("橫帶密集",900,44,4,4000);
  replay("橫帶單點",900,44,1,4000);
  replay("橫帶重複",900,44,0,4000);
  replay("分散",960,600,3,400);
  replay("相同",960,600,0,400);
  replay("密集",960,600,4,400);
  replay("固定側欄與頁首",960,600,5,400);
  replay("中央窄欄",960,600,6,400);
  replay("固定上下工具列",960,600,7,400);
}
