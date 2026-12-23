// 從 JNI 建立新陣列，寫入後回傳給 DEX 做像素驗證。
#include <jni.h>
JNIEXPORT jbyteArray JNICALL Java_org_example_Direct_pixel(JNIEnv *env,jclass type,jlong a,jint b,jlongArray src) {
    if (!type || (*env)->GetArrayLength(env,src)!=1) return NULL;
    if ((*env)->NewByteArray(env,-1) || !(*env)->ExceptionCheck(env)) return NULL;
    (*env)->ExceptionClear(env);
    jclass str=(*env)->FindClass(env,"java/lang/String");
    jstring s=(*env)->NewStringUTF(env,"first");
    jobjectArray names=(*env)->NewObjectArray(env,2,str,s);
    if (!names || (*env)->GetArrayLength(env,names)!=2 || !(*env)->IsSameObject(env,(*env)->GetObjectArrayElement(env,names,1),s)) return NULL;
    (*env)->SetObjectArrayElement(env,names,1,NULL);
    if ((*env)->GetObjectArrayElement(env,names,1)) return NULL;
    (*env)->SetObjectArrayElement(env,names,1,names);
    if (!(*env)->ExceptionCheck(env)) return NULL;
    (*env)->ExceptionClear(env);
    (*env)->SetObjectArrayElement(env,names,-1,s);
    if (!(*env)->ExceptionCheck(env)) return NULL;
    (*env)->ExceptionClear(env);
    (*env)->SetObjectArrayElement(env,names,1,s);
    if (!(*env)->IsSameObject(env,(*env)->GetObjectArrayElement(env,names,1),s)) return NULL;
    jintArray ints=(*env)->NewIntArray(env,2);
    jfloatArray floats=(*env)->NewFloatArray(env,1);
    if (!ints || !floats || (*env)->GetArrayLength(env,ints)!=2) return NULL;
    jfloat zero=-1;
    (*env)->GetFloatArrayRegion(env,floats,0,1,&zero);
    if (zero!=0) return NULL;
    // 分散的資源超過舊版的陣列數限制，保留最早的參照驗證索引穩定。
    jbyteArray first=(*env)->NewByteArray(env,1);
    jbyte marker=42, readback=0;
    if (!first) return NULL;
    (*env)->SetByteArrayRegion(env,first,0,1,&marker);
    for (int i=0;i<160;i++) {
        jbyteArray part=(*env)->NewByteArray(env,2);
        if (!part || (*env)->GetArrayLength(env,part)!=2) return NULL;
        (*env)->DeleteLocalRef(env,part);
    }
    (*env)->GetByteArrayRegion(env,first,0,1,&readback);
    if (readback!=marker || (*env)->ExceptionCheck(env)) return NULL;
    jbyteArray dst=(*env)->NewByteArray(env,1);
    if (!dst || (*env)->IsSameObject(env,dst,src)) return NULL;
    jlong *numbers=(*env)->GetLongArrayElements(env,src,NULL);
    if (!numbers || numbers[0]!=(jlong)0xdef09abc56781234ULL) return NULL;
    numbers[0]=((jlong)b<<32)|42;
    (*env)->ReleaseLongArrayElements(env,src,numbers,0);
    jlong result=0;
    (*env)->GetLongArrayRegion(env,src,0,1,&result);
    if (result!=(((jlong)b<<32)|42)) return NULL;
    jdoubleArray readings=(*env)->NewDoubleArray(env,1);
    jdouble input=-7.25, output=0;
    (*env)->SetDoubleArrayRegion(env,readings,0,1,&input);
    (*env)->GetDoubleArrayRegion(env,readings,0,1,&output);
    if (output!=input) return NULL;
    jbyte sum=(jbyte)a;
    (*env)->SetByteArrayRegion(env,dst,0,1,&sum);
    return dst;
}
