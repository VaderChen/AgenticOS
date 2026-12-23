#include "../linux/graphics/damage.h"
#include "../linux/graphics/overlay.h"
#include "../linux/graphics/pixels.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static bool contains(struct Region r,unsigned x,unsigned y) {
    return x>=r.x && x-r.x<r.w && y>=r.y && y-r.y<r.h;
}
static void check_regions(struct DamageRegions parts, struct Region bound) {
    assert(parts.count<=GFX_DAMAGE_MAX_REGIONS);
    for(unsigned i=0;i<parts.count;i++) {
        struct Region a=parts.areas[i];
        assert(a.w && a.h && contains(bound,a.x,a.y) && contains(bound,a.x+a.w-1,a.y+a.h-1));
        for(unsigned j=0;j<i;j++){
            struct Region b=parts.areas[j];
            assert(a.x+a.w<=b.x || b.x+b.w<=a.x || a.y+a.h<=b.y || b.y+b.h<=a.y);
        }
    }
}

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
/* 用逐點判定的最小矩形核對隱藏、重複、不連續及越界索引，也檢查歷史像素。 */
static void check_layers(void) {
    enum { W=129, H=23, N=769 };
    struct DamageHistory d={0};
    struct FrameSpec f={.sw=W,.sh=H,.dw=W,.dh=H,.orb={.cy=H/2,.span=12}};
    uint32_t src[W*H]={0}, layer[N]={0}, random=5;
    for(unsigned y=3;y<H-4;y++) for(unsigned x=7;x<W-6;x++) {
        unsigned i=(x+37*y)%N;
        if((x+y)%13) src[y*W+x]=0xfe000000u | i;
    }
    src[0]=0xfeffffffu;
    src[W*H-1]=0xfe000040u;
    src[W*(H/2)+W/2]=GFX_ORB_PIXEL;
    src[W-1]=GFX_ORB_PIXEL;
    for(unsigned frame=0;frame<550;frame++) {
        random=random*1664525u+1013904223u;
        unsigned i=random%N, p=(random>>5)%(W*H);
        switch(frame%11) {
        case 0: f.layer_pixels=N; break;
        case 1: layer[i]++; break;
        case 2: src[p]=0xfe000000u|i; break;
        case 3: f.layer_rgba^=1; break;
        case 4: f.layer_pixels=i; break;
        case 5: src[p]=random; layer[i]^=random; f.orb.tick++; break;
        case 6: f.layer_pixels=0; break;
        case 7: src[p]=0xfe000000u|i; break;
        case 8: f.layer_pixels=65; layer[64]++; break;
        case 9: layer[0]++; layer[63]++; layer[65]++; break;
        default: break;
        }
        if(frame==354){free(d.layer);d.layer=NULL;}
        struct Region expected={0};
        if(!d.screen) expected=(struct Region){0,0,W,H};
        else {
            unsigned l=W,t=H,r=0,b=0;
            for(unsigned y=0;y<H;y++) for(unsigned x=0;x<W;x++){
                unsigned k=y*W+x, idx=src[k]&0xffffffu;
                bool old_valid=idx<d.count, valid=idx<f.layer_pixels;
                unsigned radius=f.orb.span*92/240+1;
                bool orb=f.orb.tick!=d.orb.tick && src[k]==GFX_ORB_PIXEL && y+radius>=f.orb.cy && y<=f.orb.cy+radius;
                bool dirty=src[k]!=d.screen[k] || orb || ((src[k]>>24)==254 &&
                    (old_valid!=valid || (valid && (!d.layer || d.rgba!=f.layer_rgba || d.layer[idx]!=layer[idx]))));
                if(dirty){
                    if(x<l)l=x;
                    if(x>=r)r=x+1;
                    if(y<t)t=y;
                    b=y+1;
                }
            }
            if(r)expected=(struct Region){l,t,r-l,b-t};
        }
        struct Region actual=graphics_damage(&d,&f,src,layer);
        assert(actual.x==expected.x && actual.y==expected.y && actual.w==expected.w && actual.h==expected.h);
        assert(!memcmp(d.screen,src,sizeof src));
        assert(d.count==f.layer_pixels && d.rgba==f.layer_rgba);
        assert(!d.count || !memcmp(d.layer,layer,d.count*sizeof(*layer)));
    }
    free(d.screen);free(d.layer);
}

static unsigned gray_at(const struct FrameSpec *f,const uint32_t *p,const uint32_t *layer,unsigned x,unsigned y) {
    unsigned pixel=p[y*f->sw+x],index=pixel&0xffffff;
    return ((pixel>>24)==254 && index<f->layer_pixels ? layer[index] : pixel)&255;
}
static double filtered_source(const struct FrameSpec *f,const uint32_t *p,const uint32_t *layer,unsigned x,unsigned y) {
    unsigned color=gray_at(f,p,layer,x,y);
    if(y>=f->bar_height)return color;
    unsigned row=f->bar_height+y/4;
    if(row>=f->sh)row=f->sh-1;
    unsigned left=gray_at(f,p,layer,x>5?x-5:0,row);
    unsigned right=gray_at(f,p,layer,x+5<f->sw?x+5:f->sw-1,row);
    unsigned alpha=p[y*f->sw+x]>>24;
    unsigned result=color+((left+right)/2*(255-alpha)+127)/255;
    return result<255?result:255;
}
/* 獨立算每個實體像素的資料依存；放大時以面板像素中心做雙線性插值。 */
static double panel_gray(const struct FrameSpec *f,const uint32_t *p,const uint32_t *layer,unsigned x,unsigned y) {
    unsigned u=x,v=y,w=f->dw,h=f->dh;
    if(f->rotation==90){u=y;v=w-1-x;}
    else if(f->rotation==180){u=w-1-x;v=h-1-y;}
    else if(f->rotation==270){u=h-1-y;v=x;}
    if(f->rotation%180){unsigned swap=w;w=h;h=swap;}
    unsigned qx=u*f->sw/w,qy=v*f->sh/h;
    unsigned radius=f->orb.span*92/240+1;
    if(f->orb.span && p[qy*f->sw+qx]==GFX_ORB_PIXEL &&
       qy+radius>=f->orb.cy && qy<=f->orb.cy+radius)return f->orb.tick&255;
    if(w<=f->sw && h<=f->sh)return filtered_source(f,p,layer,qx,qy);
    double lx=(u+0.5)*f->sw/w-0.5,ly=(v+0.5)*f->sh/h-0.5;
    lx=lx<0?0:lx>f->sw-1?f->sw-1:lx;
    ly=ly<0?0:ly>f->sh-1?f->sh-1:ly;
    unsigned a=(unsigned)lx,b=(unsigned)ly,c=a+1<f->sw?a+1:a,d=b+1<f->sh?b+1:b;
    double fx=lx-a,fy=ly-b;
    return (filtered_source(f,p,layer,a,b)*(1-fx)+filtered_source(f,p,layer,c,b)*fx)*(1-fy)+
           (filtered_source(f,p,layer,a,d)*(1-fx)+filtered_source(f,p,layer,c,d)*fx)*fy;
}

static void check_orb_overlays(void) {
    enum { W=320, H=176, X=160, Y=75, R=42 };
    uint32_t *base=malloc(W*H*sizeof *base), *pixels=malloc(W*H*sizeof *pixels);
    double *panel=malloc(4*W*H*sizeof *panel);
    assert(base && pixels && panel);
    const struct Region pointer[] = {{0}, {8,14,4,8}, {X,Y,4,8}, {W-13,123,4,8}, {0}};
    for (unsigned ribbon=0; ribbon<2; ribbon++)
        for (unsigned rot=0; rot<360; rot+=90)
            for (unsigned scale=0; scale<3; scale++) {
                unsigned w=scale ? 2*W-1 : W, h=scale==1 ? 2*H-1 : scale==2 ? H/2+1 : H;
                struct FrameSpec f={.sw=W,.sh=H,.dw=rot%180?h:w,.dh=rot%180?w:h,
                    .rotation=rot,.bar_height=16,.orb={.cx=X,.cy=Y,.span=R}};
                struct DamageHistory history={0};
                unsigned radius=R*(ribbon ? 64 : 92)/240;
                for (unsigned y=0;y<H;y++) for (unsigned x=0;x<W;x++)
                    base[y*W+x]=y>=Y-radius && y<=Y+radius && x>=X-R && x<=X+R ?
                                GFX_ORB_PIXEL : y<f.bar_height ? 0x7f000010u : ((x+y)&63u);
                memcpy(pixels,base,W*H*sizeof *pixels);
                for (unsigned step=0; step<sizeof pointer/sizeof *pointer; step++) {
                    struct Region old=step ? pointer[step-1] : (struct Region){0}, current=pointer[step];
                    for (unsigned y=old.y;y<old.y+old.h;y++)
                        memcpy(pixels+y*W+old.x,base+y*W+old.x,old.w*sizeof *pixels);
                    for (unsigned y=current.y;y<current.y+current.h;y++)
                        for (unsigned x=current.x;x<current.x+current.w;x++)
                            pixels[y*W+x]=0x00ffffffu;
                    f.orb.tick=step*11;
                    f.orb.level=(ribbon ? ORB_RIBBON : 0) | step*20;
                    struct DamageRegions hint={.count=2,.areas={old,current}}, areas;
                    struct Region glow=step ? graphics_orb_overlay_damage(&history,&f) : (struct Region){0};
                    struct Region bound=graphics_damage_from(&history,&f,pixels,NULL,&areas,step ? &hint : NULL,0);
                    if (glow.w) {
                        graphics_add_region(&areas,glow);
                        bound=bound.w ? graphics_bounds(bound,glow) : glow;
                    }
                    check_regions(areas,bound);
                    if (step) {
                        unsigned submitted=0;
                        for (unsigned i=0;i<areas.count;i++) submitted+=areas.areas[i].w*areas.areas[i].h;
                        assert(submitted && submitted<f.dw*f.dh/2);
                    }
                    for (unsigned y=0;y<f.dh;y++) for (unsigned x=0;x<f.dw;x++) {
                        double expected=panel_gray(&f,pixels,NULL,x,y);
                        for (unsigned i=0;i<areas.count;i++)
                            if (contains(areas.areas[i],x,y)) {
                                panel[y*f.dw+x]=expected;
                                break;
                            }
                        assert(panel[y*f.dw+x]==expected);
                    }
                    assert(!memcmp(history.screen,pixels,W*H*sizeof *pixels));
                }
                free(history.screen);
            }
    free(base);free(pixels);free(panel);
}

