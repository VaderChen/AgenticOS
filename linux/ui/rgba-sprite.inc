#include "rgba-sprite.h"

bool linux_draw_rgba_sprite(int x,int y,unsigned w,unsigned h,const uint8_t *pixels,
                            unsigned sw,unsigned sh,struct RgbaSprite **cache) {
    if (drawing_bar) return false;
    // 呼叫端在原圖內容更新或釋放時一併清除快取。
    struct RgbaSprite *image = *cache;
    if (!image || image->w != w || image->h != h || image->rgb != display->rgb) {
        image = rgba_sprite_pack(pixels,sw,sh,w,h,display->rgb);
        if (!image) return false;
        free(*cache);
        *cache = image;
    }
    x += tx;
    y += ty;
    int left = cw > 0 && cx > 0 ? cx : 0, top = cw > 0 && cy > 0 ? cy : 0;
    int right = cw > 0 && cx+cw < width ? cx+cw : width;
    int bottom = cw > 0 && cy+ch < height ? cy+ch : height;
    if (left >= right || top >= bottom) return true;
    if (x >= right || x+(int)w <= left || y >= bottom || y+(int)h <= top) return true;
    const uint32_t *next = image->data;
    unsigned stride = canvas_stride();
    for (int row=y; row<y+(int)h && row<bottom; row++) {
        unsigned count = *next++;
        while (count--) {
            uint32_t info = *next++;
            int start = x + (int)((info >> 16) & 255), end = start + (int)(info & 65535);
            const uint32_t *src = next;
            next += end-start;
            if (row < top || end <= left || start >= right) continue;
            if (start < left) { src += left-start; start = left; }
            if (end > right) end = right;
            if (edge_count) forget_edges(start,row,end,row+1);
            uint32_t *dst = canvas + (size_t)row*stride + start;
            if (!(info & SPRITE_BLEND)) {
                memcpy(dst,src,(size_t)(end-start)*sizeof *dst);
            } else {
                for (int i=0; i<end-start; i++)
                    dst[i] = blend_surface(dst[i],src[i]&0xffffffu,src[i]>>24);
            }
        }
    }
    return true;
}
