// 由時間直接求出每隻蟹的位置。跳幀、暫停與 Apple 宿主切換均不需保存動畫狀態。
struct ReefCrab { float x,y,size,step,breath; int dir; };
static bool reef_crab_pose(unsigned lane,float t,struct ReefCrab *p){
  // 每日恰好 1800 輪，跨午夜延續尚未走完的路程。
  float clock=t+48-16*lane;
  unsigned round=(unsigned)(clock/48);
  unsigned seed=(round%1800)*3+lane+1;
  seed^=seed>>16;seed*=0x7feb352du;seed^=seed>>15;seed*=0x846ca68bu;seed^=seed>>16;
  float age=clock-round*48-(seed&255)*.035f;
  float duration=28+((seed>>8)&255)*.042f;
  if(age<0 || age>duration)return false;
  p->dir=(seed>>31)?1:-1;
  float walk=age/duration;
  // 以平滑週期調速，短暫駐足時，腳步也隨實際行進距離放慢。
  float turns=5+((seed>>16)&3),phase=((seed>>18)&255)*.02454f;
  float progress=walk+.97f*(sinf(6.2831853f*turns*walk+phase)-sinf(phase))/(6.2831853f*turns);
  float distance=progress*(AQUA_W+96);
  p->x=p->dir>0?distance-48:AQUA_W+48-distance;
  p->size=.76f+.13f*lane;
  p->step=distance*.32f/p->size;
  p->breath=age*2.7f+phase;
  float star=(p->x-610)*.009f;
  float bank=fminf(1,fmaxf(0,(fabsf(p->x-640)-306)/146));
  p->y=673+14*lane+bank*(15-7*lane)+2.6f*sinf(distance*.021f+phase)+fmaxf(0,1-star*star)*(20-6*lane);
  return true;
}

#include "reef-crab-textures.h"

// 由端點決定每段肢體的局部座標，預乘後雙線性取樣，透明邊界不混入底色。
static void crab_part(const uint32_t *map,int w,int h,float x,float y,float dx,float dy,
                      float thickness,unsigned light){
  float inv=1/sqrtf(dx*dx+dy*dy+.0001f);
  float ax=dx*inv,ay=dy*inv;
  float padx=fabsf(ay*thickness)*.5f+1,pady=fabsf(ax*thickness)*.5f+1;
  int right=(int)(fmaxf(x,x+dx)+padx),bottom=(int)(fmaxf(y,y+dy)+pady);
  float us=inv*(w-1),vs=(h-1)/thickness;
  for(int j=(int)(fminf(y,y+dy)-pady);j<=bottom;j++){
    if((unsigned)j>=AQUA_H)continue;
    for(int i=(int)(fminf(x,x+dx)-padx);i<=right;i++){
      if((unsigned)i>=AQUA_W)continue;
      float a=i-x,b=j-y,u=(a*ax+b*ay)*us,v=(b*ax-a*ay)*vs+.5f*(h-1);
      if(u<0 || u>=w-1 || v<0 || v>=h-1)continue;
      int col=(int)u,row=(int)v;
      unsigned fx=(u-col)*256,fy=(v-row)*256;
      const uint32_t *q=map+row*w+col;
      uint32_t rgb=aq_mix(aq_mix(q[0],q[1],fx),aq_mix(q[w],q[w+1],fx),fy);
      unsigned alpha=(((q[0]>>24)*(256-fx)+(q[1]>>24)*fx)*(256-fy)
                    +((q[w]>>24)*(256-fx)+(q[w+1]>>24)*fx)*fy)>>16;
      if(!alpha)continue;
      uint32_t *dst=tank.image+j*AQUA_W+i;
      *dst=aq_mix(*dst,0,alpha+1)+aq_mix(0,rgb,light);
    }
  }
}
static void reef_crabs(float t){
  for(unsigned lane=0;lane<3;lane++){
    struct ReefCrab p;
    if(!reef_crab_pose(lane,t,&p))continue;
    float x=p.x,y=p.y,s=p.size;
    float cy=y-s*(11+.62f*cosf(2*p.step)+.5f*sinf(p.breath));
    unsigned light=222+lane*16;
    for(int i=1;i<=5;i++)aq_oval(x+2,y-1,(12+3*i)*s,(2+i)*s,0x2c1b31,27);
    for(int side=-1;side<=1;side+=2){
      float h=side*s;
      for(int leg=0;leg<4;leg++){
        float gait=p.step+leg*3.14159f+(side<0?3.14159f:0);
        float lift=fmaxf(0,sinf(gait)),stride=-p.dir*cosf(gait);
        float knee=x+h*(25-2*leg)+s*stride*1.6f;
        float high=cy+s*(leg*2-5-lift*2);
        float toe=x+h*(35-4*leg)+s*stride*3;
        float low=y+s*(leg*1.7f-4-5*lift);
        aq_oval(toe,y+s*(leg*1.7f-4),3*s,s,0x291929,90-75*lift);
        crab_part(crab_arm,24,8,x+9*h,cy+2*s,knee-x-8*h,high-cy-2*s,5*h,light-35);
        crab_part(crab_toe,27,6,knee-h,high-s,toe-knee+h,low-high+s,4*h,light);
      }
    }
    crab_part(crab_shell,56,29,x-18*s,cy,36*s,0,19*s,light);
    for(int side=-1;side<=1;side+=2){
      float h=side*s,claw=cy-s*(4+3*sinf(p.breath+side));
      crab_part(crab_arm,24,8,x+10*h,cy+4*s,12*h,claw-cy,6*h,light-30);
      crab_part(crab_claw,22,23,x+26*h,claw,-15*h,0,-16*h,light);
    }
  }
}