static void check_split_frames(void) {
    enum {W=243,H=163,L=19};
    struct DamageHistory one={0},many={0};
    struct FrameSpec f={.sw=W,.sh=H,.bar_height=20,.layer_pixels=L,.orb={.cy=76,.span=19,.tick=12}};
    uint32_t *src=calloc(W*H,sizeof *src),layer[L]={0};
    double *panel=malloc(2*W*2*H*sizeof *panel);
    assert(src&&panel);
    src[70*W+102]=GFX_ORB_PIXEL;
    src[21*W+16]=0xfe000001;
    src[(H-5)*W+W-12]=0xfe000003;
    for(unsigned rot=0;rot<360;rot+=90)for(unsigned scale=0;scale<3;scale++){
        unsigned w=2*W-1,h=scale==0?2*H-1:scale==1?H/4:H-1;
        f.rotation=rot;f.dw=rot%180?h:w;f.dh=rot%180?w:h;
        for(unsigned frame=0;frame<18;frame++){
            switch(frame){
            case 1: layer[3]^=0xa3;src[4*W+2]^=0x97;break;
            case 2:
                for(unsigned y=48;y<70;y++){
                    src[y*W+8]^=0xbf;
                    src[y*W+W-9]^=0xab;
                }
                break;
            case 3: layer[1]^=0xc2;src[83*W+165]^=0x79;break;
            case 4:
                for(unsigned j=0;j<12;j++)src[(28+j*10)*W+(53*j)%W]^=0xe7;
                break;
            case 5: f.orb.cy=113;f.orb.tick++;break;
            case 6: f.orb.cy=75;f.orb.tick++;break;
            case 7: f.orb.span=0;break;
            case 8: f.orb.span=12;break;
            case 9: free(one.layer);one.layer=NULL;free(many.layer);many.layer=NULL;break;
            case 10: free(one.screen);one.screen=NULL;free(many.screen);many.screen=NULL;break;
            default: src[(frame*29%H)*W+(frame*37%W)]^=0xdf;break;
            }
            struct DamageRegions parts;
            struct Region merged=graphics_damage_regions(&many,&f,src,layer,&parts);
            struct Region old=graphics_damage(&one,&f,src,layer);
            assert(!memcmp(&old,&merged,sizeof old));
            check_regions(parts,old);
            if(frame==0 || frame==10)assert(parts.count==1 && old.w==f.dw && old.h==f.dh);
            if((frame==1 || frame==2) && scale==0)assert(parts.count==2);
            for(unsigned y=0;y<f.dh;y++)for(unsigned x=0;x<f.dw;x++){
                double value=panel_gray(&f,src,layer,x,y);
                for(unsigned j=0;j<parts.count;j++)if(contains(parts.areas[j],x,y))panel[y*f.dw+x]=value;
                assert(panel[y*f.dw+x]==value);
            }
        }
    }
    free(src);free(panel);free(one.screen);free(one.layer);free(many.screen);free(many.layer);
}
/* 來源像素的修改範圍已知時，仍須偵測遠處的外部圖層、光球與格式變動。 */
static void check_known_source(void) {
    enum { W = 129, H = 37, N = 219 };
    uint32_t src[W*H], layer[N];
    double panel[2*W*3*H];
    struct DamageHistory all = {0}, part = {0};
    struct FrameSpec f = {.sw=W,.sh=H,.dw=2*W,.dh=3*H,.bar_height=8,.layer_pixels=N};
    for (unsigned i=0; i<W*H; i++) src[i] = 0xfe000000u | i%N;
    for (unsigned i=0; i<N; i++) layer[i] = i;
    src[W*20+1] = GFX_ORB_PIXEL;
    for (unsigned step=0; step<420; step++) {
        struct DamageRegions source = {.count=2,.areas={
            {(step*41)%(W+7),(step*3)%(H+1),8,16},
            {(step*79)%(W+2),(step*17)%(H+5),5,3}}};
        if (step%3==0) source.count=0;
        for (unsigned i=0; i<source.count; i++) {
            struct Region a=source.areas[i];
            for (unsigned y=a.y; y<H && y-a.y<a.h; y++)
                for (unsigned x=a.x; x<W && x-a.x<a.w; x++) {
                    unsigned k=y*W+x;
                    src[k]=(step%2 ? 0xfe000000u : 0) | (k+step)%(N+9);
                }
        }
        if (step%4==0) layer[(step*13)%N]^=0x1337;
        if (step%9==0) { f.orb.cy=20; f.orb.span=16; f.orb.tick++; }
        if (step%13==0) f.layer_pixels=step%26 ? N : step%(N+1);
        if (step%23==0) f.layer_rgba^=1;
        if (step%67==0) f.rotation=(f.rotation+90)%360;
        if (step==355) { free(part.layer); part.layer=NULL; free(all.layer); all.layer=NULL; }
        if (step==359) { free(part.screen); part.screen=NULL; free(all.screen); all.screen=NULL; }
        struct DamageRegions actual;
        struct Region a=graphics_damage(&all,&f,src,layer);
        struct Region b=graphics_damage_from(&part,&f,src,layer,&actual,&source,0);
        assert(!memcmp(&a,&b,sizeof a));
        check_regions(actual,b);
        for (unsigned y=0; y<f.dh; y++) for (unsigned x=0; x<f.dw; x++) {
            double value=panel_gray(&f,src,layer,x,y);
            for (unsigned j=0; j<actual.count; j++)
                if (contains(actual.areas[j],x,y)) panel[y*f.dw+x]=value;
            assert(panel[y*f.dw+x]==value);
        }
        assert(!memcmp(part.screen,src,sizeof src));
        assert(!part.count || !memcmp(part.layer,layer,part.count*sizeof *layer));
    }
    free(all.screen); free(all.layer); free(part.screen); free(part.layer);
}

/* 原生重繪分隔於外部圖層兩側。新增或移除引用後，下一幀只改圖層亦須更新正確位置。 */
static void check_layer_rows_after_native_damage(void) {
    enum { W = 144, H = 6, Y = 3, LEFT = 4, RIGHT = W - 6 };
    struct FrameSpec f = {.sw=W,.sh=H,.dw=W,.dh=H,.layer_pixels=64};
    struct DamageHistory state = {0};
    struct DamageRegions parts = {0};
    uint32_t src[W * H] = {0}, layer[64] = {0};
    uint32_t *row = src + Y * W;
    for (unsigned x = 40; x < 104; x++) row[x] = GFX_LAYER_TAG + x - 40;
    graphics_damage_from(&state, &f, src, layer, &parts, NULL, 1);
    row[LEFT] = 0x445566u;
    row[RIGHT] = 0x223344u;
    graphics_damage_from(&state, &f, src, layer, &parts, NULL, 1);
    const struct LayerRow *rows = graphics_layer_rows(&state, &f);
    assert(rows && rows[Y].left == 40 && rows[Y].right == 104 && rows[Y].sequential);
    row[LEFT] = GFX_LAYER_TAG + 17;
    row[RIGHT]++;
    graphics_damage_from(&state, &f, src, layer, &parts, NULL, 1);
    assert(rows[Y].left == LEFT && rows[Y].right == 104);
    layer[17] = 0x4477ccu;
    struct Region update = graphics_damage_from(&state, &f, src, layer, &parts, NULL, 2);
    assert(contains(update, LEFT, Y) && contains(update, 57, Y));
    row[LEFT] = 0x445566u;
    graphics_damage_from(&state, &f, src, layer, &parts, NULL, 2);
    assert(rows[Y].left == 40 && rows[Y].right == 104 && rows[Y].sequential);
    layer[17]++;
    update = graphics_damage_from(&state, &f, src, layer, &parts, NULL, 3);
    assert(!contains(update, LEFT, Y) && contains(update, 57, Y));
    free(state.screen);
    free(state.layer);
}

static void check_separate_source_regions(void) {
    enum { W=960, H=48, Y=6, SIDE=24 };
    uint32_t pixels[W*H]={0}, layer[]={0xa2};
    struct FrameSpec f={.sw=W,.sh=H,.dw=2*H,.dh=2*W,.rotation=90,.bar_height=6,.layer_pixels=1};
    struct DamageHistory history={0};
    struct DamageRegions parts;
    const struct DamageRegions source={.count=4,.areas={
        {20,Y,SIDE,SIDE},{460,Y,SIDE,SIDE},{W-SIDE,Y,SIDE+4,SIDE},{468,Y,9,SIDE}}};
    graphics_damage_from(&history,&f,pixels,layer,&parts,NULL,1);
    for (unsigned i=0; i<3; i++) for (unsigned y=Y; y<Y+SIDE; y++)
        for (unsigned x=source.areas[i].x; x<source.areas[i].x+SIDE; x++)
            pixels[y*W+x]=GFX_LAYER_TAG;

    struct Region bound=graphics_damage_from(&history,&f,pixels,layer,&parts,&source,1);
    check_regions(parts,bound);
    assert(parts.count==3);
    assert(!memcmp(history.screen,pixels,sizeof pixels));
    assert(!graphics_damage_from(&history,&f,pixels,layer,&parts,&source,1).w && !parts.count);

    /* 新寫入的圖層索引可在下一次圖層更新時找到，即使來源桌面完全不變。 */
    const struct DamageRegions none={0};
    layer[0]=0xb3;
    struct Region layer_damage=graphics_damage_from(&history,&f,pixels,layer,&parts,&none,2);
    assert(!memcmp(&bound,&layer_damage,sizeof bound));
    check_regions(parts,layer_damage);
    free(history.screen);
    free(history.layer);
}

/* 左右邊界及中間的未變區段可能剛好跨過向量區塊。下一幀在該區間內繪圖時，
   歷史像素必須反映上一次送出的整張來源，才能只送出本次修改的單一像素。 */
static void check_history_between_spans(void) {
    enum { W = 387 };
    const unsigned lengths[] = {1, 15, 16, 17, 31, 32, 33, 63, 64, 65};
    uint32_t pixels[W] = {0};
    struct FrameSpec frame = {.sw=W,.sh=1,.dw=W,.dh=1};
    struct DamageHistory history = {0};
    struct DamageRegions parts;
    graphics_damage_regions(&history, &frame, pixels, NULL, &parts);
    for (unsigned i = 0; i < sizeof lengths / sizeof *lengths; ++i) {
        unsigned first = lengths[i], last = W - 1 - lengths[i];
        unsigned middle = first + (last - first) / 2;
        pixels[first] ^= 0x305070;
        pixels[last] ^= 0x709030;
        struct Region area = graphics_damage_regions(&history, &frame, pixels, NULL, &parts);
        assert(area.x == first && area.w == last - first + 1);
        assert(!memcmp(history.screen, pixels, sizeof pixels));
        pixels[middle] ^= 0x90a0b0;
        area = graphics_damage_regions(&history, &frame, pixels, NULL, &parts);
        assert(area.x == middle && area.w == 1 && area.h == 1);
        assert(!memcmp(history.screen, pixels, sizeof pixels));
    }
    free(history.screen);
}
/* 相同索引上下界也可能包含遮擋、重複或重排，每次改寫均須重驗。 */
static void check_contiguous_layer_rows(void) {
    enum { W=131, FIRST=7, LAST=W-8, N=149 };
    uint32_t row[W]={0}, layer[N]={0};
    struct FrameSpec f={.sw=W,.sh=1,.dw=W,.dh=1,.layer_pixels=N};
    struct DamageHistory h={0};
    struct DamageRegions areas;
    for (unsigned x=FIRST;x<=LAST;x++)row[x]=0xfe000000u+x;
    graphics_damage_regions(&h,&f,row,layer,&areas);
    unsigned a=32,b=81;
    for (unsigned mode=0;mode<6;mode++) {
        row[a]=0xfe000000u+a;
        row[b]=0xfe000000u+b;
        if (mode==1) {row[a]=0xfe000000u+b;row[b]=0xfe000000u+a;}
        if (mode==2) row[a]=0x328734;
        if (mode==3) row[a]=0xfe000000u+b;
        if (mode==4) row[a]=0xfeffffffu;
        graphics_damage_regions(&h,&f,row,layer,&areas);
        for (unsigned i=0;i<2;i++) {
            unsigned offset=i?b:a;
            layer[offset]^=0x807060;
            unsigned left=W, right=0;
            for(unsigned x=0;x<W;x++)if(row[x]==(0xfe000000u|offset)){
                if(x<left)left=x;
                right=x+1;
            }
            struct Region r=graphics_damage_regions(&h,&f,row,layer,&areas);
            assert(r.w==(right?right-left:0) && (!r.w || (r.x==left && r.h==1)));
            assert(!memcmp(h.screen,row,sizeof row));
            assert(!memcmp(h.layer,layer,sizeof layer));
        }
    }
    free(h.layer);h.layer=NULL;
    struct Region missing=graphics_damage_regions(&h,&f,row,layer,&areas);
    assert(missing.x==FIRST && missing.w==LAST-FIRST+1);
    free(h.layer);free(h.screen);
}

