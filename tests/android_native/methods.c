// 用相同入口查詢 DEX、SDK 的方法及父類別，並驗證失敗查詢可被捕捉。
#include <jni.h>
#include <stdarg.h>
static int max_int(JNIEnv *env, jclass type, jmethodID id, ...) {
    va_list args;
    va_start(args, id);
    int result = (*env)->CallStaticIntMethodV(env, type, id, args);
    va_end(args);
    return result;
}
static int nan_float(JNIEnv *env, jclass type, jmethodID id, ...) {
    va_list args;
    va_start(args, id);
    int result = (*env)->CallStaticBooleanMethodV(env, type, id, args);
    va_end(args);
    return result;
}
JNIEXPORT jint JNICALL Java_org_example_Direct_pixel(JNIEnv *env, jclass type, jint a, jint b) {
    if (a==31) return a+b;
    // 先讓 Java 解析失敗，再取出、清除、重拋同一個例外，繼續在同一條通道上呼叫。
    jclass integer=(*env)->FindClass(env,"java/lang/Integer");
    jmethodID parse=integer ? (*env)->GetStaticMethodID(env,integer,"parseInt","(Ljava/lang/String;)I") : 0;
    if (!parse) return 54;
    jvalue param={.l=(*env)->NewStringUTF(env,"bad")};
    (*env)->CallStaticIntMethodA(env,integer,parse,&param);
    jthrowable error=(*env)->ExceptionOccurred(env);
    if (!error || !(*env)->ExceptionCheck(env)) return 55;
    (*env)->ExceptionClear(env);
    if ((*env)->Throw(env,error) || (*env)->ExceptionOccurred(env)!=error) return 56;
    (*env)->ExceptionClear(env);
    param.l=(*env)->NewStringUTF(env,"123");
    if ((*env)->CallStaticIntMethodA(env,integer,parse,&param)!=123 || (*env)->ExceptionCheck(env)) return 57;
    jmethodID pixel = (*env)->GetStaticMethodID(env,type,"pixel","(II)I");
    if (!pixel || (*env)->GetStaticMethodID(env,type,"pixel","(II)I")!=pixel) return 1;
    if (!(*env)->GetMethodID(env,type,"<init>","()V") ||
        !(*env)->GetMethodID(env,type,"setContentView","(Landroid/view/View;)V")) return 2;
    // 只交出中間四個位元組。兩端的哨兵值不可被 Java 或回寫程序改動。
    unsigned char raw[6]={17,0,0,0,0,23};
    jclass arrays=(*env)->FindClass(env,"java/util/Arrays");
    jmethodID hash=(*env)->GetStaticMethodID(env,arrays,"hashCode","([B)I");
    jmethodID fill=(*env)->GetStaticMethodID(env,arrays,"fill","([BB)V");
    jbyteArray data=(*env)->NewByteArray(env,2);
    jbyte seed[2]={3,5},seen[2]={0,0};
    if (!hash || !fill || !data) return 51;
    (*env)->SetByteArrayRegion(env,data,0,2,seed);
    jvalue pair[2]={{.l=data},{.b=9}};
    if ((*env)->CallStaticIntMethodA(env,arrays,hash,pair)!=1059) return 52;
    (*env)->CallStaticVoidMethodA(env,arrays,fill,pair);
    (*env)->GetByteArrayRegion(env,data,0,2,seen);
    if ((*env)->ExceptionCheck(env)||seen[0]!=9||seen[1]!=9) return 53;
    jobject direct=(*env)->NewDirectByteBuffer(env,raw+1,4);
    if (!direct || (*env)->GetDirectBufferAddress(env,direct)!=raw+1 ||
           (*env)->GetDirectBufferCapacity(env,direct)!=4) return 31;
    jclass buffer=(*env)->FindClass(env,"java/nio/ByteBuffer");
    jmethodID put=(*env)->GetMethodID(env,buffer,"putInt","(II)Ljava/nio/ByteBuffer;");
    jmethodID get=(*env)->GetMethodID(env,buffer,"getInt","(I)I");
    jvalue params[2]={{.i=0},{.i=0x7030405}};
    if (!put || !get || !(*env)->CallObjectMethodA(env,direct,put,params)) return 32;
    if (raw[0]!=17 || raw[1]!=7 || raw[4]!=5 || raw[5]!=23) return 33;
    jmethodID nested=(*env)->GetStaticMethodID(env,type,"roundTrip","(II)I");
    jvalue nested_args[2]={{.i=31},{.i=9}};
    if (!nested || (*env)->CallStaticIntMethodA(env,type,nested,nested_args)!=40) return 35;
    if ((*env)->GetDirectBufferAddress(env,direct)!=raw+1) return 36;
    raw[2]=9;
    if ((*env)->CallIntMethodA(env,direct,get,params)!=0x7090405) return 34;
    jmethodID readonly=(*env)->GetMethodID(env,buffer,"asReadOnlyBuffer","()Ljava/nio/ByteBuffer;");
    jobject view=readonly ? (*env)->CallObjectMethodA(env,direct,readonly,0) : 0;
    if (!view || (*env)->GetDirectBufferCapacity(env,view)!=4) return 37;
    const unsigned char *bytes=(*env)->GetDirectBufferAddress(env,view);
    if (!bytes || bytes[0]!=7 || bytes[1]!=9 || bytes[3]!=5) return 38;
    jclass str = (*env)->FindClass(env,"java/lang/String");
    if (!str || !(*env)->GetMethodID(env,str,"length","()I") ||
        !(*env)->GetStaticMethodID(env,str,"valueOf","(I)Ljava/lang/String;")) return 3;
    const jchar words[] = {0x4e2d,0,0xd83d,0xde00};
    jstring unicode=(*env)->NewString(env,words,4);
    jmethodID length=(*env)->GetMethodID(env,str,"length","()I");
    if (!unicode || (*env)->CallIntMethodA(env,unicode,length,0)!=4) return 23;
    jmethodID equals=(*env)->GetMethodID(env,str,"equals","(Ljava/lang/Object;)Z");
    jvalue other={.l=(*env)->NewString(env,words,4)};
    if (!other.l || !(*env)->CallBooleanMethodA(env,unicode,equals,&other)) return 24;
    jmethodID decimal=(*env)->GetStaticMethodID(env,str,"valueOf","(I)Ljava/lang/String;");
    jvalue number = {.i=-730};
    jstring result=(jstring)(*env)->CallStaticObjectMethodA(env,str,decimal,&number);
    if (!result || (*env)->GetStringLength(env,result)!=4 || (*env)->GetStringUTFLength(env,result)!=4) return 17;
    jstring kept=(jstring)(*env)->NewGlobalRef(env,result);
    const jchar *units=(*env)->GetStringChars(env,kept,0);
    const char *utf=(*env)->GetStringUTFChars(env,kept,0);
    if (!units || !utf || units[0]!='-' || units[2]!='3' || utf[1]!='7' || utf[3]!='0' || utf[4]) return 18;
    (*env)->ReleaseStringChars(env,kept,units);
    (*env)->ReleaseStringUTFChars(env,kept,utf);
    (*env)->DeleteGlobalRef(env,kept);
    if ((*env)->GetMethodID(env,type,"pixel","(II)I") || !(*env)->ExceptionCheck(env)) return 4;
    (*env)->ExceptionClear(env);
    if ((*env)->GetStaticMethodID(env,str,"length","()I") || !(*env)->ExceptionOccurred(env)) return 5;
    (*env)->ExceptionClear(env);
    if ((*env)->GetMethodID(env,str,"length","()J") || !(*env)->ExceptionCheck(env)) return 6;
    (*env)->ExceptionClear(env);
    if ((*env)->GetMethodID(env,type,"<clinit>","()V") || !(*env)->ExceptionCheck(env)) return 7;
    (*env)->ExceptionClear(env);
    jclass version = (*env)->FindClass(env,"android/os/Build$VERSION");
    jfieldID release = (*env)->GetStaticFieldID(env,version,"RELEASE","Ljava/lang/String;");
    jstring system = (jstring)(*env)->GetStaticObjectField(env,version,release);
    if (!system || (*env)->GetStringLength(env,system)!=1) return 19;
    const jchar *platform = (*env)->GetStringChars(env,system,0);
    if (!platform || *platform!='9') return 20;
    (*env)->ReleaseStringChars(env,system,platform);
    jfieldID sdk = (*env)->GetStaticFieldID(env,version,"SDK_INT","I");
    if (!sdk || (*env)->GetStaticIntField(env,version,sdk)!=28) return 8;
    if ((*env)->GetFieldID(env,version,"SDK_INT","I") || !(*env)->ExceptionCheck(env)) return 9;
    (*env)->ExceptionClear(env);
    if ((*env)->GetStaticLongField(env,version,sdk) || !(*env)->ExceptionCheck(env)) return 10;
    (*env)->ExceptionClear(env);
    if (!(*env)->FindClass(env,"[B") || !(*env)->FindClass(env,"[[Ljava/lang/String;")) return 15;
    if ((*env)->FindClass(env,"[V") || !(*env)->ExceptionCheck(env)) return 16;
    (*env)->ExceptionClear(env);
    jclass tz=(*env)->FindClass(env,"java/util/TimeZone");
    jmethodID names=(*env)->GetStaticMethodID(env,tz,"getAvailableIDs","()[Ljava/lang/String;");
    jobjectArray zones=(jobjectArray)(*env)->CallStaticObjectMethodA(env,tz,names,0);
    if (!zones || (*env)->GetArrayLength(env,zones)<200) return 21;
    jstring first=(jstring)(*env)->GetObjectArrayElement(env,zones,0);
    if (!first || !(*env)->GetStringLength(env,first) || (*env)->GetObjectArrayElement(env,zones,-1) ||
        !(*env)->ExceptionCheck(env)) return 22;
    (*env)->ExceptionClear(env);
    jclass math = (*env)->FindClass(env,"java/lang/Math");
    jmethodID max = (*env)->GetStaticMethodID(env,math,"max","(II)I");
    if (!max || max_int(env,math,max,-a,b) != b || max_int(env,math,max,a,b) != a) return 11;
    jclass floats = (*env)->FindClass(env,"java/lang/Float");
    jmethodID nan = (*env)->GetStaticMethodID(env,floats,"isNaN","(F)Z");
    if (!nan || !nan_float(env,floats,nan,__builtin_nanf("")) || nan_float(env,floats,nan,2.5f)) return 12;
    jmethodID min = (*env)->GetStaticMethodID(env,math,"min","(JJ)J");
    jvalue numbers[] = {{.j = -0x102030405LL}, {.j = 17}};
    if (!min || (*env)->CallStaticLongMethodA(env,math,min,numbers) != numbers[0].j) return 13;
    if ((*env)->CallStaticIntMethodA(env,math,min,numbers) || !(*env)->ExceptionCheck(env)) return 14;
    (*env)->ExceptionClear(env);
    return 0xff000000u | ((unsigned)a<<16) | ((unsigned)b<<8) | (a+b);
}
