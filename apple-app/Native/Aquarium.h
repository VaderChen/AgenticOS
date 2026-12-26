#pragma once
// 同一份場景在宿主 ARM64 直接寫回客體的 720p 圖層，Metal 合成仍沿用原有路徑。
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#define AQ_BORROWED
#include "../../linux/wallpaper/aquarium.inc"
#undef AQ_BORROWED

static bool render_aquarium(unsigned scene,uint64_t ms,bool initialize,
                            void *pixels,size_t bytes,void *depth,size_t depthBytes,
                            const unsigned char *rgb,size_t compressed,
                            const unsigned char *fish,size_t textureBytes) {
    if ((scene!=1 && scene!=2) || !pixels || bytes!=AQUA_SIZE*8 ||
        (uintptr_t)pixels%_Alignof(uint32_t)) return false;
    if (scene==2 && (!depth || depthBytes!=AQUA_SIZE*2 || (uintptr_t)depth%_Alignof(uint16_t) ||
        !rgb || !compressed || compressed>4*1024*1024 || !fish || textureBytes!=768*512*3 ||
        !disjoint(pixels,bytes,depth,depthBytes) || !disjoint(pixels,bytes,rgb,compressed) ||
        !disjoint(pixels,bytes,fish,textureBytes) || !disjoint(depth,depthBytes,rgb,compressed) ||
        !disjoint(depth,depthBytes,fish,textureBytes))) return false;
    tank.base=pixels;
    tank.image=tank.base+AQUA_SIZE;
    tank.depth=scene==2?depth:NULL;
    tank.type=initialize?0:scene;
    tank.frame=UINT64_MAX;
    reef_rgb=rgb;
    reef_rgb_end=scene==2?rgb+compressed:rgb;
    reef_fish=fish;
    bool rendered=aq_render(scene,ms)==tank.image;
    memset(&tank,0,sizeof tank);
    reef_rgb=reef_rgb_end=reef_fish=NULL;
    return rendered;
}