/* 局部寫入碰到新舊圖層引用時，後續只更新圖層也要找到正確的欄位。 */
static void check_ordered_layer_rows(void) {
    enum { W=257, H=6, N=640 };
    struct FrameSpec f={.sw=W,.sh=H,.dw=W,.dh=H,.layer_pixels=N};
    struct DamageHistory d={0};
    uint32_t screen[W*H]={0}, layer[N]={0};
    for (unsigned x=8;x<W-8;x++) {
        screen[W+x] = GFX_LAYER_TAG+x/3;
        screen[2*W+x] = GFX_LAYER_TAG+x*2;
        screen[3*W+x] = GFX_LAYER_TAG+x/3;
        screen[4*W+x] = GFX_LAYER_TAG+x/3;
    }
    screen[3*W+W/2] = 0x191919;
    screen[4*W+W/2] = GFX_LAYER_TAG+17;
    graphics_damage(&d,&f,screen,layer);
    const struct LayerRow *rows = graphics_layer_rows(&d,&f);
    assert(rows[1].ordered && !rows[1].sequential && rows[2].ordered && !rows[2].sequential);
    assert(!rows[3].ordered && !rows[4].ordered);
    for (unsigned step=0;step<6;step++) {
        unsigned index = (const unsigned[]){32,64,23,418,17,510}[step];
        layer[index] ^= 0x948265u;
        struct DamageRegions parts;
        struct Region actual = graphics_damage_regions(&d,&f,screen,layer,&parts);
        assert(!memcmp(d.layer,layer,sizeof layer));
        struct Region expected={0};
        for (unsigned y=0;y<H;y++) for (unsigned x=0;x<W;x++) {
            if (screen[y*W+x] != GFX_LAYER_TAG+index) continue;
            struct Region point={x,y,1,1};
            expected = expected.w ? graphics_bounds(expected,point) : point;
            bool covered = false;
            for (unsigned i=0;i<parts.count;i++) covered |= contains(parts.areas[i],x,y);
            assert(covered);
        }
        assert(!memcmp(&actual,&expected,sizeof actual));
    }
    free(d.screen);
    free(d.layer);
}

/* 一列含重複索引和跳號。以未顯示的兩端撐開差分範圍，驗證縮放、
   分帶及旋轉後仍涵蓋所有實際改色的像素，且各塊互不重疊。 */
static void check_scaled_layer_strips(void) {
    enum { W=960, H=512, S=640, N=S*H+2 };
    static uint32_t screen[W*H], layer[N], old[N];
    for (unsigned y=0;y<H;y++) for (unsigned x=0;x<W;x++)
        screen[y*W+x]=GFX_LAYER_TAG+1+y*S+((x/3)*2);
    for (unsigned angle=0;angle<360;angle+=90) {
        struct DamageHistory d={0};
        struct FrameSpec f={.sw=W,.sh=H,.dw=angle%180?H:W,.dh=angle%180?W:H,
                            .rotation=angle,.layer_pixels=N};
        graphics_damage(&d,&f,screen,layer);
        for (unsigned step=0;step<5;step++) {
            memcpy(old,layer,sizeof old);
            layer[0]++; layer[N-1]++;
            for (unsigned y=0;y<H;y++) {
                unsigned left=y/4+step*9, right=S-y/3;
                for (unsigned x=left;x<right;x++)
                    if (!step ? x%2 : (x+step)%7==0) layer[1+y*S+x]++;
            }
            struct DamageRegions parts;
            struct Region bound=graphics_damage_regions(&d,&f,screen,layer,&parts);
            check_regions(parts,bound);
            assert((step!=0)==(parts.count!=0));
            for (unsigned y=0;y<f.dh;y++) for (unsigned x=0;x<f.dw;x++) {
                if (sample(&f,screen,layer,x,y)==sample(&f,screen,old,x,y)) continue;
                unsigned i=0;
                while (i<parts.count && !contains(parts.areas[i],x,y)) i++;
                assert(i<parts.count);
            }
            assert(!memcmp(d.layer,layer,sizeof layer));
        }
        free(d.screen);free(d.layer);
    }
}

static void check_sparse_layer_rows(void) {
    enum { W=137, H=3, N=32, Y=1 };
    uint32_t pixels[W*H]={0}, layer[N]={0};
    struct FrameSpec f={.sw=W,.sh=H,.dw=W,.dh=H,.layer_pixels=N};
    struct DamageHistory h={0};
    struct DamageRegions areas;
    for (unsigned x=21;x<43;x++) pixels[Y*W+x]=0xfe000000u | (x-21);
    graphics_damage_regions(&h,&f,pixels,layer,&areas);

    const unsigned columns[]={105,93,93,21,2,2};
    const unsigned values[]={0x502040,0xfe000015u,GFX_ORB_PIXEL,0xe3aa29,0xfeffffffu,0xc21184};
    const unsigned width[]={1,52,1,1,1,1};
    for (unsigned i=0;i<sizeof columns/sizeof *columns;i++) {
        unsigned x=columns[i];
        unsigned y=i>=4?2:Y;
        pixels[y*W+x]=values[i];
        struct DamageRegions source={.count=1,.areas={{x,y,1,1}}};
        struct Region r=graphics_damage_from(&h,&f,pixels,layer,&areas,&source,0);
        assert(r.x==x && r.y==y && r.w==1 && r.h==1);
        layer[21]++;
        source.count=0;
        r=graphics_damage_from(&h,&f,pixels,layer,&areas,&source,0);
        assert(r.x==42 && r.y==Y && r.w==width[i] && r.h==1);
    }
    assert(!memcmp(h.screen,pixels,sizeof pixels));
    assert(!memcmp(h.layer,layer,sizeof layer));
    free(h.layer);free(h.screen);
}

static void check_layer_revision(void) {
    enum { W=128, H=8, N=96, X=10, Y=4 };
    uint32_t pixels[W*H]={0}, layer[N]={0};
    for (unsigned i=0; i<N; ++i) pixels[Y*W+X+i]=0xfe000000u | i;
    struct FrameSpec f={.sw=W,.sh=H,.dw=W,.dh=H,.layer_pixels=N};
    struct DamageHistory h={0};
    struct DamageRegions areas, source={.count=1,.areas={{5,1,2,1}}};

    struct Region r=graphics_damage_from(&h,&f,pixels,layer,&areas,NULL,1);
    assert(r.x==0 && r.y==0 && r.w==W && r.h==H);
    pixels[W+5]=0xaabbcc;
    r=graphics_damage_from(&h,&f,pixels,layer,&areas,&source,1);
    assert(r.x==5 && r.y==1 && r.w==1 && r.h==1);

    /* 同一地址更新圖層時，即使來源區域只標出游標，也要找出變更的圖層。 */
    layer[51]=0x112233;
    r=graphics_damage_from(&h,&f,pixels,layer,&areas,&source,2);
    assert(r.x==X+51 && r.y==Y && r.w==1 && r.h==1);
    assert(!graphics_damage_from(&h,&f,pixels,layer,&areas,&source,2).w);
    assert(!memcmp(h.screen,pixels,sizeof pixels) && !memcmp(h.layer,layer,sizeof layer));

    f.layer_rgba=1;
    r=graphics_damage_from(&h,&f,pixels,layer,&areas,&source,2);
    assert(r.x==X && r.y==Y && r.w==N && r.h==1);
    f.layer_pixels=N-1;
    r=graphics_damage_from(&h,&f,pixels,layer,&areas,&source,2);
    assert(r.x==X+N-1 && r.y==Y && r.w==1 && r.h==1);

    free(h.layer);
    h.layer=NULL;
    r=graphics_damage_from(&h,&f,pixels,layer,&areas,&source,2);
    assert(r.x==X && r.y==Y && r.w==N-1 && r.h==1);
    assert(!memcmp(h.layer,layer,(N-1)*sizeof *layer));

    layer[18]=0x445566;
    r=graphics_damage_from(&h,&f,pixels,layer,&areas,&source,0);
    assert(r.x==X+18 && r.y==Y && r.w==1 && r.h==1);
    free(h.layer);
    free(h.screen);
}

/* 整層換幀時比對實際面板取樣，含被遮住、跳號、重複和越界的索引。 */
static void check_layer_scans(void) {
    const uint32_t limits[]={0,1,5,65536,GFX_LAYER_INDEX_COUNT};
    for (unsigned k=0;k<sizeof limits/sizeof *limits;k++)
    for (unsigned offset=0;offset<4;offset++)
    for (unsigned width=0;width<=96;width++) {
        uint32_t limit=limits[k];
        uint32_t *storage=malloc((offset+width+1)*sizeof *storage);
        assert(storage);
        uint32_t *row=storage+1+offset;
        for (unsigned x=0;x<width;x++)
            row[x]=x%2 ? GFX_LAYER_TAG-1 : GFX_LAYER_TAG+limit;
        for (unsigned pos=0;pos<=width;pos++) {
            if (pos<width) row[pos]=GFX_LAYER_TAG+(limit ? limit-1 : 0);
            unsigned left=pos/2, first=0, end=width;
            while (first<width && row[first]-GFX_LAYER_TAG>=limit) first++;
            while (end>left && row[end-1]-GFX_LAYER_TAG>=limit) end--;
            assert(layer_prefix(row,width,limit)==first);
            assert(layer_end(row,left,width,limit)==end);
            if (pos<width) row[pos]=GFX_LAYER_TAG-1;
        }
        free(storage);
    }
}

