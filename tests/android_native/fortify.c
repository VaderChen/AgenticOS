// 實體目的陣列有足夠空間，但宣告容量只允許兩個位元組。助手必須拒絕並結束。
#include <jni.h>
#include <stddef.h>
extern char *checked_copy(char*,const char*,size_t) __asm__("__strcpy_chk");
JNIEXPORT jint JNICALL Java_org_example_Direct_pixel(JNIEnv *env, jclass type, jint a, jint b) {
    char dst[8];
    checked_copy(dst,"abc",2);
    return 0;
}
