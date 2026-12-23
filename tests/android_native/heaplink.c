// 直接回傳資料結構，色彩位元組存放在另一個配置區塊。
#include <jni.h>
#include <stdint.h>
#include <stdlib.h>
JNIEXPORT jlong JNICALL Java_org_example_Direct_pixel(JNIEnv *env,jclass cls,jint red,jint green) {
    uint32_t **root=calloc(1,sizeof(*root));
    if(!root) return 0;
    *root=calloc(1,sizeof(**root));
    if(!*root) return 0;
    **root=0xff00000cU | ((uint32_t)red<<16) | ((uint32_t)green<<8);
    return (jlong)(uintptr_t)root;
}
