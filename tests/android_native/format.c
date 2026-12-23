// 一般可變參數、va_list、整數和浮點暫存器耗盡、截短及錯誤回傳。
#define _GNU_SOURCE
#include <stdint.h>
#include <jni.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <syslog.h>
#include <android/log.h>

// 直接指定 Android 的符號名，避免編譯器內建函式折疊掉實際呼叫。
#include <malloc.h>
#include <sys/select.h>
#include <wchar.h>
#include <time.h>
extern char *checked_copy(char*,const char*,size_t) __asm__("__strcpy_chk");
extern char *checked_end(char*,const char*,size_t) __asm__("__stpcpy_chk");
extern char *checked_n(char*,const char*,size_t,size_t) __asm__("__strncpy_chk");
extern char *checked_n2(char*,const char*,size_t,size_t,size_t) __asm__("__strncpy_chk2");
extern char *checked_chr(const char*,int,size_t) __asm__("__strchr_chk");
extern int checked_format(char*,size_t,int,size_t,const char*,va_list) __asm__("__vsnprintf_chk");
extern char *error_text(int,char*,size_t) __asm__("__gnu_strerror_r");

static int compare(const void* a,const void* b) {
    int x=*(const int*)a, y=*(const int*)b;
    return (x>y)-(x<y);
}
static int report(const char *fmt,...) {
    va_list list,second;
    char text[5];
    va_start(list,fmt);
    va_copy(second,list);
    int logged=__android_log_vprint(ANDROID_LOG_INFO,"report",fmt,list);
    int n=checked_format(text,sizeof text,0,sizeof text,fmt,second);
    va_end(list);
    va_end(second);
    return logged>0 && n==10 && strcmp(text,"sum=")==0;
}
static int checked(int a,int b) {
    char text[12];
    if (checked_copy(text,"abc",4)!=text || checked_chr(text,'b',4)!=text+1 ||
            checked_chr(text,'x',4) || checked_chr(text,0,4)!=text+3) return 1;
    if (checked_end(text,"abc",4)!=text+3 || strcasecmp(text,"ABC")) return 2;
    if (checked_n(text,"abcdef",3,3)!=text || memcmp(text,"abc",3)) return 3;
    memset(text,1,sizeof text);
    if (checked_n2(text,"A",4,sizeof text,2)!=text || text[0]!='A' || text[1] || text[3] || text[4]!=1) return 4;
    fd_set set;
    FD_ZERO(&set);
    __FD_SET_chk(1023,&set,sizeof set);
    __FD_SET_chk(63,&set,sizeof set);
    __FD_CLR_chk(63,&set,sizeof set);
    if (__FD_ISSET_chk(63,&set,sizeof set) || !__FD_ISSET_chk(1023,&set,sizeof set)) return 5;
    if (!report("sum=%d:%.1f",a+b,2.5)) return 6;
    int array[]={b,-1,a}, key=a;
    qsort(array,3,sizeof(int),compare);
    if (array[0]!=-1 || bsearch(&key,array,3,sizeof(int),compare)!=array+2) return 7;
    const wchar_t wide[]=L"測試";
    if (wcslen(wide)!=2 || wmemchr(wide,wide[1],2)!=wide+1) return 8;
    char reason[128];
    if (!error_text(2,reason,sizeof reason) || !reason[0]) return 9;
    ldiv_t result=ldiv(-a,b);
    if (result.quot!=-1 || result.rem!=-2 || difftime(b,a)!=-2) return 10;
    void *p=memalign(32,13), *q=aligned_alloc(64,128);
    if (!p || !q || ((uintptr_t)p & 31) || ((uintptr_t)q & 63)) return 11;
    free(p);
    free(q);
    return 0;
}

static int apply(const char *expected,const char *format,...) {
    va_list ap,copy;
    va_start(ap,format);
    va_copy(copy,ap);
    char *value = NULL;
    int n=vasprintf(&value,format,ap);
    va_end(ap);
    int k=vfprintf(stderr,format,copy);
    va_end(copy);
    int ok=value && n==k && n==(int)strlen(expected) && !strcmp(value,expected);
    free(value);
    return ok;
}
JNIEXPORT jint JNICALL Java_org_example_Direct_pixel(JNIEnv *env, jclass type, jint a, jint b) {
    (void)env; (void)type;
    int failure=checked(a,b);
    if (failure) return failure+10;
    char buf[128];
    int n=snprintf(buf,sizeof buf,"%s-%02d-%zu-%lld-%x-%u-%.2f-%%","arm",a,(size_t)b,-90123456789LL,31u,27u,1.25);
    if (n!=(int)strlen(buf) || strcmp(buf,"arm-07-5--90123456789-1f-27-1.25-%")) return 1;
    if (snprintf(buf,4,"%s","abcdef")!=6 || strcmp(buf,"abc")) return 2;
    if (snprintf(NULL,0,"[%*.*s]",6,2,"abc")!=8) return 3;
    if (!apply("11:-3:42:ok:0.25:1000:30","%d:%d:%x:%s:%.2f:%u:%u",11,-3,66,"ok",.25,1000u,30u)) return 4;
    if (!apply("012345678","%.0f%.0f%.0f%.0f%.0f%.0f%.0f%.0f%.0f",0.,1.,2.,3.,4.,5.,6.,7.,8.)) return 5;
    FILE *file=fopen("trace","w+");
    if (!file || fprintf(file,"a=%d b=%d",a,b)!=7 || fseek(file,0,SEEK_SET)) return 6;
    if (fread(buf,1,7,file)!=7 || memcmp(buf,"a=7 b=5",7) || fclose(file)) return 7;
    openlog("test",0,LOG_USER);
    syslog(LOG_INFO,"native-sum=%d",a+b);
    closelog();
    if (__android_log_print(ANDROID_LOG_INFO,"tag","score=%d",a*b)<=0) return 8;
    return 0xff000000u | ((unsigned)a<<16) | ((unsigned)b<<8) | (a+b);
}
