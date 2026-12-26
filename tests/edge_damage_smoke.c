/* 連同 edge_damage_scene.c 建置。檢查實際提交與 framebuffer，包括軟體回退。 */
#undef NDEBUG
#include <assert.h>
#include <stdarg.h>
#include <sys/ioctl.h>
static int test_ioctl(int fd,unsigned long request,...);
#define ioctl test_ioctl
#define main qa_platform_main
#include "../linux/shell/platform.c"
#undef main
#undef ioctl
enum { W=44,H=50 };
void edge_scene_init(Display *);
void edge_scene_frame(int,bool,bool,int,bool);

static bool gpu=true, fail_gpu, tiles=true;
static unsigned calls, last_area;
static atomic_uint pans;
static uint32_t output[4*W*H];
static int test_ioctl(int fd,unsigned long request,...) {
    (void)fd;
    if(request==FBIOPAN_DISPLAY)atomic_fetch_add(&pans,1);
    return 0;
}
/* 靜態背景、無待處理的 KMS 翻頁，連結 linux/ui/theme.c 取得實際色彩。 */
bool wallpaper_video_owns_dma(void){return false;}
void wallpaper_video_fallback(void){}
bool graphics_supports_video_effects(void){return false;}
int display_kms_pending_fd(const struct DisplayKms *kms){(void)kms;return -1;}
void display_kms_close(struct DisplayKms *kms){(void)kms;}
const struct ChatWebDriver chat_web_driver={0};
void linux_share_cancel(void){}
void webview_desktop_ready(void){}
bool power_waiting(void){return false;}
bool screen_guard_active(void){return false;}
void linux_font_release_bitmaps(void){}
void linux_reset_input_modifiers(void){}
void vnc_share_close(void){}
void yourdesk_host_close(void){}
bool vnc_share_capturing(void){return false;}
bool yourdesk_host_capturing(void){return false;}
void vnc_share_presented(const struct DamageRegions *areas){(void)areas;}
void yourdesk_host_presented(const struct DamageRegions *areas){(void)areas;}
void notification_banner_clear(void){}
void browser_screen_changed(bool awake){(void)awake;}
void screen_idle_woke(uint64_t now){(void)now;}
void windows_cancel_move(void){}
bool files_drag_cancel(void){return false;}
void keyboard_drag_cancel(void){}
void desktop_design_cancel_press(void){}
bool shell_dock_drag_cancel(void){return false;}
bool linux_remote_pointer_drag(int x,int y,bool down){(void)x;(void)y;(void)down;return false;}
void shell_menu_close(void){}
void shell_settings_cancel_scroll(void){}
void color_meter_cancel(bool reopen){(void)reopen;}
bool screenshot_selecting(void){return false;}
bool screenshot_recording_capturing(void){return false;}
void screenshot_cancel(void){}
bool window_content_visible(enum WinId id){(void)id;return false;}
bool linux_window_motion(int x,int y,bool down,int w,int h){
    (void)x;(void)y;(void)down;(void)w;(void)h;return false;
}
void graphics_release_transfer(void){}
void graphics_scanout_release(void){assert(false);}
const char *graphics_device(void){return gpu?"test":NULL;}
bool graphics_supports_tiles(void){return tiles;}
bool graphics_supports_ui_panel(void){return false;}
bool graphics_supports_ui_panel_batch(void){return false;}
bool graphics_frame_ui_panel_batch(const struct FrameSpec *base,const struct Region *areas,unsigned count,
                                   const uint32_t *src,const uint32_t *layer,const struct LayerRow *rows) {
    (void)base;(void)areas;(void)count;(void)src;(void)layer;(void)rows;assert(false);return false;
}
bool graphics_frame_ui_panel(const struct FrameSpec *base,const uint32_t *src,const uint32_t *layer,const struct LayerRow *rows) {
    (void)base;(void)src;(void)layer;(void)rows;assert(false);return false;
}
bool graphics_supports_scanout(void){return false;}
bool graphics_supports_packed_output(void){return false;}
bool graphics_supports_color_filters(void){return false;}
bool graphics_supports_warmth(void){return false;}
uint32_t display_output_colors(void){return 0;}
bool graphics_dma_active(void){return false;}
void webview_fallback_dma(void){assert(false);}
struct GraphicsTransfer graphics_transfer_totals(void){return (struct GraphicsTransfer){0};}
int graphics_scanout_allocate(unsigned slot,unsigned width,unsigned height,struct GraphicsScanout *image){
    (void)slot;(void)width;(void)height;(void)image;assert(false);return -1;
}
bool graphics_scanout_tile(unsigned slot,const struct FrameSpec *f,const uint32_t *source,
                           const uint32_t *layer,const struct LayerRow *rows,GraphicsEdgeWriter edges){
    (void)slot;(void)f;(void)source;(void)layer;(void)rows;(void)edges;assert(false);return false;
}
bool graphics_scanout_batch(unsigned slot,const struct FrameSpec *f,const struct Region *areas,unsigned count,
                            const uint32_t *source,const uint32_t *layer,const struct LayerRow *rows,GraphicsEdgeWriter edges){
    (void)slot;(void)f;(void)areas;(void)count;(void)source;(void)layer;(void)rows;(void)edges;assert(false);return false;
}
const uint32_t *graphics_frame_dma(const struct FrameSpec *f,const uint32_t *src,
                                   GraphicsEdgeWriter edges,bool *applied){
    (void)f;(void)src;(void)edges;(void)applied;assert(false);return NULL;
}
const uint32_t *graphics_scale_panel(const void *source,size_t stride,unsigned pixel_bytes,unsigned sw,unsigned sh,
                                     unsigned dw,unsigned dh,struct PixelFormat fmt){
    (void)source;(void)stride;(void)pixel_bytes;(void)sw;(void)sh;(void)dw;(void)dh;(void)fmt;assert(false);return NULL;
}
unsigned graphics_frame_batch(const struct FrameSpec *f, struct Region *areas, unsigned count,
                              const uint32_t *src, const uint32_t *layer,
                              const struct LayerRow *rows, const uint32_t *pixels[],
                              GraphicsEdgeWriter edges, bool applied[]) {
    (void)f;(void)areas;(void)count;(void)src;(void)layer;(void)rows;(void)pixels;
    (void)edges;(void)applied;
    return 0;
}
const uint32_t *graphics_frame(const struct FrameSpec *f,const uint32_t *src,const uint32_t *layer,
                              const struct LayerRow *rows,bool compact) {
    (void)src;(void)layer;(void)rows;assert(!compact);
    calls++;last_area=f->w*f->h;
    if(fail_gpu){fail_gpu=false;gpu=false;return NULL;}
    for(unsigned y=0;y<f->h;y++)for(unsigned x=0;x<f->w;x++)
        output[y*f->w+x]=0xff000000u|linux_display_pixel((x+f->x)/(f->dw/W),(y+f->y)/(f->dh/H));
    return output;
}
const uint32_t *graphics_frame_edges(const struct FrameSpec *f, const uint32_t *src,
                                     const uint32_t *layer, const struct LayerRow *rows,
                                     GraphicsEdgeWriter writer, bool *applied) {
    (void)writer;
    *applied = false;
    return graphics_frame(f, src, layer, rows, false);
}
static unsigned scale;
static bool reverse_edges;
static void frame(int shape,bool redraw,bool cursor,int fail,unsigned expected_pans,unsigned expected_area) {
    unsigned before=atomic_load(&pans);
    last_area=calls=0;
    edge_scene_frame(shape,redraw,cursor,fail,reverse_edges);
    wait_for_panel();
    assert(atomic_load(&pans)-before==expected_pans);
    if(expected_area)assert(calls==1 && last_area==expected_area);
    for (unsigned y=0;y<scale;y++) for (unsigned x=0;x<scale;x++) {
        uint32_t rgb=theme_resolve(INK);
        if(scale==2 && shape && !cursor) {
            if(shape<3)rgb+=((shape==1)==(y==0))?0x010101u:(uint32_t)-0x010101;
            else if(shape==4+(int)(2*y+x))rgb++;
        }
        uint32_t actual;
        memcpy(&actual,panel+(size_t)(scale*34+y)*fix.line_length+(scale*9+x)*4,4);
        assert(actual==(0xff000000u|rgb));
    }
}
int main(int argc,char **argv){
    assert(argc==2);scale=(unsigned)atoi(argv[1]);assert(scale==1 || scale==2);
    unsigned full=W*H*scale*scale;
    var.bits_per_pixel=32;var.xres=W*scale;var.yres=H*scale;
    var.red=(struct fb_bitfield){16,8,0};var.green=(struct fb_bitfield){8,8,0};
    var.blue=(struct fb_bitfield){0,8,0};var.transp=(struct fb_bitfield){24,8,0};
    fix.line_length=(var.xres+3)*4;
    panel=calloc(var.yres,fix.line_length);
    screen=(Display){.width=W,.stride=W,.height=H};
    assert(allocate_desktop_frame());
    map_x=calloc(var.xres,sizeof *map_x);map_y=calloc(var.yres,sizeof *map_y);
    for(unsigned x=0;x<var.xres;x++)map_x[x]=x/scale;
    for(unsigned y=0;y<var.yres;y++)map_y[y]=y/scale;
    edge_scene_init(&screen);
    unsigned changed=scale==2;
    frame(1,true,false,0,1,full);
    frame(1,true,false,0,0,0);
    frame(2,true,false,0,changed,4*changed);
    frame(0,true,false,0,changed,4*changed);
    tiles=false;frame(1,true,false,0,changed,4*changed);tiles=true;
    frame(1,false,true,0,changed,4*changed);
    frame(2,true,true,0,0,0);
    frame(2,false,false,0,changed,4*changed);
    frame(2,true,false,0,0,0);
    if(changed){
        fail_gpu=true;frame(1,true,false,0,1,4);
        gpu=true;frame(1,true,false,0,1,full);
        frame(1,true,false,0,0,0);
        frame(2,true,false,1,1,full);
        frame(1,true,false,2,1,full);
        frame(1,true,false,0,0,0);
        assert(linux_set_screen(false) && !linux_surface_edge_baseline() && !pending_edges.count);
        assert(linux_set_screen(true));
        frame(2,true,false,0,1,full);
    }
    frame(3,true,false,0,changed,4*changed);
    for(int q=0;q<4;q++) {
        frame(4+q,true,false,0,changed,4*changed);
        reverse_edges=true;
        frame(3,true,false,0,changed,4*changed);
        reverse_edges=false;
        frame(3,true,false,0,0,0);
    }
    assert(munmap(screen.pixels,desktop_frame_bytes()) == 0);
    printf("EDGE_DAMAGE_PASS scale=%u\n",scale);
}
