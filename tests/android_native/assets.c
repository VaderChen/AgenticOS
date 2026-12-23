// Java 與原生程式讀取同一個資產，實際內容會決定顯示的顏色。
#include <jni.h>
#include <zlib.h>
#include <android/asset_manager_jni.h>
#include <android/asset_manager.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>

JNIEXPORT jint JNICALL Java_org_example_Direct_pixel(JNIEnv *env, jclass type, jobject assets, jint red) {
    (void)type;
    AAssetManager *m = AAssetManager_fromJava(env, assets);
    if (!m || AAssetManager_fromJava(env, NULL)) return 1;
    if (AAssetManager_open(m, "../classes.dex", AASSET_MODE_UNKNOWN) ||
        AAssetManager_open(m, "/etc/passwd", AASSET_MODE_STREAMING) ||
        AAssetManager_open(m, "palette/missing", AASSET_MODE_BUFFER)) return 2;
    AAssetDir *dir = AAssetManager_openDir(m,"palette");
    if (!dir) return 3;
    const char *n = AAssetDir_getNextFileName(dir);
    if (!n || strcmp(n,"a.dat")) return 4;
    n = AAssetDir_getNextFileName(dir);
    if (!n || strcmp(n,"b.dat") || AAssetDir_getNextFileName(dir)) return 5;
    AAssetDir_rewind(dir);
    n = AAssetDir_getNextFileName(dir);
    if (!n || strcmp(n,"a.dat")) return 6;
    AAssetDir_close(dir);
    AAsset *a = AAssetManager_open(m,"palette/a.dat",AASSET_MODE_STREAMING);
    AAsset *b = AAssetManager_open(m,"palette/b.dat",AASSET_MODE_RANDOM);
    if (!a || !b || AAsset_getLength(a)!=3 || AAsset_getLength64(b)!=4 || !AAsset_isAllocated(a)) return 7;
    uint8_t buf[5] = {0};
    if (AAsset_read(a,buf,1)!=1 || buf[0]!=red || AAsset_getRemainingLength(a)!=2) return 8;
    if (AAsset_seek(a,1,SEEK_CUR)!=2 || AAsset_seek64(a,-1,SEEK_END)!=2 ||
        AAsset_seek64(a,INT64_MAX,SEEK_CUR)!=-1 || AAsset_getRemainingLength64(a)!=1 ||
        AAsset_read(a,buf,sizeof(buf))!=1 || buf[0]!=23 || AAsset_read(a,buf,1)) return 9;
    const uint8_t *bytes = AAsset_getBuffer(b);
    if (!bytes || bytes[2]!=55 || AAsset_getRemainingLength(b)!=4) return 10;
    off_t start=0,len=0;
    if (AAsset_openFileDescriptor(a,&start,&len)!=-1) return 11; // 壓縮資料
    int fd=AAsset_openFileDescriptor64(b,&start,&len);
    AAsset_close(b);
    AAsset_close(a);
    struct stat st;
    if (fd<0 || fstat(fd,&st) || len!=4 || start<0 || start+len>st.st_size) return 12;
    if (pread64(fd,buf,2,start+1)!=2 || buf[0]!=13 || buf[1]!=55 || lseek(fd,0,SEEK_CUR)!=0) return 14;
    if (pwrite(fd,buf,1,start)!=-1 || pread(fd,buf,1,-1)!=-1 || pread(fd,buf,1,start+len)!=0) return 15;
    if (lseek(fd,start,SEEK_SET)!=start || read(fd,buf,4)!=4 || write(fd,buf,1)!=-1 || close(fd)) return 13;
    return (jint)(0xff000000u | (red<<16) | (buf[0]<<8) | (red + buf[0]));
}


// 獨立資產測試使用原始套件作為資料來源。只會執行這個自行編譯的函式庫。
JNIEXPORT jlong JNICALL Java_org_example_Direct_assetCrc(JNIEnv *env, jclass type,
                                                       jobject assets, jbyteArray path) {
    (void)type;
    jsize length=(*env)->GetArrayLength(env,path);
    if (length<=0 || length>4096) return -1;
    char name[4097];
    (*env)->GetByteArrayRegion(env,path,0,length,(jbyte*)name);
    name[length]=0;
    AAssetManager *m=AAssetManager_fromJava(env,assets);
    AAsset *file=AAssetManager_open(m,name,AASSET_MODE_BUFFER);
    if (!file) return -2;
    off64_t size=AAsset_getLength64(file);
    const Bytef *data=AAsset_getBuffer(file);
    if (size<0 || !data || size>UINT32_MAX) { AAsset_close(file);return -3; }
    uLong crc=crc32(0,data,(uInt)size);
    AAsset_close(file);
    return (jlong)(((uint64_t)size<<32)|(uint32_t)crc);
}
