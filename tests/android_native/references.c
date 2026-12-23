// 驗證 [B 的連續儲存、負數、區段和 Object[] 元素參照往返。
#include <jni.h>
JNIEXPORT jobject JNICALL Java_org_example_Direct_pixel(JNIEnv *env,jclass type,jbyteArray bytes,jobjectArray objects,jobject view,jobject activity) {
    if ((*env)->GetArrayLength(env,bytes)!=1 || (*env)->GetArrayLength(env,objects)!=1) return 0;
    jfieldID field=(*env)->GetFieldID(env,type,"view","Landroid/view/View;");
    if (!field || !(*env)->IsSameObject(env,(*env)->GetObjectField(env,activity,field),view)) return 0;
    jfieldID number=(*env)->GetFieldID(env,type,"writeNumber","I");
    jfieldID values=(*env)->GetFieldID(env,type,"writeValues","[F");
    if (!number || !values) return 0;
    (*env)->SetIntField(env,activity,number,-237);
    (*env)->SetLongField(env,activity,number,0);
    if (!(*env)->ExceptionCheck(env)) return 0;
    (*env)->ExceptionClear(env);
    // 同一次原生呼叫反覆讀取，驗證大批欄位請求仍逐筆核對接收者與數值。
    for (int i=0; i<8200; ++i) {
        if ((*env)->GetIntField(env,activity,number)!=-237) return 0;
    }
    jfloatArray numbers=(*env)->NewFloatArray(env,2);
    jfloat pair[]={0.5f,-0.75f}, readback[2]={0};
    (*env)->SetFloatArrayRegion(env,numbers,0,2,pair);
    (*env)->SetObjectField(env,activity,values,numbers);
    (*env)->SetObjectField(env,activity,values,bytes);
    if (!(*env)->ExceptionCheck(env)) return 0;
    (*env)->ExceptionClear(env);
    jfloatArray result=(jfloatArray)(*env)->GetObjectField(env,activity,values);
    if (!numbers || !(*env)->IsSameObject(env,numbers,result)) return 0;
    (*env)->GetFloatArrayRegion(env,result,0,2,readback);
    if (readback[0]!=pair[0] || readback[1]!=pair[1]) return 0;
    jfieldID text=(*env)->GetFieldID(env,type,"wireText","Ljava/lang/String;");
    jstring label=(jstring)(*env)->GetObjectField(env,activity,text);
    if (!label || (*env)->GetStringLength(env,label)!=5) return 0;
    jfieldID original=(*env)->GetFieldID(env,type,"wireBytes","[B");
    jfieldID other=(*env)->GetFieldID(env,type,"wireCopy","[B");
    jbyteArray copy=(jbyteArray)(*env)->GetObjectField(env,activity,other);
    if (!(*env)->IsSameObject(env,bytes,(*env)->GetObjectField(env,activity,original)) ||
        (*env)->IsSameObject(env,bytes,copy) || (*env)->GetArrayLength(env,copy)!=1) return 0;
    jbyte answer=12;
    (*env)->SetByteArrayRegion(env,copy,0,1,&answer);
    jbyte negative=-79;
    (*env)->SetByteArrayRegion(env,bytes,0,1,&negative);
    jbyte *raw=(*env)->GetByteArrayElements(env,bytes,0);
    if (!raw || *raw!=negative) return 0;
    *raw=12;
    (*env)->ReleaseByteArrayElements(env,bytes,raw,0);
    (*env)->GetByteArrayRegion(env,bytes,0,1,&negative);
    if (negative!=12 || (*env)->GetObjectArrayElement(env,objects,-1) || !(*env)->ExceptionCheck(env)) return 0;
    jthrowable error=(*env)->ExceptionOccurred(env);
    (*env)->ExceptionClear(env);
    if (!error || (*env)->Throw(env,error)!=JNI_OK || !(*env)->ExceptionCheck(env)) return 0;
    (*env)->ExceptionClear(env);
    jclass cls=(*env)->GetObjectClass(env,view);
    if (!cls || !(*env)->IsSameObject(env,cls,(*env)->FindClass(env,"android/view/View"))) return 0;
    jobject kept=(*env)->NewGlobalRef(env,view);
    jobject actual=(*env)->GetObjectArrayElement(env,objects,0);
    if (!kept || !(*env)->IsSameObject(env,kept,actual)) return 0;
    (*env)->DeleteGlobalRef(env,kept);
    // 本套件的實體建構子由父程序查驗，助手只收到物件識別碼。
    jmethodID ctor=(*env)->GetMethodID(env,type,"<init>","()V");
    if (!ctor) return 0;
    if ((*env)->EnsureLocalCapacity(env,8)!=JNI_OK || (*env)->PushLocalFrame(env,4)!=JNI_OK) return 0;
    jstring outer=(*env)->NewStringUTF(env,"retained");
    if ((*env)->PushLocalFrame(env,2)!=JNI_OK) return 0;
    jobject created=(*env)->NewObjectA(env,type,ctor,0);
    created=(*env)->PopLocalFrame(env,created);
    if ((*env)->GetStringLength(env,outer)!=8) return 0;
    created=(*env)->PopLocalFrame(env,created);
    if (!created || (*env)->IsSameObject(env,created,view) ||
        !(*env)->IsSameObject(env,(*env)->GetObjectClass(env,created),type)) return 0;
    jmethodID equal=(*env)->GetMethodID(env,type,"equals","(Ljava/lang/Object;)Z");
    if (!equal) return 0;
    jvalue arg = {.l=created};
    if (!(*env)->CallBooleanMethodA(env,created,equal,&arg)) return 0;
    arg.l=view;
    if ((*env)->CallBooleanMethodA(env,created,equal,&arg)) return 0;
    return actual;
}
