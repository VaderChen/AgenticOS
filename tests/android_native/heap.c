// 回傳配置區塊內的非對齊位置。DEX 必須寫入藍色分量，再讀回整個像素。
#include <jni.h>
#include <stdint.h>
#include <stdlib.h>
JNIEXPORT jlong JNICALL Java_org_example_Direct_pixel(JNIEnv *env,jclass cls,jint red,jint green) {
    unsigned char *p=calloc(5,1);
    if (!p) return 0;
    p[2]=(unsigned char)green;
    p[3]=(unsigned char)red;
    p[4]=255;
    return (jlong)(uintptr_t)(p+1);
}
