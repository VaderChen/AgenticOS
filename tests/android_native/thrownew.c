// 先改寫陣列，清除後再拋回相同例外。DEX 必須透過父型別捕捉。
#include <jni.h>
JNIEXPORT jint JNICALL Java_org_example_Direct_pixel(JNIEnv *env, jclass type, jbyteArray data) {
    jclass cls=(*env)->FindClass(env, "java/io/FileNotFoundException");
    if (!cls) return 1;
    // 由 Java 建構子產生的例外也可直接拋出。檢索時須保留參照身分。
    jmethodID init=(*env)->GetMethodID(env,cls,"<init>","(Ljava/lang/String;)V");
    if (!init) return 4;
    jvalue args[]={{.l=(*env)->NewStringUTF(env,"test")}};
    jthrowable created=(*env)->NewObjectA(env,cls,init,args);
    if (!created || (*env)->Throw(env,created)!=JNI_OK ||
            (*env)->ExceptionOccurred(env)!=created) return 5;
    (*env)->ExceptionClear(env);
    jbyte value=12;
    (*env)->SetByteArrayRegion(env, data, 0, 1, &value);
    if ((*env)->ThrowNew(env, cls, "找不到檔案") || !(*env)->ExceptionCheck(env)) return 2;
    jthrowable error=(*env)->ExceptionOccurred(env);
    (*env)->ExceptionClear(env);
    if (!error || (*env)->ExceptionCheck(env)) return 3;
    (*env)->Throw(env, error);
    return 0;
}
