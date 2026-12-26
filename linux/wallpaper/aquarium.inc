// 原生水族箱。底景僅在切換生態時建立，動態物件依單調時間取樣。
#include <math.h>
#include "aquarium-clock.h"
enum { AQUA_W=1280, AQUA_H=720, AQUA_SIZE=AQUA_W*AQUA_H };
#ifdef AQ_BORROWED
// 原生繪圖只在同步呼叫期間借用客體緩衝區，每個執行緒各自保存指標。
static _Thread_local const unsigned char *reef_rgb,*reef_rgb_end,*reef_fish;
static _Thread_local
#else
static
#endif
struct {
  uint32_t *base,*image,seed;
  uint16_t *depth;
  unsigned type;
  uint64_t frame;
} tank;
static float aq_random(void) {
  tank.seed=tank.seed*1664525u+1013904223u;
  return (tank.seed>>8)*(1.f/16777216.f);
}
static uint32_t aq_mix(uint32_t a,uint32_t b,int f) {
  unsigned t=f<0?0:f>256?256:(unsigned)f;
  return ((((a&0xff00ff)*(256-t)+(b&0xff00ff)*t)>>8)&0xff00ff) |
         ((((a&0xff00)*(256-t)+(b&0xff00)*t)>>8)&0xff00);
}
static void aq_dot(int x,int y,uint32_t color,int alpha) {
  if ((unsigned)x>=AQUA_W || (unsigned)y>=AQUA_H) return;
  uint32_t *p=tank.image+y*AQUA_W+x;
  *p=aq_mix(*p,color,alpha);
}
static void aq_oval(float x,float y,float w,float h,uint32_t color,int alpha) {
  if (w<=0 || h<=0) return;
  for(int j=(int)ceilf(y-h);j<=y+h;j++){
    float v=(j-y)/h,span=w*sqrtf(fmaxf(0,1-v*v));
    for(int i=(int)ceilf(x-span);i<=x+span;i++)
      aq_dot(i,j,color,alpha);
  }
}
static void aq_leaf(int x,int y,int length,float bend,uint32_t color,float phase) {
  for(int i=0;i<length;i++){
    float t=(float)i/length, f=sinf(3.14159f*t);
    int center=x+(int)(bend*t+length*.075f*sinf(6*t+phase)*t);
    int w=(int)((3+.065f*length)*f);
    for(int j=-w;j<=w;j++)
      aq_dot(center+j,y-i,aq_mix(color,0xbce95a,(int)(90*t)+j*42/(w+1)),220);
    aq_dot(center,y-i,0xf1fbb9,70);
  }
}
#include "reef-layers.inc"
static void aq_landscape(bool sea) {
  if(sea && reef_load_layers())return;
  tank.seed=194;
  float rays[AQUA_W+360];
  for(int i=0;i<AQUA_W+360;i++)
    rays[i]=powf(.5f+.5f*sinf(i*.026f+1.7f*sinf(i*.054f)),3)*.65f+.35f*powf(.5f+.5f*sinf(i*.117f),4);
  for(int y=0;y<AQUA_H;y++){
    float depth=y/720.f;
    uint32_t water=aq_mix(0x449880,0x06252a,256*sqrtf(depth));
    for(int x=0;x<AQUA_W;x++){
      float light=1-depth,s=1-abs(x-610)*.0011f;
      float ripple=y<58?(58-y)*(.5f+.5f*sinf(y*3.1f+5*sinf(x*.022f+y*.19f)+sinf(.1f*x))):0;
      int k=x+((1280-x)*y)/2880;
      tank.image[y*AQUA_W+x]=aq_mix(water,0xe6ffd2,
        (int)(light*light*s*(58+110*rays[k])+ripple+aq_random()*5));
    }
  }
  for(int i=0;i<130;i++){
    int x=aq_random()*1280,h=50+aq_random()*190+abs(x-640)*.28f;
    aq_leaf(x,660,h,aq_random()*110-55,0x123e39,i);
  }
  for(int y=570;y<720;y++)for(int x=0;x<1280;x++){
    if(y<610+16*sinf(x*.009f)+9*sinf(.021f*x))continue;
    float wave=sinf(x*.031f+4*sinf(y*.066f))+sinf(y*.22f+3*cosf(x*.045f));
    tank.image[y*AQUA_W+x]=aq_mix(0x302e21,0xab9960,
      22+45*(1+sinf(y*.025f-2))+40*aq_random()+42*expf(-wave*wave*22));
  }
  for(int i=0;i<2600;i++){
    int x=aq_random()*1280,y=630+aq_random()*90;
    float r=1+aq_random()*7;
    aq_oval(x,y,r,r*.54f,0x011424,125);
    aq_oval(x,y-1,r*.85f,r*.32f,0xcfac70,aq_random()*136);
  }
  for(int i=0;i<66;i++){
    float x=aq_random()*1280,y=625+aq_random()*95,r=16+aq_random()*86;
    if(x>350&&x<885)continue;
    for(int j=0;j<8;j++)aq_oval(x-j,y-j*3,r*(1-.06f*j),r*.62f,
      aq_mix(0x0b221c,0x6c7754,j*18),240);
  }
  for(int i=0;i<184;i++){
    int x=aq_random()*1280;
    int length=50+aq_random()*310*abs(x-640)/640;
    aq_leaf(x,726,length,aq_random()*length*.82f-length*.4f,0x164424,i);
  }
  memcpy(tank.base,tank.image,AQUA_SIZE*sizeof(uint32_t));
}
// 從尾柄到頭部的橢圓截面；尾鰭及胸鰭以不同相位擺動。
static void aq_fish(float cx,float cy,float r,int dir,int kind,float phase,int opacity){
  const uint32_t colors[]={0xf48627,0x12c1d9,0xf6cb36,0xff7216,0x416ae1};
  uint32_t body=colors[kind],fin=kind==4?0xffcf21:kind==1?0xd93847:body;
  float h=r*(kind==1?.29f:kind==3?.53f:.62f),beat=sinf(phase);
  int x=(int)cx,y=(int)cy;
  for(int i=0;i<r*.76f;i++){
    float t=i/(r*.76f),swing=beat*t*t;
    int mid=y+h*.39f*swing,extent=h*(.18f+t*.84f);
    int xx=x-dir*(int)(r*.79f+i);
    for(int j=-extent;j<=extent;j++){
      if(t>.7f+.31f*abs(j)/(extent+1))continue;
      aq_dot(xx,mid+j,aq_mix(fin,0xffedb5,(int)(35+32*sinf(j*22.f/(extent+1)))),opacity*3/4);
    }
  }
  for(int i=0;i<r;i++){
    float u=i/r;
    int xx=x+dir*(i-(int)(r*.73f));
    int extent=h*(1.18f-.4f*u+.18f*sinf(3*u));
    for(int j=h*.44f;j<extent;j++){
      aq_dot(xx,y-j,aq_mix(body,0x102534,45+(i%4)*16),opacity*3/4);
      if(u<.66f)aq_dot(xx,y+j,fin,opacity/2);
    }
  }
  for(int i=-(int)r;i<=(int)r;i++){
    float u=i/r;
    int xx=x+dir*i;
    float extent=h*sqrtf(fmaxf(0,1-u*u))*(.91f+.29f*u);
    for(int j=-(int)extent;j<=extent;j++){
      float v=j/h;
      uint32_t c=body;
      if(kind==3){
        float stripe=fminf(fabsf(u-.48f-.12f*v),fminf(fabsf(u+.16f+.14f*v*v),fabsf(u+.75f)));
        if(stripe<.155f)c=stripe<.103f?0xfff9e3:0x292338;
      }else if(kind==4){
        if((v<-.04f && u<.35f && (v<-.53f || u<-.28f))||fabsf(v+.22f+.26f*u)<.12f)c=0x102044;
      }else if(kind==1){
        if(v>.03f && u<.16f)c=0xf22c3b;
        if(fabsf(v+.16f)<.14f)c=0x7bfeff;
      }else if(kind==0 && sinf(8*u+2*v)+sinf(6*v-3*u)>.66f)c=0xffedc6;
      else if(kind==2 && fabsf(u-.55f+.14f*v)<.09f)c=0x352839;
      int shade=(int)(92*(v*v+u*u)-34*v);
      c=aq_mix(c,0x0b2140,shade);
      c=aq_mix(c,0xffffde,(int)(52*fmaxf(0,1-6*(v+.36f)*(v+.36f)-u*u)));
      aq_dot(xx,y+j,c,opacity);
    }
  }
  aq_oval(x-dir*r*.14f,y+h*.29f,r*.29f,h*(.16f+.07f*beat),0xffefd0,opacity/3);
  float eye=r*.103f+1;
  aq_oval(x+dir*r*.66f,y-h*.16f,eye+1,eye+1,0xffdfa0,opacity);
  aq_oval(x+dir*r*.66f,y-h*.16f,eye,eye,0x051626,opacity);
  aq_oval(x+dir*r*.69f,y-h*.23f,eye*.33f,eye*.33f,0xffffff,opacity);
}
#include "reef.inc"
#include "reef-crabs.inc"
static const uint32_t *aq_render(unsigned type,uint64_t ms){
#ifndef AQ_BORROWED
  if(!tank.base){
    tank.base=malloc(AQUA_SIZE*2*sizeof(uint32_t));
    if(!tank.base)return NULL;
    tank.image=tank.base+AQUA_SIZE;
  }
  bool sea=type==2;
  if(sea && !tank.depth)tank.depth=malloc(AQUA_SIZE*sizeof *tank.depth);
  if(!sea && tank.depth){free(tank.depth);tank.depth=NULL;}
#else
  bool sea=type==2;
#endif
  uint64_t frame=aq_frame_at(ms);
  if(tank.type==type && tank.frame==frame)return tank.image;
#ifdef AQ_SUBMIT
  if(!sea || tank.depth){
    const uint64_t request[8]={type,ms,tank.type!=type,(uintptr_t)tank.base,(uintptr_t)tank.depth,
      (uintptr_t)reef_rgb,(uintptr_t)reef_rgb_end-(uintptr_t)reef_rgb,(uintptr_t)reef_fish};
    if(AQ_SUBMIT(request)){
      tank.type=type;tank.frame=frame;
      return tank.image;
    }
  }
#endif
  if(tank.type!=type){
    aq_landscape(sea);
    tank.type=type;tank.frame=UINT64_MAX;
  }
  tank.frame=frame;
  float t=(frame%(86400*AQUA_FPS))/(float)AQUA_FPS;
  if(sea && tank.depth)reef_compose(t);
  else if(sea){for(int i=0;i<AQUA_SIZE;i++)tank.image[i]=tank.base[i]&0xffffff;}
  else memcpy(tank.image,tank.base,AQUA_SIZE*sizeof(uint32_t));
  tank.seed=83;
  for(int i=0;i<180;i++){
    float x=aq_random()*1280,y=aq_random()*720,speed=4+aq_random()*16;
    aq_dot(x+7*sinf(t*.5f+i),720-fmodf(y+speed*t,720),0xdefaff,97);
  }
  if(sea && tank.depth)reef_school(t);
  else for(int i=0;i<25;i++){
    int dir=(i/4)%2?1:-1;
    float r=i<13?11+i*.65f:24+(i%6)*5;
    float phase=t*(3.4f+i%4)+i*1.81f;
    float pos=fmodf(1560+i*343+(32+i%7*6)*t,1560)-140;
    float x=dir>0?pos:1280-pos;
    float y=128+(i*113)%402+39*sinf(t*.41f+i*2.4f)+4*sinf(phase*.5f);
    int kind=sea?(i%3==0?2:3+i%2):(i<17?1:0);
    aq_fish(x,y,r,dir,kind,phase,i<13?115:241);
  }
  if(sea)reef_crabs(t);
  if(!sea)for(int i=0;i<49;i++){
    float y=702-fmodf(i*87+t*(28+i%8*7),744);
    float x=(i%2?215:1018)+16*sinf(i*33+t*1.7f)+i%6*8;
    float r=1.5f+(i%6)*.66f;
    aq_oval(x,y,r,r,0xb5fcff,87);
    aq_oval(x,y,r*.76f,r*.76f,0x16657c,151);
    aq_dot(x-1,y-r*.55f,0xffffff,213);
  }
  return tank.image;
}

// 暫停及縮圖共用最近的完整畫面，只有尚未建立此場景時才繪製起始幀。
static inline const uint32_t *aq_still(unsigned type){
  return tank.image && tank.type==type?tank.image:aq_render(type,0);
}
