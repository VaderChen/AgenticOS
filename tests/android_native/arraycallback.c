// 同一個 long[] 以兩個參數傳入，回呼前後都應保留原來的陣列與借用位址。
#include <jni.h>
#include <stdlib.h>
#include <stdint.h>
#define CHECK(x) do { if (!(x) || (*env)->ExceptionCheck(env)) return (jint)(0xff990000u | __LINE__); } while (0)
#define READ(name, suffix, code, kind, expected) do { \
    jmethodID mid = (*env)->GetStaticMethodID(env, cls, name, "()[" code); \
    CHECK(mid); \
    jarray data = (*env)->CallStaticObjectMethodA(env, cls, mid, NULL); \
    CHECK(data && (*env)->GetArrayLength(env, data) == 1); \
    kind v = 0; \
    (*env)->Get##suffix##ArrayRegion(env, data, 0, 1, &v); \
    CHECK(v == (expected)); \
} while (0)

JNIEXPORT jint JNICALL Java_org_example_Direct_check(JNIEnv *env, jobject self, jlongArray a, jclass type) {
    jclass cls = (*env)->GetObjectClass(env, self);
    CHECK(cls && (*env)->IsSameObject(env,cls,type));
    jclass parent = (*env)->GetSuperclass(env, cls);
    CHECK(parent && (*env)->IsSameObject(env,parent,(*env)->FindClass(env,"android/app/Activity")));
    jclass object = (*env)->FindClass(env,"java/lang/Object");
    CHECK(object && !(*env)->GetSuperclass(env,object));
    CHECK((*env)->IsInstanceOf(env,self,parent) && (*env)->IsInstanceOf(env,NULL,cls));
    CHECK((*env)->IsAssignableFrom(env,cls,parent) && !(*env)->IsAssignableFrom(env,parent,cls));
    CHECK((*env)->IsInstanceOf(env,a,(*env)->FindClass(env,"[J")));
    CHECK(!(*env)->IsInstanceOf(env,a,(*env)->FindClass(env,"[I")));
    CHECK((*env)->IsInstanceOf(env,cls,(*env)->FindClass(env,"java/lang/Class")));
    CHECK((*env)->IsInstanceOf(env,a,object) && !(*env)->IsInstanceOf(env,a,cls));
    CHECK((*env)->IsSameObject(env,object,(*env)->GetSuperclass(env,(*env)->FindClass(env,"[J"))));
    // 配置在回呼結束後仍存活，確保拒絕原因是授權到期，而非實際釋放。
    uint8_t **root = calloc(1, sizeof(*root));
    CHECK(root);
    *root = malloc(1);
    CHECK(*root);
    **root = 37;
    jmethodID probe = (*env)->GetStaticMethodID(env, cls, "sample", "(JI)I");
    CHECK(probe);
    jvalue inputs[] = {{.j=(jlong)(uintptr_t)root}, {.i=LOAN_TEST}};
    CHECK((*env)->CallStaticIntMethodA(env, cls, probe, inputs) == 1);
    if (LOAN_TEST == 0) { free(*root); free(root); }
    jmethodID id = (*env)->GetMethodID(env, cls, "combine", "(IJ[J[JZ)[I");
    CHECK(id);
    jlong *buffer = (*env)->GetLongArrayElements(env, a, NULL);
    CHECK(buffer);
    buffer[0] = 0x76543210abcdef01LL;
    jvalue args[] = {{.i=7}, {.j=buffer[0]}, {.l=a}, {.l=a}, {.z=JNI_TRUE}};
    jintArray result = (*env)->CallObjectMethodA(env, self, id, args);
    CHECK(result && (*env)->GetArrayLength(env, result) == 3);
    CHECK(buffer[0] == 0x10203040fedcba98LL);
    (*env)->ReleaseLongArrayElements(env, a, buffer, 0);
    jint rgb[3] = {0};
    (*env)->GetIntArrayRegion(env, result, 0, 3, rgb);
    CHECK(rgb[0] == 7 && rgb[1] == -5 && rgb[2] == 12);
    jclass byteArray=(*env)->FindClass(env,"[B");
    jobjectArray outer=(*env)->NewObjectArray(env,2,byteArray,NULL);
    jbyteArray inner=(*env)->NewByteArray(env,1);
    CHECK(outer && inner);
    jbyte marker=42;
    (*env)->SetByteArrayRegion(env,inner,0,1,&marker);
    (*env)->SetObjectArrayElement(env,outer,0,inner);
    id=(*env)->GetStaticMethodID(env,cls,"nested","([[B)[[B");
    CHECK(id);
    jvalue nestedArgs[]={{.l=outer}};
    jobjectArray nested=(*env)->CallStaticObjectMethodA(env,cls,id,nestedArgs);
    CHECK(nested && (*env)->GetArrayLength(env,nested)==2);
    CHECK((*env)->IsSameObject(env,inner,(*env)->GetObjectArrayElement(env,nested,1)));
    jbyteArray first=(*env)->GetObjectArrayElement(env,nested,0);
    CHECK(first);
    (*env)->GetByteArrayRegion(env,first,0,1,&marker);
    CHECK(marker==-9);
    READ("bytes", Byte, "B", jbyte, -123);
    READ("chars", Char, "C", jchar, 0x8a9e);
    READ("shorts", Short, "S", jshort, -30123);
    READ("longs", Long, "J", jlong, -0x1070809012345678LL);
    READ("floats", Float, "F", jfloat, -4.25f);
    READ("doubles", Double, "D", jdouble, 0.125);
    id = (*env)->GetStaticMethodID(env, cls, "flags", "()[Z");
    CHECK(id);
    jbooleanArray flags = (*env)->CallStaticObjectMethodA(env, cls, id, NULL);
    CHECK(flags);
    jboolean bits[2] = {1, 0};
    (*env)->GetBooleanArrayRegion(env, flags, 0, 2, bits);
    CHECK(bits[0] == 0 && bits[1] == 1);
    id = (*env)->GetStaticMethodID(env, cls, "empty", "()[I");
    CHECK(id);
    jintArray empty = (*env)->CallStaticObjectMethodA(env, cls, id, NULL);
    CHECK(empty && (*env)->GetArrayLength(env, empty) == 0);
    id = (*env)->GetStaticMethodID(env, cls, "absent", "()[B");
    CHECK(id);
    CHECK(!(*env)->CallStaticObjectMethodA(env, cls, id, NULL));
    return 0xff000000u | (rgb[0] << 16) | (-rgb[1] << 8) | rgb[2];
}
