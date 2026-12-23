#include <jni.h>
#include <arpa/inet.h>
#include <errno.h>
#include <sys/uio.h>
#include <sys/mman.h>
#include <stdlib.h>
#include <unistd.h>
#include "../../apple-app/Native/FrameSync.h"

// Android ImageReader 的列尾可能有空隙，沿用 Mac 合成器的精確比對。
JNIEXPORT jint JNICALL Java_os_agentic_waydroid_Window_syncDirect(
        JNIEnv *env, jclass cls, jobject image, jint stride, jint width, jint height,
        jobject pixels, jboolean first) {
    (void)cls;
    if (width < 1 || width > 2160 || height < 1 || height > 2160 || stride < width * 4)
        return -1;
    const uint8_t *src = (*env)->GetDirectBufferAddress(env, image);
    size_t bytes = (size_t)width * 4;
    if (!src || (*env)->GetDirectBufferCapacity(env, image) < (jlong)stride * (height-1) + width * 4 ||
        (*env)->GetDirectBufferCapacity(env, pixels) != width * height * 4)
        return -1;
    uint8_t *dst = (*env)->GetDirectBufferAddress(env, pixels);
    if (!dst) return -1;
    int top = height, end = 0;
    for (int y = 0; y < height; ++y) {
        uint8_t *to = dst + bytes * y;
        const uint8_t *from = src + (size_t)stride * y;
        if (first) memcpy(to, from, bytes);
        else if (!aos_sync_pixel_row(to, from, bytes)) continue;
        if (top == height) top = y;
        end = y + 1;
    }
    return end ? (top << 16) | (end - top) : 0;
}

#define SLOT_BYTES (8u << 20)
#define PIXEL_OFFSET 64
// 只由單一視窗寫入執行緒使用。主機歸還前不可覆寫，忙碌時沿用序列埠。
static int share_rows(const void *pixels, size_t len) {
    static void *slot;
    if (len < 65536 || len > SLOT_BYTES - PIXEL_OFFSET) return 0;
    if (!slot) {
        const char *fd = getenv("AOS_FRAME_FD");
        slot = fd && !strcmp(fd, "8") ?
            mmap(NULL, SLOT_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, 8, 0) : MAP_FAILED;
    }
    if (slot == MAP_FAILED || __atomic_load_n((uint32_t *)slot, __ATOMIC_ACQUIRE)) return 0;
    memcpy((uint8_t *)slot + PIXEL_OFFSET, pixels, len);
    __atomic_store_n((uint32_t *)slot, (uint32_t)len, __ATOMIC_RELEASE);
    return 1;
}

// AOSM 只送列範圍，AOSR 另外附上像素。兩者使用同一個有序通道。
// 虛擬序列埠可在標頭中途或列中途短寫，送完前不能插入其他封包。
JNIEXPORT jboolean JNICALL Java_os_agentic_waydroid_Window_writeRows(
        JNIEnv *env, jclass cls, jobject pixels, jint width, jint height, jint rows) {
    (void)cls;
    uint32_t top = (uint32_t)rows >> 16, count = rows & 0xffff;
    if (width < 1 || width > 2160 || height < 1 || height > 2160 ||
        !count || top + count > (uint32_t)height ||
        (*env)->GetDirectBufferCapacity(env, pixels) != width * height * 4)
        return JNI_FALSE;
    uint8_t *src = (*env)->GetDirectBufferAddress(env, pixels);
    if (!src) return JNI_FALSE;
    uint32_t header[] = { htonl(0x414f5352), htonl(top), htonl(count) };
    size_t stride = (size_t)width * 4;
    struct iovec parts[] = {{header, sizeof(header)}, {src + top * stride, count * stride}};
    if (share_rows(parts[1].iov_base, parts[1].iov_len)) {
        header[0] = htonl(0x414f534d);
        parts[1].iov_len = 0;
    }
    for (int i = 0; i < 2;) {
        ssize_t n = writev(STDOUT_FILENO, parts + i, 2 - i);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return JNI_FALSE;
        size_t done = (size_t)n;
        while (i < 2 && done >= parts[i].iov_len) done -= parts[i++].iov_len;
        if (i < 2 && done) {
            parts[i].iov_base = (uint8_t *)parts[i].iov_base + done;
            parts[i].iov_len -= done;
        }
    }
    return JNI_TRUE;
}
