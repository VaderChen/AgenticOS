// 在主機重現有填充的 ImageReader 及中途短寫的通道，不需啟動 Android。
#include <assert.h>
#include <errno.h>
#include <jni.h>
#include <stdio.h>
#include <string.h>
#include <sys/uio.h>
#include <unistd.h>

enum { WIDTH = 540, ROW = WIDTH * 4, STRIDE = ROW + 16, HEIGHT = 5 };
static unsigned char image[STRIDE * HEIGHT], pixels[ROW * HEIGHT], packet[12 + sizeof pixels];
static size_t used;
static int attempts;

static ssize_t partial(int fd, const struct iovec *parts, int count) {
    assert(fd == STDOUT_FILENO && count >= 1 && count <= 2);
    if (!attempts++) {
        errno = EINTR;
        return -1;
    }
    size_t n = 0, limit = attempts == 2 ? 7 : 97;
    for (int i = 0; i < count && n < limit; ++i) {
        size_t take = parts[i].iov_len < limit-n ? parts[i].iov_len : limit-n;
        assert(used + take <= sizeof packet);
        memcpy(packet + used, parts[i].iov_base, take);
        n += take;
        used += take;
    }
    return (ssize_t)n;
}
#define writev partial
#include "../../../../linux/waydroid/frames.c"
#undef writev

static void *address(JNIEnv *env, jobject buffer) {
    (void)env;
    return (void *)buffer;
}
static jlong capacity(JNIEnv *env, jobject buffer) {
    (void)env;
    return (void *)buffer == image ? sizeof image : sizeof pixels;
}

int main(void) {
    const struct JNINativeInterface_ api = {
        .GetDirectBufferAddress = address, .GetDirectBufferCapacity = capacity
    };
    JNIEnv env = &api;
#define sync_image(first) Java_os_agentic_waydroid_Window_syncDirect(\
    &env, NULL, (jobject)image, STRIDE, WIDTH, HEIGHT, (jobject)pixels, first)
#define write_rows(rows) Java_os_agentic_waydroid_Window_writeRows(\
    &env, NULL, (jobject)pixels, WIDTH, HEIGHT, rows)
    memset(image, 83, sizeof image);
    assert(sync_image(1) == HEIGHT);
    assert(write_rows(HEIGHT) && used == sizeof packet);
    image[ROW] = 21;
    assert(sync_image(0) == 0);
    image[STRIDE+83] = image[STRIDE*3+ROW-1] = 42;
    int rows = sync_image(0);
    assert(rows == (1 << 16) + 3 && sync_image(0) == 0);
    used = attempts = 0;
    assert(!write_rows(0) && !write_rows((3 << 16) + 3) && !write_rows(-1));
    assert(write_rows(rows) && used == 12 + 3 * ROW);
    const unsigned char header[] = {'A','O','S','R',0,0,0,1,0,0,0,3};
    assert(!memcmp(header,packet,12));
    for (int i=0; i<3; i++) assert(!memcmp(image+(i+1)*STRIDE,packet+12+i*ROW,ROW));
    puts("視窗首幀、略過重複、列尾、跨列、標頭、短寫與中斷重試通過");
}
