// 長整數陣列只匯出存活的客體配置，兩個位址可共用同一配置世代。
#include <jni.h>
#include <stdint.h>
#include <stdlib.h>
JNIEXPORT jlongArray JNICALL Java_org_example_Direct_pixel(JNIEnv *env,jclass cls,jint red,jint green) {
    unsigned char *p=calloc(5,1);
    if (!p) return NULL;
    p[2]=(unsigned char)green;
    p[3]=(unsigned char)red;
    p[4]=255;
    jlong data[4]={0,(jlong)(uintptr_t)p,(jlong)(uintptr_t)(p+1),-1};
    jlongArray result=(*env)->NewLongArray(env,4);
    if (result) (*env)->SetLongArrayRegion(env,result,0,4,data);
    return result;
}
