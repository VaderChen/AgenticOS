#ifndef AGENTICOS_FB_PRESENT_H
#define AGENTICOS_FB_PRESENT_H

#include <stdint.h>
#include <sys/ioctl.h>

/* pixels 指向已映射的 Venus 記憶體，格式為 XRGB8888。先等待繪圖佇列完成。
 * 呼叫返回後可重用記憶體。若顯示緩衝區皆在使用，回報 EAGAIN。 */
struct agenticos_fb_present {
    uint64_t pixels;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t reserved;
};

#define AGENTICOS_FBIO_PRESENT _IOW('F', 0xe0, struct agenticos_fb_present)
/* 依序提交每張畫格。佇列已滿時等待顯示器回收緩衝區。 */
#define AGENTICOS_FBIO_PRESENT_FIFO _IOW('F', 0xe1, struct agenticos_fb_present)

#endif
