#include "../linux/graphics/damage.h"
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static uint32_t sample(const struct FrameSpec *f,const uint32_t *p,const uint32_t *layer,unsigned x,unsigned y) {
    unsigned px=x,py=y,w=f->dw,h=f->dh;
    if(f->rotation==90){px=y;py=w-1-x;}
    if(f->rotation==180){px=w-1-x;py=h-1-y;}
    if(f->rotation==270){px=h-1-y;py=x;}
    if(f->rotation%180){unsigned k=w;w=h;h=k;}
    x=px*f->sw/w;y=py*f->sh/h;
    uint32_t v=p[y*f->sw+x];
    if(y<f->bar_height){unsigned row=f->bar_height+y/4;
      v^=p[row*f->sw+(x>5?x-5:0)]; v+=p[row*f->sw+(x+5<f->sw?x+5:f->sw-1)];}
    if((v>>24)==254 && (v&0xffffff)<f->layer_pixels)v=layer[v&0xffffff];
    return v;
}
int main(void){
    struct DamageHistory state={0};
    struct FrameSpec f={.sw=20,.sh=12,.dw=43,.dh=31,.bar_height=4,.layer_pixels=5};
    uint32_t src[240]={0},layer[5]={11,22,33,44,55},panel[43*31]={0};
    for(unsigned rot=0;rot<360;rot+=90){
      f.rotation=rot;
      for(unsigned step=0;step<260;step++){
        if(step<240)src[(step*37)%240]+=step*3+1;
        else{src[161]=0xfe000002;layer[2]++;}
        struct Region a=graphics_damage(&state,&f,src,layer);
        for(unsigned y=0;y<f.dh;y++)for(unsigned x=0;x<f.dw;x++){
          uint32_t col=sample(&f,src,layer,x,y);
          if(x>=a.x&&x<a.x+a.w&&y>=a.y&&y<a.y+a.h)panel[y*f.dw+x]=col;
          assert(panel[y*f.dw+x]==col);
        }
        assert(!graphics_damage(&state,&f,src,layer).w);
      }
    }
    free(state.screen);free(state.layer);
}
