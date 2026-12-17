/* 逐點參照瀏覽器 RGB 縮放。來源緊鄰保護頁，覆蓋裁切與兩側的向量讀取邊界。 */
#define _GNU_SOURCE
#undef NDEBUG
#include "../kernel/desktop.c"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

enum { W = 127, H = 79, GUARD = 19 };
static uint32_t panel[(H + LINUX_STATUS_HEIGHT) * W + 2 * GUARD], original[H * W], expected[H * W];
static unsigned random_state;
static bool apple_host;
bool linux_host_fullscreen_supported(void) { return apple_host; }

static unsigned pick(unsigned n) {
    random_state = random_state * 1664525u + 1013904223u;
    return (random_state >> 9) % n;
}

static void check(unsigned sw, unsigned sh, int w, int h, int x, int y, bool front_guard) {
    size_t page = (size_t)sysconf(_SC_PAGESIZE), bytes = (size_t)sw * sh * sizeof(uint32_t);
    size_t usable = (bytes + page - 1) / page * page, length = usable + 2 * page;
    unsigned char *memory = mmap(NULL, length, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(memory != MAP_FAILED);
    assert(mprotect(memory + page, usable, PROT_READ | PROT_WRITE) == 0);
    uint32_t *pixels = (uint32_t *)(memory + page + (front_guard ? 0 : usable - bytes));
    for (unsigned i = 0; i < sw * sh; ++i)
        pixels[i] = ((i & 1 ? 0xfeu : 0xffu) << 24) | ((i * 1664525u + 1013904223u) & 0xffffff);
    assert(mprotect(memory + page, usable, PROT_READ) == 0);

    Display screen = {.width=W, .height=H + LINUX_STATUS_HEIGHT, .stride=W, .pixels=panel + GUARD, .rgb=front_guard};
    width=W; height=H; display=&screen; canvas=display->pixels + W * LINUX_STATUS_HEIGHT;
    memset(panel, 0xa7, sizeof panel);
    begin_edges();
    canvas_viewport(0,0,0,0,W,H);
    const unsigned positions[][2]={{4,3},{15,17},{63,31},{111,70}};
    for (size_t i=0; i<sizeof positions/sizeof *positions; ++i)
        linux_coverage(positions[i][0],positions[i][1],0xbda179,UINT64_C(0x1111222233334444));
    assert(edge_count == sizeof positions/sizeof *positions);
    memcpy(original,canvas,sizeof original);
    memcpy(expected,canvas,sizeof expected);

    int ox=(int)pick(11)-5, oy=(int)pick(9)-4;
    int clip_x=(int)pick(22)-8, clip_y=(int)pick(12)-5;
    int clip_w=(int)pick(W+6)+1, clip_h=(int)pick(H+5)+1;
    if (pick(3)==0) { clip_x=clip_y=0; clip_w=W; clip_h=H; }
    if (sh==1) { ox=oy=clip_x=clip_y=0; clip_w=W; clip_h=H; }
    canvas_viewport(ox,oy,clip_x,clip_y,clip_w,clip_h);
    const struct ImageClip cover = front_guard ? (struct ImageClip){25, 10, 100, 64}
                                                 : (struct ImageClip){0};
    linux_image_occlusion(cover.left, cover.top, cover.right, cover.bottom);
    struct ImageClip second={4,6,39,26}, third={77,37,120,76};
    if (front_guard) {
        linux_image_add_occlusion(second.left,second.top,second.right,second.bottom);
        linux_image_add_occlusion(third.left,third.top,third.right,third.bottom);
    }
    bool erased[4]={0};
    for(int ey=0;ey<H;++ey) for(int ex=0;ex<W;++ex) {
        int px=ex-x-ox, py=ey-y-oy;
        if(ex<clip_x || ex>=clip_x+clip_w || ey<clip_y || ey>=clip_y+clip_h ||
           px<0 || px>=w || py<0 || py>=h)continue;
        if(ex>=cover.left && ex<cover.right && ey>=cover.top && ey<cover.bottom)continue;
        if(front_guard && ((ex>=second.left && ex<second.right && ey>=second.top && ey<second.bottom) ||
                           (ex>=third.left && ex<third.right && ey>=third.top && ey<third.bottom)))continue;
        size_t i=(uint64_t)py*sh/(unsigned)h*sw+(uint64_t)px*sw/(unsigned)w;
        expected[ey*W+ex]=pixels[i]&0xffffff;
        for(unsigned j=0;j<4;++j)
            if(positions[j][0]==(unsigned)ex && positions[j][1]==(unsigned)ey)erased[j]=true;
    }
    linux_blit_rgb(x,y,w,h,pixels,sw,sh);
    assert(!memcmp(expected,canvas,sizeof expected));
    for(unsigned j=0;j<4;++j)assert(linux_edge_visible(j)!=erased[j]);
    memcpy(canvas,original,sizeof original);
    linux_image_blit_scaled(x,y,w,h,pixels,sw,sh);
    for (unsigned i = 0; i < W*H; ++i)
        assert((canvas[i] >> 24 == 254 ? surface_color(canvas[i]) : canvas[i]) == expected[i]);
    linux_image_detach(pixels);
    for(unsigned i=0;i<GUARD;++i)
        assert(panel[i]==0xa7a7a7a7 && panel[GUARD+W*(H+LINUX_STATUS_HEIGHT)+i]==0xa7a7a7a7);
    assert(!munmap(memory,length));
}

static void check_sparse_edge_row(void) {
    Display screen = {.width = W, .height = H + LINUX_STATUS_HEIGHT, .stride = W, .pixels = panel + GUARD};
    width = W;
    height = H;
    display = &screen;
    canvas = screen.pixels + W * LINUX_STATUS_HEIGHT;
    canvas_viewport(0, 0, 0, 0, W, H);
    begin_edges();
    memset(canvas, 0, sizeof expected);
    const unsigned positions[] = {117, 4, 61, 62};
    const uint64_t samples = UINT64_C(0x1111222233334444);
    for (unsigned i = 0; i < sizeof positions / sizeof *positions; ++i)
        linux_coverage(positions[i], 5, 0xbda179, samples);
    linux_coverage(61, 6, 0xbda179, samples);
    assert(edge_count == 5);

    // 以相同顏色覆蓋單一像素，必須移除舊反鋸齒資料並保留同圖塊的鄰點。
    rect(61, 5, 1, 1, canvas[5 * W + 61]);
    assert(!linux_edge_visible(2));
    assert(linux_edge_visible(0) && linux_edge_visible(1));
    assert(linux_edge_visible(3) && linux_edge_visible(4));
    rect(6, 5, 105, 2, 0);
    assert(linux_edge_visible(0) && linux_edge_visible(1));
    assert(!linux_edge_visible(3) && !linux_edge_visible(4));

    begin_edges();
    unsigned row = edge_row(5);
    assert(!linux_edge_at(117, row) && !linux_edge_at(4, row));
    linux_coverage(89, 5, 0xbda179, samples);
    assert(edge_count == 1 && linux_edge_visible(0));
    rect(80, 5, 16, 1, canvas[5 * W + 89]);
    assert(!linux_edge_visible(0));
}

static void check_scales(void) {
    random_state = 1440137;
    for(int w=1;w<=77;++w) for(int d=-1;d<=1;++d) {
        unsigned small=(unsigned)(2*w/3+d > 0 ? 2*w/3+d : 1);
        unsigned large=(unsigned)(4*w/3+d > 0 ? 4*w/3+d : 1);
        check(small,1,w,1,0,5,false);
        check(large,1,w,1,0,5,true);
    }
    for(int w=1;w<=64;++w) {
        check(2*w,1,w,1,0,5,false);
        check(w,1,2*w,1,-1,5,false);
        check(w,1,2*w,1,0,5,true);
        check(2*w,17,w,35,-3,0,true);
        check(w,81,2*w,39,-5,2,true);
    }
    for(unsigned i=0;i<800;++i) {
        int w=1+(int)pick(138), h=1+(int)pick(86);
        unsigned sw=i%6==0?(unsigned)w:1+pick(195);
        check(sw,1+pick(105),w,h,(int)pick(48)-16,(int)pick(19)-6,i%2==1);
    }
}

static void test_covers(void) {
    struct ImageClip parts[IMAGE_CLIPS], full={0,0,120,80};
    linux_image_occlusion(0,0,60,80);
    linux_image_add_occlusion(60,0,120,80);
    assert(!visible_image_clips(full,parts));
    linux_image_add_occlusion(1,1,10,20);
    assert(image_cover_count==2);
    linux_image_occlusion(0,0,0,0);
    assert(visible_image_clips(full,parts)==1 && image_area(parts[0])==9600);
    for (int i=0;i<6;i++) linux_image_add_occlusion(10*i,0,10*i+5,10*i+10);
    assert(image_cover_count==IMAGE_COVERS);
    unsigned n=visible_image_clips(full,parts);
    uint64_t area=0;
    for (unsigned i=0;i<n;i++) area+=image_area(parts[i]);
    assert(area==9600-5*(30+40+50+60));
    linux_image_occlusion(0,0,0,0);
}

int main(void) {
    test_covers();
    tile_columns=(W+EDGE_TILE-1)/EDGE_TILE;
    tile_slots=tile_columns*((H+LINUX_STATUS_HEIGHT+EDGE_TILE-1)/EDGE_TILE);
    tile_index=calloc(tile_slots,sizeof *tile_index);
    assert(tile_index);
    check_scales();
    apple_host = true;
    check_scales();
    check_sparse_edge_row();
    free(tile_index); free(edge_tiles); free(edges);
    puts("3164 組一般與 Apple 繪圖路徑的 RGB 縮放、多重遮擋、裁切與來源保護頁比對通過。");
}
