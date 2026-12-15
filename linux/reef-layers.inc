// 靜態層的高位元組儲存遮擋深度。每幀只更新水面光線、氣泡和穿插其間的魚群。
#include <zlib.h>
extern const unsigned char reef_rgb[],reef_rgb_end[];
static bool reef_load_layers(void){
  uLongf bytes=AQUA_SIZE*3;
  uint8_t *rgb=(uint8_t *)tank.image;
  if(uncompress(rgb,&bytes,reef_rgb,(uintptr_t)reef_rgb_end-(uintptr_t)reef_rgb)!=Z_OK ||
     bytes!=AQUA_SIZE*3)return false;
  for(int i=0;i<AQUA_SIZE;i++){
    int x=i%AQUA_W,y=i/AQUA_W;
    int r=rgb[3*i],g=rgb[3*i+1],b=rgb[3*i+2];
    // 把礁岩放在兩條游動深度帶之間，避免魚在轉身時被切成兩段。
    bool water=b>r+73 && b>g+45 && g>r+49 && (x>227 || y<126) && (x<910 || y<242);
    unsigned layer=!water && (x<480 || x>700 || y>530)?124:0;
    tank.base[i]=(layer<<24)|(r<<16)|(g<<8)|b;
  }
  return true;
}
// 軟珊瑚由固定基座長出觸手。水流分為緩慢湧浪與局部渦流，末端延後跟隨。
struct ReefColony {
  float x,y,width,height;
  uint32_t stem,tip;
  unsigned count;
};
static void reef_polyp(float x,float y,float radius,uint32_t tint,float shine){
  int left=(int)(x-radius),right=(int)(x+radius);
  int top=(int)(y-radius),bottom=(int)(y+radius);
  float inv=1/(radius*radius);
  for(int j=top;j<=bottom;j++)for(int i=left;i<=right;i++){
    float a=i-x,b=j-y,d=(a*a+b*b)*inv;
    if(d>=1 || (unsigned)i>=AQUA_W || (unsigned)j>=AQUA_H)continue;
    int k=j*AQUA_W+i;
    float glow=(1-d)*.65f-(a+b)*.24f;
    uint32_t color=aq_mix(0x0e182a,tint,shine*(169+glow*115));
    color=aq_mix(color,0xe4fffa,(glow-.49f)*84);
    tank.image[k]=aq_mix(tank.image[k],color,530*(1-d));
    tank.depth[k]=34800;
  }
}
static void reef_soft_corals(float t){
  static const struct ReefColony colonies[]={
    {235,547,51,59,0x598950,0xcdfa8e,133},
    {858,420,38,49,0x956282,0xffcdc0,96},
    {1190,576,45,48,0x896144,0xffbf66,96}
  };
  tank.seed=933;
  for(unsigned c=0;c<sizeof colonies/sizeof *colonies;c++){
    const struct ReefColony *bed=colonies+c;
    for(unsigned i=0;i<bed->count;i++){
      float z=2.f*i/bed->count-1;
      float u=(2*aq_random()-1)*sqrtf(1-z*z);
      float root=bed->x+bed->width*u*.77f,base=bed->y+bed->width*z*.27f;
      float length=bed->height*(.5f+aq_random()*.52f)*(1-.34f*u*u-.21f*z*z);
      float phase=t*1.12f-root*.009f+z*.29f;
      float flow=.31f*sinf(phase)+.12f*sinf(phase*1.67f+.61f*z);
      float lag=.36f*sinf(phase-.93f)+.11f*sinf(phase*1.67f-.8f);
      float roll=.19f*cosf(phase)+.065f*sinf(t*2+i);
      float spread=.52f*u+.21f*(aq_random()-.5f);
      float size=1.42f+aq_random()*1.17f;
      int steps=(int)(length*1.25f)+1;
      for(int n=0;n<=steps;n++){
        float s=(float)n/steps;
        float bend=spread+s*(flow+(lag-flow)*s)+roll*4*s*(1-s);
        float x=root+length*s*bend;
        float y=base-length*s*(1-.32f*bend*bend-.12f*z*s);
        float radius=size*(1-.44f*s);
        uint32_t color=aq_mix(bed->stem,bed->tip,155*s*s);
        reef_polyp(x,y,radius,color,.51f+.57f*s);
        if(n==steps)reef_polyp(x,y,size*1.16f,bed->tip,1.12f);
      }
    }
  }
}
static void reef_compose(float t){
  for(int i=0;i<AQUA_SIZE;i++){
    tank.image[i]=tank.base[i]&0xffffff;
    tank.depth[i]=(tank.base[i]>>24)<<8;
  }
  // 焦散由兩個不同頻率的波面相交產生，只照亮沙床和礁面。
  float ripple[AQUA_W];
  for(int x=0;x<AQUA_W;x++)ripple[x]=sinf(.034f*x+1.5f*t)+.43f*sinf(.081f*x-t);
  for(int y=250;y<AQUA_H;y++){
    int shift=74+68*sinf(y*.045f+t*.55f);
    float v=sinf(.094f*y-t)+.32f*sinf(y*.16f+1.3f*t);
    for(int x=0;x<AQUA_W;x++){
      int k=y*AQUA_W+x;
      if(!tank.depth[k])continue;
      float wave=ripple[(x+shift)%AQUA_W]+v;
      if(fabsf(wave)<.23f)tank.image[k]=aq_mix(tank.image[k],0xcdfaff,24-103*fabsf(wave));
    }
  }
  reef_soft_corals(t);
  // 氣泡柱位在前後兩群魚之間，與魚共用深度測試。
  tank.seed=718;
  for(int i=0;i<490;i++){
    float origin=aq_random()*624,speed=87+aq_random()*73;
    float y=604-fmodf(origin+t*speed,624),rise=(610-y)/610;
    float x=550+(8+rise*50)*(aq_random()+aq_random()-1)+8*sinf(8*rise+t*1.5f);
    float r=.53f+aq_random()*1.52f;
    for(int j=-2;j<=2;j++)for(int k=-2;k<=2;k++){
      int a=(int)x+k,b=(int)y+j;
      if((unsigned)a>=AQUA_W || (unsigned)b>=AQUA_H)continue;
      float d=(j*j+k*k)/(r*r);
      if(d>1.07f)continue;
      int idx=b*AQUA_W+a;
      if(tank.depth[idx]>32900)continue;
      tank.depth[idx]=32900;
      aq_dot(a,b,0xe0faff,d>.53f?82:j<0?132:22);
    }
  }
}