static void check_layer_visibility(void) {
    enum { W=320, H=320, N=80*60 };
    uint32_t pixels[W*H]={0}, layer[N], prior[N]={0};
    for (unsigned i=0;i<N;i++) layer[i]=0x118800+i;
    for (unsigned rotation=0;rotation<360;rotation+=90)
    for (unsigned scale=1;scale<=3;scale++)
    for (unsigned mode=0;mode<16;mode++)
    for (unsigned batch=0;batch<2;batch++) {
        unsigned w=scale==1?W:scale==2?2*W:W/2;
        unsigned h=scale==1?H:scale==2?2*H:H/2;
        struct FrameSpec f={.sw=W,.sh=H,.dw=rotation%180?h:w,.dh=rotation%180?w:h,
            .rotation=rotation,.bar_height=12,.layer_pixels=N};
        struct DamageHistory d={0};
        struct DamageRegions empty={0}, update={0};
        memset(pixels,0,sizeof pixels);
        pixels[0]=GFX_LAYER_TAG+N;
        // 中央遮擋、左側遮擋、以及中央只露出一個像素寬的縫隙。
        const unsigned width=mode>=10?318:240, left=mode>=10?1:40;
        if (mode>=4) {
            unsigned start=mode==5?12:68, end=start+104;
            for(unsigned y=0;y<270;++y) for(unsigned x=0;x<width;++x) {
                bool hidden=x>=start && x<end && !(mode==6 && x==120);
                if (mode==7) hidden=(x>=20 && x<64) || (x>=100 && x<170);
                if (mode==8) hidden=(x>=26 && x<58) || (x>=150 && x<182);
                if (mode==9) hidden=hidden && (y<40 || (y<80 && x!=120));
                // 兩段遮擋均落在八分點之間。末段測試靠近右緣的 32 像素。
                if (mode>=10) hidden=(x>=3 && x<35) || (mode==11 && x>=81 && x<113);
                if (mode==12) hidden=x>=282 && x<314;
                // 三個遮擋、只剩一像素的縫隙，以及超過批次預算時保留最寬三段。
                if (mode==13) hidden=(x>=3 && x<35)||(x>=81 && x<113)||(x>=282 && x<314);
                if (mode==14) hidden=(x>=1 && x<33)||(x>=34 && x<66)||(x>=67 && x<99);
                if (mode==15) hidden=(x>=10 && x<60)||(x>=70 && x<102)||
                                     (x>=115 && x<175)||(x>=200 && x<270);
                if (hidden) continue;
                pixels[(30+y)*W+left+x]=GFX_LAYER_TAG+(y*width+x)%N;
            }
        } else for(unsigned y=0;y<60;++y) for(unsigned x=0;x<80;++x) {
            if (!mode || (mode==2 && x>=40)) continue;
            unsigned row=mode==3?(y<30?12+y:120+y):60+y;
            unsigned idx=mode==3?(x*39+y)%N:y*80+x;
            pixels[row*W+100+x]=GFX_LAYER_TAG+idx;
        }
        graphics_damage_refresh(&d,&f,pixels,prior,1,(struct LayerUpdate){0});
        struct Region area=graphics_damage_with_layer_update(&d,&f,pixels,layer,batch?&update:NULL,
            &empty,2,(struct LayerUpdate){.base_revision=1,.end=N});
        assert(!memcmp(d.layer,layer,sizeof layer) && d.layer_revision==2);
        check_regions(update,area);
        if (!mode) assert(!area.w && !update.count);
        if (scale==1 && (mode==1 || mode==2)) assert(area.w*area.h==N/mode);
        if (mode>=4 && mode<=8 && batch && scale==1) {
            const unsigned visible[]={136,136,137,126,176};
            unsigned total=0;
            assert(update.count==(mode<6?2:3));
            for (unsigned i=0;i<update.count;i++)
                total+=update.areas[i].w*update.areas[i].h;
            assert(total==visible[mode-4]*270);
        }
        if (mode>=10 && batch && scale==1) {
            unsigned total=0, gaps=mode>=13?3:mode==11?2:1;
            assert(update.count==gaps+1);
            for (unsigned i=0;i<update.count;i++) total+=update.areas[i].w*update.areas[i].h;
            assert(total==(width-(mode==15?180:32*gaps))*270);
        }
        if (mode==3 && batch && scale==1) {
            assert(update.count==2);
            if (!rotation) assert(contains(update.areas[0],95,0) && contains(update.areas[0],184,0));
        }
        for(unsigned y=0;y<f.dh;y++) for(unsigned x=0;x<f.dw;x++) {
            if(sample(&f,pixels,prior,x,y)==sample(&f,pixels,layer,x,y))continue;
            assert(contains(area,x,y));
            if(batch){
                bool covered=false;
                for(unsigned i=0;i<update.count;i++)covered|=contains(update.areas[i],x,y);
                assert(covered);
            }
        }
        if(batch){
            // 比對逐列計算與快取路徑。涵蓋完全遮擋、面板縮放及四種旋轉。
            struct LayerCoverage cache={0};
            struct DamageRegions actual={0};
            graphics_frame_regions(&d,&f,pixels,prior,&actual,&empty,3,
                (struct LayerUpdate){.base_revision=2,.end=N},&cache);
            assert(cache.revision==3 && actual.count==update.count);
            graphics_frame_regions(&d,&f,pixels,prior,&actual,&empty,3,(struct LayerUpdate){0},&cache);
            assert(!actual.count && cache.revision==3);
            graphics_frame_regions(&d,&f,pixels,layer,&actual,&empty,4,
                (struct LayerUpdate){.base_revision=3,.end=N},&cache);
            assert(actual.count==update.count && cache.revision==4 && d.layer_revision==4);
            assert(!memcmp(actual.areas,update.areas,update.count*sizeof(struct Region)));
            assert(!memcmp(d.layer,layer,sizeof layer));
        }
        uint64_t revision=d.layer_revision;
        assert(!graphics_damage_from(&d,&f,pixels,layer,&update,&empty,revision).w && !update.count);
        if (mode>=4) {
            // 移走遮擋後，先前被隱藏的像素應立即可用，下一幀也要恢復完整範圍。
            for(unsigned y=0;y<270;++y) for(unsigned x=0;x<width;++x)
                pixels[(30+y)*W+left+x]=GFX_LAYER_TAG+(y*width+x)%N;
            struct DamageRegions moved={.count=1,.areas={{left,30,width,270}}};
            assert(graphics_damage_from(&d,&f,pixels,layer,&update,&moved,revision).w);
            assert(!memcmp(d.screen,pixels,sizeof pixels));
            area=graphics_damage_with_layer_update(&d,&f,pixels,prior,&update,&empty,revision+1,
                (struct LayerUpdate){.base_revision=revision,.end=N});
            check_regions(update,area);
            assert(update.count==1 && update.areas[0].w*update.areas[0].h==area.w*area.h);
        }
        free(d.screen);free(d.layer);
    }
}

static void check_layer_coverage_cache(void) {
    enum {W=320,H=270,N=W*H};
    static uint32_t screen[W*H], layer[N];
    struct DamageHistory d={0};
    struct LayerCoverage cache={0};
    struct FrameSpec f={.sw=W,.sh=H,.dw=W,.dh=H,.layer_pixels=N};
    struct DamageRegions empty={0}, out={0};
    for(unsigned i=0;i<N;i++) screen[i]=i%W>=80 && i%W<200 ? 0 : GFX_LAYER_TAG+i;
    graphics_damage_refresh(&d,&f,screen,layer,1,(struct LayerUpdate){0});
    for(unsigned k=1;k<=3;k++){
        layer[100]=k;
        graphics_frame_regions(&d,&f,screen,layer,&out,&empty,k+1,
            (struct LayerUpdate){.base_revision=k,.end=N},&cache);
        assert(out.count==2 && cache.revision==k+1 && d.layer[100]==k);
        out.count=0; // 後續合併或放大鏡修改本幀區域，不可改動下一幀。
    }
    // 空幀不提交，局部換幀只重繪變動位置，兩者都保留整層的可見範圍。
    out.count=1;
    graphics_frame_regions(&d,&f,screen,layer,&out,&empty,4,(struct LayerUpdate){0},&cache);
    assert(!out.count && cache.revision==4 && cache.visible.count==2);
    layer[10]=0x4321;
    graphics_frame_regions(&d,&f,screen,layer,&out,&empty,5,
        (struct LayerUpdate){.base_revision=4,.first=10,.end=11},&cache);
    assert(out.count==1 && contains(out.areas[0],10,0) && !contains(out.areas[0],220,0));
    assert(cache.revision==5 && cache.visible.count==2 && d.layer[10]==layer[10]);
    layer[101]=0x1234;
    graphics_frame_regions(&d,&f,screen,layer,&out,&empty,6,
        (struct LayerUpdate){.base_revision=5,.end=N},&cache);
    assert(out.count==2 && cache.revision==6 && !memcmp(d.layer,layer,sizeof layer));
    for(unsigned i=0;i<out.count;i++) assert(!contains(out.areas[i],101,0));
    screen[100]=GFX_LAYER_TAG+100;
    graphics_frame_regions(&d,&f,screen,layer,&out,NULL,7,
        (struct LayerUpdate){.base_revision=6,.end=N},&cache);
    assert(!cache.revision && out.count && contains(out.areas[0],100,0));
    graphics_frame_regions(&d,&f,screen,layer,&out,&empty,8,
        (struct LayerUpdate){.base_revision=7,.end=N},&cache);
    assert(cache.revision==8);
    f.rotation=180;
    graphics_frame_regions(&d,&f,screen,layer,&out,&empty,8,
        (struct LayerUpdate){0},&cache);
    assert(!cache.revision && out.count==1 && out.areas[0].w==W);
    free(d.screen);free(d.layer);
}

static void check_layer_update_bounds(void) {
    enum { W = 112, H = 24, N = 1024 };
    uint32_t pixels[W*H], layer[N] = {0};
    for (unsigned i=0; i<W*H; ++i)
        pixels[i] = i%5 ? GFX_LAYER_TAG+i/2%N : 0x102030;
    struct FrameSpec f={.sw=W,.sh=H,.dw=260,.dh=80,.bar_height=5,.layer_pixels=N};
    const struct DamageRegions source={.count=1,.areas={{3,8,1,1}}};
    for (unsigned rotation=0; rotation<360; rotation+=90) {
        struct DamageHistory before={0}, bounded={0};
        f.rotation=rotation;
        f.layer_rgba=0;
        graphics_damage_from(&before,&f,pixels,layer,NULL,NULL,1);
        graphics_damage_from(&bounded,&f,pixels,layer,NULL,NULL,1);
        for (unsigned pass=0; pass<5; ++pass) {
            uint64_t revision = 2+pass;
            struct LayerUpdate update={.base_revision=revision-1,.first=20,.end=80};
            if (pass != 4) {
                layer[23]^=0x8421da;
                layer[55]^=0xb97e10;
            }
            if (pass == 1) { --update.base_revision; layer[N-4]^=0x3355aa; }
            if (pass == 2) { update.end=N+1; layer[N-1]^=0xabc291; }
            if (pass == 3) { f.layer_rgba=1; layer[N-6]^=0x538c12; }
            pixels[8*W+3]^=0x000a2a;
            struct DamageRegions expected={0}, actual={0};
            struct Region a=graphics_damage_from(&before,&f,pixels,layer,&expected,&source,revision);
            struct Region b=graphics_damage_with_layer_update(&bounded,&f,pixels,layer,&actual,&source,revision,update);
            assert(!memcmp(&a,&b,sizeof a) && expected.count==actual.count);
            assert(!memcmp(expected.areas,actual.areas,actual.count*sizeof *actual.areas));
            assert(!memcmp(before.screen,bounded.screen,sizeof pixels));
            assert(!memcmp(before.layer,bounded.layer,sizeof layer));
        }
        struct DamageRegions empty={0}, full={0};
        struct LayerUpdate all={.base_revision=6,.end=N};
        layer[10]^=0x443322;
        struct Region panel=graphics_damage_with_layer_update(&bounded,&f,pixels,layer,&full,&empty,7,all);
        assert(full.count==1 && panel.w==f.dw && panel.h==f.dh);
        assert(!memcmp(bounded.layer,layer,sizeof layer));
        assert(!graphics_damage_from(&bounded,&f,pixels,layer,NULL,&empty,7).w);
        free(before.screen);
        free(before.layer);
        free(bounded.screen);
        free(bounded.layer);
    }
}

