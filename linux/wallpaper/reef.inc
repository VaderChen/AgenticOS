// 魚體由截面網格、尾鰭、背鰭、腹鰭與左右胸鰭組成。深度值以相機為基準，近物遮蔽遠物。
struct ReefVertex { float x,y,z,u,v,light; };
struct ReefFish { float x,y,z,yaw,turn,pitch,beat; unsigned species; };

static struct ReefVertex reef_project(const struct ReefFish *f,float x,float y,float z,
                                      float u,float v,float light){
  float flex=fmaxf(.15f-x,0);
  z+=.15f*flex*flex*sinf(f->beat+2*x);
  float depth=f->z-f->turn*x-f->yaw*z;
  float scale=690.f/depth;
  return (struct ReefVertex){640+scale*(f->x+f->yaw*x-f->turn*z),
                             360+scale*(f->y+y+x*f->pitch),depth,u,v,light};
}
// 材質座標採各魚種的局部圖集座標，魚身網格沿脊椎逐段定義背線、腹線與半厚度。
#ifndef AQ_BORROWED
extern const unsigned char reef_fish[];
#endif
struct ReefSection { float x,top,bottom,radius; };
static const struct ReefSection profiles[4][11]={
  {{172,211,310,14},{224,218,310,29},{270,193,328,39},{350,146,351,55},{408,128,353,63},
   {496,125,353,66},{547,130,351,61},{610,158,335,54},{665,188,311,41},{694,220,287,25},{714,249,265,0}},
  {{161,218,282,9},{204,217,285,15},{244,196,309,27},{316,155,351,45},{413,119,381,60},
   {501,120,389,65},{573,134,381,59},{632,162,359,51},{684,209,335,36},{719,259,310,19},{731,277,293,0}},
  {{157,728,795,8},{205,736,793,15},{250,699,840,30},{315,649,897,51},{400,617,917,62},
   {488,617,916,59},{547,628,886,54},{607,702,850,38},{642,771,837,17},{688,804,833,10},{710,814,824,0}},
  {{165,707,790,12},{204,704,794,20},{255,668,835,37},{310,610,864,55},{392,592,874,70},
   {486,595,877,76},{547,614,873,66},{609,652,851,55},{659,697,818,43},{705,731,791,24},{724,749,776,0}}
};
static uint32_t reef_material(unsigned species,unsigned part,float u,float v,float light,float depth){
  int col=(int)(u*.5f),row=(int)(v*.5f);
  if((unsigned)col>=384 || (unsigned)(row-256*(int)(species/2))>=256)return 0;
  const uint8_t *pix=reef_fish+3*(row*768+col+(species%2)*384);
  int r=pix[0],g=pix[1],b=pix[2];
  if(r>g+66 && b>g+66){
    if(!part || species==3){
      if(g<26 && part)return 0;
      r=g+9;b=g+22;
    }else return 0;
  }
  uint32_t color=(r<<16)|(g<<8)|b;
  color=light>1?aq_mix(color,0xe8fcff,(light-1)*250):aq_mix(0x03142a,color,light*256);
  return aq_mix(color,0x06559c,(depth-10)*6)|0x1000000;
}
static void reef_triangle(struct ReefVertex a,struct ReefVertex b,struct ReefVertex c,
                          unsigned species,unsigned part){
  float bx=b.x-a.x,by=b.y-a.y,cx=c.x-a.x,cy=c.y-a.y,det=bx*cy-by*cx;
  if(fabsf(det)<.001f)return;
  int left=fmaxf(0,ceilf(fminf(a.x,fminf(b.x,c.x))));
  int right=fminf(AQUA_W-1,fmaxf(a.x,fmaxf(b.x,c.x)));
  int top=fmaxf(0,ceilf(fminf(a.y,fminf(b.y,c.y))));
  int bottom=fminf(AQUA_H-1,fmaxf(a.y,fmaxf(b.y,c.y)));
  bx/=det;by/=det;cx/=det;cy/=det;
  for(int y=top;y<=bottom;y++)for(int x=left;x<=right;x++){
    float s=(x-a.x)*cy-(y-a.y)*cx,t=(y-a.y)*bx-(x-a.x)*by;
    if(s<-.0001f || t<-.0001f || s+t>1.0001f)continue;
    float z=a.z+s*(b.z-a.z)+t*(c.z-a.z);
    int k=y*AQUA_W+x;
    uint16_t d=(uint16_t)(65535-z*1500);
    if(tank.depth[k]>=d)continue;
    uint32_t pigment=reef_material(species,part,a.u+s*(b.u-a.u)+t*(c.u-a.u),
      a.v+s*(b.v-a.v)+t*(c.v-a.v),a.light+s*(b.light-a.light)+t*(c.light-a.light),z);
    if(!pigment)continue;
    tank.depth[k]=d;
    pigment&=0xffffff;
    tank.image[k]=part?aq_mix(tank.image[k],pigment,part>=4?133:226):pigment;
  }
}
static void reef_mesh(struct ReefFish f,unsigned part,int rows,int cols){
  struct ReefVertex grid[2][33];
  const struct ReefSection *profile=profiles[f.species];
  float origin=profile[0].x,scale=2/(profile[10].x-origin);
  float mid=(profile[0].top+profile[0].bottom)*.5f;
  // 脊椎周圍使用封閉橫截面，鰭膜與尾柄共享接縫並隨水流偏轉。
  for(int i=0;i<=rows;i++){
    float t=(float)i/rows;
    int knot=i==rows?9:(int)(t*10);
    struct ReefSection a=profile[knot],b=profile[knot+1];
    float k=t*10-knot;
    float u=a.x+(b.x-a.x)*k,top=a.top+(b.top-a.top)*k,bottom=a.bottom+(b.bottom-a.bottom)*k;
    float radius=a.radius+(b.radius-a.radius)*k;
    struct ReefVertex *row=grid[i%2],*prev=grid[1-i%2];
    for(int j=0;j<=cols;j++){
      float q=(float)j/cols,x=u,v,z,light;
      if(!part){
        float ny=cosf(q*6.2831853f),nz=sinf(q*6.2831853f);
        float side=f.turn*(2*t-1)*.58f+f.yaw*nz;
        float gloss=fmaxf(0,side*.82f-ny*.57f);
        gloss*=gloss;gloss*=gloss;gloss*=gloss;
        light=.75f-.19f*ny+.21f*side+.13f*gloss*gloss+.04f*sinf(15*t+3*ny+f.beat*.36f);
        v=top+(bottom-top)*(.5f+.5f*ny);
        z=radius*nz;
      }else if(part==1){
        x=origin*(1-t);
        v=mid+(2*q-1)*((profile[0].bottom-profile[0].top)*.50f+t*142);
        z=3*sinf(q*18)*t;
        light=.97f-.12f*q;
      }else if(part<=3){
        float offset=q*175;
        v=part==2?top-offset:bottom+offset;
        z=offset*.036f*sinf(f.beat+5*t);
        light=part==2?1.02f:.85f;
      }else{
        static const float joints[][4]={{542,270,-112,14},{553,302,-68,-61},{507,791,-91,-28},{538,777,-78,0}};
        const float *joint=joints[f.species];
        x=joint[0]+joint[2]*t;
        v=joint[1]+joint[3]*t+(q-.5f)*t*83;
        z=(part==4?1:-1)*(47+t*(63+22*sinf(f.beat*.67f)));
        light=.89f+.13f*cosf(26*q);
      }
      row[j]=reef_project(&f,(x-origin)*scale-1,(v-mid)*scale,z*scale,x,v,light);
      if(i && j){
        reef_triangle(prev[j-1],prev[j],row[j],f.species,part);
        reef_triangle(prev[j-1],row[j],row[j-1],f.species,part);
      }
    }
  }
}
static void reef_school(float t){

  for(int i=0;i<13;i++){
    // 在推進與滑行間緩慢切換，轉彎前增加尾拍，胸鰭獨立修正姿態。
    float cycle=.67f*t+i*1.34f;
    float a=t*(.118f+.009f*(i%5))+i*2.39996f+.69f+.078f*sinf(cycle);
    float lane=i%6<3?13.1f+(i%6)*2.67f:25.7f+(i%6-3)*2.6f;
    float depth=lane+1.58f*sinf(a);
    float width=depth*(.56f+.062f*(i%4));
    float dx=-width*sinf(a),dz=-1.58f*cosf(a),inv=1/sqrtf(dx*dx+dz*dz);
    float y=(i*167%442-215+33*sinf(.51f*t+3*i))*depth/690;
    unsigned species=i==6 || i==11?2:i==4 || i==9?3:i%2;
    struct ReefFish f={width*cosf(a),y,depth,dx*inv,dz*inv,.115f*cosf(.51f*t+3*i),
      t*(5+i%3)+i+2.54f*sinf(cycle)+.6f*sinf(2*a),species};
    reef_mesh(f,0,depth<20?40:20,depth<20?32:16);
    for(unsigned part=1;part<=5;part++)reef_mesh(f,part,part==2 || part==3?20:6,part==1?16:6);
  }
}
