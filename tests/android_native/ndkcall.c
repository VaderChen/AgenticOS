// 缺少 NDK 行為時立即終止，不能把終止入口當作實作或回傳成功。
#include <jni.h>
#include <android/choreographer.h>
JNIEXPORT jint JNICALL Java_org_example_Direct_pixel(JNIEnv *env,jclass type,jint a,jint b) {
    return AChoreographer_getInstance()!=NULL;
}