/* 同一區塊內的整列、孤立像素和圖層端點變動，應和重新建構歷史完全相同。 */
static void check_refresh_spans(void) {
    enum { W=131, H=33, N=W*H };
    uint32_t pixels[N]={0}, layer[N]={0};
    struct FrameSpec f={.sw=W,.sh=H,.dw=W,.dh=H,.layer_pixels=N};
    struct DamageHistory d={0};
    for (unsigned i=0; i<N; ++i)
        if (i%W>=32 && i%W<97) pixels[i]=GFX_LAYER_TAG+i;
    graphics_damage_refresh(&d,&f,pixels,layer,1,(struct LayerUpdate){0});
    for (unsigned step=0; step<32; ++step) {
        unsigned y=step%16;
        pixels[y*W+1]^=0x1234;
        pixels[y*W+W-1]=step<16 ? GFX_LAYER_TAG+step : 0;
        pixels[(y+16)*W+48]^=GFX_LAYER_TAG;
        pixels[(H-1)*W+step]=GFX_LAYER_TAG+N-1-step;
        if (step%3==0)
            for (unsigned i=0;i<16*W;++i) pixels[i]^=1;
        struct DamageHistory fresh={0};
        graphics_damage_refresh(&d,&f,pixels,layer,1,(struct LayerUpdate){0});
        graphics_damage_refresh(&fresh,&f,pixels,layer,1,(struct LayerUpdate){0});
        assert(!memcmp(d.screen,pixels,sizeof pixels));
        assert(!memcmp(graphics_layer_rows(&d,&f),graphics_layer_rows(&fresh,&f),H*sizeof(struct LayerRow)));
        assert(!graphics_damage(&d,&f,pixels,layer).w);
        free(fresh.screen);
        free(fresh.layer);
    }
    free(d.screen);
    free(d.layer);
}

static void check_full_refresh(void) {
    enum { W=96, H=37, N=1200 };
    uint32_t pixels[W*H] = {0}, layer[N] = {0};
    for (unsigned y=4; y<H-1; ++y)
        for (unsigned x=10; x<65; ++x)
            pixels[y*W+x] = GFX_LAYER_TAG+(y*15+x);
    struct DamageHistory d = {0};
    struct FrameSpec f = {.sw=W,.sh=H,.dw=W,.dh=H,.bar_height=4,.layer_pixels=N};
    graphics_damage_from(&d,&f,pixels,layer,NULL,NULL,1);
    uint32_t *logical = d.screen;
    assert(logical);

    /* 面板尺寸與旋轉變動時，邏輯配置和較下方的圖層列仍可沿用。 */
    f.rotation = 90;
    f.dw = 70;
    f.dh = 191;
    struct DamageRegions regions;
    struct Region full = graphics_damage_from(&d,&f,pixels,layer,&regions,NULL,1);
    assert(d.screen == logical && !full.x && !full.y && full.w==f.dw && full.h==f.dh && regions.count==1);

    pixels[17*W+35] = 0x664433;
    pixels[(H-1)*W+13] = GFX_LAYER_TAG+5;
    layer[5] = 0x554488;
    f.layer_rgba = graphics_color_flags(COLOR_FILTER_INVERT,0);
    struct LayerUpdate change = {.base_revision=1,.first=5,.end=6,.projected=true};
    full = graphics_damage_refresh(&d,&f,pixels,layer,2,change);
    assert(d.screen==logical && full.w==f.dw && full.h==f.dh);
    assert(!memcmp(d.screen,pixels,sizeof pixels) && !memcmp(d.layer,layer,sizeof layer));
    struct DamageHistory fresh = {0};
    graphics_damage_from(&fresh,&f,pixels,layer,NULL,NULL,2);
    assert(!memcmp(graphics_layer_rows(&d,&f),graphics_layer_rows(&fresh,&f),H*sizeof(struct LayerRow)));

    layer[5] ^= 0x33;
    struct DamageRegions next = {0}, expected = {0};
    struct Region a = graphics_damage_from(&d,&f,pixels,layer,&next,NULL,3);
    struct Region b = graphics_damage_from(&fresh,&f,pixels,layer,&expected,NULL,3);
    assert(a.w && !memcmp(&a,&b,sizeof a) && next.count==expected.count);
    assert(!memcmp(next.areas,expected.areas,next.count*sizeof *next.areas));

    f.layer_pixels = 0;
    graphics_damage_refresh(&d,&f,pixels,NULL,0,(struct LayerUpdate){0});
    assert(d.screen==logical && !d.layer && !graphics_layer_rows(&d,&f));
    f.layer_pixels = N;
    graphics_damage_refresh(&d,&f,pixels,layer,3,(struct LayerUpdate){0});
    assert(d.screen==logical && !memcmp(graphics_layer_rows(&d,&f),graphics_layer_rows(&fresh,&f),
                                        H*sizeof(struct LayerRow)));
    free(d.screen);
    free(d.layer);
    free(fresh.screen);
    free(fresh.layer);
}

/* 細橫條伸入大視窗，先切細條可避免把兩側空白整片補畫。 */
static void check_overlap_order(void) {
    const struct Region input[]={{40,200,325,16},{850,450,24,30},{1250,650,32,36},{220,150,250,205}};
    for (unsigned n=2;n<=4;++n) {
        for (unsigned order=0;order<2;++order) {
            struct DamageRegions result={0};
            graphics_add_region(&result,input[order ? 3 : 0]);
            for (unsigned i=1;i<n-1;++i) graphics_add_region(&result,input[i]);
            graphics_add_region(&result,input[order ? 0 : 3]);
            check_regions(result,(struct Region){0,0,1440,900});
            unsigned pixels=0;
            for(unsigned i=0;i<result.count;++i) pixels+=result.areas[i].w*result.areas[i].h;
            unsigned expected=250*205+180*16+(n>=3 ? 24*30 : 0)+(n>=4 ? 32*36 : 0);
            assert(pixels==expected && result.count==n);
            for(unsigned i=0;i<4;++i) {
                if (i>=n-1 && i!=3) continue;
                struct DamageRegions wanted={.count=1,.areas={input[i]}};
                assert(graphics_regions_cover(&result,&wanted));
            }
        }
    }
}

/* 交叉的兩條矩形需要三區才能精確覆蓋。另兩區已佔用時只補短端。 */
static void check_crossing_bands(bool nearby) {
    for (unsigned rotation=0;rotation<4;++rotation) {
        for (unsigned order=0;order<2;++order) {
            struct Region a={40,200,325,16}, b={220,150,130,125};
            struct Region inputs[]={order?b:a,{850,450,24,30},{1250,650,32,36},order?a:b};
            unsigned expected=180*16+145*125+24*30+32*36;
            if (nearby) {
                /* 兩枚狀態圖示間的空白略超過合併門檻，遠小於交叉區的空白。 */
                inputs[order?3:0]=(struct Region){50,440,1340,8};
                inputs[order?0:3]=(struct Region){718,60,8,800};
                inputs[1]=(struct Region){24,8,24,24};
                inputs[2]=(struct Region){460,8,24,24};
                expected=1340*8+800*8-8*8+460*24;
            }
            struct DamageRegions result={0};
            for (unsigned i=0;i<4;++i) {
                struct Region r=inputs[i];
                if (rotation&2) r.x=1440-r.x-r.w;
                if (rotation&1) r=(struct Region){r.y,r.x,r.h,r.w};
                inputs[i]=r;
                graphics_add_region(&result,r);
            }
            check_regions(result,(struct Region){0,0,1440,1440});
            unsigned pixels=0;
            for (unsigned i=0;i<result.count;++i) pixels+=result.areas[i].w*result.areas[i].h;
            assert(result.count==4 && pixels==expected);
            for (unsigned i=0;i<4;++i) {
                struct DamageRegions wanted={.count=1,.areas={inputs[i]}};
                assert(graphics_regions_cover(&result,&wanted));
            }
        }
    }
}

static void check_crossing_obstacles(void) {
    /* 最省面積的左切會碰到右上角的更新區，須改選另一條切線。 */
    const struct Region input[]={{40,200,620,16},{630,151,8,8},{1250,650,32,36},{380,150,160,250}};
    struct DamageRegions result={0};
    for (unsigned i=0;i<4;++i) graphics_add_region(&result,input[i]);
    check_regions(result,(struct Region){0,0,1440,900});
    assert(result.count==4);
    for (unsigned i=0;i<4;++i) {
        struct DamageRegions wanted={.count=1,.areas={input[i]}};
        assert(graphics_regions_cover(&result,&wanted));
    }
    /* 連續加入不同長寬的區塊，覆蓋第五區觸發合併後仍有交集的情形。 */
    uint32_t seed=931;
    for (unsigned frame=0;frame<1024;++frame) {
        result=(struct DamageRegions){0};
        struct Region regions[8];
        for (unsigned i=0;i<8;++i) {
            unsigned coords[4];
            for (unsigned j=0;j<4;++j) {
                seed=1664525u*seed+1013904223u;
                coords[j]=seed>>16;
            }
            regions[i]=(struct Region){coords[0]%1024,coords[1]%640,1+coords[2]%416,1+coords[3]%260};
            graphics_add_region(&result,regions[i]);
            check_regions(result,(struct Region){0,0,1440,900});
            for (unsigned j=0;j<=i;++j) {
                struct DamageRegions wanted={.count=1,.areas={regions[j]}};
                assert(graphics_regions_cover(&result,&wanted));
            }
        }
    }
}

static void check_two_region_merge(void) {
    const struct Region start = {0,0,32,32};
    struct DamageRegions result = {.count=1,.areas={start}};
    graphics_add_region(&result,(struct Region){288,0,32,32});
    const struct Region merged_at_limit = {0,0,320,32};
    assert(result.count == 1 && !memcmp(result.areas,&merged_at_limit,sizeof merged_at_limit));

    result = (struct DamageRegions){.count=1,.areas={start}};
    const struct Region beyond_limit = {289,0,32,32};
    graphics_add_region(&result,beyond_limit);
    assert(result.count == 2 && !memcmp(&result.areas[0],&start,sizeof start));
    assert(!memcmp(&result.areas[1],&beyond_limit,sizeof beyond_limit));

    result = (struct DamageRegions){.count=1,.areas={{0,0,128,128}}};
    graphics_add_region(&result,(struct Region){127,127,128,128});
    assert(result.count == 3);
    check_regions(result,(struct Region){0,0,255,255});
    unsigned pixels = 0;
    for (unsigned i = 0; i < result.count; ++i)
        pixels += result.areas[i].w * result.areas[i].h;
    assert(pixels == 2 * 128 * 128 - 1);

    const struct Region inputs[] = {{0,0,900,24}, {876,0,24,580}, {360,260,30,52},
                                    {20,250,36,36}, {435,424,12,31}, {0,570,900,30}};
    result = (struct DamageRegions){0};
    for (unsigned i = 0; i < sizeof inputs/sizeof *inputs; ++i) {
        graphics_add_region(&result,inputs[i]);
        check_regions(result,(struct Region){0,0,900,600});
        for (unsigned j = 0; j <= i; ++j) {
            struct Region wanted = inputs[j];
            for (unsigned y = wanted.y; y < wanted.y+wanted.h; ++y) {
                for (unsigned x = wanted.x; x < wanted.x+wanted.w; ++x) {
                    unsigned k = 0;
                    while (k < result.count && !contains(result.areas[k],x,y)) ++k;
                    assert(k < result.count);
                }
            }
        }
    }
}

