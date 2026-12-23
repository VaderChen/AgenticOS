// Android 13 Codec2 會把壓縮資料放在單列 BLOB，原始 gralloc 僅接受圖像格式。
// 沿用原模組的控制代碼、共享記憶體與鎖定實作，單列的 stride 以位元組回傳。
#include <hardware/gralloc.h>
#include <android/log.h>
#include <errno.h>
#include <string.h>
#include <dlfcn.h>
#include <stdatomic.h>
#include <sys/stat.h>

gralloc_module_t HAL_MODULE_INFO_SYM;
static gralloc_module_t *original;
static _Atomic(__typeof__(((alloc_device_t *)0)->alloc)) allocate;

static int alloc_buffer(alloc_device_t *dev, int w, int h, int format, int usage, buffer_handle_t *handle,
                        int *stride) {
    int blob = format == HAL_PIXEL_FORMAT_BLOB;
    if (format == HAL_PIXEL_FORMAT_YV12) {
        if (w < 32 || w > 8192 || w % 32 || h <= 0 || h % 2 || h > 8192)
            return -EINVAL;
        format = HAL_PIXEL_FORMAT_RGB_565;
    }
    if (blob) {
        if (w <= 0 || w > 268435456 || h != 1)
            return -EINVAL;
        w = (w + 3) / 4;
        format = HAL_PIXEL_FORMAT_RGBA_8888;
    }
    int result = atomic_load(&allocate)(dev, w, h, format, usage, handle, stride);
    if (!result && blob)
        *stride *= 4;
    if (result)
        __android_log_print(ANDROID_LOG_ERROR, "AOSAlloc", "format=%d w=%d h=%d result=%d", format, w, h,
                            result);
    return result;
}
static int lock_yuv(const gralloc_module_t *module, buffer_handle_t handle, int usage, int l, int t,
                    int w, int h, struct android_ycbcr *out) {
    if (!handle || handle->numFds < 1 || !out || l || t || w < 32 || w % 32 || h <= 0 || h % 2 ||
        w > 8192 || h > 8192)
        return -EINVAL;
    struct stat buf;
    size_t plane = (size_t)w * h;
    if (fstat(handle->data[0], &buf) || buf.st_size < (off_t)(plane * 3 / 2))
        return -EINVAL;
    void *base = NULL;
    int rc = original->lock(original, handle, usage, l, t, w, h, &base);
    if (rc)
        return rc;
    *out = (struct android_ycbcr){.y = base,
                                  .cr = (char *)base + plane,
                                  .cb = (char *)base + plane + plane / 4,
                                  .ystride = w,
                                  .cstride = w / 2,
                                  .chroma_step = 1};
    return 0;
}
static int open_module(const hw_module_t *module, const char *id, hw_device_t **device) {
    int result = original->common.methods->open(&original->common, id, device);
    if (!result && !strcmp(id, GRALLOC_HARDWARE_GPU0)) {
        alloc_device_t *dev = (alloc_device_t *)*device;
        atomic_store(&allocate, dev->alloc);
        dev->alloc = alloc_buffer;
    }
    return result;
}
static hw_module_methods_t methods = {.open = open_module};
__attribute__((constructor)) static void load(void) {
    void *handle = dlopen("/vendor/lib64/hw/gralloc.original.so", RTLD_NOW | RTLD_LOCAL);
    if (!handle)
        return;
    original = dlsym(handle, HAL_MODULE_INFO_SYM_AS_STR);
    if (!original)
        return;
    HAL_MODULE_INFO_SYM = *original;
    HAL_MODULE_INFO_SYM.common.methods = &methods;
    HAL_MODULE_INFO_SYM.common.module_api_version = GRALLOC_MODULE_API_VERSION_0_2;
    HAL_MODULE_INFO_SYM.lock_ycbcr = lock_yuv;
}
