// 未支援的 JNI 入口須回報完整名稱，不能因函式表為空而崩潰。
#include <jni.h>
JNIEXPORT jint JNICALL Java_org_example_Direct_pixel(JNIEnv *env, jclass type, jint a, jint b) {
    return (*env)->MonitorEnter(env,type);
}
