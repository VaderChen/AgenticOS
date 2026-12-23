// 23 個整數類引數及 9 個浮點數，在 ARM64 和 x64 上均須使用堆疊。
#include <jni.h>
JNIEXPORT jint JNICALL Java_org_example_Direct_pixel(JNIEnv *env, jclass type,
        jint a, jint b, jboolean c, jboolean d, jint e, jint f, jboolean g,
        jfloat f1, jfloat f2, jfloat f3, jfloat f4, jfloat f5, jfloat f6,
        jfloat f7, jfloat f8, jfloat f9,
        jint v17, jint v18, jint v19, jint v20, jint v21, jint v22, jint v23, jint v24,
        jint v25, jint v26, jint v27, jint v28, jint v29, jint v30, jint v31, jint v32) {
    if (!env || !type || a!=7 || b!=5 || !c || d || e!=10 || f!=11 || !g) return 1;
    if (f1!=1 || f2!=2 || f3!=3 || f4!=4 || f5!=5 || f6!=6 || f7!=7 || f8!=8 || f9!=9) return 2;
    if (v17!=17 || v18!=18 || v19!=19 || v20!=20 || v21!=21 || v22!=22 || v23!=23 || v24!=24) return 3;
    if (v25!=25 || v26!=26 || v27!=27 || v28!=28 || v29!=29 || v30!=30 || v31!=31 || v32!=32) return 4;
    return 0xff000000u | ((unsigned)a<<16) | ((unsigned)b<<8) | (a+b);
}
