#include "../linux/graphics/orb-raster.h"
#include <assert.h>
#include <stdlib.h>

/* 各種面板方向的中央細節、霧色、局部更新和遮住光球的視窗必須分別保留。 */
int main(void) {
    enum {W=80,H=50};
    uint32_t scene[W*H];
    for(unsigned y=0;y<H;y++)for(unsigned x=0;x<W;x++)
        scene[y*W+x]=(x>=8 && x<72 && y>=15 && y<36 && (x<35||x>38))?GFX_ORB_PIXEL:0x123456;
    for(unsigned r=0;r<360;r+=90){
        struct FrameSpec f={.sw=W,.sh=H,.dw=r%180?2*H:2*W,.dh=r%180?2*W:2*H,.rotation=r,
            .format={264,136,8,392},.orb={40,25,32,1400,32,0xabcdef,0x123456,0xff5544}};
        f.x=5; f.y=3; f.w=f.dw-9; f.h=f.dh-5;
        struct OrbRaster layout;
        assert(graphics_orb_layout(&f,&layout));
        unsigned mx[160],my[160];uint32_t panel[4*W*H];
        for(unsigned x=0;x<f.dw;x++)mx[x]=(r==90||r==180?f.dw-1-x:x)/2;
        for(unsigned y=0;y<f.dh;y++)my[y]=(r==180||r==270?f.dh-1-y:y)/2;
        for(unsigned i=0;i<4*W*H;i++)panel[i]=0x123456;
        struct OrbMask mask={0};
        assert(graphics_orb_mask(&mask,&f,scene,mx,my));
        size_t samples=graphics_orb_samples(&layout);
        uint32_t *color=malloc(samples*4);assert(color);
        size_t dots=(size_t)layout.grid.w*layout.grid.h;
        for(size_t i=0;i<samples;i++)color[i]=i<dots?0xff567899:0xff3680ad;
        graphics_orb_blit(&mask,&f,&layout,color,(uint8_t *)panel,f.dw*4);
        for(unsigned y=0;y<f.dh;y++)for(unsigned x=0;x<f.dw;x++){
            unsigned sx=r%180?my[y]:mx[x],sy=r%180?mx[x]:my[y];
            const struct Region b=layout.core;
            bool inside=x>=f.x&&x<f.x+f.w&&y>=f.y&&y<f.y+f.h;
            bool detail=x>=b.x&&x<b.x+b.w&&y>=b.y&&y<b.y+b.h;
            assert(panel[y*f.dw+x]==(inside&&scene[sy*W+sx]==GFX_ORB_PIXEL ?
                (detail?0xff3680ad:0xff567899):0x123456));
        }
        free(color);free(mask.rows);free(mask.runs);
    }
}