/* 逐區提交的成本要和補畫的面積一起考慮。 */
static void check_dense_tiles(void) {
    struct DamageRegions updates={.count=2,.areas={{0,20,416,700},{650,20,790,700}}};
    assert(graphics_merge_dense_tiles(&updates,0));
    assert(updates.count==1 && updates.areas[0].x==0 && updates.areas[0].y==20 &&
           updates.areas[0].w==1440 && updates.areas[0].h==700);
    assert(!graphics_merge_dense_tiles(&updates,0));
    struct DamageRegions sparse={.count=2,.areas={{20,30,20,600},{1220,30,20,600}}};
    struct DamageRegions large={.count=2,.areas={{0,0,1440,2000},{1920,0,1440,2000}}};
    assert(!graphics_merge_dense_tiles(&sparse,0) && sparse.count==2);
    assert(!graphics_merge_dense_tiles(&large,0) && large.count==2);
    struct DamageRegions grid={.count=4,.areas={{0,0,360,220},{400,0,360,220},
                                              {0,260,360,220},{400,260,360,220}}};
    assert(graphics_merge_dense_tiles(&grid,0) && grid.areas[0].w==760 && grid.areas[0].h==480);
    struct DamageRegions pairs={.count=4,.areas={{20,80,300,300},{750,530,300,300},
                                                {355,80,300,300},{1085,530,300,300}}};
    assert(graphics_merge_dense_tiles(&pairs,0) && pairs.count==2);
    assert(pairs.areas[0].w==635 && pairs.areas[1].x==750 && pairs.areas[1].w==635);
    struct DamageRegions fixed={.count=4,.areas={{420,50,10,20},{1200,800,40,40},
                                                {0,0,400,500},{450,0,400,500}}};
    assert(!graphics_merge_dense_tiles(&fixed,2));
    fixed.areas[0].y=600;
    assert(graphics_merge_dense_tiles(&fixed,2) && fixed.count==3);
    assert(fixed.areas[0].y==600 && fixed.areas[1].x==1200 && fixed.areas[2].w==850);
    struct DamageRegions choice={.count=3,.areas={{0,0,100,100},{165,0,100,100},{315,0,100,100}}};
    assert(graphics_merge_dense_tiles(&choice,0) && choice.count==2);
    assert(choice.areas[0].w==100 && choice.areas[1].w==250);

}

/* 大視窗和側欄同時更新時，保留偏向任一側的靜止區域。 */
/* 窄欄邊線可跨越整個視窗。比對原生像素、順序圖層和逆序圖層。 */
static void check_narrow_bands(void) {
    enum { W=128, H=600, N=W*H };
    uint32_t *screen=calloc(N,sizeof *screen), *layer=calloc(N,sizeof *layer);
    assert(screen && layer);
    for (unsigned mode=0; mode<3; ++mode) {
        struct FrameSpec f={.sw=W,.sh=H,.dw=W,.dh=H,.layer_pixels=mode ? N : 0};
        struct DamageHistory d={0};
        for (unsigned i=0;i<N;i++)
            screen[i]=mode ? 0xfe000000u + (mode==1 ? i : N-1-i) : 0;
        graphics_damage(&d,&f,screen,layer);
        const unsigned widths[]={17,18,32,33,34,48,63,64};
        for (unsigned k=0;k<sizeof widths/sizeof widths[0];k++) {
            unsigned width=widths[k], left=19, right=left+width-1;
            for (unsigned y=0;y<H;y++) {
                unsigned i=y*W+left, j=y*W+right;
                (mode ? layer : screen)[mode==2 ? N-1-i : i]^=0x7f;
                (mode ? layer : screen)[mode==2 ? N-1-j : j]^=0xff;
            }
            struct DamageRegions parts;
            struct Region whole=graphics_damage_regions(&d,&f,screen,layer,&parts);
            check_regions(parts,whole);
            assert(whole.x==left && whole.w==width && whole.h==H);
            assert(parts.count==(width<34 ? 1 : 2));
            if (width>=34) {
                for (unsigned j=0;j<parts.count;j++)
                    assert(parts.areas[j].w==1 && parts.areas[j].h==H);
            }
            assert(!memcmp(d.screen,screen,N*sizeof *screen));
            if (mode) assert(!memcmp(d.layer,layer,N*sizeof *layer));
            assert(!graphics_damage_regions(&d,&f,screen,layer,&parts).w && !parts.count);
        }
        free(d.screen);
        free(d.layer);
    }
    free(layer);
    free(screen);
}

static void check_asymmetric_bands(void) {
    enum { W=1024, H=80 };
    uint32_t *pixels=calloc(W*H,sizeof *pixels), *layer=calloc(W*H,sizeof *layer);
    assert(pixels && layer);
    for (unsigned mode=0; mode<3; ++mode) {
        struct FrameSpec f={.sw=W,.sh=H,.dw=W,.dh=H,.layer_pixels=mode ? W*H : 0};
        struct DamageHistory history={0};
        for (unsigned i=0; i<W*H; ++i)
            pixels[i]=mode ? 0xfe000000u + (mode==1 ? i : W*H-1-i) : 0;
        graphics_damage(&history,&f,pixels,layer);
        /* 寬間隔及只覆蓋八分點的窄間隔。 */
        const unsigned gaps[][2]={{64,320},{640,320},{48,160},{304,160},{560,160},{816,160}};
        for (unsigned g=0; g<sizeof gaps/sizeof *gaps; ++g) {
            unsigned left=gaps[g][0], GAP=gaps[g][1];
            for (unsigned i=0; i<W*H; ++i)
                if (i%W < left || i%W >= left+GAP)
                    (mode ? layer : pixels)[mode==2 ? W*H-1-i : i]^=0xffffff;
            struct DamageRegions parts;
            struct Region whole=graphics_damage_regions(&history,&f,pixels,layer,&parts);
            check_regions(parts,whole);
            assert(parts.count==2);
            for (unsigned y=0; y<H; ++y)
                for (unsigned x=0; x<W; ++x)
                    assert((contains(parts.areas[0],x,y) || contains(parts.areas[1],x,y)) ==
                           (x<left || x>=left+GAP));
            assert(!graphics_damage_regions(&history,&f,pixels,layer,&parts).w && !parts.count);
        }
        free(history.screen);
        free(history.layer);
    }
    free(layer);
    free(pixels);
}

/* 刻意偏移一個像素，逐點確認正反向分塊比對的邊界。 */
static void check_scan_boundaries(void) {
    const unsigned widths[]={31,32,33,63,64,65,127,128,129,255,256,257,383,384,385};
    for (unsigned i=0; i<sizeof widths/sizeof widths[0]; ++i) {
        unsigned w=widths[i];
        struct FrameSpec f={.sw=w,.sh=3,.dw=w,.dh=3};
        struct DamageHistory history={0};
        struct DamageRegions parts, source={.count=1,.areas={{0,1,w,1}}};
        uint32_t *storage=calloc(3*w+1,sizeof *storage);
        assert(storage);
        uint32_t *pixels=storage+1;
        graphics_damage(&history,&f,pixels,NULL);
        for (unsigned x=0; x<w; ++x) {
            pixels[w+x]^=0xffffff;
            struct Region r=graphics_damage_from(&history,&f,pixels,NULL,&parts,x%2?&source:NULL,0);
            assert(r.x==x && r.y==1 && r.w==1 && r.h==1 && parts.count==1);
            check_regions(parts,r);
            assert(!memcmp(history.screen,pixels,3*w*sizeof *pixels));
            assert(!graphics_damage_regions(&history,&f,pixels,NULL,&parts).w && !parts.count);
        }
        free(history.screen);
        free(history.layer);
        free(storage);
    }
}

/* 同列跨越數個移動邊界，涵蓋整幀、已知來源與連續圖層索引。 */
static void check_moving_strips(void) {
    enum { W=1440, H=100, ROWS=80, WIDTH=12 };
    /* 兩側平均分布，以及三段集中在同一側的鏡像排列。 */
    static const unsigned offsets[][4]={
        {0,288,576,864}, {0,288,576,864}, {0,260,520,1300}, {0,780,1040,1300},
        {0,240,540,1300}, {0,760,1060,1300}
    };
    uint32_t *pixels=calloc(W*H,sizeof *pixels), *layer=calloc(W*H,sizeof *layer);
    assert(pixels && layer);
    /* 0 整幀、1 指定來源、2 連續圖層、3 反向索引、4 原生像素混合圖層。 */
    for (unsigned mode=0; mode<5; ++mode)
        for (unsigned rotation=0; rotation<360; rotation+=90)
            for (unsigned scale=1; scale<=2; ++scale) {
                struct FrameSpec f={.sw=W,.sh=H,.dw=(rotation%180?H:W)*scale,
                    .dh=(rotation%180?W:H)*scale,.rotation=rotation,.layer_pixels=mode>=2?W*H:0};
                struct DamageHistory history={0};
                struct DamageRegions source={.count=2,.areas={{0,0,W,H/2},{0,H/2,W,H/2}}};
                for (unsigned i=0; i<W*H; ++i) {
                    pixels[i]=mode==3 ? 0xfe000000u+(W*H-1-i) :
                        mode==2 || (mode==4 && i%W<W/2) ? 0xfe000000u+i : 0;
                    layer[i]=0;
                }
                graphics_damage(&history,&f,pixels,layer);
                for (unsigned scene=0; scene<sizeof offsets/sizeof offsets[0]; ++scene) {
                    unsigned n=scene==0 ? 3 : 4;
                    const unsigned *at=offsets[scene];
                    for (unsigned y=10; y<10+ROWS; ++y)
                        for (unsigned i=0; i<n; ++i)
                            for (unsigned x=0; x<WIDTH; ++x) {
                                unsigned j=y*W+12+n+at[i]+x;
                                if (pixels[j]>>24==254) layer[pixels[j]&0xffffff]^=0xffffff;
                                else pixels[j]^=0xffffff;
                            }
                    struct DamageRegions parts;
                    struct Region whole=graphics_damage_from(&history,&f,pixels,layer,&parts,
                                                              mode==1?&source:NULL,0);
                    check_regions(parts,whole);
                    assert(parts.count==n);
                    unsigned area=0;
                    for (unsigned i=0; i<n; ++i)
                        area+=parts.areas[i].w*parts.areas[i].h;
                    assert(area<=n*(WIDTH+2)*(ROWS+2)*scale*scale);
                    for (unsigned i=0; i<n; ++i) {
                        struct Region strip=graphics_project(&f,12+n+at[i],10,12+n+at[i]+WIDTH,10+ROWS);
                        struct DamageRegions required={.count=1,.areas={strip}};
                        assert(graphics_regions_cover(&parts,&required));
                    }
                    assert(!memcmp(history.screen,pixels,W*H*sizeof *pixels));
                    if (mode>=2) assert(!memcmp(history.layer,layer,W*H*sizeof *layer));
                    assert(!graphics_damage_regions(&history,&f,pixels,layer,&parts).w && !parts.count);
                }
                free(history.screen);
                free(history.layer);
            }
    free(pixels);
    free(layer);
}

/* 長橫邊接上窄側邊時，四段即可完整覆蓋外框，無須合成中間的背景。 */
static void check_outline_bands(void) {
    enum { W=960, H=600, EDGE=6 };
    uint32_t *pixels=calloc(W*H,sizeof *pixels);
    assert(pixels);
    for (unsigned rotation=0; rotation<360; rotation+=90) {
        struct FrameSpec f={.sw=W,.sh=H,.rotation=rotation,
            .dw=rotation%180 ? H : W,.dh=rotation%180 ? W : H};
        struct DamageHistory history={0};
        graphics_damage(&history,&f,pixels,NULL);
        for (unsigned k=0; k<4; ++k) {
            struct Region box={30+k,60+k,800-k*5,450-k*3};
            struct DamageRegions source={.count=1,.areas={box}}, parts;
            for (unsigned y=0; y<box.h; ++y)
                for (unsigned x=0; x<box.w; ++x)
                    if (y<EDGE || y>=box.h-EDGE || x<EDGE || x>=box.w-EDGE)
                        pixels[(box.y+y)*W+box.x+x]^=0xffffff;
            struct Region whole=graphics_damage_from(&history,&f,pixels,NULL,&parts,k%2 ? &source : NULL,0);
            check_regions(parts,whole);
            unsigned updated=0;
            for (unsigned i=0; i<parts.count; ++i)
                updated+=parts.areas[i].w*parts.areas[i].h;
            assert(parts.count==4 && updated==2*EDGE*(box.w+box.h-2*EDGE));
            assert(!memcmp(history.screen,pixels,W*H*sizeof *pixels));
        }
        free(history.screen);
    }
    free(pixels);
}

