#include "../linux/graphics/orb-raster.h"
#undef NDEBUG
#include <assert.h>
#include <stdlib.h>

/* 用四個獨立的色頻算下整平均，核對橫向及縱向插值的捨入順序。 */
static uint32_t interpolate(uint32_t a, uint32_t b, unsigned phase) {
    uint32_t result = 0;
    for (unsigned shift = 0; shift < 32; shift += 8) {
        unsigned left = (a >> shift) & 255u, right = (b >> shift) & 255u;
        unsigned middle = (left + right) / 2;
        unsigned v = phase == 0 ? left : phase == 1 ? (left + middle) / 2 :
                     phase == 2 ? middle : (middle + right) / 2;
        result |= v << shift;
    }
    return result;
}
static uint32_t sample_at(const struct OrbRaster *r, const uint32_t *samples, unsigned x, unsigned y) {
    struct Region b = r->core, g = r->grid;
    if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h)
        return samples[(size_t)g.w*g.h + (size_t)(y-b.y)*b.w + x-b.x];
    unsigned col = (x - g.x) / ORB_GRID_STEP, row = (y - g.y) / ORB_GRID_STEP;
    unsigned px = (x - g.x) % ORB_GRID_STEP, py = (y - g.y) % ORB_GRID_STEP;
    const uint32_t *s = samples + (size_t)row*g.w + col;
    return interpolate(interpolate(s[0],s[g.w],py), interpolate(s[1],s[g.w+1],py), px);
}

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
        for(size_t i=0;i<samples;i++)color[i]=((uint32_t)i*0x9e3779b9u)^0x80dd55c3u;
        graphics_orb_blit(&mask,&f,&layout,color,(uint8_t *)panel,f.dw*4);
        for(unsigned y=0;y<f.dh;y++)for(unsigned x=0;x<f.dw;x++){
            unsigned sx=r%180?my[y]:mx[x],sy=r%180?mx[x]:my[y];
            bool inside=x>=f.x&&x<f.x+f.w&&y>=f.y&&y<f.y+f.h;
            assert(panel[y*f.dw+x]==(inside&&scene[sy*W+sx]==GFX_ORB_PIXEL ?
                sample_at(&layout,color,x,y):0x123456));
        }
        free(color);free(mask.rows);free(mask.runs);
    }
}
