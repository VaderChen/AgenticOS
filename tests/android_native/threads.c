// 以相同的 Android NDK 標頭編譯 arm64-v8a 與 x86_64。只依賴 APK 端的 pthread API。
#include <pthread.h>
#include <errno.h>
#include <time.h>
#include <semaphore.h>
#include <signal.h>
#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <stdint.h>
#include <jni.h>

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static pthread_rwlock_t data = PTHREAD_RWLOCK_INITIALIZER;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static pthread_key_t key;
static unsigned state, sum, runs, cleaned;
static pthread_t parent;
static sem_t done;
static int gate;
static void *wait_bit(void *arg) {
    struct timespec end;
    if (clock_gettime(CLOCK_MONOTONIC,&end)) return NULL;
    end.tv_sec += 2;
    if (sem_post(&done)) return NULL;
    return syscall(SYS_futex,&gate,FUTEX_WAIT_BITSET_PRIVATE,0,&end,NULL,4)==0 ? arg : NULL;
}
static __thread volatile unsigned initial = 13;
static __thread volatile unsigned zero;
static void increment(void *p) { ++*(int *)p; }
static void *tls_check(void *arg) {
    int policy = -1, count = 0;
    struct sched_param sched = {0};
    if (pthread_getschedparam(pthread_self(), &policy, &sched) || policy!=SCHED_OTHER ||
        sched.sched_priority || pthread_setschedparam(pthread_self(),policy,&sched) ||
        pthread_kill(parent,0)) return NULL;
    pthread_cleanup_push(increment,&count);
    pthread_cleanup_push(increment,&count);
    pthread_cleanup_pop(0);
    pthread_cleanup_pop(1);
    if (count!=1) return NULL;
    if (initial != 13 || zero != 0) return NULL;
    initial = 71;
    zero = 93;
    return arg;
}
static JavaVM *vm;

static void initialize(void) { runs++; }
static void cleanup(void *p) { cleaned += (unsigned)(uintptr_t)p; }
static void *add(void *p) {
    JNIEnv *e = (JNIEnv *)(uintptr_t)1;
    if (pthread_equal(parent, pthread_self()) || pthread_getspecific(key)) return NULL;
    if ((*vm)->GetEnv(vm, (void **)&e, JNI_VERSION_1_6) != JNI_EDETACHED || e) return NULL;
    if ((*vm)->AttachCurrentThreadAsDaemon(vm,&e,NULL)!=JNI_OK || !e) return NULL;
    JNIEnv *again=NULL;
    JavaVM *same=NULL;
    if ((*vm)->GetEnv(vm,(void**)&again,JNI_VERSION_1_6)!=JNI_OK || again!=e ||
        (*e)->GetJavaVM(e,&same)!=JNI_OK || same!=vm || (*e)->GetVersion(e)!=JNI_VERSION_1_6 ||
        (*vm)->AttachCurrentThread(vm,&again,NULL)!=JNI_OK || again!=e ||
        (*vm)->DetachCurrentThread(vm)!=JNI_OK ||
        (*vm)->GetEnv(vm,(void**)&again,JNI_VERSION_1_6)!=JNI_EDETACHED || again) return NULL;
    if (pthread_setspecific(key,p) || pthread_once(&once,initialize)) return NULL;
    if (pthread_mutex_lock(&lock)) return NULL;
    while (state == 0) if (pthread_cond_wait(&changed,&lock)) return NULL;
    if (pthread_rwlock_wrlock(&data)) return NULL;
    sum += (unsigned)(uintptr_t)p;
    if (pthread_rwlock_unlock(&data)) return NULL;
    state = 2;
    if (pthread_cond_signal(&changed) || pthread_mutex_unlock(&lock)) return NULL;
    if (sem_post(&done)) return NULL;
    return pthread_getspecific(key);
}
static void *finish(void *p) {
    if (pthread_mutex_lock(&lock)) return NULL;
    state = 3;
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
    return p;
}