static void check_corner_bands(void) {
    enum { W = 960, H = 600, TOP = 24, SIDE = 26 };
    uint32_t *pixels = malloc(W*H*sizeof *pixels);
    assert(pixels);
    for (unsigned rotation = 0; rotation < 360; rotation += 90) {
        for (unsigned scale = 1; scale <= 2; ++scale) {
            struct FrameSpec frame = {.sw=W,.sh=H,.rotation=rotation,.bar_height=24,
                .dw=(rotation%180 ? H : W)*scale,.dh=(rotation%180 ? W : H)*scale};
            struct DamageHistory history = {0};
            memset(pixels,0,W*H*sizeof *pixels);
            graphics_damage(&history,&frame,pixels,NULL);
            for (unsigned y = 0; y < H; ++y) {
                for (unsigned x = y < TOP ? 0 : W-SIDE; x < W; ++x)
                    pixels[y*W+x] = 0xffffffffu;
            }
            struct DamageRegions parts;
            struct Region whole = graphics_damage_regions(&history,&frame,pixels,NULL,&parts);
            assert(whole.w == frame.dw && whole.h == frame.dh && parts.count >= 2);
            check_regions(parts,whole);
            size_t updated = 0;
            for (unsigned i = 0; i < parts.count; ++i)
                updated += (size_t)parts.areas[i].w * parts.areas[i].h;
            assert(updated * 4 < (size_t)whole.w * whole.h);
            for (unsigned y = 0; y < frame.dh; ++y) {
                for (unsigned x = 0; x < frame.dw; ++x) {
                    if (!panel_gray(&frame,pixels,NULL,x,y)) continue;
                    unsigned i = 0;
                    while (i < parts.count && !contains(parts.areas[i],x,y)) ++i;
                    assert(i < parts.count);
                }
            }
            assert(!graphics_damage_regions(&history,&frame,pixels,NULL,&parts).w && !parts.count);
            free(history.screen);
        }
    }
    free(pixels);
}

/* 模擬拖曳圖層下緣。每次只配置剛好的來源，讓消毒器檢查縮小時的尾端讀取。 */
static void check_layer_resize(void) {
    enum { W=256, H=128 };
    struct DamageHistory d={0};
    struct FrameSpec f={.sw=W,.sh=H,.dw=W,.dh=H};
    uint32_t *screen=malloc(W*H*sizeof *screen);
    assert(screen);
    for(unsigned i=0;i<W*H;i++)screen[i]=GFX_LAYER_TAG+i;
    const unsigned heights[]={96,97,99,94,98,101,40,0,48};
    for(unsigned step=0;step<sizeof heights/sizeof *heights;step++){
        unsigned old=d.count, count=W*heights[step];
        uint32_t *layer=count ? malloc(count*sizeof *layer) : NULL;
        assert(!count || layer);
        for(unsigned i=0;i<count;i++)layer[i]=i+1;
        if(step==3)layer[W*80]^=1;
        uint32_t *prior=d.layer;
        f.layer_pixels=count;
        struct Region area=graphics_damage(&d,&f,screen,layer);
        assert(d.count==count && d.layer_capacity>=count);
        assert(!count || !memcmp(d.layer,layer,count*sizeof *layer));
        if(step>=2 && step<=5)assert(prior==d.layer);
        if(step==6 || !count)assert(d.layer_capacity==count);
        if(!count)assert(!d.layer);
        for(unsigned i=old<count?old:count;i<(old>count?old:count);i++)
            assert(contains(area,i%W,i/W));
        assert(!graphics_damage(&d,&f,screen,layer).w);
        free(layer);
    }
    free(screen);
    free(d.screen);
    free(d.layer);
}

static void check_combined_coverage(void) {
    struct DamageRegions old = {.count=1,.areas={{1,1,4,4}}};
    struct DamageRegions split = {.count=2,.areas={{0,0,3,5},{3,1,2,5}}};
    assert(graphics_regions_cover(&split,&old));
    split.areas[1].x++;
    assert(!graphics_regions_cover(&split,&old));
    /* 重疊不能重複計入覆蓋面積。以逐像素比對驗證任意切割與缺口。 */
    uint32_t seed=17;
    for (unsigned n=0;n<10000;n++) {
        struct DamageRegions updates={.count=n%(GFX_DAMAGE_MAX_REGIONS+1)};
        for (unsigned i=0;i<updates.count;i++) {
            seed=seed*1664525u+1013904223u;
            updates.areas[i]=(struct Region){seed%5,(seed>>8)%5,1+(seed>>16)%6,1+(seed>>24)%6};
        }
        bool full=true;
        for (unsigned y=1;y<5;y++) for (unsigned x=1;x<5;x++) {
            bool hit=false;
            for (unsigned j=0;j<updates.count;j++) hit |= contains(updates.areas[j],x,y);
            full &= hit;
        }
        assert(graphics_regions_cover(&updates,&old)==full);
    }
}

/* 將圖層、動畫和原生像素輪流放在 32 像素區塊邊界的兩側。 */
static void check_mixed_margins(void) {
    enum { W=385, H=3 };
    for (unsigned x=0;x<=96;x++) for (unsigned flip=0;flip<2;flip++) {
        struct DamageHistory d={0};
        struct FrameSpec f={.sw=W,.sh=H,.dw=W,.dh=H,.layer_pixels=1,.orb={.cy=1,.span=12}};
        uint32_t pixels[W*H]={0},layer[1]={0};
        unsigned left=x, right=W-1-x;
        pixels[W+(flip?left:right)]=GFX_LAYER_TAG;
        pixels[W+(flip?right:left)]=GFX_ORB_PIXEL;
        graphics_damage(&d,&f,pixels,layer);
        pixels[W+W/2]=1;
        layer[0]++;
        f.orb.tick++;
        struct DamageRegions parts;
        struct Region r=graphics_damage_regions(&d,&f,pixels,layer,&parts);
        assert(r.x==left && r.w==right-left+1 && r.y==1 && r.h==1);
        check_regions(parts,r);
        struct DamageRegions expected={.count=3,.areas={{left,1,1,1},{W/2,1,1,1},{right,1,1,1}}};
        assert(graphics_regions_cover(&parts,&expected));
        assert(!graphics_damage_regions(&d,&f,pixels,layer,&parts).w && !parts.count);
        free(d.screen);
        free(d.layer);
    }
}

static void check_aligned_source_merge(void) {
    /* 兩塊各 64 像素，交集 32。合併前後均佔兩個對齊單位。 */
    struct BatchLayout layout = {.input_bytes=768, .source_copies=3};
    layout.tiles[0].source = (struct Region){0,0,8,8};
    layout.tiles[1].source = (struct Region){4,0,8,8};
    assert(!graphics_batch_share_sources(&layout,2,767));
    assert(layout.source_copies==3);
    assert(graphics_scanout_share_sources(&layout,2));
    assert(layout.source_copies==1 && layout.input_bytes==768);
    for(unsigned i=0;i<2;i++){
        struct BatchTile tile=layout.tiles[i];
        assert(tile.source.x==0 && tile.source.y==0 && tile.source.w==12 && tile.source.h==8);
        assert(tile.input_offset==256);
    }
}
static void check_projected_canvas(void) {
    enum { W=512, H=256, S=W/2, N=W*H/4 };
    static uint32_t pixels[W*H], layer[N];
    for (unsigned y=0;y<H;y++) for (unsigned x=0;x<W;x++)
        pixels[y*W+x]=GFX_LAYER_TAG+(y/2)*S+x/2;
    struct FrameSpec f={.sw=W,.sh=H,.dw=W,.dh=H,.layer_pixels=N};
    struct DamageHistory a={0},b={0};
    graphics_damage_refresh(&a,&f,pixels,layer,1,(struct LayerUpdate){0});
    graphics_damage_refresh(&b,&f,pixels,layer,1,(struct LayerUpdate){0});
    struct LayerPatch parts[]={{2,30,S,20},{N-8,8,S,1}};
    struct DamageRegions source={.count=2,.areas={{4,0,60,40},{W-16,H-2,16,2}}},out,ref;
    struct LayerUpdate u={.base_revision=1,.first=2,.end=N,.projected=true,.patch_count=2,.patches=parts};
    layer[2]=88;
    layer[N-1]=99;
    struct Region expected=graphics_damage_with_layer_update(&a,&f,pixels,layer,&ref,&source,2,u);
    u.canvas_unchanged=true;
    struct Region actual=graphics_damage_with_layer_update(&b,&f,pixels,layer,&out,&source,2,u);
    assert(!memcmp(&actual,&expected,sizeof actual) && out.count==2 && out.count==ref.count);
    assert(!memcmp(out.areas,ref.areas,out.count*sizeof *out.areas));
    assert(!memcmp(b.layer,layer,sizeof layer) && !memcmp(b.screen,pixels,sizeof pixels));
    /* 混合桌面寫入，以及漏掉一幀時，都不能沿用純圖層的捷徑。 */
    pixels[4]=123;
    u.base_revision=2;
    u.canvas_unchanged=false;
    graphics_damage_with_layer_update(&b,&f,pixels,layer,&out,&source,3,u);
    assert(b.screen[4]==123);
    layer[N/2]=66;
    pixels[5]=456;
    u.canvas_unchanged=true;
    graphics_damage_with_layer_update(&b,&f,pixels,layer,&out,&source,5,u);
    assert(!memcmp(b.layer,layer,sizeof layer) && !memcmp(b.screen,pixels,sizeof pixels));
    free(a.screen); free(a.layer); free(b.screen); free(b.layer);
}
static void check_layer_patches(void) {
    enum { W=640, H=360, N=W*H };
    static uint32_t pixels[N],layer[N];
    for (unsigned i=0;i<N;i++) pixels[i]=GFX_LAYER_TAG+i;
    struct FrameSpec f={.sw=W,.sh=H,.dw=W,.dh=H,.layer_pixels=N};
    struct DamageHistory d={0};
    graphics_damage_refresh(&d,&f,pixels,layer,1,(struct LayerUpdate){0});
    struct LayerPatch parts[]={{2,3,W,30},{N-9,4,4,1}};
    struct LayerUpdate u={.base_revision=1,.first=2,.end=N-5,.projected=true,.patch_count=2,.patches=parts};
    struct DamageRegions source={.count=2,.areas={{2,0,3,30},{W-9,H-1,4,1}}},out;
    for (unsigned y=0;y<30;y++) for (unsigned x=2;x<5;x++) layer[y*W+x]=88;
    for (unsigned i=N-9;i<N-5;i++) layer[i]=99;
    graphics_damage_with_layer_update(&d,&f,pixels,layer,&out,&source,2,u);
    assert(out.count && !memcmp(layer,d.layer,sizeof layer));
    /* 舊版本留下的中段差異也要同步。 */
    layer[N/2]=17;
    graphics_damage_with_layer_update(&d,&f,pixels,layer,&out,NULL,3,u);
    assert(!memcmp(layer,d.layer,sizeof layer));
    /* 清單越界就退回完整區間。 */
    parts[1].rows=UINT32_MAX;
    u.base_revision=3;
    layer[N/2]=23;
    graphics_damage_refresh(&d,&f,pixels,layer,4,u);
    assert(!memcmp(layer,d.layer,sizeof layer));
    /* 首尾都變動時仍要避開中間的列，即使已有整層可見區快取。 */
    struct LayerCoverage cache={.revision=4,.visible={.count=1,.areas={{0,0,W,H}}}};
    source.count=0;
    parts[0]=(struct LayerPatch){0,1,1,1};
    parts[1]=(struct LayerPatch){N-1,1,1,1};
    u=(struct LayerUpdate){.base_revision=4,.first=0,.end=N,.patch_count=2,.patches=parts};
    layer[0]=33;
    layer[N-1]=44;
    graphics_frame_regions(&d,&f,pixels,layer,&out,&source,5,u,&cache);
    unsigned area=0;
    for(unsigned i=0;i<out.count;i++) area+=out.areas[i].w*out.areas[i].h;
    assert(area && area<N && !memcmp(layer,d.layer,sizeof layer));
    /* 縮放後一個來源像素對應兩個輸出像素。反向清單應與有序清單結果相同。 */
    for(unsigned i=0;i<N;i++) pixels[i]=GFX_LAYER_TAG+i/2;
    graphics_damage_refresh(&d,&f,pixels,layer,6,(struct LayerUpdate){0});
    for(unsigned k=0;k<2;k++) {
        unsigned last=N/2-1;
        parts[k]=(struct LayerPatch){0,1,1,1};
        parts[1-k]=(struct LayerPatch){last,1,1,1};
        u.base_revision=6+k;
        u.end=last+1;
        layer[0]++;
        layer[last]++;
        graphics_damage_with_layer_update(&d,&f,pixels,layer,&out,&source,7+k,u);
        assert(!memcmp(layer,d.layer,sizeof layer));
        for(unsigned i=0;i<N;i++) if(i<2 || i>=N-2) {
            bool found=false;
            for(unsigned j=0;j<out.count;j++) {
                struct Region r=out.areas[j];
                if(i%W-r.x<r.w && i/W-r.y<r.h) found=true;
            }
            assert(found);
        }
    }
    free(d.screen);
    free(d.layer);
}

