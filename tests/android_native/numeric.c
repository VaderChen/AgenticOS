// 驗證單雙精度、整數、輸出指標與 zlib 串流的 Android 呼叫慣例。
#define _GNU_SOURCE
#include <jni.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <zlib.h>

JNIEXPORT jint JNICALL Java_org_example_Direct_pixel(JNIEnv *env, jclass type, jint a, jint b) {
    (void)env; (void)type;
    double s,c,ip;
    float sf,cf,ipf;
    int e,ef;
    sincos(a,&s,&c);
    sincosf(b,&sf,&cf);
    if (fabs(s*s+c*c-1)>1e-12 || fabsf(sf*sf+cf*cf-1)>1e-5f) return 1;
    double mantissa=frexp(a,&e);
    float mantissaf=frexpf(b,&ef);
    if (ldexp(mantissa,e)!=a || scalbnf(mantissaf,ef)!=b || ilogbf(a)!=e-1) return 2;
    if (modf(a+0.25,&ip)!=0.25 || ip!=a || modff(b+0.5f,&ipf)!=0.5f || ipf!=b) return 3;
    if (llround(fma(a,b,0.5))!=a*b+1 || lrintf(fmaf(b,a,0.25f))!=a*b) return 4;
    if (fmaxf(nanf(""),b)!=b || nextafter(a,b)>=a || hypot(a,b)<=a) return 5;
    Bytef raw[257],packed[512],out[sizeof(raw)];
    for (unsigned i=0; i<sizeof(raw); i++) raw[i]=(Bytef)((i*a+b)%31);
    uLongf n=sizeof(packed), len=sizeof(out);
    if (compressBound(sizeof(raw))>n || compress2(packed,&n,raw,sizeof(raw),6)!=Z_OK) return 6;
    if (uncompress(out,&len,packed,n)!=Z_OK || len!=sizeof(raw) || memcmp(raw,out,len)) return 7;
    z_stream stream={0};
    if (inflateInit2(&stream,15)!=Z_OK) return 8;
    for (int i=0; i<2; i++) {
        memset(out,0,len);
        stream.avail_in=n;
        stream.next_in=packed;
        stream.avail_out=len;
        stream.next_out=out;
        if (inflate(&stream,Z_FINISH)!=Z_STREAM_END || stream.total_out!=len ||
            memcmp(raw,out,len) || stream.adler!=adler32(1,raw,len)) return 9;
        if (inflateReset(&stream)!=Z_OK) return 10;
    }
    if (inflateEnd(&stream)!=Z_OK || crc32(0,raw,len)!=crc32(0,out,len)) return 11;
    return (jint)(0xff000000u | ((uint32_t)ip<<16) | ((uint32_t)ipf<<8) | (a+b));
}