JNIEXPORT jint JNICALL Java_org_example_Direct_pixel(JNIEnv *env, jclass type, jint a, jint b) {
    (void)type;
    if ((*env)->GetJavaVM(env,&vm) != JNI_OK) return 1;
    if (initial!=13 || zero!=0) return 21;
    initial = 42;
    zero = 101;
    parent = pthread_self();
    void *value = (void *)(uintptr_t)a;
    if (pthread_key_create(&key,cleanup) || pthread_setspecific(key,value)) return 2;
    pthread_mutexattr_t attr;
    pthread_mutex_t recursive;
    if (pthread_mutexattr_init(&attr) || pthread_mutexattr_settype(&attr,PTHREAD_MUTEX_RECURSIVE)
        || pthread_mutex_init(&recursive,&attr) || pthread_mutexattr_destroy(&attr)
        || pthread_mutex_lock(&recursive) || pthread_mutex_trylock(&recursive)
        || pthread_mutex_unlock(&recursive) || pthread_mutex_unlock(&recursive)
        || pthread_mutex_destroy(&recursive)) return 3;
    if (pthread_mutex_lock(&lock) || pthread_mutex_trylock(&lock)!=EBUSY) return 4;
    struct timespec past={0,0};
    if (pthread_cond_timedwait(&changed,&lock,&past)!=ETIMEDOUT || pthread_mutex_trylock(&lock)!=EBUSY) return 5;
    sum = a;
    pthread_t thread;
    void *result;
    int n = -1;
    struct timespec invalid = {0,1000000000};
    if (sem_init(&done, 0, 1) || sem_getvalue(&done,&n) || n!=1 || sem_timedwait(&done,&past)
        || sem_trywait(&done)!=-1 || errno!=EAGAIN || sem_timedwait(&done,&past)!=-1 || errno!=ETIMEDOUT
        || sem_timedwait_monotonic_np(&done,&invalid)!=-1 || errno!=EINVAL) return 17;
    pthread_attr_t config;
    size_t bytes=0;
    void *base=(void *)1;
    if (pthread_attr_init(&config) || pthread_attr_setdetachstate(&config,PTHREAD_CREATE_JOINABLE)
        || pthread_attr_getdetachstate(&config,&n) || n!=PTHREAD_CREATE_JOINABLE
        || pthread_attr_setinheritsched(&config,PTHREAD_INHERIT_SCHED)
        || pthread_attr_getinheritsched(&config,&n) || n!=PTHREAD_INHERIT_SCHED
        || pthread_attr_setstacksize(&config,7)!=EINVAL || pthread_attr_setstacksize(&config,262144)
        || pthread_attr_getstack(&config,&base,&bytes) || base || bytes!=262144
        || pthread_attr_setguardsize(&config,1048576) || pthread_attr_getguardsize(&config,&bytes) || bytes!=1048576) return 18;
    if (pthread_create(&thread,&config,add,(void *)(uintptr_t)b) || pthread_attr_destroy(&config)) return 6;
    if (pthread_once(&once,initialize)) return 7;
    state = 1;
    if (pthread_cond_broadcast(&changed)) return 8;
    while (state != 2) if (pthread_cond_wait(&changed,&lock)) return 9;
    if (pthread_mutex_unlock(&lock)) return 10;
    if (sem_wait(&done) || sem_getvalue(&done,&n) || n!=0 || sem_destroy(&done)) return 19;
    if (pthread_join(thread,&result) || result!=(void *)(uintptr_t)b || runs!=1 || cleaned!=b
        || pthread_getspecific(key)!=value || pthread_key_delete(key)) return 11;
    if (syscall(SYS_futex,&gate,FUTEX_WAIT_PRIVATE,1,&past,NULL,0)!=-1 || errno!=EAGAIN ||
        syscall(SYS_futex,&gate,FUTEX_WAIT_PRIVATE,0,&past,NULL,0)!=-1 || errno!=ETIMEDOUT ||
        syscall(SYS_futex,&gate,FUTEX_WAKE_BITSET_PRIVATE,1,NULL,NULL,0)!=-1 || errno!=EINVAL) return 23;
    if (sem_init(&done,0,0) || pthread_create(&thread,NULL,wait_bit,value) || sem_wait(&done)) return 24;
    long wakes=0;
    for (unsigned i=0; i!=1000000 && !wakes; i++) {
        if (syscall(SYS_futex,&gate,FUTEX_WAKE_BITSET_PRIVATE,1,NULL,NULL,1)!=0) return 25;
        wakes=syscall(SYS_futex,&gate,FUTEX_WAKE_BITSET_PRIVATE,1,NULL,NULL,4);
    }
    if (wakes!=1 || pthread_join(thread,&result) || result!=value || sem_destroy(&done)) return 26;
    if (sem_init(&done,0,0x40000000)!=-1 || errno!=EINVAL || sem_init(&done,0,0x3fffffff)
        || sem_post(&done)!=-1 || errno!=EOVERFLOW || sem_destroy(&done)) return 20;
    for (unsigned i = 0; i != 9; ++i) {
        if (pthread_create(&thread,NULL,tls_check,value) || pthread_join(thread,&result) ||
            result!=value || initial!=42 || zero!=101) return 22;
    }
    if (pthread_rwlock_rdlock(&data) || pthread_rwlock_trywrlock(&data)!=EBUSY) return 12;
    unsigned answer = sum;
    if (pthread_rwlock_unlock(&data) || pthread_rwlock_destroy(&data)) return 13;
    if (pthread_mutex_lock(&lock) || pthread_create(&thread,NULL,finish,NULL) || pthread_detach(thread)) return 14;
    while (state != 3) if (pthread_cond_wait(&changed,&lock)) return 15;
    if (pthread_mutex_unlock(&lock) || pthread_cond_destroy(&changed) || pthread_mutex_destroy(&lock)) return 16;
    return 0xff000000u | ((unsigned)a<<16) | ((unsigned)b<<8) | answer;
}