/* 來源步距與可見列寬不同，跨列區段之間可能完全沒有變更。 */
static void check_strided_bounds(void) {
    enum {W=97,H=72,N=W*H};
    uint32_t pixels[N],layer[N]={0};
    struct FrameSpec f={.sw=W,.sh=H,.dw=W,.dh=H,.layer_pixels=N};
    struct DamageHistory d={0};
    struct LayerPatch p[]={{15,3,173,20},{3500,7,107,30}};
    struct LayerUpdate update={.first=15,.end=3500+107*29+7,.patch_count=2,.patches=p};
    for(unsigned scale=1;scale<=2;scale++) {
        for(unsigned i=0;i<N;i++) pixels[i]=GFX_LAYER_TAG+i/scale;
        update.base_revision=scale*2;
        graphics_damage_refresh(&d,&f,pixels,layer,scale*2,(struct LayerUpdate){0});
        for(unsigned j=0;j<2;j++)for(unsigned y=0;y<p[j].rows;y++)
          for(unsigned x=0;x<p[j].width;x++) layer[p[j].first+y*p[j].stride+x]++;
        struct DamageRegions out={0},src={0};
        graphics_damage_with_layer_update(&d,&f,pixels,layer,&out,&src,scale*2+1,update);
        assert(!memcmp(d.layer,layer,sizeof layer));
        for(unsigned i=0;i<N;i++)if(layer[i/scale]){
          bool found=false;
          for(unsigned j=0;j<out.count;j++)found|=contains(out.areas[j],i%W,i/W);
          assert(found);
        }
    }
    free(d.layer);free(d.screen);
}

/* 將相同步距的多個矩形與逐像素結果比對。含重疊、換序、遮擋、縮放、
   跨越來源列、同一幀只改其中一欄，以及需要回退的一組不同步距。 */
static void check_interleaved_columns(void) {
    enum { W=271,H=25,S=257,N=S*38 };
    uint32_t pixels[W*H],layer[N],old[N];
    struct FrameSpec f={.sw=W,.sh=H,.dw=W,.dh=H,.layer_pixels=N};
    struct DamageHistory d={0};
    for (unsigned k=0;k<420;k++) {
        struct LayerPatch p[]={{2*S+202,9,S,18},{31,7,S,24},{7*S+120,21,S,11},{54,13,S,23}};
        unsigned count=2+k%3;
        switch ((k/3)%7) {
        case 1: p[1].first=199; break;
        case 2: p[0].stride-=3; break;
        case 3: p[0].first=3*S-3; break;
        case 4: p[0].width=210; p[0].first=29; count=1; break;
        case 5: p[0].first=23; p[0].stride=83; p[0].width=8; p[0].rows=80; count=1; break;
        case 6: p[0].rows=1; break;
        }
        for (unsigned y=0;y<H;y++) for (unsigned x=0;x<W;x++) {
            unsigned i=y*W+x,a=x;
            switch ((k/21)%5) {
            case 0: a=x*9/10; break;
            case 1: a=x*2; break;
            case 2: a=x<80?100-x:x; break;
            case 3: a=x+83; break;
            default: break;
            }
            pixels[i]=x<7 || x>W-9 || (y%6==1 && x>=85 && x<170) ? 9 : GFX_LAYER_TAG+y*S+a;
        }
        for (unsigned i=0;i<N;i++) layer[i]=old[i]=i+100;
        unsigned rev=2*k+1;
        graphics_damage_refresh(&d,&f,pixels,layer,rev,(struct LayerUpdate){0});
        struct LayerUpdate u={.first=N,.patches=p,.patch_count=count,.base_revision=rev};
        for (unsigned j=0;j<count;j++) {
            struct LayerPatch a=p[j];
            unsigned end=a.first+(a.rows-1)*a.stride+a.width;
            if (a.first<u.first) u.first=a.first;
            if (end>u.end) u.end=end;
            if (k/105==1 && j==1) continue;
            for (unsigned y=0;y<a.rows;y++) for (unsigned x=0;x<a.width;x++)
                if (k/105!=2 || (x+y)%4==0) ++layer[a.first+y*a.stride+x];
        }
        struct DamageRegions out={0},empty={0};
        struct Region whole=graphics_damage_with_layer_update(&d,&f,pixels,layer,
            k/105==3?NULL:&out,&empty,rev+1,u);
        assert(!memcmp(d.layer,layer,sizeof layer));
        check_regions(out,whole);
        for (unsigned y=0;y<H;y++) for (unsigned x=0;x<W;x++) {
            if (sample(&f,pixels,layer,x,y)==sample(&f,pixels,old,x,y)) continue;
            assert(contains(whole,x,y));
            if (k/105==3) continue;
            bool found=false;
            for (unsigned j=0;j<out.count;j++) found|=contains(out.areas[j],x,y);
            assert(found);
        }
    }
    free(d.layer);
    free(d.screen);
}
static void check_retained_damage(void) {
    struct DamageRegions regions={0};
    for (unsigned i=0;i<4;i++) {
        graphics_add_region(&regions,(struct Region){i*450,30,300,300});
        assert(regions.count==i+1);
        const struct DamageRegions before=regions;
        for(unsigned j=0;j<regions.count;j++) {
            graphics_add_region(&regions,regions.areas[j]);
            graphics_add_region(&regions,(struct Region){j*450+292,322,8,8});
            assert(!memcmp(regions.areas,before.areas,before.count*sizeof(struct Region)));
            assert(regions.count==before.count);
        }
    }
    graphics_add_region(&regions,(struct Region){292,322,9,9});
    const struct DamageRegions patch={.count=1,.areas={{292,322,9,9}}};
    assert(graphics_regions_cover(&regions,&patch));
}

static void check_desktop_overlay(void) {
    enum { W=3840, H=2160, STRIDE=W+7 };
    struct DamageRegions parts={0};
    graphics_overlay_add(&parts,W,H,0,0,0,8);
    graphics_overlay_add(&parts,W,H,W+40,5,80,80);
    graphics_overlay_add(&parts,W,H,0,-90,60,40);
    assert(!parts.count && !graphics_overlay_pixels(&parts));
    /* 跨越邊界的捷徑、相交卡片、焦點框和分散的陰影。 */
    const struct Region boxes[]={{0,0,210,1030},{W-320,24,290,330},{W-284,303,160,130},
                                 {W-212,H-268,214,270},{38,1450,160,105},{2730,250,240,70}};
    for (unsigned i=0;i<sizeof boxes/sizeof *boxes;++i) {
        struct Region b=boxes[i];
        graphics_overlay_add(&parts,W,H,b.x,b.y,b.w,b.h);
    }
    check_regions(parts,(struct Region){0,0,W,H});
    size_t count=graphics_overlay_pixels(&parts);
    assert(count>0 && count<3*1024*1024);
    uint32_t *canvas=malloc((size_t)STRIDE*H*sizeof *canvas);
    uint32_t *cache=malloc((count+1)*sizeof *cache);
    assert(canvas && cache);
    for (unsigned i=0;i<STRIDE*H;++i) canvas[i]=GFX_LAYER_TAG+i;
    cache[count]=1234;
    graphics_overlay_copy(&parts,canvas,STRIDE,cache,false);
    assert(cache[count]==1234);
    /* 重畫桌布後，暫存區外與列尾必須保持新值。 */
    memset(canvas,0,(size_t)STRIDE*H*sizeof *canvas);
    graphics_overlay_copy(&parts,canvas,STRIDE,cache,true);
    size_t copied=0;
    for (unsigned y=0;y<H;++y) for (unsigned x=0;x<STRIDE;++x) {
        unsigned at=y*STRIDE+x;
        bool covered=false;
        for (unsigned i=0;i<parts.count;++i) covered|=contains(parts.areas[i],x,y);
        assert(canvas[at]==(covered ? GFX_LAYER_TAG+at : 0));
        copied+=covered;
    }
    assert(copied==count);
    for (unsigned i=0;i<sizeof boxes/sizeof *boxes;++i) {
        struct Region b=boxes[i];
        for (int y=(int)b.y-8;y<(int)(b.y+b.h)+8;++y)
            for (int x=(int)b.x-8;x<(int)(b.x+b.w)+8;++x)
                if (x>=0 && y>=0 && x<W && y<H) assert(canvas[y*STRIDE+x]);
    }
    free(cache);
    free(canvas);
}

int main(void){
    check_desktop_overlay();
    check_retained_damage();
    check_interleaved_columns();
    check_strided_bounds();
    check_layer_patches();
    check_projected_canvas();
    check_aligned_source_merge();
    check_refresh_spans();
    check_mixed_margins();
    check_combined_coverage();
    check_layer_resize();
    check_full_refresh();
    check_two_region_merge();
    check_overlap_order();
    check_crossing_bands(false);
    check_crossing_bands(true);
    check_crossing_obstacles();
    check_dense_tiles();
    check_asymmetric_bands();
    check_narrow_bands();
    check_scan_boundaries();
    check_moving_strips();
    check_outline_bands();
    check_corner_bands();
    check_layer_revision();
    check_layer_update_bounds();
    check_layer_coverage_cache();
    check_layer_scans();
    check_layer_visibility();
    check_sparse_layer_rows();
    check_contiguous_layer_rows();
  check_ordered_layer_rows();
  check_scaled_layer_strips();
    check_history_between_spans();
    check_known_source();
    check_layer_rows_after_native_damage();
    check_separate_source_regions();
    check_layers();
    check_split_frames();
    check_orb_overlays();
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
