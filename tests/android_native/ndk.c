// 檢查媒體鍵的指標層級、字串編碼與未被執行的公開函式匯入。
#include <jni.h>
#include <setjmp.h>
#include <signal.h>
static __attribute__((noinline)) void jump_back(sigjmp_buf target, int value) {
    siglongjmp(target,value);
}
static int check_jumps(void) {
    sigjmp_buf outer;
    jmp_buf inner;
    volatile int stage=0;
    int result=sigsetjmp(outer,1);
    if (!result) {
        int inner_result=setjmp(inner);
        if (!inner_result) { stage=1; longjmp(inner,0); }
        if (inner_result!=1 || stage!=1) return 7;
        stage=2;
        jump_back(outer,-45);
    }
    if (result!=-45 || stage!=2) return 8;
    int plain=_setjmp(inner);
    if (!plain) _longjmp(inner,123);
    return plain==123 ? 0 : 9;
}
#include <string.h>
#include <sys/random.h>
#include <errno.h>
#include <media/NdkMediaFormat.h>
#include <android/choreographer.h>
#include <android/trace.h>
#include <time.h>
#include <unistd.h>
JNIEXPORT jint JNICALL Java_org_example_Direct_pixel(JNIEnv *env,jclass type,jint a,jint b) {
    if (ATrace_isEnabled()) return 23;
    ATrace_beginSection("sample");
    ATrace_endSection();
    if (!tzname[0] || !tzname[1] || timezone < -86400L || timezone > 86400L ||
        daylight < 0) return 26;
    struct sigaction sa={0};
    stack_t alt={0};
    if(sigemptyset(&sa.sa_mask) || sigaction(SIGUSR1,NULL,&sa) || sa.sa_handler!=SIG_DFL ||
       sigaltstack(NULL,&alt) || alt.ss_flags!=SS_DISABLE ||
       sigaction(SIGUSR1,&sa,NULL)!=-1 || errno!=ENOTSUP) return 28;
    struct timespec before, after;
    if (nanosleep(&(struct timespec){-1,0},NULL)!=-1 || errno!=EINVAL ||
        nanosleep(&(struct timespec){0,1000000000},NULL)!=-1 || errno!=EINVAL) return 24;
    if (clock_gettime(CLOCK_MONOTONIC,&before) ||
        nanosleep(&(struct timespec){0,1000000},NULL) ||
        clock_gettime(CLOCK_MONOTONIC,&after) ||
        (after.tv_sec-before.tv_sec)*1000000000LL+after.tv_nsec-before.tv_nsec<1000000 ||
        usleep(1)) return 25;

    int status=check_jumps();
    if (status) return status;
    unsigned char bytes[257], other[32];
    if (getrandom(bytes,32,GRND_NONBLOCK)!=32 || getentropy(other,32) || !memcmp(bytes,other,32)) return 5;
    if (getrandom(bytes,1,0x1000)!=-1 || errno!=EINVAL || getentropy(bytes,257)!=-1 || errno!=EIO) return 6;
    if (a<0) return AChoreographer_getInstance()!=NULL;
    if (strcmp(AMEDIAFORMAT_KEY_WIDTH,"width") || strcmp(AMEDIAFORMAT_KEY_DURATION,"durationUs")) return 1;
    // 框架結束時清除助手快取，透過全域參照從 DEX 取回未配對的碼元。
    const jchar raw[] = {0xd800, 'x', 0xdc01};
    if ((*env)->PushLocalFrame(env,2)!=JNI_OK) return 10;
    jstring unpaired = (*env)->NewString(env,raw,3);
    jweak weak = (*env)->NewWeakGlobalRef(env,unpaired);
    jstring saved = (*env)->NewGlobalRef(env,unpaired);
    (*env)->PopLocalFrame(env,NULL);
    jobject promoted = (*env)->NewLocalRef(env,weak);
    if (!promoted || !(*env)->IsSameObject(env,promoted,saved)) return 27;
    (*env)->DeleteWeakGlobalRef(env,weak);
    (*env)->DeleteLocalRef(env,promoted);
    const jchar *restored=(*env)->GetStringChars(env,saved,NULL);
    if (!restored || (*env)->GetStringLength(env,saved)!=3 || memcmp(restored,raw,sizeof(raw))) return 11;
    (*env)->ReleaseStringChars(env,saved,restored);
    (*env)->DeleteGlobalRef(env,saved);
    const jchar units[] = {0, 0x8a9e, 0xd83d, 0xde00};
    const unsigned char text[] = {0xc0,0x80,0xe8,0xaa,0x9e,0xed,0xa0,0xbd,0xed,0xb8,0x80,0};
    jstring value = (*env)->NewStringUTF(env,(const char*)text);
    if (!value || (*env)->GetStringLength(env,value)!=4 || (*env)->GetStringUTFLength(env,value)!=11) return 2;
    const jchar *p = (*env)->GetStringChars(env,value,NULL);
    if (!p || memcmp(p,units,sizeof(units))) return 3;
    (*env)->ReleaseStringChars(env,value,p);
    jstring copy = (*env)->NewString(env,units,4);
    const char *utf = (*env)->GetStringUTFChars(env,copy,NULL);
    if (!utf || memcmp(utf,text,sizeof(text))) return 4;
    (*env)->ReleaseStringUTFChars(env,copy,utf);
    return 0xff000000u | ((unsigned)a<<16) | ((unsigned)b<<8) | (a+b);
}
