// 定鏡場景。以兩張可平鋪的分形雜訊做平流，逐格只需取樣天空範圍。
#pragma once
#include <stdint.h>
#include <math.h>
enum { DAY_W=1280,DAY_H=720,DAY_PIXELS=DAY_W*DAY_H, CLOUD_TILE=512 };
struct DayClouds {
  uint8_t noise[2][CLOUD_TILE*CLOUD_TILE];
  uint16_t sky[DAY_W];
};
static float cloud_hash(unsigned x,unsigned y,unsigned seed) {
  uint32_t h=x*0x9e3779b1u+y*0x85ebca77u+seed;
  h^=h>>16; h*=0x7feb352du; h^=h>>15; h*=0x846ca68bu; h^=h>>16;
  return (h>>8)*(1.f/16777216.f);
}
static float cloud_smooth(float t){return t*t*(3-2*t);}
// 每個格點只雜湊一次。依列重用相鄰格點，保留原有的浮點混色順序。
static void cloud_layer(uint8_t *tile,unsigned seed) {
  float row[CLOUD_TILE],grid[7][2][CLOUD_TILE/2+1];
  // 同一尺度的水平權重每列都相同，預先計算一個週期。
  float weights[7][128];
  for(unsigned scale=128,k=0;scale>=2;scale/=2,k++)
    for(unsigned x=0;x<scale;x++)weights[k][x]=cloud_smooth(x/(float)scale);
  for(unsigned y=0;y<CLOUD_TILE;y++){
    float weight=.46f;
    for(unsigned scale=128,k=0;scale>=2;scale/=2,k++){
      unsigned n=4u<<k,j=y>>(7-k);
      if(y%scale==0){
        for(unsigned z=(y?1:0);z<=1;z++){
          float *line=grid[k][(j+z)&1];
          for(unsigned i=0;i<n;i++)line[i]=cloud_hash(i,(j+z)%n,seed+scale*1723);
          line[n]=line[0];
        }
      }
      float *top=grid[k][j&1],*bottom=grid[k][(j+1)&1];
      float v=weights[k][y&(scale-1)];
      for(unsigned i=0;i<n;i++){
        float a=top[i],b=top[i+1],c=bottom[i],d=bottom[i+1];
        float *dst=row+i*scale;
        for(unsigned x=0;x<scale;x++){
          float u=weights[k][x];
          float value=(a+(b-a)*u)*(1-v)+(c+(d-c)*u)*v;
          dst[x]=(k?dst[x]:0)+weight*value;
        }
      }
      weight*=.56f;
    }
    for(unsigned x=0;x<CLOUD_TILE;x++)tile[y*CLOUD_TILE+x]=(uint8_t)(row[x]*248);
  }
}
static void clouds_init(struct DayClouds *clouds,unsigned seed) {
  // 原片半尺寸的屋脊、十字架、鐘樓與山稜。邊緣朝天空內縮並柔化。
  static const int horizon[][2]={
    {0,0},{105,0},{106,43},{107,49},{108,113},{159,137},{159,145},{151,148},
    {151,174},{182,187},{214,186},{224,169},{224,125},{229,119},{229,105},
    {224,98},{224,87},{235,78},{240,62},{244,78},{248,88},{249,98},
    {250,105},{250,119},{254,126},{279,109},{284,92},{289,109},{336,195},
    {364,172},{378,160},{393,141},{407,129},{425,125},{465,113},{479,116},
    {513,110},{540,97},{568,99},{570,0},{640,0}};
  for(unsigned k=1;k<sizeof horizon/sizeof *horizon;k++){
    int x0=horizon[k-1][0]*2,x1=horizon[k][0]*2,y0=horizon[k-1][1]*2,y1=horizon[k][1]*2;
    if(x1<=x0)continue;
    for(int x=x0;x<x1;x++){
      int h=y0+(y1-y0)*(x-x0)/(x1-x0)-5;
      clouds->sky[x]=h>0?h:0;
    }
  }
  for(unsigned l=0;l<2;l++)cloud_layer(clouds->noise[l],seed+l*91771);
}
static unsigned cloud_sample(const uint8_t *row,unsigned t) {
  unsigned x=(t>>8)&511,f=t&255;
  return (row[x]*(256-f)+row[(x+1)&511]*f)>>8;
}
static void clouds_draw(const struct DayClouds *clouds,uint32_t *pixels,uint64_t ms) {
  // 由天空本身決定散射光，夜間降低對比，避免產生白色光斑。
  unsigned sky=pixels[45*DAY_W+671],r=sky>>16&255,g=sky>>8&255,b=sky&255;
  unsigned light=(r+2*g+b)/4;
  unsigned tint[3]={(b*2+light+90)/4,(g+light*2+96)/4,(r*2+light+115)/4};
  for(unsigned y=0;y<400;y++){
    const uint8_t *a=clouds->noise[0]+((y*2)&511)*512;
    const uint8_t *brow=clouds->noise[1]+((y*3)&511)*512;
    unsigned wind=(unsigned)(ms*127/100),slow=(unsigned)(ms*53/100);
    for(unsigned x=200;x<1148;x++){
      if(y>=clouds->sky[x])continue;
      int f=cloud_sample(a,x*142+wind)*3+cloud_sample(brow,x*249+slow)-456;
      if(f<=0)continue;
      unsigned edge=clouds->sky[x]-y;
      unsigned opacity=(unsigned)(f>210?210:f)*(edge<26?edge:26)/37;
      uint32_t *p=&pixels[y*DAY_W+x],color=*p&0xff000000;
      for(unsigned c=0;c<3;c++){
        unsigned v=(*p>>(8*c))&255;
        unsigned lit=tint[c]+light/8+(unsigned)(f>200?65:f/3);
        if(lit>255)lit=255;
        color|=((v*(256-opacity)+lit*opacity)>>8)<<(8*c);
      }
      *p=color;
    }
  }
}
