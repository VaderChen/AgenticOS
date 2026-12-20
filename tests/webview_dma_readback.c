/* 從測試端接收 WPE 的原始 DMA-BUF，以桌面 Vulkan 合成器讀回同尺寸像素。 */
#define _GNU_SOURCE
#include "../linux/graphics/gpu.h"
#include "../linux/graphics/damage.h"
#include "../linux/graphics/pixels.h"
#include "../linux/webview/dma-frame.h"
#include <stdio.h>
#include <stdlib.h>

int main(int argc,char **argv) {
    struct Gpu *gpu = gpu_open_for_pci(false,argc > 1 ? argv[1] : NULL);
    if (!gpu || !gpu_dma_supported(gpu)) return 2;
    fprintf(stderr,"DMA 驗證裝置 %s\n",gpu_name(gpu));
    unsigned count = 0;
    uint32_t *input = NULL, *out = NULL;
    for (;;) {
        struct DmaFrame image;
        int fd = -1;
        ssize_t bytes = dma_recv_fd(0,&image,sizeof image,0,&fd);
        if (!bytes) break;
        if (bytes != sizeof image || fd < 0 || !dma_frame_valid(&image)) return 3;
        unsigned w = image.width, h = image.height;
        uint32_t status = gpu_import_dma(gpu,&image,fd);
        close(fd);
        if (status != GFX_OK) return 4;
        if (count != w*h) {
            count = w*h;
            free(input);
            free(out);
            input = malloc(count*sizeof *input);
            out = malloc(count*sizeof *out);
            if (!input || !out) return 5;
            for (unsigned i=0;i<count;i++) input[i] = GFX_LAYER_TAG+i;
        }
        struct FrameSpec f = {.sw=w,.sh=h,.dw=w,.dh=h,.format={264,136,8,0},
                              .layer_pixels=count,.layer_rgba=GFX_EXACT_SOURCE,.w=w,.h=h};
        struct Region tile = {0,0,w,h};
        if (gpu_compose_dma(gpu,&f,&tile,input,out,0) != GFX_OK) return 6;
        if (fwrite(out,sizeof *out,count,stdout) != count || fflush(stdout)) return 7;
    }
    free(input);
    free(out);
    gpu_close(gpu);
    return 0;
}
