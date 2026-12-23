// 驗證受限查找、建構子期間的名稱解析、執行範圍及 dlerror 的消耗語意。
#include <jni.h>
#include <stdint.h>
#include <stddef.h>
#include <dlfcn.h>
#include <link.h>
#include <string.h>

static int ready;
static int headers(struct dl_phdr_info *info, size_t n, void *data) {
    if (n < offsetof(struct dl_phdr_info,dlpi_phnum)+sizeof(info->dlpi_phnum)
        || strcmp(info->dlpi_name,"libpixel.so")!=0 || !info->dlpi_addr || !info->dlpi_phnum) return -1;
    for (int i=0;i<info->dlpi_phnum;i++) {
        if (info->dlpi_phdr[i].p_type==PT_LOAD && info->dlpi_phdr[i].p_flags & PF_X)
            ++*(unsigned *)data;
    }
    return 0;
}
__attribute__((constructor)) static void init(void) {
    void *lib=dlopen("libc.so", RTLD_NOW);
    if (!lib) return;
    size_t (*size)(const char *) = dlsym(lib,"strlen");
    if (!size || size("native")!=6 || dlclose(lib)!=0) return;
    ready = 1;
}
__attribute__((visibility("default"))) unsigned identity(unsigned n) { return n; }
JNIEXPORT jint JNICALL Java_org_example_Direct_pixel(JNIEnv *env, jclass type, jint a, jint b) {
    (void)env; (void)type;
    unsigned count=0;
    if (!ready || dl_iterate_phdr(headers,&count) || !count) return 1;
    void *lib=dlopen("libpixel.so",RTLD_NOLOAD|RTLD_LAZY);
    if (!lib || dlerror()) return 2;
    unsigned (*fn)(unsigned) = dlsym(lib,"identity");
    if (!fn || fn(a)!=a || dlsym(RTLD_DEFAULT,"identity")!=(void *)fn) return 3;
    if (dlsym(lib,"missing_symbol") || !dlerror() || dlerror()) return 4;
    if (dlclose(lib) || !dlclose(lib) || !dlerror()) return 5;
    if (dlopen("/usr/lib/libSystem.B.dylib",RTLD_NOW) || !dlerror()) return 6;
    if (dlsym(RTLD_DEFAULT,"system") || !dlerror()) return 7;
    if (dlsym(RTLD_DEFAULT,"execve") || !dlerror()) return 8;
    return 0xff000000u | ((unsigned)a<<16) | ((unsigned)b<<8) | (a+b);
}
