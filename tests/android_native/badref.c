// 不屬於本次參數的編號不得回傳給應用程式。
#include <jni.h>
JNIEXPORT jobject JNICALL Java_org_example_Direct_pixel(JNIEnv *env,jclass type,jbyteArray bytes,jobjectArray objects,jobject view,jobject activity) {
    return (jobject)0x47fff;
}
