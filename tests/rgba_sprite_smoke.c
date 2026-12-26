// 使用實際桌面繪圖函式，與逐像素路徑比對色序、裁切、混色和邊緣遮罩。
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { width=138, height=117, pitch=146, cells=pitch*height };
static uint32_t canvas[cells], expected[cells];
static unsigned char edge[cells], original[cells];
static struct { bool rgb; } format, *display = &format;
static int cx, cy, cw, ch, tx, ty, edge_count = 1;
static bool drawing_bar;
static unsigned canvas_stride(void) { return pitch; }
static void forget_edges(int x,int y,int end,int bottom) {
    assert(x>=0 && x<end && end<=width && y>=0 && bottom==y+1 && bottom<=height);
    memset(edge+y*pitch+x,0,(size_t)(end-x));
}
static uint32_t blend_surface(uint32_t old,uint32_t fg,unsigned a) {
    uint32_t pixel=0;
    for (unsigned shift=0; shift<24; shift+=8)
        pixel |= ((((old>>shift)&255)*(255-a)+((fg>>shift)&255)*a+127)/255)<<shift;
    return pixel;
}
#include "../linux/ui/rgba-sprite.inc"

int main(void) {
    uint8_t pixels[96*96*4];
    struct RgbaSprite *cache=NULL;
    srand(450);
    for (unsigned test=0;test<480;test++) {
        int w=1+rand()%128,h=1+rand()%128;
        int x=rand()%170-60,y=rand()%140-48;
        tx=rand()%25-10; ty=rand()%31-12;
        cx=rand()%60-5; cy=rand()%60-5;
        cw=test%3 ? rand()%135 : 0; ch=rand()%119;
        for (unsigned i=0;i<sizeof pixels;i++) pixels[i]=rand();
        for (unsigned i=3;i<sizeof pixels;i+=4) {
            if (test%5==0) pixels[i]=255;
            if (test%5==1) pixels[i]=0;
            if (test%5==2) pixels[i]=(i&4)?0:255;
            if (test%5==3 && (i&16)) pixels[i]=255;
        }
        // 同一張圖在不同底色重用，換色序時必須重建。
        free(cache);cache=NULL;
        for (int pass=0;pass<4;pass++) {
            format.rgb=pass>=2;
            for (int i=0;i<cells;i++) canvas[i]=expected[i]=rand()&0xffffff;
            memset(original,1,sizeof original);
            memcpy(edge,original,sizeof edge);
            for (int dy=0;dy<h;dy++) for (int dx=0;dx<w;dx++) {
                int px=x+tx+dx,py=y+ty+dy;
                if (px<0 || py<0 || px>=width || py>=height ||
                    (cw>0 && (px<cx || px>=cx+cw || py<cy || py>=cy+ch))) continue;
                const uint8_t *p=pixels+4*(((2*dy+1)*96/(2*h))*96+(2*dx+1)*96/(2*w));
                if (!p[3]) continue;
                unsigned rgb=format.rgb ? p[0]+256u*p[1]+65536u*p[2] : p[2]+256u*p[1]+65536u*p[0];
                size_t id=py*pitch+px;
                expected[id]=blend_surface(expected[id],rgb,p[3]);
                original[id]=0;
            }
            assert(linux_draw_rgba_sprite(x,y,w,h,pixels,96,96,&cache));
            assert(!memcmp(canvas,expected,sizeof canvas));
            assert(!memcmp(edge,original,sizeof edge));
        }
    }
    assert(!linux_draw_rgba_sprite(0,0,129,1,pixels,96,96,&cache));
    drawing_bar=true;
    assert(!linux_draw_rgba_sprite(0,0,48,48,pixels,96,96,&cache));
    free(cache);
    puts("RGBA 圖示快取的 1920 次逐像素比對與回退測試通過");
}
